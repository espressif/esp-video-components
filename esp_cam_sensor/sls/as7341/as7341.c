/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <string.h>
#include <stdlib.h>
#include <limits.h>
#include <inttypes.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/semphr.h>
#include <freertos/timers.h>
#include "sdkconfig.h"
#include "esp_log.h"
#include "esp_check.h"
#include "esp_cam_sls.h"
#include "as7341.h"
#include "as7341_regs.h"

static const char *TAG = "as7341";

/*
 * Default spectral timing: tint ≈ (29+1)*(999+1)*2.78us ≈ 83.4 ms per cycle.
 * Full F1–F8 needs two SMUX cycles; flicker is a separate FDEN pass.
 */
#define AS7341_DEFAULT_ATIME            29
#define AS7341_DEFAULT_ASTEP            999
#define AS7341_DEFAULT_AGAIN            AS7341_AGAIN_1X
/*
 * Match working TCS3448 SLS default (~1 ms). SparkFun also uses 0x3FF;
 * sample_flicker tries both under FDEN.
 */
#define AS7341_DEFAULT_FD_TIME          359
#define AS7341_DEFAULT_FD_GAIN          AS7341_AGAIN_256X
#define AS7341_STEP_US_X100             278   /* 2.78 us * 100 */
#define AS7341_ADC_CHANNELS             6
#define AS7341_NAMED_CHANNELS           10    /* F1–F8 + Clear + NIR */
#define AS7341_SMUX_CFG_LEN             20
#define AS7341_POLL_MS                  10
#define AS7341_SMUX_TIMEOUT_MS          100
/*
 * 0x2C VALID is sticky (W1C). Must clear + re-arm under continuous FDEN or
 * the poll loop rereads the same “no freq” result forever. Adafruit 0x2C =
 * “unknown flicker”; 0x2D/0x2E = 100/120 Hz light.
 */
#define AS7341_FD_MIN_WAIT_MS           2000
#define AS7341_FD_REARM_MS              50
/* FD_PERS=1 → persistence 2^(1-1)=1. */
#define AS7341_FD_PERS                  1

/*
 * Auto-ACQ: ADC full scale is (ATIME+1)*(ASTEP+1) capped at 65535 (datasheet
 * §10.2.2). Nominal AGAIN steps are 2x, but §6 typical ratios can exceed that
 * (e.g. 64x→128x ≈2.1x) — use STEP_RATIO_X100 as the per-step optical bound.
 * After a sat-driven drop, hold raises until counts fall (hysteresis).
 */
#define AS7341_AUTO_GAIN_FAST_COUNTS    16
#define AS7341_AUTO_GAIN_MAX            AS7341_AGAIN_512X
#define AS7341_AUTO_GAIN_STEP_RATIO_X100  220U  /* §6 worst adjacent ≈2.1x → 2.20x */
#define AS7341_AUTO_TINT_MIN_US         1000U
#define AS7341_AUTO_TINT_MAX_US         100000U

/**
 * @brief Delay at least @p ms, never collapsing to vTaskDelay(0).
 *
 * With configTICK_RATE_HZ=100, pdMS_TO_TICKS(1..9) is 0 and busy-poll loops
 * finish before ALS/FD integration completes — spectrum/flicker then stay NO_DATA.
 */
static void as7341_delay_ms(uint32_t ms)
{
    TickType_t ticks = pdMS_TO_TICKS(ms);
    if (ticks < 1) {
        ticks = 1;
    }
    vTaskDelay(ticks);
}

static uint32_t as7341_elapsed_ms(TickType_t start_tick)
{
    return (uint32_t)((xTaskGetTickCount() - start_tick) * portTICK_PERIOD_MS);
}

/* gain_x100 indexed by AGAIN encoding 0..10 */
static const uint32_t s_again_x100[] = {
    50, 100, 200, 400, 800, 1600, 3200, 6400, 12800, 25600, 51200
};

/*
 * SMUX “magic” from ams / esp-as7341 / Adafruit:
 *   F1–F4 + Clear + NIR  → CH0..CH5
 *   F5–F8 + Clear + NIR  → CH0..CH5
 *   Flicker diode        → ADC5 only (FDEN path)
 */
static const uint8_t s_smux_f1f4_clear_nir[AS7341_SMUX_CFG_LEN] = {
    0x30, 0x01, 0x00, 0x00, 0x00, 0x42, 0x00, 0x00, 0x50, 0x00,
    0x00, 0x00, 0x20, 0x04, 0x00, 0x30, 0x01, 0x50, 0x00, 0x06,
};

static const uint8_t s_smux_f5f8_clear_nir[AS7341_SMUX_CFG_LEN] = {
    0x00, 0x00, 0x00, 0x40, 0x02, 0x00, 0x10, 0x03, 0x50, 0x10,
    0x03, 0x00, 0x00, 0x00, 0x24, 0x00, 0x00, 0x50, 0x00, 0x06,
};

static const uint8_t s_smux_flicker_adc5[AS7341_SMUX_CFG_LEN] = {
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x60,
};

typedef struct {
    uint8_t again;              /* Pending / next-apply AGAIN encoding */
    uint8_t atime;
    uint16_t astep;
    uint16_t fd_time;
    uint8_t fd_gain;
    uint32_t tint_us;           /* Pending tint derived from atime/astep */
    uint32_t gain_x100;         /* Pending gain*100 derived from again */
    uint32_t hw_tint_us;        /* Last successfully programmed tint (GET_ACQ) */
    uint32_t hw_gain_x100;      /* Last successfully programmed gain (GET_ACQ) */
    uint32_t fd_tint_us;
    uint32_t fd_gain_x100;
    bool want_low_power;
    bool auto_gain;
    bool auto_tint;
    bool auto_gain_hold;        /* After sat drop: block raise until counts fall */
    bool acq_dirty;
    uint8_t again_max;
    esp_cam_sls_dev_info_t info;
} as7341_priv_t;

static esp_err_t as7341_read8(esp_cam_sls_device_t *dev, uint8_t reg, uint8_t *val)
{
    return esp_sccb_transmit_receive_reg_a8v8(dev->sccb_handle, reg, val);
}

static esp_err_t as7341_write8(esp_cam_sls_device_t *dev, uint8_t reg, uint8_t val)
{
    return esp_sccb_transmit_reg_a8v8(dev->sccb_handle, reg, val);
}

static esp_err_t as7341_update_bits(esp_cam_sls_device_t *dev, uint8_t reg, uint8_t mask, uint8_t value)
{
    uint8_t cur = 0;
    esp_err_t ret = as7341_read8(dev, reg, &cur);
    if (ret != ESP_OK) {
        return ret;
    }
    cur = (uint8_t)((cur & ~mask) | (value & mask));
    return as7341_write8(dev, reg, cur);
}

static bool as7341_check_id(esp_cam_sls_device_t *dev)
{
    uint8_t id = 0;

    if (as7341_read8(dev, AS7341_REG_ID, &id) != ESP_OK) {
        return false;
    }
    if ((id & AS7341_CHIP_ID_MASK) != AS7341_CHIP_ID) {
        ESP_LOGW(TAG, "unexpected chip id 0x%02x", id);
        return false;
    }
    return true;
}

static uint32_t as7341_steps_to_us(uint32_t steps)
{
    return (steps * AS7341_STEP_US_X100) / 100U;
}

static uint8_t as7341_nearest_again(uint32_t gain_x100)
{
    uint8_t best = AS7341_AGAIN_1X;
    uint32_t best_err = UINT32_MAX;
    size_t i;

    for (i = 0; i < sizeof(s_again_x100) / sizeof(s_again_x100[0]); i++) {
        uint32_t err = (gain_x100 > s_again_x100[i]) ? (gain_x100 - s_again_x100[i])
                       : (s_again_x100[i] - gain_x100);
        if (err < best_err) {
            best_err = err;
            best = (uint8_t)i;
        }
    }
    return best;
}

static esp_err_t as7341_us_to_steps(uint32_t integration_us, uint32_t max_steps, uint32_t *steps_out)
{
    uint64_t steps;

    if (integration_us == 0 || steps_out == NULL || max_steps < 2) {
        return ESP_ERR_INVALID_ARG;
    }
    steps = ((uint64_t)integration_us * 100ULL + (AS7341_STEP_US_X100 / 2)) / AS7341_STEP_US_X100;
    if (steps < 2) {
        steps = 2;
    }
    if (steps > max_steps) {
        steps = max_steps;
    }
    *steps_out = (uint32_t)steps;
    return ESP_OK;
}

static void as7341_recalc_timing(as7341_priv_t *priv)
{
    uint32_t als_steps = ((uint32_t)priv->atime + 1U) * ((uint32_t)priv->astep + 1U);

    priv->tint_us = as7341_steps_to_us(als_steps);
    priv->fd_tint_us = as7341_steps_to_us(priv->fd_time);
    if (priv->again < sizeof(s_again_x100) / sizeof(s_again_x100[0])) {
        priv->gain_x100 = s_again_x100[priv->again];
    } else {
        priv->gain_x100 = 100;
    }
    if (priv->fd_gain < sizeof(s_again_x100) / sizeof(s_again_x100[0])) {
        priv->fd_gain_x100 = s_again_x100[priv->fd_gain];
    } else {
        priv->fd_gain_x100 = 100;
    }
}

static esp_err_t as7341_apply_spectral_config(esp_cam_sls_device_t *dev)
{
    as7341_priv_t *priv = (as7341_priv_t *)dev->priv;
    esp_err_t ret;

    ret = as7341_write8(dev, AS7341_REG_ATIME, priv->atime);
    if (ret != ESP_OK) {
        return ret;
    }
    ret = as7341_write8(dev, AS7341_REG_ASTEP_L, (uint8_t)(priv->astep & 0xff));
    if (ret != ESP_OK) {
        return ret;
    }
    ret = as7341_write8(dev, AS7341_REG_ASTEP_H, (uint8_t)((priv->astep >> 8) & 0xff));
    if (ret != ESP_OK) {
        return ret;
    }
    ret = as7341_write8(dev, AS7341_REG_CFG1, priv->again);
    if (ret != ESP_OK) {
        return ret;
    }
    /* Host spectral auto-ACQ: SP_AGC off. FD_AGC on for flicker SNR (dim scenes). */
    ret = as7341_update_bits(dev, AS7341_REG_CFG8,
                             AS7341_CFG8_SP_AGC | AS7341_CFG8_FD_AGC,
                             AS7341_CFG8_FD_AGC);
    if (ret != ESP_OK) {
        return ret;
    }
    ret = as7341_update_bits(dev, AS7341_REG_AGC_GAIN_MAX,
                             AS7341_AGC_FD_GAIN_MAX_MASK, AS7341_AGC_FD_GAIN_MAX_512X);
    if (ret != ESP_OK) {
        return ret;
    }
    as7341_recalc_timing(priv);
    /* GET_ACQ tracks successfully programmed values only. */
    priv->hw_gain_x100 = priv->gain_x100;
    priv->hw_tint_us = priv->tint_us;
    return ESP_OK;
}

static esp_err_t as7341_apply_flicker_config(esp_cam_sls_device_t *dev)
{
    as7341_priv_t *priv = (as7341_priv_t *)dev->priv;
    esp_err_t ret;
    uint8_t fd_time2;

    ret = as7341_write8(dev, AS7341_REG_FD_TIME1, (uint8_t)(priv->fd_time & 0xff));
    if (ret != ESP_OK) {
        return ret;
    }
    fd_time2 = (uint8_t)(((priv->fd_gain & 0x1f) << 3) | ((priv->fd_time >> 8) & 0x07));
    ret = as7341_write8(dev, AS7341_REG_FD_TIME2, fd_time2);
    if (ret != ESP_OK) {
        return ret;
    }
    /* Default FD_PERS=2 needs consecutive results; force 1 for single-shot samples. */
    return as7341_update_bits(dev, AS7341_REG_CFG10, AS7341_CFG10_FD_PERS_MASK, AS7341_FD_PERS);
}

static void as7341_fd_status_clear(esp_cam_sls_device_t *dev)
{
    /* W1C; ignore NACK — some transitions NACK this write (seen on bus). */
    (void)as7341_write8(dev, AS7341_REG_FD_STATUS,
                        (uint8_t)(AS7341_FD_STATUS_VALID |
                                  AS7341_FD_STATUS_100HZ_VALID |
                                  AS7341_FD_STATUS_120HZ_VALID |
                                  AS7341_FD_STATUS_SAT));
}

/**
 * @brief True when per-frequency VALID and detect bits are both set (datasheet §10.2.6).
 *
 * Bit2/3 = calculation valid; bit0/1 = flicker detected. VALID alone (e.g. 0x24/0x28)
 * is a negative result, not a detection.
 */
static bool as7341_fd_freq_detected(uint8_t fd, uint8_t valid_bit, uint8_t detect_bit)
{
    return ((fd & valid_bit) != 0) && ((fd & detect_bit) != 0);
}

static bool as7341_fd_has_freq(uint8_t fd)
{
    return as7341_fd_freq_detected(fd, AS7341_FD_STATUS_100HZ_VALID, AS7341_FD_STATUS_100HZ) ||
           as7341_fd_freq_detected(fd, AS7341_FD_STATUS_120HZ_VALID, AS7341_FD_STATUS_120HZ);
}

static void as7341_decode_flicker(esp_cam_sls_flicker_t *out, uint8_t fd)
{
    memset(out, 0, sizeof(*out));
    /* Keep measurement-valid even when both frequencies are negative. */
    out->valid = (fd & AS7341_FD_STATUS_VALID) != 0;
    out->sat = (fd & AS7341_FD_STATUS_SAT) != 0;
    out->flicker_100hz = as7341_fd_freq_detected(fd, AS7341_FD_STATUS_100HZ_VALID,
                         AS7341_FD_STATUS_100HZ);
    out->flicker_120hz = as7341_fd_freq_detected(fd, AS7341_FD_STATUS_120HZ_VALID,
                         AS7341_FD_STATUS_120HZ);
}

static esp_err_t as7341_smux_write_and_run(esp_cam_sls_device_t *dev, const uint8_t *cfg)
{
    esp_err_t ret;
    uint8_t enable = 0;
    TickType_t start;
    int i;

    ret = as7341_write8(dev, AS7341_REG_CFG6, AS7341_CFG6_SMUX_CMD_WRITE);
    if (ret != ESP_OK) {
        return ret;
    }
    for (i = 0; i < AS7341_SMUX_CFG_LEN; i++) {
        ret = as7341_write8(dev, (uint8_t)i, cfg[i]);
        if (ret != ESP_OK) {
            return ret;
        }
    }
    ret = as7341_write8(dev, AS7341_REG_ENABLE, AS7341_ENABLE_PON | AS7341_ENABLE_SMUXEN);
    if (ret != ESP_OK) {
        return ret;
    }
    /* SMUXEN self-clears when the command finishes. */
    start = xTaskGetTickCount();
    do {
        ret = as7341_read8(dev, AS7341_REG_ENABLE, &enable);
        if (ret != ESP_OK) {
            return ret;
        }
        if ((enable & AS7341_ENABLE_SMUXEN) == 0) {
            return ESP_OK;
        }
        as7341_delay_ms(AS7341_POLL_MS);
    } while (as7341_elapsed_ms(start) < AS7341_SMUX_TIMEOUT_MS);

    ESP_LOGW(TAG, "SMUX command timeout");
    return ESP_ERR_TIMEOUT;
}

static esp_err_t as7341_wait_avalid(esp_cam_sls_device_t *dev, uint32_t timeout_ms)
{
    uint8_t status2 = 0;
    esp_err_t ret;
    TickType_t start = xTaskGetTickCount();

    do {
        ret = as7341_read8(dev, AS7341_REG_STATUS2, &status2);
        if (ret != ESP_OK) {
            return ret;
        }
        if (status2 & AS7341_STATUS2_AVALID) {
            return ESP_OK;
        }
        as7341_delay_ms(AS7341_POLL_MS);
    } while (as7341_elapsed_ms(start) < timeout_ms);

    return ESP_ERR_TIMEOUT;
}

static void as7341_invalidate_cache(esp_cam_sls_device_t *dev)
{
    memset(&dev->spectrum, 0, sizeof(dev->spectrum));
    memset(&dev->flicker, 0, sizeof(dev->flicker));
}

static void as7341_set_tint_us(as7341_priv_t *priv, uint32_t tint_us)
{
    uint32_t steps;

    if (tint_us < AS7341_AUTO_TINT_MIN_US) {
        tint_us = AS7341_AUTO_TINT_MIN_US;
    }
    if (tint_us > AS7341_AUTO_TINT_MAX_US) {
        tint_us = AS7341_AUTO_TINT_MAX_US;
    }
    steps = (tint_us * 100U + (AS7341_STEP_US_X100 / 2U)) / AS7341_STEP_US_X100;
    if (steps < 2U) {
        steps = 2U;
    }
    if (steps > 65535U) {
        steps = 65535U;
    }
    priv->atime = 0;
    priv->astep = (uint16_t)(steps - 1U);
    as7341_recalc_timing(priv);
}

/** Spectral ADC full-scale counts for the programmed ATIME/ASTEP (datasheet §10.2.2). */
static uint32_t as7341_adc_full_scale(const as7341_priv_t *priv)
{
    uint32_t steps = ((uint32_t)priv->atime + 1U) * ((uint32_t)priv->astep + 1U);

    return (steps > 65535U) ? 65535U : steps;
}

/**
 * Max counts that still leave headroom for @p gain_steps more AGAIN steps,
 * using STEP_RATIO_X100 (not nominal 2x) as the per-step optical gain bound.
 */
static uint32_t as7341_raise_limit(uint32_t full_scale, unsigned gain_steps)
{
    uint64_t number = full_scale;
    uint64_t denom = 1;
    unsigned i;

    if (gain_steps == 0 || full_scale == 0) {
        return 0;
    }
    for (i = 0; i < gain_steps; i++) {
        number *= 100ULL;
        denom *= (uint64_t)AS7341_AUTO_GAIN_STEP_RATIO_X100;
    }
    number /= denom;
    if (number < 1ULL) {
        return 1U;
    }
    if (number > 65535ULL) {
        return 65535U;
    }
    return (uint32_t)number;
}

static void as7341_auto_acq_step(as7341_priv_t *priv, bool sat, uint16_t max_count)
{
    uint32_t full_scale;
    uint32_t raise_limit;
    uint32_t hold_release;

    if (!priv->auto_gain && !priv->auto_tint) {
        return;
    }

    if (sat) {
        if (priv->auto_gain && priv->again > AS7341_AGAIN_0_5X) {
            priv->again--;
            priv->auto_gain_hold = true;
            priv->acq_dirty = true;
        } else if (priv->auto_tint && priv->tint_us > AS7341_AUTO_TINT_MIN_US) {
            as7341_set_tint_us(priv, priv->tint_us / 2U);
            priv->auto_gain_hold = true;
            priv->acq_dirty = true;
        }
        return;
    }

    full_scale = as7341_adc_full_scale(priv);
    raise_limit = as7341_raise_limit(full_scale, 1U);
    hold_release = raise_limit / 2U;
    if (hold_release < 1U) {
        hold_release = 1U;
    }
    if (priv->auto_gain_hold) {
        if (max_count >= hold_release) {
            return;
        }
        priv->auto_gain_hold = false;
    }
    if (max_count >= raise_limit) {
        return;
    }

    if (priv->auto_gain && priv->again < priv->again_max) {
        priv->again++;
        priv->acq_dirty = true;
        if (max_count < AS7341_AUTO_GAIN_FAST_COUNTS &&
                max_count < as7341_raise_limit(full_scale, 2U) &&
                priv->again < priv->again_max) {
            priv->again++;
        }
    } else if (priv->auto_tint && priv->tint_us < AS7341_AUTO_TINT_MAX_US) {
        uint32_t next = priv->tint_us * 2U;
        if (next < priv->tint_us || next > AS7341_AUTO_TINT_MAX_US) {
            next = AS7341_AUTO_TINT_MAX_US;
        }
        as7341_set_tint_us(priv, next);
        priv->acq_dirty = true;
    }
}

static uint32_t as7341_adc_to_basic(uint16_t adc, uint32_t gain_x100, uint32_t tint_us)
{
    uint64_t denom = (uint64_t)(gain_x100 ? gain_x100 : 100U) * (uint64_t)(tint_us ? tint_us : 1U);
    return (uint32_t)(((uint64_t)adc * ESP_CAM_SLS_BASIC_SCALE) / denom);
}

static void as7341_fill_basic(esp_cam_sls_spectrum_t *sp)
{
    const uint16_t *adc = (const uint16_t *)&sp->adc;
    uint32_t *basic = (uint32_t *)&sp->basic;
    size_t i;

    for (i = 0; i < sizeof(sp->adc) / sizeof(uint16_t); i++) {
        basic[i] = as7341_adc_to_basic(adc[i], sp->gain_x100, sp->integration_us);
    }
}

/**
 * @brief One SMUX spectral integration: map → SP_EN → wait AVALID → burst read.
 */
static esp_err_t as7341_read_six_channels(esp_cam_sls_device_t *dev, const uint8_t *smux,
        uint16_t ch_out[AS7341_ADC_CHANNELS], bool *sat_out)
{
    as7341_priv_t *priv = (as7341_priv_t *)dev->priv;
    uint8_t buf[1 + 2 * AS7341_ADC_CHANNELS];
    uint32_t timeout_ms;
    esp_err_t ret;
    int i;

    ret = as7341_write8(dev, AS7341_REG_ENABLE, AS7341_ENABLE_PON);
    if (ret != ESP_OK) {
        return ret;
    }
    ret = as7341_smux_write_and_run(dev, smux);
    if (ret != ESP_OK) {
        return ret;
    }
    ret = as7341_write8(dev, AS7341_REG_ENABLE, AS7341_ENABLE_PON | AS7341_ENABLE_SP_EN);
    if (ret != ESP_OK) {
        return ret;
    }

    /* Allow ~2x integration + margin for autozero / first sample. */
    timeout_ms = (priv->tint_us / 1000U) * 2U + 100U;
    if (timeout_ms < 100U) {
        timeout_ms = 100U;
    }
    ret = as7341_wait_avalid(dev, timeout_ms);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "AVALID timeout (%" PRIu32 " ms, tint=%" PRIu32 " us)",
                 timeout_ms, priv->tint_us);
        (void)as7341_write8(dev, AS7341_REG_ENABLE, AS7341_ENABLE_PON);
        return ESP_ERR_INVALID_STATE;
    }

    /* Reading ASTATUS latches concurrent CH0..CH5 (datasheet 10.2.7). */
    ret = esp_sccb_transmit_receive_reg_a8(dev->sccb_handle, AS7341_REG_ASTATUS, buf, sizeof(buf));
    (void)as7341_write8(dev, AS7341_REG_ENABLE, AS7341_ENABLE_PON);
    if (ret != ESP_OK) {
        return ret;
    }

    for (i = 0; i < AS7341_ADC_CHANNELS; i++) {
        ch_out[i] = (uint16_t)buf[1 + 2 * i] | ((uint16_t)buf[2 + 2 * i] << 8);
    }
    if (sat_out) {
        *sat_out = (buf[0] & AS7341_ASTATUS_ASAT) != 0;
    }
    return ESP_OK;
}

static esp_err_t as7341_sample_spectral(esp_cam_sls_device_t *dev)
{
    as7341_priv_t *priv = (as7341_priv_t *)dev->priv;
    uint16_t lo[AS7341_ADC_CHANNELS] = {0};
    uint16_t hi[AS7341_ADC_CHANNELS] = {0};
    uint16_t max_count = 0;
    bool sat_lo = false;
    bool sat_hi = false;
    esp_err_t ret;
    int i;

    if (priv->acq_dirty) {
        ret = as7341_apply_spectral_config(dev);
        if (ret != ESP_OK) {
            return ret;
        }
        priv->acq_dirty = false;
    }

    ret = as7341_read_six_channels(dev, s_smux_f1f4_clear_nir, lo, &sat_lo);
    if (ret != ESP_OK) {
        return ret;
    }
    ret = as7341_read_six_channels(dev, s_smux_f5f8_clear_nir, hi, &sat_hi);
    if (ret != ESP_OK) {
        return ret;
    }

    for (i = 0; i < AS7341_ADC_CHANNELS; i++) {
        if (lo[i] > max_count) {
            max_count = lo[i];
        }
        if (hi[i] > max_count) {
            max_count = hi[i];
        }
    }

    if (sat_lo || sat_hi) {
        ESP_LOGW(TAG, "spectral saturation at gain idx %u tint=%" PRIu32 "us, dropping",
                 priv->again, priv->tint_us);
        memset(&dev->spectrum, 0, sizeof(dev->spectrum));
        as7341_auto_acq_step(priv, true, max_count);
        return ESP_ERR_INVALID_STATE;
    }

    memset(&dev->spectrum, 0, sizeof(dev->spectrum));
    /* F1–F4 + Clear + NIR from first SMUX; F5–F8 (+ Clear/NIR refresh) from second. */
    dev->spectrum.adc.f1 = lo[0];
    dev->spectrum.adc.f2 = lo[1];
    dev->spectrum.adc.f3 = lo[2];
    dev->spectrum.adc.f4 = lo[3];
    dev->spectrum.adc.clear = lo[4];
    dev->spectrum.adc.nir = lo[5];
    dev->spectrum.adc.f5 = hi[0];
    dev->spectrum.adc.f6 = hi[1];
    dev->spectrum.adc.f7 = hi[2];
    dev->spectrum.adc.f8 = hi[3];
    /* Prefer second-cycle Clear/NIR (same photodiodes, fresher sample). */
    if (hi[4] != 0) {
        dev->spectrum.adc.clear = hi[4];
    }
    if (hi[5] != 0) {
        dev->spectrum.adc.nir = hi[5];
    }
    /* FZ/FY/FXL unused on AS7341 — left 0. */

    as7341_recalc_timing(priv);
    /* Frame stamp = ACQ actually on the chip for this sample (not pending). */
    dev->spectrum.gain_x100 = priv->hw_gain_x100;
    dev->spectrum.integration_us = priv->hw_tint_us;
    as7341_fill_basic(&dev->spectrum);
    dev->spectrum.sat = false;
    dev->spectrum.valid = true;

    as7341_auto_acq_step(priv, false, max_count);
    return ESP_OK;
}

static esp_err_t as7341_sample_flicker(esp_cam_sls_device_t *dev)
{
    /*
     * Adafruit detectFlickerHz + TCS3448 ESP32 flicker:
     *   PON → SMUX(flicker→ADC5) → FD_TIME/GAIN (FDEN=0) → ENABLE=0x41
     * 0x2C is sticky: clear VALID and keep FDEN running so AGC / persistence
     * can produce 0x2D (100 Hz light / 50 Hz mains) or 0x2E (120 Hz).
     */
    static const uint16_t s_fd_times[] = {
        359,    /* ≈1 ms — same as working TCS3448 SLS default */
        0x3FF,  /* ≈2.84 ms — SparkFun max */
    };
    as7341_priv_t *priv = (as7341_priv_t *)dev->priv;
    uint8_t fd = 0;
    uint8_t enable = 0;
    uint8_t status6 = 0;
    esp_err_t ret;
    size_t ti;

    ret = as7341_update_bits(dev, AS7341_REG_CFG0, AS7341_CFG0_REG_BANK, 0);
    if (ret != ESP_OK) {
        return ret;
    }
    ret = as7341_write8(dev, AS7341_REG_ENABLE, AS7341_ENABLE_PON);
    if (ret != ESP_OK) {
        return ret;
    }
    (void)as7341_write8(dev, AS7341_REG_STATUS6, AS7341_STATUS6_FD_TRIG);

    ret = as7341_write8(dev, AS7341_REG_CFG9, AS7341_CFG9_SIEN_SMUX);
    if (ret != ESP_OK) {
        return ret;
    }
    ret = as7341_write8(dev, AS7341_REG_INTENAB, AS7341_INTENAB_SIEN);
    if (ret != ESP_OK) {
        return ret;
    }
    ret = as7341_smux_write_and_run(dev, s_smux_flicker_adc5);
    if (ret != ESP_OK) {
        return ret;
    }

    /* FD_AGC uses this as the starting gain; max is 512x via AGC_GAIN_MAX. */
    priv->fd_gain = AS7341_DEFAULT_FD_GAIN;

    for (ti = 0; ti < sizeof(s_fd_times) / sizeof(s_fd_times[0]); ti++) {
        TickType_t start;

        priv->fd_time = s_fd_times[ti];
        as7341_recalc_timing(priv);

        ret = as7341_write8(dev, AS7341_REG_ENABLE, AS7341_ENABLE_PON);
        if (ret != ESP_OK) {
            return ret;
        }
        ret = as7341_apply_flicker_config(dev);
        if (ret != ESP_OK) {
            return ret;
        }
        as7341_fd_status_clear(dev);
        ret = as7341_write8(dev, AS7341_REG_ENABLE,
                            AS7341_ENABLE_PON | AS7341_ENABLE_FDEN);
        if (ret != ESP_OK) {
            return ret;
        }

        start = xTaskGetTickCount();
        do {
            ret = as7341_read8(dev, AS7341_REG_FD_STATUS, &fd);
            if (ret != ESP_OK) {
                (void)as7341_write8(dev, AS7341_REG_ENABLE, AS7341_ENABLE_PON);
                return ret;
            }
            if (fd & AS7341_FD_STATUS_VALID) {
                if (as7341_fd_has_freq(fd)) {
                    goto fd_done;
                }
                /* Sticky 0x2C — W1C so the engine publishes a fresh result. */
                as7341_fd_status_clear(dev);
                as7341_delay_ms(AS7341_FD_REARM_MS);
                continue;
            }
            as7341_delay_ms(AS7341_POLL_MS);
        } while (as7341_elapsed_ms(start) < AS7341_FD_MIN_WAIT_MS);

        ESP_LOGD(TAG, "FD_TIME=%u → last fd=0x%02x (no freq yet)",
                 (unsigned)priv->fd_time, fd);
    }

fd_done:
    if (fd & AS7341_FD_STATUS_VALID) {
        as7341_decode_flicker(&dev->flicker, fd);
        ESP_LOGD(TAG, "FD_STATUS=0x%02x fd_time=%u → 50Hz=%d 60Hz=%d sat=%d",
                 fd, (unsigned)priv->fd_time,
                 (int)dev->flicker.flicker_100hz, (int)dev->flicker.flicker_120hz,
                 (int)dev->flicker.sat);
        as7341_fd_status_clear(dev);
    } else {
        memset(&dev->flicker, 0, sizeof(dev->flicker));
        (void)as7341_read8(dev, AS7341_REG_ENABLE, &enable);
        (void)as7341_read8(dev, AS7341_REG_STATUS6, &status6);
        ESP_LOGW(TAG, "FD_STATUS no detect (fd=0x%02x enable=0x%02x status6=0x%02x)",
                 fd, enable, status6);
    }

    (void)as7341_write8(dev, AS7341_REG_INTENAB, 0);
    (void)as7341_write8(dev, AS7341_REG_CFG9, 0);
    (void)as7341_write8(dev, AS7341_REG_ENABLE, AS7341_ENABLE_PON);
    return (fd & AS7341_FD_STATUS_VALID) ? ESP_OK : ESP_ERR_INVALID_STATE;
}

/**
 * @brief Combined sample: 2× spectral SMUX + on-chip 50/60 Hz flicker flags.
 *
 * Unlike TCS3448 auto-SMUX, AS7341 has only 6 ADCs; FDEN steals ADC5, so
 * spectrum and flicker cannot share one integration. One cycle does both.
 */
static esp_err_t as7341_sample_update(esp_cam_sls_device_t *dev)
{
    as7341_priv_t *priv = (as7341_priv_t *)dev->priv;
    esp_err_t ret_spec;
    esp_err_t ret_fd;

    /* Timer stop is async; skip if LP was armed before this locked callback. */
    if (priv->want_low_power) {
        return ESP_ERR_INVALID_STATE;
    }

    ret_spec = as7341_sample_spectral(dev);
    ret_fd = as7341_sample_flicker(dev);
    if (ret_spec == ESP_OK || ret_fd == ESP_OK) {
        return ESP_OK;
    }
    if (ret_spec == ESP_ERR_INVALID_STATE || ret_fd == ESP_ERR_INVALID_STATE) {
        return ESP_ERR_INVALID_STATE;
    }
    return (ret_spec != ESP_OK) ? ret_spec : ret_fd;
}

static esp_err_t as7341_enable_combined(esp_cam_sls_device_t *dev)
{
    esp_err_t ret = as7341_write8(dev, AS7341_REG_ENABLE, AS7341_ENABLE_PON);
    if (ret != ESP_OK) {
        return ret;
    }
    ret = as7341_apply_spectral_config(dev);
    if (ret != ESP_OK) {
        return ret;
    }
    ret = as7341_apply_flicker_config(dev);
    if (ret != ESP_OK) {
        return ret;
    }
    /* Engines are started per sample_update (SMUX reconfig each cycle). */
    return ESP_OK;
}

static esp_err_t as7341_set_acq_locked(esp_cam_sls_device_t *dev, const esp_cam_sls_acq_cfg_t *cfg)
{
    as7341_priv_t *priv = (as7341_priv_t *)dev->priv;
    uint32_t steps = 0;
    esp_err_t ret;

    priv->auto_gain = (cfg->gain_x100 == 0);
    priv->auto_tint = (cfg->integration_us == 0);
    priv->auto_gain_hold = false;
    if (!priv->auto_gain) {
        priv->again = as7341_nearest_again(cfg->gain_x100);
    }
    if (!priv->auto_tint) {
        ret = as7341_us_to_steps(cfg->integration_us, 65535, &steps);
        if (ret != ESP_OK) {
            return ret;
        }
        priv->atime = 0;
        priv->astep = (uint16_t)(steps - 1U);
    }
    as7341_recalc_timing(priv);
    if (!priv->want_low_power) {
        ret = as7341_enable_combined(dev);
        if (ret != ESP_OK) {
            priv->acq_dirty = true;
            return ret;
        }
        priv->acq_dirty = false;
    } else {
        /* Pending until wake / next spectral apply. */
        priv->acq_dirty = true;
    }
    as7341_invalidate_cache(dev);
    return ESP_OK;
}

static esp_err_t as7341_enter_idle(esp_cam_sls_device_t *dev)
{
    return as7341_write8(dev, AS7341_REG_ENABLE, AS7341_ENABLE_PON);
}

static esp_err_t as7341_priv_ioctl(esp_cam_sls_device_t *dev, uint32_t cmd, void *arg)
{
    ESP_CAM_SENSOR_NULL_POINTER_CHECK(TAG, dev);
    as7341_priv_t *priv = (as7341_priv_t *)dev->priv;
    esp_err_t ret = ESP_OK;

    switch (cmd) {
    case ESP_CAM_SLS_IOCTL_GET_INFO:
        ESP_CAM_SENSOR_NULL_POINTER_CHECK(TAG, arg);
        memcpy((esp_cam_sls_dev_info_t *)arg, dev->info, sizeof(esp_cam_sls_dev_info_t));
        break;

    case ESP_CAM_SLS_IOCTL_GET_FLICKER:
        ESP_CAM_SENSOR_NULL_POINTER_CHECK(TAG, arg);
        if (pthread_mutex_lock(&dev->lock) != 0) {
            return ESP_ERR_INVALID_STATE;
        }
        if (!dev->flicker.valid) {
            pthread_mutex_unlock(&dev->lock);
            return ESP_CAM_SLS_ERR_NO_DATA;
        }
        *(esp_cam_sls_flicker_t *)arg = dev->flicker;
        pthread_mutex_unlock(&dev->lock);
        break;

    case ESP_CAM_SLS_IOCTL_GET_SPECTRUM:
        /* Out: full spectrum cache — .adc = raw counts, .basic = gain/tint-normalized. */
        ESP_CAM_SENSOR_NULL_POINTER_CHECK(TAG, arg);
        if (pthread_mutex_lock(&dev->lock) != 0) {
            return ESP_ERR_INVALID_STATE;
        }
        if (!dev->spectrum.valid) {
            pthread_mutex_unlock(&dev->lock);
            return ESP_CAM_SLS_ERR_NO_DATA;
        }
        *(esp_cam_sls_spectrum_t *)arg = dev->spectrum;
        pthread_mutex_unlock(&dev->lock);
        break;

    case ESP_CAM_SLS_IOCTL_SET_SAMPLE_RATE: {
        ESP_CAM_SENSOR_NULL_POINTER_CHECK(TAG, arg);
        uint16_t period_ticks = *(uint16_t *)arg;
        bool keep_stopped;
        if (period_ticks == 0) {
            return ESP_ERR_INVALID_ARG;
        }
        if (pthread_mutex_lock(&dev->lock) != 0) {
            return ESP_ERR_INVALID_STATE;
        }
        if (dev->timer == NULL) {
            pthread_mutex_unlock(&dev->lock);
            return ESP_ERR_INVALID_STATE;
        }
        keep_stopped = priv->want_low_power;
        if (SLS_TIMER_CHANGE_PERIOD(dev->timer, period_ticks) != pdPASS) {
            pthread_mutex_unlock(&dev->lock);
            return ESP_FAIL;
        }
        if (keep_stopped) {
            SLS_TIMER_STOP(dev->timer);
        }
        dev->sample_rate_ticks = period_ticks;
        pthread_mutex_unlock(&dev->lock);
        break;
    }

    case ESP_CAM_SLS_IOCTL_GET_SAMPLE_RATE:
        ESP_CAM_SENSOR_NULL_POINTER_CHECK(TAG, arg);
        if (pthread_mutex_lock(&dev->lock) != 0) {
            return ESP_ERR_INVALID_STATE;
        }
        *(uint16_t *)arg = dev->sample_rate_ticks;
        pthread_mutex_unlock(&dev->lock);
        break;

    case ESP_CAM_SLS_IOCTL_LOW_POWER_SWITCH: {
        ESP_CAM_SENSOR_NULL_POINTER_CHECK(TAG, arg);
        int enable = *(int *)arg;
        if (pthread_mutex_lock(&dev->lock) != 0) {
            return ESP_ERR_INVALID_STATE;
        }
        if (dev->timer == NULL) {
            pthread_mutex_unlock(&dev->lock);
            return ESP_ERR_INVALID_STATE;
        }
        if (enable) {
            /* Arm LP first so a raced sample_update under lock will no-op. */
            priv->want_low_power = true;
            SLS_TIMER_STOP(dev->timer);
            ret = as7341_enter_idle(dev);
            if (ret != ESP_OK) {
                priv->want_low_power = false;
                (void)SLS_TIMER_START(dev->timer);
            }
        } else {
            ret = as7341_enable_combined(dev);
            if (ret == ESP_OK) {
                priv->want_low_power = false;
                priv->acq_dirty = false;
                as7341_invalidate_cache(dev);
                if (SLS_TIMER_START(dev->timer) != pdPASS) {
                    ret = ESP_FAIL;
                }
            }
            /* Wake failed: keep want_low_power so host can retry. */
        }
        pthread_mutex_unlock(&dev->lock);
        break;
    }

    case ESP_CAM_SLS_IOCTL_FORCE_SAMPLE:
        if (pthread_mutex_lock(&dev->lock) != 0) {
            return ESP_ERR_INVALID_STATE;
        }
        ret = as7341_sample_update(dev);
        if (ret == ESP_ERR_INVALID_STATE) {
            ret = ESP_CAM_SLS_ERR_NO_DATA;
        }
        pthread_mutex_unlock(&dev->lock);
        break;

    case ESP_CAM_SLS_IOCTL_SET_ACQ: {
        ESP_CAM_SENSOR_NULL_POINTER_CHECK(TAG, arg);
        if (pthread_mutex_lock(&dev->lock) != 0) {
            return ESP_ERR_INVALID_STATE;
        }
        ret = as7341_set_acq_locked(dev, (const esp_cam_sls_acq_cfg_t *)arg);
        pthread_mutex_unlock(&dev->lock);
        break;
    }

    case ESP_CAM_SLS_IOCTL_GET_ACQ: {
        esp_cam_sls_acq_cfg_t *cfg;
        ESP_CAM_SENSOR_NULL_POINTER_CHECK(TAG, arg);
        cfg = (esp_cam_sls_acq_cfg_t *)arg;
        if (pthread_mutex_lock(&dev->lock) != 0) {
            return ESP_ERR_INVALID_STATE;
        }
        cfg->gain_x100 = priv->hw_gain_x100;
        cfg->integration_us = priv->hw_tint_us;
        pthread_mutex_unlock(&dev->lock);
        break;
    }

    default:
        ret = ESP_ERR_NOT_SUPPORTED;
        break;
    }

    return ret;
}

/**
 * @brief Apply power-on working format and fill esp_cam_sls_dev_info_t.
 */
static esp_err_t as7341_set_format(esp_cam_sls_device_t *dev)
{
    as7341_priv_t *priv;

    ESP_CAM_SENSOR_NULL_POINTER_CHECK(TAG, dev);
    ESP_CAM_SENSOR_NULL_POINTER_CHECK(TAG, dev->priv);
    priv = (as7341_priv_t *)dev->priv;

    priv->info.mode = ESP_CAM_SLS_MODE_COMBINED;
    priv->info.channel_count = AS7341_NAMED_CHANNELS;
    priv->info.caps = ESP_CAM_SLS_CAP_FLICKER_5060 | ESP_CAM_SLS_CAP_SPECTRUM |
                      ESP_CAM_SLS_CAP_AUTO_ACQ;
    return ESP_OK;
}

/**
 * @brief Load the Kconfig-selected power-on format and fill device info.
 */
static esp_err_t as7341_set_default_format(esp_cam_sls_device_t *dev)
{
#if CONFIG_AS7341_COMBINED_10CH_FORMAT
    return as7341_set_format(dev);
#else
    /* Fallback if choice symbols are absent (e.g. incomplete sdkconfig). */
    return as7341_set_format(dev);
#endif
}

static esp_err_t as7341_delete(esp_cam_sls_device_t *dev)
{
    TimerHandle_t timer;
    esp_err_t ret;

    ESP_LOGW(TAG, "del as7341 (%p)", dev);
    if (dev == NULL) {
        return ESP_OK;
    }

    if (pthread_mutex_lock(&dev->lock) != 0) {
        return ESP_ERR_INVALID_STATE;
    }
    timer = dev->timer;
    dev->timer = NULL;
    pthread_mutex_unlock(&dev->lock);

    /* Stop timer notifies first; only free after the daemon no longer holds @c dev. */
    ret = esp_cam_sls_timer_stop_join(timer);
    if (ret != ESP_OK) {
        if (pthread_mutex_lock(&dev->lock) == 0) {
            dev->timer = timer;
            pthread_mutex_unlock(&dev->lock);
        }
        return ret;
    }
    (void)esp_cam_sls_sample_worker_stop(dev);

    if (pthread_mutex_lock(&dev->lock) == 0) {
        (void)as7341_write8(dev, AS7341_REG_ENABLE, 0);
        pthread_mutex_unlock(&dev->lock);
    }

    free(dev->priv);
    pthread_mutex_destroy(&dev->lock);
    free(dev);
    return ESP_OK;
}

static const esp_cam_sls_ops_t as7341_ops = {
    .priv_ioctl = as7341_priv_ioctl,
    .del = as7341_delete,
};

esp_cam_sls_device_t *as7341_detect(const esp_cam_sls_config_t *config)
{
    esp_cam_sls_device_t *dev = NULL;
    as7341_priv_t *priv = NULL;
    uint16_t sample_rate_ticks;
    esp_err_t ret;
    bool hw_owned = false;

    if (config == NULL || config->sccb_handle == NULL) {
        return NULL;
    }

    sample_rate_ticks = config->sample_rate_ticks ? config->sample_rate_ticks
                        : CONFIG_AS7341_DEFAULT_SAMPLE_RATE_TICKS;

    /* POR may NAK briefly (~200 us typical); small settle before ID read. */
    vTaskDelay(pdMS_TO_TICKS(1));

    dev = calloc(1, sizeof(esp_cam_sls_device_t));
    if (dev == NULL) {
        ESP_LOGE(TAG, "no memory for SLS device");
        return NULL;
    }
    priv = calloc(1, sizeof(as7341_priv_t));
    if (priv == NULL) {
        ESP_LOGE(TAG, "no memory for SLS priv");
        free(dev);
        return NULL;
    }

    if (pthread_mutex_init(&dev->lock, NULL) != 0) {
        ESP_LOGE(TAG, "failed to init SLS mutex");
        free(priv);
        free(dev);
        return NULL;
    }

    priv->again = AS7341_DEFAULT_AGAIN;
    priv->atime = AS7341_DEFAULT_ATIME;
    priv->astep = AS7341_DEFAULT_ASTEP;
    priv->fd_time = AS7341_DEFAULT_FD_TIME;
    priv->fd_gain = AS7341_DEFAULT_FD_GAIN;
    priv->want_low_power = false;
    priv->auto_gain = true;
    priv->auto_tint = true;
    priv->acq_dirty = false;
    priv->again_max = AS7341_AUTO_GAIN_MAX;
    as7341_recalc_timing(priv);

    dev->name = TAG;
    dev->ops = &as7341_ops;
    dev->info = &priv->info;
    dev->sample_rate_ticks = sample_rate_ticks;
    dev->sccb_handle = config->sccb_handle;
    dev->priv = priv;

    ret = as7341_set_default_format(dev);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "failed to set default format");
        goto err;
    }

    if (!as7341_check_id(dev)) {
        ESP_LOGE(TAG, "AS7341 not detected");
        goto err;
    }
    /* ID matched: subsequent failures must power the chip down. */
    hw_owned = true;

    ret = as7341_write8(dev, AS7341_REG_ENABLE, AS7341_ENABLE_PON);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "failed to set PON");
        goto err;
    }
    if (as7341_enable_combined(dev) != ESP_OK) {
        ESP_LOGE(TAG, "failed to enable combined format");
        goto err;
    }
    priv->acq_dirty = false;
    as7341_invalidate_cache(dev);

    if (pthread_mutex_lock(&dev->lock) == 0) {
        (void)as7341_sample_update(dev);
        pthread_mutex_unlock(&dev->lock);
    }

    ret = esp_cam_sls_sample_worker_start(dev, as7341_sample_update, "as7341_sls");
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "failed to start SLS sample worker");
        goto err;
    }

    dev->timer = SLS_TIMER_CREATE("as7341_tmr", sample_rate_ticks, esp_cam_sls_timer_callback, dev);
    if (dev->timer == NULL) {
        ESP_LOGE(TAG, "failed to create SLS timer");
        goto err;
    }
    if (SLS_TIMER_START(dev->timer) != pdPASS) {
        ESP_LOGE(TAG, "failed to start SLS timer");
        goto err;
    }

    ESP_LOGI(TAG, "Detected Cam SLS AS7341, mode=%d, ch=%u, sample_rate=%u ticks"
             " (auto gain+tint, 2x SMUX + FD)",
             (int)priv->info.mode, (unsigned)priv->info.channel_count, sample_rate_ticks);
    return dev;

err:
    if (dev->timer) {
        TimerHandle_t timer = dev->timer;
        dev->timer = NULL;
        /* Must succeed before freeing: timer ID still points at @c dev until joined. */
        while (esp_cam_sls_timer_stop_join(timer) != ESP_OK) {
        }
    }
    (void)esp_cam_sls_sample_worker_stop(dev);
    if (hw_owned) {
        (void)as7341_write8(dev, AS7341_REG_ENABLE, 0);
    }
    free(dev->priv);
    pthread_mutex_destroy(&dev->lock);
    free(dev);
    return NULL;
}
