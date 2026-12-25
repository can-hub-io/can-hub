#include <assert.h>
#include <inttypes.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <sys/epoll.h>
#include <sys/signalfd.h>
#include <sys/stat.h>

#include "hub/hub_app.h"
#include "platform/linux/clock/clock.h"
#include "platform/linux/quic/quic_server_transport.h"
#include "platform/linux/shared/connect_url.h"
#include "platform/linux/shared/descriptor_limit.h"
#include "platform/linux/shared/epoll_registry.h"
#include "platform/linux/shared/cli_meta.h"
#include "platform/linux/shared/hub_defaults.h"
#include "platform/linux/shared/listen_endpoint.h"
#include "platform/linux/shared/log.h"
#include "platform/linux/shared/tls_identity.h"
#include "platform/linux/sqlite/identity_database.h"
#include "platform/linux/tcp/tcp_server_transport.h"
#include "platform/linux/tls/tls_server_transport.h"
#include "version.h"

#define MAX_EPOLL_EVENTS 32
#define POLL_PERIOD_MS 100
#define DEFAULT_UNIX_SOCKET_DIRECTORY_MODE 0755
#define DEFAULT_UNIX_SOCKET_MODE 0660
#define IDENTITY_NAME "hub"
#define DATABASE_FILE "hub.db"
#define KNOWN_AGENTS_FILE "known_agents"
#define STATE_FILE_PATH_MAX (TLS_IDENTITY_PATH_MAX + 32)
#define TCP_PEER_ID_BASE 0x00000001
#define UNIX_PEER_ID_BASE 0x40000001
#define QUIC_PEER_ID_BASE 0x80000001
#define TLS_PEER_ID_BASE 0xC0000001
#define UNIX_SLOT_OFFSET TCP_SERVER_PEERS_MAX
#define TLS_SLOT_OFFSET (2 * TCP_SERVER_PEERS_MAX)
#define STREAM_SLOTS_MAX (TLS_SLOT_OFFSET + TLS_SERVER_PEERS_MAX)
#define DESCRIPTOR_HEADROOM 64
#define DESCRIPTORS_NEEDED (STREAM_SLOTS_MAX + DESCRIPTOR_HEADROOM)

static_assert(STREAM_SLOTS_MAX <= EPOLL_REGISTRY_SLOTS_MAX, "stream slots exceed the epoll registry");

typedef struct {
    bool requested;
    char bind_address[CONNECT_URL_HOST_MAX];
    char port_text[CONNECT_URL_PORT_TEXT_MAX];
} ListenAddress;

typedef enum thub_event_tag_e {
    kHUB_EVENT_TAG_TCP_LISTENER = STREAM_SLOTS_MAX,
    kHUB_EVENT_TAG_UNIX_LISTENER,
    kHUB_EVENT_TAG_QUIC_UDP,
    kHUB_EVENT_TAG_QUIC_TIMER,
    kHUB_EVENT_TAG_TLS_LISTENER,
    kHUB_EVENT_TAG_SIGNAL,
    kHUB_EVENT_TAG_MAX,
} THUB_EVENT_TAG;

static HubApp app;
static TcpServerTransport tcp_transport;
static TcpServerTransport unix_transport;
static QuicServerTransport quic_transport;
static TlsServerTransport tls_transport;
static ListenAddress tcp_listen;
static ListenAddress quic_listen;
static ListenAddress tls_listen;
static bool require_known_peers;
static HubTransportPort mux_port;
static bool tcp_enabled;
static bool unix_enabled;
static bool quic_enabled;
static bool tls_enabled;
static EpollRegistry poll_registry;
static int32_t signal_fd = -1;
static bool should_shutdown;
static char state_directory[TLS_IDENTITY_PATH_MAX];
static char identity_certificate_path[TLS_IDENTITY_PATH_MAX];
static char identity_key_path[TLS_IDENTITY_PATH_MAX];
static IdentityDatabase identity_database;
static bool database_open;

static void printUsage(FILE *stream, const char *program);
static bool parseArguments(int argc, char **argv);
static bool resolveStateDirectory(const char *state_directory_override);
static bool loadIdentity(void);
static IdentityStorePort *identityStore(void);
static AuthorizationPort *authorizationStore(void);
static BridgeStorePort *bridgeStore(void);
static void importLegacyPinFile(void);
static void applyDefaultListen(ListenAddress *listen_address, const char *bind_address, const char *port_text);
static bool startListeners(const char *unix_path, const char *certificate, const char *key, bool explicit_listen);
static void warnIfPlainTcpExposed(void);
static void raiseDescriptorLimit(void);
static bool muxSendControl(void *context, uint32_t peer_id, const uint8_t *data, size_t size);
static bool muxSendFrame(void *context, uint32_t peer_id, uint8_t channel, const uint8_t *data, size_t size);
static bool muxFrameFits(void *context, uint32_t peer_id, uint8_t channel, size_t size);
static bool muxChannelReliable(void *context, uint32_t peer_id, uint8_t channel);
static bool muxSetChannelMode(void *context, uint32_t peer_id, uint8_t channel, bool reliable);
static void muxClosePeer(void *context, uint32_t peer_id);
static uint32_t muxReceiveOverflows(void *context);
static HubTransportPort *portForPeer(uint32_t peer_id);
static bool setupSignalFd(void);
static bool registerStaticPollFds(void);
static void syncStreamSlotRegistrations(TcpServerTransport *transport, uint16_t slot_offset);
static void syncTlsSlotRegistrations(void);
static void dispatchEvent(const struct epoll_event *event);
static void corkTransports(void);
static void uncorkTransports(void);
static void retryStalledStreams(void);
static void dispatchStreamSlotEvent(const struct epoll_event *event);
static bool wantsIdentity(int argc, char **argv);
static int32_t showIdentity(int argc, char **argv);

int main(int argc, char **argv)
{
    struct epoll_event events[MAX_EPOLL_EVENTS];
    int32_t event_count;
    int32_t i;

    signal(SIGPIPE, SIG_IGN);

    if (CliMeta_HandleVersionAndHelp(argc, argv, "can-hub", printUsage)) {
        return 0;
    }

    Log_InitFromArgs("can-hub", argc, argv);

    if (wantsIdentity(argc, argv)) {
        return showIdentity(argc, argv);
    }

    if (!parseArguments(argc, argv)) {
        printUsage(stderr, argv[0]);
        return 1;
    }
    raiseDescriptorLimit();

    if (!setupSignalFd() || !EpollRegistry_Open(&poll_registry) || !registerStaticPollFds()) {
        return 1;
    }

    LOG_INFO(
        "%s ready (tls:%s quic:%s tcp:%s unix:%s)%s",
        Version_String(),
        tls_enabled ? "on" : "off",
        quic_enabled ? "on" : "off",
        tcp_enabled ? "on" : "off",
        unix_enabled ? "on" : "off",
        require_known_peers ? " [locked: known peers only]" : ""
    );
    warnIfPlainTcpExposed();

    while (!should_shutdown) {
        if (tcp_enabled) {
            syncStreamSlotRegistrations(&tcp_transport, 0);
        }
        if (unix_enabled) {
            syncStreamSlotRegistrations(&unix_transport, UNIX_SLOT_OFFSET);
        }
        if (tls_enabled) {
            syncTlsSlotRegistrations();
        }
        event_count = EpollRegistry_Wait(&poll_registry, events, MAX_EPOLL_EVENTS, HubApp_NextTimeoutMs(&app, POLL_PERIOD_MS));

        for(i=0; i<event_count; i++) {
            corkTransports();
            dispatchEvent(&events[i]);
            uncorkTransports();
        }

        corkTransports();
        HubApp_Tick(&app, Clock_MonotonicUs());
        retryStalledStreams();
        uncorkTransports();
        if (tls_enabled) {
            TlsServerTransport_Tick(&tls_transport, Clock_MonotonicUs());
        }
    }

    if (quic_enabled) {
        QuicServerTransport_CloseAll(&quic_transport);
    }
    LOG_INFO("shutting down");

    return 0;
}

/* ---------- private ---------- */

static void printUsage(FILE *stream, const char *program)
{
    fprintf(
        stream,
        "usage: %s [--listen tls://[<bind-ip>:]<port>] [--listen quic://[<bind-ip>:]<port>]\n"
        "       [--listen tcp://[<bind-ip>:]<port>] [--listen unix://<path>]\n"
        "       [--cert <pem> --key <pem>] [--state-dir <path>] [--require-known-peers]"
        " [--log-level error|warn|info|debug]\n"
        "       defaults: tls://0.0.0.0:" HUB_DEFAULT_PORT_TEXT ", quic://0.0.0.0:" HUB_DEFAULT_PORT_TEXT
        ", tcp://127.0.0.1:" HUB_DEFAULT_PLAIN_TCP_PORT_TEXT ", unix://" HUB_DEFAULT_UNIX_SOCKET_PATH "\n"
        "       bind-ip defaults to 0.0.0.0 (tcp: 127.0.0.1); explicit --listen replaces the network\n"
        "       defaults; --require-known-peers rejects agents whose fingerprint is not pinned"
        " and clients no ACL names; TLS identity auto-generated\n"
        "       %s --show-identity [--cert <pem>] [--state-dir <path>]   print this hub's TLS fingerprint,"
        " what agents and clients pass as --hub-fingerprint\n",
        program,
        program
    );
}

static bool parseArguments(int argc, char **argv)
{
    const char *unix_path = NULL;
    const char *certificate = NULL;
    const char *key = NULL;
    const char *state_directory_override = NULL;
    const char *remainder;
    ListenAddress *listen_address;
    bool explicit_listen = false;
    bool explicit_quic = false;
    bool explicit_tls = false;
    uint8_t scheme;
    int32_t i;

    for(i=1; i<argc; i++) {
        if (strcmp(argv[i], "--listen") == 0 && i + 1 < argc) {
            if (!ConnectUrl_ParseScheme(argv[++i], &scheme, &remainder)) {
                return false;
            }
            if (scheme == kCONNECT_SCHEME_UNIX) {
                unix_path = remainder;
                continue;
            }

            listen_address = &tcp_listen;
            if (scheme == kCONNECT_SCHEME_QUIC) {
                listen_address = &quic_listen;
                explicit_quic = true;
            } else if (scheme == kCONNECT_SCHEME_TLS) {
                listen_address = &tls_listen;
                explicit_tls = true;
            }
            if (!ConnectUrl_SplitListenAddress(remainder, listen_address->bind_address, listen_address->port_text)) {
                return false;
            }
            listen_address->requested = true;
            explicit_listen = true;
        } else if (strcmp(argv[i], "--cert") == 0 && i + 1 < argc) {
            certificate = argv[++i];
        } else if (strcmp(argv[i], "--key") == 0 && i + 1 < argc) {
            key = argv[++i];
        } else if (strcmp(argv[i], "--state-dir") == 0 && i + 1 < argc) {
            state_directory_override = argv[++i];
        } else if (strcmp(argv[i], "--require-known-peers") == 0) {
            require_known_peers = true;
        } else if (CliMeta_IsLogLevelOption(argc, argv, i)) {
            i++;
        } else {
            return false;
        }
    }

    if (!explicit_listen) {
        applyDefaultListen(&tcp_listen, HUB_LOCAL_ADDRESS, HUB_DEFAULT_PLAIN_TCP_PORT_TEXT);
        applyDefaultListen(&quic_listen, HUB_LISTEN_ANY_ADDRESS, HUB_DEFAULT_PORT_TEXT);
        applyDefaultListen(&tls_listen, HUB_LISTEN_ANY_ADDRESS, HUB_DEFAULT_PORT_TEXT);
    }

    resolveStateDirectory(state_directory_override);

    if ((quic_listen.requested || tls_listen.requested) && (certificate == NULL || key == NULL)) {
        if (state_directory[0] != '\0' && loadIdentity()) {
            certificate = identity_certificate_path;
            key = identity_key_path;
        } else {
            LOG_WARN("TLS listeners disabled: could not load or create TLS identity");
            if (explicit_quic || explicit_tls) {
                return false;
            }
            quic_listen.requested = false;
            tls_listen.requested = false;
        }
    }

    return startListeners(unix_path, certificate, key, explicit_listen);
}

static void applyDefaultListen(ListenAddress *listen_address, const char *bind_address, const char *port_text)
{
    listen_address->requested = true;
    snprintf(listen_address->bind_address, sizeof(listen_address->bind_address), "%s", bind_address);
    snprintf(listen_address->port_text, sizeof(listen_address->port_text), "%s", port_text);
}

static bool resolveStateDirectory(const char *state_directory_override)
{
    if (TlsIdentity_ResolveStateDirectory(state_directory_override, state_directory)) {
        return true;
    }

    state_directory[0] = '\0';
    LOG_WARN("agent pinning and client ACLs disabled: could not resolve state directory");
    return false;
}

static bool loadIdentity(void)
{
    return TlsIdentity_LoadOrCreate(state_directory, IDENTITY_NAME, identity_certificate_path, identity_key_path);
}

static bool startListeners(const char *unix_path, const char *certificate, const char *key, bool explicit_listen)
{
    HubTransportEvents transport_events = HubApp_Events(&app);
    IdentityStorePort *identity_store;
    bool explicit_unix = unix_path != NULL;

    if (!explicit_unix) {
        unix_path = HUB_DEFAULT_UNIX_SOCKET_PATH;
        mkdir(HUB_DEFAULT_UNIX_SOCKET_DIRECTORY, DEFAULT_UNIX_SOCKET_DIRECTORY_MODE);
    }
    if (TcpServerTransport_UnixSocketAnswers(unix_path)) {
        LOG_ERROR("another hub is already running on %s", unix_path);
        return false;
    }

    mux_port.context = NULL;
    mux_port.send_control = muxSendControl;
    mux_port.send_frame = muxSendFrame;
    mux_port.frame_fits = muxFrameFits;
    mux_port.set_channel_mode = muxSetChannelMode;
    mux_port.channel_reliable = muxChannelReliable;
    mux_port.close_peer = muxClosePeer;
    mux_port.receive_overflows = muxReceiveOverflows;

    if (tcp_listen.requested) {
        bool tcp_started = TcpServerTransport_Init(
            &tcp_transport,
            tcp_listen.bind_address,
            tcp_listen.port_text,
            TCP_PEER_ID_BASE,
            &transport_events
        );
        if (tcp_started) {
            tcp_enabled = true;
        } else {
            LOG_ERROR("could not open TCP listener on %s:%s", tcp_listen.bind_address, tcp_listen.port_text);
            if (explicit_listen) {
                return false;
            }
        }
    }
    if (quic_listen.requested) {
        bool quic_started = QuicServerTransport_Init(
            &quic_transport,
            quic_listen.bind_address,
            quic_listen.port_text,
            certificate,
            key,
            QUIC_PEER_ID_BASE,
            &transport_events
        );
        if (quic_started) {
            quic_enabled = true;
        } else {
            LOG_ERROR("could not open QUIC listener on %s:%s", quic_listen.bind_address, quic_listen.port_text);
            if (explicit_listen) {
                return false;
            }
        }
    }
    if (tls_listen.requested) {
        bool tls_started = TlsServerTransport_Init(
            &tls_transport,
            tls_listen.bind_address,
            tls_listen.port_text,
            certificate,
            key,
            TLS_PEER_ID_BASE,
            &transport_events
        );
        if (tls_started) {
            tls_enabled = true;
        } else {
            LOG_ERROR("could not open TLS listener on %s:%s", tls_listen.bind_address, tls_listen.port_text);
            if (explicit_listen) {
                return false;
            }
        }
    }

    if (TcpServerTransport_InitUnix(&unix_transport, unix_path, DEFAULT_UNIX_SOCKET_MODE, UNIX_PEER_ID_BASE, &transport_events)) {
        unix_enabled = true;
    } else {
        LOG_ERROR("could not open unix socket listener on %s", unix_path);
        if (explicit_unix) {
            return false;
        }
    }

    if (!tcp_enabled && !quic_enabled && !tls_enabled && !unix_enabled) {
        return false;
    }

    identity_store = identityStore();
    HubApp_Init(&app, &mux_port, identity_store, authorizationStore(), bridgeStore(), require_known_peers);

    return true;
}

static IdentityStorePort *identityStore(void)
{
    char database_path[STATE_FILE_PATH_MAX];

    if (state_directory[0] == '\0') {
        return NULL;
    }

    snprintf(database_path, sizeof(database_path), "%s/%s", state_directory, DATABASE_FILE);
    if (!IdentityDatabase_Open(&identity_database, database_path)) {
        LOG_WARN("agent identity pinning disabled: could not open %s", database_path);
        return NULL;
    }
    database_open = true;

    importLegacyPinFile();

    return IdentityDatabase_Port(&identity_database);
}

static AuthorizationPort *authorizationStore(void)
{
    return database_open ? IdentityDatabase_AuthorizationPort(&identity_database) : NULL;
}

static BridgeStorePort *bridgeStore(void)
{
    return database_open ? IdentityDatabase_BridgePort(&identity_database) : NULL;
}

static void importLegacyPinFile(void)
{
    char pin_file_path[STATE_FILE_PATH_MAX];
    char imported_path[STATE_FILE_PATH_MAX];

    snprintf(pin_file_path, sizeof(pin_file_path), "%s/%s", state_directory, KNOWN_AGENTS_FILE);
    if (access(pin_file_path, R_OK) != 0) {
        return;
    }

    if (!IdentityDatabase_ImportPinFile(&identity_database, pin_file_path)) {
        LOG_ERROR("could not import %s into the identity database", pin_file_path);
        return;
    }

    snprintf(imported_path, sizeof(imported_path), "%s/%s.imported", state_directory, KNOWN_AGENTS_FILE);
    rename(pin_file_path, imported_path);
    LOG_INFO("imported %s into the identity database", pin_file_path);
}

static void raiseDescriptorLimit(void)
{
    uint64_t granted;

    if (DescriptorLimit_Raise(DESCRIPTORS_NEEDED, &granted)) {
        return;
    }
    LOG_WARN(
        "file descriptor limit %" PRIu64 " is below the %" PRIu64 " the peer tables need: raise LimitNOFILE or ulimit -n",
        granted,
        (uint64_t)DESCRIPTORS_NEEDED
    );
}

static void warnIfPlainTcpExposed(void)
{
    if (!tcp_enabled || ListenEndpoint_IsLoopback(tcp_listen.bind_address)) {
        return;
    }

    LOG_WARN(
        "plain tcp on %s carries no identity: any peer that reaches it reads, writes"
        " and configures every interface, with no pin, allowlist or ACL check;"
        " bind it to a trusted interface or disable it",
        tcp_listen.bind_address
    );
}

static bool muxSendControl(void *context, uint32_t peer_id, const uint8_t *data, size_t size)
{
    HubTransportPort *destination = portForPeer(peer_id);

    (void)context;

    return destination->send_control(destination->context, peer_id, data, size);
}

static bool muxSendFrame(void *context, uint32_t peer_id, uint8_t channel, const uint8_t *data, size_t size)
{
    HubTransportPort *destination = portForPeer(peer_id);

    (void)context;

    return destination->send_frame(destination->context, peer_id, channel, data, size);
}

static bool muxFrameFits(void *context, uint32_t peer_id, uint8_t channel, size_t size)
{
    HubTransportPort *destination = portForPeer(peer_id);

    (void)context;

    return destination->frame_fits(destination->context, peer_id, channel, size);
}

static bool muxSetChannelMode(void *context, uint32_t peer_id, uint8_t channel, bool reliable)
{
    HubTransportPort *destination = portForPeer(peer_id);

    (void)context;

    return destination->set_channel_mode(destination->context, peer_id, channel, reliable);
}

static bool muxChannelReliable(void *context, uint32_t peer_id, uint8_t channel)
{
    HubTransportPort *destination = portForPeer(peer_id);

    (void)context;

    return destination->channel_reliable(destination->context, peer_id, channel);
}

static void muxClosePeer(void *context, uint32_t peer_id)
{
    HubTransportPort *destination = portForPeer(peer_id);

    (void)context;

    destination->close_peer(destination->context, peer_id);
}

static uint32_t muxReceiveOverflows(void *context)
{
    (void)context;

    if (!quic_enabled) {
        return 0;
    }

    return QuicServerTransport_ReceiveOverflows(&quic_transport);
}

static HubTransportPort *portForPeer(uint32_t peer_id)
{
    if (peer_id >= TLS_PEER_ID_BASE) {
        return TlsServerTransport_Port(&tls_transport);
    }
    if (peer_id >= QUIC_PEER_ID_BASE) {
        return QuicServerTransport_Port(&quic_transport);
    }
    if (peer_id >= UNIX_PEER_ID_BASE) {
        return TcpServerTransport_Port(&unix_transport);
    }

    return TcpServerTransport_Port(&tcp_transport);
}

static bool setupSignalFd(void)
{
    sigset_t mask;

    sigemptyset(&mask);
    sigaddset(&mask, SIGINT);
    sigaddset(&mask, SIGTERM);
    if (sigprocmask(SIG_BLOCK, &mask, NULL) != 0) {
        return false;
    }

    signal_fd = signalfd(-1, &mask, SFD_NONBLOCK | SFD_CLOEXEC);

    return signal_fd >= 0;
}

static bool registerStaticPollFds(void)
{
    if (!EpollRegistry_AddStatic(&poll_registry, signal_fd, kHUB_EVENT_TAG_SIGNAL)) {
        return false;
    }
    if (tcp_enabled) {
        int32_t listen_fd = TcpServerTransport_ListenFd(&tcp_transport);
        if (!EpollRegistry_AddStatic(&poll_registry, listen_fd, kHUB_EVENT_TAG_TCP_LISTENER)) {
            return false;
        }
    }
    if (unix_enabled) {
        int32_t listen_fd = TcpServerTransport_ListenFd(&unix_transport);
        if (!EpollRegistry_AddStatic(&poll_registry, listen_fd, kHUB_EVENT_TAG_UNIX_LISTENER)) {
            return false;
        }
    }
    if (quic_enabled) {
        int32_t udp_fd = QuicServerTransport_UdpFd(&quic_transport);
        int32_t timer_fd = QuicServerTransport_TimerFd(&quic_transport);
        if (!EpollRegistry_AddStatic(&poll_registry, udp_fd, kHUB_EVENT_TAG_QUIC_UDP)) {
            return false;
        }
        if (!EpollRegistry_AddStatic(&poll_registry, timer_fd, kHUB_EVENT_TAG_QUIC_TIMER)) {
            return false;
        }
    }
    if (tls_enabled) {
        int32_t listen_fd = TlsServerTransport_ListenFd(&tls_transport);
        if (!EpollRegistry_AddStatic(&poll_registry, listen_fd, kHUB_EVENT_TAG_TLS_LISTENER)) {
            return false;
        }
    }

    return true;
}

static void syncStreamSlotRegistrations(TcpServerTransport *transport, uint16_t slot_offset)
{
    int32_t current_fd;
    uint32_t wanted_mask;
    uint32_t occupant;
    uint16_t slot;

    for(slot=0; slot<TcpServerTransport_SlotsTouched(transport); slot++) {
        wanted_mask = TcpServerTransport_SlotStalled(transport, slot) ? 0 : EPOLLIN;
        if (TcpServerTransport_SlotWantsWritable(transport, slot)) {
            wanted_mask |= EPOLLOUT;
        }
        current_fd = wanted_mask != 0 ? TcpServerTransport_SlotFd(transport, slot) : EPOLL_REGISTRY_NO_SOCKET;

        occupant = TcpServerTransport_SlotPeerId(transport, slot);
        EpollRegistry_SyncOccupiedSlot(&poll_registry, slot_offset + slot, occupant, current_fd, wanted_mask, slot_offset + slot);
    }
}

static void syncTlsSlotRegistrations(void)
{
    int32_t current_fd;
    uint32_t wanted_mask;
    uint32_t occupant;
    uint16_t slot;

    for(slot=0; slot<TlsServerTransport_SlotsTouched(&tls_transport); slot++) {
        wanted_mask = TlsServerTransport_SlotStalled(&tls_transport, slot) ? 0 : EPOLLIN;
        if (TlsServerTransport_SlotWantsWritable(&tls_transport, slot)) {
            wanted_mask |= EPOLLOUT;
        }
        current_fd = wanted_mask != 0 ? TlsServerTransport_SlotFd(&tls_transport, slot) : EPOLL_REGISTRY_NO_SOCKET;

        occupant = TlsServerTransport_SlotPeerId(&tls_transport, slot);
        EpollRegistry_SyncOccupiedSlot(&poll_registry, TLS_SLOT_OFFSET + slot, occupant, current_fd, wanted_mask, TLS_SLOT_OFFSET + slot);
    }
}

static void dispatchEvent(const struct epoll_event *event)
{
    struct signalfd_siginfo signal_info;
    ssize_t bytes_read;

    if (event->data.u32 == kHUB_EVENT_TAG_SIGNAL) {
        bytes_read = read(signal_fd, &signal_info, sizeof(signal_info));
        (void)bytes_read;
        should_shutdown = true;
        return;
    }
    if (event->data.u32 == kHUB_EVENT_TAG_TCP_LISTENER) {
        TcpServerTransport_OnAcceptReady(&tcp_transport);
        return;
    }
    if (event->data.u32 == kHUB_EVENT_TAG_UNIX_LISTENER) {
        TcpServerTransport_OnAcceptReady(&unix_transport);
        return;
    }
    if (event->data.u32 == kHUB_EVENT_TAG_QUIC_UDP) {
        QuicServerTransport_OnUdpReadable(&quic_transport);
        return;
    }
    if (event->data.u32 == kHUB_EVENT_TAG_QUIC_TIMER) {
        QuicServerTransport_OnTimer(&quic_transport);
        return;
    }
    if (event->data.u32 == kHUB_EVENT_TAG_TLS_LISTENER) {
        TlsServerTransport_OnAcceptReady(&tls_transport);
        return;
    }

    dispatchStreamSlotEvent(event);
}

static void corkTransports(void)
{
    if (quic_enabled) {
        QuicServerTransport_Cork(&quic_transport);
    }
    if (tls_enabled) {
        TlsServerTransport_Cork(&tls_transport);
    }
    if (tcp_enabled) {
        TcpServerTransport_Cork(&tcp_transport);
    }
    if (unix_enabled) {
        TcpServerTransport_Cork(&unix_transport);
    }
}

static void uncorkTransports(void)
{
    if (quic_enabled) {
        QuicServerTransport_Uncork(&quic_transport);
    }
    if (tls_enabled) {
        TlsServerTransport_Uncork(&tls_transport);
    }
    if (tcp_enabled) {
        TcpServerTransport_Uncork(&tcp_transport);
    }
    if (unix_enabled) {
        TcpServerTransport_Uncork(&unix_transport);
    }
}

static void retryStalledStreams(void)
{
    if (tls_enabled) {
        TlsServerTransport_RetryStalled(&tls_transport);
    }
    if (tcp_enabled) {
        TcpServerTransport_RetryStalled(&tcp_transport);
    }
    if (unix_enabled) {
        TcpServerTransport_RetryStalled(&unix_transport);
    }
}

static void dispatchStreamSlotEvent(const struct epoll_event *event)
{
    TcpServerTransport *transport = &tcp_transport;
    uint16_t slot = (uint16_t)event->data.u32;

    if (slot >= TLS_SLOT_OFFSET) {
        slot -= TLS_SLOT_OFFSET;
        if (event->events & EPOLLOUT) {
            TlsServerTransport_OnSlotWritable(&tls_transport, slot);
        }
        if (event->events & EPOLLIN) {
            TlsServerTransport_OnSlotReadable(&tls_transport, slot);
        }
        return;
    }

    if (slot >= UNIX_SLOT_OFFSET) {
        transport = &unix_transport;
        slot -= UNIX_SLOT_OFFSET;
    }

    if (event->events & EPOLLOUT) {
        TcpServerTransport_OnSlotWritable(transport, slot);
    }
    if (event->events & EPOLLIN) {
        TcpServerTransport_OnSlotReadable(transport, slot);
    }
}

static bool wantsIdentity(int argc, char **argv)
{
    int32_t i;

    for(i=1; i<argc; i++) {
        if (strcmp(argv[i], "--show-identity") == 0) {
            return true;
        }
    }

    return false;
}

static int32_t showIdentity(int argc, char **argv)
{
    char fingerprint[TLS_IDENTITY_FINGERPRINT_HEX_SIZE];
    const char *certificate = NULL;
    const char *state_directory_override = NULL;
    int32_t i;

    for(i=1; i<argc; i++) {
        if (strcmp(argv[i], "--cert") == 0 && i + 1 < argc) {
            certificate = argv[++i];
        } else if (strcmp(argv[i], "--state-dir") == 0 && i + 1 < argc) {
            state_directory_override = argv[++i];
        }
    }

    if (certificate == NULL) {
        if (!resolveStateDirectory(state_directory_override) || !loadIdentity()) {
            LOG_ERROR("could not load or create TLS identity");
            return 1;
        }
        certificate = identity_certificate_path;
    }
    if (!TlsIdentity_FingerprintOfFile(certificate, fingerprint)) {
        LOG_ERROR("could not read the identity fingerprint");
        return 1;
    }

    printf("%s\n", fingerprint);

    return 0;
}
