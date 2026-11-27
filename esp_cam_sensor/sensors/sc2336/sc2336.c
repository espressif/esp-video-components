/*
 * SPDX-FileCopyrightText: 2024-2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <string.h>
#include <stdbool.h>
#include <inttypes.h>
#include <sys/param.h>
#include <pthread.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include "driver/gpio.h"
#include "esp_err.h"
#include "esp_log.h"

#include "esp_cam_sensor.h"
#include "esp_cam_sensor_detect.h"
#include "sc2336_settings.h"
#include "sc2336.h"

/*
 * SC2336 camera sensor gain control.
 * Note1: The analog gain only has coarse gain, and no fine gain, so in the adjustment of analog gain.
 * Digital gain needs to replace analog fine gain for smooth transition, so as to avoid AGC oscillation.
 * Note2: the analog gain of sc2336 will be affected by temperature, it is recommended to increase Dgain first and then Again.
 */
typedef struct {
    uint8_t dgain_fine; // digital gain fine
    uint8_t dgain_coarse; // digital gain coarse
    uint8_t analog_gain;
} sc2336_gain_t;

typedef struct {
    uint32_t exposure_val;
    uint32_t exposure_max;
    uint32_t gain_index; // current gain index
    uint32_t frame_time_us; /*!< Sensor frame period from measured or worst-case VTS */
    uint16_t cur_vts;    // current vts
    uint16_t cur_fps;    // current fps
    pthread_mutex_t exposure_mutex; // Protects exposure_max & exposure register access with VTS update

    uint32_t vflip_en : 1;
    uint32_t hmirror_en : 1;
    uint32_t vts_known : 1; /*!< 1: cur_vts/frame_time_us from HW or commit; 0: worst-case VTS_MAX period */
    uint32_t exposure_val_known : 1; /*!< 1: exposure_val matches HW; 0: stale after failed readback */
} sc2336_para_t;

struct sc2336_cam {
    sc2336_para_t sc2336_para;
};

#define SC2336_IO_MUX_LOCK(mux)
#define SC2336_IO_MUX_UNLOCK(mux)
#define SC2336_ENABLE_OUT_XCLK(pin,clk)
#define SC2336_DISABLE_OUT_XCLK(pin)

#define EXPOSURE_V4L2_UNIT_US                   100
#define EXPOSURE_V4L2_TO_SC2336(v, sf)          \
    ((uint32_t)(((double)v) * (sf)->fps * (sf)->isp_info->isp_v1_info.vts / (1000000 / EXPOSURE_V4L2_UNIT_US) + 0.5))
#define EXPOSURE_SC2336_TO_V4L2(v, sf)          \
    ((int32_t)(((double)v) * 1000000 / (sf)->fps / (sf)->isp_info->isp_v1_info.vts / EXPOSURE_V4L2_UNIT_US + 0.5))

#define SC2336_VTS_MAX          0x7fff // Max exposure is VTS-6
#define SC2336_EXP_MAX_OFFSET   0x06

#define SC2336_FETCH_EXP_H(val)     (((val) >> 12) & 0xF)
#define SC2336_FETCH_EXP_M(val)     (((val) >> 4) & 0xFF)
#define SC2336_FETCH_EXP_L(val)     (((val) & 0xF) << 4)

#define SC2336_FETCH_DGAIN_COARSE(val)  (((val) >> 8) & 0x03)
#define SC2336_FETCH_DGAIN_FINE(val)    ((val) & 0xFF)

#define SC2336_GROUP_HOLD_START        0x00
#define SC2336_GROUP_HOLD_END          0x30
#define SC2336_GROUP_HOLD_DELAY_FRAMES 0x01

#ifndef portTICK_RATE_MS
#define portTICK_RATE_MS portTICK_PERIOD_MS
#endif
#define delay_ms(ms)  vTaskDelay((ms > portTICK_PERIOD_MS ? ms/ portTICK_PERIOD_MS : 1))
#define SC2336_SUPPORT_NUM CONFIG_CAMERA_SC2336_MAX_SUPPORT

static const uint32_t s_limited_gain = CONFIG_CAMERA_SC2336_ABSOLUTE_GAIN_LIMIT;
static size_t s_limited_gain_index;
static const uint8_t s_sc2336_exp_min = 0x01;
static const uint8_t s_sc2336_fps_min = 0x01;
static const char *TAG = "sc2336";

#if CONFIG_CAMERA_SC2336_ANA_GAIN_PRIORITY
// total gain = analog_gain x digital_gain x 1000(To avoid decimal points, the final abs_gain is multiplied by 1000.)
static const uint32_t sc2336_total_gain_val_map[] = {
    1000,
    1031,
    1063,
    1094,
    1125,
    1156,
    1188,
    1219,
    1250,
    1281,
    1313,
    1344,
    1375,
    1406,
    1438,
    1469,
    1500,
    1531,
    1563,
    1594,
    1625,
    1656,
    1688,
    1719,
    1750,
    1781,
    1813,
    1844,
    1875,
    1906,
    1938,
    1969,
    // 2X
    2000,
    2062,
    2126,
    2188,
    2250,
    2312,
    2376,
    2438,
    2500,
    2562,
    2626,
    2688,
    2750,
    2812,
    2876,
    2938,
    3000,
    3062,
    3126,
    3188,
    3250,
    3312,
    3376,
    3438,
    3500,
    3562,
    3626,
    3688,
    3750,
    3812,
    3876,
    3938,
    // 4X
    4000,
    4124,
    4252,
    4376,
    4500,
    4624,
    4752,
    4876,
    5000,
    5124,
    5252,
    5376,
    5500,
    5624,
    5752,
    5876,
    6000,
    6124,
    6252,
    6376,
    6500,
    6624,
    6752,
    6876,
    7000,
    7124,
    7252,
    7376,
    7500,
    7624,
    7752,
    7876,
    // 8X
    8000,
    8248,
    8504,
    8752,
    9000,
    9248,
    9504,
    9752,
    10000,
    10248,
    10504,
    10752,
    11000,
    11248,
    11504,
    11752,
    12000,
    12248,
    12504,
    12752,
    13000,
    13248,
    13504,
    13752,
    14000,
    14248,
    14504,
    14752,
    15000,
    15248,
    15504,
    15752,
    // 16X
    16000,
    16496,
    17008,
    17504,
    18000,
    18496,
    19008,
    19504,
    20000,
    20496,
    21008,
    21504,
    22000,
    22496,
    23008,
    23504,
    24000,
    24496,
    25008,
    25504,
    26000,
    26496,
    27008,
    27504,
    28000,
    28496,
    29008,
    29504,
    30000,
    30496,
    31008,
    31504,
    // 32X
    32000,
    32992,
    34016,
    35008,
    36000,
    36992,
    38016,
    39008,
    40000,
    40992,
    42016,
    43008,
    44000,
    44992,
    46016,
    47008,
    48000,
    48992,
    50016,
    51008,
    52000,
    52992,
    54016,
    55008,
    56000,
    56992,
    58016,
    59008,
    60000,
    60992,
    62016,
    63008,
};

// SC2336 Gain map format: [DIG_FINE, DIG_COARSE, ANG]
static const sc2336_gain_t sc2336_gain_map[] = {
    {0x80, 0x00, 0x00},
    {0x84, 0x00, 0x00},
    {0x88, 0x00, 0x00},
    {0x8c, 0x00, 0x00},
    {0x90, 0x00, 0x00},
    {0x94, 0x00, 0x00},
    {0x98, 0x00, 0x00},
    {0x9c, 0x00, 0x00},
    {0xa0, 0x00, 0x00},
    {0xa4, 0x00, 0x00},
    {0xa8, 0x00, 0x00},
    {0xac, 0x00, 0x00},
    {0xb0, 0x00, 0x00},
    {0xb4, 0x00, 0x00},
    {0xb8, 0x00, 0x00},
    {0xbc, 0x00, 0x00},
    {0xc0, 0x00, 0x00},
    {0xc4, 0x00, 0x00},
    {0xc8, 0x00, 0x00},
    {0xcc, 0x00, 0x00},
    {0xd0, 0x00, 0x00},
    {0xd4, 0x00, 0x00},
    {0xd8, 0x00, 0x00},
    {0xdc, 0x00, 0x00},
    {0xe0, 0x00, 0x00},
    {0xe4, 0x00, 0x00},
    {0xe8, 0x00, 0x00},
    {0xec, 0x00, 0x00},
    {0xf0, 0x00, 0x00},
    {0xf4, 0x00, 0x00},
    {0xf8, 0x00, 0x00},
    {0xfc, 0x00, 0x00},
    // 2X
    {0x80, 0x00, 0x08},
    {0x84, 0x00, 0x08},
    {0x88, 0x00, 0x08},
    {0x8c, 0x00, 0x08},
    {0x90, 0x00, 0x08},
    {0x94, 0x00, 0x08},
    {0x98, 0x00, 0x08},
    {0x9c, 0x00, 0x08},
    {0xa0, 0x00, 0x08},
    {0xa4, 0x00, 0x08},
    {0xa8, 0x00, 0x08},
    {0xac, 0x00, 0x08},
    {0xb0, 0x00, 0x08},
    {0xb4, 0x00, 0x08},
    {0xb8, 0x00, 0x08},
    {0xbc, 0x00, 0x08},
    {0xc0, 0x00, 0x08},
    {0xc4, 0x00, 0x08},
    {0xc8, 0x00, 0x08},
    {0xcc, 0x00, 0x08},
    {0xd0, 0x00, 0x08},
    {0xd4, 0x00, 0x08},
    {0xd8, 0x00, 0x08},
    {0xdc, 0x00, 0x08},
    {0xe0, 0x00, 0x08},
    {0xe4, 0x00, 0x08},
    {0xe8, 0x00, 0x08},
    {0xec, 0x00, 0x08},
    {0xf0, 0x00, 0x08},
    {0xf4, 0x00, 0x08},
    {0xf8, 0x00, 0x08},
    {0xfc, 0x00, 0x08},
    // 4X
    {0x80, 0x00, 0x09},
    {0x84, 0x00, 0x09},
    {0x88, 0x00, 0x09},
    {0x8c, 0x00, 0x09},
    {0x90, 0x00, 0x09},
    {0x94, 0x00, 0x09},
    {0x98, 0x00, 0x09},
    {0x9c, 0x00, 0x09},
    {0xa0, 0x00, 0x09},
    {0xa4, 0x00, 0x09},
    {0xa8, 0x00, 0x09},
    {0xac, 0x00, 0x09},
    {0xb0, 0x00, 0x09},
    {0xb4, 0x00, 0x09},
    {0xb8, 0x00, 0x09},
    {0xbc, 0x00, 0x09},
    {0xc0, 0x00, 0x09},
    {0xc4, 0x00, 0x09},
    {0xc8, 0x00, 0x09},
    {0xcc, 0x00, 0x09},
    {0xd0, 0x00, 0x09},
    {0xd4, 0x00, 0x09},
    {0xd8, 0x00, 0x09},
    {0xdc, 0x00, 0x09},
    {0xe0, 0x00, 0x09},
    {0xe4, 0x00, 0x09},
    {0xe8, 0x00, 0x09},
    {0xec, 0x00, 0x09},
    {0xf0, 0x00, 0x09},
    {0xf4, 0x00, 0x09},
    {0xf8, 0x00, 0x09},
    {0xfc, 0x00, 0x09},
    // 8X
    {0x80, 0x00, 0x0b},
    {0x84, 0x00, 0x0b},
    {0x88, 0x00, 0x0b},
    {0x8c, 0x00, 0x0b},
    {0x90, 0x00, 0x0b},
    {0x94, 0x00, 0x0b},
    {0x98, 0x00, 0x0b},
    {0x9c, 0x00, 0x0b},
    {0xa0, 0x00, 0x0b},
    {0xa4, 0x00, 0x0b},
    {0xa8, 0x00, 0x0b},
    {0xac, 0x00, 0x0b},
    {0xb0, 0x00, 0x0b},
    {0xb4, 0x00, 0x0b},
    {0xb8, 0x00, 0x0b},
    {0xbc, 0x00, 0x0b},
    {0xc0, 0x00, 0x0b},
    {0xc4, 0x00, 0x0b},
    {0xc8, 0x00, 0x0b},
    {0xcc, 0x00, 0x0b},
    {0xd0, 0x00, 0x0b},
    {0xd4, 0x00, 0x0b},
    {0xd8, 0x00, 0x0b},
    {0xdc, 0x00, 0x0b},
    {0xe0, 0x00, 0x0b},
    {0xe4, 0x00, 0x0b},
    {0xe8, 0x00, 0x0b},
    {0xec, 0x00, 0x0b},
    {0xf0, 0x00, 0x0b},
    {0xf4, 0x00, 0x0b},
    {0xf8, 0x00, 0x0b},
    {0xfc, 0x00, 0x0b},
    // 16X
    {0x80, 0x00, 0x0f},
    {0x84, 0x00, 0x0f},
    {0x88, 0x00, 0x0f},
    {0x8c, 0x00, 0x0f},
    {0x90, 0x00, 0x0f},
    {0x94, 0x00, 0x0f},
    {0x98, 0x00, 0x0f},
    {0x9c, 0x00, 0x0f},
    {0xa0, 0x00, 0x0f},
    {0xa4, 0x00, 0x0f},
    {0xa8, 0x00, 0x0f},
    {0xac, 0x00, 0x0f},
    {0xb0, 0x00, 0x0f},
    {0xb4, 0x00, 0x0f},
    {0xb8, 0x00, 0x0f},
    {0xbc, 0x00, 0x0f},
    {0xc0, 0x00, 0x0f},
    {0xc4, 0x00, 0x0f},
    {0xc8, 0x00, 0x0f},
    {0xcc, 0x00, 0x0f},
    {0xd0, 0x00, 0x0f},
    {0xd4, 0x00, 0x0f},
    {0xd8, 0x00, 0x0f},
    {0xdc, 0x00, 0x0f},
    {0xe0, 0x00, 0x0f},
    {0xe4, 0x00, 0x0f},
    {0xe8, 0x00, 0x0f},
    {0xec, 0x00, 0x0f},
    {0xf0, 0x00, 0x0f},
    {0xf4, 0x00, 0x0f},
    {0xf8, 0x00, 0x0f},
    {0xfc, 0x00, 0x0f},
    //32x
    {0x80, 0x00, 0x1f},
    {0x84, 0x00, 0x1f},
    {0x88, 0x00, 0x1f},
    {0x8c, 0x00, 0x1f},
    {0x90, 0x00, 0x1f},
    {0x94, 0x00, 0x1f},
    {0x98, 0x00, 0x1f},
    {0x9c, 0x00, 0x1f},
    {0xa0, 0x00, 0x1f},
    {0xa4, 0x00, 0x1f},
    {0xa8, 0x00, 0x1f},
    {0xac, 0x00, 0x1f},
    {0xb0, 0x00, 0x1f},
    {0xb4, 0x00, 0x1f},
    {0xb8, 0x00, 0x1f},
    {0xbc, 0x00, 0x1f},
    {0xc0, 0x00, 0x1f},
    {0xc4, 0x00, 0x1f},
    {0xc8, 0x00, 0x1f},
    {0xcc, 0x00, 0x1f},
    {0xd0, 0x00, 0x1f},
    {0xd4, 0x00, 0x1f},
    {0xd8, 0x00, 0x1f},
    {0xdc, 0x00, 0x1f},
    {0xe0, 0x00, 0x1f},
    {0xe4, 0x00, 0x1f},
    {0xe8, 0x00, 0x1f},
    {0xec, 0x00, 0x1f},
    {0xf0, 0x00, 0x1f},
    {0xf4, 0x00, 0x1f},
    {0xf8, 0x00, 0x1f},
    {0xfc, 0x00, 0x1f},
};
#elif CONFIG_CAMERA_SC2336_DIG_GAIN_PRIORITY
// total gain = analog_gain x digital_gain x 1000(To avoid decimal points, the final total_gain is multiplied by 1000.)
static const uint32_t sc2336_total_gain_val_map[] = {
    1000,
    1031,
    1063,
    1094,
    1125,
    1156,
    1188,
    1219,
    1250,
    1281,
    1313,
    1344,
    1375,
    1406,
    1438,
    1469,
    1500,
    1531,
    1563,
    1594,
    1625,
    1656,
    1688,
    1719,
    1750,
    1781,
    1813,
    1844,
    1875,
    1906,
    1938,
    1969,
    // 2X
    2000,
    2063,
    2125,
    2188,
    2250,
    2313,
    2375,
    2438,
    2500,
    2563,
    2625,
    2688,
    2750,
    2813,
    2875,
    2938,
    3000,
    3063,
    3125,
    3188,
    3250,
    3313,
    3375,
    3438,
    3500,
    3563,
    3625,
    3688,
    3750,
    3813,
    3875,
    3938,
    // 4X
    4000,
    4126,
    4250,
    4376,
    4500,
    4626,
    4750,
    4876,
    5000,
    5126,
    5250,
    5376,
    5500,
    5626,
    5750,
    5876,
    6000,
    6126,
    6250,
    6376,
    6500,
    6626,
    6750,
    6876,
    7000,
    7126,
    7250,
    7376,
    7500,
    7626,
    7750,
    7876,
    // 8X
    8000,
    8252,
    8500,
    8752,
    9000,
    9252,
    9500,
    9752,
    10000,
    10252,
    10500,
    10752,
    11000,
    11252,
    11500,
    11752,
    12000,
    12252,
    12500,
    12752,
    13000,
    13252,
    13500,
    13752,
    14000,
    14252,
    14500,
    14752,
    15000,
    15252,
    15500,
    15752,
    // 16X
    16000,
    16504,
    17000,
    17504,
    18000,
    18504,
    19000,
    19504,
    20000,
    20504,
    21000,
    21504,
    22000,
    22504,
    23000,
    23504,
    24000,
    24504,
    25000,
    25504,
    26000,
    26504,
    27000,
    27504,
    28000,
    28504,
    29000,
    29504,
    30000,
    30504,
    31000,
    31504,
    // 32X
    32000,
    33008,
    34000,
    35008,
    36000,
    37008,
    38000,
    39008,
    40000,
    41008,
    42000,
    43008,
    44000,
    45008,
    46000,
    47008,
    48000,
    49008,
    50000,
    51008,
    52000,
    53008,
    54000,
    55008,
    56000,
    57008,
    58000,
    59008,
    60000,
    61008,
    62000,
    63008,
    // 64X
    64000,
    66016,
    68000,
    70016,
    72000,
    74016,
    76000,
    78016,
    80000,
    82016,
    84000,
    86016,
    88000,
    90016,
    92000,
    94016,
    96000,
    98016,
    100000,
    102016,
    104000,
    106016,
    108000,
    110016,
    112000,
    114016,
    116000,
    118016,
    120000,
    122016,
    124000,
    126016,
};

// SC2336 Gain map format: [DIG_FINE, DIG_COARSE, ANG]
static const sc2336_gain_t sc2336_gain_map[] = {
    {0x80, 0x00, 0x00},
    {0x84, 0x00, 0x00},
    {0x88, 0x00, 0x00},
    {0x8c, 0x00, 0x00},
    {0x90, 0x00, 0x00},
    {0x94, 0x00, 0x00},
    {0x98, 0x00, 0x00},
    {0x9c, 0x00, 0x00},
    {0xa0, 0x00, 0x00},
    {0xa4, 0x00, 0x00},
    {0xa8, 0x00, 0x00},
    {0xac, 0x00, 0x00},
    {0xb0, 0x00, 0x00},
    {0xb4, 0x00, 0x00},
    {0xb8, 0x00, 0x00},
    {0xbc, 0x00, 0x00},
    {0xc0, 0x00, 0x00},
    {0xc4, 0x00, 0x00},
    {0xc8, 0x00, 0x00},
    {0xcc, 0x00, 0x00},
    {0xd0, 0x00, 0x00},
    {0xd4, 0x00, 0x00},
    {0xd8, 0x00, 0x00},
    {0xdc, 0x00, 0x00},
    {0xe0, 0x00, 0x00},
    {0xe4, 0x00, 0x00},
    {0xe8, 0x00, 0x00},
    {0xec, 0x00, 0x00},
    {0xf0, 0x00, 0x00},
    {0xf4, 0x00, 0x00},
    {0xf8, 0x00, 0x00},
    {0xfc, 0x00, 0x00},
    // 2X
    {0x80, 0x01, 0x00},
    {0x84, 0x01, 0x00},
    {0x88, 0x01, 0x00},
    {0x8c, 0x01, 0x00},
    {0x90, 0x01, 0x00},
    {0x94, 0x01, 0x00},
    {0x98, 0x01, 0x00},
    {0x9c, 0x01, 0x00},
    {0xa0, 0x01, 0x00},
    {0xa4, 0x01, 0x00},
    {0xa8, 0x01, 0x00},
    {0xac, 0x01, 0x00},
    {0xb0, 0x01, 0x00},
    {0xb4, 0x01, 0x00},
    {0xb8, 0x01, 0x00},
    {0xbc, 0x01, 0x00},
    {0xc0, 0x01, 0x00},
    {0xc4, 0x01, 0x00},
    {0xc8, 0x01, 0x00},
    {0xcc, 0x01, 0x00},
    {0xd0, 0x01, 0x00},
    {0xd4, 0x01, 0x00},
    {0xd8, 0x01, 0x00},
    {0xdc, 0x01, 0x00},
    {0xe0, 0x01, 0x00},
    {0xe4, 0x01, 0x00},
    {0xe8, 0x01, 0x00},
    {0xec, 0x01, 0x00},
    {0xf0, 0x01, 0x00},
    {0xf4, 0x01, 0x00},
    {0xf8, 0x01, 0x00},
    {0xfc, 0x01, 0x00},
    // 4X
    {0x80, 0x01, 0x08},
    {0x84, 0x01, 0x08},
    {0x88, 0x01, 0x08},
    {0x8c, 0x01, 0x08},
    {0x90, 0x01, 0x08},
    {0x94, 0x01, 0x08},
    {0x98, 0x01, 0x08},
    {0x9c, 0x01, 0x08},
    {0xa0, 0x01, 0x08},
    {0xa4, 0x01, 0x08},
    {0xa8, 0x01, 0x08},
    {0xac, 0x01, 0x08},
    {0xb0, 0x01, 0x08},
    {0xb4, 0x01, 0x08},
    {0xb8, 0x01, 0x08},
    {0xbc, 0x01, 0x08},
    {0xc0, 0x01, 0x08},
    {0xc4, 0x01, 0x08},
    {0xc8, 0x01, 0x08},
    {0xcc, 0x01, 0x08},
    {0xd0, 0x01, 0x08},
    {0xd4, 0x01, 0x08},
    {0xd8, 0x01, 0x08},
    {0xdc, 0x01, 0x08},
    {0xe0, 0x01, 0x08},
    {0xe4, 0x01, 0x08},
    {0xe8, 0x01, 0x08},
    {0xec, 0x01, 0x08},
    {0xf0, 0x01, 0x08},
    {0xf4, 0x01, 0x08},
    {0xf8, 0x01, 0x08},
    {0xfc, 0x01, 0x08},
    // 8X
    {0x80, 0x01, 0x09},
    {0x84, 0x01, 0x09},
    {0x88, 0x01, 0x09},
    {0x8c, 0x01, 0x09},
    {0x90, 0x01, 0x09},
    {0x94, 0x01, 0x09},
    {0x98, 0x01, 0x09},
    {0x9c, 0x01, 0x09},
    {0xa0, 0x01, 0x09},
    {0xa4, 0x01, 0x09},
    {0xa8, 0x01, 0x09},
    {0xac, 0x01, 0x09},
    {0xb0, 0x01, 0x09},
    {0xb4, 0x01, 0x09},
    {0xb8, 0x01, 0x09},
    {0xbc, 0x01, 0x09},
    {0xc0, 0x01, 0x09},
    {0xc4, 0x01, 0x09},
    {0xc8, 0x01, 0x09},
    {0xcc, 0x01, 0x09},
    {0xd0, 0x01, 0x09},
    {0xd4, 0x01, 0x09},
    {0xd8, 0x01, 0x09},
    {0xdc, 0x01, 0x09},
    {0xe0, 0x01, 0x09},
    {0xe4, 0x01, 0x09},
    {0xe8, 0x01, 0x09},
    {0xec, 0x01, 0x09},
    {0xf0, 0x01, 0x09},
    {0xf4, 0x01, 0x09},
    {0xf8, 0x01, 0x09},
    {0xfc, 0x01, 0x09},
    // 16X
    {0x80, 0x01, 0x0b},
    {0x84, 0x01, 0x0b},
    {0x88, 0x01, 0x0b},
    {0x8c, 0x01, 0x0b},
    {0x90, 0x01, 0x0b},
    {0x94, 0x01, 0x0b},
    {0x98, 0x01, 0x0b},
    {0x9c, 0x01, 0x0b},
    {0xa0, 0x01, 0x0b},
    {0xa4, 0x01, 0x0b},
    {0xa8, 0x01, 0x0b},
    {0xac, 0x01, 0x0b},
    {0xb0, 0x01, 0x0b},
    {0xb4, 0x01, 0x0b},
    {0xb8, 0x01, 0x0b},
    {0xbc, 0x01, 0x0b},
    {0xc0, 0x01, 0x0b},
    {0xc4, 0x01, 0x0b},
    {0xc8, 0x01, 0x0b},
    {0xcc, 0x01, 0x0b},
    {0xd0, 0x01, 0x0b},
    {0xd4, 0x01, 0x0b},
    {0xd8, 0x01, 0x0b},
    {0xdc, 0x01, 0x0b},
    {0xe0, 0x01, 0x0b},
    {0xe4, 0x01, 0x0b},
    {0xe8, 0x01, 0x0b},
    {0xec, 0x01, 0x0b},
    {0xf0, 0x01, 0x0b},
    {0xf4, 0x01, 0x0b},
    {0xf8, 0x01, 0x0b},
    {0xfc, 0x01, 0x0b},
    //32x
    {0x80, 0x01, 0x0f},
    {0x84, 0x01, 0x0f},
    {0x88, 0x01, 0x0f},
    {0x8c, 0x01, 0x0f},
    {0x90, 0x01, 0x0f},
    {0x94, 0x01, 0x0f},
    {0x98, 0x01, 0x0f},
    {0x9c, 0x01, 0x0f},
    {0xa0, 0x01, 0x0f},
    {0xa4, 0x01, 0x0f},
    {0xa8, 0x01, 0x0f},
    {0xac, 0x01, 0x0f},
    {0xb0, 0x01, 0x0f},
    {0xb4, 0x01, 0x0f},
    {0xb8, 0x01, 0x0f},
    {0xbc, 0x01, 0x0f},
    {0xc0, 0x01, 0x0f},
    {0xc4, 0x01, 0x0f},
    {0xc8, 0x01, 0x0f},
    {0xcc, 0x01, 0x0f},
    {0xd0, 0x01, 0x0f},
    {0xd4, 0x01, 0x0f},
    {0xd8, 0x01, 0x0f},
    {0xdc, 0x01, 0x0f},
    {0xe0, 0x01, 0x0f},
    {0xe4, 0x01, 0x0f},
    {0xe8, 0x01, 0x0f},
    {0xec, 0x01, 0x0f},
    {0xf0, 0x01, 0x0f},
    {0xf4, 0x01, 0x0f},
    {0xf8, 0x01, 0x0f},
    {0xfc, 0x01, 0x0f},
    //64x
    {0x80, 0x01, 0x1f},
    {0x84, 0x01, 0x1f},
    {0x88, 0x01, 0x1f},
    {0x8c, 0x01, 0x1f},
    {0x90, 0x01, 0x1f},
    {0x94, 0x01, 0x1f},
    {0x98, 0x01, 0x1f},
    {0x9c, 0x01, 0x1f},
    {0xa0, 0x01, 0x1f},
    {0xa4, 0x01, 0x1f},
    {0xa8, 0x01, 0x1f},
    {0xac, 0x01, 0x1f},
    {0xb0, 0x01, 0x1f},
    {0xb4, 0x01, 0x1f},
    {0xb8, 0x01, 0x1f},
    {0xbc, 0x01, 0x1f},
    {0xc0, 0x01, 0x1f},
    {0xc4, 0x01, 0x1f},
    {0xc8, 0x01, 0x1f},
    {0xcc, 0x01, 0x1f},
    {0xd0, 0x01, 0x1f},
    {0xd4, 0x01, 0x1f},
    {0xd8, 0x01, 0x1f},
    {0xdc, 0x01, 0x1f},
    {0xe0, 0x01, 0x1f},
    {0xe4, 0x01, 0x1f},
    {0xe8, 0x01, 0x1f},
    {0xec, 0x01, 0x1f},
    {0xf0, 0x01, 0x1f},
    {0xf4, 0x01, 0x1f},
    {0xf8, 0x01, 0x1f},
    {0xfc, 0x01, 0x1f},
};
#endif

#if CONFIG_SOC_MIPI_CSI_SUPPORTED
static const esp_cam_sensor_isp_info_t sc2336_isp_info_mipi[] = {
    /* For MIPI */
    {
        .isp_v1_info = { //0
            .version = SENSOR_ISP_INFO_VERSION_DEFAULT,
            .pclk = 81000000,
            .vts = 1500, // 0x05dc
            .hts = 1800,
            .tline_ns = 22222,
            .gain_def = 0, // gain index, depend on {0x3e06, 0x3e07, 0x3e09}, since these registers are not set in format reg_list, the default values ​​are used here.
            .exp_def = 0x37e, // depend on {0x3e00, 0x3e01, 0x3e02}, see format_reg_list to get the default value.
            .bayer_type = ESP_CAM_SENSOR_BAYER_BGGR,
        }
    },
    {
        .isp_v1_info = { //1
            .version = SENSOR_ISP_INFO_VERSION_DEFAULT,
            .pclk = 81000000,
            .vts = 900, //0x0384
            .hts = 1800,
            .tline_ns = 22222,
            .gain_def = 0,
            .exp_def = 0x37e,
            .bayer_type = ESP_CAM_SENSOR_BAYER_BGGR,
        },
    },
    {
        .isp_v1_info = { //2
            .version = SENSOR_ISP_INFO_VERSION_DEFAULT,
            .pclk = 81000000,
            .vts = 750, //0x02ee
            .hts = 1800,
            .tline_ns = 22222,
            .gain_def = 0,
            .exp_def = 0x37e,
            .bayer_type = ESP_CAM_SENSOR_BAYER_BGGR,
        },
    },
    {
        .isp_v1_info = { //3
            .version = SENSOR_ISP_INFO_VERSION_DEFAULT,
            .pclk = 81000000,
            .vts = 1200, //0x04b0
            .hts = 1125,
            .tline_ns = 33333,
            .gain_def = 0,
            .exp_def = 0x37e,
            .bayer_type = ESP_CAM_SENSOR_BAYER_BGGR,
        },
    },
    {
        .isp_v1_info = { //4
            .version = SENSOR_ISP_INFO_VERSION_DEFAULT,
            .pclk = 66000000,
            .vts = 1200, //0x04b0
            .hts = 2250,
            .tline_ns = 33333,
            .gain_def = 0,
            .exp_def = 0x37e,
            .bayer_type = ESP_CAM_SENSOR_BAYER_BGGR,
        },
    },
    {
        .isp_v1_info = { //5
            .version = SENSOR_ISP_INFO_VERSION_DEFAULT,
            .pclk = 81000000,
            .vts = 1200, //0x04b0
            .hts = 2250,
            .tline_ns = 27777,
            .gain_def = 0,
            .exp_def = 0x37e,
            .bayer_type = ESP_CAM_SENSOR_BAYER_BGGR,
        },
    },
    {
        .isp_v1_info = { //6
            .version = SENSOR_ISP_INFO_VERSION_DEFAULT,
            .pclk = 67200000,
            .vts = 1000, //0x03e8
            .hts = 2240,
            .tline_ns = 33333,
            .gain_def = 0,
            .exp_def = 0x37e,
            .bayer_type = ESP_CAM_SENSOR_BAYER_BGGR,
        }
    },
    {
        .isp_v1_info = { //7
            .version = SENSOR_ISP_INFO_VERSION_DEFAULT,
            .pclk = 67200000,
            .vts = 1250, //0x04e2
            .hts = 2240,
            .tline_ns = 16000,
            .gain_def = 0,
            .exp_def = 0x37e,
            .bayer_type = ESP_CAM_SENSOR_BAYER_BGGR,
        }
    },
    {
        .isp_v1_info = { //8
            .version = SENSOR_ISP_INFO_VERSION_DEFAULT,
            .pclk = 84000000,
            .vts = 1250, //0x04e2
            .hts = 2240,
            .tline_ns = 26666,
            .gain_def = 0,
            .exp_def = 0x37e,
            .bayer_type = ESP_CAM_SENSOR_BAYER_BGGR,
        }
    },
    {
        .isp_v1_info = { //9
            .version = SENSOR_ISP_INFO_VERSION_DEFAULT,
            .pclk = 84000000,
            .vts = 1250, //0x04e2
            .hts = 2240,
            .tline_ns = 26666,
            .gain_def = 0,
            .exp_def = 0x37e,
            .bayer_type = ESP_CAM_SENSOR_BAYER_BGGR,
        }
    },
    {
        .isp_v1_info = { //10
            .version = SENSOR_ISP_INFO_VERSION_DEFAULT,
            .pclk = 84000000,
            .vts = 1250, //0x04e2
            .hts = 2240,
            .tline_ns = 26666,
            .gain_def = 0,
            .exp_def = 0x37e,
            .bayer_type = ESP_CAM_SENSOR_BAYER_BGGR,
        }
    },
    {
        .isp_v1_info = { //11
            .version = SENSOR_ISP_INFO_VERSION_DEFAULT,
            .pclk = 84000000,
            .vts = 1000, //0x03e8
            .hts = 2400,
            .tline_ns = 33333,
            .gain_def = 0,
            .exp_def = 0x37e,
            .bayer_type = ESP_CAM_SENSOR_BAYER_BGGR,
        }
    },
};

static const esp_cam_sensor_format_t sc2336_format_info_mipi[] = {
    /* For MIPI */
#if CONFIG_CAMERA_SC2336_MIPI_RAW10_1280X720_30FPS
    {
        .name = "MIPI_2lane_24Minput_RAW10_1280x720_30fps",
        .format = ESP_CAM_SENSOR_PIXFORMAT_RAW10,
        .port = ESP_CAM_SENSOR_MIPI_CSI,
        .xclk = 24000000,
        .width = 1280,
        .height = 720,
        .regs = sc2336_mipi_2lane_24Minput_1280x720_raw10_30fps,
        .regs_size = ARRAY_SIZE(sc2336_mipi_2lane_24Minput_1280x720_raw10_30fps),
        .fps = 30,
        .isp_info = &sc2336_isp_info_mipi[0],
        .mipi_info = {
            .mipi_clk = 405000000,
            .lane_num = 2,
            .line_sync_en = false,
        },
        .reserved = NULL,
    },
#endif
#if CONFIG_CAMERA_SC2336_MIPI_RAW10_1280X720_50FPS
    {
        .name = "MIPI_2lane_24Minput_RAW10_1280x720_50fps",
        .format = ESP_CAM_SENSOR_PIXFORMAT_RAW10,
        .port = ESP_CAM_SENSOR_MIPI_CSI,
        .xclk = 24000000,
        .width = 1280,
        .height = 720,
        .regs = sc2336_mipi_2lane_24Minput_1280x720_raw10_50fps,
        .regs_size = ARRAY_SIZE(sc2336_mipi_2lane_24Minput_1280x720_raw10_50fps),
        .fps = 50,
        .isp_info = &sc2336_isp_info_mipi[1],
        .mipi_info = {
            .mipi_clk = 405000000,
            .lane_num = 2,
            .line_sync_en = false,
        },
        .reserved = NULL,
    },
#endif
#if CONFIG_CAMERA_SC2336_MIPI_RAW10_1280X720_60FPS
    {
        .name = "MIPI_2lane_24Minput_RAW10_1280x720_60fps",
        .format = ESP_CAM_SENSOR_PIXFORMAT_RAW10,
        .port = ESP_CAM_SENSOR_MIPI_CSI,
        .xclk = 24000000,
        .width = 1280,
        .height = 720,
        .regs = sc2336_mipi_2lane_24Minput_1280x720_raw10_60fps,
        .regs_size = ARRAY_SIZE(sc2336_mipi_2lane_24Minput_1280x720_raw10_60fps),
        .fps = 60,
        .isp_info = &sc2336_isp_info_mipi[2],
        .mipi_info = {
            .mipi_clk = 405000000,
            .lane_num = 2,
            .line_sync_en = false,
        },
        .reserved = NULL,
    },
#endif
#if CONFIG_CAMERA_SC2336_MIPI_RAW10_1920X1080_25FPS_1_LANE
    {
        .name = "MIPI_1lane_24Minput_RAW10_1920x1080_25fps",
        .format = ESP_CAM_SENSOR_PIXFORMAT_RAW10,
        .port = ESP_CAM_SENSOR_MIPI_CSI,
        .xclk = 24000000,
        .width = 1920,
        .height = 1080,
        .regs = sc2336_mipi_1lane_24Minput_1920x1080_raw10_25fps,
        .regs_size = ARRAY_SIZE(sc2336_mipi_1lane_24Minput_1920x1080_raw10_25fps),
        .fps = 25,
        .isp_info = &sc2336_isp_info_mipi[3],
        .mipi_info = {
            .mipi_clk = 660000000,
            .lane_num = 1,
            .line_sync_en = false,
        },
        .reserved = NULL,
    },
#endif
#if CONFIG_CAMERA_SC2336_MIPI_RAW10_1920X1080_25FPS_2_LANE
    {
        .name = "MIPI_2lane_24Minput_RAW10_1920x1080_25fps",
        .format = ESP_CAM_SENSOR_PIXFORMAT_RAW10,
        .port = ESP_CAM_SENSOR_MIPI_CSI,
        .xclk = 24000000,
        .width = 1920,
        .height = 1080,
        .regs = sc2336_mipi_2lane_24Minput_1920x1080_raw10_25fps,
        .regs_size = ARRAY_SIZE(sc2336_mipi_2lane_24Minput_1920x1080_raw10_25fps),
        .fps = 25,
        .isp_info = &sc2336_isp_info_mipi[4],
        .mipi_info = {
            .mipi_clk = 330000000,
            .lane_num = 2,
            .line_sync_en = false,
        },
        .reserved = NULL,
    },
#endif
#if CONFIG_CAMERA_SC2336_MIPI_RAW10_1920X1080_30FPS
    {
        .name = "MIPI_2lane_24Minput_RAW10_1920x1080_30fps",
        .format = ESP_CAM_SENSOR_PIXFORMAT_RAW10,
        .port = ESP_CAM_SENSOR_MIPI_CSI,
        .xclk = 24000000,
        .width = 1920,
        .height = 1080,
        .regs = sc2336_mipi_2lane_24Minput_1920x1080_raw10_30fps,
        .regs_size = ARRAY_SIZE(sc2336_mipi_2lane_24Minput_1920x1080_raw10_30fps),
        .fps = 30,
        .isp_info = &sc2336_isp_info_mipi[5],
        .mipi_info = {
            .mipi_clk = 405000000,
            .lane_num = 2,
            .line_sync_en = false,
        },
        .reserved = NULL,
    },
#endif
#if CONFIG_CAMERA_SC2336_MIPI_RAW10_800X800_30FPS
    {
        .name = "MIPI_2lane_24Minput_RAW10_800x800_30fps",
        .format = ESP_CAM_SENSOR_PIXFORMAT_RAW10,
        .port = ESP_CAM_SENSOR_MIPI_CSI,
        .xclk = 24000000,
        .width = 800,
        .height = 800,
        .regs = sc2336_mipi_2lane_24Minput_800x800_raw10_30fps,
        .regs_size = ARRAY_SIZE(sc2336_mipi_2lane_24Minput_800x800_raw10_30fps),
        .fps = 30,
        .isp_info = &sc2336_isp_info_mipi[6],
        .mipi_info = {
            .mipi_clk = 336000000,
            .lane_num = 2,
            .line_sync_en = false,
        },
        .reserved = NULL,
    },
#endif
#if CONFIG_CAMERA_SC2336_MIPI_RAW10_640X480_50FPS
    {
        .name = "MIPI_2lane_24Minput_RAW10_640x480_50fps",
        .format = ESP_CAM_SENSOR_PIXFORMAT_RAW10,
        .port = ESP_CAM_SENSOR_MIPI_CSI,
        .xclk = 24000000,
        .width = 640,
        .height = 480,
        .regs = sc2336_mipi_2lane_24Minput_640x480_raw10_50fps,
        .regs_size = ARRAY_SIZE(sc2336_mipi_2lane_24Minput_640x480_raw10_50fps),
        .fps = 50,
        .isp_info = &sc2336_isp_info_mipi[7],
        .mipi_info = {
            .mipi_clk = 210000000,
            .lane_num = 2,
            .line_sync_en = false,
        },
        .reserved = NULL,
    },
#endif
#if CONFIG_CAMERA_SC2336_MIPI_RAW8_1920X1080_30FPS
    {
        .name = "MIPI_2lane_24Minput_RAW8_1920x1080_30fps",
        .format = ESP_CAM_SENSOR_PIXFORMAT_RAW8,
        .port = ESP_CAM_SENSOR_MIPI_CSI,
        .xclk = 24000000,
        .width = 1920,
        .height = 1080,
        .regs = sc2336_mipi_2lane_24Minput_1920x1080_raw8_30fps,
        .regs_size = ARRAY_SIZE(sc2336_mipi_2lane_24Minput_1920x1080_raw8_30fps),
        .fps = 30,
        .isp_info = &sc2336_isp_info_mipi[8],
        .mipi_info = {
            .mipi_clk = 336000000,
            .lane_num = 2,
            .line_sync_en = false,
        },
        .reserved = NULL,
    },
#endif
#if CONFIG_CAMERA_SC2336_MIPI_RAW8_1280X720_30FPS
    {
        .name = "MIPI_2lane_24Minput_RAW8_1280x720_30fps",
        .format = ESP_CAM_SENSOR_PIXFORMAT_RAW8,
        .port = ESP_CAM_SENSOR_MIPI_CSI,
        .xclk = 24000000,
        .width = 1280,
        .height = 720,
        .regs = sc2336_mipi_2lane_24Minput_1280x720_raw8_30fps,
        .regs_size = ARRAY_SIZE(sc2336_mipi_2lane_24Minput_1280x720_raw8_30fps),
        .fps = 30,
        .isp_info = &sc2336_isp_info_mipi[9],
        .mipi_info = {
            .mipi_clk = 336000000,
            .lane_num = 2,
            .line_sync_en = false,
        },
        .reserved = NULL,
    },
#endif
#if CONFIG_CAMERA_SC2336_MIPI_RAW8_800X800_30FPS
    {
        .name = "MIPI_2lane_24Minput_RAW8_800x800_30fps",
        .format = ESP_CAM_SENSOR_PIXFORMAT_RAW8,
        .port = ESP_CAM_SENSOR_MIPI_CSI,
        .xclk = 24000000,
        .width = 800,
        .height = 800,
        .regs = sc2336_mipi_2lane_24Minput_800x800_raw8_30fps,
        .regs_size = ARRAY_SIZE(sc2336_mipi_2lane_24Minput_800x800_raw8_30fps),
        .fps = 30,
        .isp_info = &sc2336_isp_info_mipi[10],
        .mipi_info = {
            .mipi_clk = 336000000,
            .lane_num = 2,
            .line_sync_en = false,
        },
        .reserved = NULL,
    },
#endif
#if CONFIG_CAMERA_SC2336_MIPI_RAW8_1024X600_30FPS
    {
        .name = "MIPI_2lane_24Minput_RAW8_1024x600_30fps",
        .format = ESP_CAM_SENSOR_PIXFORMAT_RAW8,
        .port = ESP_CAM_SENSOR_MIPI_CSI,
        .xclk = 24000000,
        .width = 1024,
        .height = 600,
        .regs = sc2336_mipi_2lane_24Minput_1024x600_raw8_30fps,
        .regs_size = ARRAY_SIZE(sc2336_mipi_2lane_24Minput_1024x600_raw8_30fps),
        .fps = 30,
        .isp_info = &sc2336_isp_info_mipi[11],
        .mipi_info = {
            .mipi_clk = 288000000,
            .lane_num = 2,
            .line_sync_en = false,
        },
        .reserved = NULL,
    },
#endif
};

static const int sc2336_mipi_format_index[] = {
#if CONFIG_CAMERA_SC2336_MIPI_RAW10_1280X720_30FPS
    0,
#endif
#if CONFIG_CAMERA_SC2336_MIPI_RAW10_1280X720_50FPS
    1,
#endif
#if CONFIG_CAMERA_SC2336_MIPI_RAW10_1280X720_60FPS
    2,
#endif
#if CONFIG_CAMERA_SC2336_MIPI_RAW10_1920X1080_25FPS_1_LANE
    3,
#endif
#if CONFIG_CAMERA_SC2336_MIPI_RAW10_1920X1080_25FPS_2_LANE
    4,
#endif
#if CONFIG_CAMERA_SC2336_MIPI_RAW10_1920X1080_30FPS
    5,
#endif
#if CONFIG_CAMERA_SC2336_MIPI_RAW10_800X800_30FPS
    6,
#endif
#if CONFIG_CAMERA_SC2336_MIPI_RAW10_640X480_50FPS
    7,
#endif
#if CONFIG_CAMERA_SC2336_MIPI_RAW8_1920X1080_30FPS
    8,
#endif
#if CONFIG_CAMERA_SC2336_MIPI_RAW8_1280X720_30FPS
    9,
#endif
#if CONFIG_CAMERA_SC2336_MIPI_RAW8_800X800_30FPS
    10,
#endif
#if CONFIG_CAMERA_SC2336_MIPI_RAW8_1024X600_30FPS
    11,
#endif
};

static int get_sc2336_mipi_actual_format_index(void)
{
    int default_index = CONFIG_CAMERA_SC2336_MIPI_IF_FORMAT_INDEX_DEFAULT;
    for (size_t i = 0; i < ARRAY_SIZE(sc2336_mipi_format_index); i++) {
        if (sc2336_mipi_format_index[i] == default_index) {
            return i;
        }
    }
    return 0;
}
#endif

#if CONFIG_SOC_LCDCAM_CAM_SUPPORTED
static const esp_cam_sensor_isp_info_t sc2336_isp_info_dvp[] = {
    /* For DVP */
    {
        .isp_v1_info = {
            .version = SENSOR_ISP_INFO_VERSION_DEFAULT,
            .pclk = 42000000,
            .vts = 525,
            .hts = 1600,
            .gain_def = 0,
            .exp_def = 0x219,
            .bayer_type = ESP_CAM_SENSOR_BAYER_BGGR,
        }
    },
};

static const esp_cam_sensor_format_t sc2336_format_info_dvp[] = {
    /* For DVP */
#if CONFIG_CAMERA_SC2336_DVP_RAW10_1280X720_30FPS
    {
        .name = "DVP_8bit_24Minput_RAW10_1280x720_30fps",
        .format = ESP_CAM_SENSOR_PIXFORMAT_RAW10,
        .port = ESP_CAM_SENSOR_DVP,
        .xclk = 24000000,
        .width = 1280,
        .height = 720,
        .regs = sc2336_dvp_8bit_24Minput_1280x720_raw10_30fps,
        .regs_size = ARRAY_SIZE(sc2336_dvp_8bit_24Minput_1280x720_raw10_30fps),
        .fps = 30,
        .isp_info = &sc2336_isp_info_dvp[0],
        .mipi_info = {0},
        .reserved = NULL,
    },
#endif
};

static const int sc2336_dvp_format_index[] = {
#if CONFIG_CAMERA_SC2336_DVP_RAW10_1280X720_30FPS
    0,
#endif
};

static int get_sc2336_dvp_actual_format_index(void)
{
    int default_index = CONFIG_CAMERA_SC2336_DVP_IF_FORMAT_INDEX_DEFAULT;
    for (size_t i = 0; i < ARRAY_SIZE(sc2336_dvp_format_index); i++) {
        if (sc2336_dvp_format_index[i] == default_index) {
            return i;
        }
    }
    return 0;
}
#endif

#if CONFIG_CAMERA_SC2336_TEST_HOOKS
#define SC2336_TEST_SCCB_LOG_MAX 128

typedef struct {
    uint16_t reg;
    uint8_t val;
    uint8_t is_write;
} sc2336_test_sccb_op_t;

static unsigned s_sc2336_fail_vts_h_writes;
static unsigned s_sc2336_fail_vts_l_writes;
static unsigned s_sc2336_fail_vts_reads;
static unsigned s_sc2336_fail_exp_reads;
static bool s_sc2336_force_exposure_unknown;
static unsigned s_sc2336_sccb_delay_ms;
static bool s_sc2336_sccb_delay_entered;
static sc2336_test_sccb_op_t s_sc2336_sccb_log[SC2336_TEST_SCCB_LOG_MAX];
static unsigned s_sc2336_sccb_log_count;
static bool s_sc2336_sccb_log_enable;

static void sc2336_test_sccb_log_push(uint16_t reg, uint8_t val, bool is_write)
{
    if (!s_sc2336_sccb_log_enable || s_sc2336_sccb_log_count >= SC2336_TEST_SCCB_LOG_MAX) {
        return;
    }
    s_sc2336_sccb_log[s_sc2336_sccb_log_count].reg = reg;
    s_sc2336_sccb_log[s_sc2336_sccb_log_count].val = val;
    s_sc2336_sccb_log[s_sc2336_sccb_log_count].is_write = is_write ? 1 : 0;
    s_sc2336_sccb_log_count++;
}

void sc2336_test_inject_fail_vts_h_writes(unsigned count)
{
    s_sc2336_fail_vts_h_writes = count;
}

void sc2336_test_inject_fail_vts_l_writes(unsigned count)
{
    s_sc2336_fail_vts_l_writes = count;
}

void sc2336_test_inject_fail_vts_reads(unsigned count)
{
    s_sc2336_fail_vts_reads = count;
}

void sc2336_test_inject_fail_exp_reads(unsigned count)
{
    s_sc2336_fail_exp_reads = count;
}

void sc2336_test_force_exposure_unknown(bool enable)
{
    s_sc2336_force_exposure_unknown = enable;
}

void sc2336_test_inject_sccb_delay_ms(unsigned delay_ms)
{
    __atomic_store_n(&s_sc2336_sccb_delay_entered, false, __ATOMIC_RELEASE);
    __atomic_store_n(&s_sc2336_sccb_delay_ms, delay_ms, __ATOMIC_RELEASE);
}

bool sc2336_test_sccb_delay_entered(void)
{
    return __atomic_load_n(&s_sc2336_sccb_delay_entered, __ATOMIC_ACQUIRE);
}

static void sc2336_test_maybe_delay_sccb(void)
{
    unsigned delay_ms_value = __atomic_exchange_n(&s_sc2336_sccb_delay_ms, 0, __ATOMIC_ACQ_REL);

    if (delay_ms_value == 0) {
        return;
    }

    __atomic_store_n(&s_sc2336_sccb_delay_entered, true, __ATOMIC_RELEASE);
    delay_ms(delay_ms_value);
}

void sc2336_test_sccb_log_reset(void)
{
    s_sc2336_sccb_log_count = 0;
    s_sc2336_sccb_log_enable = true;
}

void sc2336_test_sccb_log_stop(void)
{
    s_sc2336_sccb_log_enable = false;
}

unsigned sc2336_test_sccb_log_count(void)
{
    return s_sc2336_sccb_log_count;
}

bool sc2336_test_sccb_log_get(unsigned index, uint16_t *reg, uint8_t *val, bool *is_write)
{
    if (index >= s_sc2336_sccb_log_count || !reg || !val || !is_write) {
        return false;
    }
    *reg = s_sc2336_sccb_log[index].reg;
    *val = s_sc2336_sccb_log[index].val;
    *is_write = s_sc2336_sccb_log[index].is_write != 0;
    return true;
}
#endif

static esp_err_t sc2336_read(esp_sccb_io_handle_t sccb_handle, uint16_t reg, uint8_t *read_buf)
{
#if CONFIG_CAMERA_SC2336_TEST_HOOKS
    sc2336_test_maybe_delay_sccb();
    if (s_sc2336_fail_exp_reads > 0 &&
            (reg == SC2336_REG_SHUTTER_TIME_H || reg == SC2336_REG_SHUTTER_TIME_M ||
             reg == SC2336_REG_SHUTTER_TIME_L)) {
        s_sc2336_fail_exp_reads--;
        return ESP_FAIL;
    }
    if (s_sc2336_fail_vts_reads > 0 &&
            (reg == SC2336_REG_TOTAL_HEIGHT_H || reg == SC2336_REG_TOTAL_HEIGHT_L)) {
        s_sc2336_fail_vts_reads--;
        return ESP_FAIL;
    }
#endif
    esp_err_t ret = esp_sccb_transmit_receive_reg_a16v8(sccb_handle, reg, read_buf);
#if CONFIG_CAMERA_SC2336_TEST_HOOKS
    if (ret == ESP_OK && read_buf) {
        sc2336_test_sccb_log_push(reg, *read_buf, false);
    }
#endif
    return ret;
}

static esp_err_t sc2336_write(esp_sccb_io_handle_t sccb_handle, uint16_t reg, uint8_t data)
{
#if CONFIG_CAMERA_SC2336_TEST_HOOKS
    sc2336_test_maybe_delay_sccb();
    sc2336_test_sccb_log_push(reg, data, true);
    if (reg == SC2336_REG_TOTAL_HEIGHT_H && s_sc2336_fail_vts_h_writes > 0) {
        s_sc2336_fail_vts_h_writes--;
        return ESP_FAIL;
    }
    if (reg == SC2336_REG_TOTAL_HEIGHT_L && s_sc2336_fail_vts_l_writes > 0) {
        s_sc2336_fail_vts_l_writes--;
        return ESP_FAIL;
    }
#endif
    return esp_sccb_transmit_reg_a16v8(sccb_handle, reg, data);
}

/* write a array of registers  */
static esp_err_t sc2336_write_array(esp_sccb_io_handle_t sccb_handle, sc2336_reginfo_t *regarray)
{
    int i = 0;
    esp_err_t ret = ESP_OK;
    while ((ret == ESP_OK) && regarray[i].reg != SC2336_REG_END) {
        if (regarray[i].reg != SC2336_REG_DELAY) {
            ret = sc2336_write(sccb_handle, regarray[i].reg, regarray[i].val);
        } else {
            delay_ms(regarray[i].val);
        }
        i++;
    }
    return ret;
}

static esp_err_t sc2336_set_reg_bits(esp_sccb_io_handle_t sccb_handle, uint16_t reg, uint8_t offset, uint8_t length, uint8_t value)
{
    esp_err_t ret = ESP_OK;
    uint8_t reg_data = 0;

    ret = sc2336_read(sccb_handle, reg, &reg_data);
    if (ret != ESP_OK) {
        return ret;
    }
    uint8_t mask = ((1 << length) - 1) << offset;
    value = (reg_data & ~mask) | ((value << offset) & mask);
    ret = sc2336_write(sccb_handle, reg, value);
    return ret;
}

static esp_err_t sc2336_set_test_pattern(esp_cam_sensor_device_t *dev, int enable)
{
    return sc2336_set_reg_bits(dev->sccb_handle, 0x4501, 3, 1, enable ? 0x01 : 0x00);
}

/**
 * Read exposure registers into exposure_val. Caller must hold exposure_mutex.
 * Success marks the cache known; failure marks it unknown so a later VTS
 * shorten cannot trust a stale line count.
 */
static esp_err_t sc2336_read_exp_val_unlocked(esp_cam_sensor_device_t *dev)
{
    esp_err_t ret;
    struct sc2336_cam *cam_sc2336 = (struct sc2336_cam *)dev->priv;
    uint8_t exp_h = 0;
    uint8_t exp_m = 0;
    uint8_t exp_l = 0;

    ret = sc2336_read(dev->sccb_handle, SC2336_REG_SHUTTER_TIME_H, &exp_h);
    ret |= sc2336_read(dev->sccb_handle, SC2336_REG_SHUTTER_TIME_M, &exp_m);
    ret |= sc2336_read(dev->sccb_handle, SC2336_REG_SHUTTER_TIME_L, &exp_l);
    if (ret != ESP_OK) {
        cam_sc2336->sc2336_para.exposure_val_known = 0;
        return ret;
    }
    /* Inverse of FETCH_EXP_*: L register stores low nibble in bits[7:4]. */
    cam_sc2336->sc2336_para.exposure_val =
        ((uint32_t)(exp_h & 0x0f) << 12) |
        ((uint32_t)exp_m << 4) |
        ((uint32_t)(exp_l >> 4) & 0x0f);
    cam_sc2336->sc2336_para.exposure_val_known = 1;
    return ESP_OK;
}

/**
 * @brief Write exposure registers and update exposure_val.
 *
 * Caller must hold exposure_mutex. Clamps to [s_sc2336_exp_min, exposure_max_limit].
 * Does not modify the cached exposure_max; pass the desired limit explicitly.
 * On a partial write failure, resync exposure_val from hardware so a later
 * shorten-VTS pre-clamp cannot skip using a stale cache (e.g. M-byte fail /
 * L-byte ok turns 1245 into 1246 while cache stays 1245). If that readback
 * also fails, mark exposure_val unknown.
 */
static esp_err_t sc2336_write_exp_val_unlocked(esp_cam_sensor_device_t *dev, uint32_t u32_val,
        uint32_t exposure_max_limit)
{
    esp_err_t ret;
    struct sc2336_cam *cam_sc2336 = (struct sc2336_cam *)dev->priv;
    uint32_t value_buf = MAX(u32_val, s_sc2336_exp_min);
    value_buf = MIN(value_buf, exposure_max_limit);

    /* 4 least significant bits of expsoure are fractional part */
    ret = sc2336_write(dev->sccb_handle,
                       SC2336_REG_SHUTTER_TIME_H,
                       SC2336_FETCH_EXP_H(value_buf));
    ret |= sc2336_write(dev->sccb_handle,
                        SC2336_REG_SHUTTER_TIME_M,
                        SC2336_FETCH_EXP_M(value_buf));
    ret |= sc2336_write(dev->sccb_handle,
                        SC2336_REG_SHUTTER_TIME_L,
                        SC2336_FETCH_EXP_L(value_buf));
    if (ret == ESP_OK) {
        cam_sc2336->sc2336_para.exposure_val = value_buf;
        cam_sc2336->sc2336_para.exposure_val_known = 1;
    } else if (sc2336_read_exp_val_unlocked(dev) != ESP_OK) {
        cam_sc2336->sc2336_para.exposure_val_known = 0;
    }
    ESP_LOGD(TAG, "set exposure 0x%" PRIx32, value_buf);
    return ret;
}

/**
 * Cached exposure must be known before a VTS change. If a prior readback
 * failed, refresh from HW or complete a clamp write to @p fallback_max.
 * @p fallback_max must fit the VTS window that is currently on the sensor.
 */
static esp_err_t sc2336_ensure_exposure_known_unlocked(esp_cam_sensor_device_t *dev,
        uint32_t fallback_max)
{
    struct sc2336_cam *cam_sc2336 = (struct sc2336_cam *)dev->priv;

#if CONFIG_CAMERA_SC2336_TEST_HOOKS
    if (s_sc2336_force_exposure_unknown) {
        cam_sc2336->sc2336_para.exposure_val_known = 0;
    }
#endif
    if (cam_sc2336->sc2336_para.exposure_val_known) {
        return ESP_OK;
    }
    if (sc2336_read_exp_val_unlocked(dev) == ESP_OK) {
        return ESP_OK;
    }
    return sc2336_write_exp_val_unlocked(dev, fallback_max, fallback_max);
}

/**
 * Ceil VTS for @p fps from the mode line period.
 * Prefer tline_ns (exposure/CSI contract); fall back to pclk/hts when tline is 0.
 * Some format rows disagree (e.g. 1080p 1-lane: hts/pclk → ~60 fps math while
 * tline_ns=33333 and format.fps=25 imply 40 ms).
 */
static uint32_t sc2336_vts_from_fps(const esp_cam_sensor_format_t *fmt, uint32_t fps)
{
    uint32_t tline_ns;
    uint32_t pclk;
    uint32_t hts;
    uint64_t den;

    if (!fmt || !fmt->isp_info || fps == 0) {
        return 0;
    }

    tline_ns = fmt->isp_info->isp_v1_info.tline_ns;
    if (tline_ns > 0) {
        return (uint32_t)((1000000000ULL + (uint64_t)tline_ns * fps - 1ULL) /
                          ((uint64_t)tline_ns * fps));
    }

    pclk = fmt->isp_info->isp_v1_info.pclk;
    hts = fmt->isp_info->isp_v1_info.hts;
    if (pclk == 0 || hts == 0) {
        return 0;
    }
    den = (uint64_t)hts * fps;
    return (uint32_t)(((uint64_t)pclk + den - 1ULL) / den);
}

/**
 * Exposure ceiling at mode full-rate FPS (format.fps), matching set_fps→set_vts:
 * ceil VTS from timing, never below the format-table VTS, then VTS - OFFSET.
 * Independent of the current (possibly mixed) VTS window.
 */
static uint32_t sc2336_full_max_exposure_val(const esp_cam_sensor_format_t *fmt)
{
    uint32_t full_vts;
    uint32_t format_vts;

    if (!fmt || !fmt->isp_info || fmt->fps == 0) {
        return 0;
    }

    full_vts = sc2336_vts_from_fps(fmt, fmt->fps);
    if (full_vts == 0) {
        return 0;
    }
    format_vts = (uint32_t)fmt->isp_info->isp_v1_info.vts;
    if (format_vts > 0 && full_vts < format_vts) {
        full_vts = format_vts;
    }
    if (full_vts <= SC2336_EXP_MAX_OFFSET) {
        return 0;
    }
    return full_vts - SC2336_EXP_MAX_OFFSET;
}

/**
 * Lowest integer FPS this mode can sustain with VTS <= SC2336_VTS_MAX.
 * Prefer tline_ns; e.g. 720p RAW8 30fps → 2, not the static 1.
 */
static uint32_t sc2336_hw_min_fps(const esp_cam_sensor_format_t *fmt)
{
    uint32_t tline_ns;
    uint32_t pclk;
    uint32_t hts;
    uint64_t den;
    uint32_t fps;

    if (!fmt || !fmt->isp_info || fmt->fps == 0) {
        return s_sc2336_fps_min;
    }

    tline_ns = fmt->isp_info->isp_v1_info.tline_ns;
    if (tline_ns > 0) {
        fps = (uint32_t)((1000000000ULL + (uint64_t)tline_ns * SC2336_VTS_MAX - 1ULL) /
                         ((uint64_t)tline_ns * SC2336_VTS_MAX));
    } else {
        pclk = fmt->isp_info->isp_v1_info.pclk;
        hts = fmt->isp_info->isp_v1_info.hts;
        if (pclk == 0 || hts == 0) {
            return s_sc2336_fps_min;
        }
        den = (uint64_t)hts * SC2336_VTS_MAX;
        fps = (uint32_t)(((uint64_t)pclk + den - 1ULL) / den);
    }
    fps = MAX(fps, (uint32_t)s_sc2336_fps_min);
    fps = MIN(fps, (uint32_t)fmt->fps);
    return fps;
}

/** ceil(1e9 / (tline_ns * vts)) or ceil(pclk / (hts * vts)), clamped to [hw_min, format.fps]. */
static uint32_t sc2336_fps_from_vts(const esp_cam_sensor_format_t *fmt, uint32_t vts)
{
    uint32_t tline_ns;
    uint32_t pclk;
    uint32_t hts;
    uint64_t line_den;
    uint32_t fps;
    uint32_t hw_min;

    if (!fmt || !fmt->isp_info || vts == 0) {
        return s_sc2336_fps_min;
    }

    hw_min = sc2336_hw_min_fps(fmt);
    tline_ns = fmt->isp_info->isp_v1_info.tline_ns;
    if (tline_ns > 0) {
        fps = (uint32_t)((1000000000ULL + (uint64_t)tline_ns * vts - 1ULL) /
                         ((uint64_t)tline_ns * vts));
    } else {
        pclk = fmt->isp_info->isp_v1_info.pclk;
        hts = fmt->isp_info->isp_v1_info.hts;
        if (pclk == 0 || hts == 0) {
            return s_sc2336_fps_min;
        }
        line_den = (uint64_t)hts * vts;
        fps = (uint32_t)(((uint64_t)pclk + line_den - 1ULL) / line_den);
    }
    fps = MIN(fps, (uint32_t)fmt->fps);
    fps = MAX(fps, hw_min);
    return fps;
}

/**
 * Sensor CSI frame period in microseconds for @p vts.
 * Prefer tline_ns (matches exposure and format.fps); also take max with
 * pclk/hts so mismatched rows cannot under-cover the drain wait
 * (1080p 1-lane: hts/pclk → 17 ms, tline → 40 ms).
 */
static uint32_t sc2336_frame_time_us(const esp_cam_sensor_format_t *fmt, uint32_t vts)
{
    uint32_t tline_ns;
    uint64_t pclk;
    uint64_t hts;
    uint32_t from_tline = 0;
    uint32_t from_pclk = 0;

    if (!fmt || !fmt->isp_info || vts == 0) {
        return 0;
    }

    tline_ns = fmt->isp_info->isp_v1_info.tline_ns;
    if (tline_ns > 0) {
        from_tline = (uint32_t)((vts * (uint64_t)tline_ns + 999ULL) / 1000ULL);
    }

    pclk = fmt->isp_info->isp_v1_info.pclk;
    hts = fmt->isp_info->isp_v1_info.hts;
    if (pclk > 0 && hts > 0) {
        from_pclk = (uint32_t)((vts * hts * 1000000ULL + pclk - 1) / pclk);
    }

    return MAX(from_tline, from_pclk);
}

static void sc2336_set_known_vts_timing(struct sc2336_cam *cam, const esp_cam_sensor_format_t *fmt,
                                        uint32_t vts, uint32_t exposure_max)
{
    cam->sc2336_para.cur_vts = (uint16_t)vts;
    cam->sc2336_para.exposure_max = exposure_max;
    cam->sc2336_para.vts_known = 1;
    cam->sc2336_para.frame_time_us = sc2336_frame_time_us(fmt, vts);
}

static void sc2336_set_unknown_vts_timing(struct sc2336_cam *cam, const esp_cam_sensor_format_t *fmt)
{
    /* Drain uses VTS_MAX period. ESP_CAM_SENSOR_FPS get fails while unknown. */
    cam->sc2336_para.vts_known = 0;
    cam->sc2336_para.frame_time_us = sc2336_frame_time_us(fmt, SC2336_VTS_MAX);
}

/**
 * Write @p prev_vts back and restore known software timing.
 * Returns true if HW restore succeeded (software state is known again).
 */
static bool sc2336_restore_prev_vts_unlocked(esp_cam_sensor_device_t *dev,
        uint16_t prev_vts, uint32_t prev_exposure_max)
{
    struct sc2336_cam *cam = (struct sc2336_cam *)dev->priv;
    const esp_cam_sensor_format_t *fmt = dev->cur_format;

    if (sc2336_write(dev->sccb_handle, SC2336_REG_TOTAL_HEIGHT_L, (prev_vts & 0xff)) != ESP_OK ||
            sc2336_write(dev->sccb_handle, SC2336_REG_TOTAL_HEIGHT_H, (prev_vts >> 8)) != ESP_OK) {
        return false;
    }
    sc2336_set_known_vts_timing(cam, fmt, prev_vts, prev_exposure_max);
    cam->sc2336_para.cur_fps = (uint16_t)sc2336_fps_from_vts(fmt, prev_vts);
    /*
     * A failed reclamp may have partially updated shutter bytes while leaving
     * exposure_val stale. Prefer HW readback; then clamp if above prev max.
     * If readback fails, mark unknown and force a complete write to prev max
     * so the next shorten-VTS cannot skip pre-clamp on a stale cache.
     */
    if (sc2336_read_exp_val_unlocked(dev) != ESP_OK) {
        (void)sc2336_write_exp_val_unlocked(dev, prev_exposure_max, prev_exposure_max);
    } else if (cam->sc2336_para.exposure_val > prev_exposure_max) {
        (void)sc2336_write_exp_val_unlocked(dev, prev_exposure_max, prev_exposure_max);
    }
    return true;
}

/**
 * Adopt mixed/short @p hw_vts only when exposure already fits or a clamp write
 * succeeds. On clamp failure, restore @p prev_vts (recoverable). If restore
 * also fails, mark VTS unknown without leaving exposure_max < exposure_val.
 */
static void sc2336_adopt_hw_vts_or_recover_unlocked(esp_cam_sensor_device_t *dev,
        uint32_t hw_vts, uint16_t prev_vts, uint32_t prev_exposure_max)
{
    struct sc2336_cam *cam = (struct sc2336_cam *)dev->priv;
    const esp_cam_sensor_format_t *fmt = dev->cur_format;
    uint32_t exp_max = hw_vts - SC2336_EXP_MAX_OFFSET;

    if (sc2336_ensure_exposure_known_unlocked(dev, exp_max) != ESP_OK) {
        if (sc2336_restore_prev_vts_unlocked(dev, prev_vts, prev_exposure_max)) {
            ESP_LOGW(TAG, "VTS reclamp failed; restored previous VTS=0x%" PRIx16, prev_vts);
            return;
        }
        ESP_LOGW(TAG, "VTS write/readback/restore failed; drain uses VTS_MAX period");
        sc2336_set_unknown_vts_timing(cam, fmt);
        return;
    }

    if (cam->sc2336_para.exposure_val <= exp_max ||
            sc2336_write_exp_val_unlocked(dev, exp_max, exp_max) == ESP_OK) {
        sc2336_set_known_vts_timing(cam, fmt, hw_vts, exp_max);
        cam->sc2336_para.cur_fps = (uint16_t)sc2336_fps_from_vts(fmt, hw_vts);
        return;
    }

    if (sc2336_restore_prev_vts_unlocked(dev, prev_vts, prev_exposure_max)) {
        ESP_LOGW(TAG, "VTS reclamp failed; restored previous VTS=0x%" PRIx16, prev_vts);
        return;
    }

    ESP_LOGW(TAG, "VTS write/readback/restore failed; drain uses VTS_MAX period");
    /* Keep software cur_vts/exposure_max at previous known values; FPS get fails. */
    sc2336_set_unknown_vts_timing(cam, fmt);
}

/**
 * Confirm the live VTS window from hardware. Used when software timing is
 * unknown so a fallback shutter write cannot exceed the current frame.
 */
static esp_err_t sc2336_resync_vts_window_unlocked(esp_cam_sensor_device_t *dev)
{
    struct sc2336_cam *cam = (struct sc2336_cam *)dev->priv;
    const esp_cam_sensor_format_t *fmt = dev->cur_format;
    uint8_t vts_l = 0;
    uint8_t vts_h = 0;
    uint32_t hw_vts;

    if (sc2336_read(dev->sccb_handle, SC2336_REG_TOTAL_HEIGHT_L, &vts_l) != ESP_OK ||
            sc2336_read(dev->sccb_handle, SC2336_REG_TOTAL_HEIGHT_H, &vts_h) != ESP_OK) {
        return ESP_FAIL;
    }
    hw_vts = ((uint32_t)vts_h << 8) | vts_l;
    if (hw_vts < SC2336_EXP_MAX_OFFSET) {
        return ESP_ERR_INVALID_STATE;
    }
    sc2336_set_known_vts_timing(cam, fmt, hw_vts, hw_vts - SC2336_EXP_MAX_OFFSET);
    cam->sc2336_para.cur_fps = (uint16_t)sc2336_fps_from_vts(fmt, hw_vts);
    return ESP_OK;
}

/**
 * Confirm VTS before using exposure_max. Unknown timing first resyncs the live
 * window; a failed resync stays retryable and must not write the shutter.
 */
static esp_err_t sc2336_ensure_vts_known_unlocked(esp_cam_sensor_device_t *dev)
{
    struct sc2336_cam *cam = (struct sc2336_cam *)dev->priv;

    if (cam->sc2336_para.vts_known) {
        return ESP_OK;
    }
    if (sc2336_resync_vts_window_unlocked(dev) != ESP_OK) {
        return ESP_ERR_INVALID_STATE;
    }
    return ESP_OK;
}

/*
 * Notes:
 * Setting VTS and setting exposure time are mutually exclusive via exposure_mutex.
 * VTS may increase or decrease, but never below the format default VTS (max fps)
 * or above SC2336_VTS_MAX.
 * When shortening VTS (e.g. raising FPS), clamp exposure to the new max first;
 * if that write fails, do not commit the shorter VTS. exposure_max / cur_fps /
 * frame_time_us are updated only with the committed or resynced VTS.
 * When lengthening VTS, a fallback shutter write must stay inside the current
 * window; the longer ceiling is valid only after the new VTS commits.
 */
static esp_err_t sc2336_set_vts_unlocked(esp_cam_sensor_device_t *dev, uint32_t u32_val)
{
    esp_err_t ret;
    esp_err_t ret_l;
    esp_err_t ret_h;
    struct sc2336_cam *cam_sc2336 = (struct sc2336_cam *)dev->priv;
    uint16_t prev_vts;
    uint32_t prev_exposure_max;
    uint32_t safe_exposure_max;
    uint32_t value_buf = MAX(u32_val, dev->cur_format->isp_info->isp_v1_info.vts);
    value_buf = MIN(value_buf, SC2336_VTS_MAX);
    uint32_t new_exposure_max = value_buf - SC2336_EXP_MAX_OFFSET;

    ret = sc2336_ensure_vts_known_unlocked(dev);
    if (ret != ESP_OK) {
        return ret;
    }

    prev_vts = cam_sc2336->sc2336_para.cur_vts;
    prev_exposure_max = cam_sc2336->sc2336_para.exposure_max;
    /* Fallback / pre-clamp must fit the window that is still on the sensor. */
    safe_exposure_max = prev_exposure_max;
    if (new_exposure_max < safe_exposure_max) {
        safe_exposure_max = new_exposure_max;
    }

    /* Refresh a stale cache (failed readback after partial shutter write) before
     * deciding whether pre-clamp can be skipped. */
    ret = sc2336_ensure_exposure_known_unlocked(dev, safe_exposure_max);
    if (ret != ESP_OK) {
        return ret;
    }

    /* Keep exposure inside the live window, then inside a shorter target. */
    if (cam_sc2336->sc2336_para.exposure_val > safe_exposure_max) {
        ret = sc2336_write_exp_val_unlocked(dev, safe_exposure_max, safe_exposure_max);
        if (ret != ESP_OK) {
            return ret;
        }
    }

    ret_l = sc2336_write(dev->sccb_handle,
                         SC2336_REG_TOTAL_HEIGHT_L,
                         (value_buf & 0xff));
    ret_h = sc2336_write(dev->sccb_handle,
                         SC2336_REG_TOTAL_HEIGHT_H,
                         (value_buf >> 8));
    if (ret_l == ESP_OK && ret_h == ESP_OK) {
        sc2336_set_known_vts_timing(cam_sc2336, dev->cur_format, value_buf, new_exposure_max);
        ret = ESP_OK;
    } else {
        uint8_t vts_l = 0;
        uint8_t vts_h = 0;

        ret = (ret_l != ESP_OK) ? ret_l : ret_h;
        /* Either byte order can leave a shorter mixed VTS; prefer HW readback. */
        if (sc2336_read(dev->sccb_handle, SC2336_REG_TOTAL_HEIGHT_L, &vts_l) == ESP_OK &&
                sc2336_read(dev->sccb_handle, SC2336_REG_TOTAL_HEIGHT_H, &vts_h) == ESP_OK) {
            uint32_t hw_vts = ((uint32_t)vts_h << 8) | vts_l;

            if (hw_vts >= SC2336_EXP_MAX_OFFSET) {
                sc2336_adopt_hw_vts_or_recover_unlocked(dev, hw_vts, prev_vts, prev_exposure_max);
            } else if (!sc2336_restore_prev_vts_unlocked(dev, prev_vts, prev_exposure_max)) {
                ESP_LOGW(TAG, "VTS write/readback/restore failed; drain uses VTS_MAX period");
                sc2336_set_unknown_vts_timing(cam_sc2336, dev->cur_format);
            }
        } else if (!sc2336_restore_prev_vts_unlocked(dev, prev_vts, prev_exposure_max)) {
            ESP_LOGW(TAG, "VTS write/readback/restore failed; drain uses VTS_MAX period");
            sc2336_set_unknown_vts_timing(cam_sc2336, dev->cur_format);
        }
    }

    return ret;
}

/*
 * Bidirectional FPS adjust via VTS: raise or lower within
 * [hw_min_fps, cur_format->fps] (format.fps is the mode max).
 * On VTS failure, set_vts already synced timing from readback/restore/unknown.
 */
static esp_err_t sc2336_set_fps(esp_cam_sensor_device_t *dev, uint32_t u32_val)
{
    esp_err_t ret;
    struct sc2336_cam *cam_sc2336 = (struct sc2336_cam *)dev->priv;
    uint32_t hw_min;
    uint32_t value_buf;
    uint32_t target_vts;

    if (pthread_mutex_lock(&cam_sc2336->sc2336_para.exposure_mutex) != 0) {
        return ESP_ERR_INVALID_STATE;
    }

    if (!dev->cur_format || !dev->cur_format->isp_info) {
        pthread_mutex_unlock(&cam_sc2336->sc2336_para.exposure_mutex);
        return ESP_ERR_INVALID_STATE;
    }

    hw_min = sc2336_hw_min_fps(dev->cur_format);
    value_buf = MIN(u32_val, dev->cur_format->fps);
    value_buf = MAX(value_buf, hw_min);
    target_vts = sc2336_vts_from_fps(dev->cur_format, value_buf);
    if (target_vts == 0) {
        pthread_mutex_unlock(&cam_sc2336->sc2336_para.exposure_mutex);
        return ESP_ERR_INVALID_STATE;
    }

    ret = sc2336_set_vts_unlocked(dev, target_vts);
    if (ret == ESP_OK) {
        if (cam_sc2336->sc2336_para.cur_vts < target_vts) {
            cam_sc2336->sc2336_para.cur_fps =
                (uint16_t)sc2336_fps_from_vts(dev->cur_format, cam_sc2336->sc2336_para.cur_vts);
        } else {
            /* Nominal control value; ceil VTS keeps actual_fps <= request. */
            cam_sc2336->sc2336_para.cur_fps = (uint16_t)value_buf;
        }
    }

    if (pthread_mutex_unlock(&cam_sc2336->sc2336_para.exposure_mutex) != 0) {
        return ESP_ERR_INVALID_STATE;
    }
    return ret;
}

static esp_err_t sc2336_hw_reset(esp_cam_sensor_device_t *dev)
{
    if (dev->reset_pin >= 0) {
        gpio_set_level(dev->reset_pin, 0);
        delay_ms(10);
        gpio_set_level(dev->reset_pin, 1);
        delay_ms(10);
    }
    return ESP_OK;
}

static esp_err_t sc2336_soft_reset(esp_cam_sensor_device_t *dev)
{
    esp_err_t ret = sc2336_set_reg_bits(dev->sccb_handle, 0x0103, 0, 1, 0x01);
    delay_ms(5);
    return ret;
}

static esp_err_t sc2336_get_sensor_id(esp_cam_sensor_device_t *dev, esp_cam_sensor_id_t *id)
{
    esp_err_t ret = ESP_FAIL;
    uint8_t pid_h, pid_l;

    ret = sc2336_read(dev->sccb_handle, SC2336_REG_SENSOR_ID_H, &pid_h);
    if (ret != ESP_OK) {
        return ret;
    }
    ret = sc2336_read(dev->sccb_handle, SC2336_REG_SENSOR_ID_L, &pid_l);
    if (ret != ESP_OK) {
        return ret;
    }
    id->pid = (pid_h << 8) | pid_l;

    return ret;
}

static esp_err_t sc2336_set_stream(esp_cam_sensor_device_t *dev, int enable)
{
    esp_err_t ret = ESP_FAIL;
    ret = sc2336_write(dev->sccb_handle, SC2336_REG_SLEEP_MODE, enable ? 0x01 : 0x00);

    dev->stream_status = enable;
    ESP_LOGD(TAG, "Stream=%d", enable);
    return ret;
}

static esp_err_t sc2336_set_mirror(esp_cam_sensor_device_t *dev, int enable)
{
    return sc2336_set_reg_bits(dev->sccb_handle, 0x3221, 1, 2,  enable ? 0x03 : 0x00);
}

static esp_err_t sc2336_set_vflip(esp_cam_sensor_device_t *dev, int enable)
{
    return sc2336_set_reg_bits(dev->sccb_handle, 0x3221, 5, 2, enable ? 0x03 : 0x00);
}

static esp_err_t sc2336_set_exp_val(esp_cam_sensor_device_t *dev, uint32_t u32_val)
{
    esp_err_t ret;
    struct sc2336_cam *cam_sc2336 = (struct sc2336_cam *)dev->priv;

    if (pthread_mutex_lock(&cam_sc2336->sc2336_para.exposure_mutex) != 0) {
        return ESP_ERR_INVALID_STATE;
    }

    ret = sc2336_ensure_vts_known_unlocked(dev);
    if (ret == ESP_OK) {
        ret = sc2336_write_exp_val_unlocked(dev, u32_val, cam_sc2336->sc2336_para.exposure_max);
    }

    if (pthread_mutex_unlock(&cam_sc2336->sc2336_para.exposure_mutex) != 0) {
        return ESP_ERR_INVALID_STATE;
    }
    return ret;
}

static esp_err_t sc2336_set_total_gain_val(esp_cam_sensor_device_t *dev, uint32_t u32_val)
{
    esp_err_t ret;
    struct sc2336_cam *cam_sc2336 = (struct sc2336_cam *)dev->priv;
    u32_val = MIN(u32_val, s_limited_gain_index);

    ESP_LOGD(TAG, "dgain_fine %" PRIx8 ", dgain_coarse %" PRIx8 ", again_coarse %" PRIx8, sc2336_gain_map[u32_val].dgain_fine, sc2336_gain_map[u32_val].dgain_coarse, sc2336_gain_map[u32_val].analog_gain);
    ret = sc2336_write(dev->sccb_handle,
                       SC2336_REG_DIG_FINE_GAIN,
                       sc2336_gain_map[u32_val].dgain_fine);
    ret |= sc2336_write(dev->sccb_handle,
                        SC2336_REG_DIG_COARSE_GAIN,
                        sc2336_gain_map[u32_val].dgain_coarse);
    ret |= sc2336_write(dev->sccb_handle,
                        SC2336_REG_ANG_GAIN,
                        sc2336_gain_map[u32_val].analog_gain);
    if (ret == ESP_OK) {
        cam_sc2336->sc2336_para.gain_index = u32_val;
    }
    return ret;
}

static esp_err_t sc2336_query_para_desc(esp_cam_sensor_device_t *dev, esp_cam_sensor_param_desc_t *qdesc)
{
    esp_err_t ret = ESP_OK;
    struct sc2336_cam *cam_sc2336 = (struct sc2336_cam *)dev->priv;
    switch (qdesc->id) {
    case ESP_CAM_SENSOR_EXPOSURE_VAL:
    case ESP_CAM_SENSOR_EXPOSURE_US:
        if (pthread_mutex_lock(&cam_sc2336->sc2336_para.exposure_mutex) != 0) {
            return ESP_ERR_INVALID_STATE;
        }
        ret = sc2336_ensure_vts_known_unlocked(dev);
        if (ret != ESP_OK) {
            pthread_mutex_unlock(&cam_sc2336->sc2336_para.exposure_mutex);
            return ret;
        }
        if (qdesc->id == ESP_CAM_SENSOR_EXPOSURE_VAL) {
            qdesc->type = ESP_CAM_SENSOR_PARAM_TYPE_NUMBER;
            qdesc->number.minimum = s_sc2336_exp_min;
            qdesc->number.maximum = cam_sc2336->sc2336_para.exposure_max; // max = VTS-6 = height+vblank-6, so when update vblank, exposure_max must be updated
            qdesc->number.step = 1;
            qdesc->default_value = dev->cur_format->isp_info->isp_v1_info.exp_def;
        } else {
            qdesc->type = ESP_CAM_SENSOR_PARAM_TYPE_NUMBER;
            qdesc->number.minimum = MAX(0x01, EXPOSURE_SC2336_TO_V4L2(s_sc2336_exp_min, dev->cur_format)); // The minimum value must be greater than 1
            qdesc->number.maximum = EXPOSURE_SC2336_TO_V4L2(cam_sc2336->sc2336_para.exposure_max, dev->cur_format); // max = VTS-6 = height+vblank-6, so when update vblank, exposure_max must be updated
            qdesc->number.step = MAX(EXPOSURE_SC2336_TO_V4L2(0x01, dev->cur_format), 1);
            qdesc->default_value = EXPOSURE_SC2336_TO_V4L2((dev->cur_format->isp_info->isp_v1_info.exp_def), dev->cur_format);
        }
        pthread_mutex_unlock(&cam_sc2336->sc2336_para.exposure_mutex);
        break;
    case ESP_CAM_SENSOR_GAIN:
        qdesc->type = ESP_CAM_SENSOR_PARAM_TYPE_ENUMERATION;
        qdesc->enumeration.count = s_limited_gain_index;
        qdesc->enumeration.elements = sc2336_total_gain_val_map;
        qdesc->default_value = dev->cur_format->isp_info->isp_v1_info.gain_def; // gain index
        break;
    case ESP_CAM_SENSOR_GROUP_EXP_GAIN:
        qdesc->type = ESP_CAM_SENSOR_PARAM_TYPE_U8;
        qdesc->u8.size = sizeof(esp_cam_sensor_gh_exp_gain_t);
        break;
    case ESP_CAM_SENSOR_VFLIP:
    case ESP_CAM_SENSOR_HMIRROR:
        qdesc->type = ESP_CAM_SENSOR_PARAM_TYPE_NUMBER;
        qdesc->number.minimum = 0;
        qdesc->number.maximum = 1;
        qdesc->number.step = 1;
        qdesc->default_value = 0;
        break;
    case ESP_CAM_SENSOR_FPS:
        if (!dev->cur_format) {
            ret = ESP_ERR_INVALID_STATE;
            break;
        }
        qdesc->type = ESP_CAM_SENSOR_PARAM_TYPE_NUMBER;
        qdesc->number.minimum = sc2336_hw_min_fps(dev->cur_format);
        qdesc->number.maximum = dev->cur_format->fps;
        qdesc->number.step = 1;
        qdesc->default_value = dev->cur_format->fps;
        break;
    case ESP_CAM_SENSOR_FRAME_TIME_US:
        if (!dev->cur_format || !dev->cur_format->isp_info) {
            ret = ESP_ERR_INVALID_STATE;
            break;
        }
        qdesc->type = ESP_CAM_SENSOR_PARAM_TYPE_NUMBER;
        qdesc->number.minimum = sc2336_frame_time_us(dev->cur_format,
                                (uint32_t)dev->cur_format->isp_info->isp_v1_info.vts);
        qdesc->number.maximum = sc2336_frame_time_us(dev->cur_format, SC2336_VTS_MAX);
        qdesc->number.step = 1;
        qdesc->default_value = qdesc->number.minimum;
        break;
    case ESP_CAM_SENSOR_FULL_MAX_EXPOSURE_VAL: {
        uint32_t full_max = sc2336_full_max_exposure_val(dev->cur_format);

        if (full_max == 0) {
            ret = ESP_ERR_INVALID_STATE;
            break;
        }
        qdesc->type = ESP_CAM_SENSOR_PARAM_TYPE_NUMBER;
        qdesc->number.minimum = full_max;
        qdesc->number.maximum = full_max;
        qdesc->number.step = 1;
        qdesc->default_value = full_max;
        break;
    }
    default: {
        ESP_LOGD(TAG, "id=%"PRIx32" is not supported", qdesc->id);
        ret = ESP_ERR_INVALID_ARG;
        break;
    }
    }
    return ret;
}

static esp_err_t sc2336_get_para_value(esp_cam_sensor_device_t *dev, uint32_t id, void *arg, size_t size)
{
    esp_err_t ret = ESP_OK;
    struct sc2336_cam *cam_sc2336 = (struct sc2336_cam *)dev->priv;

    if (pthread_mutex_lock(&cam_sc2336->sc2336_para.exposure_mutex) != 0) {
        return ESP_ERR_INVALID_STATE;
    }

    switch (id) {
    case ESP_CAM_SENSOR_EXPOSURE_VAL: {
        *(uint32_t *)arg = cam_sc2336->sc2336_para.exposure_val;
        break;
    }
    case ESP_CAM_SENSOR_GAIN: {
        *(uint32_t *)arg = cam_sc2336->sc2336_para.gain_index;
        break;
    }
    case ESP_CAM_SENSOR_EXPOSURE_US: {
        uint32_t val = cam_sc2336->sc2336_para.exposure_val;
        *(uint32_t *)arg = EXPOSURE_SC2336_TO_V4L2(val, dev->cur_format);
        break;
    }
    case ESP_CAM_SENSOR_FPS: {
        /* Unknown VTS: do not report stale cur_fps as known (G_PARM must fail). */
        if (!cam_sc2336->sc2336_para.vts_known) {
            ret = ESP_ERR_INVALID_STATE;
            break;
        }
        *(uint32_t *)arg = cam_sc2336->sc2336_para.cur_fps;
        break;
    }
    case ESP_CAM_SENSOR_FRAME_TIME_US: {
        *(uint32_t *)arg = cam_sc2336->sc2336_para.frame_time_us;
        break;
    }
    case ESP_CAM_SENSOR_FULL_MAX_EXPOSURE_VAL: {
        uint32_t full_max = sc2336_full_max_exposure_val(dev->cur_format);

        if (full_max == 0) {
            ret = ESP_ERR_INVALID_STATE;
            break;
        }
        *(uint32_t *)arg = full_max;
        break;
    }
    default: {
        ret = ESP_ERR_NOT_SUPPORTED;
        break;
    }
    }

    if (pthread_mutex_unlock(&cam_sc2336->sc2336_para.exposure_mutex) != 0) {
        return ESP_ERR_INVALID_STATE;
    }
    return ret;
}

static esp_err_t sc2336_set_para_value(esp_cam_sensor_device_t *dev, uint32_t id, const void *arg, size_t size)
{
    esp_err_t ret = ESP_OK;

    switch (id) {
    case ESP_CAM_SENSOR_EXPOSURE_VAL: {
        uint32_t u32_val = *(uint32_t *)arg;
        ret = sc2336_set_exp_val(dev, u32_val);
        break;
    }
    case ESP_CAM_SENSOR_EXPOSURE_US: {
        uint32_t u32_val = *(uint32_t *)arg;
        uint32_t ori_exp = EXPOSURE_V4L2_TO_SC2336(u32_val, dev->cur_format);
        ret = sc2336_set_exp_val(dev, ori_exp);
        break;
    }
    case ESP_CAM_SENSOR_GAIN: {
        uint32_t u32_val = *(uint32_t *)arg;
        ret = sc2336_set_total_gain_val(dev, u32_val);
        break;
    }
    case ESP_CAM_SENSOR_GROUP_EXP_GAIN: {
        esp_cam_sensor_gh_exp_gain_t *value = (esp_cam_sensor_gh_exp_gain_t *)arg;
        uint32_t ori_exp = 0;
        if (value->exposure_us != 0) {
            ori_exp = EXPOSURE_V4L2_TO_SC2336(value->exposure_us, dev->cur_format);
        } else if (value->exposure_val != 0) {
            ori_exp = value->exposure_val;
        } else {
            ret = ESP_ERR_INVALID_ARG;
            break;
        }
        ret = sc2336_set_exp_val(dev, ori_exp);
        if (ret == ESP_OK) {
            ret = sc2336_set_total_gain_val(dev, value->gain_index);
        }
        break;
    }
    case ESP_CAM_SENSOR_VFLIP: {
        int *value = (int *)arg;
        ret = sc2336_set_vflip(dev, *value);
        break;
    }
    case ESP_CAM_SENSOR_HMIRROR: {
        int *value = (int *)arg;
        ret = sc2336_set_mirror(dev, *value);
        break;
    }
    case ESP_CAM_SENSOR_FPS: {
        uint32_t u32_val = *(uint32_t *)arg;
        ret = sc2336_set_fps(dev, u32_val);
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

static esp_err_t sc2336_query_support_formats(esp_cam_sensor_device_t *dev, esp_cam_sensor_format_array_t *formats)
{
    ESP_CAM_SENSOR_NULL_POINTER_CHECK(TAG, dev);
    ESP_CAM_SENSOR_NULL_POINTER_CHECK(TAG, formats);
#if CONFIG_SOC_MIPI_CSI_SUPPORTED
    if (dev->sensor_port == ESP_CAM_SENSOR_MIPI_CSI) {
        formats->count = ARRAY_SIZE(sc2336_format_info_mipi);
        formats->format_array = &sc2336_format_info_mipi[0];
    }
#endif
#if CONFIG_SOC_LCDCAM_CAM_SUPPORTED
    if (dev->sensor_port == ESP_CAM_SENSOR_DVP) {
        formats->count = ARRAY_SIZE(sc2336_format_info_dvp);
        formats->format_array = &sc2336_format_info_dvp[0];
    }
#endif
    return ESP_OK;
}

static esp_err_t sc2336_query_support_capability(esp_cam_sensor_device_t *dev, esp_cam_sensor_capability_t *sensor_cap)
{
    ESP_CAM_SENSOR_NULL_POINTER_CHECK(TAG, dev);
    ESP_CAM_SENSOR_NULL_POINTER_CHECK(TAG, sensor_cap);

    sensor_cap->fmt_raw = 1;
    return 0;
}

static esp_err_t sc2336_set_format(esp_cam_sensor_device_t *dev, const esp_cam_sensor_format_t *format)
{
    ESP_CAM_SENSOR_NULL_POINTER_CHECK(TAG, dev);
    struct sc2336_cam *cam_sc2336 = (struct sc2336_cam *)dev->priv;
    esp_err_t ret = ESP_OK;
    /* Depending on the interface type, an available configuration is automatically loaded.
    You can set the output format of the sensor without using query_format().*/
    if (format == NULL) {
#if CONFIG_SOC_MIPI_CSI_SUPPORTED
        if (dev->sensor_port == ESP_CAM_SENSOR_MIPI_CSI) {
            format = &sc2336_format_info_mipi[get_sc2336_mipi_actual_format_index()];
        }
#endif
#if CONFIG_SOC_LCDCAM_CAM_SUPPORTED
        if (dev->sensor_port == ESP_CAM_SENSOR_DVP) {
            format = &sc2336_format_info_dvp[get_sc2336_dvp_actual_format_index()];
        }
#endif
    }

    if (pthread_mutex_lock(&cam_sc2336->sc2336_para.exposure_mutex) != 0) {
        return ESP_ERR_INVALID_STATE;
    }

    ret = sc2336_write_array(dev->sccb_handle, (sc2336_reginfo_t *)format->regs);

    if (ret != ESP_OK) {
        pthread_mutex_unlock(&cam_sc2336->sc2336_para.exposure_mutex);
        ESP_LOGE(TAG, "Set format regs fail");
        return ESP_CAM_SENSOR_ERR_FAILED_SET_FORMAT;
    }

    dev->cur_format = format;
    // init para
    if (dev->cur_format->isp_info != NULL) {
        cam_sc2336->sc2336_para.exposure_val = dev->cur_format->isp_info->isp_v1_info.exp_def;
        cam_sc2336->sc2336_para.exposure_val_known = 1;
        cam_sc2336->sc2336_para.gain_index = dev->cur_format->isp_info->isp_v1_info.gain_def;
        cam_sc2336->sc2336_para.cur_vts = dev->cur_format->isp_info->isp_v1_info.vts;
        cam_sc2336->sc2336_para.exposure_max = cam_sc2336->sc2336_para.cur_vts - SC2336_EXP_MAX_OFFSET;
        cam_sc2336->sc2336_para.cur_fps = dev->cur_format->fps;
        sc2336_set_known_vts_timing(cam_sc2336, dev->cur_format, cam_sc2336->sc2336_para.cur_vts,
                                    cam_sc2336->sc2336_para.exposure_max);
    } else {
        cam_sc2336->sc2336_para.exposure_val = 0;
        cam_sc2336->sc2336_para.exposure_val_known = 0;
        cam_sc2336->sc2336_para.gain_index = 0;
        cam_sc2336->sc2336_para.cur_vts = 0;
        cam_sc2336->sc2336_para.exposure_max = 0;
        cam_sc2336->sc2336_para.cur_fps = dev->cur_format->fps;
        cam_sc2336->sc2336_para.vts_known = 0;
        cam_sc2336->sc2336_para.frame_time_us = 0;
    }

    if (pthread_mutex_unlock(&cam_sc2336->sc2336_para.exposure_mutex) != 0) {
        return ESP_ERR_INVALID_STATE;
    }
    return ret;
}

static esp_err_t sc2336_get_format(esp_cam_sensor_device_t *dev, esp_cam_sensor_format_t *format)
{
    ESP_CAM_SENSOR_NULL_POINTER_CHECK(TAG, dev);
    ESP_CAM_SENSOR_NULL_POINTER_CHECK(TAG, format);

    esp_err_t ret = ESP_FAIL;

    if (dev->cur_format != NULL) {
        memcpy(format, dev->cur_format, sizeof(esp_cam_sensor_format_t));
        ret = ESP_OK;
    }
    return ret;
}

static esp_err_t sc2336_priv_ioctl(esp_cam_sensor_device_t *dev, uint32_t cmd, void *arg)
{
    esp_err_t ret = ESP_OK;
    uint8_t regval;
    esp_cam_sensor_reg_val_t *sensor_reg;
    SC2336_IO_MUX_LOCK(mux);

    switch (cmd) {
    case ESP_CAM_SENSOR_IOC_HW_RESET:
        ret = sc2336_hw_reset(dev);
        break;
    case ESP_CAM_SENSOR_IOC_SW_RESET:
        ret = sc2336_soft_reset(dev);
        break;
    case ESP_CAM_SENSOR_IOC_S_REG:
        sensor_reg = (esp_cam_sensor_reg_val_t *)arg;
        ret = sc2336_write(dev->sccb_handle, sensor_reg->regaddr, sensor_reg->value);
        break;
    case ESP_CAM_SENSOR_IOC_S_STREAM:
        ret = sc2336_set_stream(dev, *(int *)arg);
        break;
    case ESP_CAM_SENSOR_IOC_S_TEST_PATTERN:
        ret = sc2336_set_test_pattern(dev, *(int *)arg);
        break;
    case ESP_CAM_SENSOR_IOC_G_REG:
        sensor_reg = (esp_cam_sensor_reg_val_t *)arg;
        ret = sc2336_read(dev->sccb_handle, sensor_reg->regaddr, &regval);
        if (ret == ESP_OK) {
            sensor_reg->value = regval;
        }
        break;
    case ESP_CAM_SENSOR_IOC_G_CHIP_ID:
        ret = sc2336_get_sensor_id(dev, arg);
        break;
    default:
        break;
    }

    SC2336_IO_MUX_UNLOCK(mux);
    return ret;
}

static esp_err_t sc2336_power_on(esp_cam_sensor_device_t *dev)
{
    esp_err_t ret = ESP_OK;

    if (dev->xclk_pin >= 0) {
        SC2336_ENABLE_OUT_XCLK(dev->xclk_pin, dev->xclk_freq_hz);
    }

    if (dev->pwdn_pin >= 0) {
        gpio_config_t conf = { 0 };
        conf.pin_bit_mask = 1LL << dev->pwdn_pin;
        conf.mode = GPIO_MODE_OUTPUT;
        gpio_config(&conf);

        // carefully, logic is inverted compared to reset pin
        gpio_set_level(dev->pwdn_pin, 1);
        delay_ms(10);
        gpio_set_level(dev->pwdn_pin, 0);
        delay_ms(10);
    }

    if (dev->reset_pin >= 0) {
        gpio_config_t conf = { 0 };
        conf.pin_bit_mask = 1LL << dev->reset_pin;
        conf.mode = GPIO_MODE_OUTPUT;
        gpio_config(&conf);

        gpio_set_level(dev->reset_pin, 0);
        delay_ms(10);
        gpio_set_level(dev->reset_pin, 1);
        delay_ms(10);
    }

    return ret;
}

static esp_err_t sc2336_power_off(esp_cam_sensor_device_t *dev)
{
    esp_err_t ret = ESP_OK;

    if (dev->xclk_pin >= 0) {
        SC2336_DISABLE_OUT_XCLK(dev->xclk_pin);
    }

    if (dev->pwdn_pin >= 0) {
        gpio_set_level(dev->pwdn_pin, 0);
        delay_ms(10);
        gpio_set_level(dev->pwdn_pin, 1);
        delay_ms(10);
    }

    if (dev->reset_pin >= 0) {
        gpio_set_level(dev->reset_pin, 1);
        delay_ms(10);
        gpio_set_level(dev->reset_pin, 0);
        delay_ms(10);
    }

    return ret;
}

static esp_err_t sc2336_delete(esp_cam_sensor_device_t *dev)
{
    ESP_LOGD(TAG, "del sc2336 (%p)", dev);
    if (dev) {
        if (dev->priv) {
            struct sc2336_cam *cam_sc2336 = (struct sc2336_cam *)dev->priv;
            pthread_mutex_destroy(&cam_sc2336->sc2336_para.exposure_mutex);
            free(dev->priv);
            dev->priv = NULL;
        }
        free(dev);
        dev = NULL;
    }

    return ESP_OK;
}

static const esp_cam_sensor_ops_t sc2336_ops = {
    .query_para_desc = sc2336_query_para_desc,
    .get_para_value = sc2336_get_para_value,
    .set_para_value = sc2336_set_para_value,
    .query_support_formats = sc2336_query_support_formats,
    .query_support_capability = sc2336_query_support_capability,
    .set_format = sc2336_set_format,
    .get_format = sc2336_get_format,
    .priv_ioctl = sc2336_priv_ioctl,
    .del = sc2336_delete
};

esp_cam_sensor_device_t *sc2336_detect(esp_cam_sensor_config_t *config)
{
    esp_cam_sensor_device_t *dev = NULL;
    struct sc2336_cam *cam_sc2336;
    s_limited_gain_index = ARRAY_SIZE(sc2336_total_gain_val_map);
    if (config == NULL) {
        return NULL;
    }

    dev = calloc(1, sizeof(esp_cam_sensor_device_t));
    if (dev == NULL) {
        ESP_LOGE(TAG, "No memory for camera");
        return NULL;
    }

    cam_sc2336 = heap_caps_calloc(1, sizeof(struct sc2336_cam), MALLOC_CAP_DEFAULT);
    if (!cam_sc2336) {
        ESP_LOGE(TAG, "failed to calloc cam");
        free(dev);
        return NULL;
    }

    if (pthread_mutex_init(&cam_sc2336->sc2336_para.exposure_mutex, NULL) != 0) {
        ESP_LOGE(TAG, "failed to init exposure mutex");
        free(cam_sc2336);
        free(dev);
        return NULL;
    }

    dev->name = (char *)SC2336_SENSOR_NAME;
    dev->sccb_handle = config->sccb_handle;
    dev->xclk_pin = config->xclk_pin;
    dev->reset_pin = config->reset_pin;
    dev->pwdn_pin = config->pwdn_pin;
    dev->sensor_port = config->sensor_port;
    dev->ops = &sc2336_ops;
    dev->priv = cam_sc2336;
    for (size_t i = 0; i < ARRAY_SIZE(sc2336_total_gain_val_map); i++) {
        if (sc2336_total_gain_val_map[i] > s_limited_gain) {
            s_limited_gain_index = i - 1;
            break;
        }
    }
#if CONFIG_SOC_MIPI_CSI_SUPPORTED
    if (config->sensor_port == ESP_CAM_SENSOR_MIPI_CSI) {
        dev->cur_format = &sc2336_format_info_mipi[get_sc2336_mipi_actual_format_index()];
    }
#endif
#if CONFIG_SOC_LCDCAM_CAM_SUPPORTED
    if (config->sensor_port == ESP_CAM_SENSOR_DVP) {
        dev->cur_format = &sc2336_format_info_dvp[get_sc2336_dvp_actual_format_index()];
    }
#endif
    /* Init para from default format so query/set before set_format is valid. */
    if (dev->cur_format != NULL && dev->cur_format->isp_info != NULL) {
        cam_sc2336->sc2336_para.exposure_val = dev->cur_format->isp_info->isp_v1_info.exp_def;
        cam_sc2336->sc2336_para.exposure_val_known = 1;
        cam_sc2336->sc2336_para.gain_index = dev->cur_format->isp_info->isp_v1_info.gain_def;
        cam_sc2336->sc2336_para.cur_vts = dev->cur_format->isp_info->isp_v1_info.vts;
        cam_sc2336->sc2336_para.exposure_max = cam_sc2336->sc2336_para.cur_vts - SC2336_EXP_MAX_OFFSET;
        cam_sc2336->sc2336_para.cur_fps = dev->cur_format->fps;
        sc2336_set_known_vts_timing(cam_sc2336, dev->cur_format, cam_sc2336->sc2336_para.cur_vts,
                                    cam_sc2336->sc2336_para.exposure_max);
    }

    // Configure sensor power, clock, and SCCB port
    if (sc2336_power_on(dev) != ESP_OK) {
        ESP_LOGE(TAG, "Camera power on failed");
        goto err_free_handler;
    }

    if (sc2336_get_sensor_id(dev, &dev->id) != ESP_OK) {
        ESP_LOGE(TAG, "Get sensor ID failed");
        goto err_free_handler;
    } else if (dev->id.pid != SC2336_PID) {
        ESP_LOGE(TAG, "Camera sensor is not SC2336, PID=0x%x", dev->id.pid);
        goto err_free_handler;
    }
    ESP_LOGI(TAG, "Detected Camera sensor PID=0x%x", dev->id.pid);

    return dev;

err_free_handler:
    sc2336_power_off(dev);
    pthread_mutex_destroy(&cam_sc2336->sc2336_para.exposure_mutex);
    free(dev->priv);
    free(dev);

    return NULL;
}

#if CONFIG_CAMERA_SC2336_AUTO_DETECT_MIPI_INTERFACE_SENSOR
ESP_CAM_SENSOR_DETECT_FN(sc2336_detect, ESP_CAM_SENSOR_MIPI_CSI, SC2336_SCCB_ADDR)
{
    ((esp_cam_sensor_config_t *)config)->sensor_port = ESP_CAM_SENSOR_MIPI_CSI;
    return sc2336_detect(config);
}
#endif

#if CONFIG_CAMERA_SC2336_AUTO_DETECT_DVP_INTERFACE_SENSOR
ESP_CAM_SENSOR_DETECT_FN(sc2336_detect, ESP_CAM_SENSOR_DVP, SC2336_SCCB_ADDR)
{
    ((esp_cam_sensor_config_t *)config)->sensor_port = ESP_CAM_SENSOR_DVP;
    return sc2336_detect(config);
}
#endif
