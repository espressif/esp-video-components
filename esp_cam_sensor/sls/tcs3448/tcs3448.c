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
#include "tcs3448.h"
#include "tcs3448_regs.h"

static const char *TAG = "tcs3448";

/* Default ALS timing: tint ≈ (35+1)*(999+1)*2.78us ≈ 100 ms per ADC cycle.
 * 18-channel auto-SMUX needs 3 cycles; keep sample period >= ~500 ms by default. */
#define TCS3448_DEFAULT_ATIME           35
#define TCS3448_DEFAULT_ASTEP           999
#define TCS3448_DEFAULT_AGAIN           TCS3448_AGAIN_1X
#define TCS3448_DEFAULT_FD_TIME         359   /* ≈ 1 ms @ 2.78 us/step; tune on board */
#define TCS3448_DEFAULT_FD_GAIN         TCS3448_AGAIN_1X
#define TCS3448_STEP_US_X100            278   /* 2.78 us * 100 */
#define TCS3448_RAW_CHANNELS            18

/* Combined ENABLE: ALS + on-chip flicker in parallel (datasheet-supported). */
#define TCS3448_ENABLE_COMBINED \
    (TCS3448_ENABLE_PON | TCS3448_ENABLE_ALS_EN | TCS3448_ENABLE_FDEN)

/*
 * Auto-ACQ policy: prefer gain steps; if gain is at the rail, adjust tint.
 * ADC full scale is (ATIME+1)*(ASTEP+1) capped at 65535 (datasheet §10.2.2).
 * Nominal AGAIN steps are 2x, but §6 typical relative response for 0.5x→1x is
 * ~2.43x — use STEP_RATIO_X100 as an upper bound when sizing raise headroom.
 * After a sat-driven drop, hold raises until counts fall (hysteresis).
 */
#define TCS3448_AUTO_GAIN_FAST_COUNTS   16
#define TCS3448_AUTO_GAIN_MAX           TCS3448_AGAIN_1024X
#define TCS3448_AUTO_GAIN_STEP_RATIO_X100  250U  /* §6 worst adjacent ≈2.43x → 2.50x */
#define TCS3448_AUTO_TINT_MIN_US        1000U    /* ≈ 1 ms */
#define TCS3448_AUTO_TINT_MAX_US        100000U  /* ≈ 100 ms */

/* gain_x100 indexed by AGAIN encoding 0..12; 50 means 0.5x */
static const uint32_t s_again_x100[13] = {
    50, 100, 200, 400, 800, 1600, 3200, 6400, 12800, 25600, 51200, 102400, 204800
};

typedef struct {
    uint8_t again;
    uint8_t atime;
    uint16_t astep;
    uint8_t auto_smux;
    uint16_t fd_time;
    uint8_t fd_gain;
    uint32_t tint_us;           /* Pending tint derived from atime/astep */
    uint32_t gain_x100;         /* Pending gain*100 derived from again */
    uint32_t hw_tint_us;        /* Last successfully programmed tint (GET_ACQ) */
    uint32_t hw_gain_x100;      /* Last successfully programmed gain (GET_ACQ) */
    uint32_t fd_tint_us;        /* Flicker integration time actually programmed */
    uint32_t fd_gain_x100;      /* Flicker gain * 100 */
    bool want_low_power;        /* API intent; not xTimerIsTimerActive() */
    bool auto_gain;             /* Host-side auto gain for the ALS engine */
    bool auto_tint;             /* Host-side auto integration for the ALS engine */
    bool auto_gain_hold;        /* After sat drop: block raise until counts fall */
    bool acq_dirty;             /* AGAIN/ATIME/ASTEP changed; re-apply before next sample */
    uint8_t again_max;          /* Upper bound for auto gain */
    esp_cam_sls_dev_info_t info;/* per-instance (channel_count depends on SMUX) */
} tcs3448_priv_t;

/* Named spectral fields exposed via GET_SPECTRUM (excludes FD slots). */
static uint8_t tcs3448_named_channel_count(uint8_t auto_smux)
{
    switch (auto_smux) {
    case TCS3448_AUTO_SMUX_6CH:
        return 5;   /* FZ FY FXL NIR CLEAR */
    case TCS3448_AUTO_SMUX_12CH:
        return 9;   /* + F2 F3 F4 F6 */
    case TCS3448_AUTO_SMUX_18CH:
    default:
        return 13;  /* + F1 F5 F7 F8 */
    }
}

static esp_err_t tcs3448_read8(esp_cam_sls_device_t *dev, uint8_t reg, uint8_t *val)
{
    return esp_sccb_transmit_receive_reg_a8v8(dev->sccb_handle, reg, val);
}

static esp_err_t tcs3448_write8(esp_cam_sls_device_t *dev, uint8_t reg, uint8_t val)
{
    return esp_sccb_transmit_reg_a8v8(dev->sccb_handle, reg, val);
}

static esp_err_t tcs3448_update_bits(esp_cam_sls_device_t *dev, uint8_t reg, uint8_t mask, uint8_t value)
{
    uint8_t cur = 0;
    esp_err_t ret = tcs3448_read8(dev, reg, &cur);
    if (ret != ESP_OK) {
        return ret;
    }
    cur = (uint8_t)((cur & ~mask) | (value & mask));
    return tcs3448_write8(dev, reg, cur);
}

static esp_err_t tcs3448_set_reg_bank(esp_cam_sls_device_t *dev, bool bank1)
{
    return tcs3448_update_bits(dev, TCS3448_REG_CFG0, TCS3448_CFG0_REG_BANK,
                               bank1 ? TCS3448_CFG0_REG_BANK : 0);
}

static bool tcs3448_check_id(esp_cam_sls_device_t *dev)
{
    uint8_t id = 0;
    if (tcs3448_set_reg_bank(dev, true) != ESP_OK) {
        return false;
    }
    if (tcs3448_read8(dev, TCS3448_REG_ID, &id) != ESP_OK) {
        tcs3448_set_reg_bank(dev, false);
        return false;
    }
    tcs3448_set_reg_bank(dev, false);
    if (id != TCS3448_CHIP_ID) {
        ESP_LOGW(TAG, "unexpected chip id 0x%02x", id);
        return false;
    }
    return true;
}

static esp_err_t tcs3448_soft_reset(esp_cam_sls_device_t *dev)
{
    esp_err_t ret = tcs3448_write8(dev, TCS3448_REG_CONTROL, TCS3448_CONTROL_SOFT_RESET);
    if (ret != ESP_OK) {
        return ret;
    }
    vTaskDelay(pdMS_TO_TICKS(20));
    return ESP_OK;
}

static uint32_t tcs3448_steps_to_us(uint32_t steps)
{
    return (steps * TCS3448_STEP_US_X100) / 100U;
}

static uint8_t tcs3448_nearest_again(uint32_t gain_x100)
{
    uint8_t best = TCS3448_AGAIN_1X;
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

/* Quantize to 2.78 us steps. Both ATIME and ASTEP equal to 0 is illegal, so min steps is 2. */
static esp_err_t tcs3448_us_to_steps(uint32_t integration_us, uint32_t max_steps, uint32_t *steps_out)
{
    uint64_t steps;

    if (integration_us == 0 || steps_out == NULL || max_steps < 2) {
        return ESP_ERR_INVALID_ARG;
    }
    steps = ((uint64_t)integration_us * 100ULL + (TCS3448_STEP_US_X100 / 2)) / TCS3448_STEP_US_X100;
    if (steps < 2) {
        steps = 2;
    }
    if (steps > max_steps) {
        steps = max_steps;
    }
    *steps_out = (uint32_t)steps;
    return ESP_OK;
}

static void tcs3448_recalc_timing(tcs3448_priv_t *priv)
{
    uint32_t als_steps = ((uint32_t)priv->atime + 1U) * ((uint32_t)priv->astep + 1U);

    priv->tint_us = tcs3448_steps_to_us(als_steps);
    priv->fd_tint_us = tcs3448_steps_to_us(priv->fd_time);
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

static esp_err_t tcs3448_apply_als_config(esp_cam_sls_device_t *dev)
{
    tcs3448_priv_t *priv = (tcs3448_priv_t *)dev->priv;
    esp_err_t ret;

    ret = tcs3448_write8(dev, TCS3448_REG_ATIME, priv->atime);
    if (ret != ESP_OK) {
        return ret;
    }
    /* ASTEP is 16-bit little-endian; write low then high */
    ret = tcs3448_write8(dev, TCS3448_REG_ASTEP_L, (uint8_t)(priv->astep & 0xff));
    if (ret != ESP_OK) {
        return ret;
    }
    ret = tcs3448_write8(dev, TCS3448_REG_ASTEP_H, (uint8_t)((priv->astep >> 8) & 0xff));
    if (ret != ESP_OK) {
        return ret;
    }
    ret = tcs3448_write8(dev, TCS3448_REG_CFG1, priv->again);
    if (ret != ESP_OK) {
        return ret;
    }
    ret = tcs3448_update_bits(dev, TCS3448_REG_CFG20, 0x60, (uint8_t)((priv->auto_smux & 0x3) << 5));
    if (ret != ESP_OK) {
        return ret;
    }
    tcs3448_recalc_timing(priv);
    /* GET_ACQ tracks successfully programmed values only. */
    priv->hw_gain_x100 = priv->gain_x100;
    priv->hw_tint_us = priv->tint_us;
    return ESP_OK;
}

static esp_err_t tcs3448_apply_flicker_config(esp_cam_sls_device_t *dev)
{
    tcs3448_priv_t *priv = (tcs3448_priv_t *)dev->priv;
    esp_err_t ret;
    uint8_t fd_time2;

    ret = tcs3448_write8(dev, TCS3448_REG_FD_TIME1, (uint8_t)(priv->fd_time & 0xff));
    if (ret != ESP_OK) {
        return ret;
    }
    fd_time2 = (uint8_t)(((priv->fd_gain & 0x1f) << 3) | ((priv->fd_time >> 8) & 0x07));
    return tcs3448_write8(dev, TCS3448_REG_FD_TIME2, fd_time2);
}

/**
 * @brief Enable ALS + FDEN in parallel (default path).
 *
 * FD_TIME/FD_GAIN must be programmed with FDEN clear; apply ALS then FD while
 * only PON is set, then raise ALS_EN|FDEN together.
 */
static esp_err_t tcs3448_enable_combined(esp_cam_sls_device_t *dev)
{
    esp_err_t ret = tcs3448_write8(dev, TCS3448_REG_ENABLE, TCS3448_ENABLE_PON);
    if (ret != ESP_OK) {
        return ret;
    }
    ret = tcs3448_apply_als_config(dev);
    if (ret != ESP_OK) {
        return ret;
    }
    ret = tcs3448_apply_flicker_config(dev);
    if (ret != ESP_OK) {
        return ret;
    }
    return tcs3448_write8(dev, TCS3448_REG_ENABLE, TCS3448_ENABLE_COMBINED);
}

static void tcs3448_invalidate_cache(esp_cam_sls_device_t *dev)
{
    memset(&dev->spectrum, 0, sizeof(dev->spectrum));
    memset(&dev->flicker, 0, sizeof(dev->flicker));
}

static void tcs3448_set_tint_us(tcs3448_priv_t *priv, uint32_t tint_us)
{
    uint32_t steps;

    if (tint_us < TCS3448_AUTO_TINT_MIN_US) {
        tint_us = TCS3448_AUTO_TINT_MIN_US;
    }
    if (tint_us > TCS3448_AUTO_TINT_MAX_US) {
        tint_us = TCS3448_AUTO_TINT_MAX_US;
    }
    /* Fold tint into ASTEP with ATIME=0 (min legal steps is 2). */
    steps = (tint_us * 100U + (TCS3448_STEP_US_X100 / 2U)) / TCS3448_STEP_US_X100;
    if (steps < 2U) {
        steps = 2U;
    }
    if (steps > 65535U) {
        steps = 65535U;
    }
    priv->atime = 0;
    priv->astep = (uint16_t)(steps - 1U);
    tcs3448_recalc_timing(priv);
}

/** ALS ADC full-scale counts for the programmed ATIME/ASTEP (datasheet §10.2.2). */
static uint32_t tcs3448_adc_full_scale(const tcs3448_priv_t *priv)
{
    uint32_t steps = ((uint32_t)priv->atime + 1U) * ((uint32_t)priv->astep + 1U);

    return (steps > 65535U) ? 65535U : steps;
}

/**
 * Max counts that still leave headroom for @p gain_steps more AGAIN steps,
 * using STEP_RATIO_X100 (not nominal 2x) as the per-step optical gain bound.
 */
static uint32_t tcs3448_raise_limit(uint32_t full_scale, unsigned gain_steps)
{
    uint64_t number = full_scale;
    uint64_t denom = 1;
    unsigned i;

    if (gain_steps == 0 || full_scale == 0) {
        return 0;
    }
    for (i = 0; i < gain_steps; i++) {
        number *= 100ULL;
        denom *= (uint64_t)TCS3448_AUTO_GAIN_STEP_RATIO_X100;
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

/**
 * @brief One auto gain/tint decision from the latest dataset (spectral mode).
 * @note Caller must hold lock. Prefers gain; adjusts tint only at gain rails.
 */
static void tcs3448_auto_acq_step(tcs3448_priv_t *priv, bool sat, uint16_t max_count)
{
    uint32_t full_scale;
    uint32_t raise_limit;
    uint32_t hold_release;

    if (!priv->auto_gain && !priv->auto_tint) {
        return;
    }

    if (sat) {
        if (priv->auto_gain && priv->again > TCS3448_AGAIN_0_5X) {
            priv->again--;
            priv->auto_gain_hold = true;
            priv->acq_dirty = true;
        } else if (priv->auto_tint && priv->tint_us > TCS3448_AUTO_TINT_MIN_US) {
            tcs3448_set_tint_us(priv, priv->tint_us / 2U);
            priv->auto_gain_hold = true;
            priv->acq_dirty = true;
        }
        return;
    }

    full_scale = tcs3448_adc_full_scale(priv);
    raise_limit = tcs3448_raise_limit(full_scale, 1U);
    /* Release hold only when clearly dimmer than the single-step raise gate. */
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
        if (max_count < TCS3448_AUTO_GAIN_FAST_COUNTS &&
                max_count < tcs3448_raise_limit(full_scale, 2U) &&
                priv->again < priv->again_max) {
            priv->again++;
        }
    } else if (priv->auto_tint && priv->tint_us < TCS3448_AUTO_TINT_MAX_US) {
        uint32_t next = priv->tint_us * 2U;
        if (next < priv->tint_us || next > TCS3448_AUTO_TINT_MAX_US) {
            next = TCS3448_AUTO_TINT_MAX_US;
        }
        tcs3448_set_tint_us(priv, next);
        priv->acq_dirty = true;
    }
}

/**
 * @brief Re-apply pending ALS (+ FD) after auto ACQ moved gain/tint.
 *
 * Stop engines under PON, rewrite ALS and FD_TIME/FD_GAIN, then raise
 * ALS_EN|FDEN. FD must be rewritten here: a mid-sequence SCCB failure during
 * power loss can leave acq_dirty set; retrying ALS+ENABLE alone would make
 * recover_if_reset see a matching SMUX/ENABLE and skip full re-init, leaving
 * FD_GAIN at the POR default. Clear @c acq_dirty only after COMBINED is on.
 */
static esp_err_t tcs3448_apply_acq_dirty(esp_cam_sls_device_t *dev)
{
    tcs3448_priv_t *priv = (tcs3448_priv_t *)dev->priv;
    esp_err_t ret;

    if (!priv->acq_dirty) {
        return ESP_OK;
    }

    ret = tcs3448_write8(dev, TCS3448_REG_ENABLE, TCS3448_ENABLE_PON);
    if (ret != ESP_OK) {
        return ret;
    }
    ret = tcs3448_apply_als_config(dev);
    if (ret != ESP_OK) {
        return ret;
    }
    ret = tcs3448_apply_flicker_config(dev);
    if (ret != ESP_OK) {
        return ret;
    }
    ret = tcs3448_write8(dev, TCS3448_REG_ENABLE, TCS3448_ENABLE_COMBINED);
    if (ret != ESP_OK) {
        return ret;
    }
    priv->acq_dirty = false;
    return ESP_OK;
}

static esp_err_t tcs3448_set_acq_locked(esp_cam_sls_device_t *dev, const esp_cam_sls_acq_cfg_t *cfg)
{
    tcs3448_priv_t *priv = (tcs3448_priv_t *)dev->priv;
    uint32_t steps = 0;
    esp_err_t ret;

    /* gain_x100 == 0 → auto gain; integration_us == 0 → auto tint. ALS ACQ only. */
    priv->auto_gain = (cfg->gain_x100 == 0);
    priv->auto_tint = (cfg->integration_us == 0);
    priv->auto_gain_hold = false;
    if (!priv->auto_gain) {
        priv->again = tcs3448_nearest_again(cfg->gain_x100);
    }
    if (!priv->auto_tint) {
        ret = tcs3448_us_to_steps(cfg->integration_us, 65535, &steps);
        if (ret != ESP_OK) {
            return ret;
        }
        priv->atime = 0;
        priv->astep = (uint16_t)(steps - 1U);
    }
    tcs3448_recalc_timing(priv);
    if (!priv->want_low_power) {
        ret = tcs3448_enable_combined(dev);
        if (ret != ESP_OK) {
            priv->acq_dirty = true;
            return ret;
        }
        priv->acq_dirty = false;
    } else {
        /* Pending until wake / next apply_acq_dirty. */
        priv->acq_dirty = true;
    }

    tcs3448_invalidate_cache(dev);
    return ESP_OK;
}

static esp_err_t tcs3448_enter_idle(esp_cam_sls_device_t *dev)
{
    return tcs3448_write8(dev, TCS3448_REG_ENABLE, TCS3448_ENABLE_PON);
}

/* Number of raw 16-bit slots filled by the given auto-SMUX mode. */
static int tcs3448_raw_channels(uint8_t auto_smux)
{
    switch (auto_smux) {
    case TCS3448_AUTO_SMUX_6CH:  return 6;
    case TCS3448_AUTO_SMUX_12CH: return 12;
    case TCS3448_AUTO_SMUX_18CH:
    default:                     return TCS3448_RAW_CHANNELS;
    }
}

/** basic = adc * BASIC_SCALE / (gain_x100 * integration_us) */
static uint32_t tcs3448_adc_to_basic(uint16_t adc, uint32_t gain_x100, uint32_t tint_us)
{
    uint64_t denom = (uint64_t)(gain_x100 ? gain_x100 : 100U) * (uint64_t)(tint_us ? tint_us : 1U);
    return (uint32_t)(((uint64_t)adc * ESP_CAM_SLS_BASIC_SCALE) / denom);
}

/**
 * @brief Fill spectrum.basic from spectrum.adc using the sample's gain/tint.
 * @note Caller must hold lock. Relies on contiguous field layout of channel structs.
 */
static void tcs3448_fill_basic(esp_cam_sls_spectrum_t *sp)
{
    const uint16_t *adc = (const uint16_t *)&sp->adc;
    uint32_t *basic = (uint32_t *)&sp->basic;
    size_t i;

    for (i = 0; i < sizeof(sp->adc) / sizeof(uint16_t); i++) {
        basic[i] = tcs3448_adc_to_basic(adc[i], sp->gain_x100, sp->integration_us);
    }
}

/**
 * @brief Detect silent POR / config loss and fully re-init combined mode.
 *
 * POR clears ENABLE and CFG20.auto_smux. Restoring only SMUX leaves ALS_EN|FDEN
 * off so AVALID never asserts; 6CH matches the reset SMUX value and would miss
 * the old CFG20-only check. Re-apply gain/tint/SMUX/FD and wait for next AVALID.
 */
static esp_err_t tcs3448_recover_if_reset(esp_cam_sls_device_t *dev)
{
    tcs3448_priv_t *priv = (tcs3448_priv_t *)dev->priv;
    uint8_t cfg20 = 0;
    uint8_t enable = 0;
    uint8_t smux_bits;
    uint8_t enable_mask = (uint8_t)(TCS3448_ENABLE_PON | TCS3448_ENABLE_ALS_EN | TCS3448_ENABLE_FDEN);
    esp_err_t ret;

    if (priv->want_low_power) {
        return ESP_OK;
    }

    ret = tcs3448_read8(dev, TCS3448_REG_CFG20, &cfg20);
    if (ret != ESP_OK) {
        return ret;
    }
    ret = tcs3448_read8(dev, TCS3448_REG_ENABLE, &enable);
    if (ret != ESP_OK) {
        return ret;
    }

    smux_bits = (uint8_t)((priv->auto_smux & 0x3) << 5);
    if (((cfg20 & 0x60) == smux_bits) &&
            ((enable & enable_mask) == TCS3448_ENABLE_COMBINED)) {
        return ESP_OK;
    }

    ESP_LOGW(TAG, "chip config lost (CFG20=0x%02x ENABLE=0x%02x), re-init combined",
             cfg20, enable);
    ret = tcs3448_enable_combined(dev);
    if (ret != ESP_OK) {
        return ret;
    }
    priv->acq_dirty = false;
    tcs3448_invalidate_cache(dev);
    /* First integration after re-enable is not ready yet. */
    return ESP_ERR_INVALID_STATE;
}

static esp_err_t tcs3448_sample_spectral(esp_cam_sls_device_t *dev)
{
    tcs3448_priv_t *priv = (tcs3448_priv_t *)dev->priv;
    uint8_t buf[1 + 2 * TCS3448_RAW_CHANNELS];  /* ASTATUS, then CH0..CH17 low/high */
    uint16_t ch[TCS3448_RAW_CHANNELS] = {0};
    uint16_t max_count = 0;
    uint8_t status2 = 0;
    esp_err_t ret;
    int i;

    /*
     * Check silent POR before retrying acq_dirty. If dirty apply ran first after
     * a brown-out, it could restore SMUX+ENABLE (and clear dirty) without FD,
     * then recover_if_reset would see a matching CFG20/ENABLE and skip — leaving
     * FD_GAIN at POR encoding. Full re-init applies pending ALS + FD and clears
     * acq_dirty; otherwise retry the pending ALS/FD write below.
     */
    ret = tcs3448_recover_if_reset(dev);
    if (ret != ESP_OK) {
        return ret;
    }

    ret = tcs3448_apply_acq_dirty(dev);
    if (ret != ESP_OK) {
        return ret;
    }

    ret = tcs3448_read8(dev, TCS3448_REG_STATUS2, &status2);
    if (ret != ESP_OK) {
        return ret;
    }
    if ((status2 & TCS3448_STATUS2_AVALID) == 0) {
        return ESP_ERR_INVALID_STATE;
    }

    /*
     * Reading ASTATUS latches the concurrent 18-channel dataset. The following
     * 36 bytes must be read consecutively (datasheet 10.2.7), so one burst.
     */
    ret = esp_sccb_transmit_receive_reg_a8(dev->sccb_handle, TCS3448_REG_ASTATUS, buf, sizeof(buf));
    if (ret != ESP_OK) {
        return ret;
    }

    for (i = 0; i < tcs3448_raw_channels(priv->auto_smux); i++) {
        ch[i] = (uint16_t)buf[1 + 2 * i] | ((uint16_t)buf[2 + 2 * i] << 8);
        /* FD occupies the 6th slot of every SMUX cycle; exclude from brightness */
        if ((i % 6) != 5 && ch[i] > max_count) {
            max_count = ch[i];
        }
    }

    if (buf[0] & TCS3448_ASTATUS_ASAT) {
        /* Saturated ALS: drop spectrum only; keep flicker cache in combined mode */
        ESP_LOGW(TAG, "ALS saturation at gain idx %u tint=%" PRIu32 "us, dropping spectrum",
                 priv->again, priv->tint_us);
        memset(&dev->spectrum, 0, sizeof(dev->spectrum));
        tcs3448_auto_acq_step(priv, true, max_count);
        ret = tcs3448_apply_acq_dirty(dev);
        if (ret != ESP_OK) {
            return ret;
        }
        return ESP_ERR_INVALID_STATE;
    }

    memset(&dev->spectrum, 0, sizeof(dev->spectrum));
    /* Channel mapping follows auto-SMUX cycles described in the datasheet. */
    switch (priv->auto_smux) {
    case TCS3448_AUTO_SMUX_6CH:
        dev->spectrum.adc.fz = ch[0];
        dev->spectrum.adc.fy = ch[1];
        dev->spectrum.adc.fxl = ch[2];
        dev->spectrum.adc.nir = ch[3];
        dev->spectrum.adc.clear = ch[4];
        break;
    case TCS3448_AUTO_SMUX_12CH:
        dev->spectrum.adc.fz = ch[0];
        dev->spectrum.adc.fy = ch[1];
        dev->spectrum.adc.fxl = ch[2];
        dev->spectrum.adc.nir = ch[3];
        dev->spectrum.adc.clear = ch[4];
        dev->spectrum.adc.f2 = ch[6];
        dev->spectrum.adc.f3 = ch[7];
        dev->spectrum.adc.f4 = ch[8];
        dev->spectrum.adc.f6 = ch[9];
        break;
    case TCS3448_AUTO_SMUX_18CH:
    default:
        dev->spectrum.adc.fz = ch[0];
        dev->spectrum.adc.fy = ch[1];
        dev->spectrum.adc.fxl = ch[2];
        dev->spectrum.adc.nir = ch[3];
        dev->spectrum.adc.clear = ch[4];
        dev->spectrum.adc.f2 = ch[6];
        dev->spectrum.adc.f3 = ch[7];
        dev->spectrum.adc.f4 = ch[8];
        dev->spectrum.adc.f6 = ch[9];
        dev->spectrum.adc.f1 = ch[12];
        dev->spectrum.adc.f7 = ch[13];
        dev->spectrum.adc.f8 = ch[14];
        dev->spectrum.adc.f5 = ch[15];
        break;
    }
    /* Stamp the ACQ used for THIS sample before adjusting for the next cycle. */
    tcs3448_recalc_timing(priv);
    dev->spectrum.gain_x100 = priv->hw_gain_x100;
    dev->spectrum.integration_us = priv->hw_tint_us;
    tcs3448_fill_basic(&dev->spectrum);
    dev->spectrum.sat = false;
    dev->spectrum.valid = true;

    /*
     * Adjust gain/tint for the NEXT cycle. Cached basic values stay tied to
     * the pre-adjustment ACQ stamped above.
     */
    tcs3448_auto_acq_step(priv, false, max_count);
    return tcs3448_apply_acq_dirty(dev);
}

static esp_err_t tcs3448_sample_flicker(esp_cam_sls_device_t *dev)
{
    uint8_t fd = 0;
    esp_err_t ret = tcs3448_read8(dev, TCS3448_REG_FD_STATUS, &fd);
    if (ret != ESP_OK) {
        return ret;
    }

    /*
     * Not ready: keep prior flicker cache and report INVALID_STATE so
     * sample_update / FORCE_SAMPLE do not claim success with empty GETs.
     */
    if ((fd & TCS3448_FD_STATUS_VALID) == 0) {
        return ESP_ERR_INVALID_STATE;
    }

    memset(&dev->flicker, 0, sizeof(dev->flicker));
    dev->flicker.valid = true;
    dev->flicker.sat = (fd & TCS3448_FD_STATUS_SAT) != 0;
    if (fd & TCS3448_FD_STATUS_100HZ_VALID) {
        dev->flicker.flicker_100hz = (fd & TCS3448_FD_STATUS_100HZ) != 0;
    }
    if (fd & TCS3448_FD_STATUS_120HZ_VALID) {
        dev->flicker.flicker_120hz = (fd & TCS3448_FD_STATUS_120HZ) != 0;
    }
    /* W1C: clear VALID / 100/120 VALID so the next sample can latch. */
    (void)tcs3448_write8(dev, TCS3448_REG_FD_STATUS,
                         (uint8_t)(TCS3448_FD_STATUS_VALID |
                                   TCS3448_FD_STATUS_100HZ_VALID |
                                   TCS3448_FD_STATUS_120HZ_VALID));
    /*
     * TODO: FIFO + FFT path for arbitrary flicker frequency.
     * Datasheet/EVM: store FD samples in FIFO, then run FFT on the host.
     */
    return ESP_OK;
}

static esp_err_t tcs3448_sample_update(esp_cam_sls_device_t *dev)
{
    tcs3448_priv_t *priv = (tcs3448_priv_t *)dev->priv;
    esp_err_t ret_spec;
    esp_err_t ret_fd;

    /* Timer stop is async; skip if LP was armed before this locked callback. */
    if (priv->want_low_power) {
        return ESP_ERR_INVALID_STATE;
    }

    /* Combined format: refresh spectrum + flicker in the same cycle. */
    ret_spec = tcs3448_sample_spectral(dev);
    ret_fd = tcs3448_sample_flicker(dev);
    /* Success only if at least one path produced a fresh valid update. */
    if (ret_spec == ESP_OK || ret_fd == ESP_OK) {
        return ESP_OK;
    }
    if (ret_spec == ESP_ERR_INVALID_STATE || ret_fd == ESP_ERR_INVALID_STATE) {
        return ESP_ERR_INVALID_STATE;
    }
    return (ret_spec != ESP_OK) ? ret_spec : ret_fd;
}

static esp_err_t tcs3448_priv_ioctl(esp_cam_sls_device_t *dev, uint32_t cmd, void *arg)
{
    ESP_CAM_SENSOR_NULL_POINTER_CHECK(TAG, dev);
    tcs3448_priv_t *priv = (tcs3448_priv_t *)dev->priv;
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
            ret = tcs3448_enter_idle(dev);
            if (ret != ESP_OK) {
                priv->want_low_power = false;
                (void)SLS_TIMER_START(dev->timer);
            }
        } else {
            ret = tcs3448_enable_combined(dev);
            if (ret == ESP_OK) {
                priv->want_low_power = false;
                priv->acq_dirty = false;
                tcs3448_invalidate_cache(dev);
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
        ret = tcs3448_sample_update(dev);
        if (ret == ESP_ERR_INVALID_STATE) {
            /* Data not ready yet — not a hard failure for force sample. */
            ret = ESP_CAM_SLS_ERR_NO_DATA;
        }
        pthread_mutex_unlock(&dev->lock);
        break;

    case ESP_CAM_SLS_IOCTL_SET_ACQ: {
        ESP_CAM_SENSOR_NULL_POINTER_CHECK(TAG, arg);
        if (pthread_mutex_lock(&dev->lock) != 0) {
            return ESP_ERR_INVALID_STATE;
        }
        ret = tcs3448_set_acq_locked(dev, (const esp_cam_sls_acq_cfg_t *)arg);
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
 * @brief Apply power-on working format: mode + auto_smux + esp_cam_sls_dev_info_t.
 *
 * All current Kconfig formats are COMBINED (ALS + on-chip flicker). Does not
 * program ENABLE; detect() calls enable_combined() after soft reset.
 */
static esp_err_t tcs3448_set_format(esp_cam_sls_device_t *dev, uint8_t auto_smux)
{
    tcs3448_priv_t *priv;

    ESP_CAM_SENSOR_NULL_POINTER_CHECK(TAG, dev);
    ESP_CAM_SENSOR_NULL_POINTER_CHECK(TAG, dev->priv);
    priv = (tcs3448_priv_t *)dev->priv;

    switch (auto_smux) {
    case TCS3448_AUTO_SMUX_6CH:
    case TCS3448_AUTO_SMUX_12CH:
    case TCS3448_AUTO_SMUX_18CH:
        break;
    default:
        return ESP_ERR_INVALID_ARG;
    }

    priv->auto_smux = auto_smux;
    priv->info.mode = ESP_CAM_SLS_MODE_COMBINED;
    priv->info.channel_count = tcs3448_named_channel_count(auto_smux);
    priv->info.caps = ESP_CAM_SLS_CAP_FLICKER_5060 | ESP_CAM_SLS_CAP_SPECTRUM |
                      ESP_CAM_SLS_CAP_AUTO_ACQ;
    return ESP_OK;
}

/**
 * @brief Load the Kconfig-selected power-on format and fill device info.
 */
static esp_err_t tcs3448_set_default_format(esp_cam_sls_device_t *dev)
{
#if CONFIG_TCS3448_COMBINED_18CH_FORMAT
    return tcs3448_set_format(dev, TCS3448_AUTO_SMUX_18CH);
#elif CONFIG_TCS3448_COMBINED_12CH_FORMAT
    return tcs3448_set_format(dev, TCS3448_AUTO_SMUX_12CH);
#elif CONFIG_TCS3448_COMBINED_6CH_FORMAT
    return tcs3448_set_format(dev, TCS3448_AUTO_SMUX_6CH);
#else
    /* Fallback if choice symbols are absent (e.g. incomplete sdkconfig). */
    return tcs3448_set_format(dev, TCS3448_AUTO_SMUX_18CH);
#endif
}

static esp_err_t tcs3448_delete(esp_cam_sls_device_t *dev)
{
    TimerHandle_t timer;
    esp_err_t ret;

    ESP_LOGW(TAG, "del tcs3448 (%p)", dev);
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
        (void)tcs3448_write8(dev, TCS3448_REG_ENABLE, 0); /* PON=0 → sleep */
        pthread_mutex_unlock(&dev->lock);
    }

    free(dev->priv);
    pthread_mutex_destroy(&dev->lock);
    free(dev);
    return ESP_OK;
}

static const esp_cam_sls_ops_t tcs3448_ops = {
    .priv_ioctl = tcs3448_priv_ioctl,
    .del = tcs3448_delete,
};

esp_cam_sls_device_t *tcs3448_detect(const esp_cam_sls_config_t *config)
{
    esp_cam_sls_device_t *dev = NULL;
    tcs3448_priv_t *priv = NULL;
    uint16_t sample_rate_ticks;
    esp_err_t ret;
    bool hw_owned = false;

    if (config == NULL || config->sccb_handle == NULL) {
        return NULL;
    }

    sample_rate_ticks = config->sample_rate_ticks ? config->sample_rate_ticks
                        : CONFIG_TCS3448_DEFAULT_SAMPLE_RATE_TICKS;

    dev = calloc(1, sizeof(esp_cam_sls_device_t));
    if (dev == NULL) {
        ESP_LOGE(TAG, "no memory for SLS device");
        return NULL;
    }
    priv = calloc(1, sizeof(tcs3448_priv_t));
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

    priv->again = TCS3448_DEFAULT_AGAIN;
    priv->atime = TCS3448_DEFAULT_ATIME;
    priv->astep = TCS3448_DEFAULT_ASTEP;
    priv->fd_time = TCS3448_DEFAULT_FD_TIME; /* ≈1 ms; tune on board if needed */
    priv->fd_gain = TCS3448_DEFAULT_FD_GAIN;
    priv->want_low_power = false;
    priv->auto_gain = true;
    priv->auto_tint = true;
    priv->acq_dirty = false;
    priv->again_max = TCS3448_AUTO_GAIN_MAX;
    tcs3448_recalc_timing(priv);

    dev->name = TAG;
    dev->ops = &tcs3448_ops;
    dev->info = &priv->info;
    dev->sample_rate_ticks = sample_rate_ticks;
    dev->sccb_handle = config->sccb_handle;
    dev->priv = priv;

    /* Power-on format from Kconfig: sets mode + channel_count + caps. */
    ret = tcs3448_set_default_format(dev);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "failed to set default format");
        goto err;
    }

    if (!tcs3448_check_id(dev)) {
        ESP_LOGE(TAG, "TCS3448 not detected");
        goto err;
    }
    /* ID matched: subsequent failures must power the chip down. */
    hw_owned = true;

    if (tcs3448_soft_reset(dev) != ESP_OK) {
        ESP_LOGE(TAG, "soft reset failed");
        goto err;
    }
    if (tcs3448_enable_combined(dev) != ESP_OK) {
        ESP_LOGE(TAG, "failed to enable combined format");
        goto err;
    }
    priv->acq_dirty = false;
    tcs3448_invalidate_cache(dev);

    /* Give the first conversion a chance to complete before starting the timer. */
    vTaskDelay(pdMS_TO_TICKS((priv->tint_us / 1000U) * 3U + 50U));
    if (pthread_mutex_lock(&dev->lock) == 0) {
        (void)tcs3448_sample_update(dev);
        pthread_mutex_unlock(&dev->lock);
    }

    ret = esp_cam_sls_sample_worker_start(dev, tcs3448_sample_update, "tcs3448_sls");
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "failed to start SLS sample worker");
        goto err;
    }

    dev->timer = SLS_TIMER_CREATE("tcs3448_tmr", sample_rate_ticks, esp_cam_sls_timer_callback, dev);
    if (dev->timer == NULL) {
        ESP_LOGE(TAG, "failed to create SLS timer");
        goto err;
    }
    if (SLS_TIMER_START(dev->timer) != pdPASS) {
        ESP_LOGE(TAG, "failed to start SLS timer");
        goto err;
    }

    ESP_LOGI(TAG, "Detected Cam SLS TCS3448, mode=%d, smux=%u, ch=%u, sample_rate=%u ticks"
             " (auto gain+tint)",
             (int)priv->info.mode, (unsigned)priv->auto_smux,
             (unsigned)priv->info.channel_count, sample_rate_ticks);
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
        (void)tcs3448_write8(dev, TCS3448_REG_ENABLE, 0); /* PON=0 → sleep */
    }
    free(dev->priv);
    pthread_mutex_destroy(&dev->lock);
    free(dev);
    return NULL;
}
