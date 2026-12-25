#include "hub_transport_events_recorder.h"

#include <stdio.h>
#include <string.h>

static void onConnected(void *context, uint32_t peer_id, const HubPeerConnectInfo *info, uint64_t now_us);
static void onDisconnected(void *context, uint32_t peer_id, uint64_t now_us);
static void onControl(void *context, uint32_t peer_id, const uint8_t *data, size_t size, uint64_t now_us);
static bool onFrame(void *context, uint32_t peer_id, const uint8_t *data, size_t size);
static void onWritable(void *context, uint32_t peer_id);
static void copyText(char *destination, const char *text);

void HubTransportEventsRecorder_Reset(HubTransportEventsRecorder *self)
{
    memset(self, 0, sizeof(*self));
}

HubTransportEvents HubTransportEventsRecorder_Events(HubTransportEventsRecorder *self)
{
    HubTransportEvents events;

    events.context = self;
    events.on_peer_connected = onConnected;
    events.on_peer_disconnected = onDisconnected;
    events.on_peer_control = onControl;
    events.on_peer_frame = onFrame;
    events.on_peer_writable = onWritable;
    return events;
}

static void onConnected(void *context, uint32_t peer_id, const HubPeerConnectInfo *info, uint64_t now_us)
{
    HubTransportEventsRecorder *self = context;

    (void)now_us;
    if (self->connected < HUB_EVENTS_RECORDER_PEERS_MAX) {
        copyText(self->origins[self->connected], info->origin);
        copyText(self->origin_hosts[self->connected], info->origin_host);
    }
    copyText(self->last_fingerprint, info->fingerprint_hex);
    self->connected++;
    self->last_peer_id = peer_id;
    self->last_transport = info->transport_kind;
    self->last_local = info->local;
    self->last_had_origin = info->origin != NULL;
    self->last_had_fingerprint = info->fingerprint_hex != NULL;
}

static void onDisconnected(void *context, uint32_t peer_id, uint64_t now_us)
{
    HubTransportEventsRecorder *self = context;

    (void)now_us;
    self->disconnected++;
    self->disconnected_peer_id = peer_id;
}

static void onControl(void *context, uint32_t peer_id, const uint8_t *data, size_t size, uint64_t now_us)
{
    HubTransportEventsRecorder *self = context;

    (void)peer_id;
    (void)size;
    (void)now_us;
    self->controls++;
    self->last_control_type = data[0];
}

static bool onFrame(void *context, uint32_t peer_id, const uint8_t *data, size_t size)
{
    HubTransportEventsRecorder *self = context;

    (void)peer_id;
    (void)data;
    (void)size;
    if (self->refuse_frames) {
        return false;
    }
    self->frames++;
    return true;
}

static void onWritable(void *context, uint32_t peer_id)
{
    HubTransportEventsRecorder *self = context;

    (void)peer_id;
    self->writable++;
}

static void copyText(char *destination, const char *text)
{
    snprintf(destination, HUB_EVENTS_RECORDER_TEXT_SIZE, "%s", text != NULL ? text : "");
}
