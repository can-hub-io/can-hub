#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "platform/linux/shared/message_framer.h"

#define QUIC_CONTROL_TX_BUFFER_SIZE 4096
#define QUIC_CONTROL_NO_STREAM (-1)

/*
 * Byte channel over one QUIC stream: TX retention until the peer acknowledges
 * (ngtcp2 does not copy stream data, so retained bytes must keep a stable
 * address while in flight), RX reassembly of length-delimited protocol
 * messages. The TX side is a ring buffer: acked bytes are reclaimed by
 * advancing the head, never by moving the still-in-flight tail. Pure buffer
 * logic, no I/O. Shared by the control plane and the reliable data streams,
 * which bring buffers of their own size: QuicControlStorage for the first.
 */
typedef struct {
    uint8_t *tx;
    size_t tx_capacity;
    uint8_t *rx;
    size_t rx_capacity;
} QuicStreamBuffers;

typedef struct {
    uint8_t tx[QUIC_CONTROL_TX_BUFFER_SIZE];
    uint8_t rx[MESSAGE_FRAMER_BUFFER_SIZE];
} QuicControlStorage;

typedef struct {
    int64_t stream_id;
    uint64_t tx_base_offset;
    uint8_t *tx_buffer;
    size_t tx_capacity;
    size_t tx_head;
    size_t tx_used;
    size_t tx_sent;
    bool finish_requested;
    bool finish_sent;
    MessageFramer framer;
} QuicControlChannel;

QuicStreamBuffers QuicControlStorage_Buffers(QuicControlStorage *self);
void QuicControlChannel_Reset(QuicControlChannel *self, QuicStreamBuffers buffers);
bool QuicControlChannel_CanQueue(const QuicControlChannel *self, size_t size);
size_t QuicControlChannel_RxPending(const QuicControlChannel *self);
bool QuicControlChannel_RxOversized(const QuicControlChannel *self);
bool QuicControlChannel_QueueTx(QuicControlChannel *self, const uint8_t *data, size_t size);
size_t QuicControlChannel_PendingTx(const QuicControlChannel *self, const uint8_t **data);
void QuicControlChannel_MarkSent(QuicControlChannel *self, size_t size);
void QuicControlChannel_MarkAcked(QuicControlChannel *self, uint64_t acked_end_offset);
void QuicControlChannel_RequestFinish(QuicControlChannel *self);
void QuicControlChannel_CancelFinish(QuicControlChannel *self);
bool QuicControlChannel_FinishDue(const QuicControlChannel *self);
void QuicControlChannel_MarkFinishSent(QuicControlChannel *self);
size_t QuicControlChannel_QueueRx(QuicControlChannel *self, const uint8_t *data, size_t size);
size_t QuicControlChannel_NextMessage(const QuicControlChannel *self, const uint8_t **message);
void QuicControlChannel_ConsumeMessage(QuicControlChannel *self, size_t size);
