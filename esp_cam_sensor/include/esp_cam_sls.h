/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include "esp_err.h"
#include "esp_check.h"
#include "esp_cam_sls_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Perform an ioctl request on the Spectral Light Sensor.
 *
 * @param[in] dev Spectral Light Sensor device handle.
 * @param[in] cmd The ioctl command, see esp_cam_sls_types.h.
 * @param[in] arg The argument accompanying the ioctl command.
 * @return
 *      - ESP_OK: Success
 *      - ESP_ERR_INVALID_ARG: Error in the passed arguments.
 *      - ESP_ERR_NOT_SUPPORTED: The Spectral Light Sensor driver does not support this cmd or arg.
 */
esp_err_t esp_cam_sls_ioctl(esp_cam_sls_device_t *dev, uint32_t cmd, void *arg);

/**
 * @brief Get the module name of the current Spectral Light Sensor device.
 *
 * @param[in] dev Spectral Light Sensor device handle.
 * @return
 *      - Spectral Light Sensor module name on success, or NULL
 */
const char *esp_cam_sls_get_name(esp_cam_sls_device_t *dev);

/**
 * @brief Delete Spectral Light Sensor device
 *
 * @param[in] dev Spectral Light Sensor device handle.
 * @return
 *        - ESP_OK: If Spectral Light Sensor is successfully deleted.
 */
esp_err_t esp_cam_sls_del_dev(esp_cam_sls_device_t *dev);

/**
 * @brief FreeRTOS timer callback: non-blocking give of @c sample_kick.
 *
 * Must not take @c lock, touch SCCB, or call vTaskDelay. Overdue periods coalesce
 * on the binary kick semaphore.
 */
void esp_cam_sls_timer_callback(TimerHandle_t timer);

/**
 * @brief Stop and delete a software timer, then wait until the timer daemon
 *        has finished the queued commands (and any in-flight callback).
 *
 * Uses a static join semaphore so allocation failure cannot skip STOP/DELETE.
 * Only after this returns ESP_OK is it safe to stop the sample worker and free
 * the device that was the timer ID. On failure the timer may still reference
 * that device — keep both and retry.
 */
esp_err_t esp_cam_sls_timer_stop_join(TimerHandle_t timer);

/**
 * @brief Create the sample worker task for background SCCB / integration work.
 *
 * @param[in] dev        Device (fields sample_* must be zeroed).
 * @param[in] sample_fn  Driver sample under @c lock (may block).
 * @param[in] task_name  FreeRTOS task name.
 */
esp_err_t esp_cam_sls_sample_worker_start(esp_cam_sls_device_t *dev,
        esp_cam_sls_sample_fn_t sample_fn,
        const char *task_name);

/**
 * @brief Set stop, give @c sample_kick, and join the sample worker before
 *        releasing SCCB / memory.
 *
 * Call after @c esp_cam_sls_timer_stop_join so the timer cannot enqueue more work.
 * Does not xTaskNotifyGive the worker — kick outlives a self-deleted task.
 */
esp_err_t esp_cam_sls_sample_worker_stop(esp_cam_sls_device_t *dev);

#ifdef __cplusplus
}
#endif
