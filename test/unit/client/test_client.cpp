#include <cest>

#include <cstdio>
#include <cstring>

extern "C" {
#include "client/client.h"
#include "protocol/frame_message.h"
#include "protocol/interface_status_message.h"
#include "protocol/list_message.h"
#include "protocol/hello_message.h"
#include "protocol/ifconfig_message.h"
#include "protocol/message_header.h"
#include "protocol/open_message.h"
#include "protocol/subscribe_message.h"
#include "protocol/txn_message.h"
#include "protocol/txn_steps_message.h"
#include "transport_port_mock.h"
}

#define TEST_INTERFACE_ID 7
#define TXN_CHANNEL 5
#define TXN_ID 9
#define TXN_WINDOW (48 * 1024)

static Client client;
static TransportPortMock hub;
static TransportEvents hub_events;
static ListReplyMessage last_list_reply;
static int list_reply_count;
static uint8_t last_open_status;
static uint8_t last_open_channel;
static uint32_t last_open_interface_id;
static int open_result_count;
static FrameMessage last_frame;
static int frame_count;
static uint16_t last_error_code;
static char last_error_detail[ERROR_DETAIL_SIZE];
static int error_count;
static int disconnect_count;
static ConfigureReplyMessage last_configure_reply;
static int configure_reply_count;
static TxnRosterReportMessage last_roster_report;
static int roster_report_count;

static ClientEvents clientEvents();
static void resetCallbackLog();
static void connect();
static void feedListReply(uint8_t flags, const char *agent, const char *iface, uint32_t interface_id);
static void feedOpenAck(uint8_t status, uint8_t channel);
static void feedPaceRate(uint8_t channel, uint32_t rate, uint64_t now_us);
static void feedHubFrame(uint8_t channel, uint32_t can_id, uint8_t byte0);
static void feedHubError(uint16_t code, const char *detail);
static uint8_t sentMessageType(uint8_t slot);
static void decodeSentHello(uint8_t slot, HelloMessage *hello);
static void decodeSentOpen(uint8_t slot, OpenMessage *open);
static void decodeSentList(uint8_t slot, ListMessage *list);
static void decodeSentSubscribe(uint8_t slot, SubscribeMessage *subscribe);
static void decodeSentFrame(FrameMessage *frame);
static void onListReply(void *context, const ListReplyMessage *reply);
static void onOpenResult(void *context, uint8_t status, uint8_t channel, uint32_t interface_id);
static void onFrame(void *context, const FrameMessage *frame);
static void onError(void *context, uint16_t code, const char *detail);
static void onDisconnected(void *context);
static void onConfigureReply(void *context, const ConfigureReplyMessage *reply);
static void onRosterReport(void *context, const TxnRosterReportMessage *report);
static void decodeSentConfigure(uint8_t slot, ConfigureMessage *configure);
static void feedConfigureReply(uint8_t status);
static InterfaceSettings bitrateSettings(void);
static void openReliable(void);
static void feedTxnBeginAck(uint8_t status);
static void feedRosterReport(uint16_t txn_id, uint32_t seq, uint64_t seen_bitmap);
static void feedLeased(bool leased);
static TxnStep classicStep(uint32_t can_id);
static uint8_t lastFrameType(void);

describe("client", []() {
    beforeEach([]() {
        ClientEvents events = clientEvents();

        TransportPortMock_Reset(&hub);
        resetCallbackLog();
        Client_Init(&client, &hub.port, &events);
        hub_events = Client_TransportEvents(&client);
    });

    it("says HELLO with no name once the name is cleared", []() {
        HelloMessage hello;

        Client_SetName(&client, "bridge");
        Client_SetName(&client, NULL);

        connect();
        decodeSentHello(0, &hello);

        expect((const char *)hello.name).toBe("");
    });

    it("sends HELLO on connect", []() {
        connect();

        expect(hub.control_count).toBe(1);
        expect(sentMessageType(0)).toBe((uint8_t)kMESSAGE_TYPE_HELLO);
        expect(Client_State(&client)).toBe((uint8_t)kCLIENT_READY);
    });

    it("runs a list requested before connect after HELLO", []() {
        ListMessage list;

        Client_RequestList(&client, 0);

        connect();
        decodeSentList(1, &list);

        expect(hub.control_count).toBe(2);
        expect(sentMessageType(1)).toBe((uint8_t)kMESSAGE_TYPE_LIST);
        expect(list.offset).toBe((uint16_t)0);
    });

    it("emits list replies to the consumer", []() {
        Client_RequestList(&client, 0);
        connect();

        feedListReply(0, "truck42", "can0", TEST_INTERFACE_ID);

        expect(list_reply_count).toBe(1);
        expect(last_list_reply.count).toBe((uint8_t)1);
        expect(last_list_reply.entries[0].interface_id).toBe((uint32_t)TEST_INTERFACE_ID);
    });

    it("opens by id after connect", []() {
        OpenMessage open;

        Client_OpenById(&client, TEST_INTERFACE_ID, OPEN_FLAG_WANT_WRITE);

        connect();
        decodeSentOpen(1, &open);

        expect(sentMessageType(1)).toBe((uint8_t)kMESSAGE_TYPE_OPEN);
        expect(open.interface_id).toBe((uint32_t)TEST_INTERFACE_ID);
        expect((open.flags & OPEN_FLAG_WANT_WRITE) != 0).toBe(true);
    });

    it("reports the channel and enters open on OPEN_ACK ok", []() {
        Client_OpenById(&client, TEST_INTERFACE_ID, 0);
        connect();

        feedOpenAck(OPEN_STATUS_OK, 5);

        expect(open_result_count).toBe(1);
        expect(last_open_status).toBe((uint8_t)OPEN_STATUS_OK);
        expect(last_open_channel).toBe((uint8_t)5);
        expect(Client_State(&client)).toBe((uint8_t)kCLIENT_OPEN);
        expect(Client_Channel(&client)).toBe((uint8_t)5);
    });

    it("reports a rejected open and returns to ready", []() {
        Client_OpenById(&client, TEST_INTERFACE_ID, 0);
        connect();

        feedOpenAck(OPEN_STATUS_REJECTED, 0);

        expect(open_result_count).toBe(1);
        expect(last_open_status).toBe((uint8_t)OPEN_STATUS_REJECTED);
        expect(Client_State(&client)).toBe((uint8_t)kCLIENT_READY);
    });

    it("resolves a namespaced name via LIST then opens", []() {
        OpenMessage open;

        Client_OpenByName(&client, "truck42/can0", 0);
        connect();

        feedListReply(0, "truck42", "can0", TEST_INTERFACE_ID);
        decodeSentOpen(2, &open);

        expect(sentMessageType(1)).toBe((uint8_t)kMESSAGE_TYPE_LIST);
        expect(sentMessageType(2)).toBe((uint8_t)kMESSAGE_TYPE_OPEN);
        expect(open.interface_id).toBe((uint32_t)TEST_INTERFACE_ID);
    });

    it("asks for the next LIST page while the name is not found", []() {
        ListMessage second_page;

        Client_OpenByName(&client, "truck42/can1", 0);
        connect();

        feedListReply(LIST_REPLY_FLAG_MORE, "truck42", "can0", 5);
        decodeSentList(2, &second_page);

        expect(second_page.offset).toBe((uint16_t)1);
    });

    it("opens the name it finds on a later LIST page", []() {
        Client_OpenByName(&client, "truck42/can1", 0);
        connect();
        feedListReply(LIST_REPLY_FLAG_MORE, "truck42", "can0", 5);

        feedListReply(0, "truck42", "can1", TEST_INTERFACE_ID);
        feedOpenAck(OPEN_STATUS_OK, 3);

        expect(Client_State(&client)).toBe((uint8_t)kCLIENT_OPEN);
    });

    it("reports not-found when resolution exhausts the catalogue", []() {
        Client_OpenByName(&client, "truck42/can9", 0);
        connect();

        feedListReply(0, "truck42", "can0", TEST_INTERFACE_ID);

        expect(error_count).toBe(1);
        expect(last_error_code).toBe((uint16_t)CLIENT_ERROR_INTERFACE_NOT_FOUND);
        expect(strcmp(last_error_detail, "truck42/can9") == 0).toBe(true);
        expect(Client_State(&client)).toBe((uint8_t)kCLIENT_READY);
    });

    it("sends the stored filters after the open succeeds", []() {
        CanFilter filter = { 0x123, 0x7FF };
        SubscribeMessage subscribe;

        Client_SetFilters(&client, &filter, 1);
        Client_OpenById(&client, TEST_INTERFACE_ID, 0);
        connect();

        feedOpenAck(OPEN_STATUS_OK, 5);
        decodeSentSubscribe(2, &subscribe);

        expect(sentMessageType(2)).toBe((uint8_t)kMESSAGE_TYPE_SUBSCRIBE);
        expect(subscribe.channel).toBe((uint8_t)5);
        expect(subscribe.filter_count).toBe((uint8_t)1);
        expect(subscribe.filters[0].can_id).toBe((uint32_t)0x123);
    });

    it("stamps the open channel on sent frames", []() {
        FrameMessage frame;
        FrameMessage sent;

        Client_OpenById(&client, TEST_INTERFACE_ID, OPEN_FLAG_WANT_WRITE);
        connect();
        feedOpenAck(OPEN_STATUS_OK, 9);
        memset(&frame, 0, sizeof(frame));
        frame.can_id = 0x321;
        frame.payload_length = 1;
        frame.payload[0] = 0xBE;

        Client_SendFrame(&client, &frame, 0);
        decodeSentFrame(&sent);

        expect(hub.frame_count).toBe(1);
        expect(sent.channel).toBe((uint8_t)9);
        expect(sent.can_id).toBe((uint32_t)0x321);
    });

    it("paces writes to the relayed rate, reporting the dropped excess", []() {
        FrameMessage frame;
        int rate_limited = 0;
        int i;

        Client_OpenById(&client, TEST_INTERFACE_ID, OPEN_FLAG_WANT_WRITE);
        connect();
        feedOpenAck(OPEN_STATUS_OK, 9);
        feedPaceRate(9, 100000, 1000);

        memset(&frame, 0, sizeof(frame));
        frame.can_id = 0x321;
        frame.payload_length = 64;
        frame.frame_flags = FRAME_FLAG_FD;

        for(i=0; i<16; i++) {
            if (Client_SendFrame(&client, &frame, 1000) == kCLIENT_SEND_RATE_LIMITED) {
                rate_limited++;
            }
        }

        expect(hub.frame_count > 0).toBe(true);
        expect(hub.frame_count < 16).toBe(true);
        expect(rate_limited > 0).toBe(true);
    });

    it("counts every frame the pacer dropped", []() {
        FrameMessage frame;
        uint64_t dropped;
        int i;

        Client_OpenById(&client, TEST_INTERFACE_ID, OPEN_FLAG_WANT_WRITE);
        connect();
        feedOpenAck(OPEN_STATUS_OK, 9);
        feedPaceRate(9, 100000, 1000);

        memset(&frame, 0, sizeof(frame));
        frame.can_id = 0x321;
        frame.payload_length = 64;
        frame.frame_flags = FRAME_FLAG_FD;

        for(i=0; i<16; i++) {
            Client_SendFrame(&client, &frame, 1000);
        }
        dropped = Client_FramesPacedDropped(&client);

        expect(dropped).toBe((uint64_t)(16 - hub.frame_count));
    });

    it("reports a sent frame as sent", []() {
        FrameMessage frame;
        TCLIENT_SEND_RESULT result;

        Client_OpenById(&client, TEST_INTERFACE_ID, OPEN_FLAG_WANT_WRITE);
        connect();
        feedOpenAck(OPEN_STATUS_OK, 9);
        memset(&frame, 0, sizeof(frame));

        result = Client_SendFrame(&client, &frame, 0);

        expect(result).toBe(kCLIENT_SEND_SENT);
    });

    it("tells a full send buffer apart from a channel that cannot send", []() {
        FrameMessage frame;

        Client_OpenById(&client, TEST_INTERFACE_ID, OPEN_FLAG_WANT_WRITE);
        connect();
        feedOpenAck(OPEN_STATUS_OK, 9);
        memset(&frame, 0, sizeof(frame));
        hub.frame_result = false;

        expect(Client_SendFrame(&client, &frame, 0)).toBe(kCLIENT_SEND_NO_ROOM);
    });

    it("refuses to send frames before the channel is open", []() {
        FrameMessage frame;

        memset(&frame, 0, sizeof(frame));
        connect();

        expect(Client_SendFrame(&client, &frame, 0)).toBe(kCLIENT_SEND_FAILED);
        expect(hub.frame_count).toBe(0);
    });

    it("emits hub frames to the consumer while open", []() {
        Client_OpenById(&client, TEST_INTERFACE_ID, 0);
        connect();
        feedOpenAck(OPEN_STATUS_OK, 5);

        feedHubFrame(5, 0x123, 0xDE);

        expect(frame_count).toBe(1);
        expect(last_frame.can_id).toBe((uint32_t)0x123);
        expect(last_frame.payload[0]).toBe((uint8_t)0xDE);
    });

    it("drops hub frames before the channel is open", []() {
        connect();

        feedHubFrame(5, 0x123, 0xDE);

        expect(frame_count).toBe(0);
    });

    it("emits hub errors to the consumer", []() {
        connect();

        feedHubError(2, "role rejected");

        expect(error_count).toBe(1);
        expect(last_error_code).toBe((uint16_t)2);
        expect(strcmp(last_error_detail, "role rejected") == 0).toBe(true);
    });

    it("sends a configure requested before connect after HELLO", []() {
        InterfaceSettings settings = bitrateSettings();
        ConfigureMessage configure;

        Client_Configure(&client, "truck42/can0", IFCONFIG_OP_APPLY, &settings);

        connect();
        decodeSentConfigure(1, &configure);

        expect(sentMessageType(1)).toBe((uint8_t)kMESSAGE_TYPE_CONFIGURE);
        expect((const char *)configure.agent_name).toBe("truck42");
        expect((const char *)configure.interface_name).toBe("can0");
        expect(configure.settings.bitrate).toBe((uint32_t)500000);
    });

    it("emits the configure reply to the consumer", []() {
        InterfaceSettings settings = bitrateSettings();

        connect();
        Client_Configure(&client, "truck42/can0", IFCONFIG_OP_QUERY, &settings);

        feedConfigureReply(CONFIGURE_STATUS_DENIED);

        expect(configure_reply_count).toBe(1);
        expect(last_configure_reply.status).toBe((uint8_t)CONFIGURE_STATUS_DENIED);
    });

    it("refuses to configure a target that is not agent/iface", []() {
        InterfaceSettings settings = bitrateSettings();
        bool configured;

        connect();

        configured = Client_Configure(&client, "7", IFCONFIG_OP_APPLY, &settings);

        expect(configured).toBe(false);
        expect(hub.control_count).toBe(1);
    });

    it("emits disconnect and returns to disconnected", []() {
        connect();

        hub_events.on_disconnected(hub_events.context, 2000);

        expect(disconnect_count).toBe(1);
        expect(Client_State(&client)).toBe((uint8_t)kCLIENT_DISCONNECTED);
    });
});

describe("client transactions", []() {
    beforeEach([]() {
        ClientEvents events = clientEvents();

        TransportPortMock_Reset(&hub);
        resetCallbackLog();
        Client_Init(&client, &hub.port, &events);
        hub_events = Client_TransportEvents(&client);
        openReliable();
    });

    it("begins a transaction on its open channel", []() {
        TxnBeginMessage begin;
        TxnBeginMessage sent;
        bool begun;
        uint32_t last;

        memset(&begin, 0, sizeof(begin));

        begun = Client_BeginTransaction(&client, &begin);
        last = (uint32_t)hub.control_count - 1;
        TxnBeginMessage_Decode(&sent, hub.control_log[last] + MESSAGE_HEADER_SIZE, hub.control_sizes[last] - MESSAGE_HEADER_SIZE);

        expect(begun).toBe(true);
        expect(hub.control_log[last][0]).toBe((uint8_t)kMESSAGE_TYPE_TXN_BEGIN);
        expect(sent.channel).toBe(TXN_CHANNEL);
        expect(Client_Transaction(&client)->state).toBe((uint8_t)kTRANSACTION_SENDER_BEGINNING);
    });

    it("sends templates, and step batches once flushed, on the channel's stream", []() {
        TxnBeginMessage begin;
        TxnTemplateMessage template_message;
        TxnStep steps[3];
        TTRANSACTION_OFFER stopped_by;
        uint8_t template_type;
        uint32_t accepted;

        memset(&begin, 0, sizeof(begin));
        memset(&template_message, 0, sizeof(template_message));
        steps[0] = classicStep(0x100);
        steps[1] = classicStep(0x101);
        steps[2] = classicStep(0x102);
        Client_BeginTransaction(&client, &begin);
        feedTxnBeginAck(kTXN_BEGIN_STATUS_OK);

        Client_DefineTemplate(&client, &template_message);
        template_type = lastFrameType();
        accepted = Client_SendSteps(&client, steps, 3, &stopped_by);
        Client_FlushTransaction(&client);

        expect(template_type).toBe((uint8_t)kMESSAGE_TYPE_TXN_TEMPLATE);
        expect(template_message.txn_id).toBe((uint16_t)TXN_ID);
        expect(accepted).toBe((uint32_t)3);
        expect(lastFrameType()).toBe((uint8_t)kMESSAGE_TYPE_TXN_STEPS);
        expect(hub.last_frame_channel).toBe(TXN_CHANNEL);
        expect(hub.frame_count).toBe(2);
    });

    it("keeps a batch the transport refused and sends it on the next flush", []() {
        TxnBeginMessage begin;
        TxnStep steps[2];
        TTRANSACTION_OFFER stopped_by;
        bool flushed_while_full;
        bool flushed;

        memset(&begin, 0, sizeof(begin));
        steps[0] = classicStep(0x100);
        steps[1] = classicStep(0x101);
        Client_BeginTransaction(&client, &begin);
        feedTxnBeginAck(kTXN_BEGIN_STATUS_OK);
        hub.frame_result = false;

        Client_SendSteps(&client, steps, 2, &stopped_by);
        flushed_while_full = Client_FlushTransaction(&client);
        hub.frame_result = true;
        flushed = Client_FlushTransaction(&client);

        expect(flushed_while_full).toBe(false);
        expect(flushed).toBe(true);
        expect(hub.frame_count).toBe(1);
        expect(lastFrameType()).toBe((uint8_t)kMESSAGE_TYPE_TXN_STEPS);
    });

    it("refuses to write while another client's transaction holds the interface", []() {
        FrameMessage frame = { 0x123, 0, 0, 1, 0, 0, { 0x55 } };
        TCLIENT_SEND_RESULT while_leased;
        TCLIENT_SEND_RESULT after_lease;

        feedLeased(true);
        while_leased = Client_SendFrame(&client, &frame, 1000);
        feedLeased(false);
        after_lease = Client_SendFrame(&client, &frame, 1000);

        expect(while_leased).toBe(kCLIENT_SEND_LEASED);
        expect(after_lease).toBe(kCLIENT_SEND_SENT);
    });

    it("sends the roster on the channel's stream, for the running transaction", []() {
        TxnBeginMessage begin;
        TxnRosterMessage roster;
        TxnRosterMessage sent;
        bool defined;

        memset(&begin, 0, sizeof(begin));
        memset(&roster, 0, sizeof(roster));
        roster.origin.source = kTXN_ORIGIN_SOURCE_CAN_ID;
        roster.origin.mask = 0x0F;
        roster.roster_count = 1;
        Client_BeginTransaction(&client, &begin);
        feedTxnBeginAck(kTXN_BEGIN_STATUS_OK);

        defined = Client_DefineRoster(&client, &roster);
        TxnRosterMessage_Decode(&sent, hub.last_frame + MESSAGE_HEADER_SIZE, TXN_ROSTER_BODY_SIZE);

        expect(defined).toBe(true);
        expect(lastFrameType()).toBe((uint8_t)kMESSAGE_TYPE_TXN_ROSTER);
        expect(hub.last_frame_channel).toBe(TXN_CHANNEL);
        expect(sent.channel).toBe(TXN_CHANNEL);
        expect(sent.txn_id).toBe((uint16_t)TXN_ID);
    });

    it("refuses a roster with no transaction running", []() {
        TxnRosterMessage roster;

        memset(&roster, 0, sizeof(roster));

        expect(Client_DefineRoster(&client, &roster)).toBe(false);
    });

    it("hands over the roster reports of the running transaction", []() {
        TxnBeginMessage begin;

        memset(&begin, 0, sizeof(begin));
        Client_BeginTransaction(&client, &begin);
        feedTxnBeginAck(kTXN_BEGIN_STATUS_OK);

        feedRosterReport(TXN_ID, 3, 0x5);
        feedRosterReport(TXN_ID + 1, 4, 0x6);

        expect(roster_report_count).toBe(1);
        expect(last_roster_report.seq).toBe((uint32_t)3);
        expect(last_roster_report.seen_bitmap).toBe((uint64_t)0x5);
    });

    it("cancels a begin not yet granted and can begin again", []() {
        TxnBeginMessage begin;
        uint32_t last;
        bool again;

        memset(&begin, 0, sizeof(begin));
        Client_BeginTransaction(&client, &begin);

        Client_AbortTransaction(&client);
        last = (uint32_t)hub.control_count - 1;
        again = Client_BeginTransaction(&client, &begin);

        expect(hub.control_log[last][0]).toBe((uint8_t)kMESSAGE_TYPE_TXN_ABORT);
        expect(again).toBe(true);
    });

    it("refuses to begin a second transaction while one runs", []() {
        TxnBeginMessage begin;
        bool second;

        memset(&begin, 0, sizeof(begin));
        Client_BeginTransaction(&client, &begin);
        feedTxnBeginAck(kTXN_BEGIN_STATUS_OK);

        second = Client_BeginTransaction(&client, &begin);

        expect(second).toBe(false);
    });
});

static ClientEvents clientEvents()
{
    ClientEvents events = {
        nullptr,
        onListReply,
        onOpenResult,
        onFrame,
        onError,
        onDisconnected,
        onConfigureReply,
        onRosterReport,
    };

    return events;
}

static void resetCallbackLog()
{
    memset(&last_list_reply, 0, sizeof(last_list_reply));
    list_reply_count = 0;
    last_open_status = 0;
    last_open_channel = 0;
    last_open_interface_id = 0;
    open_result_count = 0;
    memset(&last_frame, 0, sizeof(last_frame));
    frame_count = 0;
    last_error_code = 0;
    memset(last_error_detail, 0, sizeof(last_error_detail));
    error_count = 0;
    disconnect_count = 0;
    memset(&last_configure_reply, 0, sizeof(last_configure_reply));
    configure_reply_count = 0;
    memset(&last_roster_report, 0, sizeof(last_roster_report));
    roster_report_count = 0;
}

static void connect()
{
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
    hub_events.on_control(hub_events.context, wire, size, 1000);
}

static void feedOpenAck(uint8_t status, uint8_t channel)
{
    OpenAckMessage ack = { status, channel, TEST_INTERFACE_ID };
    uint8_t wire[64];
    size_t size = OpenAckMessage_Encode(&ack, wire, sizeof(wire));

    hub_events.on_control(hub_events.context, wire, size, 1000);
}

static void feedPaceRate(uint8_t channel, uint32_t rate, uint64_t now_us)
{
    InterfaceStatusMessage status;
    uint8_t wire[MESSAGE_HEADER_SIZE + INTERFACE_STATUS_BODY_SIZE];
    size_t size;

    memset(&status, 0, sizeof(status));
    status.interface_count = 1;
    status.entries[0].channel = channel;
    status.entries[0].advertised_rate = rate;
    size = InterfaceStatusMessage_Encode(&status, wire, sizeof(wire));

    hub_events.on_control(hub_events.context, wire, size, now_us);
}

static void feedHubFrame(uint8_t channel, uint32_t can_id, uint8_t byte0)
{
    FrameMessage frame;
    uint8_t wire[128];
    size_t size;

    memset(&frame, 0, sizeof(frame));
    frame.channel = channel;
    frame.can_id = can_id;
    frame.payload_length = 1;
    frame.payload[0] = byte0;
    size = FrameMessage_Encode(&frame, wire, sizeof(wire));
    hub_events.on_frame(hub_events.context, wire, size);
}

static void feedHubError(uint16_t code, const char *detail)
{
    ErrorMessage error;
    uint8_t wire[128];
    size_t size;

    memset(&error, 0, sizeof(error));
    error.code = code;
    snprintf(error.detail, sizeof(error.detail), "%s", detail);
    size = ErrorMessage_Encode(&error, wire, sizeof(wire));
    hub_events.on_control(hub_events.context, wire, size, 1000);
}

static uint8_t sentMessageType(uint8_t slot)
{
    MessageHeader header;

    MessageHeader_Decode(&header, hub.control_log[slot], hub.control_sizes[slot]);

    return header.type;
}

static void decodeSentOpen(uint8_t slot, OpenMessage *open)
{
    MessageHeader header;

    MessageHeader_Decode(&header, hub.control_log[slot], hub.control_sizes[slot]);
    OpenMessage_Decode(open, hub.control_log[slot] + MESSAGE_HEADER_SIZE, header.length);
}

static void decodeSentList(uint8_t slot, ListMessage *list)
{
    MessageHeader header;

    MessageHeader_Decode(&header, hub.control_log[slot], hub.control_sizes[slot]);
    ListMessage_Decode(list, hub.control_log[slot] + MESSAGE_HEADER_SIZE, header.length);
}

static void decodeSentSubscribe(uint8_t slot, SubscribeMessage *subscribe)
{
    MessageHeader header;

    MessageHeader_Decode(&header, hub.control_log[slot], hub.control_sizes[slot]);
    SubscribeMessage_Decode(subscribe, hub.control_log[slot] + MESSAGE_HEADER_SIZE, header.length);
}

static void decodeSentFrame(FrameMessage *frame)
{
    MessageHeader header;

    MessageHeader_Decode(&header, hub.last_frame, hub.last_frame_size);
    FrameMessage_Decode(frame, hub.last_frame + MESSAGE_HEADER_SIZE, header.length);
}

static void onListReply(void *context, const ListReplyMessage *reply)
{
    (void)context;

    last_list_reply = *reply;
    list_reply_count++;
}

static void onOpenResult(void *context, uint8_t status, uint8_t channel, uint32_t interface_id)
{
    (void)context;

    last_open_status = status;
    last_open_channel = channel;
    last_open_interface_id = interface_id;
    open_result_count++;
}

static void onFrame(void *context, const FrameMessage *frame)
{
    (void)context;

    last_frame = *frame;
    frame_count++;
}

static void onError(void *context, uint16_t code, const char *detail)
{
    (void)context;

    last_error_code = code;
    snprintf(last_error_detail, sizeof(last_error_detail), "%s", detail);
    error_count++;
}

static void onDisconnected(void *context)
{
    (void)context;

    disconnect_count++;
}

static void decodeSentHello(uint8_t slot, HelloMessage *hello)
{
    MessageHeader header;

    MessageHeader_Decode(&header, hub.control_log[slot], hub.control_sizes[slot]);
    HelloMessage_Decode(hello, hub.control_log[slot] + MESSAGE_HEADER_SIZE, header.length);
}

static void onConfigureReply(void *context, const ConfigureReplyMessage *reply)
{
    (void)context;

    last_configure_reply = *reply;
    configure_reply_count++;
}

static void decodeSentConfigure(uint8_t slot, ConfigureMessage *configure)
{
    MessageHeader header;

    MessageHeader_Decode(&header, hub.control_log[slot], hub.control_sizes[slot]);
    ConfigureMessage_Decode(configure, hub.control_log[slot] + MESSAGE_HEADER_SIZE, header.length);
}

static void feedConfigureReply(uint8_t status)
{
    ConfigureReplyMessage reply;
    uint8_t encoded[MESSAGE_HEADER_SIZE + CONFIGURE_REPLY_BODY_SIZE];
    size_t encoded_size;

    memset(&reply, 0, sizeof(reply));
    reply.status = status;
    encoded_size = ConfigureReplyMessage_Encode(&reply, encoded, sizeof(encoded));
    hub_events.on_control(hub_events.context, encoded, encoded_size, 0);
}

static InterfaceSettings bitrateSettings(void)
{
    InterfaceSettings settings;

    memset(&settings, 0, sizeof(settings));
    settings.fields = INTERFACE_FIELD_BITRATE;
    settings.bitrate = 500000;

    return settings;
}

static void openReliable(void)
{
    Client_OpenById(&client, TEST_INTERFACE_ID, OPEN_FLAG_RELIABLE | OPEN_FLAG_WANT_WRITE);
    connect();
    feedOpenAck(OPEN_STATUS_OK, TXN_CHANNEL);
}

static void feedTxnBeginAck(uint8_t status)
{
    TxnBeginAckMessage ack = { TXN_CHANNEL, status, TXN_ID, TXN_WINDOW };
    uint8_t wire[64];
    size_t size = TxnBeginAckMessage_Encode(&ack, wire, sizeof(wire));

    hub_events.on_control(hub_events.context, wire, size, 1000);
}

static void feedRosterReport(uint16_t txn_id, uint32_t seq, uint64_t seen_bitmap)
{
    TxnRosterReportMessage report = { TXN_CHANNEL, txn_id, seq, seen_bitmap };
    uint8_t wire[MESSAGE_HEADER_SIZE + TXN_ROSTER_REPORT_BODY_SIZE];
    size_t size = TxnRosterReportMessage_Encode(&report, wire, sizeof(wire));

    hub_events.on_control(hub_events.context, wire, size, 1000);
}

static void feedLeased(bool leased)
{
    InterfaceStatusMessage status;
    uint8_t wire[MESSAGE_HEADER_SIZE + INTERFACE_STATUS_BODY_SIZE];
    size_t size;

    memset(&status, 0, sizeof(status));
    status.interface_count = 1;
    status.entries[0].channel = TXN_CHANNEL;
    status.entries[0].flags = leased ? INTERFACE_STATUS_FLAG_LEASED : 0;
    size = InterfaceStatusMessage_Encode(&status, wire, sizeof(wire));

    hub_events.on_control(hub_events.context, wire, size, 1000);
}

static TxnStep classicStep(uint32_t can_id)
{
    TxnStep step;

    memset(&step, 0, sizeof(step));
    step.can_id = can_id;
    step.payload_length = FRAME_PAYLOAD_MAX_CLASSIC;
    return step;
}

static uint8_t lastFrameType(void)
{
    return hub.last_frame[0];
}

static void onRosterReport(void *context, const TxnRosterReportMessage *report)
{
    (void)context;

    last_roster_report = *report;
    roster_report_count++;
}
