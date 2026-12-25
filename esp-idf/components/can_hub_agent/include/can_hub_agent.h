#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * can-hub agent for ESP32 chips: exports the on-chip CAN controllers to a hub
 * over QUIC. There is one agent per chip.
 *
 * Bring the network and NVS up, call CanHubAgent_Start, then CanHubAgent_Poll
 * in a loop. Start and Poll belong to one task, whose core, priority and stack
 * (32 KB) are the caller's choice; the agent creates no task of its own. Poll
 * returns once there was work to do, a CAN frame or a datagram among it, and
 * after wait_ms at the latest. Its waits are as fine as the FreeRTOS tick: run
 * it at 1000 Hz.
 *
 * The hub is pinned by hub_fingerprint, the SHA-256 of its certificate in
 * lowercase hex. Without one (NULL or empty), the first hub that answers is
 * trusted, kept in NVS, and the only one accepted from then on, until
 * CanHubAgent_ForgetHub is called before Start. The agent's identity is minted
 * the first time it is needed and kept in NVS; CanHubAgent_Fingerprint gives the
 * one to authorize on the hub, before Start too, from the same task and with the
 * network up, which is what feeds the chip's random generator.
 *
 * A bus starts as declared here until it is configured from the hub. That is
 * kept in NVS and used from then on, unless the declaration changes.
 */

typedef struct {
    const char *name;
    int32_t tx_gpio;
    int32_t rx_gpio;
    uint32_t bitrate;
    uint32_t data_bitrate; /* 0 for classic CAN; anything else needs a CAN FD controller */
    bool listen_only; /* start without sending or acknowledging, until configured otherwise */
} CanHubAgentBus;

typedef struct {
    const char *hub_host;
    const char *hub_port;
    const char *hub_fingerprint;
    const char *agent_name;
    const CanHubAgentBus *buses;
    uint8_t bus_count;
} CanHubAgentConfig;

bool CanHubAgent_Start(const CanHubAgentConfig *config);
void CanHubAgent_Poll(uint32_t wait_ms);
bool CanHubAgent_IsConnected(void);
const char *CanHubAgent_Fingerprint(void);
const char *CanHubAgent_Version(void);
uint32_t CanHubAgent_FramesDropped(void);
bool CanHubAgent_ForgetHub(void);

#ifdef __cplusplus
}
#endif
