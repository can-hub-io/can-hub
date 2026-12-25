#include "can_hub_agent.h"

#include <string.h>

#include <lwip/sockets.h>

#include "agent/agent_app.h"
#include "platform/esp32/nvs_identity.h"
#include "platform/esp32/nvs_pin_store.h"
#include "platform/esp32/twai_adapter.h"
#include "platform/esp32/udp_timer.h"
#include "platform/esp32/wakeup.h"
#include "platform/linux/clock/clock.h"
#include "platform/linux/quic/quic_client_transport.h"
#include "platform/linux/shared/log.h"
#include "platform/linux/shared/tls_identity.h"
#include "shared/bounded_string.h"
#include "version.h"

#define MICROSECONDS_PER_SECOND 1000000
#define MICROSECONDS_PER_MILLISECOND 1000
#define NANOSECONDS_PER_MICROSECOND 1000
#define TICK_PERIOD_US 100000
#define IDENTITY_COMMON_NAME "can-hub-agent"
#define FINGERPRINT_LENGTH (TLS_IDENTITY_FINGERPRINT_HEX_SIZE - 1)

static AgentApp app;
static QuicClientTransport transport;
static RegisterMessage registration;
static CanEvents can_events;
static TlsIdentityDer identity;
static char fingerprint[TLS_IDENTITY_FINGERPRINT_HEX_SIZE];
static char hub_host[PIN_STORE_KEY_MAX];
static char hub_fingerprint[TLS_IDENTITY_FINGERPRINT_HEX_SIZE];
static bool started;

static bool isConfigValid(const CanHubAgentConfig *config);
static bool hasFingerprint(const CanHubAgentConfig *config);
static bool loadIdentity(void);
static bool openTransport(const CanHubAgentConfig *config);
static void fillRegistration(const CanHubAgentConfig *config);
static void waitForWork(uint32_t wait_ms);
static uint64_t waitUs(uint32_t wait_ms);
static uint64_t boundedBy(uint64_t wait_us, uint64_t now_us, uint64_t wake_us);

/* ---------- public ---------- */

bool CanHubAgent_Start(const CanHubAgentConfig *config)
{
    if (started || !isConfigValid(config) || !loadIdentity()) {
        return false;
    }
    if (!Wakeup_Open() || !TwaiAdapter_Open(config->buses, config->bus_count)) {
        return false;
    }
    if (!openTransport(config)) {
        return false;
    }

    fillRegistration(config);
    AgentApp_Init(&app, QuicClientTransport_Port(&transport), TwaiAdapter_Port(), &registration);
    can_events = AgentApp_CanEvents(&app);
    started = true;

    return true;
}

void CanHubAgent_Poll(uint32_t wait_ms)
{
    if (!started) {
        return;
    }

    waitForWork(wait_ms);
    Wakeup_Clear();
    QuicClientTransport_OnUdpReadable(&transport);
    if (UdpTimer_ExpiryNs() <= Clock_MonotonicNs()) {
        QuicClientTransport_OnTimer(&transport);
    }
    TwaiAdapter_Tick(Clock_MonotonicUs());
    QuicClientTransport_Cork(&transport);
    TwaiAdapter_Drain(&can_events);
    QuicClientTransport_Uncork(&transport);
    AgentApp_Tick(&app, Clock_MonotonicUs());
}

bool CanHubAgent_IsConnected(void)
{
    return started && Agent_State(&app.agent) == kAGENT_STATE_RUNNING;
}

const char *CanHubAgent_Fingerprint(void)
{
    return loadIdentity() ? fingerprint : "";
}

const char *CanHubAgent_Version(void)
{
    return Version_String();
}

uint32_t CanHubAgent_FramesDropped(void)
{
    return TwaiAdapter_FramesDropped();
}

bool CanHubAgent_ForgetHub(void)
{
    return NvsPinStore_Forget();
}

/* ---------- private ---------- */

static bool isConfigValid(const CanHubAgentConfig *config)
{
    if (hasFingerprint(config) && strlen(config->hub_fingerprint) != FINGERPRINT_LENGTH) {
        LOG_ERROR("the hub fingerprint must be the SHA-256 of its certificate, in lowercase hex");
        return false;
    }

    return config->hub_host != NULL && config->hub_port != NULL && config->agent_name != NULL && config->buses != NULL;
}

static bool hasFingerprint(const CanHubAgentConfig *config)
{
    return config->hub_fingerprint != NULL && config->hub_fingerprint[0] != '\0';
}

static bool loadIdentity(void)
{
    if (fingerprint[0] != '\0') {
        return true;
    }
    if (!NvsIdentity_LoadOrCreate(IDENTITY_COMMON_NAME, &identity)) {
        return false;
    }

    return TlsIdentity_FingerprintOfDer(identity.certificate, identity.certificate_size, fingerprint);
}

static bool openTransport(const CanHubAgentConfig *config)
{
    QuicClientSecurityConfig security = { 0 };
    TransportEvents events = AgentApp_TransportEvents(&app);

    BoundedString_Copy(hub_host, sizeof(hub_host), config->hub_host);
    security.identity_der = &identity;
    security.pin_store_path = NVS_PIN_STORE_PATH;
    security.pin_key = hub_host;
    security.pin_policy = kPIN_POLICY_ONE_HUB;
    if (hasFingerprint(config)) {
        BoundedString_Copy(hub_fingerprint, sizeof(hub_fingerprint), config->hub_fingerprint);
        security.pinned_fingerprint = hub_fingerprint;
    }

    return QuicClientTransport_Init(&transport, config->hub_host, config->hub_port, &events, &security);
}

static void fillRegistration(const CanHubAgentConfig *config)
{
    uint8_t i;

    BoundedString_Copy(registration.agent_name, sizeof(registration.agent_name), config->agent_name);
    for(i=0; i<config->bus_count; i++) {
        BoundedString_Copy(registration.interface_names[i], REGISTER_INTERFACE_NAME_SIZE, config->buses[i].name);
    }
    registration.interface_count = config->bus_count;
    registration.fd_reported = true;
    registration.fd_interfaces = TwaiAdapter_FdInterfaces();
}

static void waitForWork(uint32_t wait_ms)
{
    struct timeval wait;
    int32_t udp_fd = QuicClientTransport_UdpFd(&transport);
    int32_t highest_fd = Wakeup_Fd();
    uint64_t wait_us = waitUs(wait_ms);
    fd_set readable;

    FD_ZERO(&readable);
    FD_SET(Wakeup_Fd(), &readable);
    if (udp_fd >= 0) {
        FD_SET(udp_fd, &readable);
        highest_fd = udp_fd > highest_fd ? udp_fd : highest_fd;
    }
    wait.tv_sec = wait_us / MICROSECONDS_PER_SECOND;
    wait.tv_usec = wait_us % MICROSECONDS_PER_SECOND;
    select(highest_fd + 1, &readable, NULL, NULL, &wait);
}

static uint64_t waitUs(uint32_t wait_ms)
{
    uint64_t now_us = Clock_MonotonicUs();
    uint64_t wait_us = (uint64_t)wait_ms * MICROSECONDS_PER_MILLISECOND;

    wait_us = boundedBy(wait_us, now_us, now_us + TICK_PERIOD_US);
    wait_us = boundedBy(wait_us, now_us, AgentApp_NextWakeUs(&app));
    wait_us = boundedBy(wait_us, now_us, TwaiAdapter_NextWakeUs());

    return boundedBy(wait_us, now_us, UdpTimer_ExpiryNs() / NANOSECONDS_PER_MICROSECOND);
}

static uint64_t boundedBy(uint64_t wait_us, uint64_t now_us, uint64_t wake_us)
{
    uint64_t remaining_us;

    if (wake_us == 0) {
        return wait_us;
    }
    remaining_us = wake_us > now_us ? wake_us - now_us : 0;

    return remaining_us < wait_us ? remaining_us : wait_us;
}
