#include "platform/linux/quic/quic_udp_receiver.h"

#include <inttypes.h>
#include <string.h>

#include "platform/linux/shared/log.h"

#define KERNEL_BUFFER_OVERHEAD_FACTOR 2
#define BYTES_PER_KIB 1024

static void captureDropped(QuicUdpReceiver *self, int32_t udp_fd, struct msghdr *message);
static void warnDropped(int32_t udp_fd);
static uint32_t grantedBufferBytes(int32_t udp_fd);

/* ---------- public ---------- */

void QuicUdpReceiver_Watch(QuicUdpReceiver *self, int32_t udp_fd)
{
    int32_t buffer_bytes = QUIC_UDP_SOCKET_BUFFER_BYTES;
    int32_t report_drops = 1;

    self->dropped = 0;
    setsockopt(udp_fd, SOL_SOCKET, SO_RCVBUF, &buffer_bytes, sizeof(buffer_bytes));
    setsockopt(udp_fd, SOL_SOCKET, SO_RXQ_OVFL, &report_drops, sizeof(report_drops));
}

ssize_t QuicUdpReceiver_Receive(QuicUdpReceiver *self, int32_t udp_fd, uint8_t *packet, size_t packet_size)
{
    struct sockaddr_storage address;
    socklen_t address_length;

    return QuicUdpReceiver_ReceiveFrom(self, udp_fd, packet, packet_size, &address, &address_length);
}

ssize_t QuicUdpReceiver_ReceiveFrom(
    QuicUdpReceiver *self,
    int32_t udp_fd,
    uint8_t *packet,
    size_t packet_size,
    struct sockaddr_storage *address,
    socklen_t *address_length
)
{
    uint8_t control_buffer[CMSG_SPACE(sizeof(uint32_t))];
    struct iovec io_vector = { packet, packet_size };
    struct msghdr message;
    ssize_t bytes_received;

    memset(&message, 0, sizeof(message));
    message.msg_name = address;
    message.msg_namelen = sizeof(*address);
    message.msg_iov = &io_vector;
    message.msg_iovlen = 1;
    message.msg_control = control_buffer;
    message.msg_controllen = sizeof(control_buffer);

    bytes_received = recvmsg(udp_fd, &message, 0);
    if (bytes_received > 0) {
        *address_length = message.msg_namelen;
        captureDropped(self, udp_fd, &message);
    }

    return bytes_received;
}

uint32_t QuicUdpReceiver_Dropped(const QuicUdpReceiver *self)
{
    return self->dropped;
}

/* ---------- private ---------- */

static void captureDropped(QuicUdpReceiver *self, int32_t udp_fd, struct msghdr *message)
{
    struct cmsghdr *control_message;

    for(control_message=CMSG_FIRSTHDR(message); control_message!=NULL; control_message=CMSG_NXTHDR(message, control_message)) {
        if (control_message->cmsg_level == SOL_SOCKET && control_message->cmsg_type == SO_RXQ_OVFL) {
            memcpy(&self->dropped, CMSG_DATA(control_message), sizeof(self->dropped));
        }
    }

    if (self->warned || self->dropped == 0) {
        return;
    }
    self->warned = true;
    warnDropped(udp_fd);
}

static void warnDropped(int32_t udp_fd)
{
    uint32_t granted_bytes = grantedBufferBytes(udp_fd);

    if (granted_bytes >= QUIC_UDP_SOCKET_BUFFER_BYTES) {
        LOG_WARN("the kernel is dropping QUIC packets: they arrive faster than this process reads them");
        return;
    }

    LOG_WARN(
        "the kernel is dropping QUIC packets: it granted a %" PRIu32 " KiB receive buffer of the %d KiB requested; "
        "raise the sysctl net.core.rmem_max to %d and restart this process",
        granted_bytes / BYTES_PER_KIB,
        QUIC_UDP_SOCKET_BUFFER_BYTES / BYTES_PER_KIB,
        QUIC_UDP_SOCKET_BUFFER_BYTES
    );
}

/* The kernel reports twice the size it granted, to count its own overhead. */
static uint32_t grantedBufferBytes(int32_t udp_fd)
{
    int32_t reported_bytes = 0;
    socklen_t size = sizeof(reported_bytes);

    getsockopt(udp_fd, SOL_SOCKET, SO_RCVBUF, &reported_bytes, &size);

    return (uint32_t)reported_bytes / KERNEL_BUFFER_OVERHEAD_FACTOR;
}
