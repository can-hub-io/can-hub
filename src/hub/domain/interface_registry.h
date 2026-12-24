#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "shared/egress_shaper.h"
#include "protocol/list_message.h"
#include "protocol/register_message.h"
#include "shared/slot_index.h"

#define INTERFACE_REGISTRY_MAX 256
#define INTERFACE_REGISTRY_INDEX_BUCKETS (2 * INTERFACE_REGISTRY_MAX)
#define INTERFACE_REGISTRY_HUB_PEER 0

/*
 * Catalogue of every interface exported by the live agents. Global
 * interface ids are hub-assigned and never reused within a run. The
 * (agent name, interface name) pair is unique across live registrations;
 * a colliding registration is rejected whole. A virtual entry is an
 * interface the hub itself serves (a bridge group): it belongs to no agent,
 * its agent peer id is INTERFACE_REGISTRY_HUB_PEER, which no peer ever has.
 * An agent may report which of its interfaces carry CAN FD; an interface
 * known to be classic refuses FD frames, one not reported takes them all.
 * frames_unneeded is what the agent was last told: true while nothing reads
 * the interface, and then the agent only counts its frames (frames_withheld).
 */
typedef struct {
    bool in_use;
    uint32_t interface_id;
    uint32_t agent_peer_id;
    uint8_t agent_channel;
    uint64_t frames_received;
    uint64_t frames_withheld;
    bool frames_unneeded;
    uint64_t tx_dropped;
    uint32_t advertised_rate;
    bool fd_reported;
    bool fd_capable;
    EgressShaper shaper;
    char agent_name[REGISTER_AGENT_NAME_SIZE];
    char interface_name[REGISTER_INTERFACE_NAME_SIZE];
} InterfaceEntry;

typedef struct {
    InterfaceEntry entries[INTERFACE_REGISTRY_MAX];
    SlotIndexBucket interface_id_buckets[INTERFACE_REGISTRY_INDEX_BUCKETS];
    SlotIndexBucket agent_channel_buckets[INTERFACE_REGISTRY_INDEX_BUCKETS];
    SlotIndex slot_by_interface_id;
    SlotIndex slot_by_agent_channel;
    uint32_t next_interface_id;
} InterfaceRegistry;

void InterfaceRegistry_Reset(InterfaceRegistry *self);
bool InterfaceRegistry_RegisterAgent(
    InterfaceRegistry *self,
    uint32_t agent_peer_id,
    const RegisterMessage *registration,
    RegisterAckMessage *ack
);
void InterfaceRegistry_RemovePeer(InterfaceRegistry *self, uint32_t agent_peer_id);
const InterfaceEntry *InterfaceRegistry_AddVirtual(
    InterfaceRegistry *self,
    const char *agent_name,
    const char *interface_name
);
void InterfaceRegistry_RemoveVirtual(InterfaceRegistry *self, uint32_t interface_id);
bool InterfaceEntry_IsVirtual(const InterfaceEntry *entry);
bool InterfaceEntry_RefusesFrame(const InterfaceEntry *entry, uint8_t frame_flags);
void InterfaceRegistry_SetFdCapable(InterfaceRegistry *self, uint32_t interface_id, bool fd_capable);
bool InterfaceRegistry_CollidingPeer(
    const InterfaceRegistry *self,
    const RegisterMessage *registration,
    uint32_t *agent_peer_id
);
const InterfaceEntry *InterfaceRegistry_FindById(const InterfaceRegistry *self, uint32_t interface_id);
const InterfaceEntry *InterfaceRegistry_FindByAgentChannel(
    const InterfaceRegistry *self,
    uint32_t agent_peer_id,
    uint8_t agent_channel
);
const InterfaceEntry *InterfaceRegistry_FindByName(
    const InterfaceRegistry *self,
    const char *agent_name,
    const char *interface_name
);
uint16_t InterfaceRegistry_SlotOf(const InterfaceRegistry *self, const InterfaceEntry *entry);
void InterfaceRegistry_List(const InterfaceRegistry *self, uint16_t offset, ListReplyMessage *reply);
uint16_t InterfaceRegistry_Count(const InterfaceRegistry *self);
void InterfaceRegistry_CountFrame(InterfaceRegistry *self, uint32_t interface_id);
void InterfaceRegistry_SetTxDropped(
    InterfaceRegistry *self,
    uint32_t agent_peer_id,
    uint8_t agent_channel,
    uint64_t tx_dropped
);
void InterfaceRegistry_SetFramesWithheld(
    InterfaceRegistry *self,
    uint32_t agent_peer_id,
    uint8_t agent_channel,
    uint64_t frames_withheld
);
void InterfaceRegistry_SetFramesNeeded(InterfaceRegistry *self, uint32_t interface_id, bool needed);
void InterfaceRegistry_ApplyAdvertisedRate(
    InterfaceRegistry *self,
    uint32_t agent_peer_id,
    uint8_t agent_channel,
    uint32_t advertised_rate,
    uint32_t credit,
    uint64_t now_us
);
bool InterfaceRegistry_TryEgress(
    InterfaceRegistry *self,
    uint32_t agent_peer_id,
    uint8_t agent_channel,
    uint64_t bits,
    uint64_t now_us
);
uint64_t InterfaceRegistry_EgressDelayUs(
    InterfaceRegistry *self,
    uint32_t agent_peer_id,
    uint8_t agent_channel,
    uint64_t bits,
    uint64_t now_us
);
