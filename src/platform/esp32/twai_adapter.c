#include "platform/esp32/twai_adapter.h"

#include <string.h>

#include <esp_twai.h>
#include <esp_twai_onchip.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <soc/soc_caps.h>

#include "platform/linux/clock/clock.h"
#include "platform/linux/shared/log.h"
#include "shared/bounded_string.h"

#define RX_QUEUE_DEPTH 64
#define TX_SLOTS 16
#define NO_GPIO (-1)
#define RETRY_FOREVER (-1)

#if defined(SOC_TWAI_FD_SUPPORTED) && SOC_TWAI_FD_SUPPORTED
#define CONTROLLER_SUPPORTS_FD true
#else
#define CONTROLLER_SUPPORTS_FD false
#endif

typedef struct {
    twai_frame_t frame;
    uint8_t payload[FRAME_PAYLOAD_MAX_FD];
    volatile bool busy;
} TxSlot;

typedef struct {
    twai_node_handle_t node;
    QueueHandle_t received;
    TxSlot tx_slots[TX_SLOTS];
    uint32_t bitrate;
    uint32_t data_bitrate;
    volatile uint32_t frames_dropped;
    FrameMessage held_frame;
    bool holds_frame;
} Bus;

static Bus buses[SOC_TWAI_CONTROLLER_NUM];
static uint8_t open_count;

static bool openBus(Bus *bus, const CanHubAgentBus *settings);
static void drainBus(uint8_t interface_index, const CanEvents *events);
static bool writeFrame(void *context, uint8_t interface_index, const FrameMessage *frame);
static bool configure(void *context, uint8_t interface_index, const InterfaceSettings *requested, char *detail);
static bool query(void *context, uint8_t interface_index, InterfaceSettings *effective);
static uint32_t bitrateOf(void *context, uint8_t interface_index);
static bool busCarries(const Bus *bus, const FrameMessage *frame);
static void fillSlot(TxSlot *slot, const FrameMessage *frame);
static TxSlot *freeSlot(Bus *bus);
static bool onReceived(twai_node_handle_t node, const twai_rx_done_event_data_t *event, void *context);
static bool onTransmitted(twai_node_handle_t node, const twai_tx_done_event_data_t *event, void *context);
static bool queueFromInterrupt(Bus *bus, const twai_frame_t *frame);

static CanPort port = {
    .write_frame = writeFrame,
    .configure = configure,
    .query = query,
    .bitrate = bitrateOf,
};

/* ---------- public ---------- */

bool TwaiAdapter_Open(const CanHubAgentBus *settings, uint8_t bus_count)
{
    uint8_t i;

    if (bus_count == 0 || bus_count > SOC_TWAI_CONTROLLER_NUM) {
        LOG_ERROR("%u buses asked for, this chip has %u CAN controllers", bus_count, (uint8_t)SOC_TWAI_CONTROLLER_NUM);
        return false;
    }

    for(i=0; i<bus_count; i++) {
        if (!openBus(&buses[i], &settings[i])) {
            LOG_ERROR("could not open bus %s", settings[i].name);
            return false;
        }
        open_count++;
    }

    return true;
}

CanPort *TwaiAdapter_Port(void)
{
    return &port;
}

uint16_t TwaiAdapter_FdInterfaces(void)
{
    uint16_t interfaces = 0;
    uint8_t i;

    for(i=0; i<open_count; i++) {
        if (buses[i].data_bitrate != 0) {
            interfaces |= (uint16_t)(1u << i);
        }
    }

    return interfaces;
}

void TwaiAdapter_Drain(const CanEvents *events)
{
    uint8_t i;

    for(i=0; i<open_count; i++) {
        drainBus(i, events);
    }
}

uint32_t TwaiAdapter_FramesDropped(void)
{
    uint32_t dropped = 0;
    uint8_t i;

    for(i=0; i<open_count; i++) {
        dropped += buses[i].frames_dropped;
    }

    return dropped;
}

/* ---------- private ---------- */

static bool openBus(Bus *bus, const CanHubAgentBus *settings)
{
    twai_onchip_node_config_t config = {
        .io_cfg = {
            .tx = settings->tx_gpio,
            .rx = settings->rx_gpio,
            .quanta_clk_out = NO_GPIO,
            .bus_off_indicator = NO_GPIO,
        },
        .bit_timing = { .bitrate = settings->bitrate },
        .data_timing = { .bitrate = settings->data_bitrate },
        .fail_retry_cnt = RETRY_FOREVER,
        .tx_queue_depth = TX_SLOTS,
    };
    twai_event_callbacks_t callbacks = { .on_rx_done = onReceived, .on_tx_done = onTransmitted };

    if (settings->data_bitrate != 0 && !CONTROLLER_SUPPORTS_FD) {
        LOG_ERROR("bus %s asks for CAN FD, which this chip does not have", settings->name);
        return false;
    }

    bus->bitrate = settings->bitrate;
    bus->data_bitrate = settings->data_bitrate;
    bus->received = xQueueCreate(RX_QUEUE_DEPTH, sizeof(FrameMessage));
    if (bus->received == NULL || twai_new_node_onchip(&config, &bus->node) != ESP_OK) {
        return false;
    }
    if (twai_node_register_event_callbacks(bus->node, &callbacks, bus) != ESP_OK) {
        return false;
    }

    return twai_node_enable(bus->node) == ESP_OK;
}

static void drainBus(uint8_t interface_index, const CanEvents *events)
{
    Bus *bus = &buses[interface_index];

    while (bus->holds_frame || xQueueReceive(bus->received, &bus->held_frame, 0) == pdTRUE) {
        bus->holds_frame = !events->on_frame(events->context, interface_index, &bus->held_frame);
        if (bus->holds_frame) {
            return;
        }
    }
}

static bool writeFrame(void *context, uint8_t interface_index, const FrameMessage *frame)
{
    Bus *bus;
    TxSlot *slot;

    (void)context;

    if (interface_index >= open_count) {
        return false;
    }
    bus = &buses[interface_index];
    slot = freeSlot(bus);
    if (slot == NULL || !busCarries(bus, frame)) {
        return false;
    }

    fillSlot(slot, frame);
    slot->busy = true;
    if (twai_node_transmit(bus->node, &slot->frame, 0) != ESP_OK) {
        slot->busy = false;
        return false;
    }

    return true;
}

static bool configure(void *context, uint8_t interface_index, const InterfaceSettings *requested, char *detail)
{
    (void)context;
    (void)interface_index;
    (void)requested;
    BoundedString_Copy(detail, IFCONFIG_DETAIL_SIZE, "not supported by this agent");

    return false;
}

static bool query(void *context, uint8_t interface_index, InterfaceSettings *effective)
{
    const Bus *bus;

    (void)context;

    if (interface_index >= open_count) {
        return false;
    }

    bus = &buses[interface_index];
    memset(effective, 0, sizeof(*effective));
    effective->fields = INTERFACE_FIELD_BITRATE | INTERFACE_FIELD_LINK;
    effective->bitrate = bus->bitrate;
    effective->link_up = true;
    if (bus->data_bitrate != 0) {
        effective->fields |= INTERFACE_FIELD_DATA_BITRATE;
        effective->data_bitrate = bus->data_bitrate;
    }

    return true;
}

static uint32_t bitrateOf(void *context, uint8_t interface_index)
{
    (void)context;

    return interface_index < open_count ? buses[interface_index].bitrate : 0;
}

static bool busCarries(const Bus *bus, const FrameMessage *frame)
{
    if (!FrameMessage_IsPayloadLengthValid(frame->payload_length, frame->frame_flags)) {
        return false;
    }

    return (frame->frame_flags & FRAME_FLAG_FD) == 0 || bus->data_bitrate != 0;
}

static void fillSlot(TxSlot *slot, const FrameMessage *frame)
{
    memset(&slot->frame, 0, sizeof(slot->frame));
    memcpy(slot->payload, frame->payload, frame->payload_length);
    slot->frame.header.id = frame->can_id & FRAME_CAN_ID_MASK;
    slot->frame.header.ide = (frame->can_id & FRAME_CAN_ID_FLAG_EFF) != 0;
    slot->frame.header.rtr = (frame->can_id & FRAME_CAN_ID_FLAG_RTR) != 0;
    slot->frame.header.fdf = (frame->frame_flags & FRAME_FLAG_FD) != 0;
    slot->frame.header.brs = (frame->frame_flags & FRAME_FLAG_BRS) != 0;
    slot->frame.header.dlc = twaifd_len2dlc(frame->payload_length);
    slot->frame.buffer = slot->payload;
    slot->frame.buffer_len = frame->payload_length;
}

static TxSlot *freeSlot(Bus *bus)
{
    uint8_t i;

    for(i=0; i<TX_SLOTS; i++) {
        if (!bus->tx_slots[i].busy) {
            return &bus->tx_slots[i];
        }
    }

    return NULL;
}

static bool onReceived(twai_node_handle_t node, const twai_rx_done_event_data_t *event, void *context)
{
    uint8_t payload[FRAME_PAYLOAD_MAX_FD];
    twai_frame_t frame = { .buffer = payload, .buffer_len = sizeof(payload) };

    (void)event;

    if (twai_node_receive_from_isr(node, &frame) != ESP_OK) {
        return false;
    }

    return queueFromInterrupt(context, &frame);
}

static bool onTransmitted(twai_node_handle_t node, const twai_tx_done_event_data_t *event, void *context)
{
    TxSlot *slot = (TxSlot *)event->done_tx_frame;
    bool woken = false;

    (void)node;

    if (event->is_tx_success) {
        woken = queueFromInterrupt(context, event->done_tx_frame);
    }
    slot->busy = false;

    return woken;
}

static bool queueFromInterrupt(Bus *bus, const twai_frame_t *frame)
{
    FrameMessage message = { 0 };
    BaseType_t woken = pdFALSE;
    uint16_t length = twaifd_dlc2len(frame->header.dlc);

    if (!frame->header.fdf && length > FRAME_PAYLOAD_MAX_CLASSIC) {
        length = FRAME_PAYLOAD_MAX_CLASSIC;
    }

    message.can_id = frame->header.id;
    if (frame->header.ide) {
        message.can_id |= FRAME_CAN_ID_FLAG_EFF;
    }
    if (frame->header.rtr) {
        message.can_id |= FRAME_CAN_ID_FLAG_RTR;
    }
    if (frame->header.fdf) {
        message.frame_flags |= FRAME_FLAG_FD;
    }
    if (frame->header.brs) {
        message.frame_flags |= FRAME_FLAG_BRS;
    }
    message.payload_length = (uint8_t)length;
    if (!frame->header.rtr) {
        memcpy(message.payload, frame->buffer, length);
    }
    message.timestamp_us = Clock_RealtimeUs();
    if (xQueueSendFromISR(bus->received, &message, &woken) != pdTRUE) {
        bus->frames_dropped++;
    }

    return woken == pdTRUE;
}
