#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Hub -> agent: whether anything needs the frames of one interface. An agent
 * sends every frame until it is told otherwise; see doc/protocol.md.
 */

#define FRAME_DEMAND_BODY_SIZE 4

typedef struct {
    uint8_t channel;
    bool needed;
} FrameDemandMessage;

size_t FrameDemandMessage_Encode(const FrameDemandMessage *self, uint8_t *buffer, size_t buffer_size);
bool FrameDemandMessage_Decode(FrameDemandMessage *self, const uint8_t *payload, size_t payload_length);
