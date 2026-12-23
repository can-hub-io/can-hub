#include "agent/domain/echo_correlator.h"

#include <string.h>

#define FNV1A_OFFSET_BASIS 2166136261u
#define FNV1A_PRIME 16777619u

static uint8_t slotAt(const EchoCorrelator *self, uint8_t interface_index, uint8_t position);
static void dropOldest(EchoCorrelator *self, uint8_t interface_index);
static uint32_t frameDigest(const FrameMessage *frame);
static uint32_t digestByte(uint32_t digest, uint8_t byte);

/* ---------- public ---------- */

void EchoCorrelator_Reset(EchoCorrelator *self)
{
    memset(self, 0, sizeof(*self));
}

void EchoCorrelator_Push(EchoCorrelator *self, uint8_t interface_index, uint8_t token, const FrameMessage *frame)
{
    uint8_t slot;

    if (interface_index >= REGISTER_INTERFACES_MAX) {
        return;
    }
    if (self->count[interface_index] == ECHO_CORRELATOR_PENDING_MAX) {
        dropOldest(self, interface_index);
    }

    slot = slotAt(self, interface_index, self->count[interface_index]);
    self->tokens[interface_index][slot] = token;
    self->digests[interface_index][slot] = frameDigest(frame);
    self->count[interface_index]++;
}

void EchoCorrelator_DropNewest(EchoCorrelator *self, uint8_t interface_index)
{
    if (interface_index >= REGISTER_INTERFACES_MAX || self->count[interface_index] == 0) {
        return;
    }

    self->count[interface_index]--;
}

bool EchoCorrelator_PopMatch(EchoCorrelator *self, uint8_t interface_index, const FrameMessage *echo, uint8_t *token)
{
    uint32_t digest;
    uint8_t position;
    uint8_t slot;

    if (interface_index >= REGISTER_INTERFACES_MAX) {
        return false;
    }

    digest = frameDigest(echo);

    for(position=0; position<self->count[interface_index]; position++) {
        slot = slotAt(self, interface_index, position);
        if (self->digests[interface_index][slot] != digest) {
            continue;
        }

        *token = self->tokens[interface_index][slot];
        self->head[interface_index] = (uint8_t)((slot + 1) % ECHO_CORRELATOR_PENDING_MAX);
        self->count[interface_index] -= position + 1;
        return true;
    }

    return false;
}

/* ---------- private ---------- */

static uint8_t slotAt(const EchoCorrelator *self, uint8_t interface_index, uint8_t position)
{
    return (uint8_t)((self->head[interface_index] + position) % ECHO_CORRELATOR_PENDING_MAX);
}

static void dropOldest(EchoCorrelator *self, uint8_t interface_index)
{
    self->head[interface_index] = (uint8_t)((self->head[interface_index] + 1) % ECHO_CORRELATOR_PENDING_MAX);
    self->count[interface_index]--;
}

static uint32_t frameDigest(const FrameMessage *frame)
{
    uint32_t digest = FNV1A_OFFSET_BASIS;
    uint8_t i;

    for(i=0; i<sizeof(frame->can_id); i++) {
        digest = digestByte(digest, (uint8_t)(frame->can_id >> (i * 8)));
    }
    digest = digestByte(digest, frame->payload_length);
    for(i=0; i<frame->payload_length; i++) {
        digest = digestByte(digest, frame->payload[i]);
    }

    return digest;
}

static uint32_t digestByte(uint32_t digest, uint8_t byte)
{
    return (digest ^ byte) * FNV1A_PRIME;
}
