#include <cest>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <cstring>
#include <string>

extern "C" {
#include "platform/linux/tcp/tcp_server_transport.h"
#include "protocol/message_header.h"
}

#define LOOPBACK "127.0.0.1"
#define EPHEMERAL_PORT "0"
#define UNIX_SOCKET_PATH "/tmp/can_hub_test_tcp_server_transport.sock"
#define UNIX_SOCKET_MODE 0600
#define PEER_ID_BASE 0x00000001
#define FIRST_SLOT 0
#define PAYLOAD_SIZE 8
#define MESSAGE_SIZE (MESSAGE_HEADER_SIZE + PAYLOAD_SIZE)
#define RECEIVE_BUFFER_SIZE 65536
#define CLIENTS_MAX 4

typedef struct {
    uint32_t connected;
    uint32_t disconnected;
    uint32_t controls;
    uint32_t frames;
    uint32_t writable;
    uint32_t last_peer_id;
    uint32_t disconnected_peer_id;
    uint8_t last_transport;
    bool last_local;
    bool last_had_origin;
    std::string origins[CLIENTS_MAX];
    std::string origin_hosts[CLIENTS_MAX];
    uint8_t last_control_type;
} RecordedEvents;

static TcpServerTransport transport;
static HubTransportPort *port;
static RecordedEvents recorded;
static int32_t clients[CLIENTS_MAX];
static uint32_t client_count;
static std::string listen_origin_prefix;
static uint32_t first_peer_id;
static uint32_t second_peer_id;
static bool sent;
static bool fits;
static ssize_t client_received;
static uint8_t received_type;

static void startTcp(void);
static void startUnix(void);
static void stopTransport(void);
static uint16_t listenPort(void);
static int32_t connectTcp(void);
static int32_t connectUnix(void);
static void acceptClients(uint32_t count, int32_t (*connect_client)(void));
static void clientSends(uint8_t type);
static void clientHangsUp(void);
static void reconnectAfterPortClose(void);
static void sendControlToPeer(void);
static void fillPeerBacklog(void);
static void drainClientAndFlush(void);
static void writeMessage(int32_t fd, uint8_t type);
static HubTransportEvents recordingEvents(void);
static void onConnected(void *context, uint32_t peer_id, const HubPeerConnectInfo *info, uint64_t now_us);
static void onDisconnected(void *context, uint32_t peer_id, uint64_t now_us);
static void onControl(void *context, uint32_t peer_id, const uint8_t *data, size_t size, uint64_t now_us);
static bool onFrame(void *context, uint32_t peer_id, const uint8_t *data, size_t size);
static void onWritable(void *context, uint32_t peer_id);

describe("TcpServerTransport over tcp", []() {
    beforeEach([]() {
        startTcp();
    });

    afterEach([]() {
        stopTransport();
    });

    it("reports each peer accepted in one batch with its own origin", []() {
        acceptClients(2, connectTcp);

        expect(recorded.connected).toBe((uint32_t)2);
        expect(recorded.last_transport).toBe((uint8_t)kPEER_TRANSPORT_TCP);
        expect(recorded.last_local).toBe(false);
        expect(recorded.origins[0].rfind(listen_origin_prefix, 0)).toBe((size_t)0);
        expect(recorded.origins[1].rfind(listen_origin_prefix, 0)).toBe((size_t)0);
        expect(recorded.origin_hosts[1]).toBe(std::string(LOOPBACK));
    });

    it("hands a control message and a frame to the core by type", []() {
        acceptClients(1, connectTcp);

        clientSends(kMESSAGE_TYPE_HELLO);
        clientSends(kMESSAGE_TYPE_FRAME);

        expect(recorded.controls).toBe((uint32_t)1);
        expect(recorded.last_control_type).toBe((uint8_t)kMESSAGE_TYPE_HELLO);
        expect(recorded.frames).toBe((uint32_t)1);
    });

    it("reports the peer gone when it hangs up", []() {
        acceptClients(1, connectTcp);

        clientHangsUp();

        expect(recorded.disconnected).toBe((uint32_t)1);
        expect(recorded.disconnected_peer_id).toBe(first_peer_id);
        expect(TcpServerTransport_SlotFd(&transport, FIRST_SLOT)).toBe((int32_t)TCP_CHANNEL_NO_SOCKET);
    });

    it("gives a reused slot a fresh peer id and drops sends to the old one", []() {
        acceptClients(1, connectTcp);

        reconnectAfterPortClose();

        expect(recorded.disconnected).toBe((uint32_t)0);
        expect(second_peer_id != first_peer_id).toBe(true);
        expect(TcpServerTransport_SlotPeerId(&transport, FIRST_SLOT)).toBe(second_peer_id);
        expect(sent).toBe(false);
    });

    it("delivers what the core sends to the peer", []() {
        acceptClients(1, connectTcp);

        sendControlToPeer();

        expect(sent).toBe(true);
        expect(client_received).toBe((ssize_t)MESSAGE_SIZE);
        expect(received_type).toBe((uint8_t)kMESSAGE_TYPE_LIST_REPLY);
    });

    it("refuses a frame while the peer's backlog is full", []() {
        acceptClients(1, connectTcp);

        fillPeerBacklog();

        expect(fits).toBe(false);
        expect(TcpServerTransport_SlotWantsWritable(&transport, FIRST_SLOT)).toBe(true);
    });

    it("takes frames again and tells the core once the peer drains", []() {
        acceptClients(1, connectTcp);
        fillPeerBacklog();

        drainClientAndFlush();

        expect(fits).toBe(true);
        expect(recorded.writable).toBe((uint32_t)1);
    });
});

describe("TcpServerTransport over unix", []() {
    beforeEach([]() {
        startUnix();
    });

    afterEach([]() {
        stopTransport();
    });

    it("reports a local peer with no origin", []() {
        acceptClients(1, connectUnix);

        expect(recorded.connected).toBe((uint32_t)1);
        expect(recorded.last_transport).toBe((uint8_t)kPEER_TRANSPORT_UNIX);
        expect(recorded.last_local).toBe(true);
        expect(recorded.last_had_origin).toBe(false);
    });
});

static void startTcp(void)
{
    HubTransportEvents events = recordingEvents();

    recorded = RecordedEvents();
    client_count = 0;
    TcpServerTransport_Init(&transport, LOOPBACK, EPHEMERAL_PORT, PEER_ID_BASE, &events);
    port = TcpServerTransport_Port(&transport);
    listen_origin_prefix = std::string(LOOPBACK) + ":";
}

static void startUnix(void)
{
    HubTransportEvents events = recordingEvents();

    recorded = RecordedEvents();
    client_count = 0;
    TcpServerTransport_InitUnix(&transport, UNIX_SOCKET_PATH, UNIX_SOCKET_MODE, PEER_ID_BASE, &events);
    port = TcpServerTransport_Port(&transport);
}

static void stopTransport(void)
{
    uint32_t i;
    uint16_t slot;

    for(i=0; i<client_count; i++) {
        close(clients[i]);
    }
    for(slot=0; slot<TcpServerTransport_SlotsTouched(&transport); slot++) {
        if (TcpServerTransport_SlotFd(&transport, slot) != TCP_CHANNEL_NO_SOCKET) {
            port->close_peer(port->context, TcpServerTransport_SlotPeerId(&transport, slot));
        }
    }
    close(TcpServerTransport_ListenFd(&transport));
    unlink(UNIX_SOCKET_PATH);
}

static uint16_t listenPort(void)
{
    struct sockaddr_storage address;
    socklen_t size = sizeof(address);

    getsockname(TcpServerTransport_ListenFd(&transport), (struct sockaddr *)&address, &size);
    if (address.ss_family == AF_INET6) {
        return ntohs(((struct sockaddr_in6 *)&address)->sin6_port);
    }
    return ntohs(((struct sockaddr_in *)&address)->sin_port);
}

static int32_t connectTcp(void)
{
    struct sockaddr_in address;
    int32_t fd = socket(AF_INET, SOCK_STREAM, 0);

    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_port = htons(listenPort());
    inet_pton(AF_INET, LOOPBACK, &address.sin_addr);
    connect(fd, (struct sockaddr *)&address, sizeof(address));
    return fd;
}

static int32_t connectUnix(void)
{
    struct sockaddr_un address;
    int32_t fd = socket(AF_UNIX, SOCK_STREAM, 0);

    memset(&address, 0, sizeof(address));
    address.sun_family = AF_UNIX;
    strncpy(address.sun_path, UNIX_SOCKET_PATH, sizeof(address.sun_path) - 1);
    connect(fd, (struct sockaddr *)&address, sizeof(address));
    return fd;
}

static void acceptClients(uint32_t count, int32_t (*connect_client)(void))
{
    uint32_t i;

    for(i=0; i<count; i++) {
        clients[client_count++] = connect_client();
    }
    TcpServerTransport_OnAcceptReady(&transport);
    first_peer_id = TcpServerTransport_SlotPeerId(&transport, FIRST_SLOT);
}

static void clientSends(uint8_t type)
{
    writeMessage(clients[0], type);
    TcpServerTransport_OnSlotReadable(&transport, FIRST_SLOT);
}

static void clientHangsUp(void)
{
    close(clients[0]);
    client_count = 0;
    TcpServerTransport_OnSlotReadable(&transport, FIRST_SLOT);
}

static void reconnectAfterPortClose(void)
{
    uint8_t message[MESSAGE_SIZE];
    MessageHeader header = { kMESSAGE_TYPE_LIST_REPLY, 0, PAYLOAD_SIZE };

    port->close_peer(port->context, first_peer_id);
    clients[client_count++] = connectTcp();
    TcpServerTransport_OnAcceptReady(&transport);
    second_peer_id = TcpServerTransport_SlotPeerId(&transport, FIRST_SLOT);
    memset(message, 0, sizeof(message));
    MessageHeader_Encode(&header, message, sizeof(message));
    sent = port->send_control(port->context, first_peer_id, message, sizeof(message));
}

static void sendControlToPeer(void)
{
    uint8_t message[MESSAGE_SIZE];
    uint8_t received[RECEIVE_BUFFER_SIZE];
    MessageHeader header = { kMESSAGE_TYPE_LIST_REPLY, 0, PAYLOAD_SIZE };

    memset(message, 0, sizeof(message));
    MessageHeader_Encode(&header, message, sizeof(message));
    sent = port->send_control(port->context, first_peer_id, message, sizeof(message));
    client_received = recv(clients[0], received, sizeof(received), 0);
    received_type = received[0];
}

static void fillPeerBacklog(void)
{
    uint8_t message[MESSAGE_SIZE];
    MessageHeader header = { kMESSAGE_TYPE_FRAME, 0, PAYLOAD_SIZE };
    int32_t receive_buffer = 1;

    setsockopt(clients[0], SOL_SOCKET, SO_RCVBUF, &receive_buffer, sizeof(receive_buffer));
    memset(message, 0, sizeof(message));
    MessageHeader_Encode(&header, message, sizeof(message));
    while (port->send_frame(port->context, first_peer_id, 0, message, sizeof(message))) {
    }
    fits = port->frame_fits(port->context, first_peer_id, 0, sizeof(message));
}

static void drainClientAndFlush(void)
{
    uint8_t received[RECEIVE_BUFFER_SIZE];

    while (TcpServerTransport_SlotWantsWritable(&transport, FIRST_SLOT)) {
        recv(clients[0], received, sizeof(received), MSG_DONTWAIT);
        TcpServerTransport_OnSlotWritable(&transport, FIRST_SLOT);
    }
    fits = port->frame_fits(port->context, first_peer_id, 0, MESSAGE_SIZE);
}

static void writeMessage(int32_t fd, uint8_t type)
{
    uint8_t message[MESSAGE_SIZE];
    MessageHeader header = { type, 0, PAYLOAD_SIZE };

    memset(message, 0, sizeof(message));
    MessageHeader_Encode(&header, message, sizeof(message));
    send(fd, message, sizeof(message), 0);
}

static HubTransportEvents recordingEvents(void)
{
    HubTransportEvents events;

    events.context = &recorded;
    events.on_peer_connected = onConnected;
    events.on_peer_disconnected = onDisconnected;
    events.on_peer_control = onControl;
    events.on_peer_frame = onFrame;
    events.on_peer_writable = onWritable;
    return events;
}

static void onConnected(void *context, uint32_t peer_id, const HubPeerConnectInfo *info, uint64_t now_us)
{
    RecordedEvents *events = (RecordedEvents *)context;

    (void)now_us;
    if (events->connected < CLIENTS_MAX && info->origin != NULL) {
        events->origins[events->connected] = info->origin;
        events->origin_hosts[events->connected] = info->origin_host;
    }
    events->connected++;
    events->last_peer_id = peer_id;
    events->last_transport = info->transport_kind;
    events->last_local = info->local;
    events->last_had_origin = info->origin != NULL;
}

static void onDisconnected(void *context, uint32_t peer_id, uint64_t now_us)
{
    RecordedEvents *events = (RecordedEvents *)context;

    (void)now_us;
    events->disconnected++;
    events->disconnected_peer_id = peer_id;
}

static void onControl(void *context, uint32_t peer_id, const uint8_t *data, size_t size, uint64_t now_us)
{
    RecordedEvents *events = (RecordedEvents *)context;

    (void)peer_id;
    (void)size;
    (void)now_us;
    events->controls++;
    events->last_control_type = data[0];
}

static bool onFrame(void *context, uint32_t peer_id, const uint8_t *data, size_t size)
{
    RecordedEvents *events = (RecordedEvents *)context;

    (void)peer_id;
    (void)data;
    (void)size;
    events->frames++;
    return true;
}

static void onWritable(void *context, uint32_t peer_id)
{
    RecordedEvents *events = (RecordedEvents *)context;

    (void)peer_id;
    events->writable++;
}
