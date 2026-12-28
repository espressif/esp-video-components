/*
 * SPDX-FileCopyrightText: 2024-2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: ESPRESSIF MIT
 */

#pragma once

#include <stdint.h>
#include <sys/param.h>
#include <stdbool.h>
#include <pthread.h>
#include "driver/isp.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifndef ARRAY_SIZE
#define ARRAY_SIZE(a)               (sizeof(a) / sizeof((a)[0]))
#endif

#define ISP_AWB_REGIONS             1   /*!< Auto white balance regions (global bucket) */
#ifdef ISP_AWB_WINDOW_X_NUM
#define ISP_AWB_SUBWIN_X_NUM        ISP_AWB_WINDOW_X_NUM   /*!< AWB sub-windows X number */
#else
#define ISP_AWB_SUBWIN_X_NUM        0
#endif
#ifdef ISP_AWB_WINDOW_Y_NUM
#define ISP_AWB_SUBWIN_Y_NUM        ISP_AWB_WINDOW_Y_NUM   /*!< AWB sub-windows Y number */
#else
#define ISP_AWB_SUBWIN_Y_NUM        0
#endif
#define ISP_AWB_SUBWIN_NUM          (ISP_AWB_SUBWIN_X_NUM * ISP_AWB_SUBWIN_Y_NUM)   /*!< AWB sub-windows; grid matches AE block count on current SoC */
#define ISP_AE_REGIONS              (ISP_AE_BLOCK_X_NUM * ISP_AE_BLOCK_Y_NUM)   /*!< Auto exposure regions */

/**
 * @brief ISP statistics flags.
 */
#define IPA_STATS_FLAGS_AWB         (1 << 0)    /*!< ISP statistics has auto white balance */
#define IPA_STATS_FLAGS_AE          (1 << 1)    /*!< ISP statistics has auto exposure */
#define IPA_STATS_FLAGS_HIST        (1 << 2)    /*!< ISP statistics has histogram */
#define IPA_STATS_FLAGS_SHARPEN     (1 << 3)    /*!< ISP statistics has sharpen */
#define IPA_STATS_FLAGS_AF          (1 << 4)    /*!< ISP statistics has auto focus */
#define IPA_STATS_FLAGS_AWB_SUBWIN  (1 << 5)    /*!< ISP statistics has per-subwindow AWB (valid with ISP AWB path) */

/**
 * @brief IPA meta data flags.
 */
#define IPA_METADATA_FLAGS_AWB      (1 << 0)    /*!< Meta data has AWB */
#define IPA_METADATA_FLAGS_RG       (1 << 1)    /*!< Meta data has red gain */
#define IPA_METADATA_FLAGS_BG       (1 << 2)    /*!< Meta data has blue gain */
#define IPA_METADATA_FLAGS_ET       (1 << 3)    /*!< Meta data has exposure */
#define IPA_METADATA_FLAGS_GN       (1 << 4)    /*!< Meta data has pixel gain */
#define IPA_METADATA_FLAGS_BF       (1 << 5)    /*!< Meta data has bayer filter */
#define IPA_METADATA_FLAGS_SH       (1 << 6)    /*!< Meta data has sharpen */
#define IPA_METADATA_FLAGS_GAMMA    (1 << 7)    /*!< Meta data has GAMMA */
#define IPA_METADATA_FLAGS_CCM      (1 << 8)    /*!< Meta data has CCM */
#define IPA_METADATA_FLAGS_BR       (1 << 9)    /*!< Meta data has brightness */
#define IPA_METADATA_FLAGS_CN       (1 << 10)   /*!< Meta data has contrast */
#define IPA_METADATA_FLAGS_ST       (1 << 11)   /*!< Meta data has saturation */
#define IPA_METADATA_FLAGS_HUE      (1 << 12)   /*!< Meta data has hue */
#define IPA_METADATA_FLAGS_DM       (1 << 13)   /*!< Meta data has demosaic */
#define IPA_METADATA_FLAGS_LSC      (1 << 14)   /*!< Meta data has LSC */
#define IPA_METADATA_FLAGS_AETL     (1 << 15)   /*!< Meta data has sensor AE target level */
#define IPA_METADATA_FLAGS_SR       (1 << 16)   /*!< Meta data has statistics region */
#define IPA_METADATA_FLAGS_AF       (1 << 17)   /*!< Meta data has AF */
#define IPA_METADATA_FLAGS_FP       (1 << 18)   /*!< Meta data has focus position */
#define IPA_METADATA_FLAGS_BLC      (1 << 19)   /*!< Meta data has BLC */
#define IPA_METADATA_FLAGS_DPC      (1 << 20)   /*!< Meta data has DPC */
#define IPA_METADATA_FLAGS_IR       (1 << 21)   /*!< Meta data has IR mode */
#define IPA_METADATA_FLAGS_WL       (1 << 22)   /*!< Meta data has white light */
#define IPA_METADATA_FLAGS_FPS      (1 << 23)   /*!< Meta data has sensor FPS (slow shutter) */


#define IPA_GAMMA_FLAGS_RED         (1 << 0)   /*!< GAMMA red channel needs to update */
#define IPA_GAMMA_FLAGS_GREEN       (1 << 1)   /*!< GAMMA green channel needs to update */
#define IPA_GAMMA_FLAGS_BLUE        (1 << 2)   /*!< GAMMA blue channel needs to update */

/**
 * @brief Auto gain control metering mode
 */
typedef enum esp_ipa_agc_meter_mode {
    ESP_IPA_AGC_METER_AVERAGE = 0,              /*!< Use default metering weight table */
    ESP_IPA_AGC_METER_HIGHLIGHT_PRIOR,          /*!< Use default metering weight table + high light priority config */
    ESP_IPA_AGC_METER_LOWLIGHT_PRIOR,           /*!< Use default metering weight table + low light priority config */
    ESP_IPA_AGC_METER_LIGHT_THRESHOLD           /*!< Use default metering weight table + light threshold config */
} esp_ipa_agc_meter_mode_t;

/**
 * @brief The source data model type of analyzing image color temperature.
 */
typedef enum esp_ipa_ian_ct_model {
    ESP_IPA_IAN_CT_MODEL_0 = 0,                 /*!< The source data model type 0 */
    ESP_IPA_IAN_CT_MODEL_1,                     /*!< The source data model type 1 */
    ESP_IPA_IAN_CT_MODEL_2,                     /*!< The source data model type 2 */
} esp_ipa_ian_ct_model_t;

/**
 * @brief CCM data generation model
 */
typedef enum esp_ipa_acc_ccm_model {
    ESP_IPA_ACC_CCM_MODEL_0 = 0,                /*!< CCM data generation model type 0 */
    ESP_IPA_ACC_CCM_MODEL_1,                    /*!< CCM data generation model type 1 */
} esp_ipa_acc_ccm_model_t;

/**
 * @brief Auto gain control anti-flicker mode
 */
typedef enum esp_ipa_agc_anti_flicker_mode {
    ESP_IPA_AGC_ANTI_FLICKER_FULL = 0,
    ESP_IPA_AGC_ANTI_FLICKER_PART,
    ESP_IPA_AGC_ANTI_FLICKER_NONE,
} esp_ipa_agc_anti_flicker_mode_t;

/**
 * @brief AF data model type
 */
typedef enum esp_ipa_af_model {
    ESP_IPA_AF_MODEL_0 = 0,                     /*!< AF data process model type 0 */
} esp_ipa_af_model_t;

/**
 * @brief ATC data model type
 */
typedef enum esp_ipa_atc_model {
    ESP_IPA_ATC_MODEL_0 = 0,                     /*!< ATC data process model type 0 */
} esp_ipa_atc_model_t;

/**
 * @brief IR data model type
 */
typedef enum esp_ipa_ir_model {
    ESP_IPA_IR_MODEL_0 = 0,                     /*!< IR data process model type 0 */
} esp_ipa_ir_model_t;

/**
 * @brief GAMMA model type
 */
typedef enum esp_ipa_aen_gamma_model {
    ESP_IPA_AEN_GAMMA_MODEL_0 = 0,             /*!< GAMMA model type 0 */
    ESP_IPA_AEN_GAMMA_MODEL_1,                 /*!< GAMMA model type 1 */
} esp_ipa_aen_gamma_model_t;

/**
 * @brief BLC model type
 */
typedef enum esp_ipa_acc_blc_model {
    ESP_IPA_ACC_BLC_MODEL_0 = 0,              /*!< BLC model type 0 */
} esp_ipa_acc_blc_model_t;

/**
 * @brief DPC data model type
 */
typedef enum esp_ipa_dpc_model {
    ESP_IPA_DPC_MODEL_0 = 0,                  /*!< Use parameters of the nearest gain node, with optional debounce */
    ESP_IPA_DPC_MODEL_1,                      /*!< Linearly interpolate parameters between neighboring gain nodes */
} esp_ipa_dpc_model_t;

/**
 * @brief DPC dynamic correction method
 *
 * Values match ISP `esp_isp_dpc_dynamic_method_t` so metadata can be applied without conversion.
 */
typedef enum esp_ipa_dpc_dynamic_method {
    ESP_IPA_DPC_DYNAMIC_METHOD_1 = 0,         /*!< Detects a pixel outside [min8 - low_threshold, max8 + high_threshold] */
    ESP_IPA_DPC_DYNAMIC_METHOD_2 = 1,         /*!< Applies ratio screening followed by an estimate-based adaptive threshold test */
} esp_ipa_dpc_dynamic_method_t;

struct esp_ipa;
struct esp_ipa_pipeline;

/**
 * @brief Sensor focus information.
 */
typedef struct esp_ipa_sensor_focus {
    uint32_t max_pos;                           /*!< Maximum focus position */
    uint32_t min_pos;                           /*!< Minimum focus position */
    uint32_t cur_pos;                           /*!< Current focus position */
    uint32_t step_pos;                          /*!< Step focus position */

    int64_t start_time;                         /*!< Absolute time of focus starts moving */
    uint16_t period_in_us;                      /*!< Step period in microseconds */
    uint16_t codes_per_step;                    /*!< Codes number per step. Used by linear slope control */
    uint8_t mode;                               /*!< Motor mode. 0x2: linear slope, move time scales with distance. 0x3: dual level, one step period per move */
} esp_ipa_sensor_focus_t;

/**
 * @brief Camera sensor information.
 */
typedef struct esp_ipa_sensor {
    uint32_t width;                         /*!< Current output picture width */
    uint32_t height;                        /*!< Current output picture height */

    uint32_t max_exposure;                  /*!< Maximum exposure, unit is micro second */
    uint32_t min_exposure;                  /*!< Minmium exposure, unit is micro second */
    uint32_t cur_exposure;                  /*!< Current exposure, unit is micro second */
    uint32_t step_exposure;                 /*!< Step exposure, unit is micro second; if step_exposure == 0, step size is uneven */

    float max_gain;                         /*!< Maximum gain */
    float min_gain;                         /*!< Minimum gain */
    float cur_gain;                         /*!< Current gain */
    float step_gain;                        /*!< Step gain; if step_gain == 0.0, step size is uneven */

    uint32_t cur_fps;                       /*!< Current sensor FPS; 0 if unknown */
    uint32_t max_fps;                       /*!< Format maximum FPS (full-rate tier); 0 if unknown */
    uint32_t full_max_exposure;             /*!< Max exposure at full-rate FPS, unit is micro second; used by slow shutter exit */

    uint32_t max_ae_target_level;           /*!< Maximum Sensor AE target level */
    uint32_t min_ae_target_level;           /*!< Minimum Sensor AE target level */
    uint32_t cur_ae_target_level;           /*!< Current Sensor AE target level */
    uint32_t step_ae_target_level;          /*!< Step Sensor AE target level */

    esp_ipa_sensor_focus_t *focus_info;     /*!< Sensor focus information, if sensor does not support setting focus, set to NULL */

    uint32_t cur_saturation;                /*!< Current saturation, used to restore after leaving IR mode */

    bool ir_led_on;                            /*!< Caller-supplied IR LED state. true: LED is on */

    /**
     * IR LED brightness in sensor units.
     * step 0 means the step size is uneven and the current level is kept.
     */
    struct {
        uint32_t max;                       /*!< Maximum IR LED brightness */
        uint32_t min;                       /*!< Minimum IR LED brightness */
        uint32_t step;                      /*!< IR LED brightness step */
        uint32_t cur;                       /*!< Current IR LED brightness */
    } ir_led_brightness;                    /*!< IR LED brightness */

    /**
     * Sensor line period in nanoseconds (ISP exposure register ↔ µs mapping).
     * The ISP producer must copy the format ``tline_ns`` here. Leaving 0 uses
     * nearest integer-step lines ``round(us / step_exposure)``, which matches
     * an exact integer-µs period but mis-bins fractional-µs lines (e.g. FULL
     * 8333 → read 8319 at step 26 / tline 26666 ns).
     */
    uint32_t tline_ns;                      /*!< Line time in ns; 0 = nearest integer step */
} esp_ipa_sensor_t;

/**
 * @brief The selected image region.
 */
typedef struct esp_ipa_region {
    uint32_t left;                          /*!< The left coordinate of the selected image region */
    uint32_t top;                           /*!< The top coordinate of the selected image region */
    uint32_t width;                         /*!< The width of the selected image region */
    uint32_t height;                        /*!< The height of the selected image region */
} esp_ipa_region_t;

/**
 * @brief ISP auto white balance statistics.
 */
typedef struct esp_ipa_stats_awb {
    uint32_t counted;                       /*!< white patch number that counted by AWB in the window */
    uint32_t sum_r;                         /*!< The sum of R channel of these white patches */
    uint32_t sum_g;                         /*!< The sum of G channel of these white patches */
    uint32_t sum_b;                         /*!< The sum of B channel of these white patches */
} esp_ipa_stats_awb_t;

/**
 * @brief ISP auto exposure statistics.
 */
typedef struct esp_ipa_stats_ae {
    uint32_t luminance;                     /*!< Luminance, it refers how luminant an image is */
} esp_ipa_stats_ae_t;

/**
 * @brief ISP histogram statistics.
 */
typedef struct esp_ipa_stats_hist {
    uint32_t value;                         /*!< Histogram value */
} esp_ipa_stats_hist_t;

/**
 * @brief ISP sharpen statistics.
 */
typedef struct esp_ipa_stats_sharpen {
    uint8_t value;                          /*!< Sharpen high frequency pixel maximum value */
} esp_ipa_stats_sharpen_t;

/**
 * @brief ISP auto focus statistics.
 */
typedef struct esp_ipa_stats_af {
    uint32_t definition;                    /*!< Definition value of auto focus statistics region */
    uint32_t luminance;                     /*!< Luma value of auto focus statistics region */
} esp_ipa_stats_af_t;

/**
 * @brief ISP statistics for IPA.
 *
 * Callers of esp_ipa_pipeline_process() must upload real-time statistics every
 * cycle. IPA metadata may change statistics parameters from configuration, but
 * the statistics stream itself must not stop.
 */
typedef struct esp_ipa_stats {
    uint64_t seq;                           /*!< ISP statistics sequence */

    uint32_t flags;                         /*!< ISP statistics flags */

    /*!< ISP auto white balance statistics */

    esp_ipa_stats_awb_t awb_stats[ISP_AWB_REGIONS];

    /*!< Per-subwindow AWB statistics, one element per grid cell [x][y] */

    esp_ipa_stats_awb_t awb_subwin[ISP_AWB_SUBWIN_X_NUM][ISP_AWB_SUBWIN_Y_NUM];

    /*!< ISP auto exposure statistics */

    esp_ipa_stats_ae_t ae_stats[ISP_AE_REGIONS];

    /*!< ISP histogram statistics */

    esp_ipa_stats_hist_t hist_stats[ISP_HIST_SEGMENT_NUMS];

    /*!< ISP sharpen statistics */

    esp_ipa_stats_sharpen_t sharpen_stats;

    /*!< ISP auto focus statistics */

    esp_ipa_stats_af_t af_stats[ISP_AF_WINDOW_NUM];
} esp_ipa_stats_t;

/**
 * @brief ISP BLC(black level correction) meta data.
 */
typedef struct esp_ipa_blc {
    bool stretch;                           /*!< Stretch configurations for each channel */
    uint16_t top_left_chan_offset;          /*!< Correction offset for top left channel of the raw Bayer image  */
    uint16_t top_right_chan_offset;         /*!< Correction offset for top right channel of the raw Bayer image */
    uint16_t bottom_left_chan_offset;       /*!< Correction offset for bottom left channel of the raw Bayer image */
    uint16_t bottom_right_chan_offset;      /*!< Correction offset for bottom right channel of the raw Bayer image */
} esp_ipa_blc_t;

/**
 * @brief ISP BF(bayer filter) meta data.
 */
typedef struct esp_ipa_denoising_bf {
    uint8_t level;      /*!< BF denoising level*/
    uint8_t matrix[ISP_BF_TEMPLATE_X_NUMS][ISP_BF_TEMPLATE_Y_NUMS];     /*!< BF filter matrix */
} esp_ipa_denoising_bf_t;

/**
 * @brief ISP sharpen meta data.
 */
typedef struct esp_ipa_sharpen {
    uint8_t h_thresh;   /*!< Sharpen high threshold of high frequency component */
    uint8_t l_thresh;   /*!< Sharpen low threshold of high frequency component */
    float h_coeff;      /*!< Sharpen coefficient of high threshold */
    float m_coeff;      /*!< Sharpen coefficient of middle threshold(value between "l_thresh" and "h_thresh" ) */
    uint8_t matrix[ISP_SHARPEN_TEMPLATE_X_NUMS][ISP_SHARPEN_TEMPLATE_Y_NUMS];   /*!< Sharpen filter matrix */
} esp_ipa_sharpen_t;

/**
 * @brief ISP GAMMA channel meta data.
 */
typedef struct esp_ipa_gamma_channel {
    uint8_t x[ISP_GAMMA_CURVE_POINTS_NUM];  /*!< GAMMA point X coordinate */
    uint8_t y[ISP_GAMMA_CURVE_POINTS_NUM];  /*!< GAMMA point Y coordinate */
} esp_ipa_gamma_channel_t;

/**
 * @brief ISP GAMMA meta data.
 */
typedef struct esp_ipa_gamma {
    uint32_t flags;                         /*!< GAMMA flags */

    esp_ipa_gamma_channel_t red;            /*!< GAMMA parameters for red channel */
    esp_ipa_gamma_channel_t green;          /*!< GAMMA parameters for green channel */
    esp_ipa_gamma_channel_t blue;           /*!< GAMMA parameters for blue channel */
} esp_ipa_gamma_t;

/**
 * @brief ISP CCM meta data.
 */
typedef struct esp_ipa_ccm {
    float matrix[ISP_CCM_DIMENSION][ISP_CCM_DIMENSION]; /*!< Color correction matrix */
} esp_ipa_ccm_t;

/**
 * @brief Demosaic meta data.
 */
typedef struct esp_ipa_demosaic {
    float gradient_ratio;                   /*!< Demosaic gradient ratio */
} esp_ipa_demosaic_t;

/**
 * @brief LSC(lens shadow correction) meta data.
 */
typedef struct esp_ipa_lsc {
    bool enable;                                /*!< true: enable LSC, false: disable LSC */
    const isp_lsc_gain_t *gain_r;               /*!< LSC gain array for R channel */
    const isp_lsc_gain_t *gain_gr;              /*!< LSC gain array for GR channel */
    const isp_lsc_gain_t *gain_gb;              /*!< LSC gain array for GB channel */
    const isp_lsc_gain_t *gain_b;               /*!< LSC gain array for B channel */
    uint32_t lsc_gain_array_size;               /*!< LSC gain array size */
} esp_ipa_lsc_t;

/**
 * @brief AWB(Auto white balance) statistics range meta data.
 */
typedef struct esp_ipa_awb_range {
    uint8_t green_max;                          /*!< Maximum green value */
    uint8_t green_min;                          /*!< Minimum green value */

    float rg_max;                               /*!< Maximum red/green ratio */
    float rg_min;                               /*!< Minimum red/green ratio */

    float bg_max;                               /*!< Maximum blue/green ratio */
    float bg_min;                               /*!< Minimum blue/green ratio */
} esp_ipa_awb_range_t;

/**
 * @brief AF(auto focus) meta data.
 */
typedef struct esp_ipa_af {
    isp_window_t windows[ISP_AF_WINDOW_NUM];    /*!< The sampling windows coordinate configuration of AF */

    uint32_t edge_thresh;                       /*!< AF edge threshold, definition higher than this value will be counted as a valid pixel for calculating AF result */
} esp_ipa_af_t;

/**
 * @brief DPC(dynamic dead pixel correction) meta data.
 *
 * Each gain node may select method 1 or 2. Method 2 ratios and deviation
 * factors are floating-point values in range [0, 1].
 */
typedef struct esp_ipa_dpc {
    esp_ipa_dpc_dynamic_method_t method;            /*!< Dynamic correction method */
    union {
        struct {
            uint8_t high_threshold;                 /*!< A pixel above max8 + high_threshold is a bright dead-pixel candidate (0-255) */
            uint8_t low_threshold;                  /*!< A pixel below min8 - low_threshold is a dark dead-pixel candidate (0-255) */
        } method_1;
        struct {
            float first_stage_upper_ratio;          /*!< Upper bound of the first-stage normal-pixel range, range [0, 1]; must be greater than first_stage_lower_ratio */
            float first_stage_lower_ratio;          /*!< Lower bound of the first-stage normal-pixel range, range [0, 1] */
            float bright_deviation_factor;          /*!< Second-stage bright-pixel sensitivity, range [0, 1] */
            float dark_deviation_factor;            /*!< Second-stage dark-pixel sensitivity, range [0, 1] */
        } method_2;
    };
} esp_ipa_dpc_t;

/**
 * @brief White light parameters
 */
typedef struct esp_ipa_wl {
    uint8_t brightness;                     /*!< Fill light brightness, percent of the full brightness, 0 ~ 100. The LED
                                                 output must be linear to it, the algorithm separates the light
                                                 contribution from the ambient luma with the ratio of two levels */
} esp_ipa_wl_t;

/**
 * @brief IPA meta data, these data are calculated by IPA and configured to ISP hardware
 */
typedef struct esp_ipa_metadata {
    uint32_t flags;                         /*!< IPA meta data flags */

    float red_gain;                         /*!< Red gain */
    float blue_gain;                        /*!< Blue gain */

    uint32_t exposure;                      /*!< Exposure, unit is micro second */

    float gain;                             /*!< Pixel gain */

    esp_ipa_blc_t blc;                      /*!< BLC parameters */

    esp_ipa_denoising_bf_t bf;              /*!< Bayer filter parameters */
    esp_ipa_demosaic_t demosaic;            /*!< Demosaic parameters */

    esp_ipa_sharpen_t sharpen;              /*!< Sharpen parameters */

    esp_ipa_gamma_t gamma;                  /*!< GAMMA parameters */

    esp_ipa_ccm_t ccm;                      /*!< CCM parameters */

    uint32_t brightness;                    /*!< Color brightness */
    uint32_t contrast;                      /*!< Color contrast */
    uint32_t saturation;                    /*!< Color saturation */
    uint32_t hue;                           /*!< Color hue */

    esp_ipa_lsc_t lsc;                      /*!< LSC parameters */

    esp_ipa_awb_range_t awb;                /*!< AWB statistics range parameters */

    uint32_t ae_target_level;               /*!< Sensor AE target level */

    esp_ipa_region_t stats_region;          /*!< Statistics region */

    esp_ipa_af_t af;                        /*!< AF parameters */

    uint32_t focus_pos;                     /*!< Focus position parameter */

    esp_ipa_dpc_t dpc;                      /*!< DPC dynamic correction parameters */

    bool ir_enable;                         /*!< true: IR mode on; false: normal mode */
    uint32_t ir_brightness;                 /*!< IR lamp level in sensor ir_led_brightness units.
                                                 Valid only when ir_enable is true.
                                                 Published together with ir_enable when IPA_METADATA_FLAGS_IR is set */

    esp_ipa_wl_t wl;                        /*!< White light parameters */

    uint32_t fps;                           /*!< Target sensor FPS when IPA_METADATA_FLAGS_FPS is set */
} esp_ipa_metadata_t;

/**
 * @brief AGC two-state slow shutter (auto frame-rate reduction) configuration
 */
typedef struct esp_ipa_agc_slow_shutter_config {
    bool enable;                            /*!< Enable slow shutter state machine */
    uint32_t low_fps;                       /*!< Low-rate tier FPS; must be < sensor max_fps */
    float gain_enter;                       /*!< Enter low tier when gain >= this and exposure is near max */
    float gain_exit;                        /*!< Exit low tier when full-rate equivalent gain <= this; must be > 0 */
    uint8_t debounce_frames;                /*!< Consecutive frames required before switching tier */
} esp_ipa_agc_slow_shutter_config_t;

/**
 * @brief Auto gain control metering light luma priority config
 */
typedef struct esp_ipa_agc_meter_light_prior_config {
    bool use_env_luma;                         /*!< true: use environment variable for light luma threshold; false: use statistics data for light luma threshold */

    union {
        uint8_t luma_low_threshold;             /*!< Light luma low threshold based on statistics data */
        float env_luma_low_threshold;           /*!< Light luma low threshold based on environment */
    };
    union {
        uint8_t luma_high_threshold;            /*!< Light luma high threshold based on statistics data */
        float env_luma_high_threshold;          /*!< Light luma high threshold based on environment */
    };
    uint8_t weight_offset;                      /*!< Light luma weight offset */
    int8_t luma_offset;                         /*!< Light luma offset */
} esp_ipa_agc_meter_light_prior_config_t;

/**
 * @brief Auto gain control metering light threshold unit
 */
typedef struct esp_ipa_agc_meter_light_threshold {
    union {
        uint8_t luma_threshold;                 /*!< Light luma threshold based on statistics data */
        float env_luma_threshold;               /*!< Light luma threshold based on environment */
    };
    uint32_t weight_offset;                     /*!< Light luma weight offset */
} esp_ipa_agc_meter_light_threshold_t;

/**
 * @brief Auto gain control metering light threshold config
 */
typedef struct esp_ipa_agc_meter_light_threshold_config {
    bool use_env_luma;                          /*!< true: use environment variable for light luma threshold; false: use statistics data for light luma threshold */
    const esp_ipa_agc_meter_light_threshold_t *table;   /*!< metering light threshold table */
    uint32_t table_size;                        /*!< metering light threshold table size */
} esp_ipa_agc_meter_light_threshold_config_t;

/**
 * @brief Color saturation and gain mapping data for auto color correction algorithm
 */
typedef struct esp_ipa_acc_sat {
    uint32_t color_temp;                        /*!< Color temperature */
    uint32_t saturation;                        /*!< Color saturation */
} esp_ipa_acc_sat_t;

/**
 * @brief Luma and saturation mapping data.
 *
 * Rows are ordered by increasing luma. The nearest row is used while luma is
 * at or below the last row. A higher luma uses the color temperature table.
 */
typedef struct esp_ipa_acc_sat_luma {
    float luma;                                 /*!< Environment luma */
    uint32_t saturation;                        /*!< Saturation for this luma */
} esp_ipa_acc_sat_luma_t;

/**
 * @brief Color temperature and color correction matrix mapping data for auto color correction algorithm
 */
typedef struct esp_ipa_acc_ccm_unit {
    uint32_t color_temp;                        /*!< Color temperature */
    esp_ipa_ccm_t ccm;                          /*!< ISP color correction matrix parameter */
} esp_ipa_acc_ccm_unit_t;

/**
 * @brief CCM blend strength and gain mapping data for auto color correction algorithm
 */
typedef struct esp_ipa_acc_ccm_gain_lut {
    float gain;                                 /*!< Camera sensor gain */
    float strength;                             /*!< CCM blend strength s: output = (1-s)*I + s*ccm */
} esp_ipa_acc_ccm_gain_lut_t;

/**
 * @brief Color temperature and lens shadow correction parameters mapping data for auto color correction algorithm
 */
typedef struct esp_ipa_acc_lsc_lut {
    uint32_t color_temp;                        /* Color temperature */
    esp_ipa_lsc_t lsc;                          /* Lens shadow correction parameters */
} esp_ipa_acc_lsc_lut_t;

/**
 * @brief Sensor gain and LSC color-temperature table mapping for auto color correction algorithm
 *
 * Lookup order: select nearest gain node first, then nearest color temperature in that node.
 * LSC parameters are taken directly from the selected table entry (no runtime generation).
 */
typedef struct esp_ipa_acc_lsc_gain_lut {
    float gain;                                 /* Camera sensor gain */
    const esp_ipa_acc_lsc_lut_t *ct_table;      /* Color temperature and LSC parameters mapping table */
    uint32_t ct_table_size;                     /* Color temperature and LSC parameters mapping table size */
} esp_ipa_acc_lsc_gain_lut_t;

/**
 * @brief LSC mapping data in specific resolution for auto color correction algorithm
 *
 * Compatibility:
 * - Legacy: set `lsc_gain_table` / `lsc_gain_table_size` (CT → LSC), leave `gain_table` NULL
 * - New: set `gain_table` / `gain_table_size` (gain → CT → LSC); preferred when non-NULL
 */
typedef struct esp_ipa_acc_lsc {
    uint32_t width;                             /* Picture width */
    uint32_t height;                            /* Picture height */
    const esp_ipa_acc_lsc_lut_t *lsc_gain_table;    /* Legacy CT and LSC parameters mapping table */
    uint32_t lsc_gain_table_size;               /* Legacy CT and LSC parameters mapping table size */
    const esp_ipa_acc_lsc_gain_lut_t *gain_table;   /* Sensor gain and LSC CT-table mapping table */
    uint32_t gain_table_size;                   /* Sensor gain and LSC CT-table mapping table size */
} esp_ipa_acc_lsc_t;

/**
 * @brief Bayer filter parameter and gain mapping data for auto denoising algorithm
 */
typedef struct esp_ipa_adn_bf {
    uint32_t gain;                              /*!< Camera sensor gain, unit is 0.001 */
    esp_ipa_denoising_bf_t bf;                  /*!< ISP bayer filter parameter  */
} esp_ipa_adn_bf_t;

/**
 * @brief BLC parameter and gain mapping data for auto BLC algorithm
 */
typedef struct esp_ipa_acc_blc_param {
    float gain;                                 /*!< Camera sensor gain, unit is 0.001 */
    esp_ipa_blc_t blc_param;                    /*!< ISP BLC parameter  */
} esp_ipa_acc_blc_param_t;

/**
 * @brief Demosaic parameter and gain mapping data for auto denoising algorithm
 */
typedef struct esp_ipa_adn_dm {
    uint32_t gain;                              /*!< Camera sensor gain, unit is 0.001 */
    esp_ipa_demosaic_t dm;                      /*!< ISP demosaic parameter  */
} esp_ipa_adn_dm_t;

/**
 * @brief GAMMA value look-up table unit
 */
typedef struct esp_ipa_aen_gamma_unit {
    float luma;                                 /*!< Luma value or backlight degree */
    esp_ipa_gamma_t gamma;                      /*!< GAMMA parameter */
} esp_ipa_aen_gamma_unit_t;

/**
 * @brief Backlight enhancement configuration for auto enhancement algorithm
 *
 * Detection: low = sum(hist[low]) / sum(hist), high = sum(hist[high]) / sum(hist).
 * Enable when low > low_hist_ratio_threshold, high > high_hist_ratio_threshold
 * and env luma > env_luma_threshold.
 * Anti-jitter: consecutive detect count must be > detect_count_threshold;
 * count saturates at detect_count_threshold + detect_count_margin;
 * low/high ratios are IIR-filtered by hist_ratio_filter.
 */
typedef struct esp_ipa_aen_gamma_backlight_config {
    float low_hist_ratio_threshold;             /*!< Low-bin histogram ratio threshold */
    float high_hist_ratio_threshold;            /*!< High-bin histogram ratio threshold */
    float env_luma_threshold;                   /*!< Environment luma threshold for backlight detection */

    uint8_t low_index_start;                    /*!< Low start index in histogram */
    uint8_t low_index_end;                      /*!< Low end index in histogram */
    uint8_t high_index_start;                   /*!< High start index in histogram */
    uint8_t high_index_end;                     /*!< High end index in histogram */

    const char *luma_env;                       /*!< Environment luma variable name */

    uint16_t detect_count_threshold;            /*!< Anti-jitter: backlight on when detect count > this */
    uint16_t detect_count_margin;               /*!< Anti-jitter: extra count above threshold; defaults to detect_count_threshold */
    float hist_ratio_filter;                    /*!< Anti-jitter IIR filter coefficient for low/high ratios, range [0, 1] */

    esp_ipa_aen_gamma_model_t model;            /*!< GAMMA model used in backlight mode */
    float luma_min_step;                        /*!< Minimum backlight degree step to update GAMMA */

    const esp_ipa_aen_gamma_unit_t *gamma_table; /*!< GAMMA look-up table keyed by backlight degree (luma field) */
    uint32_t gamma_table_size;                  /*!< Backlight GAMMA look-up table size */
} esp_ipa_aen_gamma_backlight_config_t;

/**
 * @brief GAMMA parameter for auto enhancement algorithm
 */
typedef struct esp_ipa_aen_gamma_config {
    esp_ipa_aen_gamma_model_t model;            /*!< GAMMA model */

    const char *luma_env;                       /*!< Luma environment variable name */

    float luma_min_step;                        /*!< Luma minmium step value */

    const esp_ipa_aen_gamma_unit_t *gamma_table;    /*!< GAMMA value look-up table */
    uint32_t gamma_table_size;                  /*!< GAMMA value look-up table or extension value look-up table size */

    const esp_ipa_aen_gamma_backlight_config_t *backlight; /*!< Backlight enhancement configuration */
} esp_ipa_aen_gamma_config_t;

/**
 * @brief Sharpen parameter and gain mapping data for auto enhancement algorithm
 */
typedef struct esp_ipa_aen_sharpen {
    uint32_t gain;                              /*!< Camera sensor gain, unit is 0.001 */
    esp_ipa_sharpen_t sharpen;                  /*!< ISP sharpen parameter */
} esp_ipa_aen_sharpen_t;

/**
 * @brief Color contrast and gain mapping data for auto enhancement algorithm
 */
typedef struct esp_ipa_aen_con {
    uint32_t gain;                              /*!< Camera sensor gain, unit is 0.001 */
    uint32_t contrast;                          /*!< Color contrast parameter */
} esp_ipa_aen_con_t;

/**
 * @brief Color temperature basic parameters.
 */
typedef struct esp_ipa_ian_ct_basic_param {
    float a0;                                   /*!< Basic parameter a0 */
    float a1;                                   /*!< Basic parameter a1 */
} esp_ipa_ian_ct_basic_param_t;

/**
 * @brief Color temperature analyze configuration
 */
typedef struct esp_ipa_ian_ct_config {
    esp_ipa_ian_ct_model_t model;               /*!< The source data module type */
    float m_a0, m_a1, m_a2;                     /*!< The source data module parameters */

    float f_n0;                                 /*!< Color temperature filter parameter n0 */
    const esp_ipa_ian_ct_basic_param_t *bp;     /*!< Color temperature basic parameters table */
    uint16_t bp_nums;                           /*!< Color temperature basic parameters table size */
    uint16_t min_step;                          /*!< Color temperature minimum step value */

    float g_a0, g_a1;                           /*!< Color temperature parameters g_a1 */
    const float *g_a2;                          /*!< Color temperature parameters g_a2 table */
    const uint16_t g_a2_nums;                   /*!< Color temperature parameters g_a2 table size */
} esp_ipa_ian_ct_config_t;

/**
 * @brief Light luma and scene histogram analyze configuration
 */
typedef struct esp_ipa_ian_luma_hist_config {
    const uint8_t mean[ISP_HIST_SEGMENT_NUMS];  /*!< Histogram segment mean table */

    uint8_t low_index_start;                    /*!< Low start index in histogram */
    uint8_t low_index_end;                      /*!< Low end index in histogram */

    uint8_t high_index_start;                   /*!< High start index in histogram */
    uint8_t high_index_end;                     /*!< High end index in histogram */

    float back_light_radio_threshold;           /*!< Back light radio threshold */
} esp_ipa_ian_luma_hist_config_t;

/**
 * @brief Light luma and scene AE analyze configuration
 */
typedef struct esp_ipa_ian_luma_ae_config {
    const uint8_t weight[ISP_AE_REGIONS];       /*!< AE luma weight table */
} esp_ipa_ian_luma_ae_config_t;

/**
 * @brief Environment light luma and scene analyze configuration
 */
typedef struct esp_ipa_ian_env_luma_config {
    float k;                                    /*!< Environment light luma and scene analyze configuration */

    const float *speed_param;                   /*!< Environment light luma speed parameter array */
    uint8_t speed_param_size;                   /*!< Environment light luma speed parameter array size */

    const uint8_t weight[ISP_AE_REGIONS];       /*!< Environment light luma weight table */
} esp_ipa_ian_luma_env_config_t;

/**
 * @brief Light luma and scene analyze configuration
 */
typedef struct esp_ipa_ian_luma_config {
    const esp_ipa_ian_luma_hist_config_t *hist; /*!< Light luma and scene histogram analyze configuration */
    const esp_ipa_ian_luma_ae_config_t *ae;     /*!< Light luma and scene AE analyze configuration */
    const esp_ipa_ian_luma_env_config_t *env;   /*!< Environment light luma and scene analyze configuration */
} esp_ipa_ian_luma_config_t;

/**
 * @brief Image analyze configuration
 */
typedef struct esp_ipa_ian_config {
    const esp_ipa_ian_ct_config_t *ct;          /*!< Color temperature analyze configuration */
    const esp_ipa_ian_luma_config_t *luma;      /*!< Light luma and scene analyze configuration */

    bool enable_log;                            /*!< Enable image analyze algorithm log */
} esp_ipa_ian_config_t;

/**
 * @brief AWB algorithm model.
 */
typedef enum esp_ipa_awb_model {
    ESP_IPA_AWB_MODEL_0 = 0,                    /*!< Use gray world*/
    ESP_IPA_AWB_MODEL_1,                        /*!< Use color temperature indexing */
    ESP_IPA_AWB_MODEL_2,                        /*!< Zone classifier: per-subwindow CT-zone classification + temporal smoothing, with optional ref_point attraction / CT export */
    ESP_IPA_AWB_MODEL_3                         /*!< Fixed CT: apply configured rg/bg as WBG and publish ct; no statistics */
} esp_ipa_awb_model_t;

/**
 * @brief AWB CT zone type (chromaticity bucket keyed by color temperature).
 *
 * Only neutral zones (UHCT..ULCT) participate in illuminant selection.
 * GREEN / SKIN are content-zones used during classification so those
 * sub-windows do not poison the illuminant estimate.
 */
typedef enum esp_ipa_awb_zone_type {
    ESP_IPA_AWB_ZONE_UHCT = 0,                  /*!< Ultra-high CT (e.g. > 7500K, sky/bluish) */
    ESP_IPA_AWB_ZONE_HCT,                       /*!< High CT (~6000..7500K, overcast/daylight) */
    ESP_IPA_AWB_ZONE_MCT,                       /*!< Mid CT (~4500..6000K, daylight/fluorescent) */
    ESP_IPA_AWB_ZONE_LCT,                       /*!< Low CT (~3500..4500K, warm fluorescent/halogen) */
    ESP_IPA_AWB_ZONE_ULCT,                      /*!< Ultra-low CT (< 3500K, incandescent) */
    ESP_IPA_AWB_ZONE_GREEN,                     /*!< Greenish chromaticity bucket (excluded from illuminant vote) */
    ESP_IPA_AWB_ZONE_SKIN,                      /*!< Skin-tone bucket (excluded from illuminant vote) */
    ESP_IPA_AWB_ZONE_MAX                        /*!< Sentinel / upper bound for accumulators */
} esp_ipa_awb_zone_type_t;

/**
 * @brief Chromaticity bounding box describing one AWB zone (model 2).
 *
 * A sub-window whose (R/G, B/G) falls inside the box is counted into this zone.
 * Zones are checked in array order; first match wins.
 */
typedef struct esp_ipa_awb_zone {
    esp_ipa_awb_zone_type_t type;               /*!< Zone category (used to exclude SKIN/GREEN from vote) */
    float rg_min;                               /*!< Inclusive lower bound on R/G */
    float rg_max;                               /*!< Inclusive upper bound on R/G */
    float bg_min;                               /*!< Inclusive lower bound on B/G */
    float bg_max;                               /*!< Inclusive upper bound on B/G */
    uint32_t leave_count;                       /*!< Hits another zone must accumulate before this zone can be left. Both 0 keep the previous count comparison. Each of the 7 zone types has one pair; the first enabled entry of that type supplies it */
    uint32_t enter_count;                       /*!< Hits this zone must accumulate before it can become current. Both 0 keep the previous count comparison. Each of the 7 zone types has one pair; the first enabled entry of that type supplies it */
    bool  enabled;                              /*!< If false this zone is skipped entirely */
} esp_ipa_awb_zone_t;

/**
 * @brief Calibrated AWB reference point at a known color temperature (model 2).
 *
 * After zone voting produces a (rg, bg), the result can be "snapped" to the
 * nearest ref_point if it lies within that point's ::radius, and the two
 * closest points are used to interpolate an estimated CT.
 */
typedef struct esp_ipa_awb_ct_point {
    uint32_t ct;                                /*!< Color temperature of this reference (Kelvin) */
    float rg;                                   /*!< Measured/calibrated R/G at this CT */
    float bg;                                   /*!< Measured/calibrated B/G at this CT */
    float radius;                               /*!< Chroma-distance attraction radius; <=0 disables snapping */
} esp_ipa_awb_ct_point_t;

/**
 * @brief One fixed-CT illuminant preset (model 3).
 */
typedef struct esp_ipa_awb_fixed {
    uint32_t ct;                                /*!< Color temperature (Kelvin) */
    float rg;                                   /*!< Chromaticity R/G (> 0) */
    float bg;                                   /*!< Chromaticity B/G (> 0) */
} esp_ipa_awb_fixed_t;

/**
 * @brief Fixed-CT preset table for AWB model 3.
 *
 * JSON:
 * @code
 * "fixed_ct": {
 *     "default_ct": 5000,
 *     "presets": [
 *         { "ct": 3000, "rg": 0.52, "bg": 0.58 },
 *         { "ct": 5000, "rg": 0.56, "bg": 0.54 }
 *     ]
 * }
 * @endcode
 *
 * Legacy single entry (`fixed_ct { ct, rg, bg }`) is equivalent to one preset with
 * `default_ct = ct`. Runtime CT uses `ESP_IPA_AWB_S_CT` or `esp_ipa_awb_set_fixed_ct`.
 * A Kelvin value on a preset is used as stored. A value between two presets is
 * interpolated in mired (1000000 / Kelvin). A value outside the table is clamped
 * to the nearest preset. process applies the cached gains directly.
 */
typedef struct esp_ipa_awb_fixed_cfg {
    uint32_t default_ct;                        /*!< Initial CT (Kelvin); 0 = first preset */
    const esp_ipa_awb_fixed_t *presets;         /*!< Calibrated CT → rg/bg table */
    uint32_t presets_count;                     /*!< Number of entries in ::presets */
} esp_ipa_awb_fixed_cfg_t;

/**
 * @brief Auto white balance algorithm configuration
 */
typedef struct esp_ipa_awb_config {
    esp_ipa_awb_model_t model;                  /*!< AWB algorithm model */

    /* Common configuration parameters */

    float min_red_gain_step;                    /*!< Minimum red channel gain step, less value will not be set into hardware */
    float min_blue_gain_step;                   /*!< Minimum blue channel gain step, less value will not be set into hardware */
    float red_gain_scale;                       /*!< Red channel gain scale, 1.0 means no compensation */
    float blue_gain_scale;                      /*!< Blue channel gain scale, 1.0 means no compensation */

    bool enable_log;                            /*!< Enable auto white balance algorithm log */

    /* Configuration parameters used in model_0 */

    uint32_t min_counted;                       /*!< Minimum white point number, less value will not trigger process */
    esp_ipa_awb_range_t range;                  /*!< AWB statistics range data */

    /* Configuration parameters used in model_1 */

    const char *green_luma_env;                 /*!< Green luma environment variable name */
    float green_luma_init;                      /*!< Green luma initialization value */
    float green_luma_step_ratio;                /*!< Green luma step ratio, when changing ratio is larger then this value, update AWB statistics range */

    bool enable_sub_win;                        /*!< If true (model 0 only): aggregate from AWB sub-windows; requires IPA_STATS_FLAGS_AWB_SUBWIN */
    uint32_t min_subwin_wp_counted;             /*!< Per-subwindow white patch min count; 0 means use min_counted; subwin counted must be >= this */
    uint32_t min_subwin_participated;           /*!< Min number of cells that must participate (after cnt/weight/green filter); 0 = no limit; only use subwin result when participated >= this */
    float subwin_weight[ISP_AWB_SUBWIN_X_NUM][ISP_AWB_SUBWIN_Y_NUM];   /*!< 5×5 2D, direct float; <=0 skips cell; unset→1.0 */

    uint16_t subwin_green_dark;                 /*!< Reject if cell mean green < this (too dark: noise, R/G/B distortion) */
    uint16_t subwin_green_mid;                  /*!< Peak weight at this green (medium: best SNR, most accurate CT) */
    uint16_t subwin_green_bright;               /*!< Reject if cell mean green > this (too bright: clip, color cast) */

    /* Configuration parameters used in model_2 (zone classifier) */

    const esp_ipa_awb_zone_t *zones;            /*!< Zone table (chromaticity bounding boxes); required for model 2 */
    uint32_t zones_count;                       /*!< Number of entries in ::zones */
    const esp_ipa_awb_ct_point_t *ref_points;   /*!< Optional CT reference points for attraction/CT estimate */
    uint32_t ref_points_count;                  /*!< Number of entries in ::ref_points */
    float new_w;                                /*!< Temporal IIR: weight of the new frame (>= 0) */
    float prev_w;                               /*!< Temporal IIR: weight of the previous frame (>= 0); new+prev > 0 to smooth, else pass-through */
    bool  export_ct;                            /*!< If true, publish the estimated CT to KV key "ct" (consumed by ACC for CCM/SAT/LSC) */

    /* Model_2 temporal stabilization (zone classifier) */
    float outlier_rg;                           /*!< Per-cell outlier gate: reject sub-window when |rg_c - prev_rg| > this; <=0 disables */
    float outlier_bg;                           /*!< Per-cell outlier gate: reject sub-window when |bg_c - prev_bg| > this; <=0 disables */
    float zone_hysteresis_ratio;                /*!< Zone-switch hysteresis: new winning zone accepted only when its IIR weight >= prev_zone_iir * this ratio; <=0 disables, 1.0 = equal, >1 = sticky */
    uint32_t zone_switch_count;                 /*!< Zone-switch debounce: candidate zone must repeat this many frames before replacing previous zone; <=1 disables */
    float zone_switch_count_ratio;              /*!< Ref-box count ratio required to leave the current zone. The new box must reach home_count * ratio. <=0 uses 1.5 */
    uint32_t type_counter_max;                  /*!< Type-switch counter ceiling; reaching it clears other type counters and keeps this type at half ceiling */

    /* Configuration parameters used in model_3 (fixed CT) */

    esp_ipa_awb_fixed_cfg_t fixed_ct;           /*!< Preset table + default CT (JSON awb.fixed_ct { ... }) */

    /* Optional model_2 startup seed; automatic AWB continues after initialization. */
    bool startup_zone_enabled;                /*!< False preserves startup without preset gains/CT */
    esp_ipa_awb_zone_type_t startup_zone;       /*!< Neutral zone UHCT..ULCT; first matching ref_point supplies CT and gains */
    uint32_t startup_hold_frames;              /*!< Hold startup WBG for this many AWB-stat calls; 0 disables */
} esp_ipa_awb_config_t;

/**
 * @brief Auto color correct matrix configuration
 */
typedef struct esp_ipa_acc_ccm_config {
    esp_ipa_acc_ccm_model_t model;              /*!< CCM data generation model */

    const char *luma_env;
    float luma_low_threshold;                   /*!< Luma low threshold */
    esp_ipa_ccm_t luma_low_ccm;                 /*!< ISP color correction matrix parameter */

    const esp_ipa_acc_ccm_unit_t *ccm_table;    /*!< Color correction matrix and color temperature mapping table */
    uint32_t ccm_table_size;                    /*!< Color correction matrix and color temperature mapping table size */

    bool gain_lut_enable;                       /*!< Enable gain-based CCM strength LUT */
    const esp_ipa_acc_ccm_gain_lut_t *gain_lut; /*!< Gain and CCM blend strength mapping table */
    uint32_t gain_lut_size;                     /*!< Gain and CCM blend strength mapping table size */

    /* Configuration parameters used in model_1 */

    uint32_t min_ct_step;                       /*!< Minmium color temperature step */
} esp_ipa_acc_ccm_config_t;

/**
 * @brief Auto black level correction algorithm configuration
 */
typedef struct esp_ipa_acc_blc_config {
    esp_ipa_acc_blc_model_t model;              /*!< BLC model type */

    const esp_ipa_acc_blc_param_t *blc_table;   /*!< Black level correction parameter and gain mapping table */
    uint32_t blc_table_size;                    /*!< Black level correction parameter and gain mapping table size */
} esp_ipa_acc_blc_config_t;

/**
 * @brief Auto color correct algorithm configuration
 */
typedef struct esp_ipa_acc_config {
    const esp_ipa_acc_sat_t *sat_table;         /*!< Saturation and color temperature mapping table */
    uint32_t sat_table_size;                    /*!< Saturation and color temperature mapping table size */
    const char *sat_luma_env;                   /*!< Luma variable for sat_luma_table. NULL disables it */
    const esp_ipa_acc_sat_luma_t *sat_luma_table; /*!< Luma and saturation mapping table */
    uint32_t sat_luma_table_size;               /*!< Luma and saturation mapping table size */

    const esp_ipa_acc_ccm_config_t *ccm;        /*!< Auto color correct matrix configuration */

    const esp_ipa_acc_lsc_t *lsc_table;         /* LSC resolution table; each entry maps gain then color temperature to LSC parameters */
    uint32_t lsc_table_size;                    /* LSC resolution table size */
    float lsc_disable_gain;                     /*!< Disable LSC when sensor gain >= this value; <=0 means never disable by gain */

    const esp_ipa_acc_blc_config_t *blc;        /*!< Auto BLC configuration */

    bool enable_log;                            /*!< Enable auto color correct algorithm log */
} esp_ipa_acc_config_t;

/**
 * @brief Auto denoising algorithm configuration
 */
typedef struct esp_ipa_adn_config {
    const esp_ipa_adn_bf_t *bf_table;           /*!< Bayer filter parameter and gain mapping table */
    uint32_t bf_table_size;                     /*!< Bayer filter parameter and gain mapping table size */

    const esp_ipa_adn_dm_t *dm_table;           /*!< Demosaic parameter and gain mapping table */
    uint32_t dm_table_size;                     /*!< Demosaic parameter and gain mapping table size */

    bool enable_log;                            /*!< Enable auto denoising algorithm log */
} esp_ipa_adn_config_t;

/**
 * @brief DPC parameter and gain mapping data
 */
typedef struct esp_ipa_dpc_unit {
    uint32_t gain;                              /*!< Camera sensor gain, unit is 0.001 */
    esp_ipa_dpc_t dpc;                          /*!< ISP DPC dynamic correction parameter */
} esp_ipa_dpc_unit_t;

/**
 * @brief Dead pixel correction algorithm configuration
 */
typedef struct esp_ipa_dpc_config {
    esp_ipa_dpc_model_t model;                  /*!< DPC data model type */

    uint32_t debounce_gain;                     /*!< Model 0 switch debounce threshold, unit is 0.001; 0 disables */

    const esp_ipa_dpc_unit_t *table;            /*!< DPC parameter and gain mapping table */
    uint32_t table_size;                        /*!< DPC parameter and gain mapping table size */

    bool enable_log;                            /*!< Enable DPC algorithm log */
} esp_ipa_dpc_config_t;

/**
 * @brief Auto enhancement algorithm configuration
 */
typedef struct esp_ipa_aen_config {
    const esp_ipa_aen_gamma_config_t *gamma;    /*!< GAMMA configuration */

    const  esp_ipa_aen_sharpen_t *sharpen_table;    /*!< Sharpen parameter and gain mapping table */
    uint16_t sharpen_table_size;                /*!< Sharpen parameter and gain mapping table size */

    const esp_ipa_aen_con_t *con_table;         /*!< Color contrast and gain mapping table */
    uint16_t con_table_size;                    /*!< Color contrast and gain mapping table size */
    bool enable_log;                            /*!< Enable auto enhancement algorithm log */
} esp_ipa_aen_config_t;

/**
 * @brief AGC luma PWL (piecewise linear) table entry: environment luma → target luma shift
 */
typedef struct esp_ipa_agc_luma_pwl {
    float env_luma;                             /*!< Environment luma breakpoint (maps to "env.luma.avg") */
    int8_t luma_shift;                          /*!< Target luma shift applied when env_luma matches */
} esp_ipa_agc_luma_pwl_t;

#define ESP_IPA_AGC_METER_TARGET_OFFSET_MIN       (-254.0f) /*!< Largest negative shift; JSON target plus offset is then clamped to 1..255 */
#define ESP_IPA_AGC_METER_TARGET_OFFSET_MAX       (254.0f)  /*!< Largest positive shift; JSON target plus offset is then clamped to 1..255 */

/**
 * @brief Runtime AE luma weight table.
 *
 * Index matches AE statistics: index = x * ISP_AE_BLOCK_Y_NUM + y.
 */
typedef struct esp_ipa_agc_meter_luma_weight {
    uint8_t weight[ISP_AE_REGIONS];             /*!< Per-block luma weight */
} esp_ipa_agc_meter_luma_weight_t;

/**
 * @brief Auto gain control algorithm configuration
 */
typedef struct esp_ipa_agc_config {
    uint8_t exposure_frame_delay;               /*!< Exposure effective delay frames */
    uint8_t gain_frame_delay;                   /*!< Gain effective delay frames */

    uint16_t exposure_adjust_delay;             /*!< Exposure adjustment delay time in milliseconds */
    float min_gain_step;                        /*!< Minmium gain step */
    float max_gain;                             /*!< Maximum sensor gain applied by AGC, 0 means no extra limit beyond sensor capability */
    float inc_gain_ratio;                       /*!< Luma gain increasing ratio */
    float dec_gain_ratio;                       /*!< Luma gain decreasing ratio */

    esp_ipa_agc_anti_flicker_mode_t anti_flicker_mode;  /*!< Anti-flicker mode */
    uint8_t ac_freq;                            /*!< Alternating current frequency */

    uint8_t luma_low;                           /*!< Low luma */
    uint8_t luma_high;                          /*!< High luma */
    uint8_t luma_target;                        /*!< Target luma */

    uint8_t luma_low_threshold;                 /*!< Low luma threshold */
    uint8_t luma_low_regions;                   /*!< Low luma region numbers */
    uint8_t luma_high_threshold;                /*!< High luma threshold */
    uint8_t luma_high_regions;                  /*!< Low luma region numbers */

    uint8_t luma_weight_table[ISP_AE_REGIONS];  /*!< Luma weight */

    esp_ipa_agc_meter_mode_t meter_mode;        /*!< Metering mode */
    esp_ipa_agc_meter_light_prior_config_t low_light_prior_config;  /*!< Low light prior config */
    esp_ipa_agc_meter_light_prior_config_t high_light_prior_config; /*!< High light prior config */
    esp_ipa_agc_meter_light_threshold_config_t light_threshold_config;  /*!< Light threshold config */

    bool luma_pwl_enable;                        /*!< Enable environment luma adaptive target luma shift via PWL */
    const esp_ipa_agc_luma_pwl_t *luma_pwl;    /*!< PWL table: environment luma → target luma shift */
    uint32_t luma_pwl_size;                     /*!< PWL table size */

    bool gain_only;                             /*!< When true, AGC only adjusts gain and keeps exposure fixed */
    uint32_t fixed_exposure_time;               /*!< Fixed exposure time in microseconds when gain_only is true */

    esp_ipa_agc_slow_shutter_config_t slow_shutter; /*!< Two-state full/low FPS slow shutter */

    bool enable_log;                            /*!< Enable auto gain control algorithm log */
} esp_ipa_agc_config_t;

/**
 * @brief ATC luma lookup table
 */
typedef struct esp_ipa_atc_luma_lut {
    float luma;                                 /*!< ATC speed parameter array */
    int32_t ae_value;                           /*!< ATC speed parameter array number */
} esp_ipa_atc_luma_lut_t;

/**
 * @brief Auto sensor AE target level control algorithm configuration
 */
typedef struct esp_ipa_atc_config {
    esp_ipa_atc_model_t model;                  /*!< ATC data model type */

    uint32_t init_value;                        /*!< Sensor AE target level initialization value */
    uint8_t delay_frames;                       /*!< Sensor AE target level delay frames */

    const char *luma_env;                       /*!< Sensor AE target level luma environment variable name */

    /* Configuration parameters used in model_0 */

    uint32_t min_ae_value_step;                 /*!< ATC AE target level minimum step */
    const esp_ipa_atc_luma_lut_t *luma_lut;     /*!< ATC luma lookup table */
    uint32_t luma_lut_size;                     /*!< ATC luma lookup table size */

    bool enable_log;                            /*!< Enable Auto sensor AE target level control algorithm log */
} esp_ipa_atc_config_t;

/**
 * @brief White light algorithm state, published as int32_t environment variable "wl.state" every frame
 */
typedef enum esp_ipa_wl_state {
    ESP_IPA_WL_STATE_DAY = 0,                   /*!< Day, fill light off */
    ESP_IPA_WL_STATE_NIGHT_ENTER,               /*!< Night, turning on the fill light and measuring K */
    ESP_IPA_WL_STATE_NIGHT,                     /*!< Night, fill light on */
    ESP_IPA_WL_STATE_PROBE,                     /*!< Night, fill light dimmed or off to measure the ambient luma */
} esp_ipa_wl_state_t;

/**
 * @brief White light lamp configuration
 */
typedef struct esp_ipa_wl_light_config {
    uint32_t ct;                                /*!< Fill light color temperature, Kelvin; 0: unknown, AWB is not locked.
                                                     Out of DAY, WL locks AWB to it by ESP_IPA_AWB_S_CT and releases
                                                     it by ESP_IPA_AWB_S_RESET in DAY; only AWB model 2 supports it */
} esp_ipa_wl_light_config_t;

/**
 * @brief White light enter night gate configuration
 */
typedef struct esp_ipa_wl_gate_config {
    bool enable;                                /*!< Require gain and exposure near maximum to enter night */
    float min_gain_of_max;                      /*!< Minimum cur_gain as a fraction of sensor max gain, 0 ~ 1 */
    float min_exposure_of_max;                  /*!< Minimum cur_exposure as a fraction of sensor max exposure, 0 ~ 1 */
} esp_ipa_wl_gate_config_t;

/**
 * @brief White light algorithm configuration
 */
typedef struct esp_ipa_wl_config {
    bool enable;                                /*!< Enable white light algorithm, only takes effect at init; false: the
                                                     module does nothing and the fill light stays off */
    float enter_luma;                          /*!< Enter night when luma is below this value */
    float exit_luma;                            /*!< Exit night: start probe when ambient luma is above this value */
    float verify_ratio;                         /*!< Leave night when luma with light off is above enter_luma * verify_ratio */
    float k_tolerance;                          /*!< Allowed measurement error of K as a fraction of K, 0 ~ 1; the threshold is max(enter_luma, k_tolerance * K) */
    uint16_t enter_frames;                      /*!< Consecutive frames required to enter night */
    uint16_t exit_frames;                       /*!< Consecutive frames required to start probe */
    uint16_t settle_frames;                     /*!< Frames with unchanged gain and exposure regarded as AE stable */
    uint16_t settle_max_frames;                 /*!< Maximum frames to wait for AE stable, and then for E stable */
    float settle_tolerance;                     /*!< E regarded as stable when it stays within max(enter_luma, settle_tolerance * E) for settle_frames, 0 ~ 1 */
    uint32_t probe_period_s;                    /*!< Probe in night when K was measured this long ago, recovers from an overestimated K; 0: disable */
    esp_ipa_wl_light_config_t light;            /*!< Fill light configuration */
    esp_ipa_wl_gate_config_t gate;              /*!< Enter night gate configuration */

    bool enable_log;                            /*!< Enable white light algorithm log */
} esp_ipa_wl_config_t;

/**
 * @brief IPA extended configuration
 */
typedef struct esp_ipa_ext_config {
    uint32_t hue;                               /*!< Color hue */
    uint32_t brightness;                        /*!< Color brightness */

    esp_ipa_region_t stats_region;              /*!< ISP statistics region */
} esp_ipa_ext_config_t;

/**
 * @brief AF(auto focus) algorithm configuration.
 */
typedef struct esp_ipa_af_config {
    esp_ipa_af_model_t model;                   /*!< AF data model type */

    isp_window_t windows[ISP_AF_WINDOW_NUM];    /*!< The sampling windows coordinate configuration of AF */

    uint8_t weight_table[ISP_AF_WINDOW_NUM];    /*!< The weight table of AF windows */

    uint32_t edge_thresh;                       /*!< AF edge threshold, definition higher than this value will be counted as a valid pixel for calculating AF result */

    uint32_t max_pos;                           /*!< Maximum focus position */
    uint32_t min_pos;                           /*!< Minimum focus position */

    uint8_t l1_scan_points_num;                 /*!< Number of 1st level scanning points */
    uint8_t l2_scan_points_num;                 /*!< Number of 2nd level scanning points */

    /* Model 0 parameters */

    float definition_high_threshold_ratio;      /*!< High definition threshold ratio, when the current definition increase rate is higher than this value, the autofocus will restart */
    float definition_low_threshold_ratio;       /*!< Low definition threshold ratio, when the current definition decrease rate is higher than this value, the autofocus will restart */
    float luminance_high_threshold_ratio;       /*!< High luminance threshold ratio, when the current luminance increase rate is higher than this value, the autofocus will restart */
    float luminance_low_threshold_ratio;        /*!< Low luminance threshold ratio, when the current luminance decrease rate is higher than this value, the autofocus will restart */
    uint32_t max_change_time;                   /*!< Maximum definition change time in microseconds, when the definition change time is longer than this value, the autofocus will restart */

    bool enable_log;                            /*!< Enable AF algorithm log */
} esp_ipa_af_config_t;

/**
 * @brief Runtime AF sampling windows.
 */
typedef struct esp_ipa_af_windows {
    isp_window_t windows[ISP_AF_WINDOW_NUM];    /*!< Current AF windows */
} esp_ipa_af_windows_t;

/**
 * @brief Runtime AF window weights.
 *
 * Index matches AF statistics. Scoring uses definition * weight[i]
 * and luminance * weight[i]. JSON weight_table is the reset value.
 */
typedef struct esp_ipa_af_window_weight {
    uint8_t weight[ISP_AF_WINDOW_NUM];          /*!< Per-window AF weight */
} esp_ipa_af_window_weight_t;

/**
 * @brief Night LSC table.
 *
 * Day keeps `acc.lsc`. This table replaces it while `ir_enable` is set.
 * `disable_gain` <= 0 does not turn LSC off by gain. `disable_gain` is applied
 * first. The four gain arrays are used only while LSC stays on.
 * Each `isp_lsc_gain_t.val` is 8.8 fixed point: 256 is gain 1.0.
 * JSON `scale` is applied when the table is generated: `1 + (gain - 1) * scale`.
 * Omitting `scale` keeps the table. `scale` 0 stores a flat 1.0 table.
 * `width` and `height` are the picture size this table was calibrated for.
 * The array length must be the LSC grid for that size. Another picture size
 * does not publish this table.
 */
typedef struct esp_ipa_ir_lsc {
    float disable_gain;                         /*!< Turn LSC off when sensor gain is at least this value */
    uint32_t width;                             /*!< Calibrated picture width */
    uint32_t height;                            /*!< Calibrated picture height */
    const isp_lsc_gain_t *gain_r;               /*!< Night LSC gain array for R */
    const isp_lsc_gain_t *gain_gr;              /*!< Night LSC gain array for GR */
    const isp_lsc_gain_t *gain_gb;              /*!< Night LSC gain array for GB */
    const isp_lsc_gain_t *gain_b;               /*!< Night LSC gain array for B */
    uint32_t lsc_gain_array_size;               /*!< Entries in each night gain array */
} esp_ipa_ir_lsc_t;

/**
 * @brief IR LED brightness control.
 *
 * NULL in `esp_ipa_ir_model0_config_t`, or `enable` false, leaves the LED at
 * the sensor maximum and does not adjust brightness. `start` 0
 * also publishes the sensor maximum.
 *
 * `luma_env` is read while adjusting the IR LED. An omitted JSON key is
 * `env.luma.org_avg`. The variable must be real-time data from the current
 * frame. Do not point it at an algorithm output that has phase delay.
 * IAN publishes `env.luma.org_avg` from this frame's AE statistics, gain and
 * exposure. `env.luma.avg` is that value after the `speed_param` FIR, so it
 * lags the current frame.
 */
typedef struct esp_ipa_ir_brightness_adjust {
    bool enable;                                /*!< Apply this brightness configuration. Omitted JSON key is false */
    uint32_t start;                             /*!< IR LED brightness written when night starts. Omitted JSON key is 50 */
    uint32_t factor_threshold;                  /*!< Used only while brightness control is enabled. Apply night_ir_factor when current IR LED brightness is greater, and skip it otherwise. Omitted or disabled control always applies the factor. Omitted JSON key is 40 */
    float ratio_step_min;                       /*!< Minimum |brightness ratio - 1| that changes the IR LED. Omitted JSON key is 0.1 */
    uint32_t min_limited;                       /*!< Lowest IR LED brightness this product publishes. Hardware min above this disables adjustment. 0 disables adjustment. Omitted JSON key is 5 */
    uint32_t step_min_count;                    /*!< Minimum (max - min) / step before brightness adjustment is allowed. Omitted JSON key is 5 */
    const char *luma_env;                       /*!< Real-time environment luma. Omitted JSON key is env.luma.org_avg. Do not use a phase-delayed output such as env.luma.avg. Missing variable means this frame has no luma */
} esp_ipa_ir_brightness_adjust_t;

/**
 * @brief IR model 0 configuration.
 *
 * Day compares environment luma with day_luma_threshold.
 * Night multiplies luma by night_ir_factor when brightness control is omitted
 * or disabled. When it is enabled, the factor is applied only while the IR LED
 * brightness is greater than factor_threshold. The result is compared with
 * night_luma_threshold.
 */
typedef struct esp_ipa_ir_model0_config {
    const char *luma_env;                       /*!< Environment luma variable. Missing variable means this frame has no luma */

    float day_luma_threshold;                   /*!< Day environment luma threshold; bright when luma is greater */
    uint32_t day_switch_night_time_us;          /*!< Wait after night color, saturation and IR-CUT are published, before night-leave timing starts, microseconds */
    uint32_t day_keep_time_us;                  /*!< Dark must hold this long before leaving day, microseconds */

    float night_ir_factor;                      /*!< Multiply environment luma at night. Applied when brightness control is omitted or disabled. When enabled, applied only while IR LED brightness is greater than factor_threshold */
    float night_luma_threshold;                 /*!< Night environment luma threshold; bright when luma is greater */
    uint32_t night_switch_day_time_us;          /*!< Transition time from night to day, microseconds */
    uint32_t night_keep_time_us;                /*!< Bright must hold this long before leaving night, microseconds */

    esp_ipa_awb_range_t night_awb;              /*!< AWB statistics window written when the switch to night starts */
    esp_ipa_ccm_t night_ccm;                    /*!< CCM written when the switch to night starts */
    float night_red_gain;                       /*!< Red gain written when the switch to night starts */
    float night_blue_gain;                      /*!< Blue gain written when the switch to night starts */

    const esp_ipa_ir_brightness_adjust_t *ba;   /*!< IR LED brightness. NULL disables brightness control */

    const esp_ipa_denoising_bf_t *night_bf;     /*!< Night Bayer filter. NULL keeps ADN */
    const esp_ipa_demosaic_t *night_demosaic;   /*!< Night demosaic. NULL keeps ADN */
    const esp_ipa_sharpen_t *night_sharpen;     /*!< Night sharpen. NULL keeps AEN */
    const esp_ipa_gamma_t *night_gamma;         /*!< Night gamma. NULL keeps AEN */
    const uint32_t *night_contrast;             /*!< Night contrast, 128 is 1.0. NULL keeps AEN */
    const esp_ipa_ir_lsc_t *night_lsc;          /*!< Night LSC table. NULL keeps ACC LSC */

    bool enable_log;                            /*!< Enable IR algorithm log */
} esp_ipa_ir_model0_config_t;

/**
 * @brief IR algorithm configuration.
 */
typedef struct esp_ipa_ir_config {
    esp_ipa_ir_model_t model;                   /*!< IR data model type */

    esp_ipa_ir_model0_config_t *model0_param;      /*!< Parameters used by model 0 */
} esp_ipa_ir_config_t;

/**
 * @brief IPA initialize configuration
 */
typedef struct esp_ipa_config {
    const char **names;                         /*!< Image process algorithm name array */
    uint8_t nums;                               /*!< Image process algorithm name array */

    bool enable_log;                            /*!< Enable Image process algorithm core function log */

    uint32_t version;                           /*!< Image process algorithm configuration parameters version */
    const char *description;                    /*!< Configuration identifier from JSON description; required and unique per sensor when that sensor has multiple JSON files */
    const esp_ipa_ian_config_t *ian;            /*!< Image analyze configuration */
    const esp_ipa_agc_config_t *agc;            /*!< Auto gain control algorithm configuration */
    const esp_ipa_awb_config_t *awb;            /*!< Auto white balance algorithm configuration */
    const esp_ipa_acc_config_t *acc;            /*!< Auto color correct algorithm configuration */
    const esp_ipa_adn_config_t *adn;            /*!< Auto denoising algorithm configuration */
    const esp_ipa_aen_config_t *aen;            /*!< Auto enhancement algorithm configuration */
    const esp_ipa_af_config_t  *af;             /*!< Auto focus algorithm configuration */
    const esp_ipa_atc_config_t *atc;            /*!< Auto sensor AE target level control algorithm configuration */
    const esp_ipa_dpc_config_t *dpc;            /*!< Dead pixel correction algorithm configuration */
    const esp_ipa_ir_config_t  *ir;             /*!< IR algorithm configuration */
    const esp_ipa_wl_config_t  *wl;             /*!< White light algorithm configuration */

    const esp_ipa_ext_config_t *ext;            /*!< Image extended configuration */
} esp_ipa_config_t;

struct esp_ipa_state;

/**
 * @brief Image process algorithm operations
 */
typedef struct esp_ipa_ops {
    uint8_t type;                               /*!< IPA type: 0: no type,
                                                               1: AGC,
                                                               2: AF,
                                                               3: AWB,
                                                               4: ACC,
                                                               5: IAN,
                                                               6: WL,
                                                               7: ADN,
                                                               8: AEN,
                                                               others: reserved */

    /**
     * @brief Initialize IPA, this function generally contains the following steps:
     *
     *        1. load and initialize IPA parameter
     *        2. initialize IPA state and global variables
     *        3. generate metadata based on IPA and sensor, the metadata will be
     *           written into ISP or sensor
     */
    esp_err_t (*init)(struct esp_ipa *ipa, const esp_ipa_sensor_t *sensor, esp_ipa_metadata_t *metadata);

    /**
     * @brief Run IPA calculation once.
     *
     *        `stats` comes from esp_video (latest ISP statistics). This function fills
     *        `metadata`; esp_video applies that metadata to the ISP and the sensor.
     *        IPA does not program ISP or sensor registers itself.
     *
     *        If the IPA only initializes and needs no per-frame calculation, `process`
     *        may be NULL.
     */
    void (*process)(struct esp_ipa *ipa, const esp_ipa_stats_t *stats, const esp_ipa_sensor_t *sensor, esp_ipa_metadata_t *metadata);

    /**
     * @brief Set IPA command
     *
     * @param ipa IPA pointer
     * @param cmd Command ID includingt the data buffer size
     * @param data Command data
     *
     * @return ESP_OK on success, otherwise an error code
     */
    esp_err_t (*ioctl)(struct esp_ipa *ipa, uint32_t cmd, void *data);

    /**
     * @brief Request IPA command, this is used to communicate with IPA algorithm modules.
     *
     * @param ipa IPA pointer
     * @param sensor Sensor pointer
     * @param metadata Metadata pointer
     * @param req Request ID
     * @param data Request data
     *
     * @return ESP_OK on success, otherwise an error code
     */
    esp_err_t (*request)(struct esp_ipa *ipa, const esp_ipa_sensor_t *sensor, esp_ipa_metadata_t *metadata, uint32_t req, void *data);

    /**
     * @brief Write this module's computed state into @p state.
     *
     * NULL when the module has nothing to persist.
     */
    void (*state_get)(struct esp_ipa *ipa, struct esp_ipa_state *state);

    /**
     * @brief Check this module's slice of @p state.
     *
     * NULL when the module has nothing to persist. The pipeline calls this on
     * every such module before any state_set.
     */
    esp_err_t (*state_check)(struct esp_ipa *ipa, const struct esp_ipa_state *state,
                             const esp_ipa_sensor_t *sensor);

    /**
     * @brief Restore this module from @p state.
     *
     * Copy the state into the module and write this module's ISP parameters
     * into @p metadata. Statistics are not used. state_check has already
     * accepted @p state.
     */
    void (*state_set)(struct esp_ipa *ipa, const struct esp_ipa_state *state,
                      const esp_ipa_sensor_t *sensor, esp_ipa_metadata_t *metadata);

    /**
     * @brief Free all resources allocated by IPA.
     *
     * Called for both detect-only objects (e.g. a later detect failed before
     * `ipa->pipeline` is bound) and after init. Free only resources that were
     * actually allocated by detect or by init.
     *
     * Detect-only cleanup: `ipa->pipeline` is NULL. Do not access the pipeline
     * directly or indirectly here — including `esp_ipa_has_var` /
     * `esp_ipa_get_*` / `esp_ipa_set_*`, which require a bound pipeline
     * (`esp_ipa_get_*` / `esp_ipa_set_*` dereference `ipa->pipeline->map`
     * unconditionally).
     */

    void (*destroy)(struct esp_ipa *ipa);
} esp_ipa_ops_t;

/**
 * @brief Image process algorithm object
 */
typedef struct esp_ipa {
    const char *name;                       /*!< IPA name */
    const esp_ipa_ops_t *ops;               /*!< IPA operations */
    struct esp_ipa_pipeline *pipeline;      /*!< Owning pipeline; NULL until create binds it (after all detects succeed) */
    void *priv;                             /*!< IPA private data */
} esp_ipa_t;

/**
 * @brief IPA global variable maps.
 *
 * int32/float/ptr values are stored in independent typed maps and are not mixed.
 */
typedef struct esp_ipa_map {
    void *int32_map;                        /*!< IPA global int32_t map object pointer */
    void *float_map;                        /*!< IPA global float map object pointer */
    void *ptr_map;                          /*!< IPA global void * map object pointer */
} esp_ipa_map_t;

/**
 * @brief Image process algorithm pipeline object
 */
typedef struct esp_ipa_pipeline {
    pthread_mutex_t mutex;                  /*!< IPA pipeline mutex */
    const esp_ipa_config_t *config;         /*!< IPA numbers */
    esp_ipa_t **ipa_array;                  /*!< IPA array */
    esp_ipa_map_t map;                      /*!< IPA global variable maps */
    bool inited;                            /*!< True after a successful init */
} esp_ipa_pipeline_t;

#ifdef __cplusplus
}
#endif
