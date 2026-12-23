#include "platform/linux/socketcan/capture_time.h"

#include "platform/linux/clock/clock.h"

#include <string.h>

#include <sys/time.h>

#define MICROSECONDS_PER_SECOND 1000000ULL

/* ---------- public ---------- */

bool CaptureTime_Enable(int32_t fd)
{
    int32_t enabled = 1;

    return setsockopt(fd, SOL_SOCKET, SO_TIMESTAMP, &enabled, sizeof(enabled)) == 0;
}

uint64_t CaptureTime_ReceivedUs(struct msghdr *message)
{
    struct cmsghdr *control;
    struct timeval received_at;

    for(control=CMSG_FIRSTHDR(message); control!=NULL; control=CMSG_NXTHDR(message, control)) {
        if (control->cmsg_level != SOL_SOCKET || control->cmsg_type != SCM_TIMESTAMP) {
            continue;
        }
        memcpy(&received_at, CMSG_DATA(control), sizeof(received_at));
        return (uint64_t)received_at.tv_sec * MICROSECONDS_PER_SECOND + (uint64_t)received_at.tv_usec;
    }

    return Clock_RealtimeUs();
}
