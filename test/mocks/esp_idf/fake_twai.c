#include "fake_twai.h"

#include <stdlib.h>
#include <string.h>

#include "esp_clk_tree.h"
#include "freertos/queue.h"

#define SOURCE_HZ 80000000
#define FRAMES_MAX 16
#define DLC_MAX 15

struct FakeTwaiNode {
    twai_onchip_node_config_t config;
    twai_event_callbacks_t callbacks;
    void *context;
    bool enabled;
    bool bus_off;
    const twai_frame_t *frames[FRAMES_MAX];
    uint32_t frame_count;
};

struct FakeQueue {
    uint8_t *items;
    uint32_t depth;
    uint32_t item_size;
    uint32_t head;
    uint32_t count;
};

static struct FakeTwaiNode node;
static uint32_t recoveries;
static const twai_frame_t *arriving;

static const uint8_t lengths[DLC_MAX + 1] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 12, 16, 20, 24, 32, 48, 64 };

static void changeState(twai_error_state_t old_state, twai_error_state_t new_state);
static void dropOldestFrame(void);

/* ---------- public ---------- */

void FakeTwai_Reset(void)
{
    memset(&node, 0, sizeof(node));
    recoveries = 0;
}

const twai_onchip_node_config_t *FakeTwai_Config(void)
{
    return &node.config;
}

bool FakeTwai_IsEnabled(void)
{
    return node.enabled;
}

uint32_t FakeTwai_Recoveries(void)
{
    return recoveries;
}

void FakeTwai_FinishFrame(bool success)
{
    twai_tx_done_event_data_t event = { .is_tx_success = success, .done_tx_frame = node.frames[0] };

    node.callbacks.on_tx_done(&node, &event, node.context);
    dropOldestFrame();
}

void FakeTwai_BusOff(void)
{
    node.bus_off = true;
    if (node.frame_count > 0) {
        dropOldestFrame();
    }
    changeState(TWAI_ERROR_PASSIVE, TWAI_ERROR_BUS_OFF);
}

void FakeTwai_BecomeActive(void)
{
    node.bus_off = false;
    changeState(TWAI_ERROR_BUS_OFF, TWAI_ERROR_ACTIVE);
}

void FakeTwai_ReceiveFrame(const twai_frame_t *frame)
{
    twai_rx_done_event_data_t event = { 0 };

    arriving = frame;
    node.callbacks.on_rx_done(&node, &event, node.context);
}

esp_err_t twai_new_node_onchip(const twai_onchip_node_config_t *config, twai_node_handle_t *created)
{
    if (config->bit_timing.bitrate == FAKE_TWAI_REFUSED_BITRATE) {
        return ESP_FAIL;
    }

    memset(&node, 0, sizeof(node));
    node.config = *config;
    *created = &node;

    return ESP_OK;
}

esp_err_t twai_node_register_event_callbacks(twai_node_handle_t self, const twai_event_callbacks_t *callbacks, void *context)
{
    self->callbacks = *callbacks;
    self->context = context;

    return ESP_OK;
}

esp_err_t twai_node_enable(twai_node_handle_t self)
{
    self->enabled = true;

    return ESP_OK;
}

esp_err_t twai_node_disable(twai_node_handle_t self)
{
    if (!self->enabled || self->bus_off) {
        return ESP_ERR_INVALID_STATE;
    }
    self->enabled = false;

    return ESP_OK;
}

esp_err_t twai_node_delete(twai_node_handle_t self)
{
    if (self->enabled && !self->bus_off) {
        return ESP_ERR_INVALID_STATE;
    }
    memset(self, 0, sizeof(*self));

    return ESP_OK;
}

esp_err_t twai_node_recover(twai_node_handle_t self)
{
    (void)self;
    recoveries++;

    return ESP_OK;
}

esp_err_t twai_node_transmit(twai_node_handle_t self, const twai_frame_t *frame, int32_t timeout_ms)
{
    (void)timeout_ms;

    if (!self->enabled || self->bus_off || self->frame_count == FRAMES_MAX) {
        return ESP_FAIL;
    }
    self->frames[self->frame_count] = frame;
    self->frame_count++;

    return ESP_OK;
}

esp_err_t twai_node_receive_from_isr(twai_node_handle_t self, twai_frame_t *frame)
{
    (void)self;
    frame->header = arriving->header;
    memcpy(frame->buffer, arriving->buffer, arriving->buffer_len);

    return ESP_OK;
}

uint16_t twaifd_dlc2len(uint16_t dlc)
{
    return lengths[dlc];
}

uint16_t twaifd_len2dlc(uint16_t length)
{
    uint16_t dlc = 0;

    while (lengths[dlc] < length) {
        dlc++;
    }

    return dlc;
}

esp_err_t esp_clk_tree_src_get_freq_hz(int32_t source, int32_t precision, uint32_t *frequency_hz)
{
    (void)source;
    (void)precision;
    *frequency_hz = SOURCE_HZ;

    return ESP_OK;
}

QueueHandle_t xQueueCreate(uint32_t depth, uint32_t item_size)
{
    QueueHandle_t queue = calloc(1, sizeof(*queue));

    queue->items = calloc(depth, item_size);
    queue->depth = depth;
    queue->item_size = item_size;

    return queue;
}

BaseType_t xQueueReceive(QueueHandle_t queue, void *item, uint32_t ticks)
{
    (void)ticks;

    if (queue->count == 0) {
        return pdFALSE;
    }
    memcpy(item, queue->items + queue->head * queue->item_size, queue->item_size);
    queue->head = (queue->head + 1) % queue->depth;
    queue->count--;

    return pdTRUE;
}

uint32_t uxQueueMessagesWaitingFromISR(QueueHandle_t queue)
{
    return queue->count;
}

BaseType_t xQueueSendFromISR(QueueHandle_t queue, const void *item, BaseType_t *woken)
{
    uint32_t tail = (queue->head + queue->count) % queue->depth;

    (void)woken;

    if (queue->count == queue->depth) {
        return pdFALSE;
    }
    memcpy(queue->items + tail * queue->item_size, item, queue->item_size);
    queue->count++;

    return pdTRUE;
}

/* ---------- private ---------- */

static void changeState(twai_error_state_t old_state, twai_error_state_t new_state)
{
    twai_state_change_event_data_t event = { .old_sta = old_state, .new_sta = new_state };

    node.callbacks.on_state_change(&node, &event, node.context);
}

static void dropOldestFrame(void)
{
    node.frame_count--;
    memmove(node.frames, node.frames + 1, node.frame_count * sizeof(node.frames[0]));
}
