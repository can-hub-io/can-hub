#include "platform/linux/socketcan/socketcan_adapter.h"

#include "platform/linux/socketcan/can_netlink.h"
#include "platform/linux/socketcan/capture_time.h"

#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <linux/can.h>
#include <linux/can/error.h>
#include <linux/can/raw.h>
#include <net/if.h>
#include <sys/ioctl.h>
#include <sys/socket.h>

#define RECEIVE_BUFFER_BYTES (1024 * 1024)

static bool portWriteFrame(void *context, uint8_t interface_index, const FrameMessage *frame);
static bool portConfigure(void *context, uint8_t interface_index, const InterfaceSettings *requested, char *detail);
static bool portQuery(void *context, uint8_t interface_index, InterfaceSettings *effective);
static uint32_t portBitrate(void *context, uint8_t interface_index);
static bool writeClassicFrame(int32_t can_fd, const FrameMessage *frame);
static bool writeFdFrame(int32_t can_fd, const FrameMessage *frame);
static int32_t openCanSocket(const char *interface_name, bool receive_own_messages);
static void classicToMessage(const struct can_frame *classic, FrameMessage *frame);
static void fdToMessage(const struct canfd_frame *fd_frame, FrameMessage *frame);

/* ---------- public ---------- */

bool SocketCanAdapter_Open(SocketCanAdapter *self, const RegisterMessage *registration, bool receive_own_messages)
{
    uint8_t i;

    memset(self, 0, sizeof(*self));
    self->port.context = self;
    self->port.write_frame = portWriteFrame;
    self->port.configure = portConfigure;
    self->port.query = portQuery;
    self->port.bitrate = portBitrate;
    self->interface_count = registration->interface_count;

    for(i=0; i<self->interface_count; i++) {
        snprintf(self->interface_names[i], REGISTER_INTERFACE_NAME_SIZE, "%s", registration->interface_names[i]);
        self->can_fds[i] = openCanSocket(registration->interface_names[i], receive_own_messages);
        if (self->can_fds[i] < 0) {
            SocketCanAdapter_Close(self);
            return false;
        }
    }

    return true;
}

uint16_t SocketCanAdapter_FdInterfaces(const SocketCanAdapter *self)
{
    struct ifreq interface_request;
    uint16_t fd_interfaces = 0;
    uint8_t i;

    for(i=0; i<self->interface_count; i++) {
        memset(&interface_request, 0, sizeof(interface_request));
        snprintf(interface_request.ifr_name, IFNAMSIZ, "%s", self->interface_names[i]);
        if (ioctl(self->can_fds[i], SIOCGIFMTU, &interface_request) == 0 && interface_request.ifr_mtu == CANFD_MTU) {
            fd_interfaces |= (uint16_t)(1u << i);
        }
    }

    return fd_interfaces;
}

void SocketCanAdapter_Close(SocketCanAdapter *self)
{
    uint8_t i;

    for(i=0; i<self->interface_count; i++) {
        if (self->can_fds[i] >= 0) {
            close(self->can_fds[i]);
            self->can_fds[i] = -1;
        }
    }
}

CanPort *SocketCanAdapter_Port(SocketCanAdapter *self)
{
    return &self->port;
}

void SocketCanAdapter_SetPaceRate(SocketCanAdapter *self, uint32_t pace_rate)
{
    self->pace_rate_override = pace_rate;
}

bool SocketCanAdapter_ReceiveErrorFrames(SocketCanAdapter *self)
{
    uint32_t error_mask = CAN_ERR_MASK;
    uint8_t i;

    for(i=0; i<self->interface_count; i++) {
        if (setsockopt(self->can_fds[i], SOL_CAN_RAW, CAN_RAW_ERR_FILTER, &error_mask, sizeof(error_mask)) < 0) {
            return false;
        }
    }

    return true;
}

int32_t SocketCanAdapter_Fd(const SocketCanAdapter *self, uint8_t interface_index)
{
    return self->can_fds[interface_index];
}

bool SocketCanAdapter_ReadFrame(SocketCanAdapter *self, uint8_t interface_index, FrameMessage *frame)
{
    struct canfd_frame fd_frame;
    struct iovec frame_vector = { &fd_frame, sizeof(fd_frame) };
    _Alignas(struct cmsghdr) uint8_t control[CAPTURE_TIME_CONTROL_SIZE];
    struct msghdr message;
    ssize_t bytes_received;

    memset(&message, 0, sizeof(message));
    message.msg_iov = &frame_vector;
    message.msg_iovlen = 1;
    message.msg_control = control;
    message.msg_controllen = sizeof(control);

    bytes_received = recvmsg(self->can_fds[interface_index], &message, 0);
    if (bytes_received == (ssize_t)CAN_MTU) {
        classicToMessage((const struct can_frame *)&fd_frame, frame);
    } else if (bytes_received == (ssize_t)CANFD_MTU) {
        fdToMessage(&fd_frame, frame);
    } else {
        return false;
    }

    frame->route_flags = (message.msg_flags & MSG_CONFIRM) ? FRAME_ROUTE_FLAG_ECHO : 0;
    frame->timestamp_us = CaptureTime_ReceivedUs(&message);

    return true;
}

/* ---------- private ---------- */

static bool portWriteFrame(void *context, uint8_t interface_index, const FrameMessage *frame)
{
    SocketCanAdapter *self = context;

    if (interface_index >= self->interface_count) {
        return false;
    }

    if (frame->frame_flags & FRAME_FLAG_FD) {
        return writeFdFrame(self->can_fds[interface_index], frame);
    }

    return writeClassicFrame(self->can_fds[interface_index], frame);
}

static bool portConfigure(void *context, uint8_t interface_index, const InterfaceSettings *requested, char *detail)
{
    SocketCanAdapter *self = context;

    if (interface_index >= self->interface_count) {
        return false;
    }

    return CanNetlink_Apply(self->interface_names[interface_index], requested, detail);
}

static bool portQuery(void *context, uint8_t interface_index, InterfaceSettings *effective)
{
    SocketCanAdapter *self = context;

    if (interface_index >= self->interface_count) {
        return false;
    }

    return CanNetlink_Query(self->interface_names[interface_index], effective);
}

static uint32_t portBitrate(void *context, uint8_t interface_index)
{
    SocketCanAdapter *self = context;

    if (interface_index >= self->interface_count) {
        return 0;
    }
    if (self->pace_rate_override != 0) {
        return self->pace_rate_override;
    }

    return CanNetlink_GetBitrate(self->interface_names[interface_index]);
}

static bool writeClassicFrame(int32_t can_fd, const FrameMessage *frame)
{
    struct can_frame classic;

    memset(&classic, 0, sizeof(classic));
    classic.can_id = frame->can_id;
    classic.can_dlc = frame->payload_length;
    memcpy(classic.data, frame->payload, frame->payload_length);

    return write(can_fd, &classic, CAN_MTU) == (ssize_t)CAN_MTU;
}

static bool writeFdFrame(int32_t can_fd, const FrameMessage *frame)
{
    struct canfd_frame fd_frame;

    memset(&fd_frame, 0, sizeof(fd_frame));
    fd_frame.can_id = frame->can_id;
    fd_frame.len = frame->payload_length;
    if (frame->frame_flags & FRAME_FLAG_BRS) {
        fd_frame.flags |= CANFD_BRS;
    }
    memcpy(fd_frame.data, frame->payload, frame->payload_length);

    return write(can_fd, &fd_frame, CANFD_MTU) == (ssize_t)CANFD_MTU;
}

static int32_t openCanSocket(const char *interface_name, bool receive_own_messages)
{
    struct sockaddr_can address;
    struct ifreq interface_request;
    int32_t receive_buffer_bytes = RECEIVE_BUFFER_BYTES;
    int32_t fd_frames_enabled = 1;
    int32_t receive_own_messages_enabled = receive_own_messages ? 1 : 0;
    int32_t can_fd;

    can_fd = socket(PF_CAN, SOCK_RAW | SOCK_NONBLOCK, CAN_RAW);
    if (can_fd < 0) {
        return -1;
    }

    snprintf(interface_request.ifr_name, IFNAMSIZ, "%s", interface_name);
    if (ioctl(can_fd, SIOCGIFINDEX, &interface_request) < 0) {
        close(can_fd);
        return -1;
    }

    setsockopt(can_fd, SOL_SOCKET, SO_RCVBUF, &receive_buffer_bytes, sizeof(receive_buffer_bytes));
    setsockopt(can_fd, SOL_CAN_RAW, CAN_RAW_FD_FRAMES, &fd_frames_enabled, sizeof(fd_frames_enabled));
    setsockopt(can_fd, SOL_CAN_RAW, CAN_RAW_RECV_OWN_MSGS, &receive_own_messages_enabled, sizeof(receive_own_messages_enabled));
    CaptureTime_Enable(can_fd);

    memset(&address, 0, sizeof(address));
    address.can_family = AF_CAN;
    address.can_ifindex = interface_request.ifr_ifindex;
    if (bind(can_fd, (struct sockaddr *)&address, sizeof(address)) < 0) {
        close(can_fd);
        return -1;
    }

    return can_fd;
}

static void classicToMessage(const struct can_frame *classic, FrameMessage *frame)
{
    frame->can_id = classic->can_id;
    frame->payload_length = classic->can_dlc;
    frame->frame_flags = 0;
    frame->channel = 0;
    memcpy(frame->payload, classic->data, classic->can_dlc);
}

static void fdToMessage(const struct canfd_frame *fd_frame, FrameMessage *frame)
{
    frame->can_id = fd_frame->can_id;
    frame->payload_length = fd_frame->len;
    frame->frame_flags = FRAME_FLAG_FD;
    if (fd_frame->flags & CANFD_BRS) {
        frame->frame_flags |= FRAME_FLAG_BRS;
    }
    frame->channel = 0;
    memcpy(frame->payload, fd_frame->data, fd_frame->len);
}
