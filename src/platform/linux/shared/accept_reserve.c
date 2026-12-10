#define _GNU_SOURCE

#include "platform/linux/shared/accept_reserve.h"

#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <unistd.h>

#include "platform/linux/shared/log.h"

#define NO_RESERVE (-1)
#define RESERVE_PATH "/dev/null"

static int32_t reserve_fd = NO_RESERVE;
static bool shedding = false;

static void holdReserve(void);
static bool isDescriptorExhaustion(int32_t error);
static bool shedPendingConnection(int32_t listen_fd);

int32_t AcceptReserve_Accept(int32_t listen_fd, struct sockaddr *remote, socklen_t *remote_size)
{
    int32_t peer_fd;

    holdReserve();
    for (;;) {
        peer_fd = accept4(listen_fd, remote, remote_size, SOCK_NONBLOCK);
        if (peer_fd >= 0) {
            shedding = false;
            return peer_fd;
        }
        if (!isDescriptorExhaustion(errno)) {
            return peer_fd;
        }
        if (!shedPendingConnection(listen_fd)) {
            return peer_fd;
        }
    }
}

static void holdReserve(void)
{
    if (reserve_fd != NO_RESERVE) {
        return;
    }
    reserve_fd = open(RESERVE_PATH, O_RDONLY | O_CLOEXEC);
}

static bool isDescriptorExhaustion(int32_t error)
{
    return error == EMFILE || error == ENFILE;
}

static bool shedPendingConnection(int32_t listen_fd)
{
    int32_t shed_fd;

    if (reserve_fd == NO_RESERVE) {
        return false;
    }
    close(reserve_fd);
    reserve_fd = NO_RESERVE;
    shed_fd = accept4(listen_fd, NULL, NULL, SOCK_NONBLOCK);
    if (shed_fd >= 0) {
        close(shed_fd);
    }
    holdReserve();
    if (shed_fd < 0) {
        return false;
    }
    if (!shedding) {
        LOG_WARN("out of file descriptors: refusing new connections until some close");
        shedding = true;
    }
    return true;
}
