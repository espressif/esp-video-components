/*
 * SPDX-FileCopyrightText: 2025-2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <assert.h>
#include <string.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include "freertos/timers.h"

#include "driver/gpio.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_cam_motor.h"
#include "esp_cam_motor_detect.h"
#include "dw9714_settings.h"
#include "dw9714.h"

#define DW9714_DEFAULT_FOCUS_POS (0)
#define DW9714_MAX_FOCUS_POS     1023
#define DW9714_MIN_FOCUS_POS     DW9714_DEFAULT_FOCUS_POS

#define DW9714_MOVING_TEST_EN (0)

#ifndef portTICK_RATE_MS
#define portTICK_RATE_MS portTICK_PERIOD_MS
#endif

#define delay_ms(ms)  vTaskDelay((ms > portTICK_PERIOD_MS ? ms/ portTICK_PERIOD_MS : 1))

/* vTaskDelay(n) can return on the next tick, so one call does not guarantee
 * n milliseconds. Block until the esp_timer deadline instead. */
static void dw9714_wait_until(int64_t deadline_us)
{
    while (esp_timer_get_time() < deadline_us) {
        vTaskDelay(1);
    }
}

static const char *TAG = "dw9714";

/* Device-owned copy of the accepted format and task-level mutex serializing
 * format switches, position reads/writes, and standby/power operations. */
typedef struct {
    esp_cam_motor_format_t format;
    SemaphoreHandle_t lock;
} dw9714_priv_t;

static const esp_cam_motor_format_t dw9714_format_info[] = {
    {
        .name = "LSC_mode_with_mclk01_src03",
        .mode = ESP_CAM_MOTOR_LSC_MODE,
        .step_period = {
            .period_in_us = 152,
            .codes_per_step = LSC_S32_CODES_PER_STEP, // Depends on LSC_SET_CODE
        },
        .init_position = DW9714_DEFAULT_FOCUS_POS,
        .regs = lsc_mode_mclk01_src03_init_list,
        .regs_size = ARRAY_SIZE(lsc_mode_mclk01_src03_init_list),
        .reserved = NULL,
    },
    {
        .name = "DLC_mode_with_mclk02_src17",
        .mode = ESP_CAM_MOTOR_DLC_MODE,
        .step_period = {
            .period_in_us = 4060,
            .codes_per_step = 1,
        },
        .init_position = DW9714_DEFAULT_FOCUS_POS,
        .regs = dlc_mode_mclk02_src17_init_list,
        .regs_size = ARRAY_SIZE(dlc_mode_mclk02_src17_init_list),
        .reserved = NULL,
    }
};

static esp_err_t dw9714_read(esp_sccb_io_handle_t sccb_handle, uint16_t *read_buf)
{
    return esp_sccb_receive_v16(sccb_handle, read_buf);
}

static esp_err_t dw9714_write(esp_sccb_io_handle_t sccb_handle, uint16_t data)
{
    return esp_sccb_transmit_v16(sccb_handle, data);
}

/* Write an array of vals. *written is the number of words acknowledged. */
static esp_err_t dw9714_write_array(esp_sccb_io_handle_t sccb_handle, dw9714_data_type_t *data_array, size_t array_size, size_t *written)
{
    size_t i = 0;
    esp_err_t ret = ESP_OK;
    while ((ret == ESP_OK) && (i < array_size)) {
        ret = dw9714_write(sccb_handle, data_array[i].val);
        if (ret == ESP_OK) {
            i++;
        }
    }
    if (written) {
        *written = i;
    }
    ESP_LOGD(TAG, "Set array done[i=%u]", (unsigned)i);
    return ret;
}

/* Write position code for an explicit motor mode. Updates cached position and
 * timestamp only when the SCCB write succeeds. */
static esp_err_t dw9714_write_pos_code(esp_cam_motor_device_t *dev, esp_cam_motor_mode_t mode, int pos)
{
    esp_err_t ret = ESP_FAIL;
    dw9714_data_type_t w_data = {0};

    if (pos > DW9714_MAX_FOCUS_POS) {
        pos = DW9714_MAX_FOCUS_POS;
    } else if (pos < DW9714_MIN_FOCUS_POS) {
        pos = DW9714_MIN_FOCUS_POS;
    }

    switch (mode) {
    case ESP_CAM_MOTOR_DLC_MODE:
    case ESP_CAM_MOTOR_DIRECT_MODE:
        w_data.d = pos;
        ret = dw9714_write(dev->sccb_handle, w_data.val);
        break;
    case ESP_CAM_MOTOR_LSC_MODE:
        w_data.val = LSC_SET_CODE(pos);
        ret = dw9714_write(dev->sccb_handle, w_data.val);
        break;
    default:
        ret = ESP_ERR_INVALID_ARG;
        break;
    }
    if (ret == ESP_OK) {
        // This is not accurate, because moving to the designated position usually takes some times.
        dev->current_position = pos;
        dev->moving_start_time = esp_timer_get_time();
    }
    return ret;
}

/* Set position code */
static esp_err_t dw9714_set_pos_code(esp_cam_motor_device_t *dev, int pos)
{
    dw9714_priv_t *priv = (dw9714_priv_t *)dev->priv;
    esp_err_t ret;

    if (priv == NULL || priv->lock == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    xSemaphoreTake(priv->lock, portMAX_DELAY);
    if (dev->cur_format == NULL) {
        ret = ESP_ERR_INVALID_STATE;
    } else {
        ret = dw9714_write_pos_code(dev, dev->cur_format->mode, pos);
    }
    xSemaphoreGive(priv->lock);
    return ret;
}

#if DW9714_MOVING_TEST_EN
#define DW9714_MOVING_TEST_STEP (10)

static int s_pos = DW9714_MIN_FOCUS_POS;
static int s_dir = 1;

static void wb_timer_callback(TimerHandle_t timer)
{
    uint16_t read_v1 = 0;
    esp_cam_motor_device_t *dev = (esp_cam_motor_device_t *)pvTimerGetTimerID(timer);

    dw9714_set_pos_code(dev, s_pos);
    dw9714_read(dev->sccb_handle, &read_v1);
    ESP_LOGW(TAG, "moving test pos=%d dir=%d read=0x%x", s_pos, s_dir, read_v1);

    /* Dwell one tick at each endpoint, then reverse with step 10.
     * Ascending: 0, 10, ..., 1020, 1023
     * Descending: 1013, 1003, ..., 3, 0
     */
    if (s_dir > 0) {
        if (s_pos >= DW9714_MAX_FOCUS_POS) {
            s_dir = -1;
            s_pos = DW9714_MAX_FOCUS_POS - DW9714_MOVING_TEST_STEP;
        } else {
            s_pos += DW9714_MOVING_TEST_STEP;
            if (s_pos > DW9714_MAX_FOCUS_POS) {
                s_pos = DW9714_MAX_FOCUS_POS;
            }
        }
    } else {
        if (s_pos <= DW9714_MIN_FOCUS_POS) {
            s_dir = 1;
            s_pos = DW9714_MIN_FOCUS_POS + DW9714_MOVING_TEST_STEP;
        } else {
            s_pos -= DW9714_MOVING_TEST_STEP;
            if (s_pos < DW9714_MIN_FOCUS_POS) {
                s_pos = DW9714_MIN_FOCUS_POS;
            }
        }
    }
}
#endif

static esp_err_t dw9714_query_para_desc(esp_cam_motor_device_t *dev, esp_cam_motor_param_desc_t *qdesc)
{
    esp_err_t ret = ESP_OK;
    switch (qdesc->id) {
    case ESP_CAM_MOTOR_POSITION_CODE:
        qdesc->type = ESP_CAM_SENSOR_PARAM_TYPE_NUMBER;
        qdesc->number.minimum = 0;
        qdesc->number.maximum = DW9714_MAX_FOCUS_POS;
        qdesc->number.step = 1;
        qdesc->default_value = DW9714_DEFAULT_FOCUS_POS;
        break;
    case ESP_CAM_MOTOR_MOVING_START_TIME:
        qdesc->type = ESP_CAM_SENSOR_PARAM_TYPE_U8;
        qdesc->u8.size = sizeof(int64_t);
        break;
    default: {
        ESP_LOGD(TAG, "id=%"PRIx32" is not supported", qdesc->id);
        ret = ESP_ERR_INVALID_ARG;
        break;
    }
    }
    return ret;
}

static esp_err_t dw9714_get_para_value(esp_cam_motor_device_t *dev, uint32_t id, void *arg, size_t size)
{
    ESP_CAM_SENSOR_NULL_POINTER_CHECK(TAG, dev);
    dw9714_priv_t *priv = (dw9714_priv_t *)dev->priv;
    esp_err_t ret = ESP_OK;

    if (priv == NULL || priv->lock == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    switch (id) {
    case ESP_CAM_MOTOR_POSITION_CODE:
        ESP_RETURN_ON_FALSE(arg && size >= sizeof(uint16_t), ESP_ERR_INVALID_ARG, TAG, "Para size err");
        break;
    case ESP_CAM_MOTOR_MOVING_START_TIME:
        ESP_RETURN_ON_FALSE(arg && size == sizeof(int64_t), ESP_ERR_INVALID_ARG, TAG, "Para size err");
        break;
    default:
        return ESP_ERR_NOT_SUPPORTED;
    }

    xSemaphoreTake(priv->lock, portMAX_DELAY);
    if (dev->cur_format == NULL) {
        ret = ESP_ERR_INVALID_STATE;
    } else if (id == ESP_CAM_MOTOR_POSITION_CODE) {
        /* V4L2 passes &ctrl->value from a packed struct, so arg may not be
         * 4-byte aligned. Use memcpy to avoid unaligned access. Write the full
         * 32-bit value for V4L2 so a reused control's high half is not stale. */
        if (size >= sizeof(int32_t)) {
            int32_t val = dev->current_position;
            memcpy(arg, &val, sizeof(val));
        } else {
            uint16_t val = (uint16_t)dev->current_position;
            memcpy(arg, &val, sizeof(val));
        }
    } else {
        int64_t val = dev->moving_start_time;
        memcpy(arg, &val, sizeof(val));
    }
    xSemaphoreGive(priv->lock);
    return ret;
}

/*Most important is speed and position*/
static esp_err_t dw9714_set_para_value(esp_cam_motor_device_t *dev, uint32_t id, const void *arg, size_t size)
{
    ESP_CAM_SENSOR_NULL_POINTER_CHECK(TAG, dev);
    esp_err_t ret = ESP_OK;

    switch (id) {
    case ESP_CAM_MOTOR_POSITION_CODE: {
        int value;

        ESP_RETURN_ON_FALSE(arg && size >= sizeof(int), ESP_ERR_INVALID_ARG, TAG, "Para size err");
        /* V4L2 passes &ctrl->value from a packed struct, so arg may not be
         * 4-byte aligned. Copy into a local scalar before use. */
        memcpy(&value, arg, sizeof(value));
        ret = dw9714_set_pos_code(dev, value);
        break;
    }
    default: {
        ESP_LOGE(TAG, "set id=%" PRIx32 " is not supported", id);
        ret = ESP_ERR_INVALID_ARG;
        break;
    }
    }

    return ret;
}

static esp_err_t dw9714_query_support_formats(esp_cam_motor_device_t *dev, esp_cam_motor_fmt_array_t *formats)
{
    ESP_CAM_SENSOR_NULL_POINTER_CHECK(TAG, dev);
    ESP_CAM_SENSOR_NULL_POINTER_CHECK(TAG, formats);

    formats->count = ARRAY_SIZE(dw9714_format_info);
    formats->fmt_array = &dw9714_format_info[0];
    return ESP_OK;
}

/* Init lists start with PROT_OFF. After that word is acknowledged (or after an
 * I2C timeout where the chip may still have ACKed PROT_OFF), a failure leaves
 * the chip unlocked, half-programmed, or at an uncertain DAC code. Optionally
 * rewrite the Kconfig mode list, then force PROT_ON and drop cur_format. */
static void dw9714_recover_after_failed_default(esp_cam_motor_device_t *dev, bool rewrite_mode)
{
    const esp_cam_motor_format_t *builtin = &dw9714_format_info[CONFIG_DW9714_FORMAT_INDEX_DEFAULT];

    if (rewrite_mode) {
        if (dw9714_write_array(dev->sccb_handle, (dw9714_data_type_t *)builtin->regs,
                               builtin->regs_size, NULL) != ESP_OK) {
            ESP_LOGE(TAG, "Rewrite default mode list failed");
        }
    }
    if (dw9714_write(dev->sccb_handle, PROT_ON) != ESP_OK) {
        ESP_LOGE(TAG, "Restore write protection failed");
    }
    dev->cur_format = NULL;
}

/**
 * @brief Apply the Kconfig default format once during detect().
 *
 * Runtime set_format is not supported; menuconfig selects the only format.
 */
static esp_err_t dw9714_apply_default_format(esp_cam_motor_device_t *dev)
{
    ESP_CAM_SENSOR_NULL_POINTER_CHECK(TAG, dev);

    esp_err_t ret = ESP_OK;
    size_t written = 0;
    const esp_cam_motor_format_t *builtin = &dw9714_format_info[CONFIG_DW9714_FORMAT_INDEX_DEFAULT];
    dw9714_priv_t *priv = (dw9714_priv_t *)dev->priv;
    if (priv == NULL || priv->lock == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    xSemaphoreTake(priv->lock, portMAX_DELAY);

    if (dev->cur_format != NULL) {
        ESP_LOGE(TAG, "default format already applied");
        assert(dev->cur_format == NULL);
        ret = ESP_ERR_INVALID_STATE;
        goto out;
    }

    ret = dw9714_write_array(dev->sccb_handle, (dw9714_data_type_t *)builtin->regs, builtin->regs_size, &written);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Set format vals fail (written=%zu)", written);
        /* written == 0 only means no word was confirmed acknowledged. An I2C
         * timeout can fire after the device ACKed PROT_OFF, so the chip may be
         * unlocked even when written == 0. Always attempt to restore protection. */
        dw9714_recover_after_failed_default(dev, false);
        ret = ESP_CAM_MOTOR_ERR_FAILED_SET_FORMAT;
        goto out;
    }

    /* POR clears the DAC only when VDD rises. A warm reboot leaves the previous
     * code, so write the builtin init_position before publishing cur_format. */
    ret = dw9714_write_pos_code(dev, builtin->mode, builtin->init_position);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Set init position fail");
        /* Mode list is already on the chip; rewrite it and force PROT_ON. */
        dw9714_recover_after_failed_default(dev, true);
        ret = ESP_CAM_MOTOR_ERR_FAILED_SET_POS;
        goto out;
    }

    priv->format = *builtin;
    dev->cur_format = &priv->format;

out:
    xSemaphoreGive(priv->lock);
    return ret;
}

static esp_err_t dw9714_set_format(esp_cam_motor_device_t *dev, const esp_cam_motor_format_t *format)
{
    (void)dev;
    (void)format;
    /* Format is selected in Kconfig and applied once in detect(). */
    return ESP_ERR_NOT_SUPPORTED;
}

static esp_err_t dw9714_get_format(esp_cam_motor_device_t *dev, esp_cam_motor_format_t *format)
{
    ESP_CAM_SENSOR_NULL_POINTER_CHECK(TAG, dev);
    ESP_CAM_SENSOR_NULL_POINTER_CHECK(TAG, format);
    dw9714_priv_t *priv = (dw9714_priv_t *)dev->priv;
    esp_err_t ret = ESP_OK;

    if (priv == NULL || priv->lock == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    xSemaphoreTake(priv->lock, portMAX_DELAY);
    if (dev->cur_format == NULL) {
        ret = ESP_ERR_INVALID_STATE;
    } else {
        memcpy(format, dev->cur_format, sizeof(esp_cam_motor_format_t));
    }
    xSemaphoreGive(priv->lock);
    return ret;
}

static esp_err_t dw9714_soft_standby(esp_cam_motor_device_t *dev, bool en)
{
    esp_err_t ret = ESP_OK;
    dw9714_data_type_t w_data = {0};
    int pos = dev->current_position;

    if (dev->cur_format == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    switch (dev->cur_format->mode) {
    case ESP_CAM_MOTOR_DLC_MODE:
    case ESP_CAM_MOTOR_DIRECT_MODE:
        w_data.d = (uint16_t)pos;
        break;
    case ESP_CAM_MOTOR_LSC_MODE:
        w_data.val = LSC_SET_CODE(pos);
        break;
    default:
        return ESP_ERR_INVALID_ARG;
    }

    w_data.pd = en ? 1 : 0;

    ESP_LOGD(TAG, "SW standby set val=0x%x", w_data.val);
    ret = dw9714_write(dev->sccb_handle, w_data.val);

    delay_ms(DW9714_WAIT_STABLE_TIME);

    return ret;
}

static esp_err_t dw9714_hw_power_on(esp_cam_motor_device_t *dev, bool en)
{
    esp_err_t ret = ESP_OK;

    if (dev->pwdn_pin >= 0) {
        gpio_config_t conf = { 0 };
        conf.pin_bit_mask = 1LL << dev->pwdn_pin;
        conf.mode = GPIO_MODE_OUTPUT;
        gpio_config(&conf);

        gpio_set_level(dev->pwdn_pin, en ? 1 : 0);
    }

    if (en) {
        /* Wait at least DW9714_WAIT_STABLE_TIME after shutdown release or
         * VDD power-on (when pwdn_pin == -1) before the first SCCB access. */
        dw9714_wait_until(esp_timer_get_time() + (int64_t)DW9714_WAIT_STABLE_TIME * 1000);
    }

    return ret;
}

static esp_err_t dw9714_read_check(esp_cam_motor_device_t *dev)
{
    uint16_t temp = 0x0;
    esp_err_t ret = dw9714_write(dev->sccb_handle, temp);
    ESP_RETURN_ON_FALSE(ret == ESP_OK, ret, TAG, "write failed");
    ret = dw9714_read(dev->sccb_handle, &temp);
    ESP_RETURN_ON_FALSE(ret == ESP_OK, ret, TAG, "read failed");

    return ret;
}

static esp_err_t dw9714_priv_ioctl(esp_cam_motor_device_t *dev, uint32_t cmd, void *arg)
{
    ESP_CAM_SENSOR_NULL_POINTER_CHECK(TAG, dev);
    ESP_CAM_SENSOR_NULL_POINTER_CHECK(TAG, arg);
    dw9714_priv_t *priv = (dw9714_priv_t *)dev->priv;
    esp_err_t ret = ESP_FAIL;

    if (priv == NULL || priv->lock == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    xSemaphoreTake(priv->lock, portMAX_DELAY);

    switch (cmd) {
    case ESP_CAM_MOTOR_IOC_HW_POWER_ON:
        ret = dw9714_hw_power_on(dev, *(int *)arg);
        break;
    case ESP_CAM_MOTOR_IOC_SW_STANDBY:
        ret = dw9714_soft_standby(dev, *(int *)arg);
        break;
    default:
        ret = ESP_ERR_INVALID_ARG;
        break;
    }

    xSemaphoreGive(priv->lock);
    return ret;
}

static esp_err_t dw9714_delete(esp_cam_motor_device_t *dev)
{
    ESP_LOGD(TAG, "del dw9714 (%p)", dev);
    if (dev) {
        dw9714_priv_t *priv = (dw9714_priv_t *)dev->priv;
        if (priv) {
            if (priv->lock) {
                vSemaphoreDelete(priv->lock);
            }
            free(priv);
            dev->priv = NULL;
        }
        free(dev);
    }

    return ESP_OK;
}

static const esp_cam_motor_ops_t dw9714_ops = {
    .query_para_desc = dw9714_query_para_desc,
    .get_para_value = dw9714_get_para_value,
    .set_para_value = dw9714_set_para_value,
    .query_support_formats = dw9714_query_support_formats,
    .set_format = dw9714_set_format,
    .get_format = dw9714_get_format,
    .priv_ioctl = dw9714_priv_ioctl,
    .del = dw9714_delete
};

esp_cam_motor_device_t *dw9714_detect(esp_cam_motor_config_t *config)
{
    esp_cam_motor_device_t *dev = NULL;
    dw9714_priv_t *priv = NULL;
    if (config == NULL) {
        return NULL;
    }

    dev = calloc(1, sizeof(esp_cam_motor_device_t));
    if (dev == NULL) {
        ESP_LOGE(TAG, "No memory for motor");
        return NULL;
    }

    priv = calloc(1, sizeof(dw9714_priv_t));
    if (priv == NULL) {
        ESP_LOGE(TAG, "No memory for motor priv");
        free(dev);
        return NULL;
    }

    priv->lock = xSemaphoreCreateMutex();
    if (priv->lock == NULL) {
        ESP_LOGE(TAG, "No memory for motor mutex");
        free(priv);
        free(dev);
        return NULL;
    }

    dev->name = (char *)TAG;
    dev->sccb_handle = config->sccb_handle;
    dev->reset_pin = config->reset_pin;
    dev->pwdn_pin = config->pwdn_pin;
    dev->signal_pin = -1;
    dev->ops = &dw9714_ops;
    dev->priv = priv;

    // Configure motor power
    if (dw9714_hw_power_on(dev, true) != ESP_OK) {
        ESP_LOGE(TAG, "Camera power on failed");
        goto err_free_handler;
    }

    /*
    * DW9714 always fails the first read and returns
    * zeroes for subsequent ones
    */
    if (dw9714_read_check(dev) != ESP_OK) {
        ESP_LOGE(TAG, "Read check failed");
        goto err_free_handler;
    }

    if (dw9714_apply_default_format(dev) != ESP_OK) {
        ESP_LOGE(TAG, "Set motor default fmt failed");
        goto err_free_handler;
    }

#if DW9714_MOVING_TEST_EN
    TimerHandle_t wb_timer_handle = xTimerCreate("wb_t", 1000 / portTICK_PERIOD_MS, pdTRUE,
                                    (void *)dev, wb_timer_callback);
    if (pdTRUE != xTimerStart(wb_timer_handle, portMAX_DELAY)) {
        ESP_LOGE(TAG, "Timer start err");
    }
#endif

    ESP_LOGI(TAG, "Detected Cam motor");

    return dev;

err_free_handler:
    dw9714_hw_power_on(dev, false);
    if (priv->lock) {
        vSemaphoreDelete(priv->lock);
    }
    free(priv);
    free(dev);

    return NULL;
}

#if CONFIG_CAM_MOTOR_DW9714_AUTO_DETECT
ESP_CAM_MOTOR_DETECT_FN(dw9714_detect, NULL, DW9714_SCCB_ADDR)
{
    return dw9714_detect(config);
}
#endif
