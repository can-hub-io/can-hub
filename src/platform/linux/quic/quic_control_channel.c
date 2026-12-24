#include "platform/linux/quic/quic_control_channel.h"

#include <string.h>

#include "protocol/message_header.h"

/* ---------- public ---------- */

QuicStreamBuffers QuicControlStorage_Buffers(QuicControlStorage *self)
{
    QuicStreamBuffers buffers = { self->tx, sizeof(self->tx), self->rx, sizeof(self->rx) };

    return buffers;
}

void QuicControlChannel_Reset(QuicControlChannel *self, QuicStreamBuffers buffers)
{
    memset(self, 0, sizeof(*self));
    self->stream_id = QUIC_CONTROL_NO_STREAM;
    self->tx_buffer = buffers.tx;
    self->tx_capacity = buffers.tx_capacity;
    MessageFramer_Reset(&self->framer, buffers.rx, buffers.rx_capacity);
}

bool QuicControlChannel_CanQueue(const QuicControlChannel *self, size_t size)
{
    return !self->finish_requested && self->tx_used + size <= self->tx_capacity;
}

size_t QuicControlChannel_RxPending(const QuicControlChannel *self)
{
    return MessageFramer_Pending(&self->framer);
}

bool QuicControlChannel_RxOversized(const QuicControlChannel *self)
{
    return MessageFramer_IsOversized(&self->framer);
}

bool QuicControlChannel_QueueTx(QuicControlChannel *self, const uint8_t *data, size_t size)
{
    size_t write_index;
    size_t first_span;

    if (!QuicControlChannel_CanQueue(self, size)) {
        return false;
    }

    write_index = (self->tx_head + self->tx_used) % self->tx_capacity;
    first_span = self->tx_capacity - write_index;
    if (first_span >= size) {
        memcpy(self->tx_buffer + write_index, data, size);
    } else {
        memcpy(self->tx_buffer + write_index, data, first_span);
        memcpy(self->tx_buffer, data + first_span, size - first_span);
    }
    self->tx_used += size;

    return true;
}

size_t QuicControlChannel_PendingTx(const QuicControlChannel *self, const uint8_t **data)
{
    size_t start = (self->tx_head + self->tx_sent) % self->tx_capacity;
    size_t available = self->tx_used - self->tx_sent;
    size_t contiguous = self->tx_capacity - start;

    *data = self->tx_buffer + start;
    if (available < contiguous) {
        return available;
    }

    return contiguous;
}

void QuicControlChannel_MarkSent(QuicControlChannel *self, size_t size)
{
    self->tx_sent += size;
    if (self->tx_sent > self->tx_used) {
        self->tx_sent = self->tx_used;
    }
}

void QuicControlChannel_MarkAcked(QuicControlChannel *self, uint64_t acked_end_offset)
{
    size_t acked_bytes;

    if (acked_end_offset <= self->tx_base_offset) {
        return;
    }

    acked_bytes = (size_t)(acked_end_offset - self->tx_base_offset);
    if (acked_bytes > self->tx_used) {
        acked_bytes = self->tx_used;
    }

    self->tx_head = (self->tx_head + acked_bytes) % self->tx_capacity;
    self->tx_used -= acked_bytes;
    if (acked_bytes > self->tx_sent) {
        self->tx_sent = 0;
    } else {
        self->tx_sent -= acked_bytes;
    }
    self->tx_base_offset += acked_bytes;
}

void QuicControlChannel_RequestFinish(QuicControlChannel *self)
{
    self->finish_requested = true;
}

void QuicControlChannel_CancelFinish(QuicControlChannel *self)
{
    self->finish_requested = false;
}

bool QuicControlChannel_FinishDue(const QuicControlChannel *self)
{
    return self->finish_requested && !self->finish_sent && self->tx_sent == self->tx_used;
}

void QuicControlChannel_MarkFinishSent(QuicControlChannel *self)
{
    self->finish_sent = true;
}

size_t QuicControlChannel_QueueRx(QuicControlChannel *self, const uint8_t *data, size_t size)
{
    return MessageFramer_Push(&self->framer, data, size);
}

size_t QuicControlChannel_NextMessage(const QuicControlChannel *self, const uint8_t **message)
{
    return MessageFramer_NextMessage(&self->framer, message);
}

void QuicControlChannel_ConsumeMessage(QuicControlChannel *self, size_t size)
{
    MessageFramer_Consume(&self->framer, size);
}
