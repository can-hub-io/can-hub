#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

/* The part of ESP-IDF's TWAI driver API the adapter uses. */

typedef struct FakeTwaiNode *twai_node_handle_t;

typedef enum {
    TWAI_ERROR_ACTIVE,
    TWAI_ERROR_WARNING,
    TWAI_ERROR_PASSIVE,
    TWAI_ERROR_BUS_OFF,
} twai_error_state_t;

typedef struct {
    uint32_t id;
    uint16_t dlc;
    uint32_t ide: 1;
    uint32_t rtr: 1;
    uint32_t fdf: 1;
    uint32_t brs: 1;
} twai_frame_header_t;

typedef struct {
    twai_frame_header_t header;
    uint8_t *buffer;
    size_t buffer_len;
} twai_frame_t;

typedef struct {
    bool is_tx_success;
    const twai_frame_t *done_tx_frame;
} twai_tx_done_event_data_t;

typedef struct {
    uint8_t unused;
} twai_rx_done_event_data_t;

typedef struct {
    twai_error_state_t old_sta;
    twai_error_state_t new_sta;
} twai_state_change_event_data_t;

typedef struct {
    bool (*on_tx_done)(twai_node_handle_t node, const twai_tx_done_event_data_t *event, void *context);
    bool (*on_rx_done)(twai_node_handle_t node, const twai_rx_done_event_data_t *event, void *context);
    bool (*on_state_change)(twai_node_handle_t node, const twai_state_change_event_data_t *event, void *context);
} twai_event_callbacks_t;

uint16_t twaifd_dlc2len(uint16_t dlc);
uint16_t twaifd_len2dlc(uint16_t length);

esp_err_t twai_node_register_event_callbacks(twai_node_handle_t node, const twai_event_callbacks_t *callbacks, void *context);
esp_err_t twai_node_enable(twai_node_handle_t node);
esp_err_t twai_node_disable(twai_node_handle_t node);
esp_err_t twai_node_delete(twai_node_handle_t node);
esp_err_t twai_node_recover(twai_node_handle_t node);
esp_err_t twai_node_transmit(twai_node_handle_t node, const twai_frame_t *frame, int32_t timeout_ms);
esp_err_t twai_node_receive_from_isr(twai_node_handle_t node, twai_frame_t *frame);
