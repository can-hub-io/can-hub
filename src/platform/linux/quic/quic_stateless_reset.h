#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <ngtcp2/ngtcp2.h>
#include <sys/socket.h>

#include "platform/linux/quic/quic_connection.h"

/*
 * Stateless Reset (RFC 9000 §10.3): a hub that lost its connections in a crash
 * tells the peers that still use them, which otherwise find out when their idle
 * timeout runs out. A peer believes it because it carries the token it was given
 * with the connection id, derived from a secret that the restarted hub derives
 * again from its identity key.
 *
 * The listening address is part of the secret: two listeners with one identity
 * must not answer for each other, or a connection id seen on the network could
 * be replayed to the second one to end a connection of the first.
 *
 * A reset is always smaller than the packet it answers, so it cannot amplify
 * traffic nor bounce for ever, and their rate is bounded.
 */
#define QUIC_STATELESS_RESET_PER_SECOND_MAX 1000

typedef struct {
    uint8_t secret[QUIC_RESET_SECRET_SIZE];
    uint64_t second_started_us;
    uint16_t sent_this_second;
} QuicStatelessReset;

bool QuicStatelessReset_Init(
    QuicStatelessReset *self,
    const uint8_t *identity_seed,
    size_t identity_seed_size,
    const struct sockaddr_storage *listen_address,
    socklen_t listen_address_length
);

/* The size of the reset that answers the packet, 0 when it gets none. */
size_t QuicStatelessReset_Answer(
    QuicStatelessReset *self,
    const uint8_t *packet,
    size_t packet_size,
    uint64_t now_us,
    uint8_t *reset,
    size_t reset_size
);
