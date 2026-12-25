#define _GNU_SOURCE

#include "platform/linux/tcp/tcp_server_transport.h"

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
#include <sys/stat.h>
#include <sys/un.h>

#include "platform/linux/clock/clock.h"
#include "platform/linux/shared/accept_reserve.h"
#include "platform/linux/shared/listen_endpoint.h"
#include "platform/linux/shared/tcp_keepalive.h"
#include "protocol/message_header.h"

#define LISTEN_BACKLOG 8
#define ORIGIN_TEXT_SIZE 56

static_assert(SLOT_INDEX_FITS(TCP_SERVER_PEER_ID_BUCKETS, TCP_SERVER_PEERS_MAX), "the TCP peer id index needs a power-of-two bucket count at least twice its slots");

static bool portSendControl(void *context, uint32_t peer_id, const uint8_t *data, size_t size);
static bool portSendFrame(void *context, uint32_t peer_id, uint8_t channel, const uint8_t *data, size_t size);
static bool portFrameFits(void *context, uint32_t peer_id, uint8_t channel, size_t size);
static bool portSetChannelMode(void *context, uint32_t peer_id, uint8_t channel, bool reliable);
static bool portChannelReliable(void *context, uint32_t peer_id, uint8_t channel);
static void portClosePeer(void *context, uint32_t peer_id);
static void initTransportBase(TcpServerTransport *self, uint32_t peer_id_base, const HubTransportEvents *events);
static bool buildUnixAddress(const char *socket_path, struct sockaddr_un *address);
static bool flushPeer(TcpServerTransport *self, TcpServerPeer *peer);
static void stagePeer(TcpServerTransport *self, TcpServerPeer *peer);
static TcpServerPeer *findPeer(TcpServerTransport *self, uint32_t peer_id);
static TcpServerPeer *findFreeSlot(TcpServerTransport *self);
static void listPeer(TcpServerTransport *self, const TcpServerPeer *peer);
typedef struct {
    TcpServerTransport *transport;
    TcpServerPeer *peer;
} TcpServerDispatch;

static bool dispatchMessage(void *context, const uint8_t *message, size_t size);
static void closePeer(TcpServerTransport *self, TcpServerPeer *peer, bool notify);

/* ---------- public ---------- */

bool TcpServerTransport_Init(
    TcpServerTransport *self,
    const char *bind_address,
    const char *port,
    uint32_t peer_id_base,
    const HubTransportEvents *events
)
{
    struct sockaddr_storage address;
    socklen_t address_length;
    int32_t address_family;
    int32_t reuse = 1;

    initTransportBase(self, peer_id_base, events);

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

bool TcpServerTransport_InitUnix(
    TcpServerTransport *self,
    const char *socket_path,
    mode_t socket_mode,
    uint32_t peer_id_base,
    const HubTransportEvents *events
)
{
    struct sockaddr_un address;

    initTransportBase(self, peer_id_base, events);
    self->local = true;

    if (!buildUnixAddress(socket_path, &address)) {
        return false;
    }

    self->listen_fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0);
    if (self->listen_fd < 0) {
        return false;
    }

    unlink(socket_path);
    if (bind(self->listen_fd, (struct sockaddr *)&address, sizeof(address)) < 0) {
        return false;
    }
    if (chmod(socket_path, socket_mode) != 0) {
        return false;
    }

    return listen(self->listen_fd, LISTEN_BACKLOG) == 0;
}

bool TcpServerTransport_UnixSocketAnswers(const char *socket_path)
{
    struct sockaddr_un address;
    int32_t socket_fd;
    bool answers;

    if (!buildUnixAddress(socket_path, &address)) {
        return false;
    }

    socket_fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (socket_fd < 0) {
        return false;
    }

    answers = connect(socket_fd, (struct sockaddr *)&address, sizeof(address)) == 0 || errno == EAGAIN;
    close(socket_fd);

    return answers;
}

HubTransportPort *TcpServerTransport_Port(TcpServerTransport *self)
{
    return &self->port;
}

int32_t TcpServerTransport_ListenFd(const TcpServerTransport *self)
{
    return self->listen_fd;
}

int32_t TcpServerTransport_SlotFd(const TcpServerTransport *self, uint16_t slot)
{
    return self->peers[slot].channel.fd;
}

bool TcpServerTransport_SlotWantsWritable(const TcpServerTransport *self, uint16_t slot)
{
    return TcpChannel_HasPendingTx(&self->peers[slot].channel);
}

bool TcpServerTransport_SlotStalled(const TcpServerTransport *self, uint16_t slot)
{
    return TcpChannel_IsStalled(&self->peers[slot].channel);
}

uint32_t TcpServerTransport_SlotPeerId(const TcpServerTransport *self, uint16_t slot)
{
    return self->peers[slot].peer_id;
}

uint16_t TcpServerTransport_SlotsTouched(const TcpServerTransport *self)
{
    return self->slots_touched;
}

void TcpServerTransport_Cork(TcpServerTransport *self)
{
    self->corked = true;
}

void TcpServerTransport_Uncork(TcpServerTransport *self)
{
    TcpServerPeer *peer;
    uint16_t i;

    self->corked = false;
    for(i=0; i<self->staged_count; i++) {
        peer = &self->peers[self->staged_slots[i]];
        peer->staged = false;
        if (TcpChannel_IsBound(&peer->channel)) {
            flushPeer(self, peer);
        }
    }
    self->staged_count = 0;
}

void TcpServerTransport_RetryStalled(TcpServerTransport *self)
{
    uint16_t slot;

    if (!self->any_stalled) {
        return;
    }

    self->any_stalled = false;
    for(slot=0; slot<self->slots_touched; slot++) {
        if (TcpChannel_IsStalled(&self->peers[slot].channel)) {
            TcpServerTransport_OnSlotReadable(self, slot);
        }
    }
}

void TcpServerTransport_OnAcceptReady(TcpServerTransport *self)
{
    TcpServerPeer *peer;
    HubPeerConnectInfo info;
    struct sockaddr_storage remote;
    socklen_t remote_size;
    char origin[ORIGIN_TEXT_SIZE];
    char origin_host[ORIGIN_TEXT_SIZE];
    int32_t peer_fd;
    int32_t nodelay = 1;

    for (;;) {
        remote_size = sizeof(remote);
        peer_fd = AcceptReserve_Accept(self->listen_fd, (struct sockaddr *)&remote, &remote_size);
        if (peer_fd < 0) {
            return;
        }

        peer = findFreeSlot(self);
        if (peer == NULL) {
            close(peer_fd);
            continue;
        }

        setsockopt(peer_fd, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay));
        TcpChannel_Bind(&peer->channel, peer_fd);
        peer->peer_id = self->next_peer_id++;
        listPeer(self, peer);

        origin[0] = '\0';
        origin_host[0] = '\0';
        if (!self->local) {
            TcpKeepalive_Enable(peer_fd);
            ListenEndpoint_FormatOrigin(&remote, origin, sizeof(origin));
            ListenEndpoint_FormatHost(&remote, origin_host, sizeof(origin_host));
        }
        info.fingerprint_hex = NULL;
        info.origin = self->local ? NULL : origin;
        info.origin_host = self->local ? NULL : origin_host;
        info.transport_kind = self->local ? kPEER_TRANSPORT_UNIX : kPEER_TRANSPORT_TCP;
        info.local = self->local;
        self->events.on_peer_connected(self->events.context, peer->peer_id, &info, Clock_MonotonicUs());
    }
}

void TcpServerTransport_OnSlotReadable(TcpServerTransport *self, uint16_t slot)
{
    TcpServerPeer *peer = &self->peers[slot];
    TcpServerDispatch dispatch = { self, peer };
    MessageSink sink = { &dispatch, dispatchMessage };

    if (!TcpChannel_IsBound(&peer->channel)) {
        return;
    }

    if (!TcpChannel_Receive(&peer->channel, &sink)) {
        closePeer(self, peer, true);
        return;
    }
    if (TcpChannel_IsStalled(&peer->channel)) {
        self->any_stalled = true;
    }
}

void TcpServerTransport_OnSlotWritable(TcpServerTransport *self, uint16_t slot)
{
    TcpServerPeer *peer = &self->peers[slot];

    if (!TcpChannel_IsBound(&peer->channel)) {
        return;
    }

    if (!TcpChannel_Flush(&peer->channel)) {
        closePeer(self, peer, true);
        return;
    }

    if (self->events.on_peer_writable != NULL) {
        self->events.on_peer_writable(self->events.context, peer->peer_id);
    }
}

/* ---------- private: hub transport port ---------- */

static bool portSendControl(void *context, uint32_t peer_id, const uint8_t *data, size_t size)
{
    TcpServerTransport *self = context;
    TcpServerPeer *peer = findPeer(self, peer_id);

    if (peer == NULL) {
        return false;
    }
    if (!TcpChannel_Queue(&peer->channel, data, size)) {
        return false;
    }
    return flushPeer(self, peer);
}

static bool portSendFrame(void *context, uint32_t peer_id, uint8_t channel, const uint8_t *data, size_t size)
{
    TcpServerTransport *self = context;
    TcpServerPeer *peer;

    if (!portFrameFits(context, peer_id, channel, size)) {
        return false;
    }
    if (!self->corked) {
        return portSendControl(context, peer_id, data, size);
    }

    peer = findPeer(self, peer_id);
    TcpChannel_Queue(&peer->channel, data, size);
    if (TcpChannel_FreeTxSpace(&peer->channel) < TCP_CHANNEL_CORKED_SPACE_MIN) {
        return flushPeer(self, peer);
    }
    stagePeer(self, peer);

    return true;
}

static bool portFrameFits(void *context, uint32_t peer_id, uint8_t channel, size_t size)
{
    TcpServerTransport *self = context;
    TcpServerPeer *peer = findPeer(self, peer_id);

    (void)channel;

    return peer != NULL && TcpChannel_FreeTxSpace(&peer->channel) >= size;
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
    TcpServerTransport *self = context;
    TcpServerPeer *peer = findPeer(self, peer_id);

    if (peer != NULL) {
        closePeer(self, peer, false);
    }
}

/* ---------- private ---------- */

static void initTransportBase(TcpServerTransport *self, uint32_t peer_id_base, const HubTransportEvents *events)
{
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
    SlotIndex_Init(&self->slot_by_peer_id, self->peer_id_buckets, TCP_SERVER_PEER_ID_BUCKETS);
    for(slot=0; slot<TCP_SERVER_PEERS_MAX; slot++) {
        TcpChannel_Unbind(&self->peers[slot].channel);
    }
}

static bool buildUnixAddress(const char *socket_path, struct sockaddr_un *address)
{
    if (strlen(socket_path) >= sizeof(address->sun_path)) {
        return false;
    }

    memset(address, 0, sizeof(*address));
    address->sun_family = AF_UNIX;
    snprintf(address->sun_path, sizeof(address->sun_path), "%s", socket_path);

    return true;
}

static bool flushPeer(TcpServerTransport *self, TcpServerPeer *peer)
{
    if (!TcpChannel_Flush(&peer->channel)) {
        closePeer(self, peer, true);
        return false;
    }

    return true;
}

static void stagePeer(TcpServerTransport *self, TcpServerPeer *peer)
{
    if (peer->staged) {
        return;
    }

    peer->staged = true;
    self->staged_slots[self->staged_count] = (uint16_t)(peer - self->peers);
    self->staged_count++;
}

static TcpServerPeer *findPeer(TcpServerTransport *self, uint32_t peer_id)
{
    uint16_t slot;

    if (!SlotIndex_Find(&self->slot_by_peer_id, peer_id, &slot)) {
        return NULL;
    }

    return &self->peers[slot];
}

static void listPeer(TcpServerTransport *self, const TcpServerPeer *peer)
{
    uint16_t slot = (uint16_t)(peer - self->peers);

    SlotIndex_Put(&self->slot_by_peer_id, peer->peer_id, slot);
    if (slot >= self->slots_touched) {
        self->slots_touched = (uint16_t)(slot + 1);
    }
}

static TcpServerPeer *findFreeSlot(TcpServerTransport *self)
{
    uint16_t slot;

    for(slot=0; slot<TCP_SERVER_PEERS_MAX; slot++) {
        if (!TcpChannel_IsBound(&self->peers[slot].channel)) {
            return &self->peers[slot];
        }
    }

    return NULL;
}

static bool dispatchMessage(void *context, const uint8_t *message, size_t size)
{
    TcpServerDispatch *dispatch = context;
    TcpServerTransport *self = dispatch->transport;
    TcpServerPeer *peer = dispatch->peer;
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

static void closePeer(TcpServerTransport *self, TcpServerPeer *peer, bool notify)
{
    uint32_t peer_id = peer->peer_id;

    SlotIndex_Remove(&self->slot_by_peer_id, peer_id);
    close(peer->channel.fd);
    TcpChannel_Unbind(&peer->channel);

    if (notify) {
        self->events.on_peer_disconnected(self->events.context, peer_id, Clock_MonotonicUs());
    }
}
