#include <cest>

extern "C" {
#include "fake_twai.h"
#include "platform/esp32/twai_adapter.h"
#include "platform/esp32/wakeup.h"
}

#include <string>
#include <vector>

#define TX_SLOTS 16
#define RX_QUEUE_DEPTH 64
#define NOW_US 1000000
#define DEFAULT_RESTART_US 100000

static const CanHubAgentBus bus = { "can0", 4, 5, 500000, 2000000, true };

static std::vector<FrameMessage> delivered;
static uint32_t wakeups;
static bool opened_listening_only;
static char detail[IFCONFIG_DETAIL_SIZE];

static void resetBus();
static InterfaceSettings initialSettings();
static bool writeFrame(uint32_t can_id, uint8_t length = 1, uint8_t flags = 0);
static uint32_t writeUntilRefused();
static void receiveFrames(uint32_t count);
static void finishFrames(uint32_t count);
static void drain();
static bool configure(const InterfaceSettings &requested);
static InterfaceSettings effectiveSettings();
static InterfaceSettings bitrateRequest(uint32_t bitrate);
static InterfaceSettings linkRequest(bool up);
static InterfaceSettings restartRequest(uint32_t restart_ms);
static InterfaceSettings modeRequest(uint32_t ctrlmode);
static bool collectFrame(void *context, uint8_t interface_index, const FrameMessage *frame);

describe("TWAI adapter", []() {
    describe("frames", []() {
        beforeEach(resetBus);

        it("delivers a frame received from the bus and wakes the task", []() {
            uint8_t payload[] = { 0xDE, 0xAD };
            twai_frame_t frame = {};
            frame.header.id = 0x123;
            frame.header.dlc = 2;
            frame.buffer = payload;
            frame.buffer_len = sizeof(payload);

            FakeTwai_ReceiveFrame(&frame);
            drain();

            expect(wakeups).toBe(1u);
            expect(delivered.size()).toBe(1u);
            expect(delivered[0].can_id).toBe(0x123u);
            expect(delivered[0].route_flags).toBe(0);
            expect(delivered[0].payload[1]).toBe(0xAD);
        });

        it("gives back as an echo what it sent, CAN FD flags included", []() {
            writeFrame(0x200, 64, FRAME_FLAG_FD | FRAME_FLAG_BRS);

            FakeTwai_FinishFrame(true);
            drain();

            expect(delivered.size()).toBe(1u);
            expect(delivered[0].route_flags).toBe(FRAME_ROUTE_FLAG_ECHO);
            expect(delivered[0].payload_length).toBe(64);
            expect(delivered[0].frame_flags & (FRAME_FLAG_FD | FRAME_FLAG_BRS)).toBe(FRAME_FLAG_FD | FRAME_FLAG_BRS);
        });

        it("gives no echo of a frame that never made it to the bus", []() {
            writeFrame(0x200);

            FakeTwai_FinishFrame(false);
            drain();

            expect(delivered.size()).toBe(0u);
        });

        it("refuses a frame when every slot is taken, until one is sent", []() {
            uint32_t written = writeUntilRefused();

            FakeTwai_FinishFrame(true);

            drain();

            expect(written).toBe((uint32_t)TX_SLOTS);
            expect(writeFrame(0x300)).toBeTruthy();
            expect(writeFrame(0x301)).toBeFalsy();
        });

        it("keeps every echo when received frames fill the queue", []() {
            uint32_t written = writeUntilRefused();
            uint32_t dropped = TwaiAdapter_FramesDropped();

            receiveFrames(RX_QUEUE_DEPTH + 10);
            finishFrames(written);
            drain();

            expect(TwaiAdapter_FramesDropped() - dropped).toBe(10u);
            expect(delivered.size()).toBe((size_t)RX_QUEUE_DEPTH + TX_SLOTS);
            expect(delivered.back().route_flags).toBe(FRAME_ROUTE_FLAG_ECHO);
        });

        it("accepts no more frames while their echoes wait to be read", []() {
            finishFrames(writeUntilRefused());

            bool accepted = writeFrame(0x300);
            drain();

            expect(accepted).toBeFalsy();
            expect(writeFrame(0x300)).toBeTruthy();
        });
    });

    describe("bus-off", []() {
        beforeEach(resetBus);

        it("restarts the bus once its restart time has passed", []() {
            FakeTwai_BusOff();
            TwaiAdapter_Tick(NOW_US);
            uint64_t wake_us = TwaiAdapter_NextWakeUs();
            uint32_t before = FakeTwai_Recoveries();

            TwaiAdapter_Tick(wake_us);

            expect(wake_us).toBe((uint64_t)NOW_US + DEFAULT_RESTART_US);
            expect(FakeTwai_Recoveries() - before).toBe(1u);
            expect(TwaiAdapter_NextWakeUs()).toBe(0u);
        });

        it("restarts again when the bus falls right after recovering", []() {
            uint32_t before = FakeTwai_Recoveries();
            FakeTwai_BusOff();
            TwaiAdapter_Tick(NOW_US);
            TwaiAdapter_Tick(NOW_US + DEFAULT_RESTART_US);

            FakeTwai_BecomeActive();
            FakeTwai_BusOff();
            TwaiAdapter_Tick(NOW_US + 2 * DEFAULT_RESTART_US);
            TwaiAdapter_Tick(NOW_US + 3 * DEFAULT_RESTART_US);

            expect(FakeTwai_Recoveries() - before).toBe(2u);
        });

        it("stays off with a restart time of zero", []() {
            uint32_t before = FakeTwai_Recoveries();
            configure(restartRequest(0));

            FakeTwai_BusOff();
            TwaiAdapter_Tick(NOW_US);

            expect(TwaiAdapter_NextWakeUs()).toBe(0u);
            expect(FakeTwai_Recoveries()).toBe(before);
            expect(effectiveSettings().can_state).toBe(INTERFACE_STATE_BUS_OFF);
        });

        it("frees the slot of the frame it caught in flight", []() {
            writeFrame(0x100);
            FakeTwai_BusOff();
            FakeTwai_BecomeActive();
            writeFrame(0x101);

            FakeTwai_FinishFrame(true);
            drain();

            expect(writeUntilRefused()).toBe((uint32_t)TX_SLOTS);
        });
    });

    describe("configuration", []() {
        beforeEach(resetBus);

        it("applies a bitrate and reports the one the clock can make", []() {
            bool applied = configure(bitrateRequest(300000));

            expect(applied).toBeTruthy();
            expect(FakeTwai_Config()->bit_timing.bitrate).toBe(300000u);
            expect(effectiveSettings().bitrate).toBe(299625u);
        });

        it("keeps the CAN FD data phase while the bitrate changes", []() {
            configure(bitrateRequest(250000));

            expect(FakeTwai_Config()->data_timing.bitrate).toBe(2000000u);
        });

        it("goes back to the previous settings when the controller refuses", []() {
            bool applied = configure(bitrateRequest(FAKE_TWAI_REFUSED_BITRATE));

            expect(applied).toBeFalsy();
            expect(std::string(detail)).toBe("the CAN controller cannot run at these settings");
            expect(effectiveSettings().bitrate).toBe(500000u);
            expect(FakeTwai_IsEnabled()).toBeTruthy();
        });

        it("takes the link down and stops sending", []() {
            configure(linkRequest(false));

            expect(FakeTwai_IsEnabled()).toBeFalsy();
            expect(effectiveSettings().can_state).toBe(INTERFACE_STATE_STOPPED);
            expect(writeFrame(0x100)).toBeFalsy();
        });

        it("brings a bus-off bus back to life", []() {
            configure(restartRequest(0));
            FakeTwai_BusOff();

            configure(linkRequest(true));

            expect(effectiveSettings().can_state).toBe(INTERFACE_STATE_ERROR_ACTIVE);
            expect(writeFrame(0x100)).toBeTruthy();
        });

        it("starts listening only when the firmware says so", []() {
            expect(opened_listening_only).toBeTruthy();
        });

        it("sends nothing while listening only", []() {
            configure(modeRequest(INTERFACE_CTRLMODE_LISTEN_ONLY));

            expect(writeFrame(0x100)).toBeFalsy();
        });

        it("sends once and listens only when asked to", []() {
            configure(modeRequest(INTERFACE_CTRLMODE_ONE_SHOT | INTERFACE_CTRLMODE_LISTEN_ONLY));

            expect(FakeTwai_Config()->fail_retry_cnt).toBe(0);
            expect((bool)FakeTwai_Config()->flags.enable_listen_only).toBeTruthy();
        });

        it("frees the slots of the frames it dropped", []() {
            writeUntilRefused();

            configure(bitrateRequest(250000));

            expect(writeUntilRefused()).toBe((uint32_t)TX_SLOTS);
        });
    });
});

extern "C" void Wakeup_Signal(void)
{
    wakeups++;
}

static void resetBus()
{
    static bool opened = false;

    if (!opened) {
        FakeTwai_Reset();
        opened = TwaiAdapter_Open(&bus, 1);
        opened_listening_only = FakeTwai_Config()->flags.enable_listen_only;
    }
    configure(initialSettings());
    drain();
    delivered.clear();
    wakeups = 0;
    detail[0] = '\0';
}

static InterfaceSettings initialSettings()
{
    InterfaceSettings initial = {};

    initial.fields = INTERFACE_FIELD_BITRATE | INTERFACE_FIELD_CTRLMODE | INTERFACE_FIELD_RESTART_MS | INTERFACE_FIELD_LINK;
    initial.bitrate = bus.bitrate;
    initial.ctrlmode_mask = INTERFACE_CTRLMODES_KNOWN;
    initial.ctrlmode_flags = INTERFACE_CTRLMODE_FD;
    initial.restart_ms = DEFAULT_RESTART_US / 1000;
    initial.link_up = true;

    return initial;
}

static bool writeFrame(uint32_t can_id, uint8_t length, uint8_t flags)
{
    CanPort *port = TwaiAdapter_Port();
    FrameMessage frame = {};

    frame.can_id = can_id;
    frame.payload_length = length;
    frame.frame_flags = flags;

    return port->write_frame(port->context, 0, &frame);
}

static uint32_t writeUntilRefused()
{
    uint32_t written = 0;

    while (writeFrame(0x400 + written)) {
        written++;
    }

    return written;
}

static void finishFrames(uint32_t count)
{
    uint32_t i;

    for(i=0; i<count; i++) {
        FakeTwai_FinishFrame(true);
    }
}

static void receiveFrames(uint32_t count)
{
    twai_frame_t frame = {};
    uint8_t payload[1] = {};
    uint32_t i;

    frame.header.id = 0x123;
    frame.buffer = payload;
    for(i=0; i<count; i++) {
        FakeTwai_ReceiveFrame(&frame);
    }
}

static void drain()
{
    CanEvents events = { nullptr, collectFrame };

    TwaiAdapter_Drain(&events);
}

static bool configure(const InterfaceSettings &requested)
{
    CanPort *port = TwaiAdapter_Port();

    return port->configure(port->context, 0, &requested, detail);
}

static InterfaceSettings effectiveSettings()
{
    CanPort *port = TwaiAdapter_Port();
    InterfaceSettings effective = {};

    port->query(port->context, 0, &effective);

    return effective;
}

static InterfaceSettings bitrateRequest(uint32_t bitrate)
{
    InterfaceSettings requested = {};

    requested.fields = INTERFACE_FIELD_BITRATE;
    requested.bitrate = bitrate;

    return requested;
}

static InterfaceSettings linkRequest(bool up)
{
    InterfaceSettings requested = {};

    requested.fields = INTERFACE_FIELD_LINK;
    requested.link_up = up;

    return requested;
}

static InterfaceSettings restartRequest(uint32_t restart_ms)
{
    InterfaceSettings requested = {};

    requested.fields = INTERFACE_FIELD_RESTART_MS;
    requested.restart_ms = restart_ms;

    return requested;
}

static InterfaceSettings modeRequest(uint32_t ctrlmode)
{
    InterfaceSettings requested = {};

    requested.fields = INTERFACE_FIELD_CTRLMODE;
    requested.ctrlmode_mask = ctrlmode;
    requested.ctrlmode_flags = ctrlmode;

    return requested;
}

static bool collectFrame(void *context, uint8_t interface_index, const FrameMessage *frame)
{
    delivered.push_back(*frame);

    return true;
}
