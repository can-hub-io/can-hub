#include "can_hub_agent.h"

#include <string.h>

#include <lwip/sockets.h>

#include "agent/agent_app.h"
#include "platform/esp32/nvs_identity.h"
#include "platform/esp32/twai_adapter.h"
#include "platform/esp32/udp_timer.h"
#include "platform/linux/clock/clock.h"
#include "platform/linux/quic/quic_client_transport.h"
#include "platform/linux/shared/log.h"
#include "platform/linux/shared/tls_identity.h"
#include "shared/bounded_string.h"

#define MILLISECONDS_PER_SECOND 1000
#define MICROSECONDS_PER_MILLISECOND 1000
#define FINGERPRINT_LENGTH (TLS_IDENTITY_FINGERPRINT_HEX_SIZE - 1)

static AgentApp app;
static QuicClientTransport transport;
static RegisterMessage registration;
static CanEvents can_events;
static TlsIdentityDer identity;
static char fingerprint[TLS_IDENTITY_FINGERPRINT_HEX_SIZE];
static char hub_fingerprint[TLS_IDENTITY_FINGERPRINT_HEX_SIZE];
static bool started;

static bool isConfigValid(const CanHubAgentConfig *config);
static bool loadIdentity(const char *agent_name);
static bool openTransport(const CanHubAgentConfig *config);
static void fillRegistration(const CanHubAgentConfig *config);
static void waitForNetwork(uint32_t wait_ms);

/* ---------- public ---------- */

bool CanHubAgent_Start(const CanHubAgentConfig *config)
{
    if (started || !isConfigValid(config) || !loadIdentity(config->agent_name)) {
        return false;
    }
    if (!TwaiAdapter_Open(config->buses, config->bus_count)) {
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

    waitForNetwork(wait_ms);
    QuicClientTransport_OnUdpReadable(&transport);
    if (UdpTimer_ExpiryNs() <= Clock_MonotonicNs()) {
        QuicClientTransport_OnTimer(&transport);
    }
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
    return fingerprint;
}

uint32_t CanHubAgent_FramesDropped(void)
{
    return TwaiAdapter_FramesDropped();
}

/* ---------- private ---------- */

static bool isConfigValid(const CanHubAgentConfig *config)
{
    if (config->hub_fingerprint == NULL || strlen(config->hub_fingerprint) != FINGERPRINT_LENGTH) {
        LOG_ERROR("the hub fingerprint must be the SHA-256 of its certificate, in lowercase hex");
        return false;
    }

    return config->hub_host != NULL && config->hub_port != NULL && config->agent_name != NULL && config->buses != NULL;
}

static bool loadIdentity(const char *agent_name)
{
    if (!NvsIdentity_LoadOrCreate(agent_name, &identity)) {
        return false;
    }

    return TlsIdentity_FingerprintOfDer(identity.certificate, identity.certificate_size, fingerprint);
}

static bool openTransport(const CanHubAgentConfig *config)
{
    QuicClientSecurityConfig security = { 0 };
    TransportEvents events = AgentApp_TransportEvents(&app);

    BoundedString_Copy(hub_fingerprint, sizeof(hub_fingerprint), config->hub_fingerprint);
    security.identity_der = &identity;
    security.pinned_fingerprint = hub_fingerprint;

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

static void waitForNetwork(uint32_t wait_ms)
{
    struct timeval wait;
    int32_t fd = QuicClientTransport_UdpFd(&transport);
    fd_set readable;

    if (fd < 0) {
        return;
    }

    wait.tv_sec = wait_ms / MILLISECONDS_PER_SECOND;
    wait.tv_usec = (wait_ms % MILLISECONDS_PER_SECOND) * MICROSECONDS_PER_MILLISECOND;
    FD_ZERO(&readable);
    FD_SET(fd, &readable);
    select(fd + 1, &readable, NULL, NULL, &wait);
}
