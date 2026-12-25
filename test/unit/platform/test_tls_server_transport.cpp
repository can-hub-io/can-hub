#include <cest>

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>
#include <cstring>

extern "C" {
#include "platform/linux/clock/clock.h"
#include "platform/linux/shared/handshake_limits.h"
#include "platform/linux/shared/tls_identity.h"
#include "platform/linux/tls/tls_channel.h"
#include "platform/linux/tls/tls_client_security.h"
#include "platform/linux/tls/tls_server_transport.h"
#include "protocol/message_header.h"
#include "hub_transport_events_recorder.h"
}

#define STATE_DIRECTORY "/tmp/can_hub_test_tls_server_transport"
#define STATE_DIRECTORY_MODE 0755
#define NULL_DEVICE "/dev/null"
#define PIN_STORE_PATH STATE_DIRECTORY "/known_hubs"
#define PIN_KEY "localhost:7227"
#define SERVER_NAME "localhost"
#define LOOPBACK "127.0.0.1"
#define EPHEMERAL_PORT "0"
#define PEER_ID_BASE 0xC0000001
#define FIRST_SLOT 0
#define PAYLOAD_SIZE 8
#define MESSAGE_SIZE (MESSAGE_HEADER_SIZE + PAYLOAD_SIZE)
#define PUMP_ROUNDS_MAX 64
#define CHUNK_SIZE 16384
#define CLIENTS_MAX (HANDSHAKES_PER_HOST_MAX + 1)
#define PAST_HANDSHAKE_DEADLINE_US (HANDSHAKE_TIMEOUT_US * 2)

typedef struct {
    int32_t fd;
    TlsChannel channel;
} TlsTestClient;

#define TLS_RECORD_OVERHEAD 22
#define BURST_RECORDS 500
#define TURNS_MAX 100

static TlsServerTransport transport;
static HubTransportPort *port;
static HubTransportEventsRecorder recorded;
static TlsClientSecurity client_security;
static TlsTestClient clients[CLIENTS_MAX];
static uint32_t client_count;
static char hub_certificate[TLS_IDENTITY_PATH_MAX];
static char hub_key[TLS_IDENTITY_PATH_MAX];
static char client_certificate[TLS_IDENTITY_PATH_MAX];
static char client_key[TLS_IDENTITY_PATH_MAX];
static char client_fingerprint[TLS_IDENTITY_FINGERPRINT_HEX_SIZE];
static uint32_t first_peer_id;
static uint32_t second_peer_id;
static uint32_t handshaking_peer_id;
static bool sent;
static bool client_established;
static uint32_t peers_held;
static bool last_client_closed;
static uint32_t frames_after_one_turn;
static ssize_t received_while_corked;
static ssize_t received_after_uncork;

static void startTransport(void);
static void keepLogsOffSockets(void);
static void stopTransport(void);
static uint16_t listenPort(void);
static void connectClient(void);
static void handshakeOneClient(void);
static void pumpHandshake(TlsTestClient *client, uint16_t slot);
static void moveClientCiphertext(TlsTestClient *client);
static void readServerCiphertext(TlsTestClient *client);
static void clientSendsHello(void);
static void clientSendsBurst(void);
static void clientSendsBurstWhileRefused(void);
static void acceptFramesAgain(void);
static void clientHangsUp(void);
static void acceptWithoutHandshake(void);
static void sendBeforeHandshake(void);
static void reapStalledHandshake(void);
static void openMoreHandshakesThanAHostMayHold(void);
static void reconnectAfterPortClose(void);
static bool serverClosed(const TlsTestClient *client);
static void sendThreeFramesCorked(void);
static ssize_t receiveNow(void);
static void encodeMessage(uint8_t type, uint8_t *message);

describe("TlsServerTransport", []() {
    beforeEach([]() {
        startTransport();
    });

    afterEach([]() {
        stopTransport();
    });

    it("announces a peer with its client fingerprint once the handshake completes", []() {
        handshakeOneClient();

        expect(client_established).toBe(true);
        expect(recorded.connected).toBe((uint32_t)1);
        expect(recorded.last_transport).toBe((uint8_t)kPEER_TRANSPORT_TLS);
        expect((const char *)recorded.last_fingerprint).toBe((const char *)client_fingerprint);
        expect((const char *)recorded.origin_hosts[0]).toBe(LOOPBACK);
    });

    it("hands what the client sends to the core once established", []() {
        handshakeOneClient();

        clientSendsHello();

        expect(recorded.controls).toBe((uint32_t)1);
        expect(recorded.last_control_type).toBe((uint8_t)kMESSAGE_TYPE_HELLO);
    });

    it("takes a long burst in several turns without losing any of it", []() {
        handshakeOneClient();

        clientSendsBurst();

        expect(frames_after_one_turn > 0).toBe(true);
        expect(frames_after_one_turn < BURST_RECORDS).toBe(true);
        expect(recorded.frames).toBe((uint32_t)BURST_RECORDS);
    });

    it("encrypts the frames of a corked event as one record", []() {
        handshakeOneClient();

        sendThreeFramesCorked();

        expect(received_while_corked).toBe((ssize_t)-1);
        expect(received_after_uncork).toBe((ssize_t)(3 * MESSAGE_SIZE + TLS_RECORD_OVERHEAD));
    });

    it("refuses to send to a peer still in its handshake", []() {
        acceptWithoutHandshake();

        sendBeforeHandshake();

        expect(recorded.connected).toBe((uint32_t)0);
        expect(sent).toBe(false);
    });

    it("reaps a stalled handshake without telling the core", []() {
        acceptWithoutHandshake();

        reapStalledHandshake();

        expect(TlsServerTransport_SlotFd(&transport, FIRST_SLOT)).toBe((int32_t)TLS_CHANNEL_NO_SOCKET);
        expect(recorded.disconnected).toBe((uint32_t)0);
    });

    it("holds four handshakes from one host and turns the fifth away", []() {
        openMoreHandshakesThanAHostMayHold();

        expect(peers_held).toBe((uint32_t)HANDSHAKES_PER_HOST_MAX);
        expect(last_client_closed).toBe(true);
    });

    it("stops reading a client whose frame the core refuses", []() {
        handshakeOneClient();

        clientSendsBurstWhileRefused();

        expect(recorded.frames).toBe((uint32_t)0);
        expect(TlsServerTransport_SlotStalled(&transport, FIRST_SLOT)).toBe(true);
    });

    it("loses no refused frame, not even when the client hangs up meanwhile", []() {
        handshakeOneClient();

        clientSendsBurstWhileRefused();
        clientHangsUp();
        acceptFramesAgain();

        expect(recorded.frames).toBe((uint32_t)BURST_RECORDS);
        expect(recorded.disconnected).toBe((uint32_t)1);
    });

    it("reports an announced peer gone when it hangs up", []() {
        handshakeOneClient();

        clientHangsUp();

        expect(recorded.disconnected).toBe((uint32_t)1);
        expect(recorded.disconnected_peer_id).toBe(first_peer_id);
    });

    it("gives a reused slot a fresh peer id and drops sends to the old one", []() {
        handshakeOneClient();

        reconnectAfterPortClose();

        expect(recorded.disconnected).toBe((uint32_t)0);
        expect(second_peer_id != first_peer_id).toBe(true);
        expect(TlsServerTransport_SlotPeerId(&transport, FIRST_SLOT)).toBe(second_peer_id);
        expect(sent).toBe(false);
    });
});

static void startTransport(void)
{
    TlsClientSecurityConfig config;
    HubTransportEvents events;

    keepLogsOffSockets();
    mkdir(STATE_DIRECTORY, STATE_DIRECTORY_MODE);
    TlsIdentity_LoadOrCreate(STATE_DIRECTORY, "hub", hub_certificate, hub_key);
    TlsIdentity_LoadOrCreate(STATE_DIRECTORY, "client", client_certificate, client_key);
    TlsIdentity_FingerprintOfFile(client_certificate, client_fingerprint);
    std::remove(PIN_STORE_PATH);

    HubTransportEventsRecorder_Reset(&recorded);
    events = HubTransportEventsRecorder_Events(&recorded);
    client_count = 0;
    TlsServerTransport_Init(&transport, LOOPBACK, EPHEMERAL_PORT, hub_certificate, hub_key, PEER_ID_BASE, &events);
    port = TlsServerTransport_Port(&transport);

    memset(&config, 0, sizeof(config));
    config.certificate_path = client_certificate;
    config.key_path = client_key;
    config.pin_store_path = PIN_STORE_PATH;
    config.pin_key = PIN_KEY;
    config.pin_policy = kPIN_POLICY_ANY_HUB;
    TlsClientSecurity_Init(&client_security, &config);
}

static void stopTransport(void)
{
    uint32_t i;
    uint16_t slot;

    for(i=0; i<client_count; i++) {
        TlsChannel_Close(&clients[i].channel);
        if (clients[i].fd >= 0) {
            close(clients[i].fd);
        }
    }
    for(slot=0; slot<TlsServerTransport_SlotsTouched(&transport); slot++) {
        if (TlsServerTransport_SlotFd(&transport, slot) != TLS_CHANNEL_NO_SOCKET) {
            port->close_peer(port->context, TlsServerTransport_SlotPeerId(&transport, slot));
        }
    }
    close(TlsServerTransport_ListenFd(&transport));
    TlsServerSecurity_Free(&transport.security);
    TlsClientSecurity_Free(&client_security);
}

static uint16_t listenPort(void)
{
    struct sockaddr_storage address;
    socklen_t size = sizeof(address);

    getsockname(TlsServerTransport_ListenFd(&transport), (struct sockaddr *)&address, &size);
    if (address.ss_family == AF_INET6) {
        return ntohs(((struct sockaddr_in6 *)&address)->sin6_port);
    }
    return ntohs(((struct sockaddr_in *)&address)->sin_port);
}

static void connectClient(void)
{
    TlsTestClient *client = &clients[client_count++];
    struct sockaddr_in address;
    ptls_t *session;
    int32_t nodelay = 1;

    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_port = htons(listenPort());
    inet_pton(AF_INET, LOOPBACK, &address.sin_addr);
    client->fd = socket(AF_INET, SOCK_STREAM, 0);
    setsockopt(client->fd, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay));
    connect(client->fd, (struct sockaddr *)&address, sizeof(address));
    TlsChannel_Reset(&client->channel);
    TlsClientSecurity_NewSession(&client_security, SERVER_NAME, &session);
    TlsChannel_Bind(&client->channel, session, TlsClientSecurity_HandshakeProperties(&client_security));
}

static void handshakeOneClient(void)
{
    connectClient();
    TlsServerTransport_OnAcceptReady(&transport);
    first_peer_id = TlsServerTransport_SlotPeerId(&transport, FIRST_SLOT);
    pumpHandshake(&clients[0], FIRST_SLOT);
    client_established = TlsChannel_IsEstablished(&clients[0].channel);
}

static void pumpHandshake(TlsTestClient *client, uint16_t slot)
{
    uint32_t round;

    TlsChannel_Pump(&client->channel);
    for(round=0; round<PUMP_ROUNDS_MAX; round++) {
        moveClientCiphertext(client);
        TlsServerTransport_OnSlotReadable(&transport, slot);
        readServerCiphertext(client);
        if (TlsChannel_IsEstablished(&client->channel) && recorded.connected > 0) {
            return;
        }
    }
}

static void moveClientCiphertext(TlsTestClient *client)
{
    size_t pending;

    TlsChannel_Flush(&client->channel);
    pending = TlsChannel_PendingCiphertext(&client->channel);
    if (pending == 0) {
        return;
    }
    send(client->fd, TlsChannel_Ciphertext(&client->channel), pending, MSG_NOSIGNAL);
    TlsChannel_ConsumeCiphertext(&client->channel, pending);
}

static void readServerCiphertext(TlsTestClient *client)
{
    uint8_t chunk[CHUNK_SIZE];
    ssize_t received = recv(client->fd, chunk, sizeof(chunk), MSG_DONTWAIT);
    size_t offset = 0;
    size_t consumed;

    while (received > 0 && offset < (size_t)received) {
        if (!TlsChannel_PushCiphertext(&client->channel, chunk + offset, (size_t)received - offset, &consumed, NULL)) {
            return;
        }
        if (consumed == 0) {
            return;
        }
        offset += consumed;
    }
}

static void clientSendsHello(void)
{
    uint8_t message[MESSAGE_SIZE];

    encodeMessage(kMESSAGE_TYPE_HELLO, message);
    TlsChannel_Queue(&clients[0].channel, message, sizeof(message));
    moveClientCiphertext(&clients[0]);
    TlsServerTransport_OnSlotReadable(&transport, FIRST_SLOT);
}

static void clientSendsBurst(void)
{
    uint8_t message[MESSAGE_SIZE];
    uint32_t i;

    encodeMessage(kMESSAGE_TYPE_FRAME, message);
    for(i=0; i<BURST_RECORDS; i++) {
        TlsChannel_Queue(&clients[0].channel, message, sizeof(message));
        moveClientCiphertext(&clients[0]);
    }
    TlsServerTransport_OnSlotReadable(&transport, FIRST_SLOT);
    frames_after_one_turn = recorded.frames;
    for(i=0; i<TURNS_MAX && recorded.frames < BURST_RECORDS; i++) {
        TlsServerTransport_OnSlotReadable(&transport, FIRST_SLOT);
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
        TlsServerTransport_RetryStalled(&transport);
        TlsServerTransport_OnSlotReadable(&transport, FIRST_SLOT);
    }
}

static void clientHangsUp(void)
{
    close(clients[0].fd);
    clients[0].fd = -1;
    TlsServerTransport_OnSlotReadable(&transport, FIRST_SLOT);
}

static void acceptWithoutHandshake(void)
{
    connectClient();
    TlsServerTransport_OnAcceptReady(&transport);
    handshaking_peer_id = TlsServerTransport_SlotPeerId(&transport, FIRST_SLOT);
}

static void sendBeforeHandshake(void)
{
    uint8_t message[MESSAGE_SIZE];

    encodeMessage(kMESSAGE_TYPE_LIST_REPLY, message);
    sent = port->send_control(port->context, handshaking_peer_id, message, sizeof(message));
}

static void reapStalledHandshake(void)
{
    TlsServerTransport_Tick(&transport, Clock_MonotonicUs() + PAST_HANDSHAKE_DEADLINE_US);
}

static void openMoreHandshakesThanAHostMayHold(void)
{
    uint32_t i;
    uint16_t slot;

    for(i=0; i<CLIENTS_MAX; i++) {
        connectClient();
    }
    TlsServerTransport_OnAcceptReady(&transport);
    peers_held = 0;
    for(slot=0; slot<TlsServerTransport_SlotsTouched(&transport); slot++) {
        if (TlsServerTransport_SlotFd(&transport, slot) != TLS_CHANNEL_NO_SOCKET) {
            peers_held++;
        }
    }
    last_client_closed = serverClosed(&clients[CLIENTS_MAX - 1]);
}

static void reconnectAfterPortClose(void)
{
    uint8_t message[MESSAGE_SIZE];

    port->close_peer(port->context, first_peer_id);
    HubTransportEventsRecorder_Reset(&recorded);
    connectClient();
    TlsServerTransport_OnAcceptReady(&transport);
    second_peer_id = TlsServerTransport_SlotPeerId(&transport, FIRST_SLOT);
    pumpHandshake(&clients[1], FIRST_SLOT);
    encodeMessage(kMESSAGE_TYPE_LIST_REPLY, message);
    sent = port->send_control(port->context, first_peer_id, message, sizeof(message));
}

static bool serverClosed(const TlsTestClient *client)
{
    uint8_t probe;
    ssize_t received = recv(client->fd, &probe, sizeof(probe), MSG_DONTWAIT);

    return received == 0 || (received < 0 && errno != EAGAIN && errno != EWOULDBLOCK);
}

static void sendThreeFramesCorked(void)
{
    uint8_t message[MESSAGE_SIZE];
    uint32_t i;

    encodeMessage(kMESSAGE_TYPE_FRAME, message);
    TlsServerTransport_Cork(&transport);
    for(i=0; i<3; i++) {
        port->send_frame(port->context, first_peer_id, 0, message, sizeof(message));
    }
    received_while_corked = receiveNow();
    TlsServerTransport_Uncork(&transport);
    received_after_uncork = receiveNow();
}

static ssize_t receiveNow(void)
{
    uint8_t received[CHUNK_SIZE];

    return recv(clients[0].fd, received, sizeof(received), MSG_DONTWAIT);
}

static void encodeMessage(uint8_t type, uint8_t *message)
{
    MessageHeader header = { type, 0, PAYLOAD_SIZE };

    memset(message, 0, MESSAGE_SIZE);
    MessageHeader_Encode(&header, message, MESSAGE_SIZE);
}

static void keepLogsOffSockets(void)
{
    if (fcntl(STDERR_FILENO, F_GETFD) < 0) {
        open(NULL_DEVICE, O_WRONLY | O_CLOEXEC);
    }
}
