#include "platform/linux/quic/quic_stateless_reset.h"

#include <string.h>

#include <ngtcp2/ngtcp2_crypto.h>
#include <picotls/minicrypto.h>

#define LONG_HEADER_BIT 0x80
#define SHORT_HEADER_CID_OFFSET 1
#define RESET_SIZE_MIN (NGTCP2_MIN_STATELESS_RESET_RANDLEN + NGTCP2_STATELESS_RESET_TOKENLEN)
#define RESET_SIZE_MAX 43
#define MICROSECONDS_PER_SECOND 1000000

static const uint8_t secret_label[] = "can-hub stateless reset";

static bool admits(QuicStatelessReset *self, uint64_t now_us);

/* ---------- public ---------- */

bool QuicStatelessReset_Init(
    QuicStatelessReset *self,
    const uint8_t *identity_seed,
    size_t identity_seed_size,
    const struct sockaddr_storage *listen_address,
    socklen_t listen_address_length
)
{
    uint8_t extracted[PTLS_SHA256_DIGEST_SIZE];
    int32_t result;

    memset(self, 0, sizeof(*self));
    result = ptls_hkdf_extract(
        &ptls_minicrypto_sha256,
        extracted,
        ptls_iovec_init(listen_address, listen_address_length),
        ptls_iovec_init(identity_seed, identity_seed_size)
    );
    if (result == 0) {
        result = ptls_hkdf_expand(
            &ptls_minicrypto_sha256,
            self->secret,
            sizeof(self->secret),
            ptls_iovec_init(extracted, sizeof(extracted)),
            ptls_iovec_init(secret_label, sizeof(secret_label) - 1)
        );
    }
    ptls_clear_memory(extracted, sizeof(extracted));

    return result == 0;
}

size_t QuicStatelessReset_Answer(
    QuicStatelessReset *self,
    const uint8_t *packet,
    size_t packet_size,
    uint64_t now_us,
    uint8_t *reset,
    size_t reset_size
)
{
    uint8_t token[NGTCP2_STATELESS_RESET_TOKENLEN];
    uint8_t noise[RESET_SIZE_MAX - NGTCP2_STATELESS_RESET_TOKENLEN];
    size_t answer_size = packet_size > RESET_SIZE_MAX ? RESET_SIZE_MAX : packet_size - 1;
    ngtcp2_cid destination_cid;
    ngtcp2_ssize written;

    if (packet_size <= RESET_SIZE_MIN || (packet[0] & LONG_HEADER_BIT) != 0 || !admits(self, now_us)) {
        return 0;
    }

    ngtcp2_cid_init(&destination_cid, packet + SHORT_HEADER_CID_OFFSET, QUIC_CONNECTION_CID_LENGTH);
    if (ngtcp2_crypto_generate_stateless_reset_token(token, self->secret, sizeof(self->secret), &destination_cid) != 0) {
        return 0;
    }
    ptls_minicrypto_random_bytes(noise, sizeof(noise));
    written = ngtcp2_pkt_write_stateless_reset(
        reset,
        reset_size,
        token,
        noise,
        answer_size - NGTCP2_STATELESS_RESET_TOKENLEN
    );

    return written > 0 ? (size_t)written : 0;
}

/* ---------- private ---------- */

static bool admits(QuicStatelessReset *self, uint64_t now_us)
{
    if (now_us - self->second_started_us >= MICROSECONDS_PER_SECOND) {
        self->second_started_us = now_us;
        self->sent_this_second = 0;
    }
    if (self->sent_this_second >= QUIC_STATELESS_RESET_PER_SECOND_MAX) {
        return false;
    }
    self->sent_this_second++;

    return true;
}
