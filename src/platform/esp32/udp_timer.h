#pragma once

#include <stdint.h>

/*
 * ngtcp2's expiry for the main loop. There is no timerfd here: the QUIC
 * endpoint records the deadline and the loop bounds its wait with it.
 */
uint64_t UdpTimer_ExpiryNs(void);
