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

/* 7-bit I2C slave address, TCS3448 datasheet DS001121 Table 8 */
#define TCS3448_SCCB_ADDR   0x59
#define TCS3448_PID         0x3448
#define TCS3448_SENSOR_NAME "TCS3448"

/**
 * @brief Power on TCS3448 SLS device and detect it on the given SCCB bus.
 *
 * @param[in] config Configuration related to device power-on and detection.
 * @return
 *      - Spectral Light Sensor device handle on success, otherwise NULL.
 */
esp_cam_sls_device_t *tcs3448_detect(const esp_cam_sls_config_t *config);

#ifdef __cplusplus
}
#endif
