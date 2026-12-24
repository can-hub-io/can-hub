#include "platform/linux/quic/quic_udp_endpoint.h"

#include <fcntl.h>
#include <string.h>
#include <unistd.h>

#include <lwip/sockets.h>

#include "platform/esp32/udp_timer.h"

#define NO_DESCRIPTOR (-1)

static uint64_t timer_expiry_ns = UINT64_MAX;

static int32_t openSocket(QuicUdpEndpoint *self);

/* ---------- public ---------- */

uint64_t UdpTimer_ExpiryNs(void)
{
    return timer_expiry_ns;
}

bool QuicUdpEndpoint_Open(QuicUdpEndpoint *self)
{
    memset(self, 0, sizeof(*self));
    self->timer_fd = NO_DESCRIPTOR;
    self->udp_fd = openSocket(self);

    return self->udp_fd >= 0;
}

void QuicUdpEndpoint_Close(QuicUdpEndpoint *self)
{
    if (self->udp_fd >= 0) {
        close(self->udp_fd);
    }
    self->udp_fd = NO_DESCRIPTOR;
}

bool QuicUdpEndpoint_ReopenSocket(QuicUdpEndpoint *self)
{
    QuicUdpEndpoint_Close(self);
    self->udp_fd = openSocket(self);
    self->local_address_length = 0;
    self->remote_address_length = 0;

    return self->udp_fd >= 0;
}

void QuicUdpEndpoint_AddressHints(const QuicUdpEndpoint *self, struct addrinfo *hints)
{
    memset(hints, 0, sizeof(*hints));
    hints->ai_family = self->address_family;
    hints->ai_socktype = SOCK_DGRAM;
}

bool QuicUdpEndpoint_ConnectTo(QuicUdpEndpoint *self, const struct addrinfo *addresses)
{
    if (addresses == NULL || connect(self->udp_fd, addresses->ai_addr, addresses->ai_addrlen) < 0) {
        return false;
    }
    memcpy(&self->remote_address, addresses->ai_addr, addresses->ai_addrlen);
    self->remote_address_length = addresses->ai_addrlen;
    self->local_address_length = sizeof(self->local_address);
    getsockname(self->udp_fd, (struct sockaddr *)&self->local_address, &self->local_address_length);

    return true;
}

ssize_t QuicUdpEndpoint_Send(QuicUdpEndpoint *self, const uint8_t *data, size_t size)
{
    return send(self->udp_fd, data, size, 0);
}

void QuicUdpEndpoint_SendSegmented(QuicUdpEndpoint *self, const uint8_t *data, size_t size, size_t segment_size)
{
    size_t offset;
    size_t remaining;

    for(offset=0; offset<size; offset+=segment_size) {
        remaining = size - offset;
        QuicUdpEndpoint_Send(self, data + offset, remaining < segment_size ? remaining : segment_size);
    }
}

ssize_t QuicUdpEndpoint_Receive(QuicUdpEndpoint *self, uint8_t *buffer, size_t buffer_size)
{
    return recv(self->udp_fd, buffer, buffer_size, 0);
}

void QuicUdpEndpoint_MakePath(QuicUdpEndpoint *self, ngtcp2_path *path)
{
    path->local.addr = (ngtcp2_sockaddr *)&self->local_address;
    path->local.addrlen = self->local_address_length;
    path->remote.addr = (ngtcp2_sockaddr *)&self->remote_address;
    path->remote.addrlen = self->remote_address_length;
    path->user_data = NULL;
}

void QuicUdpEndpoint_ArmTimerAt(QuicUdpEndpoint *self, uint64_t expiry_ns)
{
    (void)self;
    timer_expiry_ns = expiry_ns;
}

void QuicUdpEndpoint_DisarmTimer(QuicUdpEndpoint *self)
{
    (void)self;
    timer_expiry_ns = UINT64_MAX;
}

void QuicUdpEndpoint_ClearTimerEvent(QuicUdpEndpoint *self)
{
    QuicUdpEndpoint_DisarmTimer(self);
}

/* ---------- private ---------- */

static int32_t openSocket(QuicUdpEndpoint *self)
{
    int32_t fd;

    self->address_family = AF_INET;
    fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd >= 0) {
        fcntl(fd, F_SETFL, O_NONBLOCK);
    }

    return fd;
}
