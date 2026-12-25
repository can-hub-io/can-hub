#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <sys/types.h>

#include "platform/linux/tcp/tcp_channel.h"
#include "hub/ports/hub_transport_events.h"
#include "hub/ports/hub_transport_port.h"
#include "shared/slot_index.h"

#define TCP_SERVER_PEERS_MAX HUB_PEERS_MAX
#define TCP_SERVER_PEER_ID_BUCKETS (2 * TCP_SERVER_PEERS_MAX)

/*
 * Plaintext TCP server transport for the hub: accepts up to
 * TCP_SERVER_PEERS_MAX peers, one TcpChannel each, and dispatches incoming
 * messages by type to HubTransportEvents. The platform loop polls ListenFd
 * plus every bound SlotFd, watching EPOLLOUT for slots with pending TX.
 * Slots fill from the lowest, so only those below SlotsTouched have ever
 * held a peer and need polling.
 *
 * While corked, frames wait in their peer's backlog and Uncork sends each peer
 * its frames together. Control messages never wait.
 *
 * A frame the core refuses stalls its peer until RetryStalled, called once per
 * loop turn, gets it accepted. The loop does not poll a stalled slot for
 * reading, so the peer's own sends end up waiting.
 */
typedef struct {
    TcpChannel channel;
    uint32_t peer_id;
    bool staged;
} TcpServerPeer;

typedef struct {
    HubTransportPort port;
    HubTransportEvents events;
    int32_t listen_fd;
    uint32_t next_peer_id;
    bool local;
    uint16_t slots_touched;
    bool corked;
    bool any_stalled;
    uint16_t staged_slots[TCP_SERVER_PEERS_MAX];
    uint16_t staged_count;
    SlotIndexBucket peer_id_buckets[TCP_SERVER_PEER_ID_BUCKETS];
    SlotIndex slot_by_peer_id;
    TcpServerPeer peers[TCP_SERVER_PEERS_MAX];
} TcpServerTransport;

bool TcpServerTransport_Init(
    TcpServerTransport *self,
    const char *bind_address,
    const char *port,
    uint32_t peer_id_base,
    const HubTransportEvents *events
);
bool TcpServerTransport_InitUnix(
    TcpServerTransport *self,
    const char *socket_path,
    mode_t socket_mode,
    uint32_t peer_id_base,
    const HubTransportEvents *events
);
bool TcpServerTransport_UnixSocketAnswers(const char *socket_path);
HubTransportPort *TcpServerTransport_Port(TcpServerTransport *self);
int32_t TcpServerTransport_ListenFd(const TcpServerTransport *self);
int32_t TcpServerTransport_SlotFd(const TcpServerTransport *self, uint16_t slot);
bool TcpServerTransport_SlotWantsWritable(const TcpServerTransport *self, uint16_t slot);
bool TcpServerTransport_SlotStalled(const TcpServerTransport *self, uint16_t slot);
uint32_t TcpServerTransport_SlotPeerId(const TcpServerTransport *self, uint16_t slot);
uint16_t TcpServerTransport_SlotsTouched(const TcpServerTransport *self);
void TcpServerTransport_Cork(TcpServerTransport *self);
void TcpServerTransport_Uncork(TcpServerTransport *self);
void TcpServerTransport_RetryStalled(TcpServerTransport *self);
void TcpServerTransport_OnAcceptReady(TcpServerTransport *self);
void TcpServerTransport_OnSlotReadable(TcpServerTransport *self, uint16_t slot);
void TcpServerTransport_OnSlotWritable(TcpServerTransport *self, uint16_t slot);
