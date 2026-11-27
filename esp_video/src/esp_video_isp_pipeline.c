/*
 * SPDX-FileCopyrightText: 2024-2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: ESPRESSIF MIT
 */

// #undef LOG_LOCAL_LEVEL
// #define LOG_LOCAL_LEVEL ESP_LOG_DEBUG

#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/param.h>
#include <sys/errno.h>
#include <sys/lock.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_check.h"

#include "linux/videodev2.h"
#include "esp_video_pipeline_isp.h"
#include "esp_video_ioctl.h"
#include "esp_video_isp_ioctl.h"
#include "esp_video.h"
#include "esp_video_device_internal.h"
#include "esp_video_device_common.h"
#include "esp_video_isp_pipeline.h"
#include "esp_ipa.h"
#include "esp_cam_sensor.h"

#define ISP_METADATA_BUFFER_COUNT   2
#define ISP_TASK_PRIORITY           11
#define ISP_TASK_STACK_SIZE         4096
#define ISP_TASK_NAME               "isp_task"

#define UNUSED(x)                   (void)(x)

#define TLINE_NS_UNIT               1000
#define REG_TO_US(reg, isp)         ((uint32_t)((uint64_t)(reg) * (uint64_t)(isp)->sensor_tline_ns / TLINE_NS_UNIT))

#if CONFIG_ESP_VIDEO_ENABLE_LED_SUPPORT && CONFIG_ESP_IPA_WL_ALGORITHM
#define ISP_PIPELINE_CONTROL_WL_LED 1
#endif

typedef struct esp_video_isp {
    int isp_fd;
    esp_video_isp_stats_t *isp_stats[ISP_METADATA_BUFFER_COUNT];

    esp_ipa_stats_t ipa_stats;
    esp_ipa_metadata_t metadata;

    int cam_fd;
    struct esp_video *cam_video; /*!< Bound camera; format/FPS notifies from other devices are ignored */

    esp_ipa_pipeline_handle_t ipa_pipeline;

    esp_ipa_sensor_t sensor;
#if CONFIG_ESP_IPA_AF_ALGORITHM
    /* Focus information for IPA */
    esp_ipa_sensor_focus_t focus_info;
#endif

    int32_t prev_gain_index;
    uint32_t sensor_stats_seq;

    uint32_t prev_exposure_val;
    uint32_t sensor_tline_ns;

    struct {
        uint8_t gain        : 1;
        uint8_t exposure    : 1;
        uint8_t stats       : 1;
        uint8_t awb         : 1;
        uint8_t group       : 1;
        uint8_t ae_level    : 1;
        uint8_t af_stime    : 1;
        uint8_t focus       : 1; /*!< Real V4L2_CID_FOCUS_ABSOLUTE motor present */
        uint8_t ir_led      : 1;
    } sensor_attr;

    TaskHandle_t task_handler;
#if CONFIG_ISP_PIPELINE_CONTROLLER_TASK_STACK_USE_PSRAM
    StaticTask_t *task_ptr;
    StackType_t *task_stack_ptr;
#endif

    /**
     * ISP statistics queue, this queue is used to store the ISP statistics data
     */
    QueueHandle_t isp_stats_queue;
    /**
     * Whether the ISP statistics queue is receiving data by the application layer
     */
    bool isp_stats_queue_is_receiving;

    /** Last consumed per-source hardware FPS counters (VIDIOC_S_PARM). */
    esp_video_hw_fps_seq_t hw_fps_sync;
    /** Last consumed sensor-format generation (S_SENSOR_FMT). */
    uint32_t format_sync_gen;
    /** Number of ESP_IPA_AGC_S_RESET_SLOW_SHUTTER requests sent by this pipeline. */
    uint32_t slow_shutter_reset_count;

    /**
     * Last sensor mode used to resolve full_max_exposure. Resolution / format /
     * port / mode fps alone are not enough: SC2336 RAW10 1080p@25 1-lane vs
     * 2-lane share those five fields but differ in pclk/hts (and lane_num).
     */
    struct {
        uint16_t width;
        uint16_t height;
        uint8_t format;
        uint8_t port;
        uint8_t fps;
        uint8_t lane_num;   /*!< MIPI data lanes; 0 when not MIPI / unknown */
        uint8_t valid;
        uint32_t pclk;      /*!< From isp_info; 0 if absent */
        uint32_t hts;       /*!< From isp_info; 0 if absent */
    } sensor_mode;
} esp_video_isp_t;

typedef enum {
    ISP_HW_FPS_EVT_APP = 0,    /*!< Application VIDIOC_S_PARM */
    ISP_HW_FPS_EVT_IPA = 1,    /*!< AGC-requested VIDIOC_S_PARM */
    ISP_HW_FPS_EVT_STALE = 2,  /*!< Failed S_PARM; timing may have changed */
} esp_video_isp_hw_fps_evt_t;

static const char *TAG = "ISP";
static esp_video_isp_t *s_esp_video_isp;
static _lock_t s_isp_lock;
#if ESP_VIDEO_FPS_CTRL_HW_ENABLED
/** ISP task that is inside an AGC VIDIOC_S_PARM; NULL when idle. */
static void *s_ipa_sparm_task;
#if CONFIG_ESP_VIDEO_TEST_HOOKS
static bool s_test_ipa_sparm_stall_armed;
static bool s_test_ipa_sparm_stall_reached;
static bool s_test_ipa_sparm_stall_release;
static bool s_test_hw_fps_publish_stall_armed;
static bool s_test_hw_fps_publish_stall_reached;
static bool s_test_hw_fps_publish_stall_release;
static bool s_test_hw_fps_snapshot_waiting;
static bool s_test_ipa_hw_write_stall_armed;
static bool s_test_ipa_hw_write_stall_reached;
static bool s_test_ipa_hw_write_stall_release;
#endif
#endif

static esp_video_device_common_t *isp_cam_common(const esp_video_isp_t *isp)
{
    if (!isp || !isp->cam_video) {
        return NULL;
    }

    return VIDEO_DEVICE_COMMON(isp->cam_video);
}

static bool isp_cam_uses_hw_fps(const esp_video_isp_t *isp)
{
#if ESP_VIDEO_FPS_CTRL_HW_ENABLED && ESP_VIDEO_FPS_CTRL_SW_ENABLED
    esp_video_device_common_t *common = isp_cam_common(isp);

    return common && common->fps_ctrl_mode == ESP_VIDEO_FPS_CTRL_HW_SENSOR;
#elif ESP_VIDEO_FPS_CTRL_HW_ENABLED
    UNUSED(isp);
    return true;
#else
    UNUSED(isp);
    return false;
#endif
}

static const esp_ipa_sensor_t *isp_ipa_sensor_view(const esp_video_isp_t *isp, esp_ipa_sensor_t *scratch)
{
    if (!isp_cam_uses_hw_fps(isp)) {
        *scratch = isp->sensor;
        /* Software frame skip cannot change sensor VTS. Hide FPS from IPA so
         * slow_shutter stays idle while isp->sensor retains the mode output rate. */
        scratch->cur_fps = 0;
        scratch->max_fps = 0;
        return scratch;
    }
    UNUSED(scratch);
    return &isp->sensor;
}

static uint32_t isp_cam_format_gen(const esp_video_isp_t *isp)
{
    esp_video_device_common_t *common = isp_cam_common(isp);

    if (!common) {
        return 0;
    }

    return __atomic_load_n(&common->format_gen, __ATOMIC_ACQUIRE);
}

static void isp_cam_hw_fps_snapshot(const esp_video_isp_t *isp, esp_video_hw_fps_seq_t *snap)
{
    esp_video_device_common_t *common = isp_cam_common(isp);

    if (!common || !isp->cam_video || !isp->cam_video->mutex) {
        memset(snap, 0, sizeof(*snap));
        return;
    }

    /* Copy per-source counters under the camera mutex so snapshots stay
     * serialized with VIDIOC_S_PARM hardware writes and publishes. */
#if ESP_VIDEO_FPS_CTRL_HW_ENABLED && CONFIG_ESP_VIDEO_TEST_HOOKS
    /* POSIX tests observe this wait without taking s_isp_lock or the camera mutex. */
    __atomic_store_n(&s_test_hw_fps_snapshot_waiting, true, __ATOMIC_RELEASE);
#endif
    xSemaphoreTake(isp->cam_video->mutex, portMAX_DELAY);
    *snap = common->hw_fps_seq;
    xSemaphoreGive(isp->cam_video->mutex);
#if ESP_VIDEO_FPS_CTRL_HW_ENABLED && CONFIG_ESP_VIDEO_TEST_HOOKS
    __atomic_store_n(&s_test_hw_fps_snapshot_waiting, false, __ATOMIC_RELEASE);
#endif
}

static esp_err_t isp_pipeline_set_statistics_window(esp_video_isp_t *isp, uint32_t target_windows, uint32_t left, uint32_t top, uint32_t width, uint32_t height);
static esp_err_t refresh_sensor_exposure_and_fps(int fd, esp_video_isp_t *isp, bool apply_default);
static esp_err_t config_cam_sensor(int fd, esp_video_isp_t *isp, bool apply_default);

/**
 * @brief Print ISP statistics data
 *
 * @param stats ISP statistics pointer.
 *
 * @return None
 */
static void print_stats_info(const esp_ipa_stats_t *stats)
{
#if LOG_LOCAL_LEVEL >= ESP_LOG_DEBUG
    ESP_LOGD(TAG, "");
    ESP_LOGD(TAG, "Sequence: %llu", stats->seq);

    if (stats->flags & IPA_STATS_FLAGS_AWB) {
        ESP_LOGD(TAG, "Auto white balance:");
        for (int i = 0; i < ISP_AWB_REGIONS; i++) {
            const esp_ipa_stats_awb_t *awb_stats = &stats->awb_stats[i];

            ESP_LOGD(TAG, "  region:      %d", i);
            ESP_LOGD(TAG, "    counted:   %"PRIu32, awb_stats->counted);
            ESP_LOGD(TAG, "    sum_r:     %"PRIu32, awb_stats->sum_r);
            ESP_LOGD(TAG, "    sum_g:     %"PRIu32, awb_stats->sum_g);
            ESP_LOGD(TAG, "    sum_b:     %"PRIu32, awb_stats->sum_b);
        }
    }

    if (stats->flags & IPA_STATS_FLAGS_AE) {
        const esp_ipa_stats_ae_t *ae_stats = stats->ae_stats;

        ESP_LOGD(TAG, "Auto exposure:");
        for (int i = 0; i < ISP_AE_BLOCK_X_NUM; i++) {
            char print_buf[ISP_AE_BLOCK_X_NUM * 6];
            uint32_t offset = 0;

            for (int j = 0; j < ISP_AE_BLOCK_Y_NUM; j++) {
                int ret;

                ret = snprintf(print_buf + offset, sizeof(print_buf) - offset, " %3"PRIu32,
                               ae_stats[i * ISP_AE_BLOCK_Y_NUM + j].luminance);
                assert(ret > 0);
                offset += ret;
            }
            ESP_LOGD(TAG, "  [%s ]", print_buf);
        }
    }

    if (stats->flags & IPA_STATS_FLAGS_HIST) {
        const esp_ipa_stats_hist_t *hist_stats = stats->hist_stats;

        ESP_LOGD(TAG, "Histogram:");
        for (int i = 0; i < ISP_HIST_SEGMENT_NUMS; i++) {
            ESP_LOGD(TAG, "  %2d: %6"PRIu32, i, hist_stats[i].value);
        }
    }

    if (stats->flags & IPA_STATS_FLAGS_SHARPEN) {
        ESP_LOGD(TAG, "Sharpen high frequency pixel maximum value: %d", stats->sharpen_stats.value);
    }

    if (stats->flags & IPA_STATS_FLAGS_AF) {
        const esp_ipa_stats_af_t *af_stats = stats->af_stats;

        ESP_LOGD(TAG, "AF:");
        for (int i = 0; i < ISP_AF_WINDOW_NUM; i++) {
            ESP_LOGD(TAG, "  definition[%2d]: %"PRIu32, i, af_stats[i].definition);
            ESP_LOGD(TAG, "  luminance[%2d]:  %"PRIu32, i, af_stats[i].luminance);
        }
    }

    ESP_LOGD(TAG, "");
#endif
}

/**
 * @brief Print video device information.
 *
 * @param fd video device file description
 *
 * @return None
 */
static void print_dev_info(int fd)
{
#if LOG_LOCAL_LEVEL >= ESP_LOG_DEBUG
    struct v4l2_capability capability;

    if (ioctl(fd, VIDIOC_QUERYCAP, &capability)) {
        ESP_LOGE(TAG, "failed to get capability");
        return;
    }

    ESP_LOGD(TAG, "version: %d.%d.%d", (uint16_t)(capability.version >> 16),
             (uint8_t)(capability.version >> 8),
             (uint8_t)capability.version);
    ESP_LOGD(TAG, "driver:  %s", capability.driver);
    ESP_LOGD(TAG, "card:    %s", capability.card);
    ESP_LOGD(TAG, "bus:     %s", capability.bus_info);
    ESP_LOGD(TAG, "capabilities:");
    if (capability.capabilities & V4L2_CAP_VIDEO_CAPTURE) {
        ESP_LOGD(TAG, "\tVIDEO_CAPTURE");
    }
    if (capability.capabilities & V4L2_CAP_READWRITE) {
        ESP_LOGD(TAG, "\tREADWRITE");
    }
    if (capability.capabilities & V4L2_CAP_ASYNCIO) {
        ESP_LOGD(TAG, "\tASYNCIO");
    }
    if (capability.capabilities & V4L2_CAP_STREAMING) {
        ESP_LOGD(TAG, "\tSTREAMING");
    }
    if (capability.capabilities & V4L2_CAP_META_OUTPUT) {
        ESP_LOGD(TAG, "\tMETA_OUTPUT");
    }
    if (capability.capabilities & V4L2_CAP_DEVICE_CAPS) {
        ESP_LOGD(TAG, "device capabilities:");
        if (capability.device_caps & V4L2_CAP_VIDEO_CAPTURE) {
            ESP_LOGD(TAG, "\tVIDEO_CAPTURE");
        }
        if (capability.device_caps & V4L2_CAP_READWRITE) {
            ESP_LOGD(TAG, "\tREADWRITE");
        }
        if (capability.device_caps & V4L2_CAP_ASYNCIO) {
            ESP_LOGD(TAG, "\tASYNCIO");
        }
        if (capability.device_caps & V4L2_CAP_STREAMING) {
            ESP_LOGD(TAG, "\tSTREAMING");
        }
        if (capability.device_caps & V4L2_CAP_META_OUTPUT) {
            ESP_LOGD(TAG, "\tMETA_OUTPUT");
        }
    }
#endif
}

static void config_white_balance(esp_video_isp_t *isp, esp_ipa_metadata_t *metadata)
{
    struct v4l2_ext_controls controls;
    struct v4l2_ext_control control[1];
    bool rc = metadata->flags & IPA_METADATA_FLAGS_RG;
    bool bg = metadata->flags & IPA_METADATA_FLAGS_BG;

    if (rc && bg) {
        esp_video_isp_wb_t wb = {
            .enable = true,
            .red_gain = metadata->red_gain,
            .blue_gain = metadata->blue_gain
        };

        controls.ctrl_class = V4L2_CTRL_CLASS_USER;
        controls.count      = 1;
        controls.controls   = control;
        control[0].id       = V4L2_CID_USER_ESP_ISP_WB;
        control[0].p_u8     = (uint8_t *)&wb;
        if (ioctl(isp->isp_fd, VIDIOC_S_EXT_CTRLS, &controls) != 0) {
            ESP_LOGE(TAG, "failed to set white balance");
        }
    } else if (rc) {
        controls.ctrl_class = V4L2_CTRL_CLASS_USER;
        controls.count      = 1;
        controls.controls   = control;
        control[0].id       = V4L2_CID_RED_BALANCE;
        control[0].value    = metadata->red_gain * V4L2_CID_RED_BALANCE_DEN;
        if (ioctl(isp->isp_fd, VIDIOC_S_EXT_CTRLS, &controls) != 0) {
            ESP_LOGE(TAG, "failed to set red balance");
        }
    } else if (bg) {
        controls.ctrl_class = V4L2_CTRL_CLASS_USER;
        controls.count      = 1;
        controls.controls   = control;
        control[0].id       = V4L2_CID_BLUE_BALANCE;
        control[0].value    = metadata->blue_gain * V4L2_CID_BLUE_BALANCE_DEN;
        if (ioctl(isp->isp_fd, VIDIOC_S_EXT_CTRLS, &controls) != 0) {
            ESP_LOGE(TAG, "failed to set blue balance");
        }
    }
}

static void config_bayer_filter(esp_video_isp_t *isp, esp_ipa_metadata_t *metadata)
{
    struct v4l2_ext_controls controls;
    struct v4l2_ext_control control[1];
    esp_video_isp_bf_t bf;

    if (metadata->flags & IPA_METADATA_FLAGS_BF) {
        bf.enable = true;
        bf.level = metadata->bf.level;
        for (int i = 0; i < ISP_BF_TEMPLATE_X_NUMS; i++) {
            for (int j = 0; j < ISP_BF_TEMPLATE_Y_NUMS; j++) {
                bf.matrix[i][j] = metadata->bf.matrix[i][j];
            }
        }

        controls.ctrl_class = V4L2_CID_USER_CLASS;
        controls.count      = 1;
        controls.controls   = control;
        control[0].id       = V4L2_CID_USER_ESP_ISP_BF;
        control[0].p_u8     = (uint8_t *)&bf;
        if (ioctl(isp->isp_fd, VIDIOC_S_EXT_CTRLS, &controls) != 0) {
            ESP_LOGE(TAG, "failed to set bayer filter");
        }
    }
}

static void config_demosaic(esp_video_isp_t *isp, esp_ipa_metadata_t *metadata)
{
    struct v4l2_ext_controls controls;
    struct v4l2_ext_control control[1];
    esp_video_isp_demosaic_t demosaic;

    if (metadata->flags & IPA_METADATA_FLAGS_DM) {
        demosaic.enable = true;
        demosaic.gradient_ratio = metadata->demosaic.gradient_ratio;

        controls.ctrl_class = V4L2_CID_USER_CLASS;
        controls.count      = 1;
        controls.controls   = control;
        control[0].id       = V4L2_CID_USER_ESP_ISP_DEMOSAIC;
        control[0].p_u8     = (uint8_t *)&demosaic;
        if (ioctl(isp->isp_fd, VIDIOC_S_EXT_CTRLS, &controls) != 0) {
            ESP_LOGE(TAG, "failed to set demosaic");
        }
    }
}

static void config_sharpen(esp_video_isp_t *isp, esp_ipa_metadata_t *metadata)
{
    struct v4l2_ext_controls controls;
    struct v4l2_ext_control control[1];
    esp_video_isp_sharpen_t sharpen;

    if (metadata->flags & IPA_METADATA_FLAGS_SH) {
        sharpen.enable = true;
        sharpen.h_thresh = metadata->sharpen.h_thresh;
        sharpen.l_thresh = metadata->sharpen.l_thresh;
        sharpen.h_coeff = metadata->sharpen.h_coeff;
        sharpen.m_coeff = metadata->sharpen.m_coeff;
        for (int i = 0; i < ISP_SHARPEN_TEMPLATE_X_NUMS; i++) {
            for (int j = 0; j < ISP_SHARPEN_TEMPLATE_Y_NUMS; j++) {
                sharpen.matrix[i][j] = metadata->sharpen.matrix[i][j];
            }
        }

        controls.ctrl_class = V4L2_CID_USER_CLASS;
        controls.count      = 1;
        controls.controls   = control;
        control[0].id       = V4L2_CID_USER_ESP_ISP_SHARPEN;
        control[0].p_u8     = (uint8_t *)&sharpen;
        if (ioctl(isp->isp_fd, VIDIOC_S_EXT_CTRLS, &controls) != 0) {
            ESP_LOGE(TAG, "failed to set sharpen");
        }
    }
}

static void config_gamma(esp_video_isp_t *isp, esp_ipa_metadata_t *metadata)
{
    if (metadata->flags & IPA_METADATA_FLAGS_GAMMA) {
        struct v4l2_ext_controls controls;
        struct v4l2_ext_control control[1];
        esp_video_isp_gamma_ext_t gamma = {0};
        esp_ipa_gamma_t *ipa_gamma = &metadata->gamma;

        gamma.enable = true;
        if (ipa_gamma->flags & IPA_GAMMA_FLAGS_RED) {
            for (int i = 0; i < ISP_GAMMA_CURVE_POINTS_NUM; i++) {
                gamma.red_points[i].x = ipa_gamma->red.x[i];
                gamma.red_points[i].y = ipa_gamma->red.y[i];
            }
            gamma.flags |= ESP_VIDEO_ISP_GAMMA_EXT_FLAG_RED;
        }
        if (ipa_gamma->flags & IPA_GAMMA_FLAGS_GREEN) {
            for (int i = 0; i < ISP_GAMMA_CURVE_POINTS_NUM; i++) {
                gamma.green_points[i].x = ipa_gamma->green.x[i];
                gamma.green_points[i].y = ipa_gamma->green.y[i];
            }
            gamma.flags |= ESP_VIDEO_ISP_GAMMA_EXT_FLAG_GREEN;
        }
        if (ipa_gamma->flags & IPA_GAMMA_FLAGS_BLUE) {
            for (int i = 0; i < ISP_GAMMA_CURVE_POINTS_NUM; i++) {
                gamma.blue_points[i].x = ipa_gamma->blue.x[i];
                gamma.blue_points[i].y = ipa_gamma->blue.y[i];
            }
            gamma.flags |= ESP_VIDEO_ISP_GAMMA_EXT_FLAG_BLUE;
        }

        controls.ctrl_class = V4L2_CID_USER_CLASS;
        controls.count      = 1;
        controls.controls   = control;
        control[0].id       = V4L2_CID_USER_ESP_ISP_GAMMA_EXT;
        control[0].p_u8     = (uint8_t *)&gamma;
        if (ioctl(isp->isp_fd, VIDIOC_S_EXT_CTRLS, &controls) != 0) {
            ESP_LOGE(TAG, "failed to set GAMMA");
        }
    }
}

static void config_ccm(esp_video_isp_t *isp, esp_ipa_metadata_t *metadata)
{
    struct v4l2_ext_controls controls;
    struct v4l2_ext_control control[1];
    esp_video_isp_ccm_t ccm;

    if (metadata->flags & IPA_METADATA_FLAGS_CCM) {
        ccm.enable = true;
        for (int i = 0; i < ISP_CCM_DIMENSION; i++) {
            for (int j = 0; j < ISP_CCM_DIMENSION; j++) {
                ccm.matrix[i][j] = metadata->ccm.matrix[i][j];
            }
        }

        controls.ctrl_class = V4L2_CID_USER_CLASS;
        controls.count      = 1;
        controls.controls   = control;
        control[0].id       = V4L2_CID_USER_ESP_ISP_CCM;
        control[0].p_u8     = (uint8_t *)&ccm;
        if (ioctl(isp->isp_fd, VIDIOC_S_EXT_CTRLS, &controls) != 0) {
            ESP_LOGE(TAG, "failed to set CCM");
        }
    }
}

static void config_color(esp_video_isp_t *isp, esp_ipa_metadata_t *metadata)
{
    struct v4l2_ext_controls controls;
    struct v4l2_ext_control control[1];

    if (metadata->flags & IPA_METADATA_FLAGS_BR) {
        controls.ctrl_class = V4L2_CID_USER_CLASS;
        controls.count      = 1;
        controls.controls   = control;
        control[0].id       = V4L2_CID_BRIGHTNESS;
        control[0].value    = metadata->brightness;
        if (ioctl(isp->isp_fd, VIDIOC_S_EXT_CTRLS, &controls) != 0) {
            ESP_LOGE(TAG, "failed to set brightness");
        }
    }

    if (metadata->flags & IPA_METADATA_FLAGS_CN) {
        controls.ctrl_class = V4L2_CID_USER_CLASS;
        controls.count      = 1;
        controls.controls   = control;
        control[0].id       = V4L2_CID_CONTRAST;
        control[0].value    = metadata->contrast;
        if (ioctl(isp->isp_fd, VIDIOC_S_EXT_CTRLS, &controls) != 0) {
            ESP_LOGE(TAG, "failed to set contrast");
        }
    }

    if (metadata->flags & IPA_METADATA_FLAGS_ST) {
        controls.ctrl_class = V4L2_CID_USER_CLASS;
        controls.count      = 1;
        controls.controls   = control;
        control[0].id       = V4L2_CID_SATURATION;
        control[0].value    = metadata->saturation;
        if (ioctl(isp->isp_fd, VIDIOC_S_EXT_CTRLS, &controls) != 0) {
            ESP_LOGE(TAG, "failed to set saturation");
        } else {
            isp->sensor.cur_saturation = metadata->saturation;
        }
    }

    if (metadata->flags & IPA_METADATA_FLAGS_HUE) {
        controls.ctrl_class = V4L2_CID_USER_CLASS;
        controls.count      = 1;
        controls.controls   = control;
        control[0].id       = V4L2_CID_HUE;
        control[0].value    = metadata->hue;
        if (ioctl(isp->isp_fd, VIDIOC_S_EXT_CTRLS, &controls) != 0) {
            ESP_LOGE(TAG, "failed to set hue");
        }
    }
}

static void config_exposure_and_gain(esp_video_isp_t *isp, esp_ipa_metadata_t *metadata)
{
    float target_gain = 0.0;
    int32_t gain_index = -1;
    struct v4l2_ext_controls controls;
    struct v4l2_ext_control control[1];

    /**
     * If the gain or exposure is not supported by the sensor, clear the flag bit of the metadata
     */
    if (!isp->sensor_attr.gain && (metadata->flags & IPA_METADATA_FLAGS_GN)) {
        ESP_LOGW(TAG, "IPA requested gain control but sensor doesn't support it, clearing flag");
        metadata->flags &= ~IPA_METADATA_FLAGS_GN;
    }
    if (!isp->sensor_attr.exposure && (metadata->flags & IPA_METADATA_FLAGS_ET)) {
        ESP_LOGW(TAG, "IPA requested exposure control but sensor doesn't support it, clearing flag");
        metadata->flags &= ~IPA_METADATA_FLAGS_ET;
    }

    if (metadata->flags & IPA_METADATA_FLAGS_GN) {
        int ret;
        int32_t base_gain;
        int32_t gain_value;
        uint32_t cur_index;
        uint32_t left_index;
        uint32_t right_index;
        struct v4l2_querymenu qmenu;
        struct v4l2_query_ext_ctrl qctrl;

        qctrl.id = V4L2_CID_GAIN;
        ret = ioctl(isp->cam_fd, VIDIOC_QUERY_EXT_CTRL, &qctrl);
        if (ret) {
            ESP_LOGE(TAG, "failed to query gain");
            return;
        }

        qmenu.id = V4L2_CID_GAIN;
        qmenu.index = qctrl.minimum;
        ret = ioctl(isp->cam_fd, VIDIOC_QUERYMENU, &qmenu);
        if (ret) {
            ESP_LOGE(TAG, "failed to query gain min menu");
            return;
        }

        gain_value = qmenu.value * metadata->gain;
        base_gain = qmenu.value;
        left_index = qctrl.minimum;
        right_index = qctrl.maximum;
        cur_index = (left_index + right_index) / 2;

        int max_inter = qctrl.maximum - qctrl.minimum;
        do {
            if (max_inter-- <= 0) {
                ESP_LOGE(TAG, "failed to search target gain");
                break;
            }

            ESP_LOGD(TAG, "index:%"PRIu32", left:%"PRIu32", right:%"PRIu32"", cur_index, left_index, right_index);

            qmenu.id = V4L2_CID_GAIN;
            qmenu.index = cur_index;
            if (ioctl(isp->cam_fd, VIDIOC_QUERYMENU, &qmenu)) {
                ESP_LOGE(TAG, "failed to query gain min menu");
                return;
            }

            if (gain_value > qmenu.value) {
                left_index = cur_index;
                cur_index = (cur_index + right_index) / 2;
            } else if (gain_value < qmenu.value) {
                right_index = cur_index;
                cur_index = (cur_index + left_index) / 2;
            } else {
                gain_index = cur_index;
                target_gain = (float)qmenu.value / base_gain;
                break;
            }

            int index_diff = right_index - left_index;
            if (index_diff == 1) {
                uint32_t left_gain;
                uint32_t right_gain;
                uint32_t left_len;
                uint32_t right_len;

                qmenu.id = V4L2_CID_GAIN;
                qmenu.index = left_index;
                if (ioctl(isp->cam_fd, VIDIOC_QUERYMENU, &qmenu)) {
                    ESP_LOGE(TAG, "failed to query gain min menu");
                    return;
                }
                left_gain = qmenu.value;

                qmenu.id = V4L2_CID_GAIN;
                qmenu.index = right_index;
                if (ioctl(isp->cam_fd, VIDIOC_QUERYMENU, &qmenu)) {
                    ESP_LOGE(TAG, "failed to query gain min menu");
                    return;
                }
                right_gain = qmenu.value;

                left_len = gain_value - left_gain;
                right_len = right_gain - gain_value;
                if (left_len > right_len) {
                    gain_index = right_index;
                    target_gain = (float)right_gain / base_gain;
                } else {
                    gain_index = left_index;
                    target_gain = (float)left_gain / base_gain;
                }

                break;
            } else if (index_diff == 0) {
                qmenu.id = V4L2_CID_GAIN;
                qmenu.index = left_index;
                if (ioctl(isp->cam_fd, VIDIOC_QUERYMENU, &qmenu)) {
                    ESP_LOGE(TAG, "failed to query gain min menu");
                    return;
                }

                gain_index = left_index;
                target_gain = (float)qmenu.value / base_gain;
                break;
            }
        } while (1);

        if (gain_index < 0) {
            ESP_LOGE(TAG, "failed to find gain=%0.4f", metadata->gain);
            return;
        } else if (isp->prev_gain_index == gain_index) {
            metadata->flags &= ~IPA_METADATA_FLAGS_GN;
        }
    }

    uint32_t exposure_val = 0;
    if (metadata->flags & IPA_METADATA_FLAGS_ET) {
        struct v4l2_query_ext_ctrl qctrl;

        qctrl.id = V4L2_CID_EXPOSURE;
        if (ioctl(isp->cam_fd, VIDIOC_QUERY_EXT_CTRL, &qctrl)) {
            if (errno == EBUSY) {
                /* Unknown sensor VTS: skip paired AE update until timing resyncs. */
                ESP_LOGD(TAG, "exposure window unknown (EBUSY); skipping AE update");
                return;
            }
            ESP_LOGE(TAG, "failed to query exposure");
            metadata->flags &= ~IPA_METADATA_FLAGS_ET;
        } else {
            exposure_val = (uint32_t)((double)metadata->exposure * TLINE_NS_UNIT / isp->sensor_tline_ns + 0.5);
            exposure_val = exposure_val / qctrl.step * qctrl.step;
            exposure_val = MAX(exposure_val, qctrl.minimum);
            exposure_val = MIN(exposure_val, qctrl.maximum);

            if (exposure_val == isp->prev_exposure_val) {
                metadata->flags &= ~IPA_METADATA_FLAGS_ET;
            } else {
                ESP_LOGD(TAG, "Exposure time: %"PRIu32 " value: %"PRIi32, metadata->exposure, exposure_val);
            }
        }
    }

    if ((metadata->flags & IPA_METADATA_FLAGS_ET) &&
            (metadata->flags & IPA_METADATA_FLAGS_GN) &&
            isp->sensor_attr.group) {
        esp_cam_sensor_gh_exp_gain_t group;

        group.exposure_us = 0;
        group.exposure_val = exposure_val;
        group.gain_index = gain_index;

        controls.ctrl_class = V4L2_CID_CAMERA_CLASS;
        controls.count      = 1;
        controls.controls   = control;
        control[0].id       = V4L2_CID_CAMERA_GROUP;
        control[0].p_u8     = (uint8_t *)&group;
        control[0].size     = sizeof(esp_cam_sensor_gh_exp_gain_t);
        if (ioctl(isp->cam_fd, VIDIOC_S_EXT_CTRLS, &controls) != 0) {
            ESP_LOGE(TAG, "failed to set group");
        } else {
            isp->sensor.cur_exposure = REG_TO_US(exposure_val, isp);
            isp->prev_exposure_val = exposure_val;
            isp->sensor.cur_gain = target_gain;
            isp->prev_gain_index = gain_index;
        }
    } else {
        if (metadata->flags & IPA_METADATA_FLAGS_ET) {
            controls.ctrl_class = V4L2_CID_CAMERA_CLASS;
            controls.count      = 1;
            controls.controls   = control;
            control[0].id       = V4L2_CID_EXPOSURE;
            control[0].value    = exposure_val;
            if (ioctl(isp->cam_fd, VIDIOC_S_EXT_CTRLS, &controls) != 0) {
                ESP_LOGE(TAG, "failed to set exposure time");
            } else {
                isp->sensor.cur_exposure = REG_TO_US(exposure_val, isp);
                isp->prev_exposure_val = exposure_val;
            }
        }

        if (metadata->flags & IPA_METADATA_FLAGS_GN) {
            controls.ctrl_class = V4L2_CID_USER_CLASS;
            controls.count      = 1;
            controls.controls   = control;
            control[0].id       = V4L2_CID_GAIN;
            control[0].value    = gain_index;
            if (ioctl(isp->cam_fd, VIDIOC_S_EXT_CTRLS, &controls) != 0) {
                ESP_LOGE(TAG, "failed to set pixel gain");
            } else {
                isp->sensor.cur_gain = target_gain;
                isp->prev_gain_index = gain_index;
            }
        }
    }
}

#if ESP_VIDEO_ISP_DEVICE_LSC
static void config_lsc(esp_video_isp_t *isp, esp_ipa_metadata_t *metadata)
{
    struct v4l2_ext_controls controls;
    struct v4l2_ext_control control[1];
    esp_video_isp_lsc_t lsc;

    if (metadata->flags & IPA_METADATA_FLAGS_LSC) {
        lsc.enable = metadata->lsc.enable;
        lsc.gain_r = metadata->lsc.gain_r;
        lsc.gain_gr = metadata->lsc.gain_gr;
        lsc.gain_gb = metadata->lsc.gain_gb;
        lsc.gain_b = metadata->lsc.gain_b;
        lsc.lsc_gain_size = metadata->lsc.lsc_gain_array_size;

        controls.ctrl_class = V4L2_CID_USER_CLASS;
        controls.count      = 1;
        controls.controls   = control;
        control[0].id       = V4L2_CID_USER_ESP_ISP_LSC;
        control[0].p_u8     = (uint8_t *)&lsc;
        if (ioctl(isp->isp_fd, VIDIOC_S_EXT_CTRLS, &controls) != 0) {
            ESP_LOGE(TAG, "failed to set LSC");
        }
    }
}
#endif

static void config_sensor_ae_target_level(esp_video_isp_t *isp, esp_ipa_metadata_t *metadata)
{
    struct v4l2_ext_controls controls;
    struct v4l2_ext_control control[1];

    if ((metadata->flags & IPA_METADATA_FLAGS_AETL) &&
            isp->sensor_attr.ae_level) {
        controls.ctrl_class = V4L2_CID_USER_CLASS;
        controls.count      = 1;
        controls.controls   = control;
        control[0].id       = V4L2_CID_CAMERA_AE_LEVEL;
        control[0].value    = metadata->ae_target_level;
        if (ioctl(isp->cam_fd, VIDIOC_S_EXT_CTRLS, &controls) != 0) {
            ESP_LOGE(TAG, "failed to set sensor AE target level");
        } else {
            isp->sensor.cur_ae_target_level = metadata->ae_target_level;
        }
    }
}

static void config_awb(esp_video_isp_t *isp, esp_ipa_metadata_t *metadata)
{
    struct v4l2_ext_controls controls;
    struct v4l2_ext_control control[1];
    esp_video_isp_awb_t awb;

    if (metadata->flags & IPA_METADATA_FLAGS_AWB) {
        esp_ipa_awb_range_t *range = &metadata->awb;

        awb.enable = true;
        awb.green_max = range->green_max;
        awb.green_min = range->green_min;
        awb.rg_max = range->rg_max;
        awb.rg_min = range->rg_min;
        awb.bg_max = range->bg_max;
        awb.bg_min = range->bg_min;

        /**
         * If the right and bottom of the window is 0, it means the window is not set, use the default window.
         */
        awb.windows[0].btm_right.x = 0;
        awb.windows[0].btm_right.y = 0;

        controls.ctrl_class = V4L2_CID_USER_CLASS;
        controls.count      = 1;
        controls.controls   = control;
        control[0].id       = V4L2_CID_USER_ESP_ISP_AWB;
        control[0].p_u8     = (uint8_t *)&awb;
        if (ioctl(isp->isp_fd, VIDIOC_S_EXT_CTRLS, &controls) != 0) {
            ESP_LOGE(TAG, "failed to set AWB");
        }
    }
}

static void config_statistics_region(esp_video_isp_t *isp, esp_ipa_metadata_t *metadata)
{
    if (metadata->flags & IPA_METADATA_FLAGS_SR) {
        esp_ipa_region_t *sr = &metadata->stats_region;
        uint32_t target_windows = ESP_VIDEO_ISP_AF_STATS_WIN | ESP_VIDEO_ISP_AWB_STATS_WIN |
                                  ESP_VIDEO_ISP_AE_STATS_WIN | ESP_VIDEO_ISP_HIST_STATS_WIN;

        if (isp_pipeline_set_statistics_window(isp, target_windows, sr->left, sr->top, sr->width, sr->height) != ESP_OK) {
            ESP_LOGE(TAG, "failed to set statistics window");
        }
    }
}

static void config_af(esp_video_isp_t *isp, esp_ipa_metadata_t *metadata)
{
    struct v4l2_ext_controls controls;
    struct v4l2_ext_control control[1];
    esp_video_isp_af_t af;

    if (metadata->flags & IPA_METADATA_FLAGS_AF) {
        esp_ipa_af_t *ipa_af = &metadata->af;

        af.enable = true;
        af.edge_thresh = ipa_af->edge_thresh;
        memcpy(af.windows, ipa_af->windows, sizeof(isp_window_t) * ISP_AF_WINDOW_NUM);

        controls.ctrl_class = V4L2_CID_USER_CLASS;
        controls.count      = 1;
        controls.controls   = control;
        control[0].id       = V4L2_CID_USER_ESP_ISP_AF;
        control[0].p_u8     = (uint8_t *)&af;
        if (ioctl(isp->isp_fd, VIDIOC_S_EXT_CTRLS, &controls) != 0) {
            ESP_LOGE(TAG, "failed to set AF");
        }
    }
}

#if CONFIG_ESP_VIDEO_ISP_PIPELINE_CONTROL_CAMERA_MOTOR
static void config_motor_position(esp_video_isp_t *isp, esp_ipa_metadata_t *metadata)
{
    struct v4l2_ext_controls controls;
    struct v4l2_ext_control control[1];

    if (!(metadata->flags & IPA_METADATA_FLAGS_FP)) {
        return;
    }

    if (!isp->sensor_attr.focus) {
        /* Stub focus range when AF runs without a motor: advance scan state only. */
        isp->focus_info.cur_pos = metadata->focus_pos;
        isp->focus_info.start_time = 0;
        isp->focus_info.mode = 0;
        return;
    }

    controls.ctrl_class = V4L2_CID_CAMERA_CLASS;
    controls.count      = 1;
    controls.controls   = control;
    control[0].id       = V4L2_CID_FOCUS_ABSOLUTE;
    control[0].value    = metadata->focus_pos;
    if (ioctl(isp->cam_fd, VIDIOC_S_EXT_CTRLS, &controls) != 0) {
        ESP_LOGE(TAG, "failed to set motor position");
        isp->focus_info.start_time = 0;
    } else {
        int64_t strat_time;

        controls.ctrl_class = V4L2_CID_CAMERA_CLASS;
        controls.count      = 1;
        controls.controls   = control;
        control[0].id       = V4L2_CID_MOTOR_START_TIME;
        control[0].p_u8     = (uint8_t *)&strat_time;
        control[0].size     = sizeof(strat_time);
        if (ioctl(isp->cam_fd, VIDIOC_G_EXT_CTRLS, &controls) != 0) {
            ESP_LOGE(TAG, "failed to get motor start time");
            isp->focus_info.start_time = 0;
        } else {
            isp->focus_info.start_time = strat_time;
            isp->focus_info.cur_pos = metadata->focus_pos;
        }
    }
}
#endif

#if ESP_VIDEO_ISP_DEVICE_BLC
static void config_blc(esp_video_isp_t *isp, esp_ipa_metadata_t *metadata)
{
    if (metadata->flags & IPA_METADATA_FLAGS_BLC) {
        struct v4l2_ext_controls controls;
        struct v4l2_ext_control control[1];
        esp_video_isp_blc_t blc;
        esp_ipa_blc_t *ipa_blc = &metadata->blc;

        blc.enable = true;
        blc.stretch_enable = ipa_blc->stretch;
        blc.top_left_offset = ipa_blc->top_left_chan_offset;
        blc.top_right_offset = ipa_blc->top_right_chan_offset;
        blc.bottom_left_offset = ipa_blc->bottom_left_chan_offset;
        blc.bottom_right_offset = ipa_blc->bottom_right_chan_offset;

        controls.ctrl_class = V4L2_CID_USER_CLASS;
        controls.count      = 1;
        controls.controls   = control;
        control[0].id       = V4L2_CID_USER_ESP_ISP_BLC;
        control[0].p_u8     = (uint8_t *)&blc;
        if (ioctl(isp->isp_fd, VIDIOC_S_EXT_CTRLS, &controls) != 0) {
            ESP_LOGE(TAG, "failed to set BLC");
        }
    }
}
#endif

#if ESP_VIDEO_ISP_DEVICE_DPC
static void ipa_dpc_to_isp(const esp_ipa_dpc_t *ipa_dpc, esp_isp_dpc_dynamic_config_t *isp_dpc)
{
    memset(isp_dpc, 0, sizeof(*isp_dpc));
    isp_dpc->method = (esp_isp_dpc_dynamic_method_t)ipa_dpc->method;

    if (ipa_dpc->method == ESP_IPA_DPC_DYNAMIC_METHOD_1) {
        isp_dpc->method_1.high_threshold = ipa_dpc->method_1.high_threshold;
        isp_dpc->method_1.low_threshold = ipa_dpc->method_1.low_threshold;
    } else {
        uint32_t value;

        value = ipa_dpc->method_2.first_stage_upper_ratio * ISP_DPC_RATIO_MAX;
        if (value == 0) {
            value = 1;
        }
        isp_dpc->method_2.first_stage_upper_ratio.val = MIN(value, ISP_DPC_RATIO_MAX);

        value = ipa_dpc->method_2.first_stage_lower_ratio * ISP_DPC_RATIO_MAX;
        if (value >= isp_dpc->method_2.first_stage_upper_ratio.val) {
            value = isp_dpc->method_2.first_stage_upper_ratio.val - 1;
        }
        isp_dpc->method_2.first_stage_lower_ratio.val = MIN(value, ISP_DPC_RATIO_MAX);

        value = ipa_dpc->method_2.bright_deviation_factor * ISP_DPC_DEVIATION_FACTOR_MAX;
        isp_dpc->method_2.bright_deviation_factor.val = MIN(value, ISP_DPC_DEVIATION_FACTOR_MAX);

        value = ipa_dpc->method_2.dark_deviation_factor * ISP_DPC_DEVIATION_FACTOR_MAX;
        isp_dpc->method_2.dark_deviation_factor.val = MIN(value, ISP_DPC_DEVIATION_FACTOR_MAX);
    }
}

static void config_dpc(esp_video_isp_t *isp, esp_ipa_metadata_t *metadata)
{
    if (metadata->flags & IPA_METADATA_FLAGS_DPC) {
        struct v4l2_ext_controls controls;
        struct v4l2_ext_control control[1];
        esp_video_isp_dpc_dynamic_t dpc;

        memset(&dpc, 0, sizeof(dpc));
        dpc.enable = true;
        ipa_dpc_to_isp(&metadata->dpc, &dpc.dynamic);

        controls.ctrl_class = V4L2_CID_USER_CLASS;
        controls.count      = 1;
        controls.controls   = control;
        control[0].id       = V4L2_CID_USER_ESP_ISP_DPC_DYNAMIC;
        control[0].size     = sizeof(esp_video_isp_dpc_dynamic_t);
        control[0].p_u8     = (uint8_t *)&dpc;
        if (ioctl(isp->isp_fd, VIDIOC_S_EXT_CTRLS, &controls) != 0) {
            ESP_LOGE(TAG, "failed to set DPC");
        }
    }
}
#endif

#if CONFIG_ESP_VIDEO_ENABLE_LED_SUPPORT
static esp_err_t set_led_brightness(esp_video_isp_t *isp, int32_t brightness, bool update_ir_state)
{
    struct v4l2_ext_controls controls;
    struct v4l2_ext_control control[1];
    int32_t br_min = (int32_t)isp->sensor.ir_led_brightness.min;
    int32_t br_max = (int32_t)isp->sensor.ir_led_brightness.max;

    if (!isp->sensor_attr.ir_led) {
        return ESP_ERR_NOT_SUPPORTED;
    }

    if (brightness < br_min) {
        brightness = br_min;
    } else if (brightness > br_max) {
        brightness = br_max;
    }

    memset(&controls, 0, sizeof(controls));
    memset(&control, 0, sizeof(control));
    controls.count = 1;
    controls.controls = control;
    control[0].id = V4L2_CID_IR_LED_BRIGHTNESS;
    control[0].value = brightness;
    if (ioctl(isp->cam_fd, VIDIOC_S_EXT_CTRLS, &controls) != 0) {
        ESP_LOGE(TAG, "failed to set LED brightness");
        return ESP_FAIL;
    }

    /* IPA uses cur as the level that produced the luma it is about to measure.
     * The current frame already ran with the previous level; the next cycle sees this one. */
    isp->sensor.ir_led_brightness.cur = (uint32_t)brightness;
    if (update_ir_state) {
        isp->sensor.ir_led_on = brightness > br_min;
    }
    ESP_LOGD(TAG, "LED brightness=%" PRIi32, brightness);
    return ESP_OK;
}
#endif

#if CONFIG_ESP_VIDEO_ENABLE_LED_SUPPORT && CONFIG_ESP_VIDEO_ENABLE_IRCUT_SUPPORT
/* IR LED works together with IR-CUT; called from config_ir_cut() when IR-CUT switches or updates. */
static void config_ir_led(esp_video_isp_t *isp, uint32_t brightness)
{
    set_led_brightness(isp, (int32_t)brightness, true);
}
#endif

#if ISP_PIPELINE_CONTROL_WL_LED
static void config_wl_led(esp_video_isp_t *isp, esp_ipa_metadata_t *metadata)
{
    uint32_t percent;
    int32_t br_min;
    int32_t br_max;
    int32_t brightness;

    if (!(metadata->flags & IPA_METADATA_FLAGS_WL) || !isp->sensor_attr.ir_led) {
        return;
    }

    /* IPA gives the white light brightness in percent, the LED reports its own range */
    percent = MIN(metadata->wl.brightness, 100);
    br_min = (int32_t)isp->sensor.ir_led_brightness.min;
    br_max = (int32_t)isp->sensor.ir_led_brightness.max;
    brightness = br_min + (int32_t)((percent * (uint32_t)(br_max - br_min) + 50) / 100);
    if (set_led_brightness(isp, brightness, false) == ESP_OK) {
        ESP_LOGD(TAG, "white light LED set to %" PRIu32 "%%, brightness %" PRIi32, percent, brightness);
    }
}
#endif

#if CONFIG_ESP_VIDEO_ENABLE_IRCUT_SUPPORT
static void config_ir_cut(esp_video_isp_t *isp, esp_ipa_metadata_t *metadata)
{
    if (metadata->flags & IPA_METADATA_FLAGS_IR) {
        struct v4l2_ext_controls controls;
        struct v4l2_ext_control control[1];
        bool night = metadata->ir_enable;

        memset(&controls, 0, sizeof(controls));
        memset(&control, 0, sizeof(control));
        controls.count = 1;
        controls.controls = control;
        control[0].id = V4L2_CID_IRCUT_MODE;
        control[0].value = night ? ESP_CAM_IRCUT_MODE_NIGHT : ESP_CAM_IRCUT_MODE_DAY;
        if (ioctl(isp->cam_fd, VIDIOC_S_EXT_CTRLS, &controls) != 0) {
            ESP_LOGE(TAG, "failed to set IR-Cut mode");
        } else {
            ESP_LOGD(TAG, "IR-CUT set to mode %s", night ? "Night" : "Day");

#if CONFIG_ESP_VIDEO_ENABLE_LED_SUPPORT
            /* IR-CUT is an electromagnetic device and its switching time cannot be
             * controlled, so the IR LED is switched independently of the IR-CUT.
             * Day mode always writes the minimum level so stale ir_brightness in
             * reused metadata cannot keep the IR LED on. */
            config_ir_led(isp, night ? metadata->ir_brightness : isp->sensor.ir_led_brightness.min);
#endif
        }
    }
}
#endif

/**
 * Fallback VTS ceil when the driver has no FULL_MAX_EXPOSURE control.
 * Prefer tline_ns, else pclk/hts. Do not use this when the driver publishes
 * the mode full-rate ceiling — format pclk/hts can disagree with CSI tline.
 */
static uint32_t vts_from_timing(uint32_t pclk, uint32_t hts, uint32_t tline_ns, uint32_t fps)
{
    uint64_t den;

    if (fps == 0) {
        return 0;
    }
    if (tline_ns > 0) {
        return (uint32_t)((1000000000ULL + (uint64_t)tline_ns * fps - 1ULL) /
                          ((uint64_t)tline_ns * fps));
    }
    if (pclk == 0 || hts == 0) {
        return 0;
    }
    den = (uint64_t)hts * fps;
    return (uint32_t)((pclk + den - 1) / den);
}

static uint8_t sensor_mode_lane_num(const esp_cam_sensor_format_t *fmt)
{
    if (!fmt || fmt->port != ESP_CAM_SENSOR_MIPI_CSI) {
        return 0;
    }
    return (uint8_t)fmt->mipi_info.lane_num;
}

static bool sensor_mode_equal(const esp_video_isp_t *isp, const esp_cam_sensor_format_t *fmt)
{
    uint32_t pclk = 0;
    uint32_t hts = 0;

    if (!isp->sensor_mode.valid || !fmt) {
        return false;
    }
    if (fmt->isp_info) {
        pclk = (uint32_t)fmt->isp_info->isp_v1_info.pclk;
        hts = (uint32_t)fmt->isp_info->isp_v1_info.hts;
    }
    return isp->sensor_mode.width == fmt->width &&
           isp->sensor_mode.height == fmt->height &&
           isp->sensor_mode.format == (uint8_t)fmt->format &&
           isp->sensor_mode.port == (uint8_t)fmt->port &&
           isp->sensor_mode.fps == fmt->fps &&
           isp->sensor_mode.lane_num == sensor_mode_lane_num(fmt) &&
           isp->sensor_mode.pclk == pclk &&
           isp->sensor_mode.hts == hts;
}

static void sensor_mode_store(esp_video_isp_t *isp, const esp_cam_sensor_format_t *fmt)
{
    isp->sensor_mode.width = fmt->width;
    isp->sensor_mode.height = fmt->height;
    isp->sensor_mode.format = (uint8_t)fmt->format;
    isp->sensor_mode.port = (uint8_t)fmt->port;
    isp->sensor_mode.fps = fmt->fps;
    isp->sensor_mode.lane_num = sensor_mode_lane_num(fmt);
    isp->sensor_mode.pclk = 0;
    isp->sensor_mode.hts = 0;
    if (fmt->isp_info) {
        isp->sensor_mode.pclk = (uint32_t)fmt->isp_info->isp_v1_info.pclk;
        isp->sensor_mode.hts = (uint32_t)fmt->isp_info->isp_v1_info.hts;
    }
    isp->sensor_mode.valid = 1;
}

/**
 * Driver mode full-rate exposure ceiling (independent of current VTS).
 * Use @p fd: first ISP init calls config_cam_sensor before isp->cam_fd is set.
 */
static bool query_driver_full_max_exposure_reg(int fd, uint32_t *full_max_reg)
{
    struct v4l2_query_ext_ctrl qctrl = {
        .id = V4L2_CID_CAMERA_FULL_MAX_EXPOSURE,
    };
    struct v4l2_ext_controls controls;
    struct v4l2_ext_control control;

    if (fd < 0 || !full_max_reg) {
        return false;
    }
    if (ioctl(fd, VIDIOC_QUERY_EXT_CTRL, &qctrl) != 0) {
        return false;
    }

    memset(&controls, 0, sizeof(controls));
    memset(&control, 0, sizeof(control));
    controls.ctrl_class = V4L2_CID_CAMERA_CLASS;
    controls.count = 1;
    controls.controls = &control;
    control.id = V4L2_CID_CAMERA_FULL_MAX_EXPOSURE;
    if (ioctl(fd, VIDIOC_G_EXT_CTRLS, &controls) != 0 || control.value <= 0) {
        return false;
    }

    *full_max_reg = (uint32_t)control.value;
    return true;
}

/**
 * Resolve the full-rate exposure ceiling separately from the current FPS window.
 * Prefer the driver FULL_MAX_EXPOSURE control (mode full-rate, not current VTS).
 * Integer G_PARM FPS can equal max_fps after a mixed VTS (SC2336 RAW8 720p
 * 0x04e3 → 0x04fa, ~29.44 fps reported as 30) while QUERY max is still 1268
 * lines; the full-rate baseline must stay the driver 1245-line ceiling.
 * Timing VTS math is only a fallback when that control is absent — never scale a
 * mixed-VTS QUERY max by cur_fps/max_fps (SC2336 1024x600 0x05e9 → 1004 vs 995).
 */
static uint32_t resolve_full_max_exposure_us(esp_video_isp_t *isp, int fd,
        const esp_cam_sensor_format_t *fmt,
        int64_t cur_max_reg,
        uint32_t prev_full_max_us)
{
    uint32_t cur_max_us = isp->sensor.max_exposure;
    uint32_t cur_fps = isp->sensor.cur_fps;
    uint32_t max_fps = isp->sensor.max_fps;
    uint32_t driver_full_max_reg = 0;

    if (query_driver_full_max_exposure_reg(fd, &driver_full_max_reg)) {
        uint32_t driver_full_max_us = REG_TO_US(driver_full_max_reg, isp);

        if (driver_full_max_us > 0) {
            /* Live QUERY max is the available ceiling. Keep the driver
             * full-rate baseline even when a mixed window is slightly longer. */
            if (cur_max_us > 0 && driver_full_max_us > cur_max_us) {
                return cur_max_us;
            }
            return driver_full_max_us;
        }
    }

    if (cur_fps == 0 || max_fps == 0 || cur_fps >= max_fps) {
        return cur_max_us;
    }

    /* Same mode including timing (pclk/hts/lanes), not max_fps alone. */
    if (fmt && prev_full_max_us > 0 && sensor_mode_equal(isp, fmt) &&
            prev_full_max_us <= cur_max_us) {
        return prev_full_max_us;
    }

    /* No driver ceiling: last-resort timing estimate for sensors without the CID. */
    if (fmt && fmt->isp_info && cur_max_reg > 0) {
        const esp_cam_sensor_isp_info_v1_t *v1 = &fmt->isp_info->isp_v1_info;
        uint32_t format_vts = (uint32_t)v1->vts;
        uint32_t pclk = (uint32_t)v1->pclk;
        uint32_t hts = (uint32_t)v1->hts;
        uint32_t tline_ns = (uint32_t)v1->tline_ns;
        uint32_t full_vts = vts_from_timing(pclk, hts, tline_ns, max_fps);
        uint32_t cur_vts = vts_from_timing(pclk, hts, tline_ns, cur_fps);

        if (full_vts > 0 && cur_vts > 0) {
            if (format_vts > 0) {
                if (full_vts < format_vts) {
                    full_vts = format_vts;
                }
                if (cur_vts < format_vts) {
                    cur_vts = format_vts;
                }
            }

            /* Mixed VTS makes QUERY max exceed timing VTS; do not invent offset. */
            if (cur_vts >= (uint32_t)cur_max_reg) {
                uint32_t offset = cur_vts - (uint32_t)cur_max_reg;

                if (full_vts > offset) {
                    return REG_TO_US(full_vts - offset, isp);
                }
            }
        } else if (format_vts > 0) {
            uint32_t est_cur_vts = (uint32_t)((uint64_t)format_vts * max_fps / cur_fps);

            if (est_cur_vts >= (uint32_t)cur_max_reg) {
                uint32_t offset = est_cur_vts - (uint32_t)cur_max_reg;

                if (format_vts > offset) {
                    return REG_TO_US(format_vts - offset, isp);
                }
            }
        }
    }

    return cur_max_us;
}

/**
 * Refresh sensor FPS / exposure from the bound device, then rematch slow shutter
 * when the format generation or hardware FPS changed. Caller holds s_isp_lock.
 *
 * A notify captured for another ISP instance, another camera, or before the
 * bound camera's format generation, is not applied as a stored FPS. The current
 * device is read back (format + G_PARM). Init records the seq and the bound
 * camera's format generation already in effect so a previous ISP's 20 fps
 * cannot overwrite a new ISP that already read 30 fps.
 *
 * Stop-stream format changes keep the existing call order: STREAMOFF, release
 * buffers, VIDIOC_S_SENSOR_FMT. There is no extra post-STREAMOFF IPA ioctl.
 *
 * AGC-requested FPS changes are refreshed by config_fps() and must not rematch
 * slow shutter: IPA still has to confirm ss_fps_requested and wait ss_settle.
 * App VIDIOC_S_PARM and format changes do reset. If config_fps() could not
 * finish the readback, this consume retries it and still skips rematch for
 * that AGC-owned notify sequence.
 *
 * Compare the readback FPS with the value last synced to AGC. STARTED must
 * consume through this entry before any independent config_cam_sensor()
 * refresh, otherwise STREAMOFF + S_PARM + STREAMON can update cur_fps first
 * and skip the rematch.
 */
static esp_err_t consume_pending_hw_fps_locked(esp_video_isp_t *isp)
{
    esp_video_hw_fps_seq_t snap;
    uint32_t format_gen;
    uint32_t prev_fps;
    bool format_changed;
    bool ipa_notify;
    bool app_notify;
    bool stale_notify;

    if (!isp) {
        return ESP_ERR_INVALID_ARG;
    }

    isp_cam_hw_fps_snapshot(isp, &snap);
    format_gen = isp_cam_format_gen(isp);
    ipa_notify = snap.ipa != isp->hw_fps_sync.ipa;
    app_notify = snap.app != isp->hw_fps_sync.app;
    stale_notify = snap.stale != isp->hw_fps_sync.stale;
    format_changed = format_gen != isp->format_sync_gen;
    if (!ipa_notify && !app_notify && !stale_notify && !format_changed) {
        return ESP_OK;
    }

    prev_fps = isp->sensor.cur_fps;
    if (isp->cam_fd > 0) {
        esp_err_t refresh_ret = format_changed
                                ? config_cam_sensor(isp->cam_fd, isp, false)
                                : refresh_sensor_exposure_and_fps(isp->cam_fd, isp, false);
        if (refresh_ret != ESP_OK) {
            ESP_LOGW(TAG, "failed to read back sensor after FPS/format change");
            return ESP_FAIL;
        }
    }

    /* Format changes and app S_PARM commits always rematch (even when
     * config_fps() already read the merged FPS back). A failed S_PARM (stale)
     * rematches only if hardware FPS actually drifted. Pure IPA-owned retries
     * keep slow-shutter confirm/settle intact. */
    if (format_changed ||
            app_notify ||
            (stale_notify && isp->sensor.cur_fps != prev_fps)) {
        if (isp->ipa_pipeline) {
            (void)esp_ipa_pipeline_ioctl(isp->ipa_pipeline, ESP_IPA_AGC_S_RESET_SLOW_SHUTTER, NULL);
            isp->slow_shutter_reset_count++;
        }
    }

    isp->hw_fps_sync = snap;
    isp->format_sync_gen = format_gen;
    return ESP_OK;
}

#if ESP_VIDEO_FPS_CTRL_HW_ENABLED
static void ipa_sparm_begin(void)
{
    __atomic_store_n(&s_ipa_sparm_task, (void *)xTaskGetCurrentTaskHandle(), __ATOMIC_RELEASE);
}

static void ipa_sparm_end(void)
{
    __atomic_store_n(&s_ipa_sparm_task, NULL, __ATOMIC_RELEASE);
}

static bool ipa_sparm_is_current(void)
{
    void *ipa_task = __atomic_load_n(&s_ipa_sparm_task, __ATOMIC_ACQUIRE);

    return ipa_task != NULL && ipa_task == (void *)xTaskGetCurrentTaskHandle();
}
#endif

static void hw_fps_pending_publish_locked(struct esp_video *video, esp_video_isp_hw_fps_evt_t evt)
{
    esp_video_device_common_t *common;

    if (!video) {
        return;
    }

    /* Publish onto the caller-held camera. Binding is checked later under the
     * ISP lock so this path never reads s_esp_video_isp or a live ISP object. */
    common = VIDEO_DEVICE_COMMON(video);
    if (!common) {
        return;
    }

    /* Caller holds video->mutex across the sensor write and this publish so
     * concurrent S_PARM commits stay serialized with ISP snapshots. */
#if ESP_VIDEO_FPS_CTRL_HW_ENABLED && CONFIG_ESP_VIDEO_TEST_HOOKS
    if (__atomic_load_n(&s_test_hw_fps_publish_stall_armed, __ATOMIC_ACQUIRE)) {
        __atomic_store_n(&s_test_hw_fps_publish_stall_reached, true, __ATOMIC_RELEASE);
        while (!__atomic_load_n(&s_test_hw_fps_publish_stall_release, __ATOMIC_ACQUIRE)) {
            vTaskDelay(1);
        }
        __atomic_store_n(&s_test_hw_fps_publish_stall_armed, false, __ATOMIC_RELEASE);
        __atomic_store_n(&s_test_hw_fps_publish_stall_reached, false, __ATOMIC_RELEASE);
        __atomic_store_n(&s_test_hw_fps_publish_stall_release, false, __ATOMIC_RELEASE);
    }
#endif
    switch (evt) {
    case ISP_HW_FPS_EVT_IPA:
        common->hw_fps_seq.ipa++;
        break;
    case ISP_HW_FPS_EVT_STALE:
        common->hw_fps_seq.stale++;
        break;
    case ISP_HW_FPS_EVT_APP:
    default:
        common->hw_fps_seq.app++;
        break;
    }
}

static void hw_fps_pending_publish(struct esp_video *video, esp_video_isp_hw_fps_evt_t evt)
{
    if (!video || !video->mutex) {
        return;
    }

    xSemaphoreTake(video->mutex, portMAX_DELAY);
    hw_fps_pending_publish_locked(video, evt);
    xSemaphoreGive(video->mutex);
}

void esp_video_isp_pipeline_notify_hw_fps_changed_locked(struct esp_video *video, uint32_t hw_fps)
{
    esp_video_isp_hw_fps_evt_t evt = ISP_HW_FPS_EVT_APP;

#if ESP_VIDEO_FPS_CTRL_HW_ENABLED
    if (ipa_sparm_is_current()) {
        evt = ISP_HW_FPS_EVT_IPA;
    }
#endif
    if (hw_fps == 0) {
        return;
    }
    hw_fps_pending_publish_locked(video, evt);
}

void esp_video_isp_pipeline_notify_hw_timing_stale_locked(struct esp_video *video)
{
    hw_fps_pending_publish_locked(video, ISP_HW_FPS_EVT_STALE);
}

void esp_video_isp_pipeline_notify_hw_fps_changed(struct esp_video *video, uint32_t hw_fps)
{
    esp_video_isp_hw_fps_evt_t evt = ISP_HW_FPS_EVT_APP;

#if ESP_VIDEO_FPS_CTRL_HW_ENABLED
    if (ipa_sparm_is_current()) {
        evt = ISP_HW_FPS_EVT_IPA;
    }
#endif
    if (hw_fps == 0) {
        return;
    }
    hw_fps_pending_publish(video, evt);
}

void esp_video_isp_pipeline_notify_hw_timing_stale(struct esp_video *video)
{
    hw_fps_pending_publish(video, ISP_HW_FPS_EVT_STALE);
}

#if ESP_VIDEO_FPS_CTRL_HW_ENABLED && CONFIG_ESP_VIDEO_TEST_HOOKS
void esp_video_isp_pipeline_test_stall_after_ipa_hw_write(void)
{
    if (!ipa_sparm_is_current() ||
            !__atomic_load_n(&s_test_ipa_hw_write_stall_armed, __ATOMIC_ACQUIRE)) {
        return;
    }

    /* Hold after the AGC sensor write and before IPA publish. The camera mutex
     * stays held so an app S_PARM cannot commit in that window. */
    __atomic_store_n(&s_test_ipa_hw_write_stall_reached, true, __ATOMIC_RELEASE);
    while (!__atomic_load_n(&s_test_ipa_hw_write_stall_release, __ATOMIC_ACQUIRE)) {
        vTaskDelay(1);
    }
    __atomic_store_n(&s_test_ipa_hw_write_stall_armed, false, __ATOMIC_RELEASE);
    __atomic_store_n(&s_test_ipa_hw_write_stall_reached, false, __ATOMIC_RELEASE);
    __atomic_store_n(&s_test_ipa_hw_write_stall_release, false, __ATOMIC_RELEASE);
}

static void test_stall_after_ipa_s_parm(void)
{
    if (!__atomic_load_n(&s_test_ipa_sparm_stall_armed, __ATOMIC_ACQUIRE)) {
        return;
    }

    /* Hold after AGC S_PARM so a test can issue an app S_PARM before readback.
     * The ISP lock stays held; app S_PARM does not take that lock. */
    __atomic_store_n(&s_test_ipa_sparm_stall_reached, true, __ATOMIC_RELEASE);
    while (!__atomic_load_n(&s_test_ipa_sparm_stall_release, __ATOMIC_ACQUIRE)) {
        vTaskDelay(1);
    }
    __atomic_store_n(&s_test_ipa_sparm_stall_armed, false, __ATOMIC_RELEASE);
    __atomic_store_n(&s_test_ipa_sparm_stall_reached, false, __ATOMIC_RELEASE);
    __atomic_store_n(&s_test_ipa_sparm_stall_release, false, __ATOMIC_RELEASE);
}
#endif

void esp_video_isp_pipeline_notify_sensor_format_changed(struct esp_video *video)
{
    if (!video) {
        return;
    }

    __atomic_fetch_add(&VIDEO_DEVICE_COMMON(video)->format_gen, 1, __ATOMIC_RELEASE);
}

static void config_fps(esp_video_isp_t *isp, esp_ipa_metadata_t *metadata)
{
    if (!(metadata->flags & IPA_METADATA_FLAGS_FPS)) {
        return;
    }

#if ESP_VIDEO_FPS_CTRL_HW_ENABLED
    if (!isp_cam_uses_hw_fps(isp)) {
        /* Soft skip S_PARM only changes delivery rate; it must not drive AGC VTS. */
        ESP_LOGD(TAG, "ignore AGC FPS=%" PRIu32 " under software frame skip", metadata->fps);
        metadata->flags &= ~IPA_METADATA_FLAGS_FPS;
        return;
    }

    struct v4l2_streamparm sparm = {
        .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
        .parm.capture.capability = V4L2_CAP_TIMEPERFRAME,
        .parm.capture.timeperframe.numerator = 1,
        .parm.capture.timeperframe.denominator = metadata->fps,
    };

    if (metadata->fps == 0) {
        ESP_LOGW(TAG, "ignore invalid FPS metadata");
        metadata->flags &= ~IPA_METADATA_FLAGS_FPS;
        return;
    }

    ipa_sparm_begin();
    if (ioctl(isp->cam_fd, VIDIOC_S_PARM, &sparm) != 0) {
        ipa_sparm_end();
        ESP_LOGE(TAG, "failed to set FPS=%" PRIu32, metadata->fps);
        metadata->flags &= ~IPA_METADATA_FLAGS_FPS;
        return;
    }
    ipa_sparm_end();
#if CONFIG_ESP_VIDEO_TEST_HOOKS
    test_stall_after_ipa_s_parm();
#endif

    /*
     * Snapshot the per-source counters before and after reading back the
     * sensor. If an app S_PARM, failed S_PARM (stale), or format change
     * intervened, delegate directly to consume_pending_hw_fps_locked() so
     * slow shutter rematches cleanly without redundant readbacks.
     */
    {
        esp_video_hw_fps_seq_t before;
        esp_video_hw_fps_seq_t after;
        uint32_t format_gen;

        isp_cam_hw_fps_snapshot(isp, &before);
        format_gen = isp_cam_format_gen(isp);
        if (before.app != isp->hw_fps_sync.app ||
                before.stale != isp->hw_fps_sync.stale ||
                format_gen != isp->format_sync_gen) {
            (void)consume_pending_hw_fps_locked(isp);
            return;
        }

        if (isp->cam_fd > 0 && refresh_sensor_exposure_and_fps(isp->cam_fd, isp, false) != ESP_OK) {
            ESP_LOGE(TAG, "failed to refresh sensor after FPS=%" PRIu32, metadata->fps);
            /* Leave hw_fps_sync untouched so the next consume retries the
             * readback without rematching unless app/stale/format changed. */
            return;
        }

        isp_cam_hw_fps_snapshot(isp, &after);
        format_gen = isp_cam_format_gen(isp);
        if (after.ipa == before.ipa &&
                after.app == isp->hw_fps_sync.app &&
                after.stale == isp->hw_fps_sync.stale &&
                format_gen == isp->format_sync_gen) {
            isp->hw_fps_sync.ipa = after.ipa;
        } else {
            (void)consume_pending_hw_fps_locked(isp);
        }
    }
#else
    /* Soft skip S_PARM only changes delivery rate; it must not drive AGC VTS. */
    ESP_LOGD(TAG, "ignore AGC FPS=%" PRIu32 " under software frame skip", metadata->fps);
    metadata->flags &= ~IPA_METADATA_FLAGS_FPS;
#endif
}

static void config_isp_and_camera(esp_video_isp_t *isp, esp_ipa_metadata_t *metadata)
{
    bool fps_down = false;
    bool fps_up = false;

    if ((metadata->flags & IPA_METADATA_FLAGS_FPS) && !isp_cam_uses_hw_fps(isp)) {
        ESP_LOGD(TAG, "drop AGC FPS metadata under software frame skip");
        metadata->flags &= ~IPA_METADATA_FLAGS_FPS;
    }

    if (metadata->flags & IPA_METADATA_FLAGS_FPS) {
        if (isp->sensor.cur_fps == 0 || metadata->fps < isp->sensor.cur_fps) {
            fps_down = true;
        } else if (metadata->fps > isp->sensor.cur_fps) {
            fps_up = true;
        } else {
            /* Same FPS: still apply to refresh limits if requested. */
            fps_down = true;
        }
    }

    config_statistics_region(isp, metadata);

    if (!isp->sensor_attr.awb) {
        config_white_balance(isp, metadata);
    }

    config_bayer_filter(isp, metadata);
    config_demosaic(isp, metadata);
    config_sharpen(isp, metadata);
    config_gamma(isp, metadata);
    config_ccm(isp, metadata);
    config_color(isp, metadata);
#if ESP_VIDEO_ISP_DEVICE_LSC
    config_lsc(isp, metadata);
#endif
    config_awb(isp, metadata);
    config_af(isp, metadata);
#if ESP_VIDEO_ISP_DEVICE_BLC
    config_blc(isp, metadata);
#endif
#if ESP_VIDEO_ISP_DEVICE_DPC
    config_dpc(isp, metadata);
#endif
    config_sensor_ae_target_level(isp, metadata);

    /* Down: FPS first so new max_exposure is available; up: exposure first then FPS. */
    if (fps_down) {
        config_fps(isp, metadata);
        if (!(metadata->flags & IPA_METADATA_FLAGS_FPS) &&
                (metadata->flags & IPA_METADATA_FLAGS_ET) &&
                isp->sensor.max_exposure > 0 &&
                metadata->exposure > isp->sensor.max_exposure) {
            /* FPS down-shift failed so VTS was not extended: convert ET/GN
             * together into the current exposure window to preserve total exposure. */
            if (isp->sensor_attr.gain) {
                float base_gain = (metadata->flags & IPA_METADATA_FLAGS_GN) ?
                                  metadata->gain : isp->sensor.cur_gain;
                float scaled_gain = base_gain * (float)metadata->exposure / (float)isp->sensor.max_exposure;

                metadata->gain = MIN(scaled_gain, isp->sensor.max_gain);
                metadata->flags |= IPA_METADATA_FLAGS_GN;
            }
            metadata->exposure = isp->sensor.max_exposure;
        }
    }
    config_exposure_and_gain(isp, metadata);
    if (fps_up) {
        config_fps(isp, metadata);
    }
#if CONFIG_ESP_VIDEO_ISP_PIPELINE_CONTROL_CAMERA_MOTOR
    config_motor_position(isp, metadata);
#endif
#if CONFIG_ESP_VIDEO_ENABLE_IRCUT_SUPPORT
    config_ir_cut(isp, metadata);
#endif
#if ISP_PIPELINE_CONTROL_WL_LED
    config_wl_led(isp, metadata);
#endif
}

static void isp_stats_to_ipa_stats(esp_video_isp_stats_t *isp_stat, esp_ipa_stats_t *ipa_stats)
{
    ipa_stats->flags = 0;
    ipa_stats->seq = isp_stat->seq;

    if (isp_stat->flags & ESP_VIDEO_ISP_STATS_FLAG_AE) {
        esp_ipa_stats_ae_t *ipa_ae = &ipa_stats->ae_stats[0];
        isp_ae_result_t *isp_ae = &isp_stat->ae.ae_result;

        for (int i = 0; i < ISP_AE_BLOCK_X_NUM; i++) {
            for (int j = 0; j < ISP_AE_BLOCK_Y_NUM; j++) {
                ipa_ae[i * ISP_AE_BLOCK_Y_NUM + j].luminance = isp_ae->luminance[i][j];
            }
        }
        ipa_stats->flags |= IPA_STATS_FLAGS_AE;
    }

    if (isp_stat->flags & ESP_VIDEO_ISP_STATS_FLAG_AWB) {
        esp_ipa_stats_awb_t *ipa_awb = &ipa_stats->awb_stats[0];
        isp_awb_stat_result_t *isp_awb = &isp_stat->awb.awb_result;

        ipa_awb->counted = isp_awb->white_patch_num;
        ipa_awb->sum_r = isp_awb->sum_r;
        ipa_awb->sum_g = isp_awb->sum_g;
        ipa_awb->sum_b = isp_awb->sum_b;
        ipa_stats->flags |= IPA_STATS_FLAGS_AWB;
#if ESP_VIDEO_ISP_DEVICE_AWB_SUBWIN
        if (isp_stat->flags & ESP_VIDEO_ISP_STATS_FLAG_AWB_SUBWIN) {
            const isp_awb_subwin_stat_result_t *sw = &isp_awb->subwin_result;
            for (int xi = 0; xi < ISP_AWB_SUBWIN_X_NUM; xi++) {
                for (int yj = 0; yj < ISP_AWB_SUBWIN_Y_NUM; yj++) {
                    esp_ipa_stats_awb_t *cell = &ipa_stats->awb_subwin[xi][yj];
                    cell->counted = sw->white_patch_num[xi][yj];
                    cell->sum_r   = sw->sum_r[xi][yj];
                    cell->sum_g   = sw->sum_g[xi][yj];
                    cell->sum_b   = sw->sum_b[xi][yj];
                }
            }
            ipa_stats->flags |= IPA_STATS_FLAGS_AWB_SUBWIN;
        }
#endif
    }

    if (isp_stat->flags & ESP_VIDEO_ISP_STATS_FLAG_HIST) {
        esp_ipa_stats_hist_t *ipa_hist = &ipa_stats->hist_stats[0];
        isp_hist_result_t *isp_hist = &isp_stat->hist.hist_result;

        for (int i = 0; i < ISP_HIST_SEGMENT_NUMS; i++) {
            ipa_hist[i].value = isp_hist->hist_value[i];
        }
        ipa_stats->flags |= IPA_STATS_FLAGS_HIST;
    }

    if (isp_stat->flags & ESP_VIDEO_ISP_STATS_FLAG_SHARPEN) {
        esp_ipa_stats_sharpen_t *ipa_sharpen = &ipa_stats->sharpen_stats;
        esp_isp_sharpen_evt_data_t *isp_sharpen = &isp_stat->sharpen;

        ipa_sharpen->value = isp_sharpen->high_freq_pixel_max;
        ipa_stats->flags |= IPA_STATS_FLAGS_SHARPEN;
    }

    if (isp_stat->flags & ESP_VIDEO_ISP_STATS_FLAG_AF) {
        esp_ipa_stats_af_t *ipa_af = ipa_stats->af_stats;
        isp_af_result_t *isp_af = &isp_stat->af.af_result;

        for (int i = 0; i < ISP_AF_WINDOW_NUM; i++) {
            ipa_af[i].definition = isp_af->definition[i];
            ipa_af[i].luminance = isp_af->luminance[i];
        }
        ipa_stats->flags |= IPA_STATS_FLAGS_AF;
    }
}

static void get_sensor_state(esp_video_isp_t *isp, int index)
{
    int ret;
    struct v4l2_format format;

    if (isp->sensor_attr.awb) {
        isp->isp_stats[index]->flags &= ~ESP_VIDEO_ISP_STATS_FLAG_AWB;
#if ESP_VIDEO_ISP_DEVICE_AWB_SUBWIN
        isp->isp_stats[index]->flags &= ~ESP_VIDEO_ISP_STATS_FLAG_AWB_SUBWIN;
#endif
    }

    memset(&format, 0, sizeof(struct v4l2_format));
    format.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    ret = ioctl(isp->cam_fd, VIDIOC_G_FMT, &format);
    if (ret == 0) {
        isp->sensor.width = format.fmt.pix.width;
        isp->sensor.height = format.fmt.pix.height;
    }

    if (isp->sensor_attr.stats) {
        struct v4l2_ext_controls controls;
        struct v4l2_ext_control control[1];
        esp_cam_sensor_stats_t sensor_stats;

        controls.ctrl_class = V4L2_CID_CAMERA_CLASS;
        controls.count      = 1;
        controls.controls   = control;
        control[0].id       = V4L2_CID_CAMERA_STATS;
        control[0].p_u8     = (uint8_t *)&sensor_stats;
        control[0].size     = sizeof(sensor_stats);
        ret = ioctl(isp->cam_fd, VIDIOC_G_EXT_CTRLS, &controls);
        if (ret == 0) {
            if (isp->sensor_stats_seq != sensor_stats.seq) {
                if (sensor_stats.flags & ESP_CAM_SENSOR_STATS_FLAG_AGC_GAIN) {
                    isp->sensor.cur_gain = sensor_stats.agc_gain;
                }

                if (sensor_stats.flags & ESP_CAM_SENSOR_STATS_FLAG_EXPOSURE) {
                    isp->sensor.cur_exposure = sensor_stats.aec_exp;
                }

                if (sensor_stats.flags & ESP_CAM_SENSOR_STATS_FLAG_WB_GAIN) {
                    isp_awb_stat_result_t *awb = &isp->isp_stats[index]->awb.awb_result;

                    isp->isp_stats[index]->flags |= ESP_VIDEO_ISP_STATS_FLAG_AWB;
#if ESP_VIDEO_ISP_DEVICE_AWB_SUBWIN
                    isp->isp_stats[index]->flags &= ~ESP_VIDEO_ISP_STATS_FLAG_AWB_SUBWIN;
#endif
                    awb->white_patch_num = 1;
                    awb->sum_r = sensor_stats.wb_avg.red_avg;
                    awb->sum_g = sensor_stats.wb_avg.green_avg;
                    awb->sum_b = sensor_stats.wb_avg.blue_avg;
                }

                isp->sensor_stats_seq = sensor_stats.seq;
            }
        }
    }
}

static void isp_stats_to_queue(esp_video_isp_t *isp, esp_video_isp_stats_t *stats)
{
    _lock_acquire(&s_isp_lock);
    if (isp->isp_stats_queue) {
        if (xQueueSend(isp->isp_stats_queue, stats, 0) != pdPASS) {
            ESP_LOGD(TAG, "failed to send ISP statistics to queue");
        }
    }
    _lock_release(&s_isp_lock);
}

/**
 * @brief Refresh IPA sensor parameters after MIPI-CSI stream on starts the ISP.
 *
 * The first statistics buffer of this stream carries
 * ESP_VIDEO_ISP_STATS_FLAG_STARTED. Read the current sensor format and the
 * exposure and gain already programmed by the application, and publish them
 * together. Also re-read VIDIOC_G_MOTOR_FMT so AF uses the Kconfig motor
 * timing published at detect. Leave the IPA pipeline running. Re-initializing
 * it would apply the init metadata again and make the image jump, or stay at
 * a wrong color and brightness.
 */
static void isp_on_processor_started(esp_video_isp_t *isp)
{
    esp_err_t sync_ret;
    esp_err_t ret;

    /*
     * Consume FPS/format notifies before the STARTED sensor refresh.
     * An independent config_cam_sensor() would publish the new cur_fps first,
     * so consume would see prev_fps already equal to the readback and skip
     * the slow-shutter rematch after STREAMOFF + S_PARM + STREAMON.
     */
    _lock_acquire(&s_isp_lock);
    sync_ret = consume_pending_hw_fps_locked(isp);
    /* Read the exposure and gain already programmed by the application. */
    ret = config_cam_sensor(isp->cam_fd, isp, false);
    isp->sensor_stats_seq = 0;
    _lock_release(&s_isp_lock);

    if (sync_ret != ESP_OK) {
        ESP_LOGE(TAG, "failed to sync FPS/format notify after ISP start");
    }
    if (ret == ESP_OK) {
        ESP_LOGD(TAG, "ISP processor started, refresh sensor done");
    } else {
        ESP_LOGE(TAG, "failed to update sensor after ISP start");
    }
}

static void isp_task(void *p)
{
    esp_err_t ret;
    struct v4l2_buffer buf;
    esp_video_isp_t *isp = (esp_video_isp_t *)p;

    while (1) {
        esp_video_isp_stats_t *isp_stats;

        memset(&buf, 0, sizeof(buf));
        buf.type   = V4L2_BUF_TYPE_META_CAPTURE;
        buf.memory = V4L2_MEMORY_MMAP;
        if (ioctl(isp->isp_fd, VIDIOC_DQBUF, &buf) != 0) {
            ESP_LOGE(TAG, "failed to receive video frame");
            continue;
        }

        isp_stats = isp->isp_stats[buf.index];

        if (isp_stats->flags & ESP_VIDEO_ISP_STATS_FLAG_STARTED) {
            isp_on_processor_started(isp);
        }

        get_sensor_state(isp, buf.index);

        isp_stats_to_queue(isp, isp_stats);

        isp_stats_to_ipa_stats(isp_stats, &isp->ipa_stats);
        if (ioctl(isp->isp_fd, VIDIOC_QBUF, &buf) != 0) {
            ESP_LOGE(TAG, "failed to queue video frame");
        }
        print_stats_info(&isp->ipa_stats);

        _lock_acquire(&s_isp_lock);
        /* App VIDIOC_S_PARM may have changed VTS since the last frame. */
        (void)consume_pending_hw_fps_locked(isp);
        isp->metadata.flags = 0;
        {
            esp_ipa_sensor_t ipa_sensor;
            ret = esp_ipa_pipeline_process(isp->ipa_pipeline, &isp->ipa_stats,
                                           isp_ipa_sensor_view(isp, &ipa_sensor), &isp->metadata);
        }
        if (ret == ESP_OK) {
            config_isp_and_camera(isp, &isp->metadata);
        }
        _lock_release(&s_isp_lock);
        if (ret != ESP_OK) {
            ESP_LOGE(TAG, "failed to process image algorithm");
        }
    }

    vTaskDelete(NULL);
}

/**
 * @brief Refresh sensor exposure window, current exposure, FPS, and full-rate exposure ceiling.
 *
 * Used on frequent hardware FPS transitions where sensor format and non-AE
 * capabilities (gain table, motor, IR LED, stats/group controls) are unchanged,
 * and reused by config_cam_sensor() for full initialization and format switches.
 *
 * @param fd            Camera device file descriptor
 * @param isp           ISP pipeline object
 * @param apply_default true: write the control default (pipeline init).
 *                      false: read the current exposure value.
 *
 * @return
 *      - ESP_OK on success
 *      - ESP_ERR_INVALID_STATE if exposure window is unknown (EBUSY); previous window kept
 *      - Others if a supported control cannot be read or written
 */
static esp_err_t refresh_sensor_exposure_and_fps(int fd, esp_video_isp_t *isp, bool apply_default)
{
    esp_err_t ret;
    struct v4l2_query_ext_ctrl qctrl;
    struct v4l2_ext_controls controls;
    struct v4l2_ext_control control[1];
    esp_cam_sensor_format_t sensor_format = {0};
    int64_t exposure_max_reg = 0;
    uint32_t prev_full_max_us = isp->sensor.full_max_exposure;
    bool have_exposure_limits = false;
    bool exposure_window_unknown = false;

    qctrl.id = V4L2_CID_EXPOSURE;
    ret = ioctl(fd, VIDIOC_QUERY_EXT_CTRL, &qctrl);
    if (ret != 0 && errno == EBUSY) {
        /* Driver VTS is unknown: keep the previous exposure window. Finish
         * FPS readback, then fail so the caller retries after VTS recovers.
         * Do not treat this as a missing exposure control. */
        ESP_LOGW(TAG, "sensor exposure window unknown; keep previous limits until VTS recovers");
        exposure_window_unknown = true;
        ret = 0;
    }
    if (ret == 0 && !exposure_window_unknown) {
        bool exposure_value_valid = false;

        memset(&controls, 0, sizeof(controls));
        memset(control, 0, sizeof(control));
        controls.ctrl_class = V4L2_CID_CAMERA_CLASS;
        controls.count      = 1;
        controls.controls   = control;
        control[0].id       = V4L2_CID_EXPOSURE;
        if (apply_default) {
            control[0].value = qctrl.default_value;
            ret = ioctl(fd, VIDIOC_S_EXT_CTRLS, &controls);
            ESP_GOTO_ON_FALSE(ret == 0, ESP_ERR_NOT_SUPPORTED, fail_0, TAG, "failed to set exposure value");
            exposure_value_valid = true;
        } else if (ioctl(fd, VIDIOC_G_EXT_CTRLS, &controls) == 0) {
            exposure_value_valid = true;
        } else {
            /* Query success only means the control exists. OV5647 exposes a write-only AE target. */
            ESP_LOGD(TAG, "V4L2_CID_EXPOSURE value is not readable");
        }

        ret = ioctl(fd, VIDIOC_G_SENSOR_FMT, &sensor_format);
        ESP_GOTO_ON_FALSE(ret == 0, ESP_ERR_NOT_SUPPORTED, fail_0, TAG, "failed to get sensor format");
        ESP_GOTO_ON_FALSE(sensor_format.isp_info, ESP_ERR_NOT_SUPPORTED, fail_0, TAG, "sensor format has no isp_info");

        isp->sensor_tline_ns = sensor_format.isp_info->isp_v1_info.tline_ns;
        isp->sensor.tline_ns = isp->sensor_tline_ns;
        isp->sensor.min_exposure = REG_TO_US(qctrl.minimum, isp);
        isp->sensor.max_exposure = REG_TO_US(qctrl.maximum, isp);
        isp->sensor.step_exposure = REG_TO_US(qctrl.step, isp);
        isp->sensor.max_fps = sensor_format.fps;
        isp->sensor_attr.exposure = 1;
        exposure_max_reg = qctrl.maximum;
        have_exposure_limits = true;
        if (exposure_value_valid) {
            isp->prev_exposure_val = control[0].value;
            isp->sensor.cur_exposure = REG_TO_US(control[0].value, isp);
        }

        ESP_LOGD(TAG, "Exposure time:");
        ESP_LOGD(TAG, "  tline:   %"PRIu32, isp->sensor_tline_ns);
        ESP_LOGD(TAG, "  min:     %"PRIi64, qctrl.minimum);
        ESP_LOGD(TAG, "  max:     %"PRIi64, qctrl.maximum);
        ESP_LOGD(TAG, "  step:    %"PRIu64, qctrl.step);
        if (exposure_value_valid) {
            ESP_LOGD(TAG, "  current: %"PRIi32, control[0].value);
        }
    } else if (!exposure_window_unknown) {
        ESP_LOGD(TAG, "V4L2_CID_EXPOSURE is not supported");

        /**
         * If the exposure is not supported by the sensor, set the default value to 1 for esp_ipa
         */

        isp->sensor.cur_exposure = 1;
        isp->sensor.min_exposure = 1;
        isp->sensor.max_exposure = 1;
        isp->sensor.full_max_exposure = 1;
        isp->sensor.step_exposure = 0;
        isp->sensor.tline_ns = 0;
        isp->sensor_attr.exposure = 0;
    }

    if (isp_cam_uses_hw_fps(isp)) {
        struct v4l2_streamparm sparm = {
            .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
        };
        int gparm_ret = ioctl(fd, VIDIOC_G_PARM, &sparm);
        int gparm_errno = (gparm_ret != 0) ? errno : 0;

        if (gparm_ret == 0 &&
                (sparm.parm.capture.capability & V4L2_CAP_TIMEPERFRAME) &&
                sparm.parm.capture.timeperframe.numerator > 0) {
            isp->sensor.cur_fps = sparm.parm.capture.timeperframe.denominator /
                                  sparm.parm.capture.timeperframe.numerator;
            if (isp->sensor.max_fps == 0) {
                isp->sensor.max_fps = isp->sensor.cur_fps;
            }
            ESP_LOGD(TAG, "Sensor FPS: cur=%" PRIu32 " max=%" PRIu32,
                     isp->sensor.cur_fps, isp->sensor.max_fps);
        } else if (gparm_errno == ESRCH) {
            /* Hardware FPS control is not supported; mode FPS is the sensor rate. */
            if (isp->sensor.max_fps > 0) {
                isp->sensor.cur_fps = isp->sensor.max_fps;
                ESP_LOGD(TAG, "Sensor FPS: cur=max=%" PRIu32 " (G_PARM unsupported)",
                         isp->sensor.max_fps);
            } else {
                ESP_LOGD(TAG, "Sensor FPS unknown (max_fps=0); slow_shutter disabled until set");
            }
        } else {
            /* FPS control exists, but VTS timing is unknown. Do not invent max_fps. */
            isp->sensor.cur_fps = 0;
            ESP_LOGW(TAG, "Sensor FPS unknown (G_PARM errno=%d); slow_shutter idle until timing recovers",
                     gparm_errno);
        }
    } else {
        /*
         * G_PARM reports the skipped delivery rate. IPA needs the sensor CSI
         * period (mode fps); software skip does not change VTS / exposure.
         */
        if (isp->sensor.max_fps == 0) {
            esp_cam_sensor_format_t fmt_fps = {0};

            if (ioctl(fd, VIDIOC_G_SENSOR_FMT, &fmt_fps) == 0 && fmt_fps.fps > 0) {
                isp->sensor.max_fps = fmt_fps.fps;
            }
        }
        if (isp->sensor.max_fps > 0) {
            isp->sensor.cur_fps = isp->sensor.max_fps;
            ESP_LOGD(TAG, "Sensor FPS: cur=max=%" PRIu32 " (software skip; not G_PARM delivery rate)",
                     isp->sensor.max_fps);
        } else {
            ESP_LOGD(TAG, "Sensor FPS unknown (max_fps=0); slow_shutter disabled until set");
        }
    }

    if (have_exposure_limits) {
        isp->sensor.full_max_exposure = resolve_full_max_exposure_us(isp, fd, &sensor_format,
                                        exposure_max_reg,
                                        prev_full_max_us);
        sensor_mode_store(isp, &sensor_format);
        ESP_LOGD(TAG, "  full_max: %" PRIu32 " (cur_fps=%" PRIu32 " max_fps=%" PRIu32 ")",
                 isp->sensor.full_max_exposure, isp->sensor.cur_fps, isp->sensor.max_fps);
    }

    if (exposure_window_unknown) {
        return ESP_ERR_INVALID_STATE;
    }

    return ESP_OK;

fail_0:
    return ret;
}

/**
 * @brief Query camera controls and fill IPA sensor parameters.
 *
 * @param fd             Camera device file descriptor
 * @param isp            ISP pipeline object
 * @param apply_default  true: write the control default (pipeline init).
 *                       false: read the current exposure and gain (stream start).
 *                       Stream start must not overwrite values restored or set
 *                       by the application before VIDIOC_STREAMON.
 *
 * @return
 *      - ESP_OK on success
 *      - Others if a supported control cannot be read or written
 */
static esp_err_t config_cam_sensor(int fd, esp_video_isp_t *isp, bool apply_default)
{
    esp_err_t ret;
    struct v4l2_format format;
    struct v4l2_query_ext_ctrl qctrl;
    struct v4l2_ext_controls controls;
    struct v4l2_ext_control control[1];
#if CONFIG_ESP_VIDEO_ISP_PIPELINE_CONTROL_CAMERA_MOTOR
    esp_cam_motor_format_t motor_format;
#endif

    qctrl.id = V4L2_CID_GAIN;
    ret = ioctl(fd, VIDIOC_QUERY_EXT_CTRL, &qctrl);
    if (ret == 0) {
        memset(&controls, 0, sizeof(controls));
        memset(control, 0, sizeof(control));
        controls.ctrl_class = V4L2_CID_USER_CLASS;
        controls.count      = 1;
        controls.controls   = control;
        control[0].id       = V4L2_CID_GAIN;
        if (apply_default) {
            control[0].value = qctrl.default_value;
            ret = ioctl(fd, VIDIOC_S_EXT_CTRLS, &controls);
            ESP_GOTO_ON_FALSE(ret == 0, ESP_ERR_NOT_SUPPORTED, fail_0, TAG, "failed to set gain");
        } else {
            ret = ioctl(fd, VIDIOC_G_EXT_CTRLS, &controls);
            ESP_GOTO_ON_FALSE(ret == 0, ESP_ERR_NOT_SUPPORTED, fail_0, TAG, "failed to get gain");
            isp->prev_gain_index = control[0].value;
        }

        isp->sensor.min_gain = 1.0;
        if (qctrl.type == V4L2_CTRL_TYPE_INTEGER) {
            isp->sensor.max_gain  = (float)qctrl.maximum / qctrl.minimum;
            isp->sensor.cur_gain  = (float)control[0].value / qctrl.minimum;
            isp->sensor.step_gain = (float)qctrl.step / qctrl.minimum;
        } else if (qctrl.type == V4L2_CTRL_TYPE_INTEGER_MENU) {
            int64_t min;
            struct v4l2_querymenu qmenu;

            qmenu.id = V4L2_CID_GAIN;
            qmenu.index = qctrl.minimum;
            ret = ioctl(fd, VIDIOC_QUERYMENU, &qmenu);
            ESP_GOTO_ON_FALSE(ret == 0, ESP_ERR_NOT_SUPPORTED, fail_0, TAG, "failed to query gain min menu");
            min = qmenu.value;

            qmenu.index = qctrl.maximum;
            ret = ioctl(fd, VIDIOC_QUERYMENU, &qmenu);
            ESP_GOTO_ON_FALSE(ret == 0, ESP_ERR_NOT_SUPPORTED, fail_0, TAG, "failed to query gain max menu");
            isp->sensor.max_gain = (float)qmenu.value / min;

            qmenu.index = control[0].value;
            ret = ioctl(fd, VIDIOC_QUERYMENU, &qmenu);
            ESP_GOTO_ON_FALSE(ret == 0, ESP_ERR_NOT_SUPPORTED, fail_0, TAG, "failed to query gain current menu");
            isp->sensor.cur_gain = (float)qmenu.value / min;

            isp->sensor.step_gain = 0.0;
        }

        isp->sensor_attr.gain = 1;

        ESP_LOGD(TAG, "Sensor gain:");
        ESP_LOGD(TAG, "  min:     %0.4f", isp->sensor.min_gain);
        ESP_LOGD(TAG, "  max:     %0.4f", isp->sensor.max_gain);
        ESP_LOGD(TAG, "  step:    %0.4f", isp->sensor.step_gain);
        ESP_LOGD(TAG, "  current: %0.4f", isp->sensor.cur_gain);
    } else {
        ESP_LOGD(TAG, "V4L2_CID_GAIN is not supported");

        /**
         * If the gain is not supported by the sensor, set the default value to 1.0 for esp_ipa
         */

        isp->sensor.cur_gain = 1.0;
        isp->sensor.min_gain = 1.0;
        isp->sensor.max_gain = 1.0;
        isp->sensor.step_gain = 0.0;
        isp->sensor_attr.gain = 0;
    }

    bool exposure_window_unknown = false;

    ret = refresh_sensor_exposure_and_fps(fd, isp, apply_default);
    if (ret == ESP_ERR_INVALID_STATE) {
        exposure_window_unknown = true;
    } else if (ret != ESP_OK) {
        goto fail_0;
    }

    qctrl.id = V4L2_CID_CAMERA_STATS;
    ret = ioctl(fd, VIDIOC_QUERY_EXT_CTRL, &qctrl);
    if (ret == 0) {
        esp_cam_sensor_stats_t sensor_stats;

        controls.ctrl_class = V4L2_CID_CAMERA_CLASS;
        controls.count      = 1;
        controls.controls   = control;
        control[0].id       = V4L2_CID_CAMERA_STATS;
        control[0].p_u8     = (uint8_t *)&sensor_stats;
        control[0].size     = sizeof(sensor_stats);
        ret = ioctl(fd, VIDIOC_G_EXT_CTRLS, &controls);
        ESP_GOTO_ON_FALSE(ret == 0, ESP_ERR_NOT_SUPPORTED, fail_0, TAG, "failed to get sensor statistics");

        if (sensor_stats.flags & ESP_CAM_SENSOR_STATS_FLAG_WB_GAIN) {
            isp->sensor_attr.awb = 1;
        }

        isp->sensor_attr.stats = 1;
    } else {
        ESP_LOGD(TAG, "V4L2_CID_CAMERA_STATS is not supported");
    }

    qctrl.id = V4L2_CID_CAMERA_GROUP;
    ret = ioctl(fd, VIDIOC_QUERY_EXT_CTRL, &qctrl);
    if (ret == 0) {
        isp->sensor_attr.group = 1;
    } else {
        ESP_LOGD(TAG, "V4L2_CID_CAMERA_GROUP is not supported");
    }

    qctrl.id = V4L2_CID_CAMERA_AE_LEVEL;
    ret = ioctl(fd, VIDIOC_QUERY_EXT_CTRL, &qctrl);
    if (ret == 0) {
        isp->sensor_attr.ae_level = 1;

        controls.ctrl_class = V4L2_CID_CAMERA_CLASS;
        controls.count      = 1;
        controls.controls   = control;
        control[0].id       = V4L2_CID_CAMERA_AE_LEVEL;
        control[0].value    = 0;
        ret = ioctl(fd, VIDIOC_G_EXT_CTRLS, &controls);
        ESP_GOTO_ON_FALSE(ret == 0, ESP_ERR_NOT_SUPPORTED, fail_0, TAG, "failed to get AE target level");

        isp->sensor.min_ae_target_level = qctrl.minimum;
        isp->sensor.max_ae_target_level = qctrl.maximum;
        isp->sensor.step_ae_target_level = qctrl.step;
        isp->sensor.cur_ae_target_level = control[0].value;

        ESP_LOGD(TAG, "AE target level:");
        ESP_LOGD(TAG, "  min:     %"PRIi64, qctrl.minimum);
        ESP_LOGD(TAG, "  max:     %"PRIi64, qctrl.maximum);
        ESP_LOGD(TAG, "  step:    %"PRIu64, qctrl.step);
        ESP_LOGD(TAG, "  current: %"PRIi32, control[0].value);
    } else {
        ESP_LOGD(TAG, "V4L2_CID_CAMERA_AE_LEVEL is not supported");
    }

#if CONFIG_ESP_VIDEO_ENABLE_LED_SUPPORT
    qctrl.id = V4L2_CID_IR_LED_BRIGHTNESS;
    ret = ioctl(fd, VIDIOC_QUERY_EXT_CTRL, &qctrl);
    if (ret == 0) {
        isp->sensor_attr.ir_led = 1;
        isp->sensor.ir_led_brightness.min = (qctrl.minimum > 0) ? (uint32_t)qctrl.minimum : 0;
        isp->sensor.ir_led_brightness.max = (qctrl.maximum > 0) ? (uint32_t)qctrl.maximum : 0;
        isp->sensor.ir_led_brightness.step = (uint32_t)qctrl.step;

        controls.ctrl_class = V4L2_CID_USER_CLASS;
        controls.count      = 1;
        controls.controls   = control;
        control[0].id       = V4L2_CID_IR_LED_BRIGHTNESS;
        control[0].value    = 0;
        ret = ioctl(fd, VIDIOC_G_EXT_CTRLS, &controls);
        ESP_GOTO_ON_FALSE(ret == 0, ESP_ERR_NOT_SUPPORTED, fail_0, TAG, "failed to get IR LED brightness");
        isp->sensor.ir_led_brightness.cur = (control[0].value > 0) ? (uint32_t)control[0].value : 0;
        isp->sensor.ir_led_on = control[0].value > (int32_t)isp->sensor.ir_led_brightness.min;

        ESP_LOGD(TAG, "IR LED brightness:");
        ESP_LOGD(TAG, "  min: %" PRIu32, isp->sensor.ir_led_brightness.min);
        ESP_LOGD(TAG, "  max: %" PRIu32, isp->sensor.ir_led_brightness.max);
        ESP_LOGD(TAG, "  step: %" PRIu32, isp->sensor.ir_led_brightness.step);
        ESP_LOGD(TAG, "  current: %" PRIu32 " on=%d", isp->sensor.ir_led_brightness.cur, isp->sensor.ir_led_on);
    } else {
        ESP_LOGD(TAG, "V4L2_CID_IR_LED_BRIGHTNESS is not supported");
        isp->sensor_attr.ir_led = 0;
        isp->sensor.ir_led_on = false;
        memset(&isp->sensor.ir_led_brightness, 0, sizeof(isp->sensor.ir_led_brightness));
    }
#endif

#if CONFIG_ESP_VIDEO_ISP_PIPELINE_CONTROL_CAMERA_MOTOR
    qctrl.id = V4L2_CID_MOTOR_START_TIME;
    ret = ioctl(fd, VIDIOC_QUERY_EXT_CTRL, &qctrl);
    if (ret == 0) {
        isp->sensor_attr.af_stime = 1;
    } else {
        ESP_LOGD(TAG, "V4L2_CID_MOTOR_START_TIME is not supported");
    }

    qctrl.id = V4L2_CID_FOCUS_ABSOLUTE;
    ret = ioctl(fd, VIDIOC_QUERY_EXT_CTRL, &qctrl);
    if (ret == 0) {
        controls.ctrl_class = V4L2_CID_CAMERA_CLASS;
        controls.count      = 1;
        controls.controls   = control;
        control[0].id       = V4L2_CID_FOCUS_ABSOLUTE;
        control[0].value    = 0;
        ret = ioctl(fd, VIDIOC_G_EXT_CTRLS, &controls);
        ESP_GOTO_ON_FALSE(ret == 0, ESP_ERR_NOT_SUPPORTED, fail_0, TAG, "failed to get AF absolute position code");

        isp->sensor.focus_info = &isp->focus_info;
        isp->sensor_attr.focus = 1;

        isp->focus_info.min_pos = qctrl.minimum;
        isp->focus_info.max_pos = qctrl.maximum;
        isp->focus_info.step_pos = qctrl.step;
        isp->focus_info.cur_pos = control[0].value;
        isp->focus_info.mode = 0;

        ESP_LOGD(TAG, "AF absolute position code:");
        ESP_LOGD(TAG, "  min:     %"PRIi64, qctrl.minimum);
        ESP_LOGD(TAG, "  max:     %"PRIi64, qctrl.maximum);
        ESP_LOGD(TAG, "  step:    %"PRIu64, qctrl.step);
        ESP_LOGD(TAG, "  current: %"PRIi32, control[0].value);
    } else {
        ESP_LOGD(TAG, "V4L2_CID_FOCUS_ABSOLUTE is not supported");
    }

    /* Read the Kconfig motor format published at detect. Runtime set is not
     * supported; IPA uses this timing for AF. */
    ret = ioctl(fd, VIDIOC_G_MOTOR_FMT, &motor_format);
    if (ret == 0) {
        isp->focus_info.period_in_us = motor_format.step_period.period_in_us;
        isp->focus_info.codes_per_step = motor_format.step_period.codes_per_step;
        isp->focus_info.mode = (uint8_t)motor_format.mode;
    } else if (isp->sensor_attr.focus) {
        ESP_LOGW(TAG, "VIDIOC_G_MOTOR_FMT is not supported");
    } else {
        ESP_LOGD(TAG, "VIDIOC_G_MOTOR_FMT is not supported");
    }

#if CONFIG_ESP_IPA_AF_ALGORITHM
    if (!isp->sensor.focus_info) {
        /* Motor compiled in but not detected: keep IPA AF init alive. */
        isp->sensor.focus_info = &isp->focus_info;
        isp->focus_info.min_pos = 0;
        isp->focus_info.max_pos = 1;
        isp->focus_info.step_pos = 1;
        isp->focus_info.cur_pos = 0;
        isp->focus_info.codes_per_step = 1;
        isp->focus_info.period_in_us = 1000;
        isp->focus_info.mode = ESP_CAM_MOTOR_LSC_MODE;
    }
#endif
#elif CONFIG_ESP_IPA_AF_ALGORITHM
    isp->sensor.focus_info = &isp->focus_info;

    isp->focus_info.min_pos = 0;
    isp->focus_info.max_pos = 1;
    isp->focus_info.step_pos = 1;
    isp->focus_info.cur_pos = 0;
    isp->focus_info.codes_per_step = 1;
    isp->focus_info.period_in_us = 1000;
    isp->focus_info.mode = ESP_CAM_MOTOR_LSC_MODE;
#endif

    memset(&format, 0, sizeof(struct v4l2_format));
    format.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    ret = ioctl(fd, VIDIOC_G_FMT, &format);
    if (ret == 0) {
        isp->sensor.width = format.fmt.pix.width;
        isp->sensor.height = format.fmt.pix.height;
    }

    if (exposure_window_unknown) {
        return ESP_ERR_INVALID_STATE;
    }

    return ESP_OK;

fail_0:
    return ret;
}

static esp_err_t init_cam_dev(const esp_video_isp_config_t *config, esp_video_isp_t *isp)
{
    int fd;
    int owner = 0;
    esp_err_t ret;

    fd = open(config->cam_dev, O_RDWR);
    ESP_RETURN_ON_FALSE(fd > 0, ESP_ERR_INVALID_ARG, TAG, "failed to open %s", config->cam_dev);
    print_dev_info(fd);

    ret = ioctl(fd, VIDIOC_SET_OWNER, &owner);
    ESP_GOTO_ON_FALSE(ret == 0, ESP_ERR_NOT_SUPPORTED, fail_0, TAG, "failed to set owner");

    {
        struct v4l2_capability cap = {0};

        ESP_GOTO_ON_FALSE(ioctl(fd, VIDIOC_QUERYCAP, &cap) == 0, ESP_FAIL, fail_0, TAG,
                          "failed to query camera capability");
        isp->cam_video = esp_video_device_get_object((const char *)cap.card);
        ESP_GOTO_ON_FALSE(isp->cam_video, ESP_ERR_INVALID_STATE, fail_0, TAG,
                          "failed to bind camera %s", cap.card);
    }

    /* Snapshot before the initial readback: notifies from a previous instance
     * are absorbed here, while any S_PARM/S_SENSOR_FMT racing with
     * config_cam_sensor() stays pending for consume_pending_hw_fps_locked(). */
    isp_cam_hw_fps_snapshot(isp, &isp->hw_fps_sync);
    isp->format_sync_gen = isp_cam_format_gen(isp);

    ESP_GOTO_ON_ERROR(config_cam_sensor(fd, isp, true), fail_0, TAG, "failed to configure sensor");

    isp->cam_fd = fd;

    return ESP_OK;

fail_0:
    close(fd);
    return ret;
}

static esp_err_t init_isp_dev(const esp_video_isp_config_t *config, esp_video_isp_t *isp)
{
    int fd;
    esp_err_t ret;
    struct v4l2_requestbuffers req;
    int type = V4L2_BUF_TYPE_META_CAPTURE;

    fd = open(config->isp_dev, O_RDWR);
    ESP_RETURN_ON_FALSE(fd > 0, ESP_ERR_INVALID_ARG, TAG, "failed to open %s", config->isp_dev);
    print_dev_info(fd);

#if CONFIG_ESP_VIDEO_ENABLE_IRCUT_SUPPORT
    {
        struct v4l2_ext_controls controls;
        struct v4l2_ext_control control[1];

        memset(&controls, 0, sizeof(controls));
        memset(&control, 0, sizeof(control));
        controls.ctrl_class = V4L2_CID_USER_CLASS;
        controls.count = 1;
        controls.controls = control;
        control[0].id = V4L2_CID_SATURATION;
        ret = ioctl(fd, VIDIOC_G_EXT_CTRLS, &controls);
        ESP_GOTO_ON_FALSE(ret == 0, ESP_FAIL, fail_0, TAG, "failed to get saturation");
        isp->sensor.cur_saturation = control[0].value;
    }
#endif

    memset(&req, 0, sizeof(req));
    req.count  = ISP_METADATA_BUFFER_COUNT;
    req.type   = type;
    req.memory = V4L2_MEMORY_MMAP;
    ret = ioctl(fd, VIDIOC_REQBUFS, &req);
    ESP_GOTO_ON_FALSE(ret == 0, ESP_FAIL, fail_0, TAG, "failed to require buffer");

    for (int i = 0; i < ISP_METADATA_BUFFER_COUNT; i++) {
        struct v4l2_buffer buf;

        memset(&buf, 0, sizeof(buf));
        buf.type        = type;
        buf.memory      = V4L2_MEMORY_MMAP;
        buf.index       = i;
        ret = ioctl(fd, VIDIOC_QUERYBUF, &buf);
        ESP_GOTO_ON_FALSE(ret == 0, ESP_FAIL, fail_0, TAG, "failed to query buffer");

        isp->isp_stats[i] = (esp_video_isp_stats_t *)mmap(NULL, buf.length, PROT_READ | PROT_WRITE,
                            MAP_SHARED, fd, buf.m.offset);
        ESP_GOTO_ON_FALSE(isp->isp_stats[i] != NULL, ESP_FAIL, fail_0, TAG, "failed to map buffer");

        ret = ioctl(fd, VIDIOC_QBUF, &buf);
        ESP_GOTO_ON_FALSE(ret == 0, ESP_FAIL, fail_0, TAG, "failed to queue buffer");
    }

    ret = ioctl(fd, VIDIOC_STREAMON, &type);
    ESP_GOTO_ON_FALSE(ret == 0, ESP_FAIL, fail_0, TAG, "failed to start stream");

    isp->isp_fd = fd;

    return ESP_OK;

fail_0:
    close(fd);
    return ret;
}

/**
 * @brief Initialize and start ISP system module.
 *
 * @param config ISP configuration
 *
 * @return
 *      - ESP_OK on success
 *      - Others if failed
 */
esp_err_t esp_video_isp_pipeline_init(const esp_video_isp_config_t *config)
{
    esp_err_t ret;
    esp_video_isp_t *isp;
    esp_ipa_metadata_t metadata;

    if (!config || !config->isp_dev || !config->cam_dev ||
            !config->ipa_config) {
        ESP_LOGE(TAG, "failed to check ISP configuration");
        return ESP_ERR_INVALID_ARG;
    }

    _lock_acquire(&s_isp_lock);

    if (s_esp_video_isp) {
        ESP_LOGE(TAG, "ISP controller is already initialized");
        _lock_release(&s_isp_lock);
        return ESP_ERR_INVALID_STATE;
    }

#if LOG_LOCAL_LEVEL >= ESP_LOG_DEBUG
    esp_log_level_set(TAG, ESP_LOG_DEBUG);
#endif

    isp = calloc(1, sizeof(esp_video_isp_t));
    if (!isp) {
        ESP_LOGE(TAG, "failed to malloc isp");
        _lock_release(&s_isp_lock);
        return ESP_ERR_NO_MEM;
    }

#if ESP_VIDEO_FPS_CTRL_HW_ENABLED
    s_ipa_sparm_task = NULL;
#if CONFIG_ESP_VIDEO_TEST_HOOKS
    s_test_ipa_sparm_stall_armed = false;
    s_test_ipa_sparm_stall_reached = false;
    s_test_ipa_sparm_stall_release = false;
    s_test_hw_fps_publish_stall_armed = false;
    s_test_hw_fps_publish_stall_reached = false;
    s_test_hw_fps_publish_stall_release = false;
    s_test_hw_fps_snapshot_waiting = false;
    s_test_ipa_hw_write_stall_armed = false;
    s_test_ipa_hw_write_stall_reached = false;
    s_test_ipa_hw_write_stall_release = false;
#endif
#endif

    ESP_GOTO_ON_ERROR(esp_ipa_pipeline_create(config->ipa_config, &isp->ipa_pipeline),
                      fail_0, TAG, "failed to create IPA pipeline");

    ESP_GOTO_ON_ERROR(init_cam_dev(config, isp), fail_1, TAG, "failed to initialize camera device");
    ESP_GOTO_ON_ERROR(init_isp_dev(config, isp), fail_2, TAG, "failed to initialize ISP device");

    metadata.flags = 0;
    {
        esp_ipa_sensor_t ipa_sensor;
        ESP_GOTO_ON_ERROR(esp_ipa_pipeline_init(isp->ipa_pipeline,
                                                isp_ipa_sensor_view(isp, &ipa_sensor), &metadata),
                          fail_3, TAG, "failed to initialize IPA pipeline");
    }
    config_isp_and_camera(isp, &metadata);

    /* A format or FPS change during init is read back before the task runs. */
    (void)consume_pending_hw_fps_locked(isp);

    /**
     * If CONFIG_ISP_PIPELINE_CONTROLLER_TASK_STACK_USE_PSRAM is enabled, the ISP controller task stack
     * will be allocated in PSRAM instead of DRAM. This reduces DRAM usage but may introduce slight
     * performance overhead due to slower PSRAM access.
     */
#if CONFIG_ISP_PIPELINE_CONTROLLER_TASK_STACK_USE_PSRAM
    StaticTask_t *task_ptr = heap_caps_malloc(sizeof(StaticTask_t), MALLOC_CAP_INTERNAL);
    ESP_GOTO_ON_FALSE(task_ptr, ESP_ERR_NO_MEM, fail_3, TAG, "failed to malloc task");

    StackType_t *task_stack_ptr = heap_caps_malloc(ISP_TASK_STACK_SIZE * sizeof(StackType_t), MALLOC_CAP_SPIRAM);
    ESP_GOTO_ON_FALSE(task_stack_ptr, ESP_ERR_NO_MEM, fail_4, TAG, "failed to malloc task stack");

    isp->task_handler = xTaskCreateStatic(isp_task, ISP_TASK_NAME, ISP_TASK_STACK_SIZE,
                                          isp, ISP_TASK_PRIORITY, task_stack_ptr, task_ptr);
    ESP_GOTO_ON_FALSE(isp->task_handler != NULL, ESP_ERR_NO_MEM,
                      fail_5, TAG, "failed to create ISP static task");

    isp->task_ptr = task_ptr;
    isp->task_stack_ptr = task_stack_ptr;
#else
    ESP_GOTO_ON_FALSE(xTaskCreate(isp_task, ISP_TASK_NAME, ISP_TASK_STACK_SIZE, isp, ISP_TASK_PRIORITY, &isp->task_handler) == pdPASS,
                      ESP_ERR_NO_MEM, fail_3, TAG, "failed to create ISP task");
#endif

    s_esp_video_isp = isp;
    _lock_release(&s_isp_lock);
    return ESP_OK;

#if CONFIG_ISP_PIPELINE_CONTROLLER_TASK_STACK_USE_PSRAM
fail_5:
    heap_caps_free(task_stack_ptr);
fail_4:
    heap_caps_free(task_ptr);
#endif
fail_3:
    close(isp->isp_fd);
fail_2:
    close(isp->cam_fd);
fail_1:
    esp_ipa_pipeline_destroy(isp->ipa_pipeline);
fail_0:
    free(isp);
    _lock_release(&s_isp_lock);
    return ret;
}

/**
 * @brief Deinitialize ISP system module.
 *
 * @param None
 *
 * @return
 *      - ESP_OK on success
 *      - Others if failed
 */
esp_err_t esp_video_isp_pipeline_deinit(void)
{
    int ret;
    int owner = 1;
    int type = V4L2_BUF_TYPE_META_CAPTURE;

    _lock_acquire(&s_isp_lock);

    ESP_GOTO_ON_FALSE(s_esp_video_isp, ESP_FAIL, fail_0, TAG, "ISP controller is not initialized");
    ESP_GOTO_ON_FALSE(s_esp_video_isp->isp_stats_queue_is_receiving == false, ESP_FAIL, fail_0, TAG, "ISP statistics queue is receiving");

    esp_video_isp_t *isp = s_esp_video_isp;

    ret = ioctl(isp->isp_fd, VIDIOC_STREAMOFF, &type);
    ESP_GOTO_ON_FALSE(ret == 0, ESP_FAIL, fail_0, TAG, "failed to stop stream");
    vTaskDelay(ISP_METADATA_BUFFER_COUNT * 50 / portTICK_PERIOD_MS);

    /**
     * Set owner=1 to the camera sensor to avoid closing the camera sensor although the application is using it.
     */
    ret = ioctl(isp->cam_fd, VIDIOC_SET_OWNER, &owner);
    ESP_GOTO_ON_FALSE(ret == 0, ESP_ERR_NOT_SUPPORTED, fail_0, TAG, "failed to set owner=1");

    vTaskDelete(isp->task_handler);
    vTaskDelay(1);
#if CONFIG_ISP_PIPELINE_CONTROLLER_TASK_STACK_USE_PSRAM
    heap_caps_free(isp->task_ptr);
    heap_caps_free(isp->task_stack_ptr);
#endif

    ESP_GOTO_ON_FALSE(close(isp->isp_fd) == 0, ESP_FAIL, fail_0, TAG, "failed to close ISP");
    ESP_GOTO_ON_FALSE(close(isp->cam_fd) == 0, ESP_FAIL, fail_0, TAG, "failed to close camera sensor");
    ESP_GOTO_ON_ERROR(esp_ipa_pipeline_destroy(isp->ipa_pipeline), fail_0, TAG, "failed to destroy pipeline");

    if (isp->isp_stats_queue) {
        vQueueDelete(isp->isp_stats_queue);
        isp->isp_stats_queue = NULL;
    }

    free(isp);
    s_esp_video_isp = NULL;

    _lock_release(&s_isp_lock);
    return ESP_OK;

fail_0:
    _lock_release(&s_isp_lock);
    return ESP_FAIL;
}

/**
 * @brief Check if ISP pipeline is initialized.
 *
 * @return
 *      - true if ISP pipeline is initialized
 *      - false if ISP pipeline is not initialized
 */
bool esp_video_isp_pipeline_is_initialized(void)
{
    _lock_acquire(&s_isp_lock);
    bool is_initialized = s_esp_video_isp != NULL;
    _lock_release(&s_isp_lock);

    return is_initialized;
}

/**
 * @brief Set AGC status.
 *
 * @param status AGC status
 *
 * @return
 *      - ESP_OK on success
 *      - Others if failed
 */
esp_err_t esp_video_isp_pipeline_set_agc_status(esp_video_isp_pipeline_agc_status_t status)
{
    esp_err_t ret = ESP_ERR_INVALID_STATE;

    _lock_acquire(&s_isp_lock);
    if (s_esp_video_isp) {
        int value = status;

        ret = esp_ipa_pipeline_ioctl(s_esp_video_isp->ipa_pipeline, ESP_IPA_AGC_S_STATUS, &value);
    } else {
        ESP_LOGD(TAG, "ISP controller is not initialized");
    }
    _lock_release(&s_isp_lock);

    return ret;
}

/**
 * @brief Get AGC status.
 *
 * @param status Pointer to store AGC status
 *
 * @return
 *      - ESP_OK on success
 *      - Others if failed
 */
esp_err_t esp_video_isp_pipeline_get_agc_status(esp_video_isp_pipeline_agc_status_t *status)
{
    esp_err_t ret = ESP_ERR_INVALID_STATE;

    ESP_RETURN_ON_FALSE(status, ESP_ERR_INVALID_ARG, TAG, "status is NULL");

    _lock_acquire(&s_isp_lock);
    if (s_esp_video_isp) {
        int value;

        ret = esp_ipa_pipeline_ioctl(s_esp_video_isp->ipa_pipeline, ESP_IPA_AGC_G_STATUS, &value);
        if (ret == ESP_OK) {
            *status = value;
        }
    } else {
        ESP_LOGD(TAG, "ISP controller is not initialized");
    }
    _lock_release(&s_isp_lock);

    return ret;
}

static void isp_pipeline_fill_windows(isp_window_t *windows, int num, uint32_t left, uint32_t top, uint32_t width, uint32_t height)
{
    for (int i = 0; i < num; i++) {
        windows[i].top_left.x = left;
        windows[i].top_left.y = top;
        windows[i].btm_right.x = left + width - 1;
        windows[i].btm_right.y = top + height - 1;
    }
}

static esp_err_t isp_pipeline_set_statistics_window(esp_video_isp_t *isp, uint32_t target_windows, uint32_t left, uint32_t top, uint32_t width, uint32_t height)
{
    struct v4l2_ext_controls controls = {
        .ctrl_class = V4L2_CID_USER_CLASS,
        .count = 1,
    };
    struct v4l2_ext_control control;
    int fd = isp->isp_fd;

    controls.controls = &control;

    if (target_windows & ESP_VIDEO_ISP_AF_STATS_WIN) {
        esp_video_isp_af_t af;

        control.id = V4L2_CID_USER_ESP_ISP_AF;
        control.p_u8 = (uint8_t *)&af;
        ESP_RETURN_ON_FALSE(ioctl(fd, VIDIOC_G_EXT_CTRLS, &controls) == 0, ESP_FAIL, TAG, "failed to get AF statistics window");

        isp_pipeline_fill_windows(af.windows, ISP_AF_WINDOW_NUM, left, top, width, height);
        ESP_RETURN_ON_FALSE(ioctl(fd, VIDIOC_S_EXT_CTRLS, &controls) == 0, ESP_FAIL, TAG, "failed to set AF statistics window");
    }

    if (target_windows & ESP_VIDEO_ISP_AE_STATS_WIN) {
        esp_video_isp_ae_t ae;

        control.id = V4L2_CID_USER_ESP_ISP_AE;
        control.p_u8 = (uint8_t *)&ae;
        ESP_RETURN_ON_FALSE(ioctl(fd, VIDIOC_G_EXT_CTRLS, &controls) == 0, ESP_FAIL, TAG, "failed to get AE statistics window");

        isp_pipeline_fill_windows(ae.windows, ISP_AE_WINDOW_NUM, left, top, width, height);
        ESP_RETURN_ON_FALSE(ioctl(fd, VIDIOC_S_EXT_CTRLS, &controls) == 0, ESP_FAIL, TAG, "failed to set AE statistics window");
    }

    if (target_windows & ESP_VIDEO_ISP_HIST_STATS_WIN) {
        esp_video_isp_hist_t hist;

        control.id = V4L2_CID_USER_ESP_ISP_HIST;
        control.p_u8 = (uint8_t *)&hist;
        ESP_RETURN_ON_FALSE(ioctl(fd, VIDIOC_G_EXT_CTRLS, &controls) == 0, ESP_FAIL, TAG, "failed to get HIST statistics window");

        isp_pipeline_fill_windows(hist.windows, ISP_HIST_WINDOW_NUM, left, top, width, height);
        ESP_RETURN_ON_FALSE(ioctl(fd, VIDIOC_S_EXT_CTRLS, &controls) == 0, ESP_FAIL, TAG, "failed to set HIST statistics window");
    }

    if (target_windows & ESP_VIDEO_ISP_AWB_STATS_WIN) {
        esp_video_isp_awb_t awb;

        control.id = V4L2_CID_USER_ESP_ISP_AWB;
        control.p_u8 = (uint8_t *)&awb;
        ESP_RETURN_ON_FALSE(ioctl(fd, VIDIOC_G_EXT_CTRLS, &controls) == 0, ESP_FAIL, TAG, "failed to get AWB statistics window");

        isp_pipeline_fill_windows(awb.windows, ISP_AWB_WINDOW_NUM, left, top, width, height);
        ESP_RETURN_ON_FALSE(ioctl(fd, VIDIOC_S_EXT_CTRLS, &controls) == 0, ESP_FAIL, TAG, "failed to set AWB statistics window");
    }

    return ESP_OK;
}

/**
 * @brief Create a queue to dump ISP statistics.
 *
 * @note The queue will be created in the internal memory of the ISP controller.
 * @note This function will decrease the ISP pipeline performance, so if not necessary, please don't call this function.
 *       Please call esp_video_isp_pipeline_stop_dump_stats() to stop dumping ISP statistics.
 *
 * @param queue_size Queue size
 *
 * @return
 *      - ESP_OK on success
 *      - Others if failed
 */
esp_err_t esp_video_isp_pipeline_start_dump_stats(uint32_t queue_size)
{
    esp_err_t ret = ESP_ERR_INVALID_STATE;

    ESP_RETURN_ON_FALSE(queue_size > 0, ESP_ERR_INVALID_ARG, TAG, "queue_size is 0");

    _lock_acquire(&s_isp_lock);
    if (s_esp_video_isp) {
        if (s_esp_video_isp->isp_stats_queue) {
            ESP_LOGD(TAG, "ISP statistics queue is already initialized");
            ret = ESP_ERR_INVALID_STATE;
        } else {
            s_esp_video_isp->isp_stats_queue = xQueueCreate(queue_size, sizeof(esp_video_isp_stats_t));
            if (!s_esp_video_isp->isp_stats_queue) {
                ESP_LOGD(TAG, "failed to create ISP statistics queue");
                ret = ESP_ERR_NO_MEM;
            } else {
                s_esp_video_isp->isp_stats_queue_is_receiving = false;
                ret = ESP_OK;
            }
        }
    } else {
        ESP_LOGD(TAG, "ISP controller is not initialized");
    }
    _lock_release(&s_isp_lock);

    return ret;
}

/**
 * @brief Stop dumping ISP statistics to a queue.
 *
 * @return
 *      - ESP_OK on success
 *      - Others if failed
 */
esp_err_t esp_video_isp_pipeline_stop_dump_stats(void)
{
    esp_err_t ret = ESP_ERR_INVALID_STATE;

    _lock_acquire(&s_isp_lock);
    if (s_esp_video_isp) {
        if (s_esp_video_isp->isp_stats_queue_is_receiving) {
            ESP_LOGD(TAG, "ISP statistics queue is receiving");
            ret = ESP_ERR_INVALID_STATE;
        } else {
            if (!s_esp_video_isp->isp_stats_queue) {
                ESP_LOGD(TAG, "ISP statistics queue is not initialized");
                ret = ESP_ERR_INVALID_STATE;
            } else {
                vQueueDelete(s_esp_video_isp->isp_stats_queue);
                s_esp_video_isp->isp_stats_queue = NULL;
                ret = ESP_OK;
            }
        }
    } else {
        ESP_LOGD(TAG, "ISP controller is not initialized");
    }
    _lock_release(&s_isp_lock);

    return ret;
}

/**
 * @brief Dump ISP statistics to a queue.
 *
 * @param stats Pointer to store ISP statistics
 * @param timeout_ms Timeout in milliseconds
 *
 * @return
 *      - ESP_OK on success
 *      - Others if failed
 */
esp_err_t esp_video_isp_pipeline_dump_stats(esp_video_isp_stats_t *stats, uint32_t timeout_ms)
{
    esp_err_t ret = ESP_ERR_INVALID_STATE;

    ESP_RETURN_ON_FALSE(stats, ESP_ERR_INVALID_ARG, TAG, "stats is NULL");

    _lock_acquire(&s_isp_lock);
    if (s_esp_video_isp) {
        if (!s_esp_video_isp->isp_stats_queue) {
            ESP_LOGD(TAG, "ISP statistics queue is not initialized");
            ret = ESP_ERR_INVALID_STATE;
        } else {
            if (s_esp_video_isp->isp_stats_queue_is_receiving) {
                ESP_LOGD(TAG, "ISP statistics queue is receiving");
                ret = ESP_ERR_INVALID_STATE;
            } else {
                /**
                 * Release the lock before receiving the statistics data to avoid blocking the ISP pipeline task
                 */
                s_esp_video_isp->isp_stats_queue_is_receiving = true;
                _lock_release(&s_isp_lock);
                if (xQueueReceive(s_esp_video_isp->isp_stats_queue, stats, pdMS_TO_TICKS(timeout_ms)) == pdTRUE) {
                    ret = ESP_OK;
                } else {
                    ret = ESP_ERR_TIMEOUT;
                }
                _lock_acquire(&s_isp_lock);
                s_esp_video_isp->isp_stats_queue_is_receiving = false;
            }
        }
    } else {
        ESP_LOGD(TAG, "ISP controller is not initialized");
    }
    _lock_release(&s_isp_lock);

    return ret;
}

/**
 * @brief Set statistics window.
 *
 * @param target_windows Target windows masks, which can be a combination of the following:
 *      - ESP_VIDEO_ISP_AF_STATS_WIN
 *      - ESP_VIDEO_ISP_AWB_STATS_WIN
 *      - ESP_VIDEO_ISP_AE_STATS_WIN
 *      - ESP_VIDEO_ISP_HIST_STATS_WIN
 * @param left Left-up X coordinate of the window
 * @param top Left-up Y coordinate of the window
 * @param width Window width
 * @param height Window height
 *
 * @return
 *      - ESP_OK on success
 *      - Others if failed
 */
esp_err_t esp_video_isp_pipeline_set_statistics_window(uint32_t target_windows, uint32_t left, uint32_t top, uint32_t width, uint32_t height)
{
    esp_err_t ret = ESP_ERR_INVALID_ARG;

    const uint32_t valid_windows = ESP_VIDEO_ISP_AF_STATS_WIN |
                                   ESP_VIDEO_ISP_AWB_STATS_WIN |
                                   ESP_VIDEO_ISP_AE_STATS_WIN |
                                   ESP_VIDEO_ISP_HIST_STATS_WIN;

    ESP_RETURN_ON_FALSE(target_windows != 0 && !(target_windows & ~valid_windows),
                        ESP_ERR_INVALID_ARG, TAG, "invalid target_windows");
    ESP_RETURN_ON_FALSE(width > 0 && height > 0, ESP_ERR_INVALID_ARG, TAG, "invalid window size");

    _lock_acquire(&s_isp_lock);

    if (s_esp_video_isp) {
        ret = isp_pipeline_set_statistics_window(s_esp_video_isp, target_windows, left, top, width, height);
    } else {
        ESP_LOGD(TAG, "ISP controller is not initialized");
        ret = ESP_ERR_INVALID_STATE;
    }

    _lock_release(&s_isp_lock);
    return ret;
}

/**
 * @brief Validate exposure against sensor range and align it to the exposure step.
 *
 * @param isp         ISP pipeline object
 * @param exposure_us Input exposure in microseconds; stores aligned value on success
 *
 * @return
 *      - ESP_OK on success
 *      - ESP_ERR_INVALID_ARG if exposure is out of range
 *      - Others if failed
 */
static esp_err_t isp_check_and_align_exposure(esp_video_isp_t *isp, uint32_t *exposure_us)
{
    uint32_t min_us = isp->sensor.min_exposure;
    uint32_t max_us = isp->sensor.max_exposure;
    uint32_t step_us = isp->sensor.step_exposure;
    uint32_t aligned_us = *exposure_us;

    ESP_RETURN_ON_FALSE(isp->sensor_attr.exposure, ESP_ERR_NOT_SUPPORTED, TAG, "exposure is not supported");
    ESP_RETURN_ON_FALSE(aligned_us >= min_us && aligned_us <= max_us, ESP_ERR_INVALID_ARG, TAG,
                        "exposure %" PRIu32 " us out of range [%" PRIu32 ", %" PRIu32 "], step %" PRIu32,
                        aligned_us, min_us, max_us, step_us);

    if (step_us > 0) {
        aligned_us = aligned_us / step_us * step_us;
        ESP_RETURN_ON_FALSE(aligned_us >= min_us && aligned_us <= max_us, ESP_ERR_INVALID_ARG, TAG,
                            "aligned exposure %" PRIu32 " us out of range [%" PRIu32 ", %" PRIu32 "], step %" PRIu32,
                            aligned_us, min_us, max_us, step_us);
    }

    *exposure_us = aligned_us;
    return ESP_OK;
}

/**
 * @brief Set AGC maximum exposure time.
 *
 * @param exposure_us Maximum exposure time in microseconds
 *
 * @return
 *      - ESP_OK on success
 *      - Others if failed
 */
esp_err_t esp_video_isp_pipeline_set_agc_max_exposure(uint32_t exposure_us)
{
    esp_err_t ret = ESP_ERR_INVALID_STATE;

    _lock_acquire(&s_isp_lock);
    if (s_esp_video_isp) {
        uint32_t value = exposure_us;

        (void)consume_pending_hw_fps_locked(s_esp_video_isp);
        ret = isp_check_and_align_exposure(s_esp_video_isp, &value);
        if (ret == ESP_OK) {
            ret = esp_ipa_pipeline_ioctl(s_esp_video_isp->ipa_pipeline, ESP_IPA_AGC_S_MAX_EXPOSURE, &value);
            if (ret == ESP_OK) {
                ESP_LOGD(TAG, "AGC maximum exposure: %" PRIu32 " us", value);
            }
        }
    } else {
        ESP_LOGD(TAG, "ISP controller is not initialized");
    }
    _lock_release(&s_isp_lock);

    return ret;
}

/**
 * @brief Get AGC maximum exposure time.
 *
 * @param exposure_us Pointer to store maximum exposure time in microseconds
 *
 * @return
 *      - ESP_OK on success
 *      - Others if failed
 */
esp_err_t esp_video_isp_pipeline_get_agc_max_exposure(uint32_t *exposure_us)
{
    esp_err_t ret = ESP_ERR_INVALID_STATE;

    ESP_RETURN_ON_FALSE(exposure_us, ESP_ERR_INVALID_ARG, TAG, "exposure_us is NULL");

    _lock_acquire(&s_isp_lock);
    if (s_esp_video_isp) {
        ret = esp_ipa_pipeline_ioctl(s_esp_video_isp->ipa_pipeline, ESP_IPA_AGC_G_MAX_EXPOSURE, exposure_us);
    } else {
        ESP_LOGD(TAG, "ISP controller is not initialized");
    }
    _lock_release(&s_isp_lock);

    return ret;
}

/**
 * @brief Set AGC minimum exposure time.
 *
 * @param exposure_us Minimum exposure time in microseconds
 *
 * @return
 *      - ESP_OK on success
 *      - Others if failed
 */
esp_err_t esp_video_isp_pipeline_set_agc_min_exposure(uint32_t exposure_us)
{
    esp_err_t ret = ESP_ERR_INVALID_STATE;

    _lock_acquire(&s_isp_lock);
    if (s_esp_video_isp) {
        uint32_t value = exposure_us;

        (void)consume_pending_hw_fps_locked(s_esp_video_isp);
        ret = isp_check_and_align_exposure(s_esp_video_isp, &value);
        if (ret == ESP_OK) {
            ret = esp_ipa_pipeline_ioctl(s_esp_video_isp->ipa_pipeline, ESP_IPA_AGC_S_MIN_EXPOSURE, &value);
            if (ret == ESP_OK) {
                ESP_LOGD(TAG, "AGC minimum exposure: %" PRIu32 " us", value);
            }
        }
    } else {
        ESP_LOGD(TAG, "ISP controller is not initialized");
    }
    _lock_release(&s_isp_lock);

    return ret;
}

/**
 * @brief Get AGC minimum exposure time.
 *
 * @param exposure_us Pointer to store minimum exposure time in microseconds
 *
 * @return
 *      - ESP_OK on success
 *      - Others if failed
 */
esp_err_t esp_video_isp_pipeline_get_agc_min_exposure(uint32_t *exposure_us)
{
    esp_err_t ret = ESP_ERR_INVALID_STATE;

    ESP_RETURN_ON_FALSE(exposure_us, ESP_ERR_INVALID_ARG, TAG, "exposure_us is NULL");

    _lock_acquire(&s_isp_lock);
    if (s_esp_video_isp) {
        ret = esp_ipa_pipeline_ioctl(s_esp_video_isp->ipa_pipeline, ESP_IPA_AGC_G_MIN_EXPOSURE, exposure_us);
    } else {
        ESP_LOGD(TAG, "ISP controller is not initialized");
    }
    _lock_release(&s_isp_lock);

    return ret;
}

esp_err_t esp_video_isp_pipeline_set_agc_meter_luma_weight(const uint8_t weight[ISP_AE_REGIONS])
{
    esp_err_t ret = ESP_ERR_INVALID_STATE;
    esp_ipa_agc_meter_luma_weight_t table;

    ESP_RETURN_ON_FALSE(weight, ESP_ERR_INVALID_ARG, TAG, "weight is NULL");

    memcpy(table.weight, weight, sizeof(table.weight));
    _lock_acquire(&s_isp_lock);
    if (s_esp_video_isp) {
        ret = esp_ipa_pipeline_ioctl(s_esp_video_isp->ipa_pipeline, ESP_IPA_AGC_S_METER_LUMA_WEIGHT, &table);
    } else {
        ESP_LOGD(TAG, "ISP controller is not initialized");
    }
    _lock_release(&s_isp_lock);

    return ret;
}

esp_err_t esp_video_isp_pipeline_get_agc_meter_luma_weight(uint8_t weight[ISP_AE_REGIONS])
{
    esp_err_t ret = ESP_ERR_INVALID_STATE;
    esp_ipa_agc_meter_luma_weight_t table;

    ESP_RETURN_ON_FALSE(weight, ESP_ERR_INVALID_ARG, TAG, "weight is NULL");

    _lock_acquire(&s_isp_lock);
    if (s_esp_video_isp) {
        ret = esp_ipa_pipeline_ioctl(s_esp_video_isp->ipa_pipeline, ESP_IPA_AGC_G_METER_LUMA_WEIGHT, &table);
        if (ret == ESP_OK) {
            memcpy(weight, table.weight, sizeof(table.weight));
        }
    } else {
        ESP_LOGD(TAG, "ISP controller is not initialized");
    }
    _lock_release(&s_isp_lock);

    return ret;
}

esp_err_t esp_video_isp_pipeline_reset_agc_meter_weight(void)
{
    esp_err_t ret = ESP_ERR_INVALID_STATE;

    _lock_acquire(&s_isp_lock);
    if (s_esp_video_isp) {
        ret = esp_ipa_pipeline_ioctl(s_esp_video_isp->ipa_pipeline, ESP_IPA_AGC_S_RESET_METER_WEIGHT, NULL);
    } else {
        ESP_LOGD(TAG, "ISP controller is not initialized");
    }
    _lock_release(&s_isp_lock);

    return ret;
}

esp_err_t esp_video_isp_pipeline_reset_af(void)
{
    esp_err_t ret = ESP_ERR_INVALID_STATE;

    _lock_acquire(&s_isp_lock);
    if (s_esp_video_isp) {
        ret = esp_ipa_pipeline_ioctl(s_esp_video_isp->ipa_pipeline, ESP_IPA_AF_S_RESET, NULL);
    } else {
        ESP_LOGD(TAG, "ISP controller is not initialized");
    }
    _lock_release(&s_isp_lock);

    return ret;
}

esp_err_t esp_video_isp_pipeline_set_af_windows(const isp_window_t windows[ISP_AF_WINDOW_NUM])
{
    esp_err_t ret = ESP_ERR_INVALID_STATE;
    esp_ipa_af_windows_t table;

    ESP_RETURN_ON_FALSE(windows, ESP_ERR_INVALID_ARG, TAG, "windows is NULL");

    memcpy(table.windows, windows, sizeof(table.windows));
    _lock_acquire(&s_isp_lock);
    if (s_esp_video_isp) {
        ret = esp_ipa_pipeline_ioctl(s_esp_video_isp->ipa_pipeline, ESP_IPA_AF_S_WINDOWS, &table);
    } else {
        ESP_LOGD(TAG, "ISP controller is not initialized");
    }
    _lock_release(&s_isp_lock);

    return ret;
}

esp_err_t esp_video_isp_pipeline_get_af_windows(isp_window_t windows[ISP_AF_WINDOW_NUM])
{
    esp_err_t ret = ESP_ERR_INVALID_STATE;
    esp_ipa_af_windows_t table;

    ESP_RETURN_ON_FALSE(windows, ESP_ERR_INVALID_ARG, TAG, "windows is NULL");

    _lock_acquire(&s_isp_lock);
    if (s_esp_video_isp) {
        ret = esp_ipa_pipeline_ioctl(s_esp_video_isp->ipa_pipeline, ESP_IPA_AF_G_WINDOWS, &table);
        if (ret == ESP_OK) {
            memcpy(windows, table.windows, sizeof(table.windows));
        }
    } else {
        ESP_LOGD(TAG, "ISP controller is not initialized");
    }
    _lock_release(&s_isp_lock);

    return ret;
}

esp_err_t esp_video_isp_pipeline_set_af_window_weight(const uint8_t weight[ISP_AF_WINDOW_NUM])
{
    esp_err_t ret = ESP_ERR_INVALID_STATE;
    esp_ipa_af_window_weight_t table;

    ESP_RETURN_ON_FALSE(weight, ESP_ERR_INVALID_ARG, TAG, "weight is NULL");

    memcpy(table.weight, weight, sizeof(table.weight));
    _lock_acquire(&s_isp_lock);
    if (s_esp_video_isp) {
        ret = esp_ipa_pipeline_ioctl(s_esp_video_isp->ipa_pipeline, ESP_IPA_AF_S_WINDOW_WEIGHT, &table);
    } else {
        ESP_LOGD(TAG, "ISP controller is not initialized");
    }
    _lock_release(&s_isp_lock);

    return ret;
}

esp_err_t esp_video_isp_pipeline_get_af_window_weight(uint8_t weight[ISP_AF_WINDOW_NUM])
{
    esp_err_t ret = ESP_ERR_INVALID_STATE;
    esp_ipa_af_window_weight_t table;

    ESP_RETURN_ON_FALSE(weight, ESP_ERR_INVALID_ARG, TAG, "weight is NULL");

    _lock_acquire(&s_isp_lock);
    if (s_esp_video_isp) {
        ret = esp_ipa_pipeline_ioctl(s_esp_video_isp->ipa_pipeline, ESP_IPA_AF_G_WINDOW_WEIGHT, &table);
        if (ret == ESP_OK) {
            memcpy(weight, table.weight, sizeof(table.weight));
        }
    } else {
        ESP_LOGD(TAG, "ISP controller is not initialized");
    }
    _lock_release(&s_isp_lock);

    return ret;
}

esp_err_t esp_video_isp_pipeline_set_awb_ct(uint32_t ct)
{
    esp_err_t ret = ESP_ERR_INVALID_STATE;

    _lock_acquire(&s_isp_lock);
    if (s_esp_video_isp) {
        ret = esp_ipa_pipeline_ioctl(s_esp_video_isp->ipa_pipeline, ESP_IPA_AWB_S_CT, &ct);
    } else {
        ESP_LOGD(TAG, "ISP controller is not initialized");
    }
    _lock_release(&s_isp_lock);

    return ret;
}

esp_err_t esp_video_isp_pipeline_set_awb_reset(void)
{
    esp_err_t ret = ESP_ERR_INVALID_STATE;

    _lock_acquire(&s_isp_lock);
    if (s_esp_video_isp) {
        ret = esp_ipa_pipeline_ioctl(s_esp_video_isp->ipa_pipeline, ESP_IPA_AWB_S_RESET, NULL);
    } else {
        ESP_LOGD(TAG, "ISP controller is not initialized");
    }
    _lock_release(&s_isp_lock);

    return ret;
}

esp_err_t esp_video_isp_pipeline_set_agc_meter_target_offset(float offset)
{
    esp_err_t ret = ESP_ERR_INVALID_STATE;

    _lock_acquire(&s_isp_lock);
    if (s_esp_video_isp) {
        ret = esp_ipa_pipeline_ioctl(s_esp_video_isp->ipa_pipeline, ESP_IPA_AGC_S_METER_TARGET_OFFSET, &offset);
    } else {
        ESP_LOGD(TAG, "ISP controller is not initialized");
    }
    _lock_release(&s_isp_lock);

    return ret;
}

esp_err_t esp_video_isp_pipeline_get_agc_meter_target_offset(float *offset)
{
    esp_err_t ret = ESP_ERR_INVALID_STATE;

    ESP_RETURN_ON_FALSE(offset, ESP_ERR_INVALID_ARG, TAG, "offset is NULL");

    _lock_acquire(&s_isp_lock);
    if (s_esp_video_isp) {
        ret = esp_ipa_pipeline_ioctl(s_esp_video_isp->ipa_pipeline, ESP_IPA_AGC_G_METER_TARGET_OFFSET, offset);
    } else {
        ESP_LOGD(TAG, "ISP controller is not initialized");
    }
    _lock_release(&s_isp_lock);

    return ret;
}

esp_err_t esp_video_isp_pipeline_get_sensor_ae_sized(esp_video_isp_pipeline_sensor_ae_t *ae, size_t ae_size)
{
    esp_err_t ret = ESP_ERR_INVALID_STATE;

    ESP_RETURN_ON_FALSE(ae, ESP_ERR_INVALID_ARG, TAG, "ae is NULL");
    ESP_RETURN_ON_FALSE(ae_size >= ESP_VIDEO_ISP_PIPELINE_SENSOR_AE_SIZE_V260, ESP_ERR_INVALID_ARG, TAG,
                        "ae_size=%u is smaller than v2.6.0 AE layout", (unsigned)ae_size);

    _lock_acquire(&s_isp_lock);
    if (s_esp_video_isp) {
        (void)consume_pending_hw_fps_locked(s_esp_video_isp);
        ae->exposure_us = s_esp_video_isp->sensor.cur_exposure;
        ae->min_exposure_us = s_esp_video_isp->sensor.min_exposure;
        ae->max_exposure_us = s_esp_video_isp->sensor.max_exposure;
        ae->gain = s_esp_video_isp->sensor.cur_gain;
        ae->min_gain = s_esp_video_isp->sensor.min_gain;
        ae->max_gain = s_esp_video_isp->sensor.max_gain;
        if (ae_size >= offsetof(esp_video_isp_pipeline_sensor_ae_t, full_max_exposure_us) +
                sizeof(ae->full_max_exposure_us)) {
            ae->full_max_exposure_us = s_esp_video_isp->sensor.full_max_exposure;
        }
        ret = ESP_OK;
    } else {
        ESP_LOGD(TAG, "ISP controller is not initialized");
    }
    _lock_release(&s_isp_lock);

    return ret;
}

esp_err_t esp_video_isp_pipeline_get_sensor_ae(esp_video_isp_pipeline_sensor_ae_t *ae)
{
    /* Keep the v2.6.0 write boundary for binary callers with a 24-byte buffer. */
    return esp_video_isp_pipeline_get_sensor_ae_sized(ae, ESP_VIDEO_ISP_PIPELINE_SENSOR_AE_SIZE_V260);
}

esp_err_t esp_video_isp_pipeline_get_sensor_full_max_exposure_us(uint32_t *full_max_exposure_us)
{
    esp_err_t ret = ESP_ERR_INVALID_STATE;

    ESP_RETURN_ON_FALSE(full_max_exposure_us, ESP_ERR_INVALID_ARG, TAG, "full_max_exposure_us is NULL");

    _lock_acquire(&s_isp_lock);
    if (s_esp_video_isp) {
        (void)consume_pending_hw_fps_locked(s_esp_video_isp);
        *full_max_exposure_us = s_esp_video_isp->sensor.full_max_exposure;
        ret = ESP_OK;
    } else {
        ESP_LOGD(TAG, "ISP controller is not initialized");
    }
    _lock_release(&s_isp_lock);

    return ret;
}

/**
 * @brief Get int32_t type IPA environment variable.
 *
 * @param name  Environment variable name
 * @param val   Pointer to store int32_t type environment variable
 *
 * @return
 *      - ESP_OK on success
 *      - ESP_ERR_NOT_FOUND if the variable does not exist
 *      - Others if failed
 */
esp_err_t esp_video_isp_pipeline_get_env_int32(const char *name, int32_t *val)
{
    esp_err_t ret = ESP_ERR_INVALID_STATE;

    ESP_RETURN_ON_FALSE(name && val, ESP_ERR_INVALID_ARG, TAG, "invalid argument");

    _lock_acquire(&s_isp_lock);
    if (s_esp_video_isp && s_esp_video_isp->ipa_pipeline &&
            s_esp_video_isp->ipa_pipeline->ipa_array) {
        esp_ipa_t *ipa = s_esp_video_isp->ipa_pipeline->ipa_array[0];

        if (!esp_ipa_has_int32_var(ipa, name)) {
            ret = ESP_ERR_NOT_FOUND;
        } else {
            *val = esp_ipa_get_int32(ipa, name);
            ret = ESP_OK;
        }
    } else {
        ESP_LOGD(TAG, "ISP controller is not initialized");
    }
    _lock_release(&s_isp_lock);

    return ret;
}

/**
 * @brief Get float type IPA environment variable.
 *
 * @param name  Environment variable name
 * @param val   Pointer to store float type environment variable
 *
 * @return
 *      - ESP_OK on success
 *      - ESP_ERR_NOT_FOUND if the variable does not exist
 *      - Others if failed
 */
esp_err_t esp_video_isp_pipeline_get_env_float(const char *name, float *val)
{
    esp_err_t ret = ESP_ERR_INVALID_STATE;

    ESP_RETURN_ON_FALSE(name && val, ESP_ERR_INVALID_ARG, TAG, "invalid argument");

    _lock_acquire(&s_isp_lock);
    if (s_esp_video_isp && s_esp_video_isp->ipa_pipeline &&
            s_esp_video_isp->ipa_pipeline->ipa_array) {
        esp_ipa_t *ipa = s_esp_video_isp->ipa_pipeline->ipa_array[0];

        if (!esp_ipa_has_float_var(ipa, name)) {
            ret = ESP_ERR_NOT_FOUND;
        } else {
            *val = esp_ipa_get_float(ipa, name);
            ret = ESP_OK;
        }
    } else {
        ESP_LOGD(TAG, "ISP controller is not initialized");
    }
    _lock_release(&s_isp_lock);

    return ret;
}

esp_err_t esp_video_isp_pipeline_set_env_float(const char *name, float val)
{
    esp_err_t ret = ESP_ERR_INVALID_STATE;

    ESP_RETURN_ON_FALSE(name, ESP_ERR_INVALID_ARG, TAG, "invalid argument");

    _lock_acquire(&s_isp_lock);
    if (s_esp_video_isp && s_esp_video_isp->ipa_pipeline &&
            s_esp_video_isp->ipa_pipeline->ipa_array) {
        esp_ipa_set_float(s_esp_video_isp->ipa_pipeline->ipa_array[0], name, val);
        ret = ESP_OK;
    } else {
        ESP_LOGD(TAG, "ISP controller is not initialized");
    }
    _lock_release(&s_isp_lock);

    return ret;
}

/**
 * @brief Enumerate IPA configurations of the same sensor.
 *
 * @param sensor_name Sensor name
 * @param index       Zero-based index among configurations of this sensor
 *
 * @return IPA configuration pointer if found, or NULL if sensor is not supported or index is out of range
 */
const esp_ipa_config_t *esp_video_isp_pipeline_enum_ipa_configs(const char *sensor_name, int index)
{
    return esp_ipa_pipeline_enum_configs(sensor_name, index);
}

/**
 * @brief Rebuild IPA modules from a new configuration and apply init metadata to ISP/camera.
 *
 * @note This function serializes with the ISP pipeline task. `config->nums` and
 *       `config->names[i]` must match the modules loaded at create time.
 * @note ESP_OK only means the JSON configuration was switched and parameters were
 *       issued to hardware. Whether the hardware is correctly programmed with the
 *       new parameters must be confirmed from runtime logs.
 *
 * @param config New IPA configuration
 *
 * @return
 *      - ESP_OK if JSON was switched and parameters were issued to hardware
 *      - Others if failed
 */
esp_err_t esp_video_isp_pipeline_set_ipa_config(const esp_ipa_config_t *config)
{
    esp_err_t ret = ESP_ERR_INVALID_STATE;
    esp_ipa_metadata_t metadata = {0};

    ESP_RETURN_ON_FALSE(config, ESP_ERR_INVALID_ARG, TAG, "config is NULL");

    _lock_acquire(&s_isp_lock);
    if (s_esp_video_isp && s_esp_video_isp->ipa_pipeline) {
        esp_ipa_sensor_t ipa_sensor;

        (void)consume_pending_hw_fps_locked(s_esp_video_isp);
        ret = esp_ipa_pipeline_set_config(s_esp_video_isp->ipa_pipeline, config,
                                          isp_ipa_sensor_view(s_esp_video_isp, &ipa_sensor), &metadata);
        if (ret == ESP_OK) {
            config_isp_and_camera(s_esp_video_isp, &metadata);
            ESP_LOGD(TAG, "switched IPA config description=%s",
                     config->description ? config->description : "");
        }
    } else {
        ESP_LOGD(TAG, "ISP controller is not initialized");
    }
    _lock_release(&s_isp_lock);

    return ret;
}

uint32_t esp_video_isp_pipeline_get_slow_shutter_reset_count(void)
{
    uint32_t count = 0;

    _lock_acquire(&s_isp_lock);
    if (s_esp_video_isp) {
        count = s_esp_video_isp->slow_shutter_reset_count;
    }
    _lock_release(&s_isp_lock);
    return count;
}

void esp_video_isp_pipeline_clear_slow_shutter_reset_count(void)
{
    _lock_acquire(&s_isp_lock);
    if (s_esp_video_isp) {
        s_esp_video_isp->slow_shutter_reset_count = 0;
    }
    _lock_release(&s_isp_lock);
}

uint32_t esp_video_isp_pipeline_get_sensor_cur_fps(void)
{
    uint32_t cur_fps = 0;

    _lock_acquire(&s_isp_lock);
    if (s_esp_video_isp) {
        (void)consume_pending_hw_fps_locked(s_esp_video_isp);
        cur_fps = s_esp_video_isp->sensor.cur_fps;
    }
    _lock_release(&s_isp_lock);
    return cur_fps;
}

#if ESP_VIDEO_FPS_CTRL_HW_ENABLED && CONFIG_ESP_VIDEO_TEST_HOOKS
void esp_video_isp_pipeline_test_arm_ipa_sparm_stall(void)
{
    __atomic_store_n(&s_test_ipa_sparm_stall_release, false, __ATOMIC_RELEASE);
    __atomic_store_n(&s_test_ipa_sparm_stall_reached, false, __ATOMIC_RELEASE);
    __atomic_store_n(&s_test_ipa_sparm_stall_armed, true, __ATOMIC_RELEASE);
}

bool esp_video_isp_pipeline_test_wait_ipa_sparm_stall(uint32_t timeout_ms)
{
    uint32_t elapsed = 0;

    while (elapsed <= timeout_ms) {
        if (__atomic_load_n(&s_test_ipa_sparm_stall_reached, __ATOMIC_ACQUIRE)) {
            return true;
        }
        vTaskDelay(pdMS_TO_TICKS(10) > 0 ? pdMS_TO_TICKS(10) : 1);
        elapsed += 10;
    }
    return false;
}

void esp_video_isp_pipeline_test_release_ipa_sparm_stall(void)
{
    __atomic_store_n(&s_test_ipa_sparm_stall_release, true, __ATOMIC_RELEASE);
}

void esp_video_isp_pipeline_test_arm_hw_fps_publish_stall(void)
{
    __atomic_store_n(&s_test_hw_fps_publish_stall_release, false, __ATOMIC_RELEASE);
    __atomic_store_n(&s_test_hw_fps_publish_stall_reached, false, __ATOMIC_RELEASE);
    __atomic_store_n(&s_test_hw_fps_publish_stall_armed, true, __ATOMIC_RELEASE);
}

bool esp_video_isp_pipeline_test_wait_hw_fps_publish_stall(uint32_t timeout_ms)
{
    uint32_t elapsed = 0;

    while (elapsed <= timeout_ms) {
        if (__atomic_load_n(&s_test_hw_fps_publish_stall_reached, __ATOMIC_ACQUIRE)) {
            return true;
        }
        vTaskDelay(pdMS_TO_TICKS(10) > 0 ? pdMS_TO_TICKS(10) : 1);
        elapsed += 10;
    }
    return false;
}

void esp_video_isp_pipeline_test_release_hw_fps_publish_stall(void)
{
    __atomic_store_n(&s_test_hw_fps_publish_stall_release, true, __ATOMIC_RELEASE);
}

bool esp_video_isp_pipeline_test_wait_hw_fps_snapshot_waiting(uint32_t timeout_ms)
{
    uint32_t elapsed = 0;

    while (elapsed <= timeout_ms) {
        if (__atomic_load_n(&s_test_hw_fps_snapshot_waiting, __ATOMIC_ACQUIRE)) {
            return true;
        }
        vTaskDelay(pdMS_TO_TICKS(10) > 0 ? pdMS_TO_TICKS(10) : 1);
        elapsed += 10;
    }
    return false;
}

void esp_video_isp_pipeline_test_arm_ipa_hw_write_stall(void)
{
    __atomic_store_n(&s_test_ipa_hw_write_stall_release, false, __ATOMIC_RELEASE);
    __atomic_store_n(&s_test_ipa_hw_write_stall_reached, false, __ATOMIC_RELEASE);
    __atomic_store_n(&s_test_ipa_hw_write_stall_armed, true, __ATOMIC_RELEASE);
}

bool esp_video_isp_pipeline_test_wait_ipa_hw_write_stall(uint32_t timeout_ms)
{
    uint32_t elapsed = 0;

    while (elapsed <= timeout_ms) {
        if (__atomic_load_n(&s_test_ipa_hw_write_stall_reached, __ATOMIC_ACQUIRE)) {
            return true;
        }
        vTaskDelay(pdMS_TO_TICKS(10) > 0 ? pdMS_TO_TICKS(10) : 1);
        elapsed += 10;
    }
    return false;
}

void esp_video_isp_pipeline_test_release_ipa_hw_write_stall(void)
{
    __atomic_store_n(&s_test_ipa_hw_write_stall_release, true, __ATOMIC_RELEASE);
}
#endif

/**
 * @brief Read the computed IPA state.
 *
 * Call while the ISP pipeline is initialized. On ESP32-P4 the ISP is bound to
 * MIPI-CSI, so VIDIOC_STREAMOFF stops both and the state no longer changes.
 * @p state must be the same object later passed to esp_video_isp_pipeline_set_ipa_state().
 * The IPA configuration, width and height must stay the same between the two calls.
 *
 * @param state State filled on success. The caller owns this buffer.
 *
 * @return
 *      - ESP_OK on success
 *      - ESP_ERR_INVALID_ARG if @p state is NULL
 *      - ESP_ERR_INVALID_STATE if the pipeline is not initialized
 *      - Others if failed
 */
esp_err_t esp_video_isp_pipeline_get_ipa_state(esp_ipa_state_t *state)
{
    esp_err_t ret = ESP_ERR_INVALID_STATE;

    ESP_RETURN_ON_FALSE(state, ESP_ERR_INVALID_ARG, TAG, "state is NULL");

    _lock_acquire(&s_isp_lock);
    if (s_esp_video_isp && s_esp_video_isp->ipa_pipeline) {
        esp_ipa_sensor_t ipa_sensor;

        ESP_LOGD(TAG, "get IPA state, sensor %" PRIu32 "x%" PRIu32 " gain=%0.4f exposure=%" PRIu32,
                 s_esp_video_isp->sensor.width, s_esp_video_isp->sensor.height,
                 s_esp_video_isp->sensor.cur_gain, s_esp_video_isp->sensor.cur_exposure);
        ret = esp_ipa_pipeline_get_state(s_esp_video_isp->ipa_pipeline,
                                         isp_ipa_sensor_view(s_esp_video_isp, &ipa_sensor), state);
        if (ret == ESP_OK) {
            ESP_LOGD(TAG, "got IPA state version=%" PRIu32 " config=%" PRIu32
                     " modules=0x%" PRIx32 " %" PRIu32 "x%" PRIu32 " crc=0x%08" PRIx32,
                     state->version, state->config_version, state->modules,
                     state->width, state->height, state->crc32);
            if (state->modules & ESP_IPA_STATE_MOD_AWB) {
                ESP_LOGD(TAG, "AWB ct valid=%u ct=%" PRId32,
                         state->awb.ct.valid, state->awb.ct.ct);
            }
            if (state->modules & ESP_IPA_STATE_MOD_IAN) {
                ESP_LOGD(TAG, "IAN flags=0x%" PRIx32 " ct=%" PRId32,
                         state->ian.global.flags, state->ian.global.ct);
            }
        } else {
            ESP_LOGD(TAG, "get IPA state failed: %s", esp_err_to_name(ret));
        }
    } else {
        ESP_LOGD(TAG, "ISP controller is not initialized");
    }
    _lock_release(&s_isp_lock);

    return ret;
}

/**
 * @brief Restore a saved IPA state and write it to the ISP and camera.
 *
 * Call after the pipeline is initialized, before VIDIOC_STREAMON of the frame
 * that must use the restored parameters. @p state must come from
 * esp_video_isp_pipeline_get_ipa_state() with the same IPA configuration.
 *
 * @param state State previously returned by esp_video_isp_pipeline_get_ipa_state()
 *
 * @return
 *      - ESP_OK on success
 *      - ESP_ERR_INVALID_ARG if @p state is NULL
 *      - ESP_ERR_INVALID_STATE if the pipeline is not initialized, or @p state
 *        does not match this pipeline
 *      - ESP_ERR_INVALID_VERSION if @p state->version does not match
 *      - ESP_ERR_INVALID_CRC if @p state->crc32 does not match
 *      - Others if failed
 */
esp_err_t esp_video_isp_pipeline_set_ipa_state(const esp_ipa_state_t *state)
{
    esp_err_t ret = ESP_ERR_INVALID_STATE;
    esp_ipa_metadata_t metadata = {0};

    ESP_RETURN_ON_FALSE(state, ESP_ERR_INVALID_ARG, TAG, "state is NULL");

    _lock_acquire(&s_isp_lock);
    if (s_esp_video_isp && s_esp_video_isp->ipa_pipeline) {
        esp_ipa_sensor_t ipa_sensor;

        (void)consume_pending_hw_fps_locked(s_esp_video_isp);
        ESP_LOGD(TAG, "set IPA state version=%" PRIu32 " modules=0x%" PRIx32
                 " %" PRIu32 "x%" PRIu32 " crc=0x%08" PRIx32,
                 state->version, state->modules, state->width, state->height, state->crc32);
        ret = esp_ipa_pipeline_set_state(s_esp_video_isp->ipa_pipeline, state,
                                         isp_ipa_sensor_view(s_esp_video_isp, &ipa_sensor), &metadata);
        if (ret == ESP_OK) {
            ESP_LOGD(TAG, "apply IPA metadata flags=0x%" PRIx32 " exposure=%" PRIu32
                     " gain=%0.4f rg=%0.4f bg=%0.4f",
                     metadata.flags, metadata.exposure, metadata.gain,
                     metadata.red_gain, metadata.blue_gain);
            config_isp_and_camera(s_esp_video_isp, &metadata);
        } else {
            ESP_LOGD(TAG, "set IPA state failed: %s", esp_err_to_name(ret));
        }
    } else {
        ESP_LOGD(TAG, "ISP controller is not initialized");
    }
    _lock_release(&s_isp_lock);

    return ret;
}
