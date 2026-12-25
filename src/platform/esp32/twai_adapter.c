#include "platform/esp32/twai_adapter.h"

#include <inttypes.h>
#include <stdatomic.h>
#include <string.h>

#include <esp_clk_tree.h>
#include <esp_twai.h>
#include <esp_twai_onchip.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <soc/soc_caps.h>

#include "platform/esp32/nvs_bus_settings.h"
#include "platform/esp32/twai_settings.h"
#include "platform/esp32/wakeup.h"
#include "platform/linux/clock/clock.h"
#include "platform/linux/shared/log.h"
#include "shared/bounded_string.h"

#define RX_QUEUE_DEPTH 64
#define TX_SLOTS 16
#define NO_GPIO (-1)
#define RETRY_FOREVER (-1)
#define SEND_ONCE 0
#define DEFAULT_RESTART_MS 100
#define MICROSECONDS_PER_MILLISECOND 1000ULL

#if defined(SOC_TWAI_FD_SUPPORTED) && SOC_TWAI_FD_SUPPORTED
#define CONTROLLER_SUPPORTS_FD true
#else
#define CONTROLLER_SUPPORTS_FD false
#endif

typedef struct {
    twai_frame_t frame;
    uint8_t payload[FRAME_PAYLOAD_MAX_FD];
} TxSlot;

/*
 * tx_slots is a ring: frames leave the controller in the order they were
 * written, tx_written and tx_finished count them. The driver says nothing of
 * the frame a bus-off caught on its way out; the next one to finish frees its
 * slot too.
 *
 * received keeps TX_SLOTS places for echoes, and writeFrame counts the echoes
 * still queued as taken slots, so a full queue only drops received frames.
 */
typedef struct {
    twai_node_handle_t node;
    QueueHandle_t received;
    TxSlot tx_slots[TX_SLOTS];
    uint32_t tx_written;
    atomic_uint_least32_t tx_finished;
    atomic_uint_least32_t echoes_queued;
    int32_t tx_gpio;
    int32_t rx_gpio;
    char name[REGISTER_INTERFACE_NAME_SIZE];
    InterfaceSettings firmware_settings;
    InterfaceSettings settings;
    atomic_uint_least8_t can_state;
    atomic_uint_least32_t bus_offs;
    uint32_t bus_offs_seen;
    uint64_t restart_at_us;
    atomic_uint_least32_t frames_dropped;
    FrameMessage held_frame;
    bool holds_frame;
} Bus;

static Bus buses[SOC_TWAI_CONTROLLER_NUM];
static uint8_t open_count;

static bool openBus(Bus *bus, const CanHubAgentBus *settings, char *detail);
static void requestInitialSettings(const CanHubAgentBus *settings, InterfaceSettings *requested);
static bool startRemembered(Bus *bus);
static void remember(const Bus *bus);
static bool startNode(Bus *bus, const InterfaceSettings *settings);
static void stopNode(Bus *bus);
static uint32_t reachableBitrate(uint32_t bitrate);
static void restartAfterBusOff(Bus *bus, uint64_t now_us);
static void drainBus(uint8_t interface_index, const CanEvents *events);
static bool takeQueued(Bus *bus);
static bool writeFrame(void *context, uint8_t interface_index, const FrameMessage *frame);
static bool configure(void *context, uint8_t interface_index, const InterfaceSettings *requested, char *detail);
static bool query(void *context, uint8_t interface_index, InterfaceSettings *effective);
static uint32_t bitrateOf(void *context, uint8_t interface_index);
static bool hasFreeSlot(Bus *bus);
static bool busCarries(const Bus *bus, const FrameMessage *frame);
static void fillSlot(TxSlot *slot, const FrameMessage *frame);
static bool onReceived(twai_node_handle_t node, const twai_rx_done_event_data_t *event, void *context);
static bool onTransmitted(twai_node_handle_t node, const twai_tx_done_event_data_t *event, void *context);
static bool onStateChanged(twai_node_handle_t node, const twai_state_change_event_data_t *event, void *context);
static void finishSlot(Bus *bus, const twai_frame_t *frame);
static FrameMessage messageOf(const twai_frame_t *frame);
static bool queueFromInterrupt(Bus *bus, const FrameMessage *message);

static CanPort port = {
    .write_frame = writeFrame,
    .configure = configure,
    .query = query,
    .bitrate = bitrateOf,
};

/* ---------- public ---------- */

bool TwaiAdapter_Open(const CanHubAgentBus *settings, uint8_t bus_count)
{
    char detail[IFCONFIG_DETAIL_SIZE] = "";
    uint8_t i;

    if (bus_count == 0 || bus_count > SOC_TWAI_CONTROLLER_NUM) {
        LOG_ERROR("%u buses asked for, this chip has %u CAN controllers", bus_count, (uint8_t)SOC_TWAI_CONTROLLER_NUM);
        return false;
    }

    for(i=0; i<bus_count; i++) {
        if (!openBus(&buses[i], &settings[i], detail)) {
            LOG_ERROR("could not open bus %s: %s", settings[i].name, detail);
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
        if (TwaiSettings_HasMode(&buses[i].settings, INTERFACE_CTRLMODE_FD)) {
            interfaces |= (uint16_t)(1u << i);
        }
    }

    return interfaces;
}

void TwaiAdapter_Tick(uint64_t now_us)
{
    uint8_t i;

    for(i=0; i<open_count; i++) {
        restartAfterBusOff(&buses[i], now_us);
    }
}

uint64_t TwaiAdapter_NextWakeUs(void)
{
    uint64_t next_us = 0;
    uint8_t i;

    for(i=0; i<open_count; i++) {
        if (buses[i].restart_at_us != 0 && (next_us == 0 || buses[i].restart_at_us < next_us)) {
            next_us = buses[i].restart_at_us;
        }
    }

    return next_us;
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
        dropped += atomic_load(&buses[i].frames_dropped);
    }

    return dropped;
}

/* ---------- private ---------- */

static bool openBus(Bus *bus, const CanHubAgentBus *settings, char *detail)
{
    static const InterfaceSettings unset;
    InterfaceSettings requested;

    requestInitialSettings(settings, &requested);
    if (!TwaiSettings_Merge(&unset, &requested, CONTROLLER_SUPPORTS_FD, &bus->firmware_settings, detail)) {
        return false;
    }

    BoundedString_Copy(bus->name, sizeof(bus->name), settings->name);
    bus->tx_gpio = settings->tx_gpio;
    bus->rx_gpio = settings->rx_gpio;
    bus->received = xQueueCreate(RX_QUEUE_DEPTH + TX_SLOTS, sizeof(FrameMessage));
    if (bus->received != NULL && (startRemembered(bus) || startNode(bus, &bus->firmware_settings))) {
        return true;
    }
    BoundedString_Copy(detail, IFCONFIG_DETAIL_SIZE, "check its pins and bitrates");

    return false;
}

static void requestInitialSettings(const CanHubAgentBus *settings, InterfaceSettings *requested)
{
    memset(requested, 0, sizeof(*requested));
    requested->fields =
        INTERFACE_FIELD_BITRATE | INTERFACE_FIELD_CTRLMODE | INTERFACE_FIELD_RESTART_MS | INTERFACE_FIELD_LINK;
    requested->bitrate = settings->bitrate;
    requested->restart_ms = DEFAULT_RESTART_MS;
    requested->link_up = true;
    if (settings->listen_only) {
        requested->ctrlmode_mask |= INTERFACE_CTRLMODE_LISTEN_ONLY;
        requested->ctrlmode_flags |= INTERFACE_CTRLMODE_LISTEN_ONLY;
    }
    if (settings->data_bitrate != 0) {
        requested->fields |= INTERFACE_FIELD_DATA_BITRATE;
        requested->data_bitrate = settings->data_bitrate;
        requested->ctrlmode_mask |= INTERFACE_CTRLMODE_FD;
        requested->ctrlmode_flags |= INTERFACE_CTRLMODE_FD;
    }
}

static bool startRemembered(Bus *bus)
{
    InterfaceSettings configured;

    if (!NvsBusSettings_Load(bus->name, &bus->firmware_settings, &configured)) {
        return false;
    }
    if (startNode(bus, &configured)) {
        return true;
    }

    LOG_WARN("bus %s cannot run as it was configured, starting it as the firmware declares", bus->name);
    stopNode(bus);

    return false;
}

static void remember(const Bus *bus)
{
    if (!NvsBusSettings_Store(bus->name, &bus->firmware_settings, &bus->settings)) {
        LOG_ERROR("could not store the settings of bus %s, they last until the next restart", bus->name);
    }
}

static bool startNode(Bus *bus, const InterfaceSettings *settings)
{
    bool loopback = TwaiSettings_HasMode(settings, INTERFACE_CTRLMODE_LOOPBACK);
    twai_onchip_node_config_t config = {
        .io_cfg = {
            .tx = bus->tx_gpio,
            .rx = bus->rx_gpio,
            .quanta_clk_out = NO_GPIO,
            .bus_off_indicator = NO_GPIO,
        },
        .bit_timing = { .bitrate = settings->bitrate, .sp_permill = settings->sample_point },
        .fail_retry_cnt = TwaiSettings_HasMode(settings, INTERFACE_CTRLMODE_ONE_SHOT) ? SEND_ONCE : RETRY_FOREVER,
        .tx_queue_depth = TX_SLOTS,
        .flags = {
            .enable_self_test = loopback,
            .enable_loopback = loopback,
            .enable_listen_only = TwaiSettings_HasMode(settings, INTERFACE_CTRLMODE_LISTEN_ONLY),
        },
    };
    twai_event_callbacks_t callbacks = {
        .on_rx_done = onReceived,
        .on_tx_done = onTransmitted,
        .on_state_change = onStateChanged,
    };

    if (TwaiSettings_HasMode(settings, INTERFACE_CTRLMODE_FD)) {
        config.data_timing.bitrate = settings->data_bitrate;
        config.data_timing.sp_permill = settings->data_sample_point;
    }

    bus->settings = *settings;
    bus->settings.bitrate = reachableBitrate(settings->bitrate);
    bus->settings.data_bitrate = reachableBitrate(settings->data_bitrate);
    bus->restart_at_us = 0;
    bus->bus_offs_seen = atomic_load(&bus->bus_offs);
    atomic_store(&bus->tx_finished, bus->tx_written);
    atomic_store(&bus->can_state, INTERFACE_STATE_ERROR_ACTIVE);
    if (twai_new_node_onchip(&config, &bus->node) != ESP_OK) {
        bus->node = NULL;
        return false;
    }
    if (twai_node_register_event_callbacks(bus->node, &callbacks, bus) != ESP_OK) {
        return false;
    }

    return !settings->link_up || twai_node_enable(bus->node) == ESP_OK;
}

static void stopNode(Bus *bus)
{
    if (bus->node == NULL) {
        return;
    }

    if (bus->settings.link_up && atomic_load(&bus->can_state) != INTERFACE_STATE_BUS_OFF) {
        twai_node_disable(bus->node);
    }
    twai_node_delete(bus->node);
    bus->node = NULL;
}

static uint32_t reachableBitrate(uint32_t bitrate)
{
    uint32_t source_hz = 0;
    uint32_t divider;

    esp_clk_tree_src_get_freq_hz(TWAI_CLK_SRC_DEFAULT, ESP_CLK_TREE_SRC_FREQ_PRECISION_APPROX, &source_hz);
    if (bitrate == 0 || source_hz < bitrate) {
        return bitrate;
    }
    divider = (source_hz + bitrate / 2) / bitrate;

    return source_hz / divider;
}

static void restartAfterBusOff(Bus *bus, uint64_t now_us)
{
    uint32_t bus_offs = atomic_load(&bus->bus_offs);

    if (bus_offs != bus->bus_offs_seen) {
        bus->bus_offs_seen = bus_offs;
        LOG_WARN("CAN bus-off, restarting in %" PRIu32 " ms (0 = never)", bus->settings.restart_ms);
        if (bus->settings.restart_ms != 0) {
            bus->restart_at_us = now_us + bus->settings.restart_ms * MICROSECONDS_PER_MILLISECOND;
        }
    }
    if (bus->restart_at_us == 0 || now_us < bus->restart_at_us) {
        return;
    }

    bus->restart_at_us = 0;
    twai_node_recover(bus->node);
}

static void drainBus(uint8_t interface_index, const CanEvents *events)
{
    Bus *bus = &buses[interface_index];

    while (bus->holds_frame || takeQueued(bus)) {
        bus->holds_frame = !events->on_frame(events->context, interface_index, &bus->held_frame);
        if (bus->holds_frame) {
            return;
        }
    }
}

static bool takeQueued(Bus *bus)
{
    if (xQueueReceive(bus->received, &bus->held_frame, 0) != pdTRUE) {
        return false;
    }
    if (bus->held_frame.route_flags & FRAME_ROUTE_FLAG_ECHO) {
        atomic_fetch_sub(&bus->echoes_queued, 1);
    }

    return true;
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
    if (!busCarries(bus, frame) || !hasFreeSlot(bus)) {
        return false;
    }

    slot = &bus->tx_slots[bus->tx_written % TX_SLOTS];
    fillSlot(slot, frame);
    if (twai_node_transmit(bus->node, &slot->frame, 0) != ESP_OK) {
        return false;
    }
    bus->tx_written++;

    return true;
}

static bool configure(void *context, uint8_t interface_index, const InterfaceSettings *requested, char *detail)
{
    InterfaceSettings previous;
    InterfaceSettings merged;
    Bus *bus;

    (void)context;

    if (interface_index >= open_count) {
        return false;
    }
    bus = &buses[interface_index];
    if (!TwaiSettings_Merge(&bus->settings, requested, CONTROLLER_SUPPORTS_FD, &merged, detail)) {
        return false;
    }

    previous = bus->settings;
    stopNode(bus);
    if (startNode(bus, &merged)) {
        remember(bus);
        return true;
    }

    BoundedString_Copy(detail, IFCONFIG_DETAIL_SIZE, "the CAN controller cannot run at these settings");
    stopNode(bus);
    if (!startNode(bus, &previous)) {
        LOG_ERROR("could not bring the bus back to its previous settings");
    }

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
    *effective = bus->settings;
    effective->fields |= INTERFACE_FIELD_STATE;
    effective->can_state = bus->settings.link_up ? atomic_load(&bus->can_state) : INTERFACE_STATE_STOPPED;

    return true;
}

static uint32_t bitrateOf(void *context, uint8_t interface_index)
{
    (void)context;

    return interface_index < open_count ? buses[interface_index].settings.bitrate : 0;
}

/*
 * Finished slots are read first: an interrupt in between then counts a frame
 * twice, as a slot and as an echo, and never as neither.
 */
static bool hasFreeSlot(Bus *bus)
{
    uint32_t in_flight = bus->tx_written - atomic_load(&bus->tx_finished);

    return in_flight + atomic_load(&bus->echoes_queued) < TX_SLOTS;
}

static bool busCarries(const Bus *bus, const FrameMessage *frame)
{
    if (bus->node == NULL || !bus->settings.link_up) {
        return false;
    }
    if (TwaiSettings_HasMode(&bus->settings, INTERFACE_CTRLMODE_LISTEN_ONLY)) {
        return false;
    }
    if (!FrameMessage_IsPayloadLengthValid(frame->payload_length, frame->frame_flags)) {
        return false;
    }

    return (frame->frame_flags & FRAME_FLAG_FD) == 0 || TwaiSettings_HasMode(&bus->settings, INTERFACE_CTRLMODE_FD);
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

static bool onReceived(twai_node_handle_t node, const twai_rx_done_event_data_t *event, void *context)
{
    uint8_t payload[FRAME_PAYLOAD_MAX_FD];
    twai_frame_t frame = { .buffer = payload, .buffer_len = sizeof(payload) };
    FrameMessage message;
    Bus *bus = context;

    (void)event;

    if (twai_node_receive_from_isr(node, &frame) != ESP_OK) {
        return false;
    }

    if (uxQueueMessagesWaitingFromISR(bus->received) >= RX_QUEUE_DEPTH) {
        atomic_fetch_add(&bus->frames_dropped, 1);
        return false;
    }
    message = messageOf(&frame);

    return queueFromInterrupt(bus, &message);
}

static bool onTransmitted(twai_node_handle_t node, const twai_tx_done_event_data_t *event, void *context)
{
    FrameMessage echo;
    Bus *bus = context;
    bool woken = false;

    (void)node;

    if (event->is_tx_success) {
        echo = messageOf(event->done_tx_frame);
        echo.route_flags = FRAME_ROUTE_FLAG_ECHO;
        atomic_fetch_add(&bus->echoes_queued, 1);
        woken = queueFromInterrupt(bus, &echo);
    }
    finishSlot(bus, event->done_tx_frame);

    return woken;
}

static bool onStateChanged(twai_node_handle_t node, const twai_state_change_event_data_t *event, void *context)
{
    static const uint8_t states[] = {
        [TWAI_ERROR_ACTIVE] = INTERFACE_STATE_ERROR_ACTIVE,
        [TWAI_ERROR_WARNING] = INTERFACE_STATE_ERROR_WARNING,
        [TWAI_ERROR_PASSIVE] = INTERFACE_STATE_ERROR_PASSIVE,
        [TWAI_ERROR_BUS_OFF] = INTERFACE_STATE_BUS_OFF,
    };
    Bus *bus = context;

    (void)node;

    atomic_store(&bus->can_state, states[event->new_sta]);
    if (event->new_sta == TWAI_ERROR_BUS_OFF) {
        atomic_fetch_add(&bus->bus_offs, 1);
        Wakeup_Signal();
    }

    return false;
}

static void finishSlot(Bus *bus, const twai_frame_t *frame)
{
    const TxSlot *slot = (const TxSlot *)frame;
    uint32_t oldest = atomic_load(&bus->tx_finished);
    uint32_t position = (uint32_t)(slot - bus->tx_slots);
    uint32_t older = (position - oldest) % TX_SLOTS;

    atomic_store(&bus->tx_finished, oldest + older + 1);
}

static FrameMessage messageOf(const twai_frame_t *frame)
{
    FrameMessage message = { 0 };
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

    return message;
}

static bool queueFromInterrupt(Bus *bus, const FrameMessage *message)
{
    BaseType_t woken = pdFALSE;

    if (xQueueSendFromISR(bus->received, message, &woken) != pdTRUE) {
        atomic_fetch_add(&bus->frames_dropped, 1);
    }
    Wakeup_Signal();

    return woken == pdTRUE;
}
