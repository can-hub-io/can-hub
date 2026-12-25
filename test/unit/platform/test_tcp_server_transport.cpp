#include <cest>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <cstring>

extern "C" {
#include "platform/linux/tcp/tcp_server_transport.h"
#include "protocol/message_header.h"
#include "hub_transport_events_recorder.h"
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
#define BURST_FRAMES 2000
#define TURNS_MAX 100

static TcpServerTransport transport;
static HubTransportPort *port;
static HubTransportEventsRecorder recorded;
static int32_t clients[CLIENTS_MAX];
static uint32_t client_count;
static uint32_t first_peer_id;
static uint32_t second_peer_id;
static bool sent;
static bool fits;
static ssize_t client_received;
static uint8_t received_type;
static uint32_t frames_after_one_turn;
static ssize_t received_while_corked;
static ssize_t received_after_uncork;
static bool answers;

static void startTcp(void);
static void startUnix(void);
static void stopTransport(void);
static void abandonSocket(void);
static void askWhetherSocketAnswers(void);
static uint16_t listenPort(void);
static int32_t connectTcp(void);
static int32_t connectUnix(void);
static void acceptClients(uint32_t count, int32_t (*connect_client)(void));
static void clientSends(uint8_t type);
static void clientSendsBurst(void);
static void clientSendsBurstWhileRefused(void);
static void acceptFramesAgain(void);
static void clientHangsUp(void);
static void reconnectAfterPortClose(void);
static void sendControlToPeer(void);
static void fillPeerBacklog(void);
static void drainClientAndFlush(void);
static void sendToPeer(uint8_t type);
static void sendCorked(uint8_t type, uint32_t count);
static ssize_t receiveNow(void);
static void writeMessage(int32_t fd, uint8_t type);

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
        expect(strncmp(recorded.origins[0], LOOPBACK ":", strlen(LOOPBACK ":"))).toBe(0);
        expect(strncmp(recorded.origins[1], LOOPBACK ":", strlen(LOOPBACK ":"))).toBe(0);
        expect((const char *)recorded.origin_hosts[1]).toBe(LOOPBACK);
    });

    it("hands a control message and a frame to the core by type", []() {
        acceptClients(1, connectTcp);

        clientSends(kMESSAGE_TYPE_HELLO);
        clientSends(kMESSAGE_TYPE_FRAME);

        expect(recorded.controls).toBe((uint32_t)1);
        expect(recorded.last_control_type).toBe((uint8_t)kMESSAGE_TYPE_HELLO);
        expect(recorded.frames).toBe((uint32_t)1);
    });

    it("takes a long burst in several turns without losing any of it", []() {
        acceptClients(1, connectTcp);

        clientSendsBurst();

        expect(frames_after_one_turn > 0).toBe(true);
        expect(frames_after_one_turn < BURST_FRAMES).toBe(true);
        expect(recorded.frames).toBe((uint32_t)BURST_FRAMES);
    });

    it("stops reading a client whose frame the core refuses", []() {
        acceptClients(1, connectTcp);

        clientSendsBurstWhileRefused();

        expect(recorded.frames).toBe((uint32_t)0);
        expect(TcpServerTransport_SlotStalled(&transport, FIRST_SLOT)).toBe(true);
    });

    it("loses no refused frame, not even when the client hangs up meanwhile", []() {
        acceptClients(1, connectTcp);

        clientSendsBurstWhileRefused();
        clientHangsUp();
        acceptFramesAgain();

        expect(recorded.frames).toBe((uint32_t)BURST_FRAMES);
        expect(recorded.disconnected).toBe((uint32_t)1);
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
        expect(recorded.writable > 0).toBe(true);
    });

    it("holds the frames of a corked event and sends them together", []() {
        acceptClients(1, connectTcp);

        sendCorked(kMESSAGE_TYPE_FRAME, 3);

        expect(received_while_corked).toBe((ssize_t)-1);
        expect(received_after_uncork).toBe((ssize_t)(3 * MESSAGE_SIZE));
    });

    it("sends a control message at once while corked, with the frames before it", []() {
        acceptClients(1, connectTcp);
        TcpServerTransport_Cork(&transport);
        sendToPeer(kMESSAGE_TYPE_FRAME);

        sendCorked(kMESSAGE_TYPE_ERROR, 1);

        expect(received_while_corked).toBe((ssize_t)(2 * MESSAGE_SIZE));
    });

    it("does not hold more than half the backlog", []() {
        acceptClients(1, connectTcp);

        sendCorked(kMESSAGE_TYPE_FRAME, TCP_CHANNEL_TX_BACKLOG_SIZE / MESSAGE_SIZE);

        expect(received_while_corked > TCP_CHANNEL_TX_BACKLOG_SIZE / 2 - MESSAGE_SIZE).toBe(true);
    });

    it("skips a peer that left while its frames were held", []() {
        acceptClients(1, connectTcp);
        TcpServerTransport_Cork(&transport);
        sendToPeer(kMESSAGE_TYPE_FRAME);

        clientHangsUp();
        TcpServerTransport_Uncork(&transport);

        expect(recorded.disconnected).toBe((uint32_t)1);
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

    it("tells that its socket answers", []() {
        askWhetherSocketAnswers();

        expect(answers).toBe(true);
    });

    it("tells that the socket left by a dead hub does not answer", []() {
        abandonSocket();

        askWhetherSocketAnswers();

        expect(answers).toBe(false);
    });

    it("takes over the socket left by a dead hub", []() {
        abandonSocket();

        startUnix();
        askWhetherSocketAnswers();

        expect(answers).toBe(true);
    });
});

static void startTcp(void)
{
    HubTransportEvents events;

    HubTransportEventsRecorder_Reset(&recorded);
    events = HubTransportEventsRecorder_Events(&recorded);
    client_count = 0;
    TcpServerTransport_Init(&transport, LOOPBACK, EPHEMERAL_PORT, PEER_ID_BASE, &events);
    port = TcpServerTransport_Port(&transport);
}

static void startUnix(void)
{
    HubTransportEvents events;

    HubTransportEventsRecorder_Reset(&recorded);
    events = HubTransportEventsRecorder_Events(&recorded);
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

static void abandonSocket(void)
{
    close(TcpServerTransport_ListenFd(&transport));
}

static void askWhetherSocketAnswers(void)
{
    answers = TcpServerTransport_UnixSocketAnswers(UNIX_SOCKET_PATH);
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
    int32_t nodelay = 1;

    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_port = htons(listenPort());
    inet_pton(AF_INET, LOOPBACK, &address.sin_addr);
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay));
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

static void clientSendsBurst(void)
{
    uint32_t i;

    for(i=0; i<BURST_FRAMES; i++) {
        writeMessage(clients[0], kMESSAGE_TYPE_FRAME);
    }
    TcpServerTransport_OnSlotReadable(&transport, FIRST_SLOT);
    frames_after_one_turn = recorded.frames;
    for(i=0; i<TURNS_MAX && recorded.frames < BURST_FRAMES; i++) {
        TcpServerTransport_OnSlotReadable(&transport, FIRST_SLOT);
    }
}

static void clientSendsBurstWhileRefused(void)
{
    recorded.refuse_frames = true;
    clientSendsBurst();
}

static void acceptFramesAgain(void)
{
    uint32_t i;

    recorded.refuse_frames = false;
    for(i=0; i<TURNS_MAX && recorded.disconnected == 0; i++) {
        TcpServerTransport_RetryStalled(&transport);
        TcpServerTransport_OnSlotReadable(&transport, FIRST_SLOT);
    }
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

static void sendToPeer(uint8_t type)
{
    uint8_t message[MESSAGE_SIZE];
    MessageHeader header = { type, 0, PAYLOAD_SIZE };

    memset(message, 0, sizeof(message));
    MessageHeader_Encode(&header, message, sizeof(message));
    if (type == kMESSAGE_TYPE_FRAME) {
        port->send_frame(port->context, first_peer_id, 0, message, sizeof(message));
        return;
    }
    port->send_control(port->context, first_peer_id, message, sizeof(message));
}

static void sendCorked(uint8_t type, uint32_t count)
{
    uint32_t i;

    TcpServerTransport_Cork(&transport);
    for(i=0; i<count; i++) {
        sendToPeer(type);
    }
    received_while_corked = receiveNow();
    TcpServerTransport_Uncork(&transport);
    received_after_uncork = receiveNow();
}

static ssize_t receiveNow(void)
{
    uint8_t received[RECEIVE_BUFFER_SIZE];

    return recv(clients[0], received, sizeof(received), MSG_DONTWAIT);
}

static void writeMessage(int32_t fd, uint8_t type)
{
    uint8_t message[MESSAGE_SIZE];
    MessageHeader header = { type, 0, PAYLOAD_SIZE };

    memset(message, 0, sizeof(message));
    MessageHeader_Encode(&header, message, sizeof(message));
    send(fd, message, sizeof(message), 0);
}
