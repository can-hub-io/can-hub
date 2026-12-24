#include <cest>

extern "C" {
#include "protocol/frame_demand_message.h"
#include "protocol/message_header.h"
}

describe("frame_demand_message", []() {
    it("round-trips the channel and whether its frames are needed", []() {
        FrameDemandMessage demand = { 9, true };
        FrameDemandMessage decoded = { 0, false };
        MessageHeader header;
        uint8_t buffer[MESSAGE_HEADER_SIZE + FRAME_DEMAND_BODY_SIZE];
        size_t encoded_size;
        bool decoded_ok;

        encoded_size = FrameDemandMessage_Encode(&demand, buffer, sizeof(buffer));
        MessageHeader_Decode(&header, buffer, encoded_size);
        decoded_ok = FrameDemandMessage_Decode(&decoded, buffer + MESSAGE_HEADER_SIZE, header.length);

        expect(header.type).toBe(kMESSAGE_TYPE_FRAME_DEMAND);
        expect(decoded_ok).toBe(true);
        expect(decoded.channel).toBe(9);
        expect(decoded.needed).toBe(true);
    });

    it("rejects a truncated payload", []() {
        FrameDemandMessage decoded;
        uint8_t payload[FRAME_DEMAND_BODY_SIZE] = { 0 };
        bool decoded_ok;

        decoded_ok = FrameDemandMessage_Decode(&decoded, payload, FRAME_DEMAND_BODY_SIZE - 1);

        expect(decoded_ok).toBe(false);
    });
});
