#include <cest>

#include <cstring>

extern "C" {
#include "hub/broker.h"
#include "broker_driver.h"
#include "hub_transport_port_mock.h"
#include "protocol/admin_message.h"
#include "protocol/frame_demand_message.h"
#include "protocol/hello_message.h"
#include "protocol/interface_name.h"
#include "protocol/interface_status_message.h"
#include "protocol/message_header.h"
#include "protocol/open_message.h"
}

#define TRUCK_PEER 100
#define BUS_PEER 101
#define CLIENT_PEER 200
#define OTHER_CLIENT_PEER 201
#define ADMIN_PEER 300
#define RETURNING_TRUCK_PEER 102
#define CAN0_CHANNEL 0
#define CAN1_CHANNEL 1
#define REQUEST_BUFFER_SIZE 512
#define WITHHELD_FRAMES 250

typedef struct {
    uint8_t count;
    FrameDemandMessage last;
} Announced;

static Broker broker;
static HubTransportPortMock transport;
static HubTransportEvents events;
static const RegisterMessage truck_registration = { "truck42", 2, { "can0", "can1" } };
static const RegisterMessage bus_registration = { "bus7", 1, { "can0" } };

static void startHub(void);
static void connectTruck(uint32_t peer_id, uint32_t capabilities);
static uint8_t openCan0(uint32_t client_peer_id);
static void closeChannel(uint32_t client_peer_id, uint8_t channel);
static void setBridge(const char *source, const char *destination);
static void deleteBridge(const char *source, const char *destination);
static void setGroup(const char *name);
static void joinGroup(const char *name, const char *member, uint8_t direction);
static void sendAdmin(const uint8_t *encoded, size_t encoded_size);
static void reportWithheld(uint8_t channel, uint64_t frames_withheld);
static uint64_t listedFramesOfCan0(void);
static Announced tickAndCollect(uint32_t agent_peer_id, uint8_t channel);

describe("broker frame demand", []() {
    beforeEach([]() {
        startHub();
    });

    it("tells a new agent that nothing needs its frames", []() {
        Announced announced;

        connectTruck(TRUCK_PEER, HELLO_CAP_FRAME_DEMAND);
        announced = tickAndCollect(TRUCK_PEER, CAN1_CHANNEL);

        expect(announced.count).toBe(1);
        expect(announced.last.needed).toBe(false);
    });

    it("says nothing to an agent without the capability", []() {
        Announced announced;

        connectTruck(TRUCK_PEER, 0);
        announced = tickAndCollect(TRUCK_PEER, CAN0_CHANNEL);

        expect(announced.count).toBe(0);
    });

    describe("with a silent agent", []() {
        beforeEach([]() {
            startHub();
            connectTruck(TRUCK_PEER, HELLO_CAP_FRAME_DEMAND);
            tickAndCollect(TRUCK_PEER, CAN0_CHANNEL);
        });

        it("asks for the frames when the first client opens the interface", []() {
            Announced announced;

            openCan0(CLIENT_PEER);
            announced = tickAndCollect(TRUCK_PEER, CAN0_CHANNEL);

            expect(announced.count).toBe(1);
            expect(announced.last.needed).toBe(true);
        });

        it("leaves the other interfaces of the agent silent", []() {
            Announced announced;

            openCan0(CLIENT_PEER);
            announced = tickAndCollect(TRUCK_PEER, CAN1_CHANNEL);

            expect(announced.count).toBe(0);
        });

        it("does not repeat itself for a second client", []() {
            Announced announced;

            openCan0(CLIENT_PEER);
            tickAndCollect(TRUCK_PEER, CAN0_CHANNEL);
            openCan0(OTHER_CLIENT_PEER);
            announced = tickAndCollect(TRUCK_PEER, CAN0_CHANNEL);

            expect(announced.count).toBe(0);
        });

        it("keeps the frames coming until the last client closes", []() {
            Announced after_first;
            Announced after_last;
            uint8_t channel;
            uint8_t other_channel;

            channel = openCan0(CLIENT_PEER);
            other_channel = openCan0(OTHER_CLIENT_PEER);
            tickAndCollect(TRUCK_PEER, CAN0_CHANNEL);
            closeChannel(CLIENT_PEER, channel);
            after_first = tickAndCollect(TRUCK_PEER, CAN0_CHANNEL);
            closeChannel(OTHER_CLIENT_PEER, other_channel);
            after_last = tickAndCollect(TRUCK_PEER, CAN0_CHANNEL);

            expect(after_first.count).toBe(0);
            expect(after_last.count).toBe(1);
            expect(after_last.last.needed).toBe(false);
        });

        it("stops the frames when the only client disconnects", []() {
            Announced announced;

            openCan0(CLIENT_PEER);
            tickAndCollect(TRUCK_PEER, CAN0_CHANNEL);
            events.on_peer_disconnected(events.context, CLIENT_PEER, 0);
            announced = tickAndCollect(TRUCK_PEER, CAN0_CHANNEL);

            expect(announced.count).toBe(1);
            expect(announced.last.needed).toBe(false);
        });

        it("needs the source of a bridge, not its destination", []() {
            Announced source;
            Announced destination;

            setBridge("truck42/can0", "truck42/can1");
            source = tickAndCollect(TRUCK_PEER, CAN0_CHANNEL);
            setBridge("truck42/can0", "bus7/can0");
            destination = tickAndCollect(TRUCK_PEER, CAN1_CHANNEL);

            expect(source.count).toBe(1);
            expect(source.last.needed).toBe(true);
            expect(destination.count).toBe(0);
        });

        it("stops the frames when the bridge is deleted", []() {
            Announced announced;

            setBridge("truck42/can0", "bus7/can0");
            tickAndCollect(TRUCK_PEER, CAN0_CHANNEL);
            deleteBridge("truck42/can0", "bus7/can0");
            announced = tickAndCollect(TRUCK_PEER, CAN0_CHANNEL);

            expect(announced.count).toBe(1);
            expect(announced.last.needed).toBe(false);
        });

        it("needs a group member that sends", []() {
            Announced announced;

            setGroup("fleet");
            joinGroup("fleet", "truck42/can0", kBRIDGE_MEMBER_BOTH);
            announced = tickAndCollect(TRUCK_PEER, CAN0_CHANNEL);

            expect(announced.count).toBe(1);
            expect(announced.last.needed).toBe(true);
        });

        it("does not need a group member that only receives", []() {
            Announced announced;

            setGroup("fleet");
            joinGroup("fleet", "truck42/can0", kBRIDGE_MEMBER_RECEIVES);
            announced = tickAndCollect(TRUCK_PEER, CAN0_CHANNEL);

            expect(announced.count).toBe(0);
        });

        it("counts the frames the agent kept in the interface list", []() {
            uint64_t frames;

            reportWithheld(CAN0_CHANNEL, WITHHELD_FRAMES);
            frames = listedFramesOfCan0();

            expect(frames).toBe((uint64_t)WITHHELD_FRAMES);
        });
    });

    it("leaves a returning agent sending when a client waited for it", []() {
        Announced watched;

        connectTruck(TRUCK_PEER, HELLO_CAP_FRAME_DEMAND);
        openCan0(CLIENT_PEER);
        events.on_peer_disconnected(events.context, TRUCK_PEER, 0);
        connectTruck(RETURNING_TRUCK_PEER, HELLO_CAP_FRAME_DEMAND);
        watched = tickAndCollect(RETURNING_TRUCK_PEER, CAN0_CHANNEL);

        expect(watched.count).toBe(0);
    });
});

static void startHub(void)
{
    HubTransportPortMock_Reset(&transport);
    Broker_Init(&broker, &transport.port, NULL, NULL, NULL, false);
    events = Broker_Events(&broker);
    BrokerDriver_ConnectAdmin(&events, ADMIN_PEER);
    BrokerDriver_ConnectAgent(&events, &transport, BUS_PEER, &bus_registration);
}

static void connectTruck(uint32_t peer_id, uint32_t capabilities)
{
    BrokerDriver_ConnectAgentWithCapabilities(&events, &transport, peer_id, &truck_registration, capabilities);
}

static uint8_t openCan0(uint32_t client_peer_id)
{
    const InterfaceEntry *entry = InterfaceRegistry_FindByName(&broker.registry, "truck42", "can0");

    BrokerDriver_ConnectClient(&events, client_peer_id);

    return BrokerDriver_OpenInterface(&events, &transport, client_peer_id, entry->interface_id, 0);
}

static void closeChannel(uint32_t client_peer_id, uint8_t channel)
{
    CloseMessage close = { channel };
    uint8_t encoded[REQUEST_BUFFER_SIZE];
    size_t encoded_size = CloseMessage_Encode(&close, encoded, sizeof(encoded));

    events.on_peer_control(events.context, client_peer_id, encoded, encoded_size, 0);
}

static void setBridge(const char *source, const char *destination)
{
    AdminBridgeSetMessage request;
    uint8_t encoded[REQUEST_BUFFER_SIZE];

    memset(&request, 0, sizeof(request));
    InterfaceName_Split(source, request.source.agent_name, request.source.interface_name);
    InterfaceName_Split(destination, request.destination.agent_name, request.destination.interface_name);

    sendAdmin(encoded, AdminBridgeSetMessage_Encode(&request, encoded, sizeof(encoded)));
}

static void deleteBridge(const char *source, const char *destination)
{
    AdminBridgeDeleteMessage request;
    uint8_t encoded[REQUEST_BUFFER_SIZE];

    memset(&request, 0, sizeof(request));
    InterfaceName_Split(source, request.source.agent_name, request.source.interface_name);
    InterfaceName_Split(destination, request.destination.agent_name, request.destination.interface_name);

    sendAdmin(encoded, AdminBridgeDeleteMessage_Encode(&request, encoded, sizeof(encoded)));
}

static void setGroup(const char *name)
{
    AdminGroupSetMessage request;
    uint8_t encoded[REQUEST_BUFFER_SIZE];

    memset(&request, 0, sizeof(request));
    snprintf(request.name, sizeof(request.name), "%s", name);

    sendAdmin(encoded, AdminGroupSetMessage_Encode(&request, encoded, sizeof(encoded)));
}

static void joinGroup(const char *name, const char *member, uint8_t direction)
{
    AdminGroupMemberMessage request;
    uint8_t encoded[REQUEST_BUFFER_SIZE];

    memset(&request, 0, sizeof(request));
    snprintf(request.name, sizeof(request.name), "%s", name);
    InterfaceName_Split(member, request.member.agent_name, request.member.interface_name);
    request.direction = direction;

    sendAdmin(encoded, AdminGroupMemberMessage_Encode(kMESSAGE_TYPE_ADMIN_GROUP_JOIN, &request, encoded, sizeof(encoded)));
}

static void sendAdmin(const uint8_t *encoded, size_t encoded_size)
{
    events.on_peer_control(events.context, ADMIN_PEER, encoded, encoded_size, 0);
}

static void reportWithheld(uint8_t channel, uint64_t frames_withheld)
{
    InterfaceStatusMessage status;
    uint8_t encoded[MESSAGE_HEADER_SIZE + INTERFACE_STATUS_BODY_SIZE];
    size_t encoded_size;

    memset(&status, 0, sizeof(status));
    status.interface_count = 1;
    status.entries[0].channel = channel;
    status.entries[0].frames_withheld = frames_withheld;
    encoded_size = InterfaceStatusMessage_Encode(&status, encoded, sizeof(encoded));

    events.on_peer_control(events.context, TRUCK_PEER, encoded, encoded_size, 0);
}

static uint64_t listedFramesOfCan0(void)
{
    AdminInterfacesMessage request = { 0 };
    AdminInterfacesReplyMessage reply;
    MessageHeader header;
    uint8_t encoded[REQUEST_BUFFER_SIZE];
    uint8_t i;

    transport.control_count = 0;
    sendAdmin(encoded, AdminInterfacesMessage_Encode(&request, encoded, sizeof(encoded)));
    MessageHeader_Decode(&header, transport.control_log[0], transport.control_sizes[0]);
    AdminInterfacesReplyMessage_Decode(&reply, transport.control_log[0] + MESSAGE_HEADER_SIZE, header.length);

    for(i=0; i<reply.count; i++) {
        if (strcmp(reply.entries[i].agent_name, "truck42") == 0 && strcmp(reply.entries[i].interface_name, "can0") == 0) {
            return reply.entries[i].frames_received;
        }
    }
    return 0;
}

static Announced tickAndCollect(uint32_t agent_peer_id, uint8_t channel)
{
    Announced announced = { 0 };
    FrameDemandMessage demand;
    MessageHeader header;
    int32_t i;

    transport.control_count = 0;
    Broker_Tick(&broker, 0);

    for(i=0; i<transport.control_count; i++) {
        MessageHeader_Decode(&header, transport.control_log[i], transport.control_sizes[i]);
        if (transport.control_peers[i] != agent_peer_id || header.type != kMESSAGE_TYPE_FRAME_DEMAND) {
            continue;
        }
        FrameDemandMessage_Decode(&demand, transport.control_log[i] + MESSAGE_HEADER_SIZE, header.length);
        if (demand.channel == channel) {
            announced.count++;
            announced.last = demand;
        }
    }
    transport.control_count = 0;

    return announced;
}
