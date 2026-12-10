#pragma once

#include <stdint.h>

#include <sys/socket.h>

int32_t AcceptReserve_Accept(int32_t listen_fd, struct sockaddr *remote, socklen_t *remote_size);
