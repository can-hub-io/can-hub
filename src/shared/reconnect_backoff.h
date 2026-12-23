#pragma once

#include <stdint.h>

#define RECONNECT_DEFAULT_INITIAL_DELAY_MS 1000
#define RECONNECT_DEFAULT_MAX_DELAY_MS 60000

typedef struct {
    uint32_t initial_delay_ms;
    uint32_t max_delay_ms;
    uint32_t current_delay_ms;
} ReconnectBackoff;

void ReconnectBackoff_Init(ReconnectBackoff *self, uint32_t initial_delay_ms, uint32_t max_delay_ms);
void ReconnectBackoff_Reset(ReconnectBackoff *self);

/*
 * Scattered between half and all of the current delay, so peers a hub turned
 * away at the same moment do not all return at the same moment. now_us, in
 * microseconds, is what tells them apart.
 */
uint32_t ReconnectBackoff_NextDelayMs(ReconnectBackoff *self, uint64_t now_us);
