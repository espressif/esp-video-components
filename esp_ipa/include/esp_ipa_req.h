/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: ESPRESSIF MIT
 */

#pragma once

#include <stdint.h>
#include "esp_ipa_types.h"
#include "esp_ipa_cmd.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Request IDs definitions as follows:
 *
 *  | Algorithm 8-bit | Request ID 12-bit |  data size 12-bit |
 */

#define ESP_IPA_REQ_ALGO_OFFSET             24
#define ESP_IPA_REQ_ALGO_MASK               (0xffUL << ESP_IPA_REQ_ALGO_OFFSET)
#define ESP_IPA_REQ_ID_OFFSET               12
#define ESP_IPA_REQ_ID_MASK                 (0xfffUL << ESP_IPA_REQ_ID_OFFSET)
#define ESP_IPA_REQ_DATA_SIZE_OFFSET        0
#define ESP_IPA_REQ_DATA_SIZE_MASK          (0xfffUL << ESP_IPA_REQ_DATA_SIZE_OFFSET)

#define ESP_IPA_REQ(algo, id, data_size)    ((algo << ESP_IPA_REQ_ALGO_OFFSET) | (id << ESP_IPA_REQ_ID_OFFSET) | (data_size << ESP_IPA_REQ_DATA_SIZE_OFFSET))

#define ESP_IPA_REQ_ALGO_IR                 ESP_IPA_IOC_TYPE_IR

#define ESP_IPA_REQ_IR_ADJUST_BRIGHTNESS_RATIO  ESP_IPA_REQ(ESP_IPA_REQ_ALGO_IR, 0, sizeof(uint32_t))
#define ESP_IPA_REQ_IR_ADJUST_BRIGHTNESS_INFO   ESP_IPA_REQ(ESP_IPA_REQ_ALGO_IR, 1, sizeof(esp_ipa_req_ir_adjust_brightness_info_t))

typedef struct esp_ipa_req_ir_adjust_brightness_info {
    bool is_valid;
    float target_luma;
    float step_min;
    float cur_luma;
} esp_ipa_req_ir_adjust_brightness_info_t;

#ifdef __cplusplus
}
#endif
