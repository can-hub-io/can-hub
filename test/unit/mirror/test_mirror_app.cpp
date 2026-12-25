#include <cest>

#include <cstdio>
#include <cstring>

extern "C" {
#include "can_port_mock.h"
#include "mirror/mirror_app.h"
#include "protocol/frame_message.h"
#include "protocol/hello_message.h"
#include "protocol/list_message.h"
#include "protocol/message_header.h"
#include "protocol/open_message.h"
#include "transport_port_mock.h"
}

#define TEST_INTERFACE_ID 7
#define CONTROL_AT_US 1000
#define LOST_AT_US 2000000
#define INTERFACE_RETRY_DUE_US ((uint64_t)MIRROR_INTERFACE_RETRY_MS * 1000 + CONTROL_AT_US)

static MirrorApp mirror;
static TransportPortMock hub;
static CanPortMock can;
static TransportEvents hub_events;

static void connect();
static void connectByName(const char *name);
static void feedOpenAck(uint8_t status, uint8_t channel);
static void feedListReply(uint8_t flags, const char *agent, const char *iface, uint32_t interface_id);
static void feedHubFrame(uint8_t channel, uint32_t can_id, uint8_t byte0, uint8_t byte1);
static void feedHubError();
static uint64_t retryAtUs(void);
static bool waitsAtMostTheInitialDelay(void);
static void loseHub(uint64_t now_us);
static void pumpByName(const char *name);
static bool sendLocalFrame(uint32_t can_id, uint8_t byte0);
static void decodeSentHello(uint8_t slot, HelloMessage *hello);
static void decodeSentOpen(uint8_t slot, OpenMessage *open);
static uint8_t sentMessageType(uint8_t slot);
static void decodeSentFrame(FrameMessage *frame);

describe("mirror_app", []() {
    beforeEach([]() {
        TransportPortMock_Reset(&hub);
        CanPortMock_Reset(&can);
        MirrorApp_Init(&mirror, &hub.port, &can.port, TEST_INTERFACE_ID, nullptr);
        hub_events = MirrorApp_TransportEvents(&mirror);
    });

    it("says HELLO with no name once the name is cleared", []() {
        HelloMessage hello;

        MirrorApp_SetName(&mirror, "bridge");
        MirrorApp_SetName(&mirror, NULL);

        connect();
        decodeSentHello(0, &hello);

        expect((const char *)hello.name).toBe("");
    });

    it("sends HELLO then OPEN with want-write on connect", []() {
        OpenMessage open;

        connect();
        decodeSentOpen(1, &open);

        expect(hub.control_count).toBe(2);
        expect(open.interface_id).toBe((uint32_t)TEST_INTERFACE_ID);
        expect((open.flags & OPEN_FLAG_WANT_WRITE) != 0).toBe(true);
    });

    it("asks for the bus error frames when it opens", []() {
        OpenMessage open;

        connect();
        decodeSentOpen(1, &open);

        expect((open.flags & OPEN_FLAG_ERROR_FRAMES) != 0).toBe(true);
    });

    it("keeps asking for the bus error frames when it retries read-only", []() {
        OpenMessage retry;

        connect();

        feedOpenAck(OPEN_STATUS_WRITE_DENIED, 0);
        decodeSentOpen(2, &retry);

        expect((retry.flags & OPEN_FLAG_ERROR_FRAMES) != 0).toBe(true);
    });

    it("enters pumping with write granted on OPEN_ACK ok", []() {
        connect();

        feedOpenAck(OPEN_STATUS_OK, 5);

        expect(MirrorApp_State(&mirror)).toBe((uint8_t)kMIRROR_PUMPING);
        expect(MirrorApp_CanWrite(&mirror)).toBe(true);
    });

    it("writes hub frames to the local can port while pumping", []() {
        connect();
        feedOpenAck(OPEN_STATUS_OK, 5);

        feedHubFrame(5, 0x123, 0xDE, 0xAD);

        expect(can.write_count).toBe(1);
        expect(can.last_interface_index).toBe((uint8_t)0);
        expect(can.last_frame.can_id).toBe((uint32_t)0x123);
        expect(can.last_frame.payload[0]).toBe((uint8_t)0xDE);
        expect(can.last_frame.payload[1]).toBe((uint8_t)0xAD);
    });

    it("forwards local can frames to the hub on the open channel", []() {
        FrameMessage frame;

        connect();
        feedOpenAck(OPEN_STATUS_OK, 5);

        sendLocalFrame(0x321, 0xBE);
        decodeSentFrame(&frame);

        expect(hub.frame_count).toBe(1);
        expect(frame.channel).toBe((uint8_t)5);
        expect(frame.can_id).toBe((uint32_t)0x321);
    });

    it("keeps a local frame the hub has no room for on a reliable channel only", []() {
        bool lossy_taken;
        bool reliable_taken;

        connect();
        feedOpenAck(OPEN_STATUS_OK, 5);
        hub.frame_result = false;

        lossy_taken = sendLocalFrame(0x321, 0xBE);
        MirrorApp_SetReliable(&mirror, true);
        reliable_taken = sendLocalFrame(0x321, 0xBE);

        expect(lossy_taken).toBe(true);
        expect(reliable_taken).toBe(false);
    });

    it("drops local can frames before the channel is open", []() {
        connect();

        sendLocalFrame(0x321, 0xBE);

        expect(hub.frame_count).toBe(0);
    });

    it("retries the open without want-write when write is denied", []() {
        OpenMessage retry;

        connect();

        feedOpenAck(OPEN_STATUS_WRITE_DENIED, 0);
        decodeSentOpen(2, &retry);

        expect(hub.control_count).toBe(3);
        expect((retry.flags & OPEN_FLAG_WANT_WRITE) != 0).toBe(false);
    });

    it("pumps read-only after the retry and keeps local frames off the hub", []() {
        connect();
        feedOpenAck(OPEN_STATUS_WRITE_DENIED, 0);
        feedOpenAck(OPEN_STATUS_OK, 6);

        sendLocalFrame(0x321, 0xBE);

        expect(MirrorApp_State(&mirror)).toBe((uint8_t)kMIRROR_PUMPING);
        expect(MirrorApp_CanWrite(&mirror)).toBe(false);
        expect(hub.frame_count).toBe(0);
    });

    it("keeps the reliable flag when it retries read-only", []() {
        OpenMessage retry;

        MirrorApp_SetReliable(&mirror, true);
        connect();

        feedOpenAck(OPEN_STATUS_WRITE_DENIED, 0);
        decodeSentOpen(2, &retry);

        expect((retry.flags & OPEN_FLAG_WANT_WRITE) != 0).toBe(false);
        expect((retry.flags & OPEN_FLAG_RELIABLE) != 0).toBe(true);
    });

    it("makes the read-only channel reliable once it opens", []() {
        MirrorApp_SetReliable(&mirror, true);
        connect();
        feedOpenAck(OPEN_STATUS_WRITE_DENIED, 0);

        feedOpenAck(OPEN_STATUS_OK, 6);

        expect(hub.channel_mode_count).toBe((uint32_t)1);
        expect(hub.last_channel_mode_channel).toBe((uint8_t)6);
        expect(hub.last_channel_mode_reliable).toBe(true);
    });

    it("fails on a rejected open", []() {
        connect();

        feedOpenAck(OPEN_STATUS_REJECTED, 0);

        expect(MirrorApp_State(&mirror)).toBe((uint8_t)kMIRROR_FAILED);
    });

    it("fails when a mirror opened by id loses the hub", []() {
        connect();
        feedOpenAck(OPEN_STATUS_OK, 5);

        loseHub(LOST_AT_US);

        expect(MirrorApp_State(&mirror)).toBe((uint8_t)kMIRROR_FAILED);
    });

    it("keeps going on a hub error message, the disconnect that follows decides", []() {
        connect();

        feedHubError();

        expect(MirrorApp_State(&mirror)).toBe((uint8_t)kMIRROR_OPENING);
    });

    it("fails when the hub denies reading the interface", []() {
        connectByName("truck42/can0");
        feedListReply(0, "truck42", "can0", TEST_INTERFACE_ID);

        feedOpenAck(OPEN_STATUS_READ_DENIED, 0);

        expect(MirrorApp_State(&mirror)).toBe((uint8_t)kMIRROR_FAILED);
    });

    it("connects to the hub on its first tick", []() {
        MirrorApp_Tick(&mirror, 0);

        expect(hub.connect_calls).toBe(1);
        expect(MirrorApp_State(&mirror)).toBe((uint8_t)kMIRROR_CONNECTING);
    });

    it("retries a first connection that fails, even when opened by id", []() {
        hub.connect_result = false;

        MirrorApp_Tick(&mirror, 0);

        expect(MirrorApp_State(&mirror)).toBe((uint8_t)kMIRROR_DISCONNECTED);
        expect(waitsAtMostTheInitialDelay()).toBe(true);
    });

    it("waits out the backoff before reconnecting a lost hub", []() {
        pumpByName("truck42/can0");
        loseHub(LOST_AT_US);

        MirrorApp_Tick(&mirror, retryAtUs() - 1);

        expect(MirrorApp_State(&mirror)).toBe((uint8_t)kMIRROR_DISCONNECTED);
        expect(hub.connect_calls).toBe(0);
    });

    it("reconnects a lost hub once the backoff elapses", []() {
        pumpByName("truck42/can0");
        loseHub(LOST_AT_US);

        MirrorApp_Tick(&mirror, retryAtUs());

        expect(hub.connect_calls).toBe(1);
        expect(MirrorApp_State(&mirror)).toBe((uint8_t)kMIRROR_CONNECTING);
    });

    it("keeps local frames off the hub while it is lost", []() {
        pumpByName("truck42/can0");

        loseHub(LOST_AT_US);
        sendLocalFrame(0x321, 0xBE);

        expect(hub.frame_count).toBe(0);
    });

    it("lists the name again and reopens it after reconnecting", []() {
        pumpByName("truck42/can0");
        loseHub(LOST_AT_US);
        MirrorApp_Tick(&mirror, retryAtUs());
        connect();

        feedListReply(0, "truck42", "can0", TEST_INTERFACE_ID);
        feedOpenAck(OPEN_STATUS_OK, 3);

        expect(sentMessageType(4)).toBe((uint8_t)kMESSAGE_TYPE_LIST);
        expect(MirrorApp_State(&mirror)).toBe((uint8_t)kMIRROR_PUMPING);
        expect(MirrorApp_CanWrite(&mirror)).toBe(true);
    });

    it("starts the backoff over once it pumps again", []() {
        pumpByName("truck42/can0");
        loseHub(LOST_AT_US);
        MirrorApp_Tick(&mirror, retryAtUs());
        connect();
        feedListReply(0, "truck42", "can0", TEST_INTERFACE_ID);
        feedOpenAck(OPEN_STATUS_OK, 3);

        loseHub(LOST_AT_US * 2);

        expect(waitsAtMostTheInitialDelay()).toBe(true);
    });

    it("waits for an interface the hub does not list yet", []() {
        connectByName("truck42/can9");

        feedListReply(0, "truck42", "can0", TEST_INTERFACE_ID);

        expect(MirrorApp_State(&mirror)).toBe((uint8_t)kMIRROR_AWAITING_INTERFACE);
    });

    it("lists again for a missing interface once the retry period elapses", []() {
        connectByName("truck42/can9");
        feedListReply(0, "truck42", "can0", TEST_INTERFACE_ID);

        MirrorApp_Tick(&mirror, INTERFACE_RETRY_DUE_US);

        expect(sentMessageType(2)).toBe((uint8_t)kMESSAGE_TYPE_LIST);
        expect(MirrorApp_State(&mirror)).toBe((uint8_t)kMIRROR_RESOLVING);
    });

    it("waits for a named interface whose open the hub rejects", []() {
        connectByName("truck42/can0");
        feedListReply(0, "truck42", "can0", TEST_INTERFACE_ID);

        feedOpenAck(OPEN_STATUS_REJECTED, 0);

        expect(MirrorApp_State(&mirror)).toBe((uint8_t)kMIRROR_AWAITING_INTERFACE);
    });

    it("resolves a namespaced name via LIST then opens", []() {
        OpenMessage open;

        connectByName("truck42/can0");

        feedListReply(0, "truck42", "can0", TEST_INTERFACE_ID);
        decodeSentOpen(2, &open);

        expect(sentMessageType(1)).toBe((uint8_t)kMESSAGE_TYPE_LIST);
        expect(sentMessageType(2)).toBe((uint8_t)kMESSAGE_TYPE_OPEN);
        expect(open.interface_id).toBe((uint32_t)TEST_INTERFACE_ID);
    });

    it("pumps once the open of a resolved name succeeds", []() {
        connectByName("truck42/can0");
        feedListReply(0, "truck42", "can0", TEST_INTERFACE_ID);

        feedOpenAck(OPEN_STATUS_OK, 5);

        expect(MirrorApp_State(&mirror)).toBe((uint8_t)kMIRROR_PUMPING);
    });

    it("paginates LIST until the name is found", []() {
        connectByName("truck42/can1");
        feedListReply(LIST_REPLY_FLAG_MORE, "truck42", "can0", 5);

        feedListReply(0, "truck42", "can1", TEST_INTERFACE_ID);
        feedOpenAck(OPEN_STATUS_OK, 5);

        expect(MirrorApp_State(&mirror)).toBe((uint8_t)kMIRROR_PUMPING);
    });

});

static void connect()
{
    hub_events.on_connected(hub_events.context);
}

static void connectByName(const char *name)
{
    MirrorApp_Init(&mirror, &hub.port, &can.port, 0, name);
    hub_events.on_connected(hub_events.context);
}

static void feedListReply(uint8_t flags, const char *agent, const char *iface, uint32_t interface_id)
{
    ListReplyMessage reply;
    uint8_t wire[256];
    size_t size;

    memset(&reply, 0, sizeof(reply));
    reply.count = 1;
    reply.flags = flags;
    reply.entries[0].interface_id = interface_id;
    snprintf(reply.entries[0].agent_name, REGISTER_AGENT_NAME_SIZE, "%s", agent);
    snprintf(reply.entries[0].interface_name, REGISTER_INTERFACE_NAME_SIZE, "%s", iface);
    size = ListReplyMessage_Encode(&reply, wire, sizeof(wire));
    hub_events.on_control(hub_events.context, wire, size, CONTROL_AT_US);
}

static void feedOpenAck(uint8_t status, uint8_t channel)
{
    OpenAckMessage ack = { status, channel, TEST_INTERFACE_ID };
    uint8_t wire[64];
    size_t size = OpenAckMessage_Encode(&ack, wire, sizeof(wire));

    hub_events.on_control(hub_events.context, wire, size, CONTROL_AT_US);
}

static void feedHubFrame(uint8_t channel, uint32_t can_id, uint8_t byte0, uint8_t byte1)
{
    FrameMessage frame;
    uint8_t wire[128];
    size_t size;

    memset(&frame, 0, sizeof(frame));
    frame.channel = channel;
    frame.can_id = can_id;
    frame.payload_length = 2;
    frame.payload[0] = byte0;
    frame.payload[1] = byte1;
    size = FrameMessage_Encode(&frame, wire, sizeof(wire));
    hub_events.on_frame(hub_events.context, wire, size);
}

static void feedHubError()
{
    MessageHeader header = { kMESSAGE_TYPE_ERROR, 0, 0 };
    uint8_t wire[8];
    size_t size = MessageHeader_Encode(&header, wire, sizeof(wire));

    hub_events.on_control(hub_events.context, wire, size, CONTROL_AT_US);
}

static void loseHub(uint64_t now_us)
{
    hub_events.on_disconnected(hub_events.context, now_us);
}

static void pumpByName(const char *name)
{
    char agent[REGISTER_AGENT_NAME_SIZE];
    char iface[REGISTER_INTERFACE_NAME_SIZE];

    InterfaceName_Split(name, agent, iface);
    connectByName(name);
    feedListReply(0, agent, iface, TEST_INTERFACE_ID);
    feedOpenAck(OPEN_STATUS_OK, 5);
}

static bool sendLocalFrame(uint32_t can_id, uint8_t byte0)
{
    FrameMessage frame;

    memset(&frame, 0, sizeof(frame));
    frame.can_id = can_id;
    frame.payload_length = 1;
    frame.payload[0] = byte0;

    return MirrorApp_OnCanFrame(&mirror, &frame);
}

static void decodeSentOpen(uint8_t slot, OpenMessage *open)
{
    MessageHeader header;

    MessageHeader_Decode(&header, hub.control_log[slot], hub.control_sizes[slot]);
    OpenMessage_Decode(open, hub.control_log[slot] + MESSAGE_HEADER_SIZE, header.length);
}

static uint8_t sentMessageType(uint8_t slot)
{
    MessageHeader header;

    MessageHeader_Decode(&header, hub.control_log[slot], hub.control_sizes[slot]);

    return header.type;
}

static void decodeSentFrame(FrameMessage *frame)
{
    MessageHeader header;

    MessageHeader_Decode(&header, hub.last_frame, hub.last_frame_size);
    FrameMessage_Decode(frame, hub.last_frame + MESSAGE_HEADER_SIZE, header.length);
}

static void decodeSentHello(uint8_t slot, HelloMessage *hello)
{
    MessageHeader header;

    MessageHeader_Decode(&header, hub.control_log[slot], hub.control_sizes[slot]);
    HelloMessage_Decode(hello, hub.control_log[slot] + MESSAGE_HEADER_SIZE, header.length);
}

static uint64_t retryAtUs(void)
{
    return LOST_AT_US + (uint64_t)MirrorApp_PendingReconnectDelayMs(&mirror) * 1000;
}

static bool waitsAtMostTheInitialDelay(void)
{
    uint32_t delay_ms = MirrorApp_PendingReconnectDelayMs(&mirror);

    return delay_ms > 0 && delay_ms <= RECONNECT_DEFAULT_INITIAL_DELAY_MS;
}
