#include "platform/linux/clock/clock.h"

#include <sys/time.h>

#include <esp_timer.h>

#define NANOSECONDS_PER_MICROSECOND 1000ULL
#define MICROSECONDS_PER_SECOND 1000000ULL

/* ---------- public ---------- */

uint64_t Clock_MonotonicNs(void)
{
    return Clock_MonotonicUs() * NANOSECONDS_PER_MICROSECOND;
}

uint64_t Clock_MonotonicUs(void)
{
    return (uint64_t)esp_timer_get_time();
}

uint64_t Clock_RealtimeUs(void)
{
    struct timeval now;

    gettimeofday(&now, NULL);

    return (uint64_t)now.tv_sec * MICROSECONDS_PER_SECOND + (uint64_t)now.tv_usec;
}
