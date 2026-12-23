#include <cest>

extern "C" {
#include "shared/reconnect_backoff.h"
}

#define INITIAL_DELAY_MS 1000
#define MAX_DELAY_MS 60000
#define PEERS 32
#define PEER_SPACING_US 137
#define QUARTERS 4

static ReconnectBackoff backoff;
static uint32_t delay_ms;
static uint32_t peers_in_quarter[QUARTERS];
static bool out_of_range;

static void takeDelays(uint32_t count);
static void takeFirstDelayOfManyPeers(void);
static bool isWithinHalfOf(uint32_t delay, uint32_t full_delay_ms);

describe("reconnect_backoff", []() {
    beforeEach([]() {
        ReconnectBackoff_Init(&backoff, INITIAL_DELAY_MS, MAX_DELAY_MS);
    });

    it("starts between half and all of the initial delay", []() {
        takeDelays(1);

        expect(isWithinHalfOf(delay_ms, INITIAL_DELAY_MS)).toBe(true);
    });

    it("doubles the delay on each retry", []() {
        takeDelays(3);

        expect(isWithinHalfOf(delay_ms, 4 * INITIAL_DELAY_MS)).toBe(true);
    });

    it("caps the delay at the configured maximum", []() {
        takeDelays(10);

        expect(isWithinHalfOf(delay_ms, MAX_DELAY_MS)).toBe(true);
    });

    it("returns to the initial delay after a reset", []() {
        takeDelays(3);

        ReconnectBackoff_Reset(&backoff);
        takeDelays(1);

        expect(isWithinHalfOf(delay_ms, INITIAL_DELAY_MS)).toBe(true);
    });

    it("spreads peers turned away almost together over the whole range", []() {
        takeFirstDelayOfManyPeers();

        expect(out_of_range).toBe(false);
        expect(peers_in_quarter[0] >= PEERS / 8).toBe(true);
        expect(peers_in_quarter[1] >= PEERS / 8).toBe(true);
        expect(peers_in_quarter[2] >= PEERS / 8).toBe(true);
        expect(peers_in_quarter[3] >= PEERS / 8).toBe(true);
    });
});

static void takeDelays(uint32_t count)
{
    uint32_t i;

    for(i=0; i<count; i++) {
        delay_ms = ReconnectBackoff_NextDelayMs(&backoff, i);
    }
}

static void takeFirstDelayOfManyPeers(void)
{
    uint32_t i;
    uint32_t quarter;

    out_of_range = false;
    for(i=0; i<QUARTERS; i++) {
        peers_in_quarter[i] = 0;
    }
    for(i=0; i<PEERS; i++) {
        ReconnectBackoff_Reset(&backoff);
        delay_ms = ReconnectBackoff_NextDelayMs(&backoff, INITIAL_DELAY_MS + i * PEER_SPACING_US);
        if (!isWithinHalfOf(delay_ms, INITIAL_DELAY_MS)) {
            out_of_range = true;
            return;
        }
        quarter = (delay_ms - INITIAL_DELAY_MS / 2) * QUARTERS / (INITIAL_DELAY_MS / 2 + 1);
        peers_in_quarter[quarter]++;
    }
}

static bool isWithinHalfOf(uint32_t delay, uint32_t full_delay_ms)
{
    return delay >= full_delay_ms / 2 && delay <= full_delay_ms;
}
