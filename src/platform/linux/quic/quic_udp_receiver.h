#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <sys/socket.h>
#include <sys/types.h>

#define QUIC_UDP_SOCKET_BUFFER_BYTES (4 * 1024 * 1024)

/*
 * Reads a QUIC UDP socket and tracks what the kernel dropped because its
 * receive buffer was full. The first drop logs one warning that says how to
 * raise the limit; a later socket of the same receiver does not repeat it.
 */
typedef struct {
    uint32_t dropped;
    bool warned;
} QuicUdpReceiver;

void QuicUdpReceiver_Watch(QuicUdpReceiver *self, int32_t udp_fd);
ssize_t QuicUdpReceiver_Receive(QuicUdpReceiver *self, int32_t udp_fd, uint8_t *packet, size_t packet_size);
ssize_t QuicUdpReceiver_ReceiveFrom(
    QuicUdpReceiver *self,
    int32_t udp_fd,
    uint8_t *packet,
    size_t packet_size,
    struct sockaddr_storage *address,
    socklen_t *address_length
);
uint32_t QuicUdpReceiver_Dropped(const QuicUdpReceiver *self);
