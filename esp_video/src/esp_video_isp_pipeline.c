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
#include "esp_log.h"
#include "esp_check.h"

#include "linux/videodev2.h"
#include "esp_video_pipeline_isp.h"
#include "esp_video_ioctl.h"
#include "esp_video_isp_ioctl.h"
#include "esp_video_device_internal.h"
#include "esp_video_isp_pipeline.h"
#include "esp_ipa.h"
#include "esp_cam_sensor.h"

#define ISP_METADATA_BUFFER_COUNT   2
#define ISP_TASK_PRIORITY           11
#define ISP_TASK_STACK_SIZE         4096
#define ISP_TASK_NAME               "isp_task"

#define UNUSED(x)                   (void)(x)

#define TLINE_NS_UNIT               1000
#define REG_TO_US(reg, isp)         ((reg) * (isp)->sensor_tline_ns / TLINE_NS_UNIT)

#if CONFIG_ESP_VIDEO_ENABLE_LED_SUPPORT && CONFIG_ESP_IPA_WL_ALGORITHM
#define ISP_PIPELINE_CONTROL_WL_LED 1
#endif

typedef struct esp_video_isp {
    int isp_fd;
    esp_video_isp_stats_t *isp_stats[ISP_METADATA_BUFFER_COUNT];

    esp_ipa_stats_t ipa_stats;
    esp_ipa_metadata_t metadata;

    int cam_fd;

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
} esp_video_isp_t;

static const char *TAG = "ISP";
static esp_video_isp_t *s_esp_video_isp;
static _lock_t s_isp_lock;

static esp_err_t isp_pipeline_set_statistics_window(esp_video_isp_t *isp, uint32_t target_windows, uint32_t left, uint32_t top, uint32_t width, uint32_t height);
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

static void config_isp_and_camera(esp_video_isp_t *isp, esp_ipa_metadata_t *metadata)
{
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
    config_exposure_and_gain(isp, metadata);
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
    /* Read the exposure and gain already programmed by the application. */
    _lock_acquire(&s_isp_lock);
    esp_err_t ret = config_cam_sensor(isp->cam_fd, isp, false);
    isp->sensor_stats_seq = 0;
    _lock_release(&s_isp_lock);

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
        isp->metadata.flags = 0;
        ret = esp_ipa_pipeline_process(isp->ipa_pipeline, &isp->ipa_stats, &isp->sensor, &isp->metadata);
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

    qctrl.id = V4L2_CID_EXPOSURE;
    ret = ioctl(fd, VIDIOC_QUERY_EXT_CTRL, &qctrl);
    if (ret == 0) {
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

        esp_cam_sensor_format_t sensor_format;
        ret = ioctl(fd, VIDIOC_G_SENSOR_FMT, &sensor_format);
        ESP_GOTO_ON_FALSE(ret == 0, ESP_ERR_NOT_SUPPORTED, fail_0, TAG, "failed to get sensor format");

        isp->sensor_tline_ns = sensor_format.isp_info->isp_v1_info.tline_ns;
        isp->sensor.min_exposure = REG_TO_US(qctrl.minimum, isp);
        isp->sensor.max_exposure = REG_TO_US(qctrl.maximum, isp);
        isp->sensor.step_exposure = REG_TO_US(qctrl.step, isp);
        isp->sensor_attr.exposure = 1;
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
    } else {
        ESP_LOGD(TAG, "V4L2_CID_EXPOSURE is not supported");

        /**
         * If the exposure is not supported by the sensor, set the default value to 1 for esp_ipa
         */

        isp->sensor.cur_exposure = 1;
        isp->sensor.min_exposure = 1;
        isp->sensor.max_exposure = 1;
        isp->sensor.step_exposure = 0;
        isp->sensor_attr.exposure = 0;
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

    ESP_GOTO_ON_ERROR(esp_ipa_pipeline_create(config->ipa_config, &isp->ipa_pipeline),
                      fail_0, TAG, "failed to create IPA pipeline");

    ESP_GOTO_ON_ERROR(init_cam_dev(config, isp), fail_1, TAG, "failed to initialize camera device");
    ESP_GOTO_ON_ERROR(init_isp_dev(config, isp), fail_2, TAG, "failed to initialize ISP device");

    metadata.flags = 0;
    ESP_GOTO_ON_ERROR(esp_ipa_pipeline_init(isp->ipa_pipeline, &isp->sensor, &metadata),
                      fail_3, TAG, "failed to initialize IPA pipeline");
    config_isp_and_camera(isp, &metadata);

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

esp_err_t esp_video_isp_pipeline_get_sensor_ae(esp_video_isp_pipeline_sensor_ae_t *ae)
{
    esp_err_t ret = ESP_ERR_INVALID_STATE;

    ESP_RETURN_ON_FALSE(ae, ESP_ERR_INVALID_ARG, TAG, "ae is NULL");

    _lock_acquire(&s_isp_lock);
    if (s_esp_video_isp) {
        ae->exposure_us = s_esp_video_isp->sensor.cur_exposure;
        ae->min_exposure_us = s_esp_video_isp->sensor.min_exposure;
        ae->max_exposure_us = s_esp_video_isp->sensor.max_exposure;
        ae->gain = s_esp_video_isp->sensor.cur_gain;
        ae->min_gain = s_esp_video_isp->sensor.min_gain;
        ae->max_gain = s_esp_video_isp->sensor.max_gain;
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
        ret = esp_ipa_pipeline_set_config(s_esp_video_isp->ipa_pipeline, config,
                                          &s_esp_video_isp->sensor, &metadata);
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
        ESP_LOGD(TAG, "get IPA state, sensor %" PRIu32 "x%" PRIu32 " gain=%0.4f exposure=%" PRIu32,
                 s_esp_video_isp->sensor.width, s_esp_video_isp->sensor.height,
                 s_esp_video_isp->sensor.cur_gain, s_esp_video_isp->sensor.cur_exposure);
        ret = esp_ipa_pipeline_get_state(s_esp_video_isp->ipa_pipeline,
                                         &s_esp_video_isp->sensor, state);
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
        ESP_LOGD(TAG, "set IPA state version=%" PRIu32 " modules=0x%" PRIx32
                 " %" PRIu32 "x%" PRIu32 " crc=0x%08" PRIx32,
                 state->version, state->modules, state->width, state->height, state->crc32);
        ret = esp_ipa_pipeline_set_state(s_esp_video_isp->ipa_pipeline, state,
                                         &s_esp_video_isp->sensor, &metadata);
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
