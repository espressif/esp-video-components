/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#pragma once

#include "esp_cam_sls_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 7-bit I2C slave address, AS7341 datasheet DS000504 */
#define AS7341_SCCB_ADDR    0x39
#define AS7341_PID          0x7341
#define AS7341_SENSOR_NAME  "AS7341"

/**
 * @brief Power on AS7341 SLS device and detect it on the given SCCB bus.
 *
 * @param[in] config Configuration related to device power-on and detection.
 * @return
 *      - Spectral Light Sensor device handle on success, otherwise NULL.
 */
esp_cam_sls_device_t *as7341_detect(const esp_cam_sls_config_t *config);

#ifdef __cplusplus
}
#endif
