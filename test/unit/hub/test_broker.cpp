#include <cest>

extern "C" {
#include "hub/broker.h"
#include "broker_driver.h"
#include "hub_transport_port_mock.h"
#include "identity_store_mock.h"
#include "authorization_mock.h"
#include "protocol/admin_message.h"
#include "protocol/error_message.h"
#include "protocol/frame_message.h"
#include "protocol/hello_message.h"
#include "protocol/list_message.h"
#include "protocol/message_header.h"
#include "protocol/open_message.h"
#include "protocol/subscribe_message.h"
#include "protocol/ifconfig_message.h"
#include "protocol/interface_status_message.h"
}

#define AGENT_PEER 100
#define BUS_AGENT_PEER 101
#define CLIENT_PEER 200
#define ADMIN_PEER 300
#define TRUCK_FINGERPRINT "aa11bb22cc33dd44ee55ff66aa77bb88cc99dd00ee11ff22aa33bb44cc55dd66"
#define OTHER_FINGERPRINT "0000000000000000000000000000000000000000000000000000000000000000"
#define UNKNOWN_FINGERPRINT "1111111111111111111111111111111111111111111111111111111111111111"
#define FIRST_CONTACT_FINGERPRINT "2222222222222222222222222222222222222222222222222222222222222222"
#define BUS_INTERFACE_INDEX 2
#define CLIENT_TOKEN 1
#define SUPPRESS_ECHO_AND_WRITE (OPEN_FLAG_SUPPRESS_OWN_ECHO | OPEN_FLAG_WANT_WRITE)
#define AWAITING_PEER_BASE 1000
#define CROWDED_HOST "198.51.100.7"
#define QUIET_HOST "198.51.100.8"
#define PER_HOST_SHARE 4
#define HUB_WIDE_SHARE (HUB_PEERS_MAX / 2)
#define CROWD_PEER_BASE 10000
#define FULL_AGENT_BASE 20000
#define FIRST_CONTACT_SHARE (2 * HUB_PEERS_MAX)
#define AGENTS_FILLING_REGISTRY (INTERFACE_REGISTRY_MAX / REGISTER_INTERFACES_MAX)
#define CONFIGURED_BITRATE 500000
#define CONFIGURED_SAMPLE_POINT 875

static Broker broker;
static HubTransportPortMock transport;
static IdentityStoreMock identity_store;
static AuthorizationMock authorization;
static AuthorizationPort overreporting_authorization;
static IdentityStorePort overreporting_identity_store;
static HubTransportEvents events;
static uint8_t client_channel;
static const RegisterMessage truck_registration = { "truck42", 2, { "can0", "can1" } };
static uint32_t reliable_interface_id;

static void openSubscribersBehindOneFullReliableClient(void);
static bool sendAgentFrame(void);
static uint8_t framesTo(uint32_t peer_id);
static uint8_t openReliableChannel(uint32_t client_peer_id);
static void closeChannel(uint32_t client_peer_id, uint8_t channel);
static void reconnectReliableAgent(void);
static uint16_t errorCodeTo(uint32_t peer_id);
static const RegisterMessage bus_registration = { "bus7", 1, { "can0" } };

static uint8_t injectFrom(uint32_t client_peer_id, uint8_t channel);
static bool writeFrom(uint32_t client_peer_id, uint8_t channel);
static void sendEchoFromAgent(uint32_t agent_peer_id, uint8_t token);
static FrameMessage relayedFrameAt(uint16_t index);
static void connectPeerFrom(uint32_t peer_id, const char *host);
static void connectPeersAwaitingHelloFrom(const char *host, uint32_t count);
static void connectPeersAwaitingHelloFromDistinctHosts(uint32_t count);
static void sayHelloAsClient(uint32_t peer_id);
static uint16_t answersToList(uint32_t peer_id);
static void sendConfigure(uint32_t peer_id, const char *interface_name, uint8_t op);
static uint32_t lastForwardedRequestId(void);
static void replyFromAgent(uint32_t request_id, uint8_t status, const char *detail);
static void connectDistinctClients(uint32_t count);
static void crowdWithUnknownClients(uint32_t count);
static void registerBusWithFingerprint(uint32_t peer_id, const char *fingerprint);
static void fillRegistryWithAgents(bool with_fingerprints);
static void registerFullAgentAt(uint32_t index, const char *fingerprint, uint64_t now_us);
static void connectClientAt(uint32_t peer_id, const char *fingerprint, uint64_t now_us);
static void listRejected(AdminRejectedReplyMessage *reply);
static void sendPinAdd(const char *agent_name, const char *fingerprint, uint8_t flags);

static void connectPeer(uint32_t peer_id, const char *fingerprint, bool local)
{
    HubPeerConnectInfo info = { fingerprint, NULL, NULL, kPEER_TRANSPORT_TCP, local };

    events.on_peer_connected(events.context, peer_id, &info, 0);
}

static void connectClientWithFingerprintAndCapabilities(uint32_t peer_id, const char *fingerprint, uint32_t capabilities)
{
    HelloMessage hello = { PROTOCOL_VERSION, kPEER_ROLE_CLIENT, capabilities, "" };
    uint8_t encoded[128];
    size_t encoded_size;

    connectPeer(peer_id, fingerprint, false);
    encoded_size = HelloMessage_Encode(&hello, encoded, sizeof(encoded));
    events.on_peer_control(events.context, peer_id, encoded, encoded_size, 0);
}

static void connectClientWithFingerprint(uint32_t peer_id, const char *fingerprint)
{
    connectClientWithFingerprintAndCapabilities(peer_id, fingerprint, 0);
}

static uint8_t openInterface(uint32_t peer_id, uint32_t interface_id, uint8_t open_flags)
{
    OpenMessage open = { interface_id, open_flags };
    OpenAckMessage ack;
    MessageHeader header;
    uint8_t encoded[128];
    size_t encoded_size = OpenMessage_Encode(&open, encoded, sizeof(encoded));
    int reply_index;

    events.on_peer_control(events.context, peer_id, encoded, encoded_size, 0);
    reply_index = transport.control_count - 1;
    MessageHeader_Decode(&header, transport.control_log[reply_index], transport.control_sizes[reply_index]);
    OpenAckMessage_Decode(&ack, transport.control_log[reply_index] + MESSAGE_HEADER_SIZE, header.length);

    return ack.status == OPEN_STATUS_OK ? ack.channel : 0xFF;
}

static void registerAgentWith(uint32_t peer_id, const HubPeerConnectInfo *info)
{
    HelloMessage hello = { PROTOCOL_VERSION, kPEER_ROLE_AGENT, 0, "" };
    uint8_t encoded[512];
    size_t encoded_size;

    events.on_peer_connected(events.context, peer_id, info, 0);
    encoded_size = HelloMessage_Encode(&hello, encoded, sizeof(encoded));
    events.on_peer_control(events.context, peer_id, encoded, encoded_size, 0);
    encoded_size = RegisterMessage_Encode(&truck_registration, encoded, sizeof(encoded));
    events.on_peer_control(events.context, peer_id, encoded, encoded_size, 0);
}

static void registerAgentWithFingerprint(uint32_t peer_id, const char *fingerprint)
{
    HubPeerConnectInfo info = { fingerprint, NULL, NULL, kPEER_TRANSPORT_TCP, false };

    registerAgentWith(peer_id, &info);
}

static void registerPlaintextAgentFrom(uint32_t peer_id, const char *host)
{
    HubPeerConnectInfo info = { NULL, NULL, host, kPEER_TRANSPORT_TCP, false };

    registerAgentWith(peer_id, &info);
}

static uint8_t registerAckStatus(void)
{
    RegisterAckMessage ack;
    MessageHeader header;

    MessageHeader_Decode(&header, transport.control_log[0], transport.control_sizes[0]);
    RegisterAckMessage_Decode(&ack, transport.control_log[0] + MESSAGE_HEADER_SIZE, header.length);

    return ack.status;
}

template <typename TMessage>
static uint8_t replyAt(int reply_index, TMessage *message, bool (*decode)(TMessage *, const uint8_t *, size_t))
{
    MessageHeader header;

    MessageHeader_Decode(&header, transport.control_log[reply_index], transport.control_sizes[reply_index]);
    decode(message, transport.control_log[reply_index] + MESSAGE_HEADER_SIZE, header.length);

    return header.type;
}

template <typename TMessage>
static uint8_t lastReply(TMessage *message, bool (*decode)(TMessage *, const uint8_t *, size_t))
{
    return replyAt(transport.control_count - 1, message, decode);
}

static void sendControlFrom(uint32_t peer_id, const uint8_t *encoded, size_t encoded_size)
{
    events.on_peer_control(events.context, peer_id, encoded, encoded_size, 0);
}

static uint8_t overreportingAclList(void *context, uint16_t offset, AclEntry *entries, uint8_t max_entries, bool *more)
{
    uint8_t i;

    (void)context;
    (void)offset;
    for(i=0; i<max_entries; i++) {
        memset(&entries[i], 0, sizeof(entries[i]));
        strcpy(entries[i].agent_name, "truck42");
        strcpy(entries[i].interface_name, "can0");
        strcpy(entries[i].fingerprint_hex, TRUCK_FINGERPRINT);
        entries[i].can_read = true;
        entries[i].can_write = true;
    }
    *more = false;

    return 0xFF;
}

static uint8_t overreportingPinList(void *context, uint16_t offset, IdentityPin *pins, uint8_t max_pins, bool *more)
{
    uint8_t i;

    (void)context;
    (void)offset;
    for(i=0; i<max_pins; i++) {
        memset(&pins[i], 0, sizeof(pins[i]));
        strcpy(pins[i].agent_name, "truck42");
        strcpy(pins[i].fingerprint_hex, TRUCK_FINGERPRINT);
    }
    *more = false;

    return 0xFF;
}

static uint8_t openReliableStatus(uint32_t peer_id, uint32_t interface_id)
{
    OpenMessage open = { interface_id, OPEN_FLAG_RELIABLE };
    OpenAckMessage ack;
    uint8_t encoded[128];
    size_t encoded_size = OpenMessage_Encode(&open, encoded, sizeof(encoded));

    events.on_peer_control(events.context, peer_id, encoded, encoded_size, 0);
    lastReply(&ack, OpenAckMessage_Decode);

    return ack.status;
}

describe("broker", []() {
    describe("agent registration", []() {
        beforeEach([]() {
            HubTransportPortMock_Reset(&transport);
            Broker_Init(&broker, &transport.port, NULL, NULL, NULL, false);
            events = Broker_Events(&broker);
        });

        it("acknowledges a registration with channels", []() {
            HelloMessage hello = { PROTOCOL_VERSION, kPEER_ROLE_AGENT, 0, "" };
            RegisterAckMessage ack;
            MessageHeader header;
            uint8_t encoded[512];
            size_t encoded_size;

            connectPeer(AGENT_PEER, NULL, false);
            encoded_size = HelloMessage_Encode(&hello, encoded, sizeof(encoded));
            events.on_peer_control(events.context, AGENT_PEER, encoded, encoded_size, 0);
            encoded_size = RegisterMessage_Encode(&truck_registration, encoded, sizeof(encoded));

            events.on_peer_control(events.context, AGENT_PEER, encoded, encoded_size, 0);
            MessageHeader_Decode(&header, transport.control_log[0], transport.control_sizes[0]);
            RegisterAckMessage_Decode(&ack, transport.control_log[0] + MESSAGE_HEADER_SIZE, header.length);

            expect(transport.control_count).toBe(1);
            expect(transport.control_peers[0]).toBe((uint32_t)AGENT_PEER);
            expect(header.type).toBe(kMESSAGE_TYPE_REGISTER_ACK);
            expect(ack.status).toBe(REGISTER_STATUS_OK);
            expect(ack.channels[1]).toBe(1);
        });

        it("rejects and disconnects a colliding registration", []() {
            HelloMessage hello = { PROTOCOL_VERSION, kPEER_ROLE_AGENT, 0, "" };
            RegisterAckMessage ack;
            MessageHeader header;
            uint8_t encoded[512];
            uint8_t hello_encoded[128];
            size_t encoded_size;
            size_t hello_size;

            BrokerDriver_ConnectAgent(&events, &transport, AGENT_PEER, &truck_registration);
            connectPeer(101, NULL, false);
            hello_size = HelloMessage_Encode(&hello, hello_encoded, sizeof(hello_encoded));
            events.on_peer_control(events.context, 101, hello_encoded, hello_size, 0);
            encoded_size = RegisterMessage_Encode(&truck_registration, encoded, sizeof(encoded));

            events.on_peer_control(events.context, 101, encoded, encoded_size, 0);
            MessageHeader_Decode(&header, transport.control_log[0], transport.control_sizes[0]);
            RegisterAckMessage_Decode(&ack, transport.control_log[0] + MESSAGE_HEADER_SIZE, header.length);

            expect(ack.status).toBe(REGISTER_STATUS_REJECTED);
            expect(transport.close_count).toBe(1);
            expect(transport.last_closed_peer).toBe((uint32_t)101);
        });

        it("rejects and disconnects a second registration from the same agent", []() {
            RegisterMessage extra_registration = { "truck42", 1, { "can2" } };
            RegisterAckMessage ack;
            uint8_t encoded[512];
            size_t encoded_size;
            uint8_t reply_type;

            BrokerDriver_ConnectAgent(&events, &transport, AGENT_PEER, &truck_registration);
            encoded_size = RegisterMessage_Encode(&extra_registration, encoded, sizeof(encoded));

            sendControlFrom(AGENT_PEER, encoded, encoded_size);
            reply_type = lastReply(&ack, RegisterAckMessage_Decode);

            expect(reply_type).toBe(kMESSAGE_TYPE_REGISTER_ACK);
            expect(ack.status).toBe(REGISTER_STATUS_REJECTED);
            expect(transport.close_count).toBe(1);
            expect(transport.last_closed_peer).toBe((uint32_t)AGENT_PEER);
        });
    });

    describe("agent ghost displacement", []() {
        beforeEach([]() {
            HubTransportPortMock_Reset(&transport);
            Broker_Init(&broker, &transport.port, NULL, NULL, NULL, false);
            events = Broker_Events(&broker);
        });

        it("displaces a ghost agent when the same fingerprint reconnects", []() {
            registerAgentWithFingerprint(AGENT_PEER, TRUCK_FINGERPRINT);
            HubTransportPortMock_Reset(&transport);

            registerAgentWithFingerprint(AGENT_PEER + 1, TRUCK_FINGERPRINT);

            expect(registerAckStatus()).toBe(REGISTER_STATUS_OK);
            expect(transport.close_count).toBe(1);
            expect(transport.last_closed_peer).toBe((uint32_t)AGENT_PEER);
        });

        it("rejects a same-name reconnect with a different fingerprint", []() {
            registerAgentWithFingerprint(AGENT_PEER, TRUCK_FINGERPRINT);
            HubTransportPortMock_Reset(&transport);

            registerAgentWithFingerprint(AGENT_PEER + 1, OTHER_FINGERPRINT);

            expect(registerAckStatus()).toBe(1);
            expect(transport.close_count).toBe(1);
            expect(transport.last_closed_peer).toBe((uint32_t)(AGENT_PEER + 1));
        });

        it("displaces a plaintext ghost when the agent reconnects from the same host", []() {
            registerPlaintextAgentFrom(AGENT_PEER, "203.0.113.7");
            HubTransportPortMock_Reset(&transport);

            registerPlaintextAgentFrom(AGENT_PEER + 1, "203.0.113.7");

            expect(registerAckStatus()).toBe(REGISTER_STATUS_OK);
            expect(transport.close_count).toBe(1);
            expect(transport.last_closed_peer).toBe((uint32_t)AGENT_PEER);
        });

        it("rejects a plaintext same-name agent from another host", []() {
            registerPlaintextAgentFrom(AGENT_PEER, "203.0.113.7");
            HubTransportPortMock_Reset(&transport);

            registerPlaintextAgentFrom(AGENT_PEER + 1, "198.51.100.9");

            expect(registerAckStatus()).toBe(1);
            expect(transport.close_count).toBe(1);
            expect(transport.last_closed_peer).toBe((uint32_t)(AGENT_PEER + 1));
        });
    });

    describe("agent identity pinning", []() {
        beforeEach([]() {
            HubTransportPortMock_Reset(&transport);
            IdentityStoreMock_Reset(&identity_store);
            Broker_Init(&broker, &transport.port, &identity_store.port, NULL, NULL, false);
            events = Broker_Events(&broker);
        });

        it("pins the fingerprint of a first-seen agent name", []() {
            registerAgentWithFingerprint(AGENT_PEER, TRUCK_FINGERPRINT);

            expect(registerAckStatus()).toBe(REGISTER_STATUS_OK);
            expect(identity_store.pin_calls).toBe(1);
            expect((const char *)identity_store.names[0]).toBe("truck42");
            expect((const char *)identity_store.fingerprints[0]).toBe(TRUCK_FINGERPRINT);
        });

        it("accepts a registration matching the pinned fingerprint", []() {
            IdentityStoreMock_Preload(&identity_store, "truck42", TRUCK_FINGERPRINT);

            registerAgentWithFingerprint(AGENT_PEER, TRUCK_FINGERPRINT);

            expect(registerAckStatus()).toBe(REGISTER_STATUS_OK);
            expect(identity_store.pin_calls).toBe(0);
        });

        it("rejects and disconnects a registration with a changed fingerprint", []() {
            IdentityStoreMock_Preload(&identity_store, "truck42", TRUCK_FINGERPRINT);

            registerAgentWithFingerprint(AGENT_PEER, OTHER_FINGERPRINT);

            expect(registerAckStatus()).toBe(REGISTER_STATUS_IDENTITY_MISMATCH);
            expect(transport.close_count).toBe(1);
            expect(transport.last_closed_peer).toBe((uint32_t)AGENT_PEER);
        });

        it("skips pinning for peers without a fingerprint", []() {
            registerAgentWithFingerprint(AGENT_PEER, NULL);

            expect(registerAckStatus()).toBe(REGISTER_STATUS_OK);
            expect(identity_store.lookup_calls).toBe(0);
            expect(identity_store.pin_calls).toBe(0);
        });
    });

    describe("locked agents", []() {
        beforeEach([]() {
            HubTransportPortMock_Reset(&transport);
            IdentityStoreMock_Reset(&identity_store);
            Broker_Init(&broker, &transport.port, &identity_store.port, NULL, NULL, true);
            events = Broker_Events(&broker);
        });

        it("rejects an unknown fingerprint instead of auto-pinning", []() {
            ErrorMessage error;
            uint8_t error_type;

            registerAgentWithFingerprint(AGENT_PEER, TRUCK_FINGERPRINT);
            error_type = lastReply(&error, ErrorMessage_Decode);

            expect(registerAckStatus()).toBe(REGISTER_STATUS_UNKNOWN_AGENT);
            expect(identity_store.pin_calls).toBe(0);
            expect(error_type).toBe(kMESSAGE_TYPE_ERROR);
            expect(transport.close_count).toBe(1);
            expect(transport.last_closed_peer).toBe((uint32_t)AGENT_PEER);
        });

        it("accepts a pre-authorized fingerprint", []() {
            IdentityStoreMock_Preload(&identity_store, "truck42", TRUCK_FINGERPRINT);

            registerAgentWithFingerprint(AGENT_PEER, TRUCK_FINGERPRINT);

            expect(registerAckStatus()).toBe(REGISTER_STATUS_OK);
        });

        it("releases the peer slot of a rejected agent (no ghost)", []() {
            AdminPeersMessage request = { 0 };
            AdminPeersReplyMessage reply;
            uint8_t encoded[128];
            size_t encoded_size = AdminPeersMessage_Encode(&request, encoded, sizeof(encoded));

            registerAgentWithFingerprint(AGENT_PEER, TRUCK_FINGERPRINT);
            registerAgentWithFingerprint(AGENT_PEER + 1, OTHER_FINGERPRINT);
            HubTransportPortMock_Reset(&transport);
            BrokerDriver_ConnectAdmin(&events, ADMIN_PEER);

            sendControlFrom(ADMIN_PEER, encoded, encoded_size);
            lastReply(&reply, AdminPeersReplyMessage_Decode);

            expect(reply.count).toBe(1);
            expect(reply.entries[0].peer_id).toBe((uint32_t)ADMIN_PEER);
        });

        it("still accepts plaintext peers that carry no fingerprint", []() {
            registerAgentWithFingerprint(AGENT_PEER, NULL);

            expect(registerAckStatus()).toBe(REGISTER_STATUS_OK);
        });
    });

    describe("locked to known peers", []() {
        beforeEach([]() {
            HubTransportPortMock_Reset(&transport);
            IdentityStoreMock_Reset(&identity_store);
            AuthorizationMock_Reset(&authorization);
            Broker_Init(&broker, &transport.port, &identity_store.port, &authorization.port, NULL, true);
            events = Broker_Events(&broker);
        });

        it("rejects a client no ACL names", []() {
            ErrorMessage error;
            uint8_t error_type;

            connectClientWithFingerprint(CLIENT_PEER, TRUCK_FINGERPRINT);
            error_type = lastReply(&error, ErrorMessage_Decode);

            expect(error_type).toBe(kMESSAGE_TYPE_ERROR);
            expect((const char *)error.detail).toBe("client fingerprint not in the hub allowlist");
            expect(transport.close_count).toBe(1);
            expect(transport.last_closed_peer).toBe((uint32_t)CLIENT_PEER);
        });

        it("admits a client an ACL names, whatever the level", []() {
            AuthorizationMock_Grant(&authorization, TRUCK_FINGERPRINT, "truck42", "can0", false, false);

            connectClientWithFingerprint(CLIENT_PEER, TRUCK_FINGERPRINT);

            expect(transport.close_count).toBe(0);
        });

        it("still admits plaintext clients that carry no fingerprint", []() {
            connectClientWithFingerprint(CLIENT_PEER, NULL);

            expect(transport.close_count).toBe(0);
        });

        it("lists rejected agents and clients for the admin", []() {
            AdminRejectedReplyMessage reply;

            registerAgentWithFingerprint(AGENT_PEER, TRUCK_FINGERPRINT);
            connectClientWithFingerprint(CLIENT_PEER, OTHER_FINGERPRINT);

            listRejected(&reply);

            expect(reply.count).toBe((uint8_t)2);
            expect((const char *)reply.entries[0].name).toBe("truck42");
            expect(reply.entries[0].role).toBe((uint8_t)kHUB_PEER_ROLE_AGENT);
            expect((const char *)reply.entries[1].fingerprint_hex).toBe(OTHER_FINGERPRINT);
            expect(reply.entries[1].role).toBe((uint8_t)kHUB_PEER_ROLE_CLIENT);
        });

        it("drops an agent from the rejected list once it is authorized and registers", []() {
            AdminRejectedReplyMessage reply;

            registerAgentWithFingerprint(AGENT_PEER, TRUCK_FINGERPRINT);
            IdentityStoreMock_Preload(&identity_store, "truck42", TRUCK_FINGERPRINT);

            registerAgentWithFingerprint(AGENT_PEER + 1, TRUCK_FINGERPRINT);
            listRejected(&reply);

            expect(reply.count).toBe((uint8_t)0);
        });
    });

    describe("rejected identities in tofu mode", []() {
        beforeEach([]() {
            HubTransportPortMock_Reset(&transport);
            IdentityStoreMock_Reset(&identity_store);
            Broker_Init(&broker, &transport.port, &identity_store.port, NULL, NULL, false);
            events = Broker_Events(&broker);
        });

        it("lists an agent whose name is pinned to another fingerprint", []() {
            AdminRejectedReplyMessage reply;

            IdentityStoreMock_Preload(&identity_store, "truck42", TRUCK_FINGERPRINT);

            registerAgentWithFingerprint(AGENT_PEER, OTHER_FINGERPRINT);
            listRejected(&reply);

            expect(reply.count).toBe((uint8_t)1);
            expect(reply.entries[0].reason).toBe((uint8_t)ADMIN_REJECTED_REASON_FINGERPRINT_MISMATCH);
        });
    });

    describe("admin pin add", []() {
        beforeEach([]() {
            HubTransportPortMock_Reset(&transport);
            IdentityStoreMock_Reset(&identity_store);
            Broker_Init(&broker, &transport.port, &identity_store.port, NULL, NULL, true);
            events = Broker_Events(&broker);
            BrokerDriver_ConnectAdmin(&events, ADMIN_PEER);
        });

        it("enrolls an agent fingerprint from the admin plane", []() {
            AdminPinAddMessage request;
            AdminPinAddReplyMessage reply;
            uint8_t reply_type;
            uint8_t encoded[256];
            size_t encoded_size;

            memset(&request, 0, sizeof(request));
            snprintf(request.agent_name, sizeof(request.agent_name), "truck42");
            snprintf(request.fingerprint_hex, sizeof(request.fingerprint_hex), "%s", TRUCK_FINGERPRINT);
            encoded_size = AdminPinAddMessage_Encode(&request, encoded, sizeof(encoded));

            sendControlFrom(ADMIN_PEER, encoded, encoded_size);
            reply_type = lastReply(&reply, AdminPinAddReplyMessage_Decode);

            expect(reply_type).toBe(kMESSAGE_TYPE_ADMIN_PIN_ADD_REPLY);
            expect(reply.status).toBe(ADMIN_STATUS_OK);
            expect((const char *)identity_store.names[0]).toBe("truck42");
            expect((const char *)identity_store.fingerprints[0]).toBe(TRUCK_FINGERPRINT);
            expect(identity_store.enrolled[0]).toBe(true);
        });

        it("re-keys a name pinned to another fingerprint when the admin asks to replace it", []() {
            uint8_t reply_type;
            AdminPinAddReplyMessage reply;

            IdentityStoreMock_Preload(&identity_store, "truck42", OTHER_FINGERPRINT);
            sendPinAdd("truck42", TRUCK_FINGERPRINT, ADMIN_PIN_ADD_FLAG_REPLACE);
            reply_type = lastReply(&reply, AdminPinAddReplyMessage_Decode);

            expect(reply_type).toBe(kMESSAGE_TYPE_ADMIN_PIN_ADD_REPLY);
            expect(reply.status).toBe(ADMIN_STATUS_OK);
            expect((const char *)identity_store.fingerprints[0]).toBe(TRUCK_FINGERPRINT);
            expect(identity_store.enrolled[0]).toBe(true);
        });

        it("refuses a name pinned to another fingerprint without the replace flag", []() {
            AdminPinAddReplyMessage reply;

            IdentityStoreMock_Preload(&identity_store, "truck42", OTHER_FINGERPRINT);
            sendPinAdd("truck42", TRUCK_FINGERPRINT, 0);
            lastReply(&reply, AdminPinAddReplyMessage_Decode);

            expect(reply.status).toBe(ADMIN_STATUS_PIN_FAILED);
            expect((const char *)identity_store.fingerprints[0]).toBe(OTHER_FINGERPRINT);
        });
    });

    describe("client control plane", []() {
        beforeEach([]() {
            HubTransportPortMock_Reset(&transport);
            Broker_Init(&broker, &transport.port, NULL, NULL, NULL, false);
            events = Broker_Events(&broker);
            BrokerDriver_ConnectAgent(&events, &transport, AGENT_PEER, &truck_registration);
            BrokerDriver_ConnectClient(&events, CLIENT_PEER);
        });

        it("answers list with the catalogue", []() {
            ListMessage list = { 0 };
            ListReplyMessage reply;
            MessageHeader header;
            uint8_t encoded[128];
            size_t encoded_size = ListMessage_Encode(&list, encoded, sizeof(encoded));

            events.on_peer_control(events.context, CLIENT_PEER, encoded, encoded_size, 0);
            MessageHeader_Decode(&header, transport.control_log[0], transport.control_sizes[0]);
            ListReplyMessage_Decode(&reply, transport.control_log[0] + MESSAGE_HEADER_SIZE, header.length);

            expect(header.type).toBe(kMESSAGE_TYPE_LIST_REPLY);
            expect(reply.count).toBe(2);
            expect((const char *)reply.entries[0].agent_name).toBe("truck42");
        });

        it("does not answer list to a peer that has not said hello", []() {
            connectPeerFrom(AWAITING_PEER_BASE, QUIET_HOST);

            expect(answersToList(AWAITING_PEER_BASE)).toBe(0);
        });

        it("does not answer list to an agent", []() {
            expect(answersToList(AGENT_PEER)).toBe(0);
        });

        it("acknowledges an open with a channel", []() {
            uint32_t interface_id = BrokerDriver_InterfaceIdAt(&events, &transport, 0);
            OpenMessage open = { interface_id, 0 };
            OpenAckMessage ack;
            MessageHeader header;
            uint8_t encoded[128];
            size_t encoded_size = OpenMessage_Encode(&open, encoded, sizeof(encoded));

            events.on_peer_control(events.context, CLIENT_PEER, encoded, encoded_size, 0);
            MessageHeader_Decode(&header, transport.control_log[0], transport.control_sizes[0]);
            OpenAckMessage_Decode(&ack, transport.control_log[0] + MESSAGE_HEADER_SIZE, header.length);

            expect(header.type).toBe(kMESSAGE_TYPE_OPEN_ACK);
            expect(ack.status).toBe(OPEN_STATUS_OK);
            expect(ack.interface_id).toBe(interface_id);
        });

        it("rejects opening an unknown interface", []() {
            OpenMessage open = { 9999, 0 };
            OpenAckMessage ack;
            MessageHeader header;
            uint8_t encoded[128];
            size_t encoded_size = OpenMessage_Encode(&open, encoded, sizeof(encoded));

            events.on_peer_control(events.context, CLIENT_PEER, encoded, encoded_size, 0);
            MessageHeader_Decode(&header, transport.control_log[0], transport.control_sizes[0]);
            OpenAckMessage_Decode(&ack, transport.control_log[0] + MESSAGE_HEADER_SIZE, header.length);

            expect(ack.status).toBe(1);
        });
    });

    describe("reliable channels", []() {
        beforeEach([]() {
            HubTransportPortMock_Reset(&transport);
            Broker_Init(&broker, &transport.port, NULL, NULL, NULL, false);
            events = Broker_Events(&broker);
        });

        it("acknowledges a reliable open when both peers advertise the capability", []() {
            uint32_t interface_id;

            BrokerDriver_ConnectAgentWithCapabilities(&events, &transport, AGENT_PEER, &truck_registration, HELLO_CAP_RELIABLE_CHANNELS);
            BrokerDriver_ConnectClientWithCapabilities(&events, CLIENT_PEER, HELLO_CAP_RELIABLE_CHANNELS);
            interface_id = BrokerDriver_InterfaceIdAt(&events, &transport, 0);

            expect(openReliableStatus(CLIENT_PEER, interface_id)).toBe(OPEN_STATUS_OK);
        });

        it("marks the owning-agent channel reliable after a reliable open", []() {
            uint32_t interface_id;

            BrokerDriver_ConnectAgentWithCapabilities(&events, &transport, AGENT_PEER, &truck_registration, HELLO_CAP_RELIABLE_CHANNELS);
            BrokerDriver_ConnectClientWithCapabilities(&events, CLIENT_PEER, HELLO_CAP_RELIABLE_CHANNELS);
            interface_id = BrokerDriver_InterfaceIdAt(&events, &transport, 0);

            openReliableStatus(CLIENT_PEER, interface_id);

            expect(transport.channel_mode_count).toBe((uint32_t)1);
            expect(transport.last_channel_mode_peer).toBe((uint32_t)AGENT_PEER);
            expect(transport.last_channel_mode_reliable).toBe(true);
        });

        it("does not touch the channel mode on a lossy open", []() {
            uint32_t interface_id;

            BrokerDriver_ConnectAgentWithCapabilities(&events, &transport, AGENT_PEER, &truck_registration, HELLO_CAP_RELIABLE_CHANNELS);
            BrokerDriver_ConnectClientWithCapabilities(&events, CLIENT_PEER, HELLO_CAP_RELIABLE_CHANNELS);
            interface_id = BrokerDriver_InterfaceIdAt(&events, &transport, 0);

            BrokerDriver_OpenInterface(&events, &transport, CLIENT_PEER, interface_id, 0);

            expect(transport.channel_mode_count).toBe((uint32_t)0);
        });

        it("rejects a reliable open when the client lacks the capability", []() {
            uint32_t interface_id;

            BrokerDriver_ConnectAgentWithCapabilities(&events, &transport, AGENT_PEER, &truck_registration, HELLO_CAP_RELIABLE_CHANNELS);
            BrokerDriver_ConnectClientWithCapabilities(&events, CLIENT_PEER, 0);
            interface_id = BrokerDriver_InterfaceIdAt(&events, &transport, 0);

            expect(openReliableStatus(CLIENT_PEER, interface_id)).toBe(OPEN_STATUS_RELIABLE_UNSUPPORTED);
        });

        it("rejects a reliable open when the owning agent lacks the capability", []() {
            uint32_t interface_id;

            BrokerDriver_ConnectAgentWithCapabilities(&events, &transport, AGENT_PEER, &truck_registration, 0);
            BrokerDriver_ConnectClientWithCapabilities(&events, CLIENT_PEER, HELLO_CAP_RELIABLE_CHANNELS);
            interface_id = BrokerDriver_InterfaceIdAt(&events, &transport, 0);

            expect(openReliableStatus(CLIENT_PEER, interface_id)).toBe(OPEN_STATUS_RELIABLE_UNSUPPORTED);
        });

        it("rejects a reliable open when no reliable stream is left to the agent", []() {
            uint32_t interface_id;

            BrokerDriver_ConnectAgentWithCapabilities(&events, &transport, AGENT_PEER, &truck_registration, HELLO_CAP_RELIABLE_CHANNELS);
            BrokerDriver_ConnectClientWithCapabilities(&events, CLIENT_PEER, HELLO_CAP_RELIABLE_CHANNELS);
            interface_id = BrokerDriver_InterfaceIdAt(&events, &transport, 0);
            transport.exhausted_peer = AGENT_PEER;

            expect(openReliableStatus(CLIENT_PEER, interface_id)).toBe(OPEN_STATUS_RELIABLE_EXHAUSTED);
        });
    });

    describe("reliable delivery with a full destination", []() {
        beforeEach([]() {
            HubTransportPortMock_Reset(&transport);
            Broker_Init(&broker, &transport.port, NULL, NULL, NULL, false);
            events = Broker_Events(&broker);
            BrokerDriver_ConnectAgentWithCapabilities(
                &events,
                &transport,
                AGENT_PEER,
                &truck_registration,
                HELLO_CAP_RELIABLE_CHANNELS
            );
            openSubscribersBehindOneFullReliableClient();
        });

        it("keeps relaying to every other subscriber while a reliable one is full", []() {
            bool accepted;

            accepted = sendAgentFrame();

            expect(accepted).toBe(true);
            expect(framesTo(CLIENT_PEER)).toBe((uint8_t)1);
            expect(framesTo(CLIENT_PEER + 1)).toBe((uint8_t)0);
            expect(framesTo(CLIENT_PEER + 2)).toBe((uint8_t)1);
        });

        it("disconnects a reliable subscriber that cannot take a frame", []() {
            ErrorMessage error;
            uint8_t error_type;

            HubTransportPortMock_Reset(&transport);
            transport.full_peer = CLIENT_PEER + 1;

            sendAgentFrame();
            error_type = lastReply(&error, ErrorMessage_Decode);

            expect(error_type).toBe(kMESSAGE_TYPE_ERROR);
            expect(error.code).toBe((uint16_t)kERROR_CODE_SLOW_CONSUMER);
            expect(transport.close_count).toBe(1);
            expect(transport.last_closed_peer).toBe((uint32_t)(CLIENT_PEER + 1));
        });

        it("holds a client's frame while the agent's reliable leg is full", []() {
            uint32_t interface_id = BrokerDriver_InterfaceIdAt(&events, &transport, 0);
            uint8_t channel;
            bool held;
            bool accepted;

            transport.full_peer = 0;
            channel = BrokerDriver_OpenInterface(&events, &transport, CLIENT_PEER, interface_id, OPEN_FLAG_RELIABLE | OPEN_FLAG_WANT_WRITE);
            transport.full_peer = AGENT_PEER;
            held = !writeFrom(CLIENT_PEER, channel);
            transport.full_peer = 0;
            accepted = writeFrom(CLIENT_PEER, channel);

            expect(held).toBe(true);
            expect(accepted).toBe(true);
            expect(framesTo(AGENT_PEER)).toBe((uint8_t)1);
            expect(transport.close_count).toBe(0);
        });
    });

    describe("reliable mode revert", []() {
        beforeEach([]() {
            HubTransportPortMock_Reset(&transport);
            AuthorizationMock_Reset(&authorization);
            Broker_Init(&broker, &transport.port, NULL, &authorization.port, NULL, false);
            events = Broker_Events(&broker);
            BrokerDriver_ConnectAgentWithCapabilities(
                &events,
                &transport,
                AGENT_PEER,
                &truck_registration,
                HELLO_CAP_RELIABLE_CHANNELS
            );
            BrokerDriver_ConnectClientWithCapabilities(&events, CLIENT_PEER, HELLO_CAP_RELIABLE_CHANNELS);
            BrokerDriver_ConnectClientWithCapabilities(&events, CLIENT_PEER + 1, HELLO_CAP_RELIABLE_CHANNELS);
            reliable_interface_id = BrokerDriver_InterfaceIdAt(&events, &transport, 0);
        });

        it("reverts the agent channel when its last reliable client disconnects", []() {
            openReliableChannel(CLIENT_PEER);

            events.on_peer_disconnected(events.context, CLIENT_PEER, 0);

            expect(transport.channel_mode_count).toBe((uint32_t)1);
            expect(transport.channel_mode_peers[0]).toBe((uint32_t)AGENT_PEER);
            expect(transport.channel_mode_reliable[0]).toBe(false);
        });

        it("closes the client leg when the agent returns with no reliable stream left", []() {
            uint8_t channel;

            channel = openReliableChannel(CLIENT_PEER);
            transport.exhausted_peer = AGENT_PEER;

            reconnectReliableAgent();

            expect(transport.channel_mode_peers[1]).toBe((uint32_t)CLIENT_PEER);
            expect(transport.channel_mode_channels[1]).toBe(channel);
            expect(transport.channel_mode_reliable[1]).toBe(false);
        });

        it("tells the client its reliable channel is gone when the agent returns with no reliable stream left", []() {
            uint16_t error_code;

            openReliableChannel(CLIENT_PEER);
            transport.exhausted_peer = AGENT_PEER;

            reconnectReliableAgent();
            error_code = errorCodeTo(CLIENT_PEER);

            expect(error_code).toBe((uint16_t)kERROR_CODE_RELIABLE_EXHAUSTED);
        });

        it("keeps the agent channel reliable while another client still holds it", []() {
            openReliableChannel(CLIENT_PEER);
            openReliableChannel(CLIENT_PEER + 1);

            events.on_peer_disconnected(events.context, CLIENT_PEER, 0);

            expect(transport.channel_mode_count).toBe((uint32_t)0);
        });

        it("closes the client leg and then the agent leg on CLOSE", []() {
            uint8_t channel;

            channel = openReliableChannel(CLIENT_PEER);

            closeChannel(CLIENT_PEER, channel);

            expect(transport.channel_mode_count).toBe((uint32_t)2);
            expect(transport.channel_mode_peers[0]).toBe((uint32_t)CLIENT_PEER);
            expect(transport.channel_mode_channels[0]).toBe(channel);
            expect(transport.channel_mode_reliable[0]).toBe(false);
            expect(transport.channel_mode_peers[1]).toBe((uint32_t)AGENT_PEER);
            expect(transport.channel_mode_reliable[1]).toBe(false);
        });

        it("closes the client leg of a reliable channel closed while its agent is away", []() {
            uint8_t channel;

            channel = openReliableChannel(CLIENT_PEER);
            events.on_peer_disconnected(events.context, AGENT_PEER, 0);

            closeChannel(CLIENT_PEER, channel);

            expect(transport.channel_mode_count).toBe((uint32_t)1);
            expect(transport.channel_mode_peers[0]).toBe((uint32_t)CLIENT_PEER);
            expect(transport.channel_mode_channels[0]).toBe(channel);
            expect(transport.channel_mode_reliable[0]).toBe(false);
        });

        it("closes the client leg when the agent returns and the client may no longer read", []() {
            uint8_t channel;

            connectClientWithFingerprintAndCapabilities(CLIENT_PEER + 2, TRUCK_FINGERPRINT, HELLO_CAP_RELIABLE_CHANNELS);
            channel = openReliableChannel(CLIENT_PEER + 2);
            AuthorizationMock_Grant(&authorization, TRUCK_FINGERPRINT, "truck42", "can0", false, false);

            reconnectReliableAgent();

            expect(transport.channel_mode_peers[0]).toBe((uint32_t)(CLIENT_PEER + 2));
            expect(transport.channel_mode_channels[0]).toBe(channel);
            expect(transport.channel_mode_reliable[0]).toBe(false);
        });

        it("leaves channel modes alone when a lossy channel closes", []() {
            uint8_t channel;

            channel = BrokerDriver_OpenInterface(&events, &transport, CLIENT_PEER, reliable_interface_id, 0);

            closeChannel(CLIENT_PEER, channel);

            expect(transport.channel_mode_count).toBe((uint32_t)0);
        });
    });

    describe("frame routing", []() {
        beforeEach([]() {
            uint32_t interface_id;

            HubTransportPortMock_Reset(&transport);
            Broker_Init(&broker, &transport.port, NULL, NULL, NULL, false);
            events = Broker_Events(&broker);
            BrokerDriver_ConnectAgent(&events, &transport, AGENT_PEER, &truck_registration);
            BrokerDriver_ConnectClient(&events, CLIENT_PEER);
            interface_id = BrokerDriver_InterfaceIdAt(&events, &transport, 1);
            client_channel = BrokerDriver_OpenInterface(&events, &transport, CLIENT_PEER, interface_id, 0);
        });

        it("forwards an agent frame to the subscribed client", []() {
            FrameMessage frame = { 0x123, 1000, 1, 2, 0, 0, { 0xAA, 0xBB } };
            FrameMessage routed = { 0 };
            MessageHeader header;
            uint8_t encoded[128];
            size_t encoded_size = FrameMessage_Encode(&frame, encoded, sizeof(encoded));

            events.on_peer_frame(events.context, AGENT_PEER, encoded, encoded_size);
            MessageHeader_Decode(&header, transport.frame_log[0], transport.frame_sizes[0]);
            FrameMessage_Decode(&routed, transport.frame_log[0] + MESSAGE_HEADER_SIZE, header.length);

            expect(transport.frame_count).toBe(1);
            expect(transport.frame_peers[0]).toBe((uint32_t)CLIENT_PEER);
            expect(routed.can_id).toBe((uint32_t)0x123);
            expect(routed.channel).toBe(client_channel);
            expect(routed.payload).toEqual(frame.payload);
        });

        it("forwards an agent error frame only to the channel that asked for it", []() {
            FrameMessage frame = { FRAME_CAN_ID_FLAG_ERR | 0x004, 1000, 1, 8, 0, 0, { 0 } };
            FrameMessage routed = { 0 };
            MessageHeader header;
            uint8_t encoded[128];
            size_t encoded_size = FrameMessage_Encode(&frame, encoded, sizeof(encoded));
            uint32_t interface_id;
            uint8_t error_channel;

            interface_id = BrokerDriver_InterfaceIdAt(&events, &transport, 1);
            error_channel = BrokerDriver_OpenInterface(&events, &transport, CLIENT_PEER, interface_id, OPEN_FLAG_ERROR_FRAMES);

            events.on_peer_frame(events.context, AGENT_PEER, encoded, encoded_size);
            MessageHeader_Decode(&header, transport.frame_log[0], transport.frame_sizes[0]);
            FrameMessage_Decode(&routed, transport.frame_log[0] + MESSAGE_HEADER_SIZE, header.length);

            expect(transport.frame_count).toBe(1);
            expect(routed.channel).toBe(error_channel);
            expect(routed.can_id).toBe((uint32_t)(FRAME_CAN_ID_FLAG_ERR | 0x004));
        });

        it("drops a client error frame instead of injecting it", []() {
            FrameMessage frame = { FRAME_CAN_ID_FLAG_ERR | 0x004, 2000, client_channel, 8, 0, 0, { 0 } };
            uint8_t encoded[128];
            size_t encoded_size = FrameMessage_Encode(&frame, encoded, sizeof(encoded));

            events.on_peer_frame(events.context, CLIENT_PEER, encoded, encoded_size);

            expect(transport.frame_count).toBe(0);
        });

        it("forwards a client frame to the owning agent with its channel", []() {
            FrameMessage frame = { 0x456, 2000, client_channel, 1, 0, 0, { 0x55 } };
            FrameMessage routed;
            MessageHeader header;
            uint8_t encoded[128];
            size_t encoded_size = FrameMessage_Encode(&frame, encoded, sizeof(encoded));

            events.on_peer_frame(events.context, CLIENT_PEER, encoded, encoded_size);
            MessageHeader_Decode(&header, transport.frame_log[0], transport.frame_sizes[0]);
            FrameMessage_Decode(&routed, transport.frame_log[0] + MESSAGE_HEADER_SIZE, header.length);

            expect(transport.frame_count).toBe(1);
            expect(transport.frame_peers[0]).toBe((uint32_t)AGENT_PEER);
            expect(routed.channel).toBe(1);
        });

        it("drops agent frames on channels nobody opened", []() {
            FrameMessage frame = { 0x123, 1000, 0, 1, 0, 0, { 0x55 } };
            uint8_t encoded[128];
            size_t encoded_size = FrameMessage_Encode(&frame, encoded, sizeof(encoded));

            events.on_peer_frame(events.context, AGENT_PEER, encoded, encoded_size);

            expect(transport.frame_count).toBe(0);
        });

        it("stops routing after the agent disconnects", []() {
            FrameMessage frame = { 0x456, 2000, client_channel, 1, 0, 0, { 0x55 } };
            uint8_t encoded[128];
            size_t encoded_size = FrameMessage_Encode(&frame, encoded, sizeof(encoded));

            events.on_peer_disconnected(events.context, AGENT_PEER, 0);

            events.on_peer_frame(events.context, CLIENT_PEER, encoded, encoded_size);

            expect(transport.frame_count).toBe(0);
        });

        it("resumes routing to the same channel once after the agent reconnects", []() {
            FrameMessage frame = { 0x123, 1000, 1, 1, 0, 0, { 0x55 } };
            FrameMessage routed;
            MessageHeader header;
            uint8_t encoded[128];
            size_t encoded_size = FrameMessage_Encode(&frame, encoded, sizeof(encoded));

            events.on_peer_disconnected(events.context, AGENT_PEER, 0);
            BrokerDriver_ConnectAgent(&events, &transport, AGENT_PEER, &truck_registration);
            HubTransportPortMock_Reset(&transport);

            events.on_peer_frame(events.context, AGENT_PEER, encoded, encoded_size);
            MessageHeader_Decode(&header, transport.frame_log[0], transport.frame_sizes[0]);
            FrameMessage_Decode(&routed, transport.frame_log[0] + MESSAGE_HEADER_SIZE, header.length);

            expect(transport.frame_count).toBe(1);
            expect(transport.frame_peers[0]).toBe((uint32_t)CLIENT_PEER);
            expect(routed.channel).toBe(client_channel);
        });

        it("paces writes to a rate-limited agent interface, parking the excess", []() {
            InterfaceStatusMessage status;
            FrameMessage frame = { 0x456, 2000, client_channel, 64, FRAME_FLAG_FD, 0, { 0x55 } };
            uint8_t encoded[512];
            size_t encoded_size;
            uint8_t i;

            memset(&status, 0, sizeof(status));
            status.interface_count = 1;
            status.entries[0].channel = 1;
            status.entries[0].advertised_rate = 1000;
            encoded_size = InterfaceStatusMessage_Encode(&status, encoded, sizeof(encoded));
            sendControlFrom(AGENT_PEER, encoded, encoded_size);

            encoded_size = FrameMessage_Encode(&frame, encoded, sizeof(encoded));
            for(i=0; i<14; i++) {
                events.on_peer_frame(events.context, CLIENT_PEER, encoded, encoded_size);
            }

            expect(transport.frame_count > 0).toBe(true);
            expect(transport.frame_count < 14).toBe(true);
        });

        it("drains the parked paced frames as credit refills over time", []() {
            InterfaceStatusMessage status;
            FrameMessage frame = { 0x456, 2000, client_channel, 64, FRAME_FLAG_FD, 0, { 0x55 } };
            uint8_t encoded[512];
            size_t encoded_size;
            int parked_at;
            uint8_t i;

            memset(&status, 0, sizeof(status));
            status.interface_count = 1;
            status.entries[0].channel = 1;
            status.entries[0].advertised_rate = 1000;
            encoded_size = InterfaceStatusMessage_Encode(&status, encoded, sizeof(encoded));
            sendControlFrom(AGENT_PEER, encoded, encoded_size);

            encoded_size = FrameMessage_Encode(&frame, encoded, sizeof(encoded));
            for(i=0; i<14; i++) {
                events.on_peer_frame(events.context, CLIENT_PEER, encoded, encoded_size);
            }
            parked_at = transport.frame_count;

            Broker_Tick(&broker, 20000000);

            expect(transport.frame_count > parked_at).toBe(true);
        });

        it("keeps the full poll timeout when no paced frames wait", []() {
            expect(Broker_NextTimeoutMs(&broker, 100)).toBe(100);
        });

        it("shortens the poll timeout while paced frames await credit", []() {
            InterfaceStatusMessage status;
            FrameMessage frame = { 0x456, 2000, client_channel, 64, FRAME_FLAG_FD, 0, { 0x55 } };
            uint8_t encoded[512];
            size_t encoded_size;
            uint8_t i;

            memset(&status, 0, sizeof(status));
            status.interface_count = 1;
            status.entries[0].channel = 1;
            status.entries[0].advertised_rate = 100000;
            encoded_size = InterfaceStatusMessage_Encode(&status, encoded, sizeof(encoded));
            sendControlFrom(AGENT_PEER, encoded, encoded_size);

            encoded_size = FrameMessage_Encode(&frame, encoded, sizeof(encoded));
            for(i=0; i<14; i++) {
                events.on_peer_frame(events.context, CLIENT_PEER, encoded, encoded_size);
            }

            expect(Broker_NextTimeoutMs(&broker, 100) < 100).toBe(true);
        });

        it("paces to the credit when the agent backs off below the advertised rate", []() {
            InterfaceStatusMessage status;
            FrameMessage frame = { 0x456, 2000, client_channel, 64, FRAME_FLAG_FD, 0, { 0x55 } };
            uint8_t encoded[512];
            size_t encoded_size;
            uint8_t i;

            memset(&status, 0, sizeof(status));
            status.interface_count = 1;
            status.entries[0].channel = 1;
            status.entries[0].advertised_rate = 800000;
            status.entries[0].credit = 8000;
            encoded_size = InterfaceStatusMessage_Encode(&status, encoded, sizeof(encoded));
            sendControlFrom(AGENT_PEER, encoded, encoded_size);

            encoded_size = FrameMessage_Encode(&frame, encoded, sizeof(encoded));
            for(i=0; i<14; i++) {
                events.on_peer_frame(events.context, CLIENT_PEER, encoded, encoded_size);
            }

            expect(Broker_NextTimeoutMs(&broker, 100) > 10).toBe(true);
        });

        it("relays the paced rate to a client with the interface open", []() {
            InterfaceStatusMessage agent_status;
            InterfaceStatusMessage relayed;
            MessageHeader header;
            uint8_t encoded[512];
            size_t encoded_size;
            int found = -1;
            int i;

            memset(&agent_status, 0, sizeof(agent_status));
            agent_status.interface_count = 1;
            agent_status.entries[0].channel = 1;
            agent_status.entries[0].advertised_rate = 250000;
            encoded_size = InterfaceStatusMessage_Encode(&agent_status, encoded, sizeof(encoded));

            sendControlFrom(AGENT_PEER, encoded, encoded_size);
            for(i=0; i<transport.control_count; i++) {
                MessageHeader_Decode(&header, transport.control_log[i], transport.control_sizes[i]);
                if (transport.control_peers[i] == (uint32_t)CLIENT_PEER && header.type == kMESSAGE_TYPE_INTERFACE_STATUS) {
                    found = i;
                    InterfaceStatusMessage_Decode(&relayed, transport.control_log[i] + MESSAGE_HEADER_SIZE, header.length);
                }
            }

            expect(found >= 0).toBe(true);
            expect(relayed.entries[0].channel).toBe(client_channel);
            expect(relayed.entries[0].advertised_rate).toBe((uint32_t)200000);
        });

        it("delivers only frames matching the channel subscribe filter", []() {
            SubscribeMessage subscribe = { client_channel, 1, { { 0x100, 0x700 } } };
            FrameMessage matching = { 0x123, 1000, 1, 1, 0, 0, { 0x11 } };
            FrameMessage other = { 0x223, 1000, 1, 1, 0, 0, { 0x22 } };
            FrameMessage routed;
            MessageHeader header;
            uint8_t encoded[128];
            size_t encoded_size;

            encoded_size = SubscribeMessage_Encode(&subscribe, encoded, sizeof(encoded));
            sendControlFrom(CLIENT_PEER, encoded, encoded_size);

            encoded_size = FrameMessage_Encode(&other, encoded, sizeof(encoded));
            events.on_peer_frame(events.context, AGENT_PEER, encoded, encoded_size);
            encoded_size = FrameMessage_Encode(&matching, encoded, sizeof(encoded));
            events.on_peer_frame(events.context, AGENT_PEER, encoded, encoded_size);

            MessageHeader_Decode(&header, transport.frame_log[0], transport.frame_sizes[0]);
            FrameMessage_Decode(&routed, transport.frame_log[0] + MESSAGE_HEADER_SIZE, header.length);

            expect(transport.frame_count).toBe(1);
            expect(routed.can_id).toBe((uint32_t)0x123);
        });

        it("resumes passing every frame after an empty subscribe", []() {
            SubscribeMessage filtered = { client_channel, 1, { { 0x100, 0x700 } } };
            SubscribeMessage cleared = { client_channel, 0, {} };
            FrameMessage other = { 0x223, 1000, 1, 1, 0, 0, { 0x22 } };
            uint8_t encoded[128];
            size_t encoded_size;

            encoded_size = SubscribeMessage_Encode(&filtered, encoded, sizeof(encoded));
            sendControlFrom(CLIENT_PEER, encoded, encoded_size);
            encoded_size = SubscribeMessage_Encode(&cleared, encoded, sizeof(encoded));
            sendControlFrom(CLIENT_PEER, encoded, encoded_size);

            encoded_size = FrameMessage_Encode(&other, encoded, sizeof(encoded));
            events.on_peer_frame(events.context, AGENT_PEER, encoded, encoded_size);

            expect(transport.frame_count).toBe(1);
        });
    });

    describe("liveness", []() {
        beforeEach([]() {
            HubTransportPortMock_Reset(&transport);
            Broker_Init(&broker, &transport.port, NULL, NULL, NULL, false);
            events = Broker_Events(&broker);
            connectPeer(AGENT_PEER, NULL, false);
        });

        it("answers ping with pong", []() {
            MessageHeader ping = { kMESSAGE_TYPE_PING, 0, 0 };
            MessageHeader reply;
            uint8_t encoded[MESSAGE_HEADER_SIZE];

            MessageHeader_Encode(&ping, encoded, sizeof(encoded));

            events.on_peer_control(events.context, AGENT_PEER, encoded, sizeof(encoded), 0);
            MessageHeader_Decode(&reply, transport.control_log[0], transport.control_sizes[0]);

            expect(transport.control_count).toBe(1);
            expect(reply.type).toBe(kMESSAGE_TYPE_PING);
            expect(reply.flags).toBe(0x01);
        });
    });

    describe("admission before hello", []() {
        beforeEach([]() {
            HubTransportPortMock_Reset(&transport);
            Broker_Init(&broker, &transport.port, NULL, NULL, NULL, false);
            events = Broker_Events(&broker);
        });

        it("refuses a host that already has four peers awaiting hello", []() {
            connectPeersAwaitingHelloFrom(CROWDED_HOST, PER_HOST_SHARE + 1);

            expect(transport.close_count).toBe(1);
            expect(transport.last_closed_peer).toBe((uint32_t)(AWAITING_PEER_BASE + PER_HOST_SHARE));
        });

        it("admits another host while one host is at its share", []() {
            connectPeersAwaitingHelloFrom(CROWDED_HOST, PER_HOST_SHARE);

            connectPeerFrom(AWAITING_PEER_BASE + PER_HOST_SHARE, QUIET_HOST);

            expect(transport.close_count).toBe(0);
        });

        it("frees the host's share once a peer says hello", []() {
            connectPeersAwaitingHelloFrom(CROWDED_HOST, PER_HOST_SHARE);
            sayHelloAsClient(AWAITING_PEER_BASE);

            connectPeerFrom(AWAITING_PEER_BASE + PER_HOST_SHARE, CROWDED_HOST);

            expect(transport.close_count).toBe(0);
        });

        it("keeps half the table for peers that said hello", []() {
            connectPeersAwaitingHelloFromDistinctHosts(HUB_WIDE_SHARE + 1);

            expect(transport.close_count).toBe(1);
            expect(transport.last_closed_peer).toBe((uint32_t)(AWAITING_PEER_BASE + HUB_WIDE_SHARE));
        });

        it("always admits a local peer", []() {
            connectPeersAwaitingHelloFromDistinctHosts(HUB_WIDE_SHARE);

            connectPeer(ADMIN_PEER, NULL, true);

            expect(transport.close_count).toBe(0);
        });
    });

    describe("admin plane", []() {
        beforeEach([]() {
            HubTransportPortMock_Reset(&transport);
            IdentityStoreMock_Reset(&identity_store);
            Broker_Init(&broker, &transport.port, &identity_store.port, NULL, NULL, false);
            events = Broker_Events(&broker);
            BrokerDriver_ConnectAgent(&events, &transport, AGENT_PEER, &truck_registration);
            BrokerDriver_ConnectClient(&events, CLIENT_PEER);
            BrokerDriver_ConnectAdmin(&events, ADMIN_PEER);
        });

        it("closes a non-local peer claiming the admin role telling it why", []() {
            HelloMessage hello = { PROTOCOL_VERSION, kPEER_ROLE_ADMIN, 0, "" };
            ErrorMessage error;
            uint8_t error_type;
            uint8_t encoded[128];
            size_t encoded_size = HelloMessage_Encode(&hello, encoded, sizeof(encoded));

            connectPeer(999, NULL, false);

            sendControlFrom(999, encoded, encoded_size);
            error_type = lastReply(&error, ErrorMessage_Decode);

            expect(error_type).toBe(kMESSAGE_TYPE_ERROR);
            expect(error.code).toBe(kERROR_CODE_ROLE_REJECTED);
            expect(transport.close_count).toBe(1);
            expect(transport.last_closed_peer).toBe((uint32_t)999);
        });

        it("answers status with peer and interface counters", []() {
            AdminStatusReplyMessage reply;
            uint8_t reply_type;
            uint8_t encoded[128];
            size_t encoded_size = AdminStatusMessage_Encode(encoded, sizeof(encoded));

            sendControlFrom(ADMIN_PEER, encoded, encoded_size);
            reply_type = lastReply(&reply, AdminStatusReplyMessage_Decode);

            expect(reply_type).toBe(kMESSAGE_TYPE_ADMIN_STATUS_REPLY);
            expect(reply.peer_count).toBe(3);
            expect(reply.agent_count).toBe(1);
            expect(reply.client_count).toBe(1);
            expect(reply.interface_count).toBe(2);
        });

        it("ignores admin requests from non-admin peers", []() {
            uint8_t encoded[128];
            size_t encoded_size = AdminStatusMessage_Encode(encoded, sizeof(encoded));

            sendControlFrom(CLIENT_PEER, encoded, encoded_size);

            expect(transport.control_count).toBe(0);
        });

        it("records agent tx-drop counters and surfaces them in interfaces", []() {
            InterfaceStatusMessage status;
            AdminInterfacesMessage request = { 0 };
            AdminInterfacesReplyMessage reply;
            uint8_t reply_type;
            uint8_t encoded[512];
            size_t encoded_size;

            memset(&status, 0, sizeof(status));
            status.interface_count = 2;
            status.entries[0].channel = 0;
            status.entries[1].channel = 1;
            status.entries[1].tx_dropped = 17;
            encoded_size = InterfaceStatusMessage_Encode(&status, encoded, sizeof(encoded));
            sendControlFrom(AGENT_PEER, encoded, encoded_size);

            encoded_size = AdminInterfacesMessage_Encode(&request, encoded, sizeof(encoded));
            sendControlFrom(ADMIN_PEER, encoded, encoded_size);
            reply_type = lastReply(&reply, AdminInterfacesReplyMessage_Decode);

            expect(reply_type).toBe(kMESSAGE_TYPE_ADMIN_INTERFACES_REPLY);
            expect(reply.count).toBe(2);
            expect((const char *)reply.entries[1].interface_name).toBe("can1");
            expect(reply.entries[1].tx_dropped).toBe((uint64_t)17);
            expect(reply.entries[0].tx_dropped).toBe((uint64_t)0);
        });

        it("ignores an interface status from a non-agent peer", []() {
            InterfaceStatusMessage status;
            AdminInterfacesMessage request = { 0 };
            AdminInterfacesReplyMessage reply;
            uint8_t encoded[512];
            size_t encoded_size;

            memset(&status, 0, sizeof(status));
            status.interface_count = 2;
            status.entries[1].channel = 1;
            status.entries[1].tx_dropped = 99;
            encoded_size = InterfaceStatusMessage_Encode(&status, encoded, sizeof(encoded));
            sendControlFrom(CLIENT_PEER, encoded, encoded_size);

            encoded_size = AdminInterfacesMessage_Encode(&request, encoded, sizeof(encoded));
            sendControlFrom(ADMIN_PEER, encoded, encoded_size);
            lastReply(&reply, AdminInterfacesReplyMessage_Decode);

            expect(reply.entries[1].tx_dropped).toBe((uint64_t)0);
        });

        it("lists the live peers with role and agent name", []() {
            AdminPeersMessage request = { 0 };
            AdminPeersReplyMessage reply;
            uint8_t reply_type;
            uint8_t encoded[128];
            size_t encoded_size = AdminPeersMessage_Encode(&request, encoded, sizeof(encoded));

            sendControlFrom(ADMIN_PEER, encoded, encoded_size);
            reply_type = lastReply(&reply, AdminPeersReplyMessage_Decode);

            expect(reply_type).toBe(kMESSAGE_TYPE_ADMIN_PEERS_REPLY);
            expect(reply.count).toBe(3);
            expect(reply.entries[0].peer_id).toBe((uint32_t)AGENT_PEER);
            expect(reply.entries[0].role).toBe(kPEER_ROLE_AGENT);
            expect((const char *)reply.entries[0].agent_name).toBe("truck42");
            expect(reply.entries[1].role).toBe(kPEER_ROLE_CLIENT);
            expect(reply.entries[2].role).toBe(kPEER_ROLE_ADMIN);
        });

        it("answers with a full page of peers", []() {
            AdminPeersMessage request = { 0 };
            AdminPeersReplyMessage reply;
            uint8_t reply_type;
            uint8_t encoded[128];
            size_t encoded_size = AdminPeersMessage_Encode(&request, encoded, sizeof(encoded));
            uint32_t i;

            for(i=0; i<ADMIN_PEERS_REPLY_ENTRIES_MAX; i++) {
                BrokerDriver_ConnectClient(&events, ADMIN_PEER + 1 + i);
            }
            HubTransportPortMock_Reset(&transport);

            sendControlFrom(ADMIN_PEER, encoded, encoded_size);
            reply_type = lastReply(&reply, AdminPeersReplyMessage_Decode);

            expect(reply_type).toBe(kMESSAGE_TYPE_ADMIN_PEERS_REPLY);
            expect(reply.count).toBe(ADMIN_PEERS_REPLY_ENTRIES_MAX);
            expect(reply.flags & ADMIN_REPLY_FLAG_MORE).toBe(ADMIN_REPLY_FLAG_MORE);
        });

        it("surfaces a client name carried in its HELLO", []() {
            AdminPeersMessage request = { 0 };
            AdminPeersReplyMessage reply;
            HelloMessage hello = { PROTOCOL_VERSION, kPEER_ROLE_CLIENT, 0, "dashboard" };
            uint8_t encoded[128];
            size_t encoded_size;
            const char *named = "";
            uint8_t i;

            connectPeer(777, NULL, false);
            encoded_size = HelloMessage_Encode(&hello, encoded, sizeof(encoded));
            sendControlFrom(777, encoded, encoded_size);
            encoded_size = AdminPeersMessage_Encode(&request, encoded, sizeof(encoded));

            sendControlFrom(ADMIN_PEER, encoded, encoded_size);
            lastReply(&reply, AdminPeersReplyMessage_Decode);
            for(i=0; i<reply.count; i++) {
                if (reply.entries[i].peer_id == 777) {
                    named = reply.entries[i].agent_name;
                }
            }

            expect((const char *)named).toBe("dashboard");
        });

        it("reports the software version a peer announced", []() {
            AdminPeersMessage request = { 0 };
            AdminPeersReplyMessage reply;
            HelloMessage hello = { PROTOCOL_VERSION, kPEER_ROLE_CLIENT, 0, "dashboard", "0.8.1" };
            uint8_t encoded[128];
            size_t encoded_size;
            const char *announced = "";
            uint8_t i;

            connectPeer(777, NULL, false);
            encoded_size = HelloMessage_Encode(&hello, encoded, sizeof(encoded));
            sendControlFrom(777, encoded, encoded_size);
            encoded_size = AdminPeersMessage_Encode(&request, encoded, sizeof(encoded));

            sendControlFrom(ADMIN_PEER, encoded, encoded_size);
            lastReply(&reply, AdminPeersReplyMessage_Decode);
            for(i=0; i<reply.count; i++) {
                if (reply.entries[i].peer_id == 777) {
                    announced = reply.entries[i].software_version;
                }
            }

            expect((const char *)announced).toBe("0.8.1");
        });

        it("kicks a registered agent by name", []() {
            AdminKickMessage kick = { "truck42" };
            AdminKickReplyMessage reply;
            uint8_t reply_type;
            uint8_t encoded[256];
            size_t encoded_size = AdminKickMessage_Encode(&kick, encoded, sizeof(encoded));

            sendControlFrom(ADMIN_PEER, encoded, encoded_size);
            reply_type = replyAt(transport.control_count - 2, &reply, AdminKickReplyMessage_Decode);

            expect(reply_type).toBe(kMESSAGE_TYPE_ADMIN_KICK_REPLY);
            expect(reply.status).toBe(ADMIN_STATUS_OK);
            expect(transport.close_count).toBe(1);
            expect(transport.last_closed_peer).toBe((uint32_t)AGENT_PEER);
        });

        it("drops the interfaces of a kicked agent from the catalogue", []() {
            AdminKickMessage kick = { "truck42" };
            ListMessage list = { 0 };
            ListReplyMessage catalogue;
            uint8_t encoded[256];
            size_t encoded_size = AdminKickMessage_Encode(&kick, encoded, sizeof(encoded));

            sendControlFrom(ADMIN_PEER, encoded, encoded_size);
            encoded_size = ListMessage_Encode(&list, encoded, sizeof(encoded));

            sendControlFrom(ADMIN_PEER, encoded, encoded_size);
            lastReply(&catalogue, ListReplyMessage_Decode);

            expect(catalogue.count).toBe(0);
        });

        it("rejects kicking an unknown agent", []() {
            AdminKickMessage kick = { "ghost" };
            AdminKickReplyMessage reply;
            uint8_t encoded[256];
            size_t encoded_size = AdminKickMessage_Encode(&kick, encoded, sizeof(encoded));

            sendControlFrom(ADMIN_PEER, encoded, encoded_size);
            lastReply(&reply, AdminKickReplyMessage_Decode);

            expect(reply.status).toBe(ADMIN_STATUS_UNKNOWN_AGENT);
            expect(transport.close_count).toBe(0);
        });

        it("lists the pinned identities", []() {
            AdminPinsMessage request = { 0 };
            AdminPinsReplyMessage reply;
            uint8_t reply_type;
            uint8_t encoded[128];
            size_t encoded_size = AdminPinsMessage_Encode(&request, encoded, sizeof(encoded));

            IdentityStoreMock_Preload(&identity_store, "truck42", TRUCK_FINGERPRINT);

            sendControlFrom(ADMIN_PEER, encoded, encoded_size);
            reply_type = lastReply(&reply, AdminPinsReplyMessage_Decode);

            expect(reply_type).toBe(kMESSAGE_TYPE_ADMIN_PINS_REPLY);
            expect(reply.count).toBe(1);
            expect((const char *)reply.entries[0].agent_name).toBe("truck42");
            expect((const char *)reply.entries[0].fingerprint_hex).toBe(TRUCK_FINGERPRINT);
        });

        it("forgets a pinned identity", []() {
            AdminForgetMessage forget = { "truck42" };
            AdminForgetReplyMessage reply;
            uint8_t reply_type;
            uint8_t encoded[256];
            size_t encoded_size = AdminForgetMessage_Encode(&forget, encoded, sizeof(encoded));

            IdentityStoreMock_Preload(&identity_store, "truck42", TRUCK_FINGERPRINT);

            sendControlFrom(ADMIN_PEER, encoded, encoded_size);
            reply_type = lastReply(&reply, AdminForgetReplyMessage_Decode);

            expect(reply_type).toBe(kMESSAGE_TYPE_ADMIN_FORGET_REPLY);
            expect(reply.status).toBe(ADMIN_STATUS_OK);
            expect(identity_store.forget_calls).toBe(1);
            expect(identity_store.entry_count).toBe(0);
        });

        it("kicks any peer by id telling it why", []() {
            AdminKickPeerMessage kick = { CLIENT_PEER };
            AdminKickPeerReplyMessage reply;
            ErrorMessage error;
            uint8_t reply_type;
            uint8_t error_type;
            uint8_t encoded[128];
            size_t encoded_size = AdminKickPeerMessage_Encode(&kick, encoded, sizeof(encoded));

            sendControlFrom(ADMIN_PEER, encoded, encoded_size);
            reply_type = replyAt(transport.control_count - 2, &reply, AdminKickPeerReplyMessage_Decode);
            error_type = lastReply(&error, ErrorMessage_Decode);

            expect(reply_type).toBe(kMESSAGE_TYPE_ADMIN_KICK_PEER_REPLY);
            expect(reply.status).toBe(ADMIN_STATUS_OK);
            expect(error_type).toBe(kMESSAGE_TYPE_ERROR);
            expect(error.code).toBe(kERROR_CODE_KICKED);
            expect(transport.control_peers[transport.control_count - 1]).toBe((uint32_t)CLIENT_PEER);
            expect(transport.close_count).toBe(1);
            expect(transport.last_closed_peer).toBe((uint32_t)CLIENT_PEER);
        });

        it("rejects kicking an unknown peer id", []() {
            AdminKickPeerMessage kick = { 0xDEAD };
            AdminKickPeerReplyMessage reply;
            uint8_t encoded[128];
            size_t encoded_size = AdminKickPeerMessage_Encode(&kick, encoded, sizeof(encoded));

            sendControlFrom(ADMIN_PEER, encoded, encoded_size);
            lastReply(&reply, AdminKickPeerReplyMessage_Decode);

            expect(reply.status).toBe(ADMIN_STATUS_UNKNOWN_PEER);
            expect(transport.close_count).toBe(0);
        });

        it("lists the agents with their interface count", []() {
            AdminAgentsMessage request = { 0, "" };
            AdminAgentsReplyMessage reply;
            uint8_t reply_type;
            uint8_t encoded[256];
            size_t encoded_size = AdminAgentsMessage_Encode(&request, encoded, sizeof(encoded));

            sendControlFrom(ADMIN_PEER, encoded, encoded_size);
            reply_type = lastReply(&reply, AdminAgentsReplyMessage_Decode);

            expect(reply_type).toBe(kMESSAGE_TYPE_ADMIN_AGENTS_REPLY);
            expect(reply.count).toBe(1);
            expect(reply.entries[0].peer_id).toBe((uint32_t)AGENT_PEER);
            expect(reply.entries[0].interface_count).toBe(2);
            expect((const char *)reply.entries[0].agent_name).toBe("truck42");
        });

        it("lists the open client channels", []() {
            AdminClientsMessage request = { 0, "truck42" };
            AdminClientsReplyMessage reply;
            uint8_t reply_type;
            uint8_t encoded[256];
            size_t encoded_size;
            uint32_t interface_id;
            uint8_t channel;

            interface_id = BrokerDriver_InterfaceIdAt(&events, &transport, 0);
            channel = BrokerDriver_OpenInterface(&events, &transport, CLIENT_PEER, interface_id, 0);
            encoded_size = AdminClientsMessage_Encode(&request, encoded, sizeof(encoded));

            sendControlFrom(ADMIN_PEER, encoded, encoded_size);
            reply_type = lastReply(&reply, AdminClientsReplyMessage_Decode);

            expect(reply_type).toBe(kMESSAGE_TYPE_ADMIN_CLIENTS_REPLY);
            expect(reply.count).toBe(1);
            expect(reply.entries[0].peer_id).toBe((uint32_t)CLIENT_PEER);
            expect(reply.entries[0].channel).toBe(channel);
            expect(reply.entries[0].interface_id).toBe(interface_id);
            expect((const char *)reply.entries[0].agent_name).toBe("truck42");
            expect((const char *)reply.entries[0].interface_name).toBe("can0");
        });

        it("rejects forgetting an unknown pin", []() {
            AdminForgetMessage forget = { "ghost" };
            AdminForgetReplyMessage reply;
            uint8_t encoded[256];
            size_t encoded_size = AdminForgetMessage_Encode(&forget, encoded, sizeof(encoded));

            sendControlFrom(ADMIN_PEER, encoded, encoded_size);
            lastReply(&reply, AdminForgetReplyMessage_Decode);

            expect(reply.status).toBe(ADMIN_STATUS_UNKNOWN_AGENT);
        });
    });

    describe("echo fan-out", []() {
        beforeEach([]() {
            HubTransportPortMock_Reset(&transport);
            Broker_Init(&broker, &transport.port, NULL, NULL, NULL, false);
            events = Broker_Events(&broker);
            BrokerDriver_ConnectAgent(&events, &transport, AGENT_PEER, &truck_registration);
            BrokerDriver_ConnectClient(&events, CLIENT_PEER);
        });

        it("stamps injections towards the agent with the sender token", []() {
            FrameMessage frame = { 0x456, 2000, 0, 1, 0, 0, { 0x55 } };
            FrameMessage forwarded;
            MessageHeader header;
            uint8_t encoded[128];
            size_t encoded_size;
            uint32_t interface_id;

            interface_id = BrokerDriver_InterfaceIdAt(&events, &transport, 0);
            frame.channel = BrokerDriver_OpenInterface(&events, &transport, CLIENT_PEER, interface_id, 0);
            encoded_size = FrameMessage_Encode(&frame, encoded, sizeof(encoded));

            events.on_peer_frame(events.context, CLIENT_PEER, encoded, encoded_size);
            MessageHeader_Decode(&header, transport.frame_log[0], transport.frame_sizes[0]);
            FrameMessage_Decode(&forwarded, transport.frame_log[0] + MESSAGE_HEADER_SIZE, header.length);

            expect(transport.frame_peers[0]).toBe((uint32_t)AGENT_PEER);
            expect(forwarded.route_flags).toBe(CLIENT_TOKEN << FRAME_ROUTE_TOKEN_SHIFT);
        });

        it("fans an echo out to subscribers and strips the token", []() {
            uint32_t interface_id = BrokerDriver_InterfaceIdAt(&events, &transport, 0);
            FrameMessage echo = { 0x456, 2100, 0, 1, 0, 0, { 0x55 } };
            FrameMessage forwarded;
            MessageHeader header;
            uint8_t encoded[128];
            size_t encoded_size;

            BrokerDriver_OpenInterface(&events, &transport, CLIENT_PEER, interface_id, 0);
            echo.route_flags = FRAME_ROUTE_FLAG_ECHO | (2 << FRAME_ROUTE_TOKEN_SHIFT);
            encoded_size = FrameMessage_Encode(&echo, encoded, sizeof(encoded));

            events.on_peer_frame(events.context, AGENT_PEER, encoded, encoded_size);
            MessageHeader_Decode(&header, transport.frame_log[0], transport.frame_sizes[0]);
            FrameMessage_Decode(&forwarded, transport.frame_log[0] + MESSAGE_HEADER_SIZE, header.length);

            expect(transport.frame_count).toBe(1);
            expect(transport.frame_peers[0]).toBe((uint32_t)CLIENT_PEER);
            expect(forwarded.route_flags).toBe(FRAME_ROUTE_FLAG_ECHO);
        });

        it("suppresses the echo only for its opted-out originator", []() {
            uint32_t interface_id = BrokerDriver_InterfaceIdAt(&events, &transport, 0);
            uint8_t channel;
            uint8_t token;

            BrokerDriver_ConnectClient(&events, CLIENT_PEER + 1);
            channel = BrokerDriver_OpenInterface(
                &events,
                &transport,
                CLIENT_PEER,
                interface_id,
                SUPPRESS_ECHO_AND_WRITE
            );
            BrokerDriver_OpenInterface(&events, &transport, CLIENT_PEER + 1, interface_id, 0);
            token = injectFrom(CLIENT_PEER, channel);

            sendEchoFromAgent(AGENT_PEER, token);

            expect(transport.frame_count).toBe(1);
            expect(transport.frame_peers[0]).toBe((uint32_t)(CLIENT_PEER + 1));
        });

        it("routes every frame packed into one datagram", []() {
            uint32_t interface_id = BrokerDriver_InterfaceIdAt(&events, &transport, 0);
            FrameMessage first = { 0x111, 2100, 0, 1, 0, 0, { 0xAA } };
            FrameMessage second = { 0x222, 2101, 0, 1, 0, 0, { 0xBB } };
            FrameMessage second_relayed;
            uint8_t encoded[256];
            size_t packed = 0;

            BrokerDriver_OpenInterface(&events, &transport, CLIENT_PEER, interface_id, 0);
            packed += FrameMessage_Encode(&first, encoded + packed, sizeof(encoded) - packed);
            packed += FrameMessage_Encode(&second, encoded + packed, sizeof(encoded) - packed);

            events.on_peer_frame(events.context, AGENT_PEER, encoded, packed);
            second_relayed = relayedFrameAt(1);

            expect(transport.frame_count).toBe(2);
            expect(second_relayed.can_id).toBe((uint32_t)0x222);
        });

        it("relays the declared body and not the bytes after it", []() {
            uint32_t interface_id = BrokerDriver_InterfaceIdAt(&events, &transport, 0);
            FrameMessage frame = { 0x456, 2100, 0, 1, 0, 0, { 0x55 } };
            uint8_t encoded[128];
            size_t encoded_size;

            BrokerDriver_OpenInterface(&events, &transport, CLIENT_PEER, interface_id, 0);
            encoded_size = FrameMessage_Encode(&frame, encoded, sizeof(encoded));
            encoded[encoded_size] = 0xFF;
            encoded[encoded_size + 1] = 0xFF;

            events.on_peer_frame(events.context, AGENT_PEER, encoded, encoded_size + 2);

            expect(transport.frame_count).toBe(1);
            expect(transport.frame_sizes[0]).toBe(encoded_size);
        });

        it("ignores an echo token the client was never issued", []() {
            uint32_t interface_id = BrokerDriver_InterfaceIdAt(&events, &transport, 0);

            BrokerDriver_OpenInterface(&events, &transport, CLIENT_PEER, interface_id, OPEN_FLAG_SUPPRESS_OWN_ECHO);

            sendEchoFromAgent(AGENT_PEER, CLIENT_TOKEN);

            expect(transport.frame_count).toBe(1);
        });

        it("ignores the token of a client that never wrote to the echoing agent", []() {
            uint32_t truck_interface_id = BrokerDriver_InterfaceIdAt(&events, &transport, 0);
            uint32_t bus_interface_id;
            uint8_t truck_channel;
            uint8_t token;

            BrokerDriver_ConnectAgent(&events, &transport, BUS_AGENT_PEER, &bus_registration);
            bus_interface_id = BrokerDriver_InterfaceIdAt(&events, &transport, BUS_INTERFACE_INDEX);
            truck_channel = BrokerDriver_OpenInterface(
                &events,
                &transport,
                CLIENT_PEER,
                truck_interface_id,
                SUPPRESS_ECHO_AND_WRITE
            );
            BrokerDriver_OpenInterface(&events, &transport, CLIENT_PEER, bus_interface_id, OPEN_FLAG_SUPPRESS_OWN_ECHO);
            token = injectFrom(CLIENT_PEER, truck_channel);

            sendEchoFromAgent(BUS_AGENT_PEER, token);

            expect(transport.frame_count).toBe(1);
            expect(transport.frame_peers[0]).toBe((uint32_t)CLIENT_PEER);
        });

        it("delivers the echo to an opted-out client when it is not the originator", []() {
            uint32_t interface_id = BrokerDriver_InterfaceIdAt(&events, &transport, 0);
            FrameMessage echo = { 0x456, 2100, 0, 1, 0, 0, { 0x55 } };
            uint8_t encoded[128];
            size_t encoded_size;

            BrokerDriver_ConnectClient(&events, CLIENT_PEER + 1);
            BrokerDriver_OpenInterface(&events, &transport, CLIENT_PEER, interface_id, OPEN_FLAG_SUPPRESS_OWN_ECHO);
            BrokerDriver_OpenInterface(&events, &transport, CLIENT_PEER + 1, interface_id, 0);
            echo.route_flags = FRAME_ROUTE_FLAG_ECHO | (3 << FRAME_ROUTE_TOKEN_SHIFT);
            encoded_size = FrameMessage_Encode(&echo, encoded, sizeof(encoded));

            events.on_peer_frame(events.context, AGENT_PEER, encoded, encoded_size);

            expect(transport.frame_count).toBe(2);
        });

        it("suppresses the own echo of a client whose slot is past the token range", []() {
            uint32_t interface_id = BrokerDriver_InterfaceIdAt(&events, &transport, 0);
            uint32_t late_client = CROWD_PEER_BASE + FRAME_ROUTE_TOKEN_VALUES_MAX;
            uint8_t channel;
            uint8_t token;

            connectDistinctClients(FRAME_ROUTE_TOKEN_VALUES_MAX);
            BrokerDriver_ConnectClient(&events, late_client);
            channel = BrokerDriver_OpenInterface(&events, &transport, late_client, interface_id, SUPPRESS_ECHO_AND_WRITE);
            token = injectFrom(late_client, channel);

            sendEchoFromAgent(AGENT_PEER, token);

            expect(transport.frame_count).toBe(0);
        });
    });

    describe("peer capacity", []() {
        beforeEach([]() {
            HubTransportPortMock_Reset(&transport);
            Broker_Init(&broker, &transport.port, NULL, NULL, NULL, false);
            events = Broker_Events(&broker);
        });

        it("admits as many clients as the hub holds peers", []() {
            connectDistinctClients(HUB_PEERS_MAX);

            expect(transport.close_count).toBe(0);
        });

        it("turns away the peer past the last free slot", []() {
            connectDistinctClients(HUB_PEERS_MAX);

            BrokerDriver_ConnectClient(&events, CROWD_PEER_BASE + HUB_PEERS_MAX);

            expect(transport.close_count).toBe(1);
            expect(transport.last_closed_peer).toBe((uint32_t)(CROWD_PEER_BASE + HUB_PEERS_MAX));
        });
    });

    describe("displacement when full", []() {
        static uint32_t newest_unknown;

        beforeEach([]() {
            HubTransportPortMock_Reset(&transport);
            IdentityStoreMock_Reset(&identity_store);
            AuthorizationMock_Reset(&authorization);
            Broker_Init(&broker, &transport.port, &identity_store.port, &authorization.port, NULL, false);
            events = Broker_Events(&broker);
            IdentityStoreMock_Preload(&identity_store, "truck42", TRUCK_FINGERPRINT);
            newest_unknown = CROWD_PEER_BASE + HUB_PEERS_MAX - 1;
        });

        it("lets a pinned agent in by displacing the newest unknown client", []() {
            crowdWithUnknownClients(HUB_PEERS_MAX);

            registerAgentWithFingerprint(AGENT_PEER, TRUCK_FINGERPRINT);

            expect(transport.close_count).toBe(1);
            expect(transport.last_closed_peer).toBe(newest_unknown);
        });

        it("tells the displaced peer why it was closed", []() {
            ErrorMessage error;

            crowdWithUnknownClients(HUB_PEERS_MAX);

            registerAgentWithFingerprint(AGENT_PEER, TRUCK_FINGERPRINT);
            replyAt(0, &error, ErrorMessage_Decode);

            expect(transport.control_peers[0]).toBe(newest_unknown);
            expect(error.code).toBe((uint16_t)kERROR_CODE_HUB_FULL);
            expect((const char *)error.detail).toBe("displaced by a known peer");
        });

        it("lets in a client an ACL names", []() {
            AuthorizationMock_Grant(&authorization, OTHER_FINGERPRINT, "truck42", "can0", true, false);
            crowdWithUnknownClients(HUB_PEERS_MAX);

            connectClientWithFingerprint(CLIENT_PEER, OTHER_FINGERPRINT);

            expect(transport.close_count).toBe(1);
            expect(transport.last_closed_peer).toBe(newest_unknown);
        });

        it("lets in a local peer", []() {
            crowdWithUnknownClients(HUB_PEERS_MAX);

            BrokerDriver_ConnectAdmin(&events, ADMIN_PEER);

            expect(transport.close_count).toBe(1);
            expect(transport.last_closed_peer).toBe(newest_unknown);
        });

        it("turns away an unknown peer", []() {
            crowdWithUnknownClients(HUB_PEERS_MAX);

            connectClientWithFingerprint(CLIENT_PEER, UNKNOWN_FINGERPRINT);

            expect(transport.close_count).toBe(1);
            expect(transport.last_closed_peer).toBe((uint32_t)CLIENT_PEER);
        });

        it("displaces a peer that has not said hello first", []() {
            crowdWithUnknownClients(HUB_PEERS_MAX - 1);
            connectPeer(AWAITING_PEER_BASE, UNKNOWN_FINGERPRINT, false);

            registerAgentWithFingerprint(AGENT_PEER, TRUCK_FINGERPRINT);

            expect(transport.last_closed_peer).toBe((uint32_t)AWAITING_PEER_BASE);
        });

        it("displaces an idle unknown client before one with open channels", []() {
            uint32_t interface_id;
            uint32_t newest_idle = CROWD_PEER_BASE + HUB_PEERS_MAX - 3;

            BrokerDriver_ConnectAgent(&events, &transport, BUS_AGENT_PEER, &bus_registration);
            interface_id = BrokerDriver_InterfaceIdAt(&events, &transport, 0);
            crowdWithUnknownClients(HUB_PEERS_MAX - 1);
            openInterface(newest_idle + 1, interface_id, 0);

            registerAgentWithFingerprint(AGENT_PEER, TRUCK_FINGERPRINT);

            expect(transport.last_closed_peer).toBe(newest_idle);
        });

        it("does not count a fingerprint pinned on first contact as known", []() {
            registerBusWithFingerprint(BUS_AGENT_PEER, FIRST_CONTACT_FINGERPRINT);
            events.on_peer_disconnected(events.context, BUS_AGENT_PEER, 0);
            crowdWithUnknownClients(HUB_PEERS_MAX);

            connectClientWithFingerprint(CLIENT_PEER, FIRST_CONTACT_FINGERPRINT);

            expect(transport.close_count).toBe(1);
            expect(transport.last_closed_peer).toBe((uint32_t)CLIENT_PEER);
        });

        it("displaces an agent pinned on first contact once no unknown client is left", []() {
            registerBusWithFingerprint(BUS_AGENT_PEER, FIRST_CONTACT_FINGERPRINT);
            connectDistinctClients(HUB_PEERS_MAX - 1);

            registerAgentWithFingerprint(AGENT_PEER, TRUCK_FINGERPRINT);

            expect(transport.last_closed_peer).toBe((uint32_t)BUS_AGENT_PEER);
        });

        it("keeps an agent the admin enrolled", []() {
            AuthorizationMock_Grant(&authorization, OTHER_FINGERPRINT, "truck42", "can0", true, false);
            registerAgentWithFingerprint(AGENT_PEER, TRUCK_FINGERPRINT);
            connectDistinctClients(HUB_PEERS_MAX - 1);
            HubTransportPortMock_Reset(&transport);

            connectClientWithFingerprint(CLIENT_PEER, OTHER_FINGERPRINT);

            expect(transport.close_count).toBe(1);
            expect(transport.last_closed_peer).toBe((uint32_t)CLIENT_PEER);
        });

        it("turns away a known peer when no peer can be displaced", []() {
            connectDistinctClients(HUB_PEERS_MAX);

            registerAgentWithFingerprint(AGENT_PEER, TRUCK_FINGERPRINT);

            expect(transport.close_count).toBe(1);
            expect(transport.last_closed_peer).toBe((uint32_t)AGENT_PEER);
        });
    });

    describe("first-contact limits", []() {
        beforeEach([]() {
            HubTransportPortMock_Reset(&transport);
            IdentityStoreMock_Reset(&identity_store);
            AuthorizationMock_Reset(&authorization);
            Broker_Init(&broker, &transport.port, &identity_store.port, &authorization.port, NULL, false);
            events = Broker_Events(&broker);
            IdentityStoreMock_Preload(&identity_store, "truck42", TRUCK_FINGERPRINT);
        });

        it("lets an enrolled agent register by displacing the newest first-contact agent", []() {
            RegisterAckMessage ack;

            fillRegistryWithAgents(true);

            registerAgentWithFingerprint(AGENT_PEER, TRUCK_FINGERPRINT);
            lastReply(&ack, RegisterAckMessage_Decode);

            expect(ack.status).toBe((uint8_t)REGISTER_STATUS_OK);
            expect(transport.close_count).toBe(1);
            expect(transport.last_closed_peer).toBe((uint32_t)(FULL_AGENT_BASE + AGENTS_FILLING_REGISTRY - 1));
        });

        it("turns an enrolled agent away when no first-contact agent can make room", []() {
            RegisterAckMessage ack;

            fillRegistryWithAgents(false);

            registerAgentWithFingerprint(AGENT_PEER, TRUCK_FINGERPRINT);
            lastReply(&ack, RegisterAckMessage_Decode);

            expect(ack.status).toBe((uint8_t)REGISTER_STATUS_REJECTED);
            expect(transport.last_closed_peer).toBe((uint32_t)AGENT_PEER);
        });

        it("keeps pinning first contacts below the limit", []() {
            identity_store.earlier_first_contact_pins = FIRST_CONTACT_SHARE - 1;

            registerBusWithFingerprint(BUS_AGENT_PEER, FIRST_CONTACT_FINGERPRINT);

            expect(registerAckStatus()).toBe((uint8_t)REGISTER_STATUS_OK);
            expect(identity_store.pin_calls).toBe(1);
        });

        it("turns a new agent away once first-contact pins are full", []() {
            ErrorMessage error;

            identity_store.earlier_first_contact_pins = FIRST_CONTACT_SHARE;

            registerBusWithFingerprint(BUS_AGENT_PEER, FIRST_CONTACT_FINGERPRINT);
            lastReply(&error, ErrorMessage_Decode);

            expect(registerAckStatus()).toBe((uint8_t)REGISTER_STATUS_UNKNOWN_AGENT);
            expect((const char *)error.detail).toBe("first-contact pins are full; enroll the agent with pins add");
            expect(identity_store.pin_calls).toBe(0);
        });

        it("lists the turned-away agent for the admin", []() {
            AdminRejectedReplyMessage reply;

            identity_store.earlier_first_contact_pins = FIRST_CONTACT_SHARE;

            registerBusWithFingerprint(BUS_AGENT_PEER, FIRST_CONTACT_FINGERPRINT);
            listRejected(&reply);

            expect(reply.count).toBe((uint8_t)1);
            expect((const char *)reply.entries[0].name).toBe("bus7");
            expect(reply.entries[0].reason).toBe((uint8_t)ADMIN_REJECTED_REASON_NOT_ALLOWED);
        });

        it("still admits an agent the admin enrolled past the limit", []() {
            identity_store.earlier_first_contact_pins = FIRST_CONTACT_SHARE;

            registerAgentWithFingerprint(AGENT_PEER, TRUCK_FINGERPRINT);

            expect(registerAckStatus()).toBe((uint8_t)REGISTER_STATUS_OK);
        });
    });

    describe("client write authorization", []() {
        static uint32_t can0_interface_id;

        beforeEach([]() {
            HubTransportPortMock_Reset(&transport);
            AuthorizationMock_Reset(&authorization);
            Broker_Init(&broker, &transport.port, NULL, &authorization.port, NULL, false);
            events = Broker_Events(&broker);
            BrokerDriver_ConnectAgent(&events, &transport, AGENT_PEER, &truck_registration);
            can0_interface_id = BrokerDriver_InterfaceIdAt(&events, &transport, 0);
        });

        it("drops an injected frame from a client without a write grant", []() {
            uint8_t channel;
            FrameMessage frame;
            uint8_t encoded[128];
            size_t encoded_size;

            connectClientWithFingerprint(CLIENT_PEER, TRUCK_FINGERPRINT);
            channel = openInterface(CLIENT_PEER, can0_interface_id, 0);
            HubTransportPortMock_Reset(&transport);
            frame = { 0x123, 1000, channel, 1, 0, 0, { 0x55 } };
            encoded_size = FrameMessage_Encode(&frame, encoded, sizeof(encoded));

            events.on_peer_frame(events.context, CLIENT_PEER, encoded, encoded_size);

            expect(transport.frame_count).toBe(0);
        });

        it("forwards an injected frame from a client with a write grant", []() {
            uint8_t channel;
            FrameMessage frame;
            uint8_t encoded[128];
            size_t encoded_size;

            AuthorizationMock_Grant(&authorization, TRUCK_FINGERPRINT, "truck42", "can0", true, true);
            connectClientWithFingerprint(CLIENT_PEER, TRUCK_FINGERPRINT);
            channel = openInterface(CLIENT_PEER, can0_interface_id, 0);
            HubTransportPortMock_Reset(&transport);
            frame = { 0x123, 1000, channel, 1, 0, 0, { 0x55 } };
            encoded_size = FrameMessage_Encode(&frame, encoded, sizeof(encoded));

            events.on_peer_frame(events.context, CLIENT_PEER, encoded, encoded_size);

            expect(transport.frame_count).toBe(1);
            expect(transport.frame_peers[0]).toBe((uint32_t)AGENT_PEER);
        });

        it("re-checks write on agent reattach so a revoked grant stops forwarding", []() {
            uint8_t channel;
            FrameMessage frame;
            uint8_t encoded[128];
            size_t encoded_size;

            AuthorizationMock_Grant(&authorization, TRUCK_FINGERPRINT, "truck42", "can0", true, true);
            connectClientWithFingerprint(CLIENT_PEER, TRUCK_FINGERPRINT);
            channel = openInterface(CLIENT_PEER, can0_interface_id, 0);

            AuthorizationMock_Grant(&authorization, TRUCK_FINGERPRINT, "truck42", "can0", true, false);
            events.on_peer_disconnected(events.context, AGENT_PEER, 0);
            BrokerDriver_ConnectAgent(&events, &transport, AGENT_PEER, &truck_registration);
            HubTransportPortMock_Reset(&transport);

            frame = { 0x123, 1000, channel, 1, 0, 0, { 0x55 } };
            encoded_size = FrameMessage_Encode(&frame, encoded, sizeof(encoded));
            events.on_peer_frame(events.context, CLIENT_PEER, encoded, encoded_size);

            expect(transport.frame_count).toBe(0);
        });

        it("rejects OPEN with want_write when the client has no grant", []() {
            OpenMessage open = { can0_interface_id, OPEN_FLAG_WANT_WRITE };
            OpenAckMessage ack;
            MessageHeader header;
            uint8_t encoded[128];
            size_t encoded_size = OpenMessage_Encode(&open, encoded, sizeof(encoded));

            connectClientWithFingerprint(CLIENT_PEER, TRUCK_FINGERPRINT);
            HubTransportPortMock_Reset(&transport);

            events.on_peer_control(events.context, CLIENT_PEER, encoded, encoded_size, 0);
            MessageHeader_Decode(&header, transport.control_log[0], transport.control_sizes[0]);
            OpenAckMessage_Decode(&ack, transport.control_log[0] + MESSAGE_HEADER_SIZE, header.length);

            expect(ack.status).toBe(OPEN_STATUS_WRITE_DENIED);
        });

        it("allows OPEN with want_write once granted", []() {
            uint8_t channel;

            AuthorizationMock_Grant(&authorization, TRUCK_FINGERPRINT, "truck42", "can0", true, true);
            connectClientWithFingerprint(CLIENT_PEER, TRUCK_FINGERPRINT);

            channel = openInterface(CLIENT_PEER, can0_interface_id, OPEN_FLAG_WANT_WRITE);

            expect(channel != 0xFF).toBe(true);
        });

        it("rejects OPEN when read is denied for the client", []() {
            OpenMessage open = { can0_interface_id, 0 };
            OpenAckMessage ack;
            MessageHeader header;
            uint8_t encoded[128];
            size_t encoded_size = OpenMessage_Encode(&open, encoded, sizeof(encoded));

            AuthorizationMock_Grant(&authorization, "*", "truck42", "can0", false, false);
            connectClientWithFingerprint(CLIENT_PEER, TRUCK_FINGERPRINT);
            HubTransportPortMock_Reset(&transport);

            events.on_peer_control(events.context, CLIENT_PEER, encoded, encoded_size, 0);
            MessageHeader_Decode(&header, transport.control_log[0], transport.control_sizes[0]);
            OpenAckMessage_Decode(&ack, transport.control_log[0] + MESSAGE_HEADER_SIZE, header.length);

            expect(ack.status).toBe(OPEN_STATUS_READ_DENIED);
        });

        it("opens read-only when read is allowed but write is not", []() {
            uint8_t channel;

            connectClientWithFingerprint(CLIENT_PEER, TRUCK_FINGERPRINT);

            channel = openInterface(CLIENT_PEER, can0_interface_id, 0);

            expect(channel != 0xFF).toBe(true);
        });

        it("lets a plaintext client (no fingerprint) inject without a grant", []() {
            uint8_t channel;
            FrameMessage frame;
            uint8_t encoded[128];
            size_t encoded_size;

            BrokerDriver_ConnectClient(&events, CLIENT_PEER);
            channel = openInterface(CLIENT_PEER, can0_interface_id, 0);
            HubTransportPortMock_Reset(&transport);
            frame = { 0x123, 1000, channel, 1, 0, 0, { 0x55 } };
            encoded_size = FrameMessage_Encode(&frame, encoded, sizeof(encoded));

            events.on_peer_frame(events.context, CLIENT_PEER, encoded, encoded_size);

            expect(transport.frame_count).toBe(1);
        });
    });

    describe("admin acl plane", []() {
        beforeEach([]() {
            HubTransportPortMock_Reset(&transport);
            AuthorizationMock_Reset(&authorization);
            Broker_Init(&broker, &transport.port, NULL, &authorization.port, NULL, false);
            events = Broker_Events(&broker);
            BrokerDriver_ConnectAdmin(&events, ADMIN_PEER);
        });

        it("grants a write acl from the admin plane", []() {
            AdminAclSetMessage request = { "truck42", "can0", TRUCK_FINGERPRINT, 1, 1 };
            AdminAclSetReplyMessage reply;
            uint8_t reply_type;
            uint8_t encoded[256];
            size_t encoded_size = AdminAclSetMessage_Encode(&request, encoded, sizeof(encoded));

            sendControlFrom(ADMIN_PEER, encoded, encoded_size);
            reply_type = lastReply(&reply, AdminAclSetReplyMessage_Decode);

            expect(reply_type).toBe(kMESSAGE_TYPE_ADMIN_ACL_SET_REPLY);
            expect(reply.status).toBe(ADMIN_STATUS_OK);
            expect(authorization.port.write_allowed(authorization.port.context, TRUCK_FINGERPRINT, "truck42", "can0")).toBe(true);
        });

        it("revokes a write acl", []() {
            AdminAclRevokeMessage request = { "truck42", "can0", TRUCK_FINGERPRINT };
            AdminAclRevokeReplyMessage reply;
            uint8_t encoded[256];
            size_t encoded_size = AdminAclRevokeMessage_Encode(&request, encoded, sizeof(encoded));

            AuthorizationMock_Grant(&authorization, TRUCK_FINGERPRINT, "truck42", "can0", true, true);

            sendControlFrom(ADMIN_PEER, encoded, encoded_size);
            lastReply(&reply, AdminAclRevokeReplyMessage_Decode);

            expect(reply.status).toBe(ADMIN_STATUS_OK);
            expect(authorization.port.write_allowed(authorization.port.context, TRUCK_FINGERPRINT, "truck42", "can0")).toBe(false);
        });

        it("lists acl entries", []() {
            AdminAclListMessage request = { 0 };
            AdminAclListReplyMessage reply;
            uint8_t reply_type;
            uint8_t encoded[128];
            size_t encoded_size = AdminAclListMessage_Encode(&request, encoded, sizeof(encoded));

            AuthorizationMock_Grant(&authorization, TRUCK_FINGERPRINT, "truck42", "can0", true, true);

            sendControlFrom(ADMIN_PEER, encoded, encoded_size);
            reply_type = lastReply(&reply, AdminAclListReplyMessage_Decode);

            expect(reply_type).toBe(kMESSAGE_TYPE_ADMIN_ACL_LIST_REPLY);
            expect(reply.count).toBe(1);
            expect((const char *)reply.entries[0].interface_name).toBe("can0");
            expect(reply.entries[0].can_write).toBe(1);
        });
    });

    describe("admin replies from an overreporting port", []() {
        beforeEach([]() {
            HubTransportPortMock_Reset(&transport);
            memset(&overreporting_authorization, 0, sizeof(overreporting_authorization));
            memset(&overreporting_identity_store, 0, sizeof(overreporting_identity_store));
            overreporting_authorization.list = overreportingAclList;
            overreporting_identity_store.list = overreportingPinList;
            Broker_Init(&broker, &transport.port, &overreporting_identity_store, &overreporting_authorization, NULL, false);
            events = Broker_Events(&broker);
            BrokerDriver_ConnectAdmin(&events, ADMIN_PEER);
        });

        it("clamps an acl list reply to the entries the port could fill", []() {
            AdminAclListMessage request = { 0 };
            AdminAclListReplyMessage reply;
            uint8_t reply_type;
            uint8_t encoded[128];
            size_t encoded_size = AdminAclListMessage_Encode(&request, encoded, sizeof(encoded));

            sendControlFrom(ADMIN_PEER, encoded, encoded_size);
            reply_type = lastReply(&reply, AdminAclListReplyMessage_Decode);

            expect(reply_type).toBe(kMESSAGE_TYPE_ADMIN_ACL_LIST_REPLY);
            expect(reply.count).toBe(ADMIN_ACL_LIST_REPLY_ENTRIES_MAX);
        });

        it("clamps a pins reply to the entries the port could fill", []() {
            AdminPinsMessage request = { 0 };
            AdminPinsReplyMessage reply;
            uint8_t reply_type;
            uint8_t encoded[128];
            size_t encoded_size = AdminPinsMessage_Encode(&request, encoded, sizeof(encoded));

            sendControlFrom(ADMIN_PEER, encoded, encoded_size);
            reply_type = lastReply(&reply, AdminPinsReplyMessage_Decode);

            expect(reply_type).toBe(kMESSAGE_TYPE_ADMIN_PINS_REPLY);
            expect(reply.count).toBe(ADMIN_PINS_REPLY_ENTRIES_MAX);
        });
    });

    describe("backpressure", []() {
        beforeEach([]() {
            uint32_t interface_id;

            HubTransportPortMock_Reset(&transport);
            Broker_Init(&broker, &transport.port, NULL, NULL, NULL, false);
            events = Broker_Events(&broker);
            BrokerDriver_ConnectAgent(&events, &transport, AGENT_PEER, &truck_registration);
            BrokerDriver_ConnectClient(&events, CLIENT_PEER);
            BrokerDriver_ConnectAdmin(&events, ADMIN_PEER);
            interface_id = BrokerDriver_InterfaceIdAt(&events, &transport, 0);
            client_channel = BrokerDriver_OpenInterface(&events, &transport, CLIENT_PEER, interface_id, 0);
        });

        it("queues a frame the transport refused instead of counting it dropped", []() {
            FrameMessage frame = { 0x123, 1000, 0, 1, 0, 0, { 0x55 } };
            AdminPeersMessage request = { 0 };
            AdminPeersReplyMessage reply;
            uint8_t frame_encoded[128];
            uint8_t encoded[128];
            size_t frame_size = FrameMessage_Encode(&frame, frame_encoded, sizeof(frame_encoded));
            size_t encoded_size = AdminPeersMessage_Encode(&request, encoded, sizeof(encoded));

            events.on_peer_frame(events.context, AGENT_PEER, frame_encoded, frame_size);
            transport.frame_result = false;

            events.on_peer_frame(events.context, AGENT_PEER, frame_encoded, frame_size);
            sendControlFrom(ADMIN_PEER, encoded, encoded_size);
            lastReply(&reply, AdminPeersReplyMessage_Decode);

            expect(reply.entries[1].peer_id).toBe((uint32_t)CLIENT_PEER);
            expect(reply.entries[1].frames_forwarded).toBe((uint32_t)1);
            expect(reply.entries[1].frames_dropped).toBe((uint32_t)0);
        });

        it("drains the queued frame once the peer is writable", []() {
            FrameMessage frame = { 0x123, 1000, 0, 1, 0, 0, { 0x55 } };
            AdminPeersMessage request = { 0 };
            AdminPeersReplyMessage reply;
            uint8_t frame_encoded[128];
            uint8_t encoded[128];
            size_t frame_size = FrameMessage_Encode(&frame, frame_encoded, sizeof(frame_encoded));
            size_t encoded_size = AdminPeersMessage_Encode(&request, encoded, sizeof(encoded));

            events.on_peer_frame(events.context, AGENT_PEER, frame_encoded, frame_size);
            transport.frame_result = false;
            events.on_peer_frame(events.context, AGENT_PEER, frame_encoded, frame_size);
            transport.frame_result = true;

            events.on_peer_writable(events.context, CLIENT_PEER);
            sendControlFrom(ADMIN_PEER, encoded, encoded_size);
            lastReply(&reply, AdminPeersReplyMessage_Decode);

            expect(reply.entries[1].frames_forwarded).toBe((uint32_t)2);
            expect(reply.entries[1].frames_dropped).toBe((uint32_t)0);
        });

        it("counts per-channel drops when a channel overflows", []() {
            FrameMessage frame = { 0x123, 1000, 0, 1, 0, 0, { 0x55 } };
            AdminClientsMessage request = { 0, "truck42" };
            AdminClientsReplyMessage reply;
            uint8_t frame_encoded[128];
            uint8_t encoded[256];
            size_t frame_size = FrameMessage_Encode(&frame, frame_encoded, sizeof(frame_encoded));
            size_t encoded_size = AdminClientsMessage_Encode(&request, encoded, sizeof(encoded));
            int i;

            transport.frame_result = false;

            for(i=0; i<EGRESS_QUEUE_CHANNEL_CAP + 5; i++) {
                events.on_peer_frame(events.context, AGENT_PEER, frame_encoded, frame_size);
            }
            sendControlFrom(ADMIN_PEER, encoded, encoded_size);
            lastReply(&reply, AdminClientsReplyMessage_Decode);

            expect(reply.entries[0].peer_id).toBe((uint32_t)CLIENT_PEER);
            expect(reply.entries[0].frames_forwarded).toBe((uint32_t)0);
            expect(reply.entries[0].frames_dropped).toBe((uint32_t)5);
        });

        it("aggregates frame totals in the status reply", []() {
            FrameMessage routable = { 0x123, 1000, 0, 1, 0, 0, { 0x55 } };
            FrameMessage unroutable = { 0x456, 1000, 1, 1, 0, 0, { 0x55 } };
            AdminStatusReplyMessage reply;
            uint8_t frame_encoded[128];
            uint8_t encoded[128];
            size_t routable_size = FrameMessage_Encode(&routable, frame_encoded, sizeof(frame_encoded));
            size_t encoded_size = AdminStatusMessage_Encode(encoded, sizeof(encoded));

            events.on_peer_frame(events.context, AGENT_PEER, frame_encoded, routable_size);
            transport.frame_result = false;
            events.on_peer_frame(events.context, AGENT_PEER, frame_encoded, routable_size);
            transport.frame_result = true;
            routable_size = FrameMessage_Encode(&unroutable, frame_encoded, sizeof(frame_encoded));
            events.on_peer_frame(events.context, AGENT_PEER, frame_encoded, routable_size);

            sendControlFrom(ADMIN_PEER, encoded, encoded_size);
            lastReply(&reply, AdminStatusReplyMessage_Decode);

            expect(reply.frames_received).toBe((uint64_t)3);
            expect(reply.frames_forwarded).toBe((uint64_t)1);
            expect(reply.frames_dropped).toBe((uint64_t)0);
            expect(reply.frames_unroutable).toBe((uint64_t)1);
        });

        it("reports the packets its transports lost before reading them", []() {
            AdminStatusReplyMessage reply;
            uint8_t encoded[128];
            size_t encoded_size = AdminStatusMessage_Encode(encoded, sizeof(encoded));

            transport.receive_overflows = 70;

            sendControlFrom(ADMIN_PEER, encoded, encoded_size);
            lastReply(&reply, AdminStatusReplyMessage_Decode);

            expect(reply.receive_overflows).toBe((uint32_t)70);
        });

        it("lists interfaces with their traffic through the admin plane", []() {
            FrameMessage frame = { 0x123, 1000, 0, 1, 0, 0, { 0x55 } };
            AdminInterfacesMessage request = { 0 };
            AdminInterfacesReplyMessage reply;
            uint8_t reply_type;
            uint8_t frame_encoded[128];
            uint8_t encoded[128];
            size_t frame_size = FrameMessage_Encode(&frame, frame_encoded, sizeof(frame_encoded));
            size_t encoded_size = AdminInterfacesMessage_Encode(&request, encoded, sizeof(encoded));

            events.on_peer_frame(events.context, AGENT_PEER, frame_encoded, frame_size);

            sendControlFrom(ADMIN_PEER, encoded, encoded_size);
            reply_type = lastReply(&reply, AdminInterfacesReplyMessage_Decode);

            expect(reply_type).toBe(kMESSAGE_TYPE_ADMIN_INTERFACES_REPLY);
            expect(reply.count).toBe(2);
            expect(reply.entries[0].subscriber_count).toBe(1);
            expect(reply.entries[0].frames_received).toBe((uint64_t)1);
            expect((const char *)reply.entries[0].agent_name).toBe("truck42");
            expect((const char *)reply.entries[0].interface_name).toBe("can0");
            expect(reply.entries[1].subscriber_count).toBe(0);
        });

        it("evicts a peer whose control send fails", []() {
            ListMessage list = { 0 };
            uint8_t encoded[128];
            size_t encoded_size = ListMessage_Encode(&list, encoded, sizeof(encoded));

            transport.control_result = false;

            sendControlFrom(CLIENT_PEER, encoded, encoded_size);

            expect(transport.close_count).toBe(1);
            expect(transport.last_closed_peer).toBe((uint32_t)CLIENT_PEER);
        });

        it("keeps an unknown peer until its hello deadline", []() {
            connectPeer(999, NULL, false);

            Broker_Tick(&broker, 0);
            Broker_Tick(&broker, 4999999);

            expect(transport.close_count).toBe(0);
        });

        it("evicts an unknown peer that misses the hello deadline telling it why", []() {
            ErrorMessage error;
            uint8_t error_type;

            connectPeer(999, NULL, false);
            Broker_Tick(&broker, 0);

            Broker_Tick(&broker, 5000000);
            error_type = lastReply(&error, ErrorMessage_Decode);

            expect(error_type).toBe(kMESSAGE_TYPE_ERROR);
            expect(error.code).toBe(kERROR_CODE_HELLO_TIMEOUT);
            expect(transport.close_count).toBe(1);
            expect(transport.last_closed_peer).toBe((uint32_t)999);
        });

        it("never evicts peers that declared a role", []() {
            Broker_Tick(&broker, 0);
            Broker_Tick(&broker, 60000000);

            expect(transport.close_count).toBe(0);
        });
    });

    describe("interface configuration", []() {
        beforeEach([]() {
            HubTransportPortMock_Reset(&transport);
            AuthorizationMock_Reset(&authorization);
            Broker_Init(&broker, &transport.port, NULL, &authorization.port, NULL, false);
            events = Broker_Events(&broker);
            BrokerDriver_ConnectAgent(&events, &transport, AGENT_PEER, &truck_registration);
            BrokerDriver_ConnectAdmin(&events, ADMIN_PEER);
            HubTransportPortMock_Reset(&transport);
        });

        it("forwards an admin request to the owning agent with every setting", []() {
            IfconfigMessage forwarded;
            uint8_t forwarded_type;

            sendConfigure(ADMIN_PEER, "can0", IFCONFIG_OP_APPLY);
            forwarded_type = lastReply(&forwarded, IfconfigMessage_Decode);

            expect(transport.control_peers[0]).toBe((uint32_t)AGENT_PEER);
            expect(forwarded_type).toBe(kMESSAGE_TYPE_IFCONFIG);
            expect((const char *)forwarded.interface_name).toBe("can0");
            expect(forwarded.op).toBe(IFCONFIG_OP_APPLY);
            expect(forwarded.settings.fields).toBe((uint32_t)(INTERFACE_FIELD_BITRATE | INTERFACE_FIELD_SAMPLE_POINT));
            expect(forwarded.settings.bitrate).toBe((uint32_t)CONFIGURED_BITRATE);
            expect(forwarded.settings.sample_point).toBe((uint16_t)CONFIGURED_SAMPLE_POINT);
        });

        it("relays the effective settings and the detail back to the requester", []() {
            ConfigureReplyMessage reply;
            uint8_t reply_type;

            sendConfigure(ADMIN_PEER, "can0", IFCONFIG_OP_APPLY);

            replyFromAgent(lastForwardedRequestId(), IFCONFIG_STATUS_APPLY_FAILED, "Device or resource busy");
            reply_type = lastReply(&reply, ConfigureReplyMessage_Decode);

            expect(transport.control_peers[transport.control_count - 1]).toBe((uint32_t)ADMIN_PEER);
            expect(reply_type).toBe(kMESSAGE_TYPE_CONFIGURE_REPLY);
            expect(reply.status).toBe(CONFIGURE_STATUS_APPLY_FAILED);
            expect(reply.settings.bitrate).toBe((uint32_t)CONFIGURED_BITRATE);
            expect((const char *)reply.detail).toBe("Device or resource busy");
        });

        it("relays each reply to its own requester when two configure at once", []() {
            uint32_t first_request_id;

            BrokerDriver_ConnectAdmin(&events, ADMIN_PEER + 1);
            sendConfigure(ADMIN_PEER, "can0", IFCONFIG_OP_APPLY);
            first_request_id = lastForwardedRequestId();
            sendConfigure(ADMIN_PEER + 1, "can0", IFCONFIG_OP_QUERY);

            replyFromAgent(lastForwardedRequestId(), IFCONFIG_STATUS_OK, "");
            replyFromAgent(first_request_id, IFCONFIG_STATUS_OK, "");

            expect(transport.control_peers[transport.control_count - 2]).toBe((uint32_t)(ADMIN_PEER + 1));
            expect(transport.control_peers[transport.control_count - 1]).toBe((uint32_t)ADMIN_PEER);
        });

        it("answers unknown interface without reaching the agent", []() {
            ConfigureReplyMessage reply;

            sendConfigure(ADMIN_PEER, "can9", IFCONFIG_OP_APPLY);
            lastReply(&reply, ConfigureReplyMessage_Decode);

            expect(transport.control_count).toBe(1);
            expect(transport.control_peers[0]).toBe((uint32_t)ADMIN_PEER);
            expect(reply.status).toBe(CONFIGURE_STATUS_UNKNOWN_INTERFACE);
        });

        it("answers unreachable when the agent drops before replying", []() {
            ConfigureReplyMessage reply;

            sendConfigure(ADMIN_PEER, "can0", IFCONFIG_OP_APPLY);

            events.on_peer_disconnected(events.context, AGENT_PEER, 0);
            lastReply(&reply, ConfigureReplyMessage_Decode);

            expect(transport.control_peers[transport.control_count - 1]).toBe((uint32_t)ADMIN_PEER);
            expect(reply.status).toBe(CONFIGURE_STATUS_AGENT_UNREACHABLE);
        });

        it("answers unreachable when the agent does not reply in time", []() {
            ConfigureReplyMessage reply;

            sendConfigure(ADMIN_PEER, "can0", IFCONFIG_OP_APPLY);

            Broker_Tick(&broker, BROKER_IFCONFIG_REPLY_TIMEOUT_US);
            lastReply(&reply, ConfigureReplyMessage_Decode);

            expect(transport.control_peers[transport.control_count - 1]).toBe((uint32_t)ADMIN_PEER);
            expect(reply.status).toBe(CONFIGURE_STATUS_AGENT_UNREACHABLE);
        });

        it("keeps waiting for the agent before the deadline", []() {
            sendConfigure(ADMIN_PEER, "can0", IFCONFIG_OP_APPLY);

            Broker_Tick(&broker, BROKER_IFCONFIG_REPLY_TIMEOUT_US - 1);

            expect(transport.control_peers[transport.control_count - 1]).toBe((uint32_t)AGENT_PEER);
        });

        it("drops the agent's reply once the request timed out", []() {
            uint32_t request_id;
            int control_count_after_timeout;

            sendConfigure(ADMIN_PEER, "can0", IFCONFIG_OP_APPLY);
            request_id = lastForwardedRequestId();
            Broker_Tick(&broker, BROKER_IFCONFIG_REPLY_TIMEOUT_US);
            control_count_after_timeout = transport.control_count;

            replyFromAgent(request_id, IFCONFIG_STATUS_OK, "");

            expect(transport.control_count).toBe(control_count_after_timeout);
        });

        it("frees the slots of requests the agent never answered", []() {
            uint8_t i;

            for(i=0; i<BROKER_PENDING_IFCONFIG_MAX; i++) {
                sendConfigure(ADMIN_PEER, "can0", IFCONFIG_OP_QUERY);
            }
            Broker_Tick(&broker, BROKER_IFCONFIG_REPLY_TIMEOUT_US);
            HubTransportPortMock_Reset(&transport);

            sendConfigure(ADMIN_PEER, "can0", IFCONFIG_OP_QUERY);

            expect(transport.control_count).toBe(1);
            expect(transport.control_peers[0]).toBe((uint32_t)AGENT_PEER);
        });

        it("denies a client whose grant stops at rw", []() {
            ConfigureReplyMessage reply;

            AuthorizationMock_Grant(&authorization, TRUCK_FINGERPRINT, "truck42", "can0", true, true);
            connectClientWithFingerprintAndCapabilities(CLIENT_PEER, TRUCK_FINGERPRINT, 0);

            sendConfigure(CLIENT_PEER, "can0", IFCONFIG_OP_APPLY);
            lastReply(&reply, ConfigureReplyMessage_Decode);

            expect(transport.control_peers[transport.control_count - 1]).toBe((uint32_t)CLIENT_PEER);
            expect(reply.status).toBe(CONFIGURE_STATUS_DENIED);
        });

        it("forwards a client holding an rwa grant to the agent", []() {
            AuthorizationMock_GrantAdmin(&authorization, TRUCK_FINGERPRINT, "truck42", "can0");
            connectClientWithFingerprintAndCapabilities(CLIENT_PEER, TRUCK_FINGERPRINT, 0);

            sendConfigure(CLIENT_PEER, "can0", IFCONFIG_OP_APPLY);

            expect(transport.control_peers[transport.control_count - 1]).toBe((uint32_t)AGENT_PEER);
        });

        it("forwards a plaintext client, which carries no fingerprint", []() {
            BrokerDriver_ConnectClient(&events, CLIENT_PEER);

            sendConfigure(CLIENT_PEER, "can0", IFCONFIG_OP_APPLY);

            expect(transport.control_peers[transport.control_count - 1]).toBe((uint32_t)AGENT_PEER);
        });
    });
});

static void sendConfigure(uint32_t peer_id, const char *interface_name, uint8_t op)
{
    ConfigureMessage request;
    uint8_t encoded[MESSAGE_HEADER_SIZE + CONFIGURE_BODY_SIZE];
    size_t encoded_size;

    memset(&request, 0, sizeof(request));
    snprintf(request.agent_name, sizeof(request.agent_name), "truck42");
    snprintf(request.interface_name, sizeof(request.interface_name), "%s", interface_name);
    request.op = op;
    request.settings.fields = INTERFACE_FIELD_BITRATE | INTERFACE_FIELD_SAMPLE_POINT;
    request.settings.bitrate = CONFIGURED_BITRATE;
    request.settings.sample_point = CONFIGURED_SAMPLE_POINT;
    encoded_size = ConfigureMessage_Encode(&request, encoded, sizeof(encoded));
    sendControlFrom(peer_id, encoded, encoded_size);
}

static uint32_t lastForwardedRequestId(void)
{
    IfconfigMessage forwarded;

    lastReply(&forwarded, IfconfigMessage_Decode);

    return forwarded.request_id;
}

static void replyFromAgent(uint32_t request_id, uint8_t status, const char *detail)
{
    IfconfigReplyMessage reply;
    uint8_t encoded[MESSAGE_HEADER_SIZE + IFCONFIG_REPLY_BODY_SIZE];
    size_t encoded_size;

    memset(&reply, 0, sizeof(reply));
    reply.request_id = request_id;
    reply.status = status;
    reply.settings.fields = INTERFACE_FIELD_BITRATE;
    reply.settings.bitrate = CONFIGURED_BITRATE;
    snprintf(reply.detail, sizeof(reply.detail), "%s", detail);
    encoded_size = IfconfigReplyMessage_Encode(&reply, encoded, sizeof(encoded));
    sendControlFrom(AGENT_PEER, encoded, encoded_size);
}

static uint8_t injectFrom(uint32_t client_peer_id, uint8_t channel)
{
    FrameMessage injected = { 0x456, 2000, channel, 1, 0, 0, { 0x55 } };
    FrameMessage relayed;
    uint8_t encoded[128];
    size_t encoded_size = FrameMessage_Encode(&injected, encoded, sizeof(encoded));

    events.on_peer_frame(events.context, client_peer_id, encoded, encoded_size);
    relayed = relayedFrameAt((uint16_t)(transport.frame_count - 1));
    transport.frame_count = 0;

    return (uint8_t)((relayed.route_flags & FRAME_ROUTE_TOKEN_MASK) >> FRAME_ROUTE_TOKEN_SHIFT);
}

static bool writeFrom(uint32_t client_peer_id, uint8_t channel)
{
    FrameMessage written = { 0x456, 2000, channel, 1, 0, 0, { 0x55 } };
    uint8_t encoded[128];
    size_t encoded_size = FrameMessage_Encode(&written, encoded, sizeof(encoded));

    return events.on_peer_frame(events.context, client_peer_id, encoded, encoded_size);
}

static void sendEchoFromAgent(uint32_t agent_peer_id, uint8_t token)
{
    FrameMessage echo = { 0x456, 2100, 0, 1, 0, 0, { 0x55 } };
    uint8_t encoded[128];
    size_t encoded_size;

    echo.route_flags = (uint8_t)(FRAME_ROUTE_FLAG_ECHO | (token << FRAME_ROUTE_TOKEN_SHIFT));
    encoded_size = FrameMessage_Encode(&echo, encoded, sizeof(encoded));
    events.on_peer_frame(events.context, agent_peer_id, encoded, encoded_size);
}

static FrameMessage relayedFrameAt(uint16_t index)
{
    FrameMessage relayed;
    MessageHeader header;

    MessageHeader_Decode(&header, transport.frame_log[index], transport.frame_sizes[index]);
    FrameMessage_Decode(&relayed, transport.frame_log[index] + MESSAGE_HEADER_SIZE, header.length);

    return relayed;
}

static void openSubscribersBehindOneFullReliableClient(void)
{
    uint32_t interface_id = BrokerDriver_InterfaceIdAt(&events, &transport, 0);

    BrokerDriver_ConnectClientWithCapabilities(&events, CLIENT_PEER, HELLO_CAP_RELIABLE_CHANNELS);
    BrokerDriver_ConnectClientWithCapabilities(&events, CLIENT_PEER + 1, HELLO_CAP_RELIABLE_CHANNELS);
    BrokerDriver_ConnectClient(&events, CLIENT_PEER + 2);
    BrokerDriver_OpenInterface(&events, &transport, CLIENT_PEER, interface_id, OPEN_FLAG_RELIABLE);
    BrokerDriver_OpenInterface(&events, &transport, CLIENT_PEER + 1, interface_id, OPEN_FLAG_RELIABLE);
    BrokerDriver_OpenInterface(&events, &transport, CLIENT_PEER + 2, interface_id, 0);
    transport.full_peer = CLIENT_PEER + 1;
}

static bool sendAgentFrame(void)
{
    FrameMessage frame = { 0x123, 1000, 0, 1, 0, 0, { 0xAA } };
    uint8_t encoded[128];
    size_t encoded_size = FrameMessage_Encode(&frame, encoded, sizeof(encoded));

    return events.on_peer_frame(events.context, AGENT_PEER, encoded, encoded_size);
}

static uint8_t framesTo(uint32_t peer_id)
{
    uint8_t count = 0;
    uint16_t i;

    for(i=0; i<transport.frame_count; i++) {
        if (transport.frame_peers[i] == peer_id) {
            count++;
        }
    }

    return count;
}

static uint8_t openReliableChannel(uint32_t client_peer_id)
{
    uint8_t channel = BrokerDriver_OpenInterface(
        &events,
        &transport,
        client_peer_id,
        reliable_interface_id,
        OPEN_FLAG_RELIABLE
    );

    transport.channel_mode_count = 0;

    return channel;
}

static void closeChannel(uint32_t client_peer_id, uint8_t channel)
{
    CloseMessage close = { channel };
    uint8_t encoded[64];
    size_t encoded_size = CloseMessage_Encode(&close, encoded, sizeof(encoded));

    events.on_peer_control(events.context, client_peer_id, encoded, encoded_size, 0);
}

static void reconnectReliableAgent(void)
{
    HelloMessage hello = { PROTOCOL_VERSION, kPEER_ROLE_AGENT, HELLO_CAP_RELIABLE_CHANNELS, "" };
    uint8_t encoded[512];
    size_t encoded_size;

    events.on_peer_disconnected(events.context, AGENT_PEER, 0);
    transport.control_count = 0;
    connectPeer(AGENT_PEER, NULL, false);
    encoded_size = HelloMessage_Encode(&hello, encoded, sizeof(encoded));
    events.on_peer_control(events.context, AGENT_PEER, encoded, encoded_size, 0);
    encoded_size = RegisterMessage_Encode(&truck_registration, encoded, sizeof(encoded));
    events.on_peer_control(events.context, AGENT_PEER, encoded, encoded_size, 0);
}

static uint16_t errorCodeTo(uint32_t peer_id)
{
    ErrorMessage error;
    int i;

    for(i=0; i<transport.control_count; i++) {
        if (transport.control_peers[i] == peer_id && replyAt(i, &error, ErrorMessage_Decode) == kMESSAGE_TYPE_ERROR) {
            return error.code;
        }
    }

    return 0;
}

static void connectPeerFrom(uint32_t peer_id, const char *host)
{
    HubPeerConnectInfo info = { NULL, NULL, host, kPEER_TRANSPORT_TCP, false };

    events.on_peer_connected(events.context, peer_id, &info, 0);
}

static void connectPeersAwaitingHelloFrom(const char *host, uint32_t count)
{
    uint32_t i;

    for(i=0; i<count; i++) {
        connectPeerFrom(AWAITING_PEER_BASE + i, host);
    }
}

static void connectPeersAwaitingHelloFromDistinctHosts(uint32_t count)
{
    char host[32];
    uint32_t i;

    for(i=0; i<count; i++) {
        snprintf(host, sizeof(host), "203.0.113.%u", i);
        connectPeerFrom(AWAITING_PEER_BASE + i, host);
    }
}

static void sayHelloAsClient(uint32_t peer_id)
{
    HelloMessage hello = { PROTOCOL_VERSION, kPEER_ROLE_CLIENT, 0, "" };
    uint8_t encoded[128];
    size_t encoded_size = HelloMessage_Encode(&hello, encoded, sizeof(encoded));

    events.on_peer_control(events.context, peer_id, encoded, encoded_size, 0);
}

static uint16_t answersToList(uint32_t peer_id)
{
    ListMessage list = { 0 };
    uint8_t encoded[128];
    size_t encoded_size = ListMessage_Encode(&list, encoded, sizeof(encoded));
    int control_count_before = transport.control_count;

    sendControlFrom(peer_id, encoded, encoded_size);

    return (uint16_t)(transport.control_count - control_count_before);
}

static void listRejected(AdminRejectedReplyMessage *reply)
{
    AdminRejectedMessage request = { 0 };
    uint8_t encoded[128];
    size_t encoded_size = AdminRejectedMessage_Encode(&request, encoded, sizeof(encoded));

    HubTransportPortMock_Reset(&transport);
    BrokerDriver_ConnectAdmin(&events, ADMIN_PEER);
    sendControlFrom(ADMIN_PEER, encoded, encoded_size);
    lastReply(reply, AdminRejectedReplyMessage_Decode);
}

static void connectDistinctClients(uint32_t count)
{
    uint32_t i;

    for(i=0; i<count; i++) {
        BrokerDriver_ConnectClient(&events, CROWD_PEER_BASE + i);
    }
}

static void crowdWithUnknownClients(uint32_t count)
{
    uint32_t i;

    for(i=0; i<count; i++) {
        connectClientAt(CROWD_PEER_BASE + i, UNKNOWN_FINGERPRINT, i + 1);
    }
    HubTransportPortMock_Reset(&transport);
}

static void connectClientAt(uint32_t peer_id, const char *fingerprint, uint64_t now_us)
{
    HubPeerConnectInfo info = { fingerprint, NULL, NULL, kPEER_TRANSPORT_TLS, false };
    HelloMessage hello = { PROTOCOL_VERSION, kPEER_ROLE_CLIENT, 0, "" };
    uint8_t encoded[128];
    size_t encoded_size = HelloMessage_Encode(&hello, encoded, sizeof(encoded));

    events.on_peer_connected(events.context, peer_id, &info, now_us);
    events.on_peer_control(events.context, peer_id, encoded, encoded_size, now_us);
}

static void registerBusWithFingerprint(uint32_t peer_id, const char *fingerprint)
{
    HubPeerConnectInfo info = { fingerprint, NULL, NULL, kPEER_TRANSPORT_TLS, false };
    HelloMessage hello = { PROTOCOL_VERSION, kPEER_ROLE_AGENT, 0, "" };
    uint8_t encoded[512];
    size_t encoded_size;

    events.on_peer_connected(events.context, peer_id, &info, 0);
    encoded_size = HelloMessage_Encode(&hello, encoded, sizeof(encoded));
    events.on_peer_control(events.context, peer_id, encoded, encoded_size, 0);
    encoded_size = RegisterMessage_Encode(&bus_registration, encoded, sizeof(encoded));
    events.on_peer_control(events.context, peer_id, encoded, encoded_size, 0);
}

static void fillRegistryWithAgents(bool with_fingerprints)
{
    char fingerprint[IDENTITY_FINGERPRINT_HEX_SIZE];
    uint32_t i;

    for(i=0; i<AGENTS_FILLING_REGISTRY; i++) {
        snprintf(fingerprint, sizeof(fingerprint), "%064u", i);
        registerFullAgentAt(i, with_fingerprints ? fingerprint : NULL, i + 1);
        HubTransportPortMock_Reset(&transport);
    }
}

static void registerFullAgentAt(uint32_t index, const char *fingerprint, uint64_t now_us)
{
    HubPeerConnectInfo info = { fingerprint, NULL, NULL, kPEER_TRANSPORT_TLS, false };
    HelloMessage hello = { PROTOCOL_VERSION, kPEER_ROLE_AGENT, 0, "" };
    RegisterMessage registration;
    uint8_t encoded[1024];
    size_t encoded_size;
    uint8_t i;

    memset(&registration, 0, sizeof(registration));
    snprintf(registration.agent_name, sizeof(registration.agent_name), "fake%u", index);
    registration.interface_count = REGISTER_INTERFACES_MAX;
    for(i=0; i<REGISTER_INTERFACES_MAX; i++) {
        snprintf(registration.interface_names[i], sizeof(registration.interface_names[i]), "can%u", i);
    }

    events.on_peer_connected(events.context, FULL_AGENT_BASE + index, &info, now_us);
    encoded_size = HelloMessage_Encode(&hello, encoded, sizeof(encoded));
    events.on_peer_control(events.context, FULL_AGENT_BASE + index, encoded, encoded_size, now_us);
    encoded_size = RegisterMessage_Encode(&registration, encoded, sizeof(encoded));
    events.on_peer_control(events.context, FULL_AGENT_BASE + index, encoded, encoded_size, now_us);
}

static void sendPinAdd(const char *agent_name, const char *fingerprint, uint8_t flags)
{
    AdminPinAddMessage request;
    uint8_t encoded[256];
    size_t encoded_size;

    memset(&request, 0, sizeof(request));
    snprintf(request.agent_name, sizeof(request.agent_name), "%s", agent_name);
    snprintf(request.fingerprint_hex, sizeof(request.fingerprint_hex), "%s", fingerprint);
    request.flags = flags;
    encoded_size = AdminPinAddMessage_Encode(&request, encoded, sizeof(encoded));
    sendControlFrom(ADMIN_PEER, encoded, encoded_size);
}
