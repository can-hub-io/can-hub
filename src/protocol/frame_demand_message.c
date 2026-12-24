#include "protocol/frame_demand_message.h"

#include <string.h>

#include "protocol/message_header.h"

#define FRAME_DEMAND_CHANNEL_OFFSET 0
#define FRAME_DEMAND_NEEDED_OFFSET 1

/* ---------- public ---------- */

size_t FrameDemandMessage_Encode(const FrameDemandMessage *self, uint8_t *buffer, size_t buffer_size)
{
    MessageHeader header;
    size_t total_size = MESSAGE_HEADER_SIZE + FRAME_DEMAND_BODY_SIZE;
    uint8_t *body;

    if (buffer_size < total_size) {
        return 0;
    }

    header.type = kMESSAGE_TYPE_FRAME_DEMAND;
    header.flags = 0;
    header.length = FRAME_DEMAND_BODY_SIZE;
    MessageHeader_Encode(&header, buffer, buffer_size);

    body = buffer + MESSAGE_HEADER_SIZE;
    memset(body, 0, FRAME_DEMAND_BODY_SIZE);
    body[FRAME_DEMAND_CHANNEL_OFFSET] = self->channel;
    body[FRAME_DEMAND_NEEDED_OFFSET] = self->needed ? 1 : 0;

    return total_size;
}

bool FrameDemandMessage_Decode(FrameDemandMessage *self, const uint8_t *payload, size_t payload_length)
{
    if (payload_length < FRAME_DEMAND_BODY_SIZE) {
        return false;
    }

    self->channel = payload[FRAME_DEMAND_CHANNEL_OFFSET];
    self->needed = payload[FRAME_DEMAND_NEEDED_OFFSET] != 0;

    return true;
}
