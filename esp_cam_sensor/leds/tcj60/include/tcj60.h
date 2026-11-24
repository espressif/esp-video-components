/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

#include "esp_cam_led_types.h"

/**
 * @brief Configure the LEDC PWM output and create the LED device, the LED is off after this call.
 *
 * @note On ESP-IDF >= 6.0, deleting the device or unwinding a failed detect deconfigures the LEDC
 *       channel, which briefly disables the PWM GPIO output driver before switching it back to plain
 *       GPIO output. If no independent enable pin (`gpio_en`) is wired and the PWM pin does not
 *       support pad hold, the board should bias the DIM line to the off level (pull-down for
 *       active-high, pull-up for active-low) to prevent a brief flash.
 *
 * @param[in] config Configuration of the LED, type must be ESP_CAM_LED_HW_TYPE_LEDC.
 * @return
 *      - Camera LED device handle on success, otherwise, failed.
 */
esp_cam_led_device_t *tcj60_detect(const esp_cam_led_config_t *config);

#ifdef __cplusplus
}
#endif
