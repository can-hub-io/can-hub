#include <cest>

#include <cstring>

extern "C" {
#include "agent/domain/echo_correlator.h"
}

#define INTERFACE_A 0
#define INTERFACE_B 1

static EchoCorrelator correlator;

static const FrameMessage *frameWithId(uint32_t can_id);
static const FrameMessage *frameWithPayload(uint32_t can_id, uint8_t first_byte, uint8_t length);

describe("echo_correlator", []() {
    beforeEach([]() {
        EchoCorrelator_Reset(&correlator);
    });

    it("matches an echo with its token in order", []() {
        uint8_t first_token = 0;
        uint8_t second_token = 0;
        bool first_matched;
        bool second_matched;

        EchoCorrelator_Push(&correlator, INTERFACE_A, 7, frameWithId(0x100));
        EchoCorrelator_Push(&correlator, INTERFACE_A, 9, frameWithId(0x200));

        first_matched = EchoCorrelator_PopMatch(&correlator, INTERFACE_A, frameWithId(0x100), &first_token);
        second_matched = EchoCorrelator_PopMatch(&correlator, INTERFACE_A, frameWithId(0x200), &second_token);

        expect(first_matched).toBe(true);
        expect(first_token).toBe(7);
        expect(second_matched).toBe(true);
        expect(second_token).toBe(9);
    });

    it("discards lost entries older than the match", []() {
        uint8_t token = 0;
        bool newer_matched;
        bool older_matched;

        EchoCorrelator_Push(&correlator, INTERFACE_A, 7, frameWithId(0x100));
        EchoCorrelator_Push(&correlator, INTERFACE_A, 9, frameWithId(0x200));

        newer_matched = EchoCorrelator_PopMatch(&correlator, INTERFACE_A, frameWithId(0x200), &token);
        older_matched = EchoCorrelator_PopMatch(&correlator, INTERFACE_A, frameWithId(0x100), &token);

        expect(newer_matched).toBe(true);
        expect(token).toBe(9);
        expect(older_matched).toBe(false);
    });

    it("skips a lost injection of the same id but another payload", []() {
        uint8_t token = 0;
        bool matched;
        bool lost_matched;

        EchoCorrelator_Push(&correlator, INTERFACE_A, 7, frameWithPayload(0x100, 0xAA, 8));
        EchoCorrelator_Push(&correlator, INTERFACE_A, 9, frameWithPayload(0x100, 0xBB, 8));

        matched = EchoCorrelator_PopMatch(&correlator, INTERFACE_A, frameWithPayload(0x100, 0xBB, 8), &token);
        lost_matched = EchoCorrelator_PopMatch(&correlator, INTERFACE_A, frameWithPayload(0x100, 0xAA, 8), &token);

        expect(matched).toBe(true);
        expect(token).toBe(9);
        expect(lost_matched).toBe(false);
    });

    it("tells apart payloads that differ only in length", []() {
        uint8_t token = 0;
        bool matched;

        EchoCorrelator_Push(&correlator, INTERFACE_A, 7, frameWithPayload(0x100, 0, 2));
        EchoCorrelator_Push(&correlator, INTERFACE_A, 9, frameWithPayload(0x100, 0, 3));

        matched = EchoCorrelator_PopMatch(&correlator, INTERFACE_A, frameWithPayload(0x100, 0, 3), &token);

        expect(matched).toBe(true);
        expect(token).toBe(9);
    });

    it("matches identical injections in the order they were sent", []() {
        uint8_t first_token = 0;
        uint8_t second_token = 0;

        EchoCorrelator_Push(&correlator, INTERFACE_A, 7, frameWithPayload(0x100, 0xAA, 8));
        EchoCorrelator_Push(&correlator, INTERFACE_A, 9, frameWithPayload(0x100, 0xAA, 8));

        EchoCorrelator_PopMatch(&correlator, INTERFACE_A, frameWithPayload(0x100, 0xAA, 8), &first_token);
        EchoCorrelator_PopMatch(&correlator, INTERFACE_A, frameWithPayload(0x100, 0xAA, 8), &second_token);

        expect(first_token).toBe(7);
        expect(second_token).toBe(9);
    });

    it("drops the newest entry after a failed write", []() {
        uint8_t token = 0;
        bool newest_matched;
        bool oldest_matched;

        EchoCorrelator_Push(&correlator, INTERFACE_A, 7, frameWithId(0x100));
        EchoCorrelator_Push(&correlator, INTERFACE_A, 9, frameWithId(0x200));

        EchoCorrelator_DropNewest(&correlator, INTERFACE_A);
        newest_matched = EchoCorrelator_PopMatch(&correlator, INTERFACE_A, frameWithId(0x200), &token);
        oldest_matched = EchoCorrelator_PopMatch(&correlator, INTERFACE_A, frameWithId(0x100), &token);

        expect(newest_matched).toBe(false);
        expect(oldest_matched).toBe(true);
        expect(token).toBe(7);
    });

    it("keeps interfaces independent", []() {
        uint8_t interface_b_token = 0;
        uint8_t interface_a_token = 0;
        bool matched_on_interface_b;
        bool matched_again_on_interface_b;
        bool matched_on_interface_a;

        EchoCorrelator_Push(&correlator, INTERFACE_A, 7, frameWithId(0x100));
        EchoCorrelator_Push(&correlator, INTERFACE_B, 9, frameWithId(0x100));

        matched_on_interface_b = EchoCorrelator_PopMatch(&correlator, INTERFACE_B, frameWithId(0x100), &interface_b_token);
        matched_again_on_interface_b = EchoCorrelator_PopMatch(&correlator, INTERFACE_B, frameWithId(0x100), &interface_b_token);
        matched_on_interface_a = EchoCorrelator_PopMatch(&correlator, INTERFACE_A, frameWithId(0x100), &interface_a_token);

        expect(matched_on_interface_b).toBe(true);
        expect(interface_b_token).toBe(9);
        expect(matched_again_on_interface_b).toBe(false);
        expect(matched_on_interface_a).toBe(true);
        expect(interface_a_token).toBe(7);
    });

    it("misses when nothing was pushed", []() {
        uint8_t token = 0;

        expect(EchoCorrelator_PopMatch(&correlator, INTERFACE_A, frameWithId(0x100), &token)).toBe(false);
    });

    it("evicts the oldest entry when full", []() {
        uint8_t token = 0;
        bool oldest_matched;
        bool next_matched;
        uint8_t i;

        for(i=0; i<ECHO_CORRELATOR_PENDING_MAX + 1; i++) {
            EchoCorrelator_Push(&correlator, INTERFACE_A, i, frameWithId(0x100 + i));
        }

        oldest_matched = EchoCorrelator_PopMatch(&correlator, INTERFACE_A, frameWithId(0x100), &token);
        next_matched = EchoCorrelator_PopMatch(&correlator, INTERFACE_A, frameWithId(0x101), &token);

        expect(oldest_matched).toBe(false);
        expect(next_matched).toBe(true);
        expect(token).toBe(1);
    });
});

static const FrameMessage *frameWithId(uint32_t can_id)
{
    return frameWithPayload(can_id, 0, 0);
}

static const FrameMessage *frameWithPayload(uint32_t can_id, uint8_t first_byte, uint8_t length)
{
    static FrameMessage frame;

    memset(&frame, 0, sizeof(frame));
    frame.can_id = can_id;
    frame.payload_length = length;
    frame.payload[0] = first_byte;

    return &frame;
}
