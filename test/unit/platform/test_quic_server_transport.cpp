#include <cest>

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>
#include <cstring>

extern "C" {
#include "platform/linux/clock/clock.h"
#include "platform/linux/quic/quic_client_transport.h"
#include "platform/linux/quic/quic_server_transport.h"
#include "platform/linux/shared/tls_identity.h"
#include "protocol/message_header.h"
#include "hub_transport_events_recorder.h"
}

#define STATE_DIRECTORY "/dev/shm/can_hub_test_quic_server_transport"
#define STATE_DIRECTORY_MODE 0755
#define NULL_DEVICE "/dev/null"
#define PIN_STORE_PATH STATE_DIRECTORY "/known_hubs"
#define LOOPBACK "127.0.0.1"
#define EPHEMERAL_PORT "0"
#define PORT_TEXT_SIZE 8
#define PIN_KEY_SIZE 32
#define PEER_ID_BASE 0x80000001
#define PAYLOAD_SIZE 8
#define MESSAGE_SIZE (MESSAGE_HEADER_SIZE + PAYLOAD_SIZE)
#define FRAME_CHANNEL 1
#define POLL_SLICE_MS 10
#define CONDITION_TIMEOUT_US 3000000
#define POLLED_FDS 4
#define LOG_PATH STATE_DIRECTORY "/log"
#define LOG_FILE_MODE 0644
#define LOG_LINE_SIZE 512
#define OVERFLOW_WARNING "the kernel is dropping QUIC packets"
#define FLOOD_PACKETS 20000
#define FLOOD_ROUNDS 3
#define BURST_FRAMES 10
#define ANSWER_PACKETS_MAX 3
#define PACKET_BUFFER_SIZE 2048
#define CLIENT_FRAMES_MAX 8
#define BEFORE_CLOSING 1
#define WHILE_CLOSING 2
#define WHILE_CLOSING_AGAIN 3

typedef struct {
    uint32_t connected;
    uint32_t disconnected;
    uint32_t controls;
    uint8_t last_control_type;
    uint32_t frames;
    uint8_t frame_payloads[CLIENT_FRAMES_MAX];
} ClientEvents;

static QuicServerTransport server;
static QuicClientTransport client;
static HubTransportPort *server_port;
static TransportPort *client_port;
static HubTransportEventsRecorder recorded;
static ClientEvents client_events;
static char hub_certificate[TLS_IDENTITY_PATH_MAX];
static char hub_key[TLS_IDENTITY_PATH_MAX];
static char client_certificate[TLS_IDENTITY_PATH_MAX];
static char client_key[TLS_IDENTITY_PATH_MAX];
static char client_fingerprint[TLS_IDENTITY_FINGERPRINT_HEX_SIZE];
static char server_port_text[PORT_TEXT_SIZE];
static char pin_key[PIN_KEY_SIZE];
static bool client_open;
static uint32_t first_peer_id;
static uint32_t second_peer_id;
static bool sent;
static uint32_t overflow_warnings;
static uint32_t answer_packets;
static bool channel_reliable;
static bool frame_fits;
static uint32_t expected_frames;

static void startServer(void);
static void stopAll(void);
static uint16_t listenPort(void);
static void keepLogsOffSockets(void);
static void startClient(void);
static void stopClient(void);
static void connectClient(void);
static bool pumpUntil(bool (*condition)(void));
static void serviceReadyFds(void);
static bool serverAnnounced(void);
static bool serverHeardControl(void);
static bool serverHeardFrame(void);
static bool clientHeardControl(void);
static bool serverLostPeer(void);
static bool clientLostHub(void);
static bool serverAnnouncedTwice(void);
static void clientSends(uint8_t type);
static void clientSendsFrame(void);
static void hubAnswersABurst(void);
static void drainBothSides(void);
static uint32_t takeClientPackets(void);
static void openReliableChannel(void);
static void closeChannelAndReopen(void);
static void hubSendsFrame(uint8_t payload);
static void clientTakesFrames(uint32_t frames);
static bool clientHeardFrames(void);
static bool answerFrame(void *context, uint32_t peer_id, const uint8_t *data, size_t size);
static void hubSendsListReply(void);
static void clientDisconnects(void);
static void hubClosesPeer(void);
static void reconnectAfterHubClose(void);
static void hubCrashesAndRestarts(void);
static void clientSendsUntilItLosesTheHub(void);
static void floodServerWhileLogging(uint32_t rounds);
static void sendFlood(void);
static void serverDrainsItsSocket(void);
static bool serverSocketReadable(void);
static uint32_t countLogLines(const char *text);
static void encodeMessage(uint8_t type, uint8_t *message);
static void onClientConnected(void *context);
static void onClientDisconnected(void *context, uint64_t now_us);
static void onClientControl(void *context, const uint8_t *data, size_t size, uint64_t now_us);
static void onClientFrame(void *context, const uint8_t *data, size_t size);

describe("QuicServerTransport", []() {
    beforeEach([]() {
        startServer();
    });

    afterEach([]() {
        stopAll();
    });

    it("announces a peer with its client fingerprint once the handshake completes", []() {
        connectClient();

        expect(recorded.connected).toBe((uint32_t)1);
        expect(recorded.last_transport).toBe((uint8_t)kPEER_TRANSPORT_QUIC);
        expect((const char *)recorded.last_fingerprint).toBe((const char *)client_fingerprint);
        expect((const char *)recorded.origin_hosts[0]).toBe(LOOPBACK);
    });

    it("hands the client's control message to the core", []() {
        connectClient();

        clientSends(kMESSAGE_TYPE_HELLO);

        expect(recorded.controls).toBe((uint32_t)1);
        expect(recorded.last_control_type).toBe((uint8_t)kMESSAGE_TYPE_HELLO);
    });

    it("hands a frame the client sends as a datagram to the core", []() {
        connectClient();

        clientSendsFrame();

        expect(recorded.frames).toBe((uint32_t)1);
    });

    it("answers a burst of packets together, not one by one", []() {
        connectClient();

        hubAnswersABurst();

        expect(recorded.frames).toBe((uint32_t)BURST_FRAMES);
        expect(answer_packets > 0).toBe(true);
        expect(answer_packets <= ANSWER_PACKETS_MAX).toBe(true);
    });

    it("answers the client on the control stream it opened", []() {
        connectClient();
        clientSends(kMESSAGE_TYPE_HELLO);

        hubSendsListReply();

        expect(sent).toBe(true);
        expect(client_events.controls).toBe((uint32_t)1);
        expect(client_events.last_control_type).toBe((uint8_t)kMESSAGE_TYPE_LIST_REPLY);
    });

    it("reports the peer gone when the client closes the connection", []() {
        connectClient();

        clientDisconnects();

        expect(recorded.disconnected).toBe((uint32_t)1);
        expect(recorded.disconnected_peer_id).toBe(first_peer_id);
    });

    it("closes a peer for the core without reporting it back and the client learns", []() {
        connectClient();

        hubClosesPeer();

        expect(recorded.disconnected).toBe((uint32_t)0);
        expect(client_events.disconnected).toBe((uint32_t)1);
    });

    it("gives a reconnecting client a fresh peer id and drops sends to the old one", []() {
        connectClient();

        reconnectAfterHubClose();

        expect(recorded.connected).toBe((uint32_t)2);
        expect(second_peer_id != first_peer_id).toBe(true);
        expect(sent).toBe(false);
    });

    it("tells a client at once that a crash lost its connection", []() {
        connectClient();

        hubCrashesAndRestarts();
        clientSendsUntilItLosesTheHub();

        expect(client_events.disconnected).toBe((uint32_t)1);
    });

    it("keeps what is sent on a channel reopened while its previous stream closes", []() {
        connectClient();
        openReliableChannel();

        hubSendsFrame(BEFORE_CLOSING);
        closeChannelAndReopen();
        channel_reliable = server_port->channel_reliable(server_port->context, first_peer_id, FRAME_CHANNEL);
        frame_fits = server_port->frame_fits(server_port->context, first_peer_id, FRAME_CHANNEL, MESSAGE_SIZE);
        hubSendsFrame(WHILE_CLOSING);
        clientTakesFrames(2);

        expect(channel_reliable).toBe(true);
        expect(frame_fits).toBe(true);
        expect(sent).toBe(true);
        expect(client_events.frames).toBe((uint32_t)2);
        expect(client_events.frame_payloads[0]).toBe((uint8_t)BEFORE_CLOSING);
        expect(client_events.frame_payloads[1]).toBe((uint8_t)WHILE_CLOSING);
    });

    it("keeps the order when a channel closes and reopens again before its previous stream closes", []() {
        connectClient();
        openReliableChannel();

        hubSendsFrame(BEFORE_CLOSING);
        closeChannelAndReopen();
        hubSendsFrame(WHILE_CLOSING);
        closeChannelAndReopen();
        hubSendsFrame(WHILE_CLOSING_AGAIN);
        clientTakesFrames(3);

        expect(client_events.frames).toBe((uint32_t)3);
        expect(client_events.frame_payloads[1]).toBe((uint8_t)WHILE_CLOSING);
        expect(client_events.frame_payloads[2]).toBe((uint8_t)WHILE_CLOSING_AGAIN);
    });

    it("sends what a reopening channel holds even if it closes before its stream opens", []() {
        connectClient();
        openReliableChannel();

        closeChannelAndReopen();
        hubSendsFrame(WHILE_CLOSING);
        server_port->set_channel_mode(server_port->context, first_peer_id, FRAME_CHANNEL, false);
        clientTakesFrames(1);

        expect(client_events.frames).toBe((uint32_t)1);
        expect(client_events.frame_payloads[0]).toBe((uint8_t)WHILE_CLOSING);
    });

    it("counts the packets the kernel dropped and warns only the first time", []() {
        floodServerWhileLogging(FLOOD_ROUNDS);

        expect(QuicServerTransport_ReceiveOverflows(&server) > 0).toBe(true);
        expect(overflow_warnings).toBe((uint32_t)1);
    });
});

static void startServer(void)
{
    HubTransportEvents events;

    keepLogsOffSockets();
    mkdir(STATE_DIRECTORY, STATE_DIRECTORY_MODE);
    TlsIdentity_LoadOrCreate(STATE_DIRECTORY, "hub", hub_certificate, hub_key);
    TlsIdentity_LoadOrCreate(STATE_DIRECTORY, "client", client_certificate, client_key);
    TlsIdentity_FingerprintOfFile(client_certificate, client_fingerprint);
    std::remove(PIN_STORE_PATH);

    HubTransportEventsRecorder_Reset(&recorded);
    memset(&client_events, 0, sizeof(client_events));
    events = HubTransportEventsRecorder_Events(&recorded);
    QuicServerTransport_Init(&server, LOOPBACK, EPHEMERAL_PORT, hub_certificate, hub_key, PEER_ID_BASE, &events);
    server_port = QuicServerTransport_Port(&server);

    snprintf(server_port_text, sizeof(server_port_text), "%u", listenPort());
    snprintf(pin_key, sizeof(pin_key), "%s:%s", LOOPBACK, server_port_text);
    client_open = false;
}

static void stopAll(void)
{
    stopClient();
    QuicServerTransport_CloseAll(&server);
    close(QuicServerTransport_UdpFd(&server));
    close(QuicServerTransport_TimerFd(&server));
    QuicServerSecurity_Free(&server.security);
}

static uint16_t listenPort(void)
{
    struct sockaddr_storage address;
    socklen_t size = sizeof(address);

    getsockname(QuicServerTransport_UdpFd(&server), (struct sockaddr *)&address, &size);
    if (address.ss_family == AF_INET6) {
        return ntohs(((struct sockaddr_in6 *)&address)->sin6_port);
    }
    return ntohs(((struct sockaddr_in *)&address)->sin_port);
}

static void keepLogsOffSockets(void)
{
    if (fcntl(STDERR_FILENO, F_GETFD) < 0) {
        open(NULL_DEVICE, O_WRONLY | O_CLOEXEC);
    }
}

static void startClient(void)
{
    TransportEvents events;
    QuicClientSecurityConfig config;

    memset(&config, 0, sizeof(config));
    config.certificate_path = client_certificate;
    config.key_path = client_key;
    config.pin_store_path = PIN_STORE_PATH;
    config.pin_key = pin_key;
    config.pin_policy = kPIN_POLICY_ANY_HUB;
    events.context = &client_events;
    events.on_connected = onClientConnected;
    events.on_disconnected = onClientDisconnected;
    events.on_control = onClientControl;
    events.on_frame = onClientFrame;
    QuicClientTransport_Init(&client, LOOPBACK, server_port_text, &events, &config);
    client_port = QuicClientTransport_Port(&client);
    client_open = true;
}

static void stopClient(void)
{
    if (!client_open) {
        return;
    }
    client_port->disconnect(client_port->context);
    QuicClientTransport_Close(&client);
    client_open = false;
}

static void connectClient(void)
{
    startClient();
    client_port->connect(client_port->context);
    pumpUntil(serverAnnounced);
    first_peer_id = recorded.last_peer_id;
}

static bool pumpUntil(bool (*condition)(void))
{
    uint64_t deadline_us = Clock_MonotonicUs() + CONDITION_TIMEOUT_US;

    while (Clock_MonotonicUs() < deadline_us) {
        if (condition()) {
            return true;
        }
        serviceReadyFds();
    }

    return condition();
}

static void serviceReadyFds(void)
{
    struct pollfd fds[POLLED_FDS];
    uint32_t count = 0;

    fds[count++] = { QuicServerTransport_UdpFd(&server), POLLIN, 0 };
    fds[count++] = { QuicServerTransport_TimerFd(&server), POLLIN, 0 };
    if (client_open) {
        fds[count++] = { QuicClientTransport_UdpFd(&client), POLLIN, 0 };
        fds[count++] = { QuicClientTransport_TimerFd(&client), POLLIN, 0 };
    }
    if (poll(fds, count, POLL_SLICE_MS) <= 0) {
        return;
    }
    if (fds[0].revents != 0) {
        QuicServerTransport_OnUdpReadable(&server);
    }
    if (fds[1].revents != 0) {
        QuicServerTransport_OnTimer(&server);
    }
    if (client_open && fds[2].revents != 0) {
        QuicClientTransport_OnUdpReadable(&client);
    }
    if (client_open && fds[3].revents != 0) {
        QuicClientTransport_OnTimer(&client);
    }
}

static bool serverAnnounced(void)
{
    return recorded.connected > 0 && client_events.connected > 0;
}

static bool serverHeardControl(void)
{
    return recorded.controls > 0;
}

static bool serverHeardFrame(void)
{
    return recorded.frames > 0;
}

static bool clientHeardControl(void)
{
    return client_events.controls > 0;
}

static bool serverLostPeer(void)
{
    return recorded.disconnected > 0;
}

static bool clientLostHub(void)
{
    return client_events.disconnected > 0;
}

static bool serverAnnouncedTwice(void)
{
    return recorded.connected > 1 && client_events.connected > 0;
}

static void clientSends(uint8_t type)
{
    uint8_t message[MESSAGE_SIZE];

    encodeMessage(type, message);
    client_port->send_control(client_port->context, message, sizeof(message));
    pumpUntil(serverHeardControl);
}

static void clientSendsFrame(void)
{
    uint8_t message[MESSAGE_SIZE];

    encodeMessage(kMESSAGE_TYPE_FRAME, message);
    client_port->send_frame(client_port->context, FRAME_CHANNEL, message, sizeof(message));
    pumpUntil(serverHeardFrame);
}

static void hubAnswersABurst(void)
{
    uint8_t message[MESSAGE_SIZE];
    uint32_t i;

    drainBothSides();
    server.events.on_peer_frame = answerFrame;
    encodeMessage(kMESSAGE_TYPE_FRAME, message);
    for(i=0; i<BURST_FRAMES; i++) {
        client_port->send_frame(client_port->context, FRAME_CHANNEL, message, sizeof(message));
    }
    QuicServerTransport_OnUdpReadable(&server);
    answer_packets = takeClientPackets();
}

static void drainBothSides(void)
{
    struct pollfd sockets[] = {
        { QuicServerTransport_UdpFd(&server), POLLIN, 0 },
        { QuicClientTransport_UdpFd(&client), POLLIN, 0 },
    };

    while (poll(sockets, 2, POLL_SLICE_MS) > 0) {
        serviceReadyFds();
    }
}

static uint32_t takeClientPackets(void)
{
    uint8_t packet[PACKET_BUFFER_SIZE];
    uint32_t packets = 0;

    while (recv(QuicClientTransport_UdpFd(&client), packet, sizeof(packet), MSG_DONTWAIT) > 0) {
        packets++;
    }

    return packets;
}

static void openReliableChannel(void)
{
    server_port->set_channel_mode(server_port->context, first_peer_id, FRAME_CHANNEL, true);
}

static void closeChannelAndReopen(void)
{
    server_port->set_channel_mode(server_port->context, first_peer_id, FRAME_CHANNEL, false);
    openReliableChannel();
}

static void hubSendsFrame(uint8_t payload)
{
    uint8_t message[MESSAGE_SIZE];

    encodeMessage(kMESSAGE_TYPE_FRAME, message);
    message[MESSAGE_HEADER_SIZE] = payload;
    sent = server_port->send_frame(server_port->context, first_peer_id, FRAME_CHANNEL, message, sizeof(message));
}

static void clientTakesFrames(uint32_t frames)
{
    expected_frames = frames;
    pumpUntil(clientHeardFrames);
}

static bool clientHeardFrames(void)
{
    return client_events.frames >= expected_frames;
}

static bool answerFrame(void *context, uint32_t peer_id, const uint8_t *data, size_t size)
{
    (void)context;
    recorded.frames++;
    return server_port->send_frame(server_port->context, peer_id, FRAME_CHANNEL, data, size);
}

static void hubSendsListReply(void)
{
    uint8_t message[MESSAGE_SIZE];

    encodeMessage(kMESSAGE_TYPE_LIST_REPLY, message);
    sent = server_port->send_control(server_port->context, first_peer_id, message, sizeof(message));
    pumpUntil(clientHeardControl);
}

static void clientDisconnects(void)
{
    client_port->disconnect(client_port->context);
    pumpUntil(serverLostPeer);
}

static void hubClosesPeer(void)
{
    server_port->close_peer(server_port->context, first_peer_id);
    pumpUntil(clientLostHub);
}

static void reconnectAfterHubClose(void)
{
    uint8_t message[MESSAGE_SIZE];

    hubClosesPeer();
    stopClient();
    memset(&client_events, 0, sizeof(client_events));
    startClient();
    client_port->connect(client_port->context);
    pumpUntil(serverAnnouncedTwice);
    second_peer_id = recorded.last_peer_id;
    encodeMessage(kMESSAGE_TYPE_LIST_REPLY, message);
    sent = server_port->send_control(server_port->context, first_peer_id, message, sizeof(message));
}

static void hubCrashesAndRestarts(void)
{
    HubTransportEvents events = HubTransportEventsRecorder_Events(&recorded);
    uint16_t i;

    close(QuicServerTransport_UdpFd(&server));
    close(QuicServerTransport_TimerFd(&server));
    for(i=0; i<server.open_count; i++) {
        QuicServerSecurity_FreeSession(&server.peers[server.open_slots[i]].session);
        QuicConnection_Close(&server.peers[server.open_slots[i]].connection);
    }
    QuicServerSecurity_Free(&server.security);
    QuicServerTransport_Init(&server, LOOPBACK, server_port_text, hub_certificate, hub_key, PEER_ID_BASE, &events);
    server_port = QuicServerTransport_Port(&server);
}

static void clientSendsUntilItLosesTheHub(void)
{
    uint8_t message[MESSAGE_SIZE];

    encodeMessage(kMESSAGE_TYPE_FRAME, message);
    client_port->send_frame(client_port->context, FRAME_CHANNEL, message, sizeof(message));
    pumpUntil(clientLostHub);
}

static void floodServerWhileLogging(uint32_t rounds)
{
    int32_t original_stderr = dup(STDERR_FILENO);
    int32_t log_fd = open(LOG_PATH, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, LOG_FILE_MODE);
    uint32_t i;

    dup2(log_fd, STDERR_FILENO);
    for(i=0; i<rounds; i++) {
        sendFlood();
        serverDrainsItsSocket();
    }
    dup2(original_stderr, STDERR_FILENO);
    close(original_stderr);
    close(log_fd);

    overflow_warnings = countLogLines(OVERFLOW_WARNING);
}

static void sendFlood(void)
{
    int32_t sender = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in address;
    uint8_t junk = 0;
    uint32_t i;

    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_port = htons(listenPort());
    inet_pton(AF_INET, LOOPBACK, &address.sin_addr);
    for(i=0; i<FLOOD_PACKETS; i++) {
        sendto(sender, &junk, sizeof(junk), 0, (struct sockaddr *)&address, sizeof(address));
    }
    close(sender);
}

static void serverDrainsItsSocket(void)
{
    while (serverSocketReadable()) {
        QuicServerTransport_OnUdpReadable(&server);
    }
}

static bool serverSocketReadable(void)
{
    struct pollfd socket = { QuicServerTransport_UdpFd(&server), POLLIN, 0 };

    return poll(&socket, 1, 0) > 0;
}

static uint32_t countLogLines(const char *text)
{
    FILE *log = fopen(LOG_PATH, "r");
    char line[LOG_LINE_SIZE];
    uint32_t count = 0;

    while (fgets(line, sizeof(line), log) != NULL) {
        if (strstr(line, text) != NULL) {
            count++;
        }
    }
    fclose(log);

    return count;
}

static void encodeMessage(uint8_t type, uint8_t *message)
{
    MessageHeader header = { type, 0, PAYLOAD_SIZE };

    memset(message, 0, MESSAGE_SIZE);
    MessageHeader_Encode(&header, message, MESSAGE_SIZE);
}

static void onClientConnected(void *context)
{
    ClientEvents *events = (ClientEvents *)context;

    events->connected++;
}

static void onClientDisconnected(void *context, uint64_t now_us)
{
    ClientEvents *events = (ClientEvents *)context;

    (void)now_us;
    events->disconnected++;
}

static void onClientControl(void *context, const uint8_t *data, size_t size, uint64_t now_us)
{
    ClientEvents *events = (ClientEvents *)context;

    (void)size;
    (void)now_us;
    events->controls++;
    events->last_control_type = data[0];
}

static void onClientFrame(void *context, const uint8_t *data, size_t size)
{
    ClientEvents *events = (ClientEvents *)context;

    (void)size;
    if (events->frames < CLIENT_FRAMES_MAX) {
        events->frame_payloads[events->frames] = data[MESSAGE_HEADER_SIZE];
    }
    events->frames++;
}
