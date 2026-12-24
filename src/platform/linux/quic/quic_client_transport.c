#include "platform/linux/quic/quic_client_transport.h"
#include "platform/linux/shared/log.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "platform/linux/clock/clock.h"
#include "platform/linux/quic/quic_egress.h"

#define UDP_PACKET_BUFFER_SIZE 1452

static bool portConnect(void *context);
static void portDisconnect(void *context);
static bool portSendControl(void *context, const uint8_t *data, size_t size);
static bool portSendFrame(void *context, uint8_t channel, const uint8_t *data, size_t size);
static void portSetChannelMode(void *context, uint8_t channel, bool reliable);
static bool resolveHost(QuicClientTransport *self);
static void connectResolvedHost(QuicClientTransport *self);
static bool openConnection(QuicClientTransport *self, const struct addrinfo *addresses);
static void closeConnection(QuicClientTransport *self, bool notify);
static void teardown(QuicClientTransport *self, bool notify);
static bool flushEgress(QuicClientTransport *self);
static bool deferFlush(QuicClientTransport *self);
static void sendPacket(void *context, const uint8_t *data, size_t size, size_t segment_size);
static void rearmTimer(QuicClientTransport *self);
static void dispatchControlMessages(QuicClientTransport *self);
static bool receiveControlData(QuicClientTransport *self, const uint8_t *data, size_t size);
static void abandonOversizedControl(QuicClientTransport *self);
static bool clientFrameSink(void *context, const uint8_t *frame, size_t size);
static void onHandshakeCompleted(void *context);
static void onDatagram(void *context, const uint8_t *data, size_t size);
static void onStreamData(void *context, int64_t stream_id, const uint8_t *data, size_t size);
static void onStreamAcked(void *context, int64_t stream_id, uint64_t acked_end_offset);
static void onStreamFinished(void *context, int64_t stream_id);
static void onStreamClosed(void *context, int64_t stream_id);

static const char *cipherSuiteOrUnknown(const char *name);

/* ---------- public ---------- */

bool QuicClientTransport_Init(
    QuicClientTransport *self,
    const char *host,
    const char *port,
    const TransportEvents *events,
    const QuicClientSecurityConfig *security_config
)
{
    QuicConnectionEvents connection_events = {
        .context = self,
        .on_handshake_completed = onHandshakeCompleted,
        .on_datagram = onDatagram,
        .on_stream_data = onStreamData,
        .on_stream_acked = onStreamAcked,
        .on_stream_finished = onStreamFinished,
        .on_stream_closed = onStreamClosed,
    };

    memset(self, 0, sizeof(*self));
    self->port.context = self;
    self->port.connect = portConnect;
    self->port.disconnect = portDisconnect;
    self->port.send_control = portSendControl;
    self->port.send_frame = portSendFrame;
    self->port.set_channel_mode = portSetChannelMode;
    self->events = *events;
    if (security_config != NULL) {
        self->security_config = *security_config;
    }
    QuicConnection_Bind(&self->connection, &connection_events);
    QuicControlChannel_Reset(&self->control, QuicControlStorage_Buffers(&self->control_storage));
    QuicDatagramBacklog_Init(&self->egress_backlog, self->egress_slots, QUIC_CLIENT_DATAGRAM_SLOTS);
    snprintf(self->server.host, QUIC_HOST_MAX, "%s", host);
    snprintf(self->server.port_text, QUIC_PORT_TEXT_MAX, "%s", port);

    return QuicUdpEndpoint_Open(&self->udp);
}

void QuicClientTransport_Close(QuicClientTransport *self)
{
    QuicUdpEndpoint_Close(&self->udp);
}

TransportPort *QuicClientTransport_Port(QuicClientTransport *self)
{
    return &self->port;
}

const HostResolver *QuicClientTransport_Resolver(const QuicClientTransport *self)
{
    return &self->resolver;
}

int32_t QuicClientTransport_UdpFd(const QuicClientTransport *self)
{
    if (HostResolver_IsPending(&self->resolver)) {
        return HostResolver_Fd(&self->resolver);
    }

    return self->udp.udp_fd;
}

uint32_t QuicClientTransport_FdGeneration(const QuicClientTransport *self)
{
    return self->fd_generation;
}

int32_t QuicClientTransport_TimerFd(const QuicClientTransport *self)
{
    return self->udp.timer_fd;
}

void QuicClientTransport_OnUdpReadable(QuicClientTransport *self)
{
    uint8_t buffer[UDP_PACKET_BUFFER_SIZE];
    ngtcp2_path path;
    ssize_t bytes_received;

    if (HostResolver_IsPending(&self->resolver)) {
        connectResolvedHost(self);
        return;
    }
    if (!QuicConnection_IsOpen(&self->connection)) {
        return;
    }

    for (;;) {
        bytes_received = QuicUdpEndpoint_Receive(&self->udp, buffer, sizeof(buffer));
        if (bytes_received <= 0) {
            break;
        }

        QuicUdpEndpoint_MakePath(&self->udp, &path);
        self->dispatching = true;
        if (!QuicConnection_ReadPacket(&self->connection, &path, buffer, (size_t)bytes_received)) {
            self->dispatching = false;
            teardown(self, true);
            return;
        }
        self->dispatching = false;

        if (self->disconnect_pending) {
            flushEgress(self);
            closeConnection(self, self->disconnect_notifies);
            return;
        }
    }

    flushEgress(self);
}

void QuicClientTransport_OnTimer(QuicClientTransport *self)
{
    QuicUdpEndpoint_ClearTimerEvent(&self->udp);
    if (!QuicConnection_IsOpen(&self->connection)) {
        return;
    }

    self->dispatching = true;
    if (!QuicConnection_HandleExpiry(&self->connection)) {
        self->dispatching = false;
        teardown(self, true);
        return;
    }
    self->dispatching = false;

    if (self->disconnect_pending) {
        flushEgress(self);
        closeConnection(self, self->disconnect_notifies);
        return;
    }

    flushEgress(self);
}

void QuicClientTransport_Cork(QuicClientTransport *self)
{
    self->corked = true;
}

void QuicClientTransport_Uncork(QuicClientTransport *self)
{
    self->corked = false;
    if (!self->flush_deferred) {
        return;
    }

    self->flush_deferred = false;
    if (self->connected && !self->dispatching) {
        flushEgress(self);
    }
}

/* ---------- private: transport port ---------- */

static bool portConnect(void *context)
{
    QuicClientTransport *self = context;

    if (QuicConnection_IsOpen(&self->connection) || HostResolver_IsPending(&self->resolver)) {
        return true;
    }

    return resolveHost(self);
}

static void portDisconnect(void *context)
{
    QuicClientTransport *self = context;

    HostResolver_Release(&self->resolver);
    if (self->dispatching) {
        self->disconnect_pending = true;
        return;
    }

    closeConnection(self, false);
}

static bool portSendControl(void *context, const uint8_t *data, size_t size)
{
    QuicClientTransport *self = context;

    if (!self->connected || self->disconnect_pending) {
        return false;
    }
    if (!QuicControlChannel_QueueTx(&self->control, data, size)) {
        return false;
    }
    if (self->dispatching) {
        return true;
    }

    return flushEgress(self);
}

static bool portSendFrame(void *context, uint8_t channel, const uint8_t *data, size_t size)
{
    QuicClientTransport *self = context;
    QuicReliableStream *reliable;

    if (!self->connected) {
        return false;
    }

    reliable = QuicReliableStreams_FindByChannel(&self->reliable_streams, channel);
    if (reliable != NULL) {
        if (!QuicControlChannel_QueueTx(&reliable->stream, data, size)) {
            return false;
        }
    } else if (!QuicDatagramBacklog_Push(&self->egress_backlog, data, size)) {
        return false;
    }

    if (!deferFlush(self)) {
        flushEgress(self);
    }

    return true;
}

static void portSetChannelMode(void *context, uint8_t channel, bool reliable)
{
    QuicClientTransport *self = context;

    if (!self->connected) {
        return;
    }
    if (!reliable) {
        QuicReliableStreams_Close(&self->reliable_streams, channel);
        return;
    }

    QuicReliableStreams_Open(&self->reliable_streams, &self->connection, channel);
}

/* ---------- private: lifecycle ---------- */

static bool resolveHost(QuicClientTransport *self)
{
    struct addrinfo hints;

    QuicUdpEndpoint_AddressHints(&self->udp, &hints);
    self->fd_generation++;

    return HostResolver_Start(&self->resolver, self->server.host, self->server.port_text, &hints);
}

static void connectResolvedHost(QuicClientTransport *self)
{
    const struct addrinfo *addresses;
    bool opened;

    if (!HostResolver_IsFinished(&self->resolver)) {
        return;
    }

    addresses = HostResolver_Addresses(&self->resolver);
    opened = openConnection(self, addresses);
    HostResolver_Release(&self->resolver);
    if (!opened) {
        self->events.on_disconnected(self->events.context, Clock_MonotonicUs());
        return;
    }

    flushEgress(self);
}

static bool openConnection(QuicClientTransport *self, const struct addrinfo *addresses)
{
    ngtcp2_path path;

    if (!QuicUdpEndpoint_ConnectTo(&self->udp, addresses)) {
        return false;
    }
    if (!QuicClientSecurity_Init(&self->security, self->server.host, QuicConnection_Ref(&self->connection), &self->security_config)) {
        return false;
    }

    QuicUdpEndpoint_MakePath(&self->udp, &path);
    if (!QuicConnection_Open(&self->connection, &self->security.tls_context, &path)) {
        QuicClientSecurity_Free(&self->security);
        return false;
    }
    if (!QuicClientSecurity_AttachConnection(&self->security, QuicConnection_Handle(&self->connection))) {
        QuicConnection_Close(&self->connection);
        QuicClientSecurity_Free(&self->security);
        return false;
    }

    return true;
}

static void closeConnection(QuicClientTransport *self, bool notify)
{
    uint8_t packet[UDP_PACKET_BUFFER_SIZE];
    ngtcp2_ssize written;

    if (self->connected && QuicConnection_IsOpen(&self->connection)) {
        written = QuicConnection_WriteConnectionClose(&self->connection, packet, sizeof(packet));
        if (written > 0) {
            QuicUdpEndpoint_Send(&self->udp, packet, (size_t)written);
        }
    }

    teardown(self, notify);
}

static void teardown(QuicClientTransport *self, bool notify)
{
    if (!QuicConnection_IsOpen(&self->connection)) {
        return;
    }

    QuicClientSecurity_Free(&self->security);
    QuicConnection_Close(&self->connection);
    QuicControlChannel_Reset(&self->control, QuicControlStorage_Buffers(&self->control_storage));
    QuicReliableStreams_Reset(&self->reliable_streams);
    QuicDatagramBacklog_Reset(&self->egress_backlog);
    QuicUdpEndpoint_DisarmTimer(&self->udp);
    QuicUdpEndpoint_ReopenSocket(&self->udp);
    self->fd_generation++;
    self->connected = false;
    self->disconnect_pending = false;
    self->disconnect_notifies = false;
    self->flush_deferred = false;

    if (notify) {
        self->events.on_disconnected(self->events.context, Clock_MonotonicUs());
    }
}

/* ---------- private: egress pump ---------- */

static bool flushEgress(QuicClientTransport *self)
{
    QuicEgressSink sink = { self, sendPacket };

    if (!QuicConnection_IsOpen(&self->connection)) {
        return false;
    }

    if (!QuicEgress_FlushDatagrams(&self->connection, &sink, &self->egress_backlog)) {
        teardown(self, true);
        return false;
    }

    if (!QuicEgress_Drain(&self->connection, &self->control, &sink)) {
        teardown(self, true);
        return false;
    }

    if (!QuicReliableStreams_Drain(&self->reliable_streams, &self->connection, &sink)) {
        teardown(self, true);
        return false;
    }

    rearmTimer(self);

    return true;
}

static bool deferFlush(QuicClientTransport *self)
{
    if (self->dispatching) {
        return true;
    }
    if (!self->corked || QuicDatagramBacklog_Count(&self->egress_backlog) >= QUIC_CORKED_DATAGRAMS_MAX) {
        return false;
    }

    self->flush_deferred = true;

    return true;
}

static void sendPacket(void *context, const uint8_t *data, size_t size, size_t segment_size)
{
    QuicClientTransport *self = context;

    QuicUdpEndpoint_SendSegmented(&self->udp, data, size, segment_size);
}

static void rearmTimer(QuicClientTransport *self)
{
    uint64_t expiry_ns = QuicConnection_NextExpiryNs(&self->connection);

    if (expiry_ns == UINT64_MAX) {
        QuicUdpEndpoint_DisarmTimer(&self->udp);
        return;
    }

    QuicUdpEndpoint_ArmTimerAt(&self->udp, expiry_ns);
}

/* ---------- private: connection events ---------- */

static void dispatchControlMessages(QuicClientTransport *self)
{
    const uint8_t *message;
    size_t message_size;

    for (;;) {
        message_size = QuicControlChannel_NextMessage(&self->control, &message);
        if (message_size == 0) {
            return;
        }

        self->events.on_control(self->events.context, message, message_size, Clock_MonotonicUs());
        QuicControlChannel_ConsumeMessage(&self->control, message_size);
    }
}

static void onHandshakeCompleted(void *context)
{
    QuicClientTransport *self = context;

    if (!QuicConnection_OpenControlStream(&self->connection, &self->control.stream_id)) {
        return;
    }

    self->connected = true;
    QuicClientSecurity_CommitPin(&self->security);
    LOG_INFO("connected to %s:%s over quic://, negotiated %s", self->server.host, self->server.port_text,
             cipherSuiteOrUnknown(QuicConnection_CipherSuiteName(&self->connection)));
    self->events.on_connected(self->events.context);
}

static void onDatagram(void *context, const uint8_t *data, size_t size)
{
    QuicClientTransport *self = context;

    self->events.on_frame(self->events.context, data, size);
}

static void onStreamData(void *context, int64_t stream_id, const uint8_t *data, size_t size)
{
    QuicClientTransport *self = context;
    QuicReliableStream *reliable;

    if (stream_id == self->control.stream_id) {
        if (!receiveControlData(self, data, size)) {
            abandonOversizedControl(self);
            return;
        }
        QuicConnection_ExtendStreamCredit(&self->connection, stream_id, size);
        return;
    }

    reliable = QuicReliableStreams_FindById(&self->reliable_streams, stream_id);
    if (reliable == NULL) {
        reliable = QuicReliableStreams_Adopt(&self->reliable_streams, stream_id);
    }
    if (reliable != NULL) {
        QuicReliableStreams_Receive(reliable, &self->connection, data, size, clientFrameSink, self);
        return;
    }
    LOG_WARN("stream %" PRId64 " refused: no reliable stream left", stream_id);
    QuicConnection_ExtendStreamCredit(&self->connection, stream_id, size);
    QuicConnection_RefuseStream(&self->connection, stream_id);
}

static bool receiveControlData(QuicClientTransport *self, const uint8_t *data, size_t size)
{
    size_t offset = 0;
    size_t taken;

    while (offset < size) {
        taken = QuicControlChannel_QueueRx(&self->control, data + offset, size - offset);
        offset += taken;
        dispatchControlMessages(self);
        if (self->disconnect_pending) {
            return true;
        }
        if (QuicControlChannel_RxOversized(&self->control) || taken == 0) {
            return false;
        }
    }

    return true;
}

static void abandonOversizedControl(QuicClientTransport *self)
{
    LOG_WARN("hub sent a control message larger than the receive buffer; disconnecting");
    self->disconnect_pending = true;
    self->disconnect_notifies = true;
}

static void onStreamAcked(void *context, int64_t stream_id, uint64_t acked_end_offset)
{
    QuicClientTransport *self = context;
    QuicReliableStream *reliable;

    if (stream_id == self->control.stream_id) {
        QuicControlChannel_MarkAcked(&self->control, acked_end_offset);
        return;
    }

    reliable = QuicReliableStreams_FindById(&self->reliable_streams, stream_id);
    if (reliable != NULL) {
        QuicControlChannel_MarkAcked(&reliable->stream, acked_end_offset);
    }
}

static void onStreamFinished(void *context, int64_t stream_id)
{
    QuicClientTransport *self = context;

    QuicReliableStreams_Finish(&self->reliable_streams, stream_id);
}

static void onStreamClosed(void *context, int64_t stream_id)
{
    QuicClientTransport *self = context;

    QuicReliableStreams_Release(&self->reliable_streams, stream_id);
}

static bool clientFrameSink(void *context, const uint8_t *frame, size_t size)
{
    QuicClientTransport *self = context;

    self->events.on_frame(self->events.context, frame, size);

    return true;
}

static const char *cipherSuiteOrUnknown(const char *name)
{
    return name != NULL ? name : "unknown";
}
