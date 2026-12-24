#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "platform/linux/quic/quic_client_security.h"
#include "platform/linux/quic/quic_connection.h"
#include "platform/linux/quic/quic_control_channel.h"
#include "platform/linux/quic/quic_datagram_backlog.h"
#include "platform/linux/quic/quic_reliable_streams.h"
#include "platform/linux/quic/quic_udp_endpoint.h"
#include "platform/linux/shared/host_resolver.h"
#include "agent/ports/transport_events.h"
#include "agent/ports/transport_port.h"

#define QUIC_HOST_MAX 256
#define QUIC_PORT_TEXT_MAX 16
#ifndef QUIC_CLIENT_DATAGRAM_SLOTS
#define QUIC_CLIENT_DATAGRAM_SLOTS 1024
#endif

/*
 * QUIC client adapter for the agent: implements TransportPort over ngtcp2.
 * Control plane on one bidirectional stream (QuicControlChannel), data plane
 * on QUIC datagrams. The platform loop polls UdpFd/TimerFd and calls
 * OnUdpReadable/OnTimer; transport events are pushed via QuicTransportEvents.
 * While the host name resolves, UdpFd() is the resolver's and readable once
 * the addresses are in, so the loop must re-register it on every iteration.
 * FdGeneration() changes whenever UdpFd() names a newly opened descriptor,
 * so the loop re-registers a closed fd whose number the next one reuses.
 */

typedef struct {
    char host[QUIC_HOST_MAX];
    char port_text[QUIC_PORT_TEXT_MAX];
} QuicServerEndpoint;

typedef struct {
    TransportPort port;
    TransportEvents events;
    QuicServerEndpoint server;
    QuicUdpEndpoint udp;
    HostResolver resolver;
    QuicClientSecurity security;
    QuicClientSecurityConfig security_config;
    QuicControlChannel control;
    QuicControlStorage control_storage;
    QuicReliableStreamSet reliable_streams;
    QuicConnection connection;
    QuicDatagramSlot egress_slots[QUIC_CLIENT_DATAGRAM_SLOTS];
    QuicDatagramBacklog egress_backlog;
    uint32_t fd_generation;
    bool connected;
    bool dispatching;
    bool corked;
    bool flush_deferred;
    bool disconnect_pending;
    bool disconnect_notifies;
} QuicClientTransport;

bool QuicClientTransport_Init(
    QuicClientTransport *self,
    const char *host,
    const char *port,
    const TransportEvents *events,
    const QuicClientSecurityConfig *security_config
);
void QuicClientTransport_Close(QuicClientTransport *self);
TransportPort *QuicClientTransport_Port(QuicClientTransport *self);
const HostResolver *QuicClientTransport_Resolver(const QuicClientTransport *self);
int32_t QuicClientTransport_UdpFd(const QuicClientTransport *self);
uint32_t QuicClientTransport_FdGeneration(const QuicClientTransport *self);
int32_t QuicClientTransport_TimerFd(const QuicClientTransport *self);
void QuicClientTransport_OnUdpReadable(QuicClientTransport *self);
void QuicClientTransport_OnTimer(QuicClientTransport *self);
void QuicClientTransport_Cork(QuicClientTransport *self);
void QuicClientTransport_Uncork(QuicClientTransport *self);
