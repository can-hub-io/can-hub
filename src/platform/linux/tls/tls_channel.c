#include "platform/linux/tls/tls_channel.h"

#include <string.h>

#define PLAINTEXT_CHUNK_SIZE 4096

static bool advanceHandshake(TlsChannel *self, const uint8_t *data, size_t *size);
static bool decryptAndFrame(
    TlsChannel *self,
    const uint8_t *data,
    size_t size,
    size_t *consumed,
    const MessageSink *sink
);
static bool drainPlaintext(TlsChannel *self, const uint8_t *plaintext, size_t size, const MessageSink *sink);
static bool holdPlaintext(TlsChannel *self, const uint8_t *plaintext, size_t size);
static void releaseHeld(TlsChannel *self);

/* ---------- public ---------- */

void TlsChannel_Reset(TlsChannel *self)
{
    memset(self, 0, sizeof(*self));
    MessageFramer_Reset(&self->framer, self->framer_buffer, sizeof(self->framer_buffer));
    TlsPeerCertificate_Reset(&self->peer);
    ptls_buffer_init(&self->ciphertext, self->ciphertext_storage, sizeof(self->ciphertext_storage));
    ptls_buffer_init(&self->held, "", 0);
}

bool TlsChannel_Bind(TlsChannel *self, ptls_t *tls, const ptls_handshake_properties_t *properties)
{
    TlsChannel_Reset(self);
    self->tls = tls;
    self->state = kTLS_CHANNEL_STATE_HANDSHAKING;
    if (properties != NULL) {
        self->handshake_properties = *properties;
    }
    *ptls_get_data_ptr(tls) = &self->peer;

    return true;
}

void TlsChannel_Close(TlsChannel *self)
{
    if (self->tls != NULL) {
        ptls_free(self->tls);
    }
    ptls_buffer_dispose(&self->ciphertext);
    releaseHeld(self);

    TlsChannel_Reset(self);
}

bool TlsChannel_IsBound(const TlsChannel *self)
{
    return self->tls != NULL;
}

bool TlsChannel_IsEstablished(const TlsChannel *self)
{
    return self->state == kTLS_CHANNEL_STATE_ESTABLISHED;
}

bool TlsChannel_Pump(TlsChannel *self)
{
    if (self->state != kTLS_CHANNEL_STATE_HANDSHAKING || ptls_is_server(self->tls)) {
        return true;
    }

    self->handshake_started = true;

    return advanceHandshake(self, NULL, NULL);
}

bool TlsChannel_PushCiphertext(
    TlsChannel *self,
    const uint8_t *data,
    size_t size,
    size_t *consumed,
    const MessageSink *sink
)
{
    *consumed = size;

    if (self->state == kTLS_CHANNEL_STATE_HANDSHAKING) {
        /*
         * Before the ClientHello, ptls_handshake returns without writing
         * *inlen, so the pre-set *consumed would swallow the chunk. Nothing can
         * legitimately arrive before our own first flight.
         */
        if (!self->handshake_started && !ptls_is_server(self->tls)) {
            *consumed = 0;
            return true;
        }

        return advanceHandshake(self, data, consumed);
    }

    return decryptAndFrame(self, data, size, consumed, sink);
}

bool TlsChannel_IsStalled(const TlsChannel *self)
{
    return MessageFramer_IsStalled(&self->framer);
}

bool TlsChannel_RetryDrain(TlsChannel *self, const MessageSink *sink)
{
    size_t taken;

    for (;;) {
        MessageFramer_Drain(&self->framer, sink);
        if (!TlsChannel_IsBound(self) || TlsChannel_IsStalled(self)) {
            return true;
        }
        if (self->held_taken == self->held.off) {
            break;
        }

        taken = MessageFramer_Push(&self->framer, self->held.base + self->held_taken, self->held.off - self->held_taken);
        if (taken == 0) {
            return false;
        }
        self->held_taken += taken;
    }

    releaseHeld(self);

    return !self->failed_while_stalled;
}

size_t TlsChannel_PendingCiphertext(const TlsChannel *self)
{
    return self->ciphertext.off;
}

const uint8_t *TlsChannel_Ciphertext(const TlsChannel *self)
{
    return self->ciphertext.base;
}

void TlsChannel_ConsumeCiphertext(TlsChannel *self, size_t size)
{
    if (size >= self->ciphertext.off) {
        self->ciphertext.off = 0;
        return;
    }

    memmove(self->ciphertext.base, self->ciphertext.base + size, self->ciphertext.off - size);
    self->ciphertext.off -= size;
}

size_t TlsChannel_FreeTxSpace(const TlsChannel *self)
{
    if (self->ciphertext.off >= TLS_CHANNEL_CIPHERTEXT_HIGH_WATER) {
        return 0;
    }

    return TLS_CHANNEL_TX_BACKLOG_SIZE - self->tx_used;
}

bool TlsChannel_Queue(TlsChannel *self, const uint8_t *data, size_t size)
{
    if (self->tx_used + size > TLS_CHANNEL_TX_BACKLOG_SIZE) {
        return false;
    }

    memcpy(self->tx_backlog + self->tx_used, data, size);
    self->tx_used += size;

    return true;
}

/*
 * Encrypting is what moves bytes from the plaintext backlog into the pending
 * ciphertext, so it is also where backpressure has to stop: past the high
 * water mark the plaintext stays queued and FreeTxSpace reports nothing free,
 * which is the signal the hub pages its egress against.
 */
bool TlsChannel_Flush(TlsChannel *self)
{
    if (self->state != kTLS_CHANNEL_STATE_ESTABLISHED || self->tx_used == 0) {
        return true;
    }
    if (self->ciphertext.off >= TLS_CHANNEL_CIPHERTEXT_HIGH_WATER) {
        return true;
    }

    if (ptls_send(self->tls, &self->ciphertext, self->tx_backlog, self->tx_used) != 0) {
        return false;
    }
    self->tx_used = 0;

    return true;
}

bool TlsChannel_WantsWrite(const TlsChannel *self)
{
    return self->ciphertext.off > 0 || self->tx_used > 0;
}

bool TlsChannel_PeerFingerprint(const TlsChannel *self, char *fingerprint_hex)
{
    if (!self->peer.loaded) {
        return false;
    }
    memcpy(fingerprint_hex, self->peer.fingerprint, TLS_IDENTITY_FINGERPRINT_HEX_SIZE);

    return true;
}

const char *TlsChannel_CipherSuiteName(const TlsChannel *self)
{
    ptls_cipher_suite_t *suite;

    if (self->tls == NULL) {
        return NULL;
    }
    suite = ptls_get_cipher(self->tls);

    return suite != NULL ? suite->name : NULL;
}

/* ---------- private ---------- */

static bool advanceHandshake(TlsChannel *self, const uint8_t *data, size_t *size)
{
    int result;

    result = ptls_handshake(self->tls, &self->ciphertext, data, size, &self->handshake_properties);
    if (result == 0) {
        self->state = kTLS_CHANNEL_STATE_ESTABLISHED;
        return true;
    }

    return result == PTLS_ERROR_IN_PROGRESS;
}

static bool decryptAndFrame(
    TlsChannel *self,
    const uint8_t *data,
    size_t size,
    size_t *consumed,
    const MessageSink *sink
)
{
    uint8_t storage[PLAINTEXT_CHUNK_SIZE];
    ptls_buffer_t plaintext;
    size_t offset = 0;
    size_t taken;
    bool drained = true;
    bool failed = false;

    ptls_buffer_init(&plaintext, storage, sizeof(storage));

    while (offset < size) {
        taken = size - offset;
        if (ptls_receive(self->tls, &plaintext, data + offset, &taken) != 0) {
            failed = true;
            break;
        }
        offset += taken;
        if (taken == 0) {
            break;
        }
    }
    *consumed = offset;

    /*
     * Earlier iterations of the loop may already have decrypted whole
     * messages before a later record turned out to be an alert or malformed.
     * They are valid and have to reach the sink before the failure is
     * reported, or a close_notify riding in the same read silently eats them.
     */
    if (plaintext.off > 0) {
        drained = drainPlaintext(self, plaintext.base, plaintext.off, sink);
    }
    ptls_buffer_dispose(&plaintext);

    if (drained && failed && TlsChannel_IsStalled(self)) {
        self->failed_while_stalled = true;
        return true;
    }

    return drained && !failed;
}

static bool drainPlaintext(TlsChannel *self, const uint8_t *plaintext, size_t size, const MessageSink *sink)
{
    size_t offset = 0;
    size_t taken;

    while (offset < size) {
        if (TlsChannel_IsStalled(self)) {
            return holdPlaintext(self, plaintext + offset, size - offset);
        }
        taken = MessageFramer_Push(&self->framer, plaintext + offset, size - offset);
        offset += taken;
        MessageFramer_Drain(&self->framer, sink);
        if (!TlsChannel_IsBound(self)) {
            return true;
        }
        if (taken == 0) {
            return false;
        }
    }

    return true;
}

static bool holdPlaintext(TlsChannel *self, const uint8_t *plaintext, size_t size)
{
    return ptls_buffer__do_pushv(&self->held, plaintext, size) == 0;
}

static void releaseHeld(TlsChannel *self)
{
    ptls_buffer_dispose(&self->held);
    ptls_buffer_init(&self->held, "", 0);
    self->held_taken = 0;
}
