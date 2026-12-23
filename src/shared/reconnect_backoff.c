#include "shared/reconnect_backoff.h"

#define BACKOFF_FACTOR 2
#define SCATTER_MULTIPLIER 0x9E3779B97F4A7C15ULL
#define SCATTER_SHIFT 32

static uint32_t scatter(uint32_t delay_ms, uint64_t now_us);

/* ---------- public ---------- */

void ReconnectBackoff_Init(ReconnectBackoff *self, uint32_t initial_delay_ms, uint32_t max_delay_ms)
{
    self->initial_delay_ms = initial_delay_ms;
    self->max_delay_ms = max_delay_ms;
    self->current_delay_ms = initial_delay_ms;
}

void ReconnectBackoff_Reset(ReconnectBackoff *self)
{
    self->current_delay_ms = self->initial_delay_ms;
}

uint32_t ReconnectBackoff_NextDelayMs(ReconnectBackoff *self, uint64_t now_us)
{
    uint32_t delay_ms = scatter(self->current_delay_ms, now_us);

    self->current_delay_ms *= BACKOFF_FACTOR;
    if (self->current_delay_ms > self->max_delay_ms) {
        self->current_delay_ms = self->max_delay_ms;
    }

    return delay_ms;
}

/* ---------- private ---------- */

static uint32_t scatter(uint32_t delay_ms, uint64_t now_us)
{
    uint32_t scattered = (uint32_t)((now_us * SCATTER_MULTIPLIER) >> SCATTER_SHIFT);
    uint32_t spread_ms = delay_ms / 2;

    return delay_ms - scattered % (spread_ms + 1);
}
