#include "platform/windows/tcp/tcp_client_transport.h"

#include <stdio.h>
#include <string.h>

#include <winsock2.h>
#include <ws2tcpip.h>

#include "platform/linux/clock/clock.h"
#include "platform/linux/shared/tcp_keepalive.h"
#include "protocol/message_header.h"

static bool portConnect(void *context);
static void portDisconnect(void *context);
static bool portSendControl(void *context, const uint8_t *data, size_t size);
static bool portSendFrame(void *context, uint8_t channel, const uint8_t *data, size_t size);
static void portSetChannelMode(void *context, uint8_t channel, bool reliable);
static void initTransportBase(TcpClientTransport *self, const TransportEvents *events);
static bool connectTcp(TcpClientTransport *self, int32_t *connected_fd);
static bool dispatchMessage(void *context, const uint8_t *message, size_t size);
static void closeConnection(TcpClientTransport *self, bool notify);

/* ---------- public ---------- */

bool TcpClientTransport_Init(
    TcpClientTransport *self,
    const char *host,
    const char *port,
    const TransportEvents *events
)
{
    initTransportBase(self, events);
    snprintf(self->host, TCP_HOST_MAX, "%s", host);
    snprintf(self->port_text, TCP_PORT_TEXT_MAX, "%s", port);

    return true;
}

bool TcpClientTransport_InitUnix(TcpClientTransport *self, const char *socket_path, const TransportEvents *events)
{
    (void)self;
    (void)socket_path;
    (void)events;

    return false;
}

TransportPort *TcpClientTransport_Port(TcpClientTransport *self)
{
    return &self->port;
}

int32_t TcpClientTransport_Fd(const TcpClientTransport *self)
{
    return self->channel.fd;
}

bool TcpClientTransport_WantsWritable(const TcpClientTransport *self)
{
    return self->connecting || TcpChannel_HasPendingTx(&self->channel);
}

void TcpClientTransport_OnReadable(TcpClientTransport *self)
{
    MessageSink sink = { self, dispatchMessage };

    if (!TcpChannel_IsBound(&self->channel)) {
        return;
    }

    if (!TcpChannel_Receive(&self->channel, &sink)) {
        closeConnection(self, true);
    }
}

void TcpClientTransport_OnWritable(TcpClientTransport *self)
{
    int32_t socket_error = 0;
    int error_length = sizeof(socket_error);

    if (!TcpChannel_IsBound(&self->channel)) {
        return;
    }

    if (self->connecting) {
        getsockopt((SOCKET)self->channel.fd, SOL_SOCKET, SO_ERROR, (char *)&socket_error, &error_length);
        if (socket_error != 0) {
            closeConnection(self, true);
            return;
        }

        self->connecting = false;
        self->connected = true;
        self->events.on_connected(self->events.context);
        return;
    }

    if (!TcpChannel_Flush(&self->channel)) {
        closeConnection(self, true);
    }
}

/* ---------- private: transport port ---------- */

static bool portConnect(void *context)
{
    TcpClientTransport *self = context;
    int32_t connected_fd;

    if (TcpChannel_IsBound(&self->channel)) {
        return true;
    }

    if (!connectTcp(self, &connected_fd)) {
        return false;
    }

    TcpChannel_Bind(&self->channel, connected_fd);
    self->connecting = true;

    return true;
}

static void portDisconnect(void *context)
{
    TcpClientTransport *self = context;

    closeConnection(self, false);
}

static bool portSendControl(void *context, const uint8_t *data, size_t size)
{
    TcpClientTransport *self = context;

    if (!self->connected) {
        return false;
    }
    if (!TcpChannel_Queue(&self->channel, data, size)) {
        return false;
    }
    if (!TcpChannel_Flush(&self->channel)) {
        closeConnection(self, true);
        return false;
    }

    return true;
}

static bool portSendFrame(void *context, uint8_t channel, const uint8_t *data, size_t size)
{
    TcpClientTransport *self = context;

    (void)channel;

    if (!self->connected) {
        return false;
    }
    if (TcpChannel_FreeTxSpace(&self->channel) < size) {
        return false;
    }

    return portSendControl(context, data, size);
}

static void portSetChannelMode(void *context, uint8_t channel, bool reliable)
{
    (void)context;
    (void)channel;
    (void)reliable;
}

/* ---------- private ---------- */

static void initTransportBase(TcpClientTransport *self, const TransportEvents *events)
{
    memset(self, 0, sizeof(*self));
    self->port.context = self;
    self->port.connect = portConnect;
    self->port.disconnect = portDisconnect;
    self->port.send_control = portSendControl;
    self->port.send_frame = portSendFrame;
    self->port.set_channel_mode = portSetChannelMode;
    self->events = *events;
    TcpChannel_Unbind(&self->channel);
}

static bool connectTcp(TcpClientTransport *self, int32_t *connected_fd)
{
    struct addrinfo hints;
    struct addrinfo *resolved;
    SOCKET tcp_socket;
    u_long nonblocking = 1;
    int connect_result;

    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(self->host, self->port_text, &hints, &resolved) != 0) {
        return false;
    }

    tcp_socket = socket(resolved->ai_family, resolved->ai_socktype, 0);
    if (tcp_socket == INVALID_SOCKET) {
        freeaddrinfo(resolved);
        return false;
    }
    ioctlsocket(tcp_socket, FIONBIO, &nonblocking);
    TcpKeepalive_Enable((int32_t)tcp_socket);

    connect_result = connect(tcp_socket, resolved->ai_addr, (int)resolved->ai_addrlen);
    freeaddrinfo(resolved);
    if (connect_result != 0 && WSAGetLastError() != WSAEWOULDBLOCK) {
        closesocket(tcp_socket);
        return false;
    }

    *connected_fd = (int32_t)tcp_socket;

    return true;
}

static bool dispatchMessage(void *context, const uint8_t *message, size_t size)
{
    TcpClientTransport *self = context;
    MessageHeader header;

    MessageHeader_Decode(&header, message, size);
    if (header.type == kMESSAGE_TYPE_FRAME) {
        self->events.on_frame(self->events.context, message, size);
    } else {
        self->events.on_control(self->events.context, message, size, Clock_MonotonicUs());
    }

    return true;
}

static void closeConnection(TcpClientTransport *self, bool notify)
{
    if (!TcpChannel_IsBound(&self->channel)) {
        return;
    }

    closesocket((SOCKET)self->channel.fd);
    TcpChannel_Unbind(&self->channel);
    self->connecting = false;
    self->connected = false;

    if (notify) {
        self->events.on_disconnected(self->events.context, Clock_MonotonicUs());
    }
}
