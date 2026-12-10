/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "sdkconfig.h"
#include "esp_log.h"
#include "esp_cam_sls_detect.h"

#if CONFIG_CAM_SLS_TCS3448
#include "tcs3448.h"
#endif
#if CONFIG_CAM_SLS_AS7341
#include "as7341.h"
#endif

esp_err_t esp_cam_sls_detect(const esp_cam_sls_config_t *config, esp_cam_sls_device_t **ret_dev)
{
    if (config == NULL || ret_dev == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    *ret_dev = NULL;

#if CONFIG_CAM_SLS_TCS3448
    *ret_dev = tcs3448_detect(config);
    if (*ret_dev != NULL) {
        return ESP_OK;
    }
#endif
#if CONFIG_CAM_SLS_AS7341
    *ret_dev = as7341_detect(config);
    if (*ret_dev != NULL) {
        return ESP_OK;
    }
#endif

#if !CONFIG_CAM_SLS_TCS3448 && !CONFIG_CAM_SLS_AS7341
    return ESP_ERR_NOT_SUPPORTED;
#else
    ESP_LOGE("sls_detect", "Failed to detect.");
    return ESP_ERR_NOT_FOUND;
#endif
}
