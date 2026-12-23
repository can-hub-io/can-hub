#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "platform/linux/shared/host_resolver.h"
#include "platform/linux/tcp/tcp_channel.h"
#include "agent/ports/transport_events.h"
#include "agent/ports/transport_port.h"

#define TCP_HOST_MAX 256
#define TCP_PORT_TEXT_MAX 16

/*
 * Plaintext TCP transport: both planes share the single stream. Incoming
 * messages are reassembled and dispatched by type (FRAME to on_frame, the
 * rest to on_control). Partial writes are kept in a TX backlog so the
 * stream never corrupts; frames are dropped when the backlog cannot take
 * the whole message (best-effort plane). The connection fd is created per
 * connect — the platform loop must re-register it after each reconnect and
 * watch EPOLLOUT until the connection is established. While the host name
 * resolves, Fd() is the resolver's and readable once the addresses are in.
 * FdGeneration() changes whenever Fd() names a newly opened descriptor, so
 * the loop re-registers a closed fd whose number the next one reuses.
 */
typedef struct {
    TransportPort port;
    TransportEvents events;
    char host[TCP_HOST_MAX];
    char port_text[TCP_PORT_TEXT_MAX];
    TcpChannel channel;
    HostResolver resolver;
    uint32_t fd_generation;
    bool unix_socket;
    bool connecting;
    bool corked;
    bool connected;
} TcpClientTransport;

bool TcpClientTransport_Init(
    TcpClientTransport *self,
    const char *host,
    const char *port,
    const TransportEvents *events
);
bool TcpClientTransport_InitUnix(TcpClientTransport *self, const char *socket_path, const TransportEvents *events);
TransportPort *TcpClientTransport_Port(TcpClientTransport *self);
const HostResolver *TcpClientTransport_Resolver(const TcpClientTransport *self);
int32_t TcpClientTransport_Fd(const TcpClientTransport *self);
uint32_t TcpClientTransport_FdGeneration(const TcpClientTransport *self);
bool TcpClientTransport_WantsWritable(const TcpClientTransport *self);
void TcpClientTransport_Cork(TcpClientTransport *self);
void TcpClientTransport_Uncork(TcpClientTransport *self);
void TcpClientTransport_OnReadable(TcpClientTransport *self);
void TcpClientTransport_OnWritable(TcpClientTransport *self);
