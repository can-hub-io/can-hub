#pragma once

#include "esp_err.h"

#define TWAI_CLK_SRC_DEFAULT 4
#define ESP_CLK_TREE_SRC_FREQ_PRECISION_APPROX 2

esp_err_t esp_clk_tree_src_get_freq_hz(int32_t source, int32_t precision, uint32_t *frequency_hz);
