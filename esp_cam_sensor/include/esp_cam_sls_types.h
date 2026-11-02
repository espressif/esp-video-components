/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <pthread.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "freertos/timers.h"
#include "esp_cam_sensor_types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SLS_TIMER_CREATE(name, period_ticks, cb, arg) \
    xTimerCreate(name, (TickType_t)(period_ticks), pdTRUE, arg, cb)
#define SLS_TIMER_START(timer)      xTimerStart((TimerHandle_t)(timer), portMAX_DELAY)
#define SLS_TIMER_STOP(timer)       xTimerStop((TimerHandle_t)(timer), portMAX_DELAY)
#define SLS_TIMER_DELETE(timer)     xTimerDelete((TimerHandle_t)(timer), portMAX_DELAY)
#define SLS_TIMER_CHANGE_PERIOD(timer, period_ticks) \
    xTimerChangePeriod((TimerHandle_t)(timer), (TickType_t)(period_ticks), portMAX_DELAY)
#define SLS_TIMER_IS_ACTIVE(timer)  xTimerIsTimerActive((TimerHandle_t)(timer))

/**
 * @brief Fixed-point scale for gain_x100 in acquisition settings.
 *        Example: gain_x100 = 100 means 1.00x; 1600 means 16.00x.
 */
#define ESP_CAM_SLS_FIXED_SCALE                     (100)

/**
 * @brief Scale for gain/tint-normalized basic channel values.
 *
 * basic = adc_count * ESP_CAM_SLS_BASIC_SCALE / (gain_x100 * integration_us)
 *
 * This removes the effect of the programmed gain and integration time so the
 * host algorithm can compare samples across AGC updates.
 */
#define ESP_CAM_SLS_BASIC_SCALE                     (100000000ULL)

/**
 * @brief Capability bits for Spectral Light Sensor
 */
#define ESP_CAM_SLS_CAP_FLICKER_5060                (1U << 0)  /*!< On-chip 50/60 Hz (100/120 Hz light) flicker flags */
#define ESP_CAM_SLS_CAP_SPECTRUM                    (1U << 1)  /*!< Multi-channel spectral ADC + basic data */
#define ESP_CAM_SLS_CAP_AUTO_ACQ                    (1U << 2)  /*!< Driver may auto-adjust gain and/or integration */
/* TODO: ESP_CAM_SLS_CAP_FLICKER_FFT — FIFO + FFT arbitrary flicker frequency */

/**
 * @brief Power-on operating mode (selected by driver format / Kconfig).
 *
 * Not changeable at runtime. Combined: spectrum (ALS) and on-chip 50/60 Hz
 * flicker run together (TCS3448: ALS_EN | FDEN).
 */
typedef enum {
    ESP_CAM_SLS_MODE_COMBINED = 0, /*!< Parallel: spectrum + on-chip 50/60 Hz flicker */
} esp_cam_sls_mode_t;

/**
 * @brief Device information filled after the driver applies its power-on format.
 *
 * channel_count / mode / caps reflect the Kconfig-selected working format
 * (e.g. TCS3448 combined 6/12/18CH). Query via ESP_CAM_SLS_IOCTL_GET_INFO.
 */
typedef struct {
    uint8_t  channel_count;   /*!< Number of spectral channels exposed by GET_SPECTRUM */
    esp_cam_sls_mode_t mode;  /*!< Power-on mode from set_format (not runtime-switchable) */
    uint32_t caps;            /*!< Capability bitmask, see ESP_CAM_SLS_CAP_* */
} esp_cam_sls_dev_info_t;

/**
 * @brief Named spectral ADC counts (device-specific mapping documented by the driver).
 *
 * Center wavelengths below are TCS3448 typical peaks (λp); AS7341/AS7343 differ
 * slightly. Unused channels may be left 0 when the current SMUX mode does not
 * fill them. Flicker-diode (FD) ADC is not part of this struct: current AS7341 /
 * TCS3448 formats expose on-chip 50/60 Hz status only via GET_FLICKER, and
 * channel_count excludes FD slots.
 */
typedef struct {
    uint16_t f1;              /*!< F1, center 407 nm */
    uint16_t f2;              /*!< F2, center 424 nm */
    uint16_t fz;              /*!< FZ, center 450 nm */
    uint16_t f3;              /*!< F3, center 473 nm */
    uint16_t f4;              /*!< F4, center 516 nm */
    uint16_t fy;              /*!< FY, center 560 nm */
    uint16_t f5;              /*!< F5, center 546 nm */
    uint16_t fxl;             /*!< FXL, center 596 nm */
    uint16_t f6;              /*!< F6, center 636 nm */
    uint16_t f7;              /*!< F7, center 687 nm */
    uint16_t f8;              /*!< F8, center 748 nm */
    uint16_t nir;             /*!< NIR, center 855 nm */
    uint16_t clear;           /*!< Clear, non filtered */
} esp_cam_sls_channel_adc_t;

/**
 * @brief Gain/tint-normalized basic channel values (algorithm input).
 *
 * basic = adc * ESP_CAM_SLS_BASIC_SCALE / (gain_x100 * integration_us)
 *
 * Same channel set as @c esp_cam_sls_channel_adc_t (no FD field).
 */
typedef struct {
    uint32_t f1;              /*!< F1, center 407 nm */
    uint32_t f2;              /*!< F2, center 424 nm */
    uint32_t fz;              /*!< FZ, center 450 nm */
    uint32_t f3;              /*!< F3, center 473 nm */
    uint32_t f4;              /*!< F4, center 516 nm */
    uint32_t fy;              /*!< FY, center 560 nm */
    uint32_t f5;              /*!< F5, center 546 nm */
    uint32_t fxl;             /*!< FXL, center 596 nm */
    uint32_t f6;              /*!< F6, center 636 nm */
    uint32_t f7;              /*!< F7, center 687 nm */
    uint32_t f8;              /*!< F8, center 748 nm */
    uint32_t nir;             /*!< NIR, center 855 nm */
    uint32_t clear;           /*!< Clear, non filtered */
} esp_cam_sls_channel_basic_t;

/**
 * @brief One spectral sample: ADC counts + basic (gain/tint stripped) values.
 *
 * adc:    sensor ADC counts under the gain/tint used for this sample.
 * basic:  adc with gain and integration time removed (see ESP_CAM_SLS_BASIC_SCALE).
 * gain_x100 / integration_us: acquisition actually used for this sample.
 */
typedef struct {
    esp_cam_sls_channel_adc_t adc;
    esp_cam_sls_channel_basic_t basic;
    uint32_t gain_x100;
    uint32_t integration_us;
    bool valid;               /*!< true if cache was updated at least once */
    bool sat;                 /*!< true if this sample was marked saturated (usually dropped) */
} esp_cam_sls_spectrum_t;

/**
 * @brief On-chip flicker detection result (50/60 Hz mains → 100/120 Hz light modulation).
 *
 * TODO: Extend with FIFO + FFT peak frequency (Hz) for arbitrary flicker.
 */
typedef struct {
    bool valid;               /*!< true if flicker engine produced a valid status sample */
    bool flicker_100hz;       /*!< Light flickering at 100 Hz (typically 50 Hz AC) */
    bool flicker_120hz;       /*!< Light flickering at 120 Hz (typically 60 Hz AC) */
    bool sat;                 /*!< Flicker ADC saturation indicated by device */
} esp_cam_sls_flicker_t;

/**
 * @brief Acquisition settings for the active mode.
 *
 * gain_x100 uses ESP_CAM_SLS_FIXED_SCALE: 100 = 1x, 50 = 0.5x, 204800 = 2048x.
 * Setting gain_x100 = 0 requests automatic gain control.
 * Setting integration_us = 0 requests automatic integration-time control.
 * Both may be 0 together (default): the driver adjusts gain first, then tint,
 * to keep channels out of saturation for the host algorithm.
 *
 * GET returns the values currently programmed (even under auto).
 * Controls the ALS engine (FD timing stays at driver default until a dedicated
 * FD ACQ API exists).
 */
typedef struct {
    uint32_t gain_x100;       /*!< 0 = auto gain */
    uint32_t integration_us;  /*!< 0 = auto integration */
} esp_cam_sls_acq_cfg_t;

/**
 * @brief Error codes
 */
#define ESP_CAM_SLS_ERR_BASE                        (ESP_CAM_SENSOR_ERR_BASE + ESP_CAM_SLS_ERR_OFFSET)
#define ESP_CAM_SLS_ERR_NOT_DETECTED               (ESP_CAM_SLS_ERR_BASE + 1)
#define ESP_CAM_SLS_ERR_NOT_SUPPORTED              (ESP_CAM_SLS_ERR_BASE + 2)
#define ESP_CAM_SLS_ERR_BUSY                       (ESP_CAM_SLS_ERR_BASE + 3)
#define ESP_CAM_SLS_ERR_NO_DATA                    (ESP_CAM_SLS_ERR_BASE + 4)

/*
 * @brief Spectral Light Sensor ioctl commands
 */
#define ESP_CAM_SLS_IOC_NUM                         ESP_CAM_SUBDEV_IOC_NUM
#define ESP_CAM_SLS_IOC_BASE                        (ESP_CAM_SENSOR_IOC_MAX + ESP_CAM_SLS_IOC_OFFSET)
#define ESP_CAM_SLS_IOCTL_GET_INFO                  ESP_CAM_SENSOR_IOC(ESP_CAM_SLS_IOC_BASE, sizeof(esp_cam_sls_dev_info_t))
#define ESP_CAM_SLS_IOCTL_GET_FLICKER               ESP_CAM_SENSOR_IOC(ESP_CAM_SLS_IOC_BASE + 0x01, sizeof(esp_cam_sls_flicker_t))
/**
 * Copy cached esp_cam_sls_spectrum_t (arg out).
 * Payload has both fields for the same sample:
 *   adc[]   — raw sensor ADC counts at gain_x100 / integration_us
 *   basic[] — gain/tint-normalized: adc * ESP_CAM_SLS_BASIC_SCALE / (gain_x100 * integration_us)
 * Pick .adc for hardware counts, .basic for algorithm input independent of AGC/tint.
 */
#define ESP_CAM_SLS_IOCTL_GET_SPECTRUM              ESP_CAM_SENSOR_IOC(ESP_CAM_SLS_IOC_BASE + 0x02, sizeof(esp_cam_sls_spectrum_t))
#define ESP_CAM_SLS_IOCTL_SET_SAMPLE_RATE           ESP_CAM_SENSOR_IOC(ESP_CAM_SLS_IOC_BASE + 0x03, sizeof(uint16_t))
#define ESP_CAM_SLS_IOCTL_GET_SAMPLE_RATE           ESP_CAM_SENSOR_IOC(ESP_CAM_SLS_IOC_BASE + 0x04, sizeof(uint16_t))
#define ESP_CAM_SLS_IOCTL_LOW_POWER_SWITCH          ESP_CAM_SENSOR_IOC(ESP_CAM_SLS_IOC_BASE + 0x05, sizeof(int))
#define ESP_CAM_SLS_IOCTL_FORCE_SAMPLE              ESP_CAM_SENSOR_IOC(ESP_CAM_SLS_IOC_BASE + 0x06, 0) /*!< Trigger one sample into cache */
#define ESP_CAM_SLS_IOCTL_SET_ACQ                   ESP_CAM_SENSOR_IOC(ESP_CAM_SLS_IOC_BASE + 0x07, sizeof(esp_cam_sls_acq_cfg_t))
#define ESP_CAM_SLS_IOCTL_GET_ACQ                   ESP_CAM_SENSOR_IOC(ESP_CAM_SLS_IOC_BASE + 0x08, sizeof(esp_cam_sls_acq_cfg_t))
#define ESP_CAM_SLS_IOC_MAX                         ESP_CAM_SENSOR_IOC(ESP_CAM_SLS_IOC_BASE + ESP_CAM_SLS_IOC_NUM, 0)

/**
 * @brief Spectral Light Sensor configuration
 *
 * Power-on mode/channel format comes from driver Kconfig via set_default_format();
 * it is not selected through this struct.
 */
typedef struct {
    uint16_t sample_rate_ticks;               /*!< Sampling period (FreeRTOS ticks); 0 = driver default */
    esp_sccb_io_handle_t sccb_handle;         /*!< SCCB/I2C handle from sccb_new_i2c_io */
    void *platform_data;                      /*!< Platform specific data */
} esp_cam_sls_config_t;

typedef struct _esp_cam_sls_ops esp_cam_sls_ops_t;
typedef struct _esp_cam_sls_device esp_cam_sls_device_t;

/**
 * @brief Driver sample callback run on the SLS sample task (may block on SCCB / vTaskDelay).
 */
typedef esp_err_t (*esp_cam_sls_sample_fn_t)(esp_cam_sls_device_t *dev);

/**
 * @brief Spectral Light Sensor device
 *
 * Background sampling: the FreeRTOS software timer gives @c sample_kick (binary;
 * extra gives coalesce). The sample task takes the kick, runs @c sample_update
 * under @c lock, then drains a pending kick so a sample longer than the period
 * does not immediately re-lock (which would starve lower-prio GET/delete on one
 * core). Stop/delete wake via the same kick — never xTaskNotifyGive after
 * @c sample_stop — so a dual-core race cannot notify a deleted worker TCB.
 * Do not block in the timer callback.
 */
struct _esp_cam_sls_device {
    const char *name;
    const esp_cam_sls_dev_info_t *info;       /*!< Filled by set_format at detect */
    uint16_t sample_rate_ticks;
    TimerHandle_t timer;
    TaskHandle_t sample_task;                 /*!< Cleared by sample_worker_stop after exit */
    SemaphoreHandle_t sample_kick;            /*!< Timer / stop wake; outlives the worker task */
    SemaphoreHandle_t sample_exit_done;       /*!< Given when sample_task finishes last @c dev access */
    esp_cam_sls_sample_fn_t sample_update;    /*!< Driver sample under lock */
    volatile bool sample_stop;                /*!< Set before giving sample_kick to exit */
    esp_sccb_io_handle_t sccb_handle;

    /* Cached measurement results (updated by background timer / FORCE_SAMPLE) */
    esp_cam_sls_spectrum_t spectrum;
    esp_cam_sls_flicker_t flicker;

    pthread_mutex_t lock;
    const esp_cam_sls_ops_t *ops;
    void *priv;                               /*!< Driver private data */
};

typedef struct _esp_cam_sls_ops {
    int (*priv_ioctl)(esp_cam_sls_device_t *dev, uint32_t cmd, void *arg);
    int (*del)(esp_cam_sls_device_t *dev);
} esp_cam_sls_ops_t;

#ifdef __cplusplus
}
#endif
