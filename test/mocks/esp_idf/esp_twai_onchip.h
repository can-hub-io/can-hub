#pragma once

#include "esp_twai.h"

typedef struct {
    uint32_t bitrate;
    uint16_t sp_permill;
} twai_timing_basic_config_t;

typedef struct {
    struct {
        int32_t tx;
        int32_t rx;
        int32_t quanta_clk_out;
        int32_t bus_off_indicator;
    } io_cfg;
    twai_timing_basic_config_t bit_timing;
    twai_timing_basic_config_t data_timing;
    int8_t fail_retry_cnt;
    uint32_t tx_queue_depth;
    struct {
        uint32_t enable_self_test: 1;
        uint32_t enable_loopback: 1;
        uint32_t enable_listen_only: 1;
    } flags;
} twai_onchip_node_config_t;

esp_err_t twai_new_node_onchip(const twai_onchip_node_config_t *config, twai_node_handle_t *node);
