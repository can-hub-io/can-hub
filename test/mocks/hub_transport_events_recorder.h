#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "hub/ports/hub_transport_events.h"

#define HUB_EVENTS_RECORDER_PEERS_MAX 8
#define HUB_EVENTS_RECORDER_TEXT_SIZE 96

typedef struct {
    uint32_t connected;
    uint32_t disconnected;
    uint32_t controls;
    uint32_t frames;
    uint32_t writable;
    bool refuse_frames;
    uint32_t last_peer_id;
    uint32_t disconnected_peer_id;
    uint8_t last_transport;
    bool last_local;
    bool last_had_origin;
    bool last_had_fingerprint;
    char last_fingerprint[HUB_EVENTS_RECORDER_TEXT_SIZE];
    char origins[HUB_EVENTS_RECORDER_PEERS_MAX][HUB_EVENTS_RECORDER_TEXT_SIZE];
    char origin_hosts[HUB_EVENTS_RECORDER_PEERS_MAX][HUB_EVENTS_RECORDER_TEXT_SIZE];
    uint8_t last_control_type;
} HubTransportEventsRecorder;

void HubTransportEventsRecorder_Reset(HubTransportEventsRecorder *self);
HubTransportEvents HubTransportEventsRecorder_Events(HubTransportEventsRecorder *self);
