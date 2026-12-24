#include "platform/linux/quic/quic_reliable_streams.h"

#include <stdlib.h>

#define CHANNEL_HEADER_SIZE 1

static bool findFreeSlot(const QuicReliableStreamSet *self, uint8_t *slot);
static bool findSlotById(const QuicReliableStreamSet *self, int64_t stream_id, uint8_t *slot);
static QuicReliableStream *claimSlot(QuicReliableStreamSet *self, uint8_t slot);
static QuicReliableStream *createStream(void);
static void releaseSlot(QuicReliableStreamSet *self, uint8_t slot);
static void beginClosing(QuicReliableStream *reliable);
static bool attachStorage(QuicReliableStream *reliable);
static void drainAndCredit(QuicReliableStream *reliable, QuicConnection *connection, QuicReliableFrameSink sink, void *context);
static QuicReliableStream *findClosing(const QuicReliableStreamSet *self, uint8_t channel);
static QuicReliableStream *findWaiting(const QuicReliableStreamSet *self, uint8_t channel);
static bool isWaiting(const QuicReliableStream *reliable);
static bool carriesChannel(const QuicReliableStream *reliable, uint8_t channel);
static void bindChannel(QuicReliableStream *reliable, uint8_t channel);
static bool holdsNothing(const QuicReliableStream *reliable);
static void discardWaiting(QuicReliableStreamSet *self, QuicReliableStream *waiting);
static void freeStream(QuicReliableStream *reliable);

/* ---------- public ---------- */

void QuicReliableStreams_Reset(QuicReliableStreamSet *self)
{
    uint8_t i;

    for(i=0; i<QUIC_RELIABLE_STREAMS_MAX; i++) {
        while (self->streams[i] != NULL) {
            releaseSlot(self, i);
        }
    }
}

QuicReliableStream *QuicReliableStreams_FindByChannel(QuicReliableStreamSet *self, uint8_t channel)
{
    QuicReliableStream *reliable;
    uint8_t i;

    for(i=0; i<QUIC_RELIABLE_STREAMS_MAX; i++) {
        reliable = self->streams[i];
        if (reliable != NULL && reliable->closing && reliable->successor != NULL) {
            reliable = reliable->successor;
        }
        if (reliable != NULL && !reliable->closing && carriesChannel(reliable, channel)) {
            return reliable;
        }
    }

    return NULL;
}

QuicReliableStream *QuicReliableStreams_FindById(QuicReliableStreamSet *self, int64_t stream_id)
{
    uint8_t slot;

    if (!findSlotById(self, stream_id, &slot)) {
        return NULL;
    }

    return self->streams[slot];
}

QuicReliableStream *QuicReliableStreams_Open(QuicReliableStreamSet *self, QuicConnection *connection, uint8_t channel)
{
    QuicReliableStream *reliable;
    int64_t stream_id;
    uint8_t slot;

    reliable = QuicReliableStreams_FindByChannel(self, channel);
    if (reliable != NULL) {
        return reliable;
    }
    if (!findFreeSlot(self, &slot)) {
        return NULL;
    }

    reliable = claimSlot(self, slot);
    if (reliable == NULL) {
        return NULL;
    }
    if (!QuicConnection_OpenControlStream(connection, &stream_id)) {
        releaseSlot(self, slot);
        return NULL;
    }
    reliable->stream.stream_id = stream_id;
    bindChannel(reliable, channel);

    return reliable;
}

QuicReliableStream *QuicReliableStreams_Adopt(QuicReliableStreamSet *self, int64_t stream_id)
{
    QuicReliableStream *reliable;
    uint8_t slot;

    if (!findFreeSlot(self, &slot)) {
        return NULL;
    }

    reliable = claimSlot(self, slot);
    if (reliable == NULL) {
        return NULL;
    }
    reliable->stream.stream_id = stream_id;

    return reliable;
}

bool QuicReliableStreams_Close(QuicReliableStreamSet *self, uint8_t channel)
{
    QuicReliableStream *reliable = QuicReliableStreams_FindByChannel(self, channel);

    if (reliable == NULL) {
        return false;
    }
    if (isWaiting(reliable) && holdsNothing(reliable)) {
        discardWaiting(self, reliable);
        return true;
    }

    beginClosing(reliable);

    return true;
}

bool QuicReliableStreams_IsClosing(const QuicReliableStreamSet *self, uint8_t channel)
{
    return findClosing(self, channel) != NULL || findWaiting(self, channel) != NULL;
}

QuicReliableStream *QuicReliableStreams_DeferReopen(QuicReliableStreamSet *self, uint8_t channel)
{
    QuicReliableStream *previous = findClosing(self, channel);
    QuicReliableStream *waiting = findWaiting(self, channel);

    if (waiting != NULL) {
        waiting->closing = false;
        QuicControlChannel_CancelFinish(&waiting->stream);
        return waiting;
    }
    if (previous == NULL) {
        return NULL;
    }

    waiting = createStream();
    if (waiting == NULL) {
        return NULL;
    }
    bindChannel(waiting, channel);
    previous->successor = waiting;

    return waiting;
}

QuicReliableStream *QuicReliableStreams_OpenWaiting(QuicReliableStreamSet *self, QuicConnection *connection)
{
    QuicReliableStream *reliable;
    int64_t stream_id;
    uint8_t i;

    for(i=0; i<QUIC_RELIABLE_STREAMS_MAX; i++) {
        reliable = self->streams[i];
        if (reliable == NULL || !isWaiting(reliable)) {
            continue;
        }
        if (!QuicConnection_OpenControlStream(connection, &stream_id)) {
            return NULL;
        }
        reliable->stream.stream_id = stream_id;
        return reliable;
    }

    return NULL;
}

void QuicReliableStreams_Finish(QuicReliableStreamSet *self, int64_t stream_id)
{
    QuicReliableStream *reliable = QuicReliableStreams_FindById(self, stream_id);

    if (reliable == NULL || reliable->closing) {
        return;
    }

    beginClosing(reliable);
}

void QuicReliableStreams_Release(QuicReliableStreamSet *self, int64_t stream_id)
{
    uint8_t slot;

    if (!findSlotById(self, stream_id, &slot)) {
        return;
    }
    if (QuicControlChannel_RxPending(&self->streams[slot]->stream) > 0) {
        self->streams[slot]->closed = true;
        return;
    }

    releaseSlot(self, slot);
}

void QuicReliableStreams_Receive(
    QuicReliableStream *reliable,
    QuicConnection *connection,
    const uint8_t *data,
    size_t size,
    QuicReliableFrameSink sink,
    void *context
)
{
    size_t offset = 0;
    size_t taken;

    if (!reliable->has_channel) {
        if (size == 0) {
            return;
        }
        reliable->channel = data[0];
        reliable->has_channel = true;
        offset = 1;
        QuicConnection_ExtendStreamCredit(connection, reliable->stream.stream_id, 1);
    }

    while (offset < size) {
        taken = QuicControlChannel_QueueRx(&reliable->stream, data + offset, size - offset);
        offset += taken;
        drainAndCredit(reliable, connection, sink, context);
        if (taken == 0) {
            break;
        }
    }
}

void QuicReliableStreams_RetryDrain(
    QuicReliableStreamSet *self,
    QuicConnection *connection,
    QuicReliableFrameSink sink,
    void *context
)
{
    QuicReliableStream *reliable;
    uint8_t i;

    for(i=0; i<QUIC_RELIABLE_STREAMS_MAX; i++) {
        reliable = self->streams[i];
        if (reliable == NULL) {
            continue;
        }
        if (QuicControlChannel_RxPending(&reliable->stream) > 0) {
            drainAndCredit(reliable, connection, sink, context);
        }
        if (reliable->closed && QuicControlChannel_RxPending(&reliable->stream) == 0) {
            releaseSlot(self, i);
        }
    }
}

bool QuicReliableStreams_Drain(QuicReliableStreamSet *self, QuicConnection *connection, const QuicEgressSink *sink)
{
    uint8_t i;

    for(i=0; i<QUIC_RELIABLE_STREAMS_MAX; i++) {
        if (self->streams[i] == NULL || isWaiting(self->streams[i])) {
            continue;
        }
        if (!QuicEgress_Drain(connection, &self->streams[i]->stream, sink)) {
            return false;
        }
    }

    return true;
}

/* ---------- private ---------- */

static bool findFreeSlot(const QuicReliableStreamSet *self, uint8_t *slot)
{
    uint8_t i;

    for(i=0; i<QUIC_RELIABLE_STREAMS_MAX; i++) {
        if (self->streams[i] == NULL) {
            *slot = i;
            return true;
        }
    }

    return false;
}

static bool findSlotById(const QuicReliableStreamSet *self, int64_t stream_id, uint8_t *slot)
{
    uint8_t i;

    for(i=0; i<QUIC_RELIABLE_STREAMS_MAX; i++) {
        if (self->streams[i] != NULL && self->streams[i]->stream.stream_id == stream_id) {
            *slot = i;
            return true;
        }
    }

    return false;
}

static QuicReliableStream *claimSlot(QuicReliableStreamSet *self, uint8_t slot)
{
    self->streams[slot] = createStream();

    return self->streams[slot];
}

static QuicReliableStream *createStream(void)
{
    QuicReliableStream *reliable = calloc(1, sizeof(*reliable));

    if (reliable == NULL) {
        return NULL;
    }

    if (!attachStorage(reliable)) {
        free(reliable);
        return NULL;
    }

    return reliable;
}

static void releaseSlot(QuicReliableStreamSet *self, uint8_t slot)
{
    QuicReliableStream *reliable = self->streams[slot];

    if (reliable == NULL) {
        return;
    }

    self->streams[slot] = reliable->successor;
    freeStream(reliable);
}

static void freeStream(QuicReliableStream *reliable)
{
    free(reliable->tx_storage);
    free(reliable->rx_storage);
    free(reliable);
}

static void beginClosing(QuicReliableStream *reliable)
{
    reliable->closing = true;
    QuicControlChannel_RequestFinish(&reliable->stream);
}

static bool attachStorage(QuicReliableStream *reliable)
{
    QuicStreamBuffers buffers;

    reliable->tx_storage = malloc(QUIC_RELIABLE_TX_BUFFER_SIZE);
    reliable->rx_storage = malloc(QUIC_RELIABLE_RX_BUFFER_SIZE);
    if (reliable->tx_storage == NULL || reliable->rx_storage == NULL) {
        free(reliable->tx_storage);
        free(reliable->rx_storage);
        return false;
    }

    buffers.tx = reliable->tx_storage;
    buffers.tx_capacity = QUIC_RELIABLE_TX_BUFFER_SIZE;
    buffers.rx = reliable->rx_storage;
    buffers.rx_capacity = QUIC_RELIABLE_RX_BUFFER_SIZE;
    QuicControlChannel_Reset(&reliable->stream, buffers);

    return true;
}

static void drainAndCredit(QuicReliableStream *reliable, QuicConnection *connection, QuicReliableFrameSink sink, void *context)
{
    const uint8_t *message;
    size_t message_size;
    size_t credited = 0;

    for (;;) {
        message_size = QuicControlChannel_NextMessage(&reliable->stream, &message);
        if (message_size == 0) {
            break;
        }
        if (!sink(context, message, message_size)) {
            break;
        }
        QuicControlChannel_ConsumeMessage(&reliable->stream, message_size);
        credited += message_size;
    }

    if (credited > 0) {
        QuicConnection_ExtendStreamCredit(connection, reliable->stream.stream_id, credited);
    }
}

static QuicReliableStream *findClosing(const QuicReliableStreamSet *self, uint8_t channel)
{
    QuicReliableStream *reliable;
    uint8_t i;

    for(i=0; i<QUIC_RELIABLE_STREAMS_MAX; i++) {
        reliable = self->streams[i];
        if (reliable != NULL && reliable->closing && !isWaiting(reliable) && carriesChannel(reliable, channel)) {
            return reliable;
        }
    }

    return NULL;
}

static QuicReliableStream *findWaiting(const QuicReliableStreamSet *self, uint8_t channel)
{
    QuicReliableStream *reliable;
    uint8_t i;

    for(i=0; i<QUIC_RELIABLE_STREAMS_MAX; i++) {
        reliable = self->streams[i];
        if (reliable != NULL && reliable->successor != NULL) {
            reliable = reliable->successor;
        }
        if (reliable != NULL && isWaiting(reliable) && carriesChannel(reliable, channel)) {
            return reliable;
        }
    }

    return NULL;
}

static bool isWaiting(const QuicReliableStream *reliable)
{
    return reliable->stream.stream_id == QUIC_CONTROL_NO_STREAM;
}

static bool carriesChannel(const QuicReliableStream *reliable, uint8_t channel)
{
    return reliable->has_channel && reliable->channel == channel;
}

static void bindChannel(QuicReliableStream *reliable, uint8_t channel)
{
    reliable->channel = channel;
    reliable->has_channel = true;
    QuicControlChannel_QueueTx(&reliable->stream, &channel, CHANNEL_HEADER_SIZE);
}

static bool holdsNothing(const QuicReliableStream *reliable)
{
    return reliable->stream.tx_used <= CHANNEL_HEADER_SIZE;
}

static void discardWaiting(QuicReliableStreamSet *self, QuicReliableStream *waiting)
{
    uint8_t i;

    for(i=0; i<QUIC_RELIABLE_STREAMS_MAX; i++) {
        if (self->streams[i] == waiting) {
            releaseSlot(self, i);
            return;
        }
        if (self->streams[i] != NULL && self->streams[i]->successor == waiting) {
            self->streams[i]->successor = NULL;
            freeStream(waiting);
            return;
        }
    }
}
