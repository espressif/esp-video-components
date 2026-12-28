/*
 * SPDX-FileCopyrightText: 2024-2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "sdkconfig.h"

#ifdef __cplusplus
extern "C" {
#endif

#include "esp_cam_sensor_types.h"
#include "sc2336_types.h"

#define SC2336_SCCB_ADDR   0x30
#define SC2336_PID         0xcb3a
#define SC2336_SENSOR_NAME "SC2336"

/**
 * @brief Power on camera sensor device and detect the device connected to the designated sccb bus.
 *
 * @param[in] config Configuration related to device power-on and detection.
 * @return
 *      - Camera device handle on success, otherwise, failed.
 */
esp_cam_sensor_device_t *sc2336_detect(esp_cam_sensor_config_t *config);

#if CONFIG_CAMERA_SC2336_TEST_HOOKS
/**
 * @brief Make the next @p count VTS high-byte (0x320e) writes fail (unit tests).
 *
 * Used to leave a mixed VTS after a partial set_fps (low byte committed).
 */
void sc2336_test_inject_fail_vts_h_writes(unsigned count);

/**
 * @brief Make the next @p count VTS low-byte (0x320f) writes fail (unit tests).
 *
 * Used to leave a short mixed VTS after a 20→30 fps upshift (high byte committed).
 */
void sc2336_test_inject_fail_vts_l_writes(unsigned count);

/**
 * @brief Make the next @p count VTS register reads fail (unit tests).
 *
 * Combined with VTS write failures, this leaves timing unknown after a
 * partial set_fps whose readback and restore both fail.
 */
void sc2336_test_inject_fail_vts_reads(unsigned count);

/**
 * @brief Make the next @p count shutter-register reads fail (unit tests).
 */
void sc2336_test_inject_fail_exp_reads(unsigned count);

/**
 * @brief Force the next exposure-known check to treat the cache as unknown.
 */
void sc2336_test_force_exposure_unknown(bool enable);

/**
 * @brief Delay the next SCCB read or write by @p delay_ms (unit tests).
 *
 * Used to keep a VIDIOC_S_PARM ioctl inside the sensor driver longer than a
 * join wait. The delay is consumed by the first SCCB access after it is armed.
 */
void sc2336_test_inject_sccb_delay_ms(unsigned delay_ms);

/**
 * @brief True after an injected SCCB delay has started.
 */
bool sc2336_test_sccb_delay_entered(void);

/** @brief Start recording SCCB read/write ops (clears the previous log). */
void sc2336_test_sccb_log_reset(void);

/** @brief Stop recording SCCB ops. */
void sc2336_test_sccb_log_stop(void);

unsigned sc2336_test_sccb_log_count(void);

bool sc2336_test_sccb_log_get(unsigned index, uint16_t *reg, uint8_t *val, bool *is_write);
#endif

#ifdef __cplusplus
}
#endif
