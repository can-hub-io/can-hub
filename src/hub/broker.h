#pragma once

#include "hub/domain/bridge_groups.h"
#include "hub/domain/bridge_routes.h"
#include "hub/domain/bridge_targets.h"
#include "hub/domain/interface_registry.h"
#include "hub/domain/frame_routes.h"
#include "hub/domain/peer_directory.h"
#include "hub/domain/rejected_peers.h"
#include "hub/domain/transaction_table.h"
#include "hub/ports/authorization_port.h"
#include "hub/ports/bridge_store_port.h"
#include "hub/ports/hub_transport_events.h"
#include "hub/ports/identity_store_port.h"
#include "hub/ports/hub_transport_port.h"
#include "protocol/admin_message.h"
#include "protocol/register_message.h"

#define BROKER_PENDING_IFCONFIG_MAX 16
#define BROKER_IFCONFIG_REPLY_TIMEOUT_US 5000000

/*
 * Broker: mediates between agents and clients. Admits peers, keeps the
 * interface catalogue through the domain, answers the client control plane
 * and forwards frames along the routes the domain computes. Thin
 * orchestration — every rule lives in domain/.
 */
typedef struct {
    uint64_t frames_received;
    uint64_t frames_forwarded;
    uint64_t frames_dropped;
    uint64_t frames_unroutable;
    TransactionCounters transactions;
} HubMetrics;

typedef struct {
    bool in_use;
    uint32_t requester_peer_id;
    uint32_t agent_peer_id;
    uint32_t interface_id;
    uint32_t request_id;
    uint64_t forwarded_at_us;
} PendingIfconfig;

typedef struct {
    HubTransportPort *transport;
    IdentityStorePort *identity_store;
    AuthorizationPort *authorization;
    BridgeStorePort *bridge_store;
    InterfaceRegistry registry;
    BridgeRoutes bridges;
    BridgeGroups groups;
    BridgeTarget bridge_targets[BRIDGE_TARGETS_MAX];
    PeerDirectory directory;
    SubscriberIndex subscribers;
    bool frame_demand_stale;
    HubMetrics metrics;
    PendingIfconfig pending_ifconfig[BROKER_PENDING_IFCONFIG_MAX];
    TransactionTable transactions;
    uint32_t next_ifconfig_request_id;
    /* 128 KB, so not on the stack of onPeerFrame. Shared safely only while
       nothing reachable from a send re-enters that function. */
    FrameRoute frame_routes[FRAME_ROUTES_MAX];
    RejectedPeers rejected_peers;
    bool require_known_peers;
    uint64_t now_us;
} Broker;

void Broker_Init(
    Broker *self,
    HubTransportPort *transport,
    IdentityStorePort *identity_store,
    AuthorizationPort *authorization,
    BridgeStorePort *bridge_store,
    bool require_known_peers
);
HubTransportEvents Broker_Events(Broker *self);
void Broker_Tick(Broker *self, uint64_t now_us);

/*
 * Milliseconds until the next paced frame becomes drainable, clamped to
 * cap_ms. The platform loop uses it as the poll timeout so paced egress wakes
 * on time instead of waiting a full poll period; returns cap_ms when nothing is
 * waiting on shaper credit.
 */
int32_t Broker_NextTimeoutMs(Broker *self, int32_t cap_ms);
