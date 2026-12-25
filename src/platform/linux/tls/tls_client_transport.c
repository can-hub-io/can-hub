#include "platform/linux/tls/tls_client_transport.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>

#include "platform/linux/clock/clock.h"
#include "platform/linux/shared/host_resolver.h"
#include "platform/linux/shared/log.h"
#include "platform/linux/shared/tcp_keepalive.h"
#include "protocol/message_header.h"

#define TLS_CLIENT_READ_CHUNK_SIZE 4096

static bool portConnect(void *context);
static void portDisconnect(void *context);
static bool portSendControl(void *context, const uint8_t *data, size_t size);
static bool portSendFrame(void *context, uint8_t channel, const uint8_t *data, size_t size);
static void portSetChannelMode(void *context, uint8_t channel, bool reliable);
static bool flushBacklog(TlsClientTransport *self);
static bool resolveHost(TlsClientTransport *self);
static void connectResolvedHost(TlsClientTransport *self);
static int32_t connectFirstAddress(const struct addrinfo *addresses);
static bool startHandshake(TlsClientTransport *self, int32_t connected_fd);
static void pumpHandshake(TlsClientTransport *self);
static void announceWhenEstablished(TlsClientTransport *self);
static bool pumpCiphertextOut(TlsClientTransport *self);
static bool pumpCiphertextIn(TlsClientTransport *self);
static bool feedChannel(TlsClientTransport *self, const uint8_t *data, size_t size);
static bool dispatchMessage(void *context, const uint8_t *message, size_t size);
static void closeConnection(TlsClientTransport *self, bool notify);
static void sendPendingRecords(TlsClientTransport *self);

static const char *cipherSuiteOrUnknown(const char *name);

/* ---------- public ---------- */

bool TlsClientTransport_Init(
    TlsClientTransport *self,
    const char *host,
    const char *port,
    const TransportEvents *events,
    const TlsClientSecurityConfig *security_config
)
{
    memset(self, 0, sizeof(*self));
    self->port.context = self;
    self->port.connect = portConnect;
    self->port.disconnect = portDisconnect;
    self->port.send_control = portSendControl;
    self->port.send_frame = portSendFrame;
    self->port.set_channel_mode = portSetChannelMode;
    self->events = *events;
    snprintf(self->host, TLS_CLIENT_HOST_MAX, "%s", host);
    snprintf(self->port_text, TLS_CLIENT_PORT_TEXT_MAX, "%s", port);
    TlsChannel_Reset(&self->channel);
    self->fd = TLS_CHANNEL_NO_SOCKET;

    return TlsClientSecurity_Init(&self->security, security_config);
}

TransportPort *TlsClientTransport_Port(TlsClientTransport *self)
{
    return &self->port;
}

const HostResolver *TlsClientTransport_Resolver(const TlsClientTransport *self)
{
    return &self->resolver;
}

int32_t TlsClientTransport_Fd(const TlsClientTransport *self)
{
    if (HostResolver_IsPending(&self->resolver)) {
        return HostResolver_Fd(&self->resolver);
    }

    return self->fd;
}

uint32_t TlsClientTransport_FdGeneration(const TlsClientTransport *self)
{
    return self->fd_generation;
}

bool TlsClientTransport_WantsWritable(const TlsClientTransport *self)
{
    if (!TlsChannel_IsBound(&self->channel)) {
        return false;
    }

    return self->connecting || TlsChannel_WantsWrite(&self->channel);
}

void TlsClientTransport_Cork(TlsClientTransport *self)
{
    self->corked = true;
}

void TlsClientTransport_Uncork(TlsClientTransport *self)
{
    self->corked = false;
    if (self->announced) {
        flushBacklog(self);
    }
}

void TlsClientTransport_OnReadable(TlsClientTransport *self)
{
    if (HostResolver_IsPending(&self->resolver)) {
        connectResolvedHost(self);
        return;
    }
    if (!TlsChannel_IsBound(&self->channel)) {
        return;
    }

    if (!pumpCiphertextIn(self)) {
        closeConnection(self, true);
        return;
    }
    if (!TlsChannel_IsBound(&self->channel)) {
        return;
    }
    if (!pumpCiphertextOut(self)) {
        closeConnection(self, true);
        return;
    }
    announceWhenEstablished(self);
}

void TlsClientTransport_OnWritable(TlsClientTransport *self)
{
    int32_t socket_error = 0;
    socklen_t error_length = sizeof(socket_error);

    if (!TlsChannel_IsBound(&self->channel)) {
        return;
    }

    if (self->connecting) {
        getsockopt(self->fd, SOL_SOCKET, SO_ERROR, &socket_error, &error_length);
        if (socket_error != 0) {
            closeConnection(self, true);
            return;
        }

        self->connecting = false;
        pumpHandshake(self);
        return;
    }

    if (!pumpCiphertextOut(self)) {
        closeConnection(self, true);
        return;
    }
    announceWhenEstablished(self);
}

/* ---------- private: transport port ---------- */

static bool portConnect(void *context)
{
    TlsClientTransport *self = context;

    if (TlsChannel_IsBound(&self->channel) || HostResolver_IsPending(&self->resolver)) {
        return true;
    }

    return resolveHost(self);
}

static void portDisconnect(void *context)
{
    TlsClientTransport *self = context;

    HostResolver_Release(&self->resolver);
    closeConnection(self, false);
}

static bool portSendControl(void *context, const uint8_t *data, size_t size)
{
    TlsClientTransport *self = context;

    if (!self->announced) {
        return false;
    }
    if (!TlsChannel_Queue(&self->channel, data, size)) {
        return false;
    }
    return flushBacklog(self);
}

static bool portSendFrame(void *context, uint8_t channel, const uint8_t *data, size_t size)
{
    TlsClientTransport *self = context;

    (void)channel;

    if (!self->announced) {
        return false;
    }
    if (TlsChannel_FreeTxSpace(&self->channel) < size) {
        return false;
    }
    if (!self->corked) {
        return portSendControl(context, data, size);
    }

    TlsChannel_Queue(&self->channel, data, size);
    if (TlsChannel_FreeTxSpace(&self->channel) < TLS_CHANNEL_CORKED_SPACE_MIN) {
        return flushBacklog(self);
    }

    return true;
}

static void portSetChannelMode(void *context, uint8_t channel, bool reliable)
{
    (void)context;
    (void)channel;
    (void)reliable;
}

/* ---------- private ---------- */

static bool flushBacklog(TlsClientTransport *self)
{
    if (!pumpCiphertextOut(self)) {
        closeConnection(self, true);
        return false;
    }

    return true;
}

static bool resolveHost(TlsClientTransport *self)
{
    struct addrinfo hints;

    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    self->fd_generation++;

    return HostResolver_Start(&self->resolver, self->host, self->port_text, &hints);
}

static void connectResolvedHost(TlsClientTransport *self)
{
    const struct addrinfo *addresses;
    int32_t tcp_fd;

    if (!HostResolver_IsFinished(&self->resolver)) {
        return;
    }

    addresses = HostResolver_Addresses(&self->resolver);
    tcp_fd = connectFirstAddress(addresses);
    HostResolver_Release(&self->resolver);
    if (tcp_fd < 0 || !startHandshake(self, tcp_fd)) {
        self->events.on_disconnected(self->events.context, Clock_MonotonicUs());
    }
}

static int32_t connectFirstAddress(const struct addrinfo *addresses)
{
    const struct addrinfo *candidate;
    int32_t tcp_fd;
    int32_t connect_result;
    int32_t nodelay = 1;

    for(candidate=addresses; candidate!=NULL; candidate=candidate->ai_next) {
        tcp_fd = socket(candidate->ai_family, candidate->ai_socktype | SOCK_NONBLOCK, 0);
        if (tcp_fd < 0) {
            continue;
        }
        setsockopt(tcp_fd, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay));
        TcpKeepalive_Enable(tcp_fd);
        connect_result = connect(tcp_fd, candidate->ai_addr, candidate->ai_addrlen);
        if (connect_result == 0 || errno == EINPROGRESS) {
            return tcp_fd;
        }
        close(tcp_fd);
    }

    return TLS_CHANNEL_NO_SOCKET;
}

static bool startHandshake(TlsClientTransport *self, int32_t connected_fd)
{
    ptls_t *tls;

    if (!TlsClientSecurity_NewSession(&self->security, self->host, &tls)) {
        close(connected_fd);
        return false;
    }

    TlsChannel_Bind(&self->channel, tls, TlsClientSecurity_HandshakeProperties(&self->security));
    self->fd = connected_fd;
    self->fd_generation++;
    self->connecting = true;
    self->announced = false;

    return true;
}

static void pumpHandshake(TlsClientTransport *self)
{
    if (!TlsChannel_Pump(&self->channel) || !pumpCiphertextOut(self)) {
        closeConnection(self, true);
        return;
    }

    announceWhenEstablished(self);
}

static void announceWhenEstablished(TlsClientTransport *self)
{
    if (!TlsChannel_IsEstablished(&self->channel) || self->announced) {
        return;
    }

    self->announced = true;
    TlsClientSecurity_CommitPin(&self->security);
    LOG_INFO("connected to %s:%s over tls://, negotiated %s", self->host, self->port_text,
             cipherSuiteOrUnknown(TlsChannel_CipherSuiteName(&self->channel)));
    self->events.on_connected(self->events.context);
}

static bool pumpCiphertextOut(TlsClientTransport *self)
{
    ssize_t bytes_sent;

    if (!TlsChannel_Flush(&self->channel)) {
        return false;
    }

    while (TlsChannel_PendingCiphertext(&self->channel) > 0) {
        bytes_sent = send(
            self->fd,
            TlsChannel_Ciphertext(&self->channel),
            TlsChannel_PendingCiphertext(&self->channel),
            MSG_NOSIGNAL
        );
        if (bytes_sent > 0) {
            TlsChannel_ConsumeCiphertext(&self->channel, (size_t)bytes_sent);
            if (!TlsChannel_Flush(&self->channel)) {
                return false;
            }
            continue;
        }
        if (bytes_sent < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            return true;
        }

        return false;
    }

    return true;
}

static bool pumpCiphertextIn(TlsClientTransport *self)
{
    uint8_t chunk[TLS_CLIENT_READ_CHUNK_SIZE];
    ssize_t bytes_received;

    for (;;) {
        bytes_received = recv(self->fd, chunk, sizeof(chunk), 0);
        if (bytes_received > 0) {
            if (!feedChannel(self, chunk, (size_t)bytes_received)) {
                return false;
            }
            if (!TlsChannel_IsBound(&self->channel)) {
                return true;
            }
            continue;
        }
        if (bytes_received < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            return true;
        }

        return false;
    }
}

static bool feedChannel(TlsClientTransport *self, const uint8_t *data, size_t size)
{
    MessageSink sink = { self, dispatchMessage };
    size_t offset = 0;
    size_t consumed;

    while (offset < size) {
        if (!TlsChannel_PushCiphertext(&self->channel, data + offset, size - offset, &consumed, &sink)) {
            return false;
        }
        offset += consumed;
        announceWhenEstablished(self);
        if (!TlsChannel_IsBound(&self->channel)) {
            return true;
        }
        if (consumed == 0) {
            return true;
        }
    }

    return true;
}

static bool dispatchMessage(void *context, const uint8_t *message, size_t size)
{
    TlsClientTransport *self = context;
    MessageHeader header;

    MessageHeader_Decode(&header, message, size);
    if (header.type == kMESSAGE_TYPE_FRAME) {
        self->events.on_frame(self->events.context, message, size);
    } else {
        self->events.on_control(self->events.context, message, size, Clock_MonotonicUs());
    }

    return true;
}

static void closeConnection(TlsClientTransport *self, bool notify)
{
    int32_t connection_fd;

    if (!TlsChannel_IsBound(&self->channel)) {
        return;
    }

    connection_fd = self->fd;
    sendPendingRecords(self);
    TlsChannel_Close(&self->channel);
    close(connection_fd);
    self->fd = TLS_CHANNEL_NO_SOCKET;
    self->connecting = false;
    self->announced = false;

    if (notify) {
        self->events.on_disconnected(self->events.context, Clock_MonotonicUs());
    }
}

/*
 * A rejected handshake leaves a fatal alert in the channel's ciphertext.
 * Without this the peer sees a bare FIN and cannot tell a policy rejection
 * from a network fault. Best effort: the socket is closing either way.
 */
static void sendPendingRecords(TlsClientTransport *self)
{
    ssize_t bytes_sent;

    if (self->fd == TLS_CHANNEL_NO_SOCKET) {
        return;
    }

    while (TlsChannel_PendingCiphertext(&self->channel) > 0) {
        bytes_sent = send(
            self->fd,
            TlsChannel_Ciphertext(&self->channel),
            TlsChannel_PendingCiphertext(&self->channel),
            MSG_NOSIGNAL
        );
        if (bytes_sent <= 0) {
            return;
        }
        TlsChannel_ConsumeCiphertext(&self->channel, (size_t)bytes_sent);
    }
}

static const char *cipherSuiteOrUnknown(const char *name)
{
    return name != NULL ? name : "unknown";
}
