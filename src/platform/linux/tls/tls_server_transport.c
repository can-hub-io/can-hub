#define _GNU_SOURCE

#include "platform/linux/tls/tls_server_transport.h"

#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>

#include "platform/linux/clock/clock.h"
#include "platform/linux/shared/handshake_limits.h"
#include "platform/linux/shared/accept_reserve.h"
#include "platform/linux/shared/listen_endpoint.h"
#include "platform/linux/shared/log.h"
#include "platform/linux/shared/tcp_keepalive.h"
#include "platform/linux/shared/tls_identity.h"
#include "protocol/message_header.h"

#define TLS_SERVER_READ_CHUNK_SIZE 4096
#define TLS_SERVER_READS_PER_EVENT_MAX 4

#define LISTEN_BACKLOG 8

static_assert(SLOT_INDEX_FITS(TLS_SERVER_PEER_ID_BUCKETS, TLS_SERVER_PEERS_MAX), "the TLS peer id index needs a power-of-two bucket count at least twice its slots");

static bool portSendControl(void *context, uint32_t peer_id, const uint8_t *data, size_t size);
static bool portSendFrame(void *context, uint32_t peer_id, uint8_t channel, const uint8_t *data, size_t size);
static bool portFrameFits(void *context, uint32_t peer_id, uint8_t channel, size_t size);
static bool portSetChannelMode(void *context, uint32_t peer_id, uint8_t channel, bool reliable);
static bool portChannelReliable(void *context, uint32_t peer_id, uint8_t channel);
static void portClosePeer(void *context, uint32_t peer_id);
static bool flushPeer(TlsServerTransport *self, TlsServerPeer *peer);
static void stagePeer(TlsServerTransport *self, TlsServerPeer *peer);
static TlsServerPeer *findPeer(TlsServerTransport *self, uint32_t peer_id);
static TlsServerPeer *findFreeSlot(TlsServerTransport *self);
static void listPeer(TlsServerTransport *self, const TlsServerPeer *peer);
static bool adoptPeer(TlsServerTransport *self, int32_t peer_fd, const struct sockaddr_storage *remote);
static bool admitsHandshake(const TlsServerTransport *self, const char *origin_host);
static bool isHandshaking(const TlsServerPeer *peer);
typedef struct {
    TlsServerTransport *transport;
    TlsServerPeer *peer;
} TlsServerDispatch;

static void pumpHandshake(TlsServerTransport *self, TlsServerPeer *peer);
static bool pumpCiphertextOut(TlsServerTransport *self, TlsServerPeer *peer);
static bool pumpCiphertextIn(TlsServerTransport *self, TlsServerPeer *peer);
static bool feedPeer(TlsServerTransport *self, TlsServerPeer *peer, const uint8_t *data, size_t size);
static void announcePeer(TlsServerTransport *self, TlsServerPeer *peer);
static bool dispatchMessage(void *context, const uint8_t *message, size_t size);
static void closePeer(TlsServerTransport *self, TlsServerPeer *peer, bool notify);
static void sendPendingRecords(TlsServerPeer *peer);

static const char *cipherSuiteOrUnknown(const char *name);

/* ---------- public ---------- */

bool TlsServerTransport_Init(
    TlsServerTransport *self,
    const char *bind_address,
    const char *port,
    const char *certificate_file,
    const char *key_file,
    uint32_t peer_id_base,
    const HubTransportEvents *events
)
{
    struct sockaddr_storage address;
    socklen_t address_length;
    int32_t address_family;
    int32_t reuse = 1;
    uint16_t slot;

    memset(self, 0, sizeof(*self));
    self->port.context = self;
    self->port.send_control = portSendControl;
    self->port.send_frame = portSendFrame;
    self->port.frame_fits = portFrameFits;
    self->port.set_channel_mode = portSetChannelMode;
    self->port.channel_reliable = portChannelReliable;
    self->port.close_peer = portClosePeer;
    self->events = *events;
    self->next_peer_id = peer_id_base;
    SlotIndex_Init(&self->slot_by_peer_id, self->peer_id_buckets, TLS_SERVER_PEER_ID_BUCKETS);
    for(slot=0; slot<TLS_SERVER_PEERS_MAX; slot++) {
        TlsChannel_Reset(&self->peers[slot].channel);
        self->peers[slot].fd = TLS_CHANNEL_NO_SOCKET;
    }

    if (!TlsServerSecurity_Init(&self->security, certificate_file, key_file)) {
        return false;
    }

    self->listen_fd = ListenEndpoint_OpenSocket(SOCK_STREAM, &address_family);
    if (self->listen_fd < 0) {
        return false;
    }
    setsockopt(self->listen_fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));

    if (!ListenEndpoint_BuildSockaddr(address_family, bind_address, port, &address, &address_length)) {
        return false;
    }
    if (bind(self->listen_fd, (struct sockaddr *)&address, address_length) < 0) {
        return false;
    }

    return listen(self->listen_fd, LISTEN_BACKLOG) == 0;
}

HubTransportPort *TlsServerTransport_Port(TlsServerTransport *self)
{
    return &self->port;
}

int32_t TlsServerTransport_ListenFd(const TlsServerTransport *self)
{
    return self->listen_fd;
}

int32_t TlsServerTransport_SlotFd(const TlsServerTransport *self, uint16_t slot)
{
    return self->peers[slot].fd;
}

bool TlsServerTransport_SlotStalled(const TlsServerTransport *self, uint16_t slot)
{
    return TlsChannel_IsStalled(&self->peers[slot].channel);
}

uint32_t TlsServerTransport_SlotPeerId(const TlsServerTransport *self, uint16_t slot)
{
    return self->peers[slot].peer_id;
}

uint16_t TlsServerTransport_SlotsTouched(const TlsServerTransport *self)
{
    return self->slots_touched;
}

bool TlsServerTransport_SlotWantsWritable(const TlsServerTransport *self, uint16_t slot)
{
    if (!TlsChannel_IsBound(&self->peers[slot].channel)) {
        return false;
    }

    return TlsChannel_WantsWrite(&self->peers[slot].channel);
}

void TlsServerTransport_Cork(TlsServerTransport *self)
{
    self->corked = true;
}

void TlsServerTransport_Uncork(TlsServerTransport *self)
{
    TlsServerPeer *peer;
    uint16_t i;

    self->corked = false;
    for(i=0; i<self->staged_count; i++) {
        peer = &self->peers[self->staged_slots[i]];
        peer->staged = false;
        if (TlsChannel_IsBound(&peer->channel)) {
            flushPeer(self, peer);
        }
    }
    self->staged_count = 0;
}

void TlsServerTransport_RetryStalled(TlsServerTransport *self)
{
    uint16_t slot;

    if (!self->any_stalled) {
        return;
    }

    self->any_stalled = false;
    for(slot=0; slot<self->slots_touched; slot++) {
        if (TlsChannel_IsStalled(&self->peers[slot].channel)) {
            TlsServerTransport_OnSlotReadable(self, slot);
        }
    }
}

void TlsServerTransport_OnAcceptReady(TlsServerTransport *self)
{
    struct sockaddr_storage remote;
    socklen_t remote_size;
    int32_t peer_fd;

    for (;;) {
        remote_size = sizeof(remote);
        peer_fd = AcceptReserve_Accept(self->listen_fd, (struct sockaddr *)&remote, &remote_size);
        if (peer_fd < 0) {
            return;
        }
        if (!adoptPeer(self, peer_fd, &remote)) {
            close(peer_fd);
        }
    }
}

void TlsServerTransport_OnSlotReadable(TlsServerTransport *self, uint16_t slot)
{
    TlsServerPeer *peer = &self->peers[slot];

    if (!TlsChannel_IsBound(&peer->channel)) {
        return;
    }

    if (!pumpCiphertextIn(self, peer)) {
        closePeer(self, peer, true);
        return;
    }
    if (!TlsChannel_IsBound(&peer->channel)) {
        return;
    }
    if (TlsChannel_IsStalled(&peer->channel)) {
        self->any_stalled = true;
    }
    if (!pumpCiphertextOut(self, peer)) {
        closePeer(self, peer, true);
    }
}

void TlsServerTransport_OnSlotWritable(TlsServerTransport *self, uint16_t slot)
{
    TlsServerPeer *peer = &self->peers[slot];

    if (!TlsChannel_IsBound(&peer->channel)) {
        return;
    }

    if (!pumpCiphertextOut(self, peer)) {
        closePeer(self, peer, true);
        return;
    }

    if (!TlsChannel_IsEstablished(&peer->channel)) {
        return;
    }

    if (self->events.on_peer_writable != NULL) {
        self->events.on_peer_writable(self->events.context, peer->peer_id);
    }
}

void TlsServerTransport_Tick(TlsServerTransport *self, uint64_t now_us)
{
    TlsServerPeer *peer;
    uint16_t slot;

    for(slot=0; slot<self->slots_touched; slot++) {
        peer = &self->peers[slot];
        if (isHandshaking(peer) && now_us >= peer->handshake_deadline_us) {
            closePeer(self, peer, false);
        }
    }
}

/* ---------- private: hub transport port ---------- */

static bool portSendControl(void *context, uint32_t peer_id, const uint8_t *data, size_t size)
{
    TlsServerTransport *self = context;
    TlsServerPeer *peer = findPeer(self, peer_id);

    if (peer == NULL || !peer->announced) {
        return false;
    }
    if (!TlsChannel_Queue(&peer->channel, data, size)) {
        return false;
    }
    return flushPeer(self, peer);
}

static bool portSendFrame(void *context, uint32_t peer_id, uint8_t channel, const uint8_t *data, size_t size)
{
    TlsServerTransport *self = context;
    TlsServerPeer *peer;

    if (!portFrameFits(context, peer_id, channel, size)) {
        return false;
    }
    if (!self->corked) {
        return portSendControl(context, peer_id, data, size);
    }

    peer = findPeer(self, peer_id);
    if (!peer->announced) {
        return false;
    }
    TlsChannel_Queue(&peer->channel, data, size);
    if (TlsChannel_FreeTxSpace(&peer->channel) < TLS_CHANNEL_CORKED_SPACE_MIN) {
        return flushPeer(self, peer);
    }
    stagePeer(self, peer);

    return true;
}

static bool portFrameFits(void *context, uint32_t peer_id, uint8_t channel, size_t size)
{
    TlsServerTransport *self = context;
    TlsServerPeer *peer = findPeer(self, peer_id);

    (void)channel;

    return peer != NULL && TlsChannel_FreeTxSpace(&peer->channel) >= size;
}

static bool portSetChannelMode(void *context, uint32_t peer_id, uint8_t channel, bool reliable)
{
    (void)context;
    (void)peer_id;
    (void)channel;
    (void)reliable;

    return true;
}

static bool portChannelReliable(void *context, uint32_t peer_id, uint8_t channel)
{
    (void)context;
    (void)peer_id;
    (void)channel;

    return true;
}

static void portClosePeer(void *context, uint32_t peer_id)
{
    TlsServerTransport *self = context;
    TlsServerPeer *peer = findPeer(self, peer_id);

    if (peer != NULL) {
        closePeer(self, peer, false);
    }
}

/* ---------- private ---------- */

static bool flushPeer(TlsServerTransport *self, TlsServerPeer *peer)
{
    if (!pumpCiphertextOut(self, peer)) {
        closePeer(self, peer, true);
        return false;
    }

    return true;
}

static void stagePeer(TlsServerTransport *self, TlsServerPeer *peer)
{
    if (peer->staged) {
        return;
    }

    peer->staged = true;
    self->staged_slots[self->staged_count] = (uint16_t)(peer - self->peers);
    self->staged_count++;
}

static TlsServerPeer *findPeer(TlsServerTransport *self, uint32_t peer_id)
{
    uint16_t slot;

    if (!SlotIndex_Find(&self->slot_by_peer_id, peer_id, &slot)) {
        return NULL;
    }

    return &self->peers[slot];
}

static void listPeer(TlsServerTransport *self, const TlsServerPeer *peer)
{
    uint16_t slot = (uint16_t)(peer - self->peers);

    SlotIndex_Put(&self->slot_by_peer_id, peer->peer_id, slot);
    if (slot >= self->slots_touched) {
        self->slots_touched = (uint16_t)(slot + 1);
    }
}

static TlsServerPeer *findFreeSlot(TlsServerTransport *self)
{
    uint16_t slot;

    for(slot=0; slot<TLS_SERVER_PEERS_MAX; slot++) {
        if (!TlsChannel_IsBound(&self->peers[slot].channel)) {
            return &self->peers[slot];
        }
    }

    return NULL;
}

static void pumpHandshake(TlsServerTransport *self, TlsServerPeer *peer)
{
    if (!TlsChannel_Pump(&peer->channel) || !pumpCiphertextOut(self, peer)) {
        closePeer(self, peer, false);
        return;
    }

    if (TlsChannel_IsEstablished(&peer->channel) && !peer->announced) {
        announcePeer(self, peer);
    }
}

static void announcePeer(TlsServerTransport *self, TlsServerPeer *peer)
{
    char fingerprint_hex[TLS_IDENTITY_FINGERPRINT_HEX_SIZE];
    bool has_fingerprint = TlsChannel_PeerFingerprint(&peer->channel, fingerprint_hex);
    HubPeerConnectInfo info;

    peer->announced = true;
    LOG_INFO("peer %u on tls:// from %s negotiated %s", peer->peer_id, peer->origin,
             cipherSuiteOrUnknown(TlsChannel_CipherSuiteName(&peer->channel)));
    info.fingerprint_hex = has_fingerprint ? fingerprint_hex : NULL;
    info.origin = peer->origin;
    info.origin_host = peer->origin_host;
    info.transport_kind = kPEER_TRANSPORT_TLS;
    info.local = false;
    self->events.on_peer_connected(self->events.context, peer->peer_id, &info, Clock_MonotonicUs());
}

static bool pumpCiphertextOut(TlsServerTransport *self, TlsServerPeer *peer)
{
    ssize_t bytes_sent;

    (void)self;

    if (!TlsChannel_Flush(&peer->channel)) {
        return false;
    }

    while (TlsChannel_PendingCiphertext(&peer->channel) > 0) {
        bytes_sent = send(
            peer->fd,
            TlsChannel_Ciphertext(&peer->channel),
            TlsChannel_PendingCiphertext(&peer->channel),
            MSG_NOSIGNAL
        );
        if (bytes_sent > 0) {
            TlsChannel_ConsumeCiphertext(&peer->channel, (size_t)bytes_sent);
            if (!TlsChannel_Flush(&peer->channel)) {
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

static bool pumpCiphertextIn(TlsServerTransport *self, TlsServerPeer *peer)
{
    TlsServerDispatch dispatch = { self, peer };
    MessageSink sink = { &dispatch, dispatchMessage };
    uint8_t chunk[TLS_SERVER_READ_CHUNK_SIZE];
    ssize_t bytes_received;
    uint8_t reads;

    if (TlsChannel_IsStalled(&peer->channel) && !TlsChannel_RetryDrain(&peer->channel, &sink)) {
        return false;
    }

    for(reads=0; reads<TLS_SERVER_READS_PER_EVENT_MAX; reads++) {
        if (!TlsChannel_IsBound(&peer->channel) || TlsChannel_IsStalled(&peer->channel)) {
            return true;
        }
        bytes_received = recv(peer->fd, chunk, sizeof(chunk), 0);
        if (bytes_received > 0) {
            if (!feedPeer(self, peer, chunk, (size_t)bytes_received)) {
                return false;
            }
            continue;
        }
        if (bytes_received < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            return true;
        }

        return false;
    }

    return true;
}

static bool feedPeer(TlsServerTransport *self, TlsServerPeer *peer, const uint8_t *data, size_t size)
{
    TlsServerDispatch dispatch = { self, peer };
    MessageSink sink = { &dispatch, dispatchMessage };
    size_t offset = 0;
    size_t consumed;

    while (offset < size) {
        if (!TlsChannel_PushCiphertext(&peer->channel, data + offset, size - offset, &consumed, &sink)) {
            return false;
        }
        offset += consumed;
        if (TlsChannel_IsEstablished(&peer->channel) && !peer->announced) {
            announcePeer(self, peer);
        }
        if (!TlsChannel_IsBound(&peer->channel)) {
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
    TlsServerDispatch *dispatch = context;
    TlsServerTransport *self = dispatch->transport;
    TlsServerPeer *peer = dispatch->peer;
    MessageHeader header;

    MessageHeader_Decode(&header, message, size);
    if (header.type == kMESSAGE_TYPE_FRAME) {
        return self->events.on_peer_frame(self->events.context, peer->peer_id, message, size);
    }
    self->events.on_peer_control(
        self->events.context,
        peer->peer_id,
        message,
        size,
        Clock_MonotonicUs()
    );

    return true;
}

static bool adoptPeer(TlsServerTransport *self, int32_t peer_fd, const struct sockaddr_storage *remote)
{
    char origin_host[TLS_SERVER_ORIGIN_SIZE];
    TlsServerPeer *peer;
    ptls_t *tls;
    int32_t nodelay = 1;

    ListenEndpoint_FormatHost(remote, origin_host, sizeof(origin_host));
    if (!admitsHandshake(self, origin_host)) {
        return false;
    }
    peer = findFreeSlot(self);
    if (peer == NULL || !TlsServerSecurity_NewSession(&self->security, &tls)) {
        return false;
    }

    setsockopt(peer_fd, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay));
    TcpKeepalive_Enable(peer_fd);
    TlsChannel_Bind(&peer->channel, tls, NULL);
    peer->fd = peer_fd;
    peer->peer_id = self->next_peer_id++;
    listPeer(self, peer);
    peer->announced = false;
    peer->handshake_deadline_us = Clock_MonotonicUs() + HANDSHAKE_TIMEOUT_US;
    ListenEndpoint_FormatOrigin(remote, peer->origin, sizeof(peer->origin));
    memcpy(peer->origin_host, origin_host, sizeof(peer->origin_host));
    pumpHandshake(self, peer);

    return true;
}

static bool admitsHandshake(const TlsServerTransport *self, const char *origin_host)
{
    const TlsServerPeer *peer;
    uint16_t handshaking = 0;
    uint16_t from_host = 0;
    uint16_t slot;

    for(slot=0; slot<TLS_SERVER_PEERS_MAX; slot++) {
        peer = &self->peers[slot];
        if (!isHandshaking(peer)) {
            continue;
        }
        handshaking++;
        if (strcmp(peer->origin_host, origin_host) == 0) {
            from_host++;
        }
    }

    return handshaking < TLS_SERVER_HANDSHAKES_MAX && from_host < HANDSHAKES_PER_HOST_MAX;
}

static bool isHandshaking(const TlsServerPeer *peer)
{
    return peer->fd != TLS_CHANNEL_NO_SOCKET && !peer->announced;
}

static void closePeer(TlsServerTransport *self, TlsServerPeer *peer, bool notify)
{
    uint32_t peer_id = peer->peer_id;
    bool was_announced = peer->announced;
    int32_t peer_fd = peer->fd;

    SlotIndex_Remove(&self->slot_by_peer_id, peer_id);
    sendPendingRecords(peer);
    TlsChannel_Close(&peer->channel);
    close(peer_fd);
    peer->fd = TLS_CHANNEL_NO_SOCKET;
    peer->announced = false;

    if (notify && was_announced) {
        self->events.on_peer_disconnected(self->events.context, peer_id, Clock_MonotonicUs());
    }
}

/*
 * A rejected handshake leaves a fatal alert in the channel's ciphertext.
 * Without this the peer sees a bare FIN and cannot tell a policy rejection
 * from a network fault. Best effort: the socket is closing either way.
 */
static void sendPendingRecords(TlsServerPeer *peer)
{
    ssize_t bytes_sent;

    if (peer->fd == TLS_CHANNEL_NO_SOCKET) {
        return;
    }

    while (TlsChannel_PendingCiphertext(&peer->channel) > 0) {
        bytes_sent = send(
            peer->fd,
            TlsChannel_Ciphertext(&peer->channel),
            TlsChannel_PendingCiphertext(&peer->channel),
            MSG_NOSIGNAL
        );
        if (bytes_sent <= 0) {
            return;
        }
        TlsChannel_ConsumeCiphertext(&peer->channel, (size_t)bytes_sent);
    }
}

static const char *cipherSuiteOrUnknown(const char *name)
{
    return name != NULL ? name : "unknown";
}
