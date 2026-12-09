/*
 * SPDX-FileCopyrightText: 2024-2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: ESPRESSIF MIT
 */

#include <stdbool.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <sys/param.h>
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_attr.h"
#include "esp_check.h"
#include "hal/isp_ll.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"

#include "esp_video.h"
#include "esp_video_device.h"
#include "esp_video_isp_ioctl.h"
#include "esp_video_device_internal.h"
#include "esp_video_device_common.h"

/**
 * IDF-9706
 */
#include "soc/isp_struct.h"

/**
 * esp_isp_dpc_disable() leaves dyn_en set. Clear it through the HAL before
 * enabling static-only DPC on the same processor.
 */
#include "esp_private/isp_private.h"

#define ISP_NAME                   "ISP"

#define ISP_DMA_ALIGN_BYTES         4
#define ISP_MEM_CAPS                MALLOC_CAP_8BIT

#define ISP_BRIGHTNESS_DEFAULT      0
#define ISP_CONTRAST_DEFAULT        128
#define ISP_SATURATION_DEFAULT      128
#define ISP_HUE_DEFAULT             0

#define ISP_LOCK(i)                 xSemaphoreTakeRecursive((i)->mutex, portMAX_DELAY)
#define ISP_UNLOCK(i)               xSemaphoreGiveRecursive((i)->mutex)

#ifndef ARRAY_SIZE
#define ARRAY_SIZE(x)               sizeof(x) / sizeof((x)[0])
#endif

/**
 * Use the full resolution of the sensor for statistics.
 */
#define ISP_REGION_START            (0)
#define ISP_REGION_END              (1)

#define ISP_STARTED(iv)             ((iv)->isp_proc != NULL)

#define ISP_STATS_AWB_FLAG          ESP_VIDEO_ISP_STATS_FLAG_AWB
#define ISP_STATS_AE_FLAG           ESP_VIDEO_ISP_STATS_FLAG_AE
#define ISP_STATS_HIST_FLAG         ESP_VIDEO_ISP_STATS_FLAG_HIST
#define ISP_STATS_SHARPEN_FLAG      ESP_VIDEO_ISP_STATS_FLAG_SHARPEN
#define ISP_STATS_AF_FLAG           ESP_VIDEO_ISP_STATS_FLAG_AF

#define ISP_STATS_FLAGS             (ISP_STATS_AE_FLAG | ISP_STATS_HIST_FLAG)

#define ISP_LSC_GET_GRIDS(res)      (((res) - 1) / 2 / ISP_LL_LSC_GRID_HEIGHT + 2)

#if ESP_VIDEO_ISP_DEVICE_ONCE_CONFIG
#define ISP_CHECK_RETURN(ret)      (ret != ESP_OK)
#else
#define ISP_CHECK_RETURN(ret)      (ret != ESP_ERR_INVALID_STATE)
#endif

#define ISP_CONFIGURE_HANDLE(call, module_name)                                     \
do {                                                                                \
    esp_err_t __ret = (call);                                                       \
    if (__ret != ESP_OK) {                                                          \
        if (ISP_CHECK_RETURN(__ret)) {                                              \
            ESP_RETURN_ON_ERROR(__ret, TAG, "failed to configure %s", module_name); \
        }                                                                           \
        else {                                                                      \
            ESP_LOGW(TAG, "%s has been configured, skip this step", module_name);   \
        }                                                                           \
    }                                                                               \
} while (0)

struct isp_video {
    isp_proc_handle_t isp_proc;

    struct esp_video *video;

    isp_awb_ctlr_t awb_ctlr;
    isp_ae_ctlr_t ae_ctlr;
    isp_hist_ctlr_t hist_ctlr;
    isp_af_ctlr_t af_ctlr;

    portMUX_TYPE spinlock;
    SemaphoreHandle_t mutex;

    /* AWB configuration */

    float red_balance_gain;
    float blue_balance_gain;

    /* CCM configuration */

    uint8_t denoising_level;
    uint8_t bf_matrix[ISP_BF_TEMPLATE_X_NUMS][ISP_BF_TEMPLATE_Y_NUMS];

    /* CCM configuration */

    float ccm_matrix[ISP_CCM_DIMENSION][ISP_CCM_DIMENSION];

    /* Sharpen Configuration */

    uint8_t h_thresh;
    uint8_t l_thresh;

    float h_coeff;
    float m_coeff;

    uint8_t sharpen_matrix[ISP_SHARPEN_TEMPLATE_X_NUMS][ISP_SHARPEN_TEMPLATE_Y_NUMS];

    /* GAMMA Configuration */

    esp_video_isp_gamma_ext_t gamma;

    /* Demosaic Configuration */

    float gradient_ratio;

    /* Color Configuration */

    esp_isp_color_config_t color_config;

    /* Auto white balance statistics range configuration */

    esp_video_isp_awb_t awb;

#if ESP_VIDEO_ISP_DEVICE_LSC
    /* LSC Configuration */

    size_t lsc_gain_size;
    esp_isp_lsc_gain_array_t lsc_gain_array;
#endif

#if ESP_VIDEO_ISP_DEVICE_BLC
    /* BLC Configuration */

    esp_video_isp_blc_t blc_config;
#endif

#if ESP_VIDEO_ISP_DEVICE_DPC
    /* DPC dynamic Configuration */

    esp_video_isp_dpc_dynamic_t dpc_dyn_config;

    /* DPC static Configuration */

    esp_video_isp_dpc_static_t dpc_static_config;
#endif

    esp_video_isp_af_t af_config;

    esp_video_isp_ae_t ae_config;

    esp_video_isp_hist_t hist_config;

    /* Application command target */

    uint8_t red_balance_enable      : 1;
    uint8_t blue_balance_enable     : 1;
    uint8_t bf_enable               : 1;
    uint8_t ccm_enable              : 1;
    uint8_t sharpen_enable          : 1;
    uint8_t demosaic_enable         : 1;

#if ESP_VIDEO_ISP_DEVICE_LSC
    uint8_t lsc_enable              : 1;
#endif

    /* ISP pipeline state */

    uint8_t ae_started              : 1;
    uint8_t hist_started            : 1;
    uint8_t bf_started              : 1;
    uint8_t ccm_started             : 1;
    uint8_t sharpen_started         : 1;
    uint8_t gamma_started           : 1;
    uint8_t demosaic_started        : 1;
    uint8_t awb_started             : 1;

#if ESP_VIDEO_ISP_DEVICE_WBG
    uint8_t wbg_started             : 1;
#endif

#if ESP_VIDEO_ISP_DEVICE_LSC
    uint8_t lsc_started             : 1;
#endif

#if ESP_VIDEO_ISP_DEVICE_BLC
    uint8_t blc_started             : 1;
#endif

#if ESP_VIDEO_ISP_DEVICE_DPC
    uint8_t dpc_started             : 1;
#endif

    uint8_t af_started              : 1;

#if ESP_VIDEO_ISP_DEVICE_CROP
    uint8_t crop_started            : 1;
#endif

    /**
     * Output format dependence:
     *
     *   when output format is RAW8/10/12, AF can't be enable
     */

    uint8_t af_support              : 1;

    /* Meta capture state */

    uint8_t capture_meta            : 1;
    uint8_t rect_set                : 1;

    /* ISP bypass mode */
    uint8_t isp_raw_bypass           : 1;

    uint8_t stats_started            : 1;

    /* Statistics data */

    uint64_t seq;
    esp_video_isp_stats_t *stats_buffer;
};

static const struct v4l2_query_ext_ctrl s_isp_qctrl[] = {
    {
        .id = V4L2_CID_RED_BALANCE,
        .type = V4L2_CTRL_TYPE_INTEGER,
        .maximum = V4L2_CID_RED_BALANCE_DEN * 3.999,
        .minimum = 1,
        .step = 1,
        .elems = sizeof(uint32_t),
        .nr_of_dims = 1,
        .default_value = 0,
        .name = "red balance",
    },
    {
        .id = V4L2_CID_BLUE_BALANCE,
        .type = V4L2_CTRL_TYPE_INTEGER,
        .maximum = V4L2_CID_BLUE_BALANCE_DEN * 3.999,
        .minimum = 1,
        .step = 1,
        .elems = sizeof(uint32_t),
        .nr_of_dims = 1,
        .default_value = 0,
        .name = "blue balance",
    },
    {
        .id = V4L2_CID_USER_ESP_ISP_BF,
        .type = V4L2_CTRL_TYPE_U8,
        .maximum = UINT8_MAX,
        .minimum = 0,
        .step = 1,
        .elems = sizeof(esp_video_isp_bf_t),
        .nr_of_dims = 1,
        .default_value = 0,
        .name = "bayer filter",
    },
    {
        .id = V4L2_CID_USER_ESP_ISP_CCM,
        .type = V4L2_CTRL_TYPE_U8,
        .maximum = UINT8_MAX,
        .minimum = 0,
        .step = 1,
        .elems = sizeof(esp_video_isp_ccm_t),
        .nr_of_dims = 1,
        .default_value = 0,
        .name = "color correction matrix",
    },
    {
        .id = V4L2_CID_USER_ESP_ISP_SHARPEN,
        .type = V4L2_CTRL_TYPE_U8,
        .maximum = UINT8_MAX,
        .minimum = 0,
        .step = 1,
        .elems = sizeof(esp_video_isp_sharpen_t),
        .nr_of_dims = 1,
        .default_value = 0,
        .name = "sharpen",
    },
    {
        .id = V4L2_CID_USER_ESP_ISP_GAMMA,
        .type = V4L2_CTRL_TYPE_U8,
        .maximum = UINT8_MAX,
        .minimum = 0,
        .step = 1,
        .elems = sizeof(esp_video_isp_gamma_t),
        .nr_of_dims = 1,
        .default_value = 0,
        .name = "gamma",
    },
    {
        .id = V4L2_CID_USER_ESP_ISP_GAMMA_EXT,
        .type = V4L2_CTRL_TYPE_U8,
        .maximum = UINT8_MAX,
        .minimum = 0,
        .step = 1,
        .elems = sizeof(esp_video_isp_gamma_ext_t),
        .nr_of_dims = 1,
        .default_value = 0,
        .name = "gamma_ext",
    },
    {
        .id = V4L2_CID_USER_ESP_ISP_DEMOSAIC,
        .type = V4L2_CTRL_TYPE_U8,
        .maximum = UINT8_MAX,
        .minimum = 0,
        .step = 1,
        .elems = sizeof(esp_video_isp_demosaic_t),
        .nr_of_dims = 1,
        .default_value = 0,
        .name = "demosaic",
    },
    {
        .id = V4L2_CID_USER_ESP_ISP_WB,
        .type = V4L2_CTRL_TYPE_U8,
        .maximum = UINT8_MAX,
        .minimum = 0,
        .step = 1,
        .elems = sizeof(esp_video_isp_wb_t),
        .nr_of_dims = 1,
        .default_value = 0,
        .name = "white balance",
    },
    {
        .id = V4L2_CID_BRIGHTNESS,
        .type = V4L2_CTRL_TYPE_INTEGER,
        .maximum = ISP_LL_COLOR_BRIGNTNESS_MAX,
        .minimum = ISP_LL_COLOR_BRIGNTNESS_MIN,
        .step = 1,
        .elems = sizeof(int32_t),
        .nr_of_dims = 1,
        .default_value = ISP_BRIGHTNESS_DEFAULT,
        .name = "brightness",
    },
    {
        .id = V4L2_CID_CONTRAST,
        .type = V4L2_CTRL_TYPE_INTEGER,
        .maximum = ISP_LL_COLOR_CONTRAST_MAX,
        .minimum = 0,
        .step = 1,
        .elems = sizeof(uint32_t),
        .nr_of_dims = 1,
        .default_value = ISP_CONTRAST_DEFAULT,
        .name = "contrast",
    },
    {
        .id = V4L2_CID_SATURATION,
        .type = V4L2_CTRL_TYPE_INTEGER,
        .maximum = ISP_LL_COLOR_SATURATION_MAX,
        .minimum = 0,
        .step = 1,
        .elems = sizeof(uint32_t),
        .nr_of_dims = 1,
        .default_value = ISP_SATURATION_DEFAULT,
        .name = "saturation",
    },
    {
        .id = V4L2_CID_HUE,
        .type = V4L2_CTRL_TYPE_INTEGER,
        .maximum = ISP_LL_COLOR_HUE_MAX,
        .minimum = 0,
        .step = 1,
        .elems = sizeof(uint32_t),
        .nr_of_dims = 1,
        .default_value = ISP_HUE_DEFAULT,
        .name = "hue",
    },
    {
        .id = V4L2_CID_USER_ESP_ISP_AWB,
        .type = V4L2_CTRL_TYPE_U8,
        .maximum = UINT8_MAX,
        .minimum = 0,
        .step = 1,
        .elems = sizeof(esp_video_isp_awb_t),
        .nr_of_dims = 1,
        .default_value = 0,
        .name = "AWB",
    },
#if ESP_VIDEO_ISP_DEVICE_LSC
    {
        .id = V4L2_CID_USER_ESP_ISP_LSC,
        .type = V4L2_CTRL_TYPE_U8,
        .maximum = UINT8_MAX,
        .minimum = 0,
        .step = 1,
        .elems = sizeof(esp_video_isp_lsc_t),
        .nr_of_dims = 1,
        .default_value = 0,
        .name = "LSC",
    },
#endif
#if ESP_VIDEO_ISP_DEVICE_BLC
    {
        .id = V4L2_CID_USER_ESP_ISP_BLC,
        .type = V4L2_CTRL_TYPE_U8,
        .maximum = UINT8_MAX,
        .minimum = 0,
        .step = 1,
        .elems = sizeof(esp_video_isp_blc_t),
        .nr_of_dims = 1,
        .default_value = 0,
        .name = "BLC",
    },
#endif
#if ESP_VIDEO_ISP_DEVICE_DPC
    {
        .id = V4L2_CID_USER_ESP_ISP_DPC_DYNAMIC,
        .type = V4L2_CTRL_TYPE_U8,
        .maximum = UINT8_MAX,
        .minimum = 0,
        .step = 1,
        .elems = sizeof(esp_video_isp_dpc_dynamic_t),
        .nr_of_dims = 1,
        .default_value = 0,
        .name = "DPC Dynamic",
    },
    {
        .id = V4L2_CID_USER_ESP_ISP_DPC_STATIC,
        .type = V4L2_CTRL_TYPE_U8,
        .maximum = UINT8_MAX,
        .minimum = 0,
        .step = 1,
        .elems = sizeof(esp_video_isp_dpc_static_t),
        .nr_of_dims = 1,
        .default_value = 0,
        .name = "DPC Static",
    },
#endif
    {
        .id = V4L2_CID_USER_ESP_ISP_AF,
        .type = V4L2_CTRL_TYPE_U8,
        .maximum = UINT8_MAX,
        .minimum = 0,
        .step = 1,
        .elems = sizeof(esp_video_isp_af_t),
        .nr_of_dims = 1,
        .default_value = 0,
        .name = "AF",
    },
    {
        .id = V4L2_CID_USER_ESP_ISP_AE,
        .type = V4L2_CTRL_TYPE_U8,
        .maximum = UINT8_MAX,
        .minimum = 0,
        .step = 1,
        .elems = sizeof(esp_video_isp_ae_t),
        .nr_of_dims = 1,
        .default_value = 0,
        .name = "AE",
    },
    {
        .id = V4L2_CID_USER_ESP_ISP_HIST,
        .type = V4L2_CTRL_TYPE_U8,
        .maximum = UINT8_MAX,
        .minimum = 0,
        .step = 1,
        .elems = sizeof(esp_video_isp_hist_t),
        .nr_of_dims = 1,
        .default_value = 0,
        .name = "HIST",
    },
};
static const int s_isp_qctrl_nums = ARRAY_SIZE(s_isp_qctrl);
static const char *TAG = "isp_video";

static struct isp_video s_isp_video;

static bool isp_color_is_raw_type(isp_color_t color)
{
    switch (color) {
    case ISP_COLOR_RAW8:
        return true;
    case ISP_COLOR_RAW10:
        return true;
    case ISP_COLOR_RAW12:
        return true;
    default:
        return false;
    }
}

static esp_err_t isp_stats_done(struct isp_video *isp_video, const void *buffer, uint32_t flags)
{
    esp_err_t ret = ESP_OK;
    uint32_t target_flags = ISP_STATS_FLAGS;

    portENTER_CRITICAL(&isp_video->spinlock);
    if (!isp_video->capture_meta) {
        ret = ESP_ERR_INVALID_STATE;
        goto exit;
    }

    if (!isp_video->stats_buffer) {
        struct esp_video_buffer_element *element;

        element = META_VIDEO_GET_QUEUED_ELEMENT(isp_video->video);
        if (!element) {
            ret = ESP_ERR_NO_MEM;
            goto exit;
        }

        isp_video->stats_buffer = (esp_video_isp_stats_t *)element->buffer;
        isp_video->stats_buffer->flags = 0;
    }

    switch (flags) {
    case ISP_STATS_AWB_FLAG: {
        const esp_isp_awb_evt_data_t *edata = (const esp_isp_awb_evt_data_t *)buffer;
        esp_isp_awb_evt_data_t *awb_stats = &isp_video->stats_buffer->awb;

        *awb_stats = *edata;
#if ESP_VIDEO_ISP_DEVICE_AWB_SUBWIN
        isp_video->stats_buffer->flags |= ESP_VIDEO_ISP_STATS_FLAG_AWB_SUBWIN;
#endif
        break;
    }
    case ISP_STATS_AE_FLAG: {
        const esp_isp_ae_env_detector_evt_data_t *edata = (const esp_isp_ae_env_detector_evt_data_t *)buffer;
        esp_isp_ae_env_detector_evt_data_t *ae_stats = &isp_video->stats_buffer->ae;

        *ae_stats = *edata;
        break;
    }
    case ISP_STATS_HIST_FLAG: {
        const esp_isp_hist_evt_data_t *edata = (const esp_isp_hist_evt_data_t *)buffer;
        esp_isp_hist_evt_data_t *hist_stats = &isp_video->stats_buffer->hist;

        *hist_stats = *edata;
        break;
    }
    case ISP_STATS_SHARPEN_FLAG: {
        const esp_isp_sharpen_evt_data_t *edata = (const esp_isp_sharpen_evt_data_t *)buffer;
        esp_isp_sharpen_evt_data_t *sharpen_stats = &isp_video->stats_buffer->sharpen;

        *sharpen_stats = *edata;
        break;
    }
    case ISP_STATS_AF_FLAG: {
        const esp_isp_af_env_detector_evt_data_t *edata = (const esp_isp_af_env_detector_evt_data_t *)buffer;
        esp_isp_af_env_detector_evt_data_t *af_stats = &isp_video->stats_buffer->af;

        *af_stats = *edata;
        break;
    }
    default:
        ESP_EARLY_LOGE(TAG, "flags=%" PRIx32 " is not supported", flags);
        ret = ESP_ERR_INVALID_ARG;
        goto exit;
    }

    isp_video->stats_buffer->flags |= flags;
    if (isp_video->sharpen_started) {
        target_flags |= ISP_STATS_SHARPEN_FLAG;
    }
    if (isp_video->af_started) {
        target_flags |= ISP_STATS_AF_FLAG;
    }
    if (isp_video->awb_started) {
        target_flags |= ISP_STATS_AWB_FLAG;
    }
    if ((isp_video->stats_buffer->flags & target_flags) == target_flags) {
        if (isp_video->stats_started) {
            isp_video->stats_buffer->flags |= ESP_VIDEO_ISP_STATS_FLAG_STARTED;
            isp_video->stats_started = false;
        }
        isp_video->stats_buffer->seq = isp_video->seq++;
        META_VIDEO_DONE_BUF(isp_video->video, isp_video->stats_buffer, sizeof(esp_video_isp_stats_t));
        isp_video->stats_buffer = NULL;
    }

exit:
    portEXIT_CRITICAL(&isp_video->spinlock);
    return ret;
}

static bool isp_hist_stats_done(isp_hist_ctlr_t hist_ctlr, const esp_isp_hist_evt_data_t *edata, void *user_data)
{
    esp_err_t ret;
    struct isp_video *isp_video = (struct isp_video *)user_data;

    ret = isp_stats_done(isp_video, edata, ISP_STATS_HIST_FLAG);

    return ret == ESP_OK ? true : false;
}

static esp_err_t isp_start_hist(struct isp_video *isp_video)
{
    if (isp_video->hist_started) {
        return ESP_OK;
    }

    esp_err_t ret;
    esp_isp_hist_config_t hist_config = {
#if CONFIG_ESP_VIDEO_ISP_DEVICE_HIST_SAMPLING_YUV_Y
        .hist_mode = ISP_HIST_SAMPLING_YUV_Y,
#else /* CONFIG_ESP_VIDEO_ISP_DEVICE_HIST_SAMPLING_YUV_Y */
        .hist_mode = ISP_HIST_SAMPLING_RGB,
#endif /* CONFIG_ESP_VIDEO_ISP_DEVICE_HIST_SAMPLING_YUV_Y */
        .window = isp_video->hist_config.windows[0],
        .rgb_coefficient = {
            .coeff_b = {{85, 0}},
            .coeff_g = {{85, 0}},
            .coeff_r = {{85, 0}},
        },
        .window_weight = {
            {.decimal = 10, .integer = 0}, {.decimal = 10, .integer = 0}, {.decimal = 10, .integer = 0}, {.decimal = 10, .integer = 0}, {.decimal = 10, .integer = 0},
            {.decimal = 10, .integer = 0}, {.decimal = 10, .integer = 0}, {.decimal = 11, .integer = 0}, {.decimal = 10, .integer = 0}, {.decimal = 10, .integer = 0},
            {.decimal = 10, .integer = 0}, {.decimal = 11, .integer = 0}, {.decimal = 12, .integer = 0}, {.decimal = 11, .integer = 0}, {.decimal = 10, .integer = 0},
            {.decimal = 10, .integer = 0}, {.decimal = 10, .integer = 0}, {.decimal = 11, .integer = 0}, {.decimal = 10, .integer = 0}, {.decimal = 10, .integer = 0},
            {.decimal = 10, .integer = 0}, {.decimal = 10, .integer = 0}, {.decimal = 10, .integer = 0}, {.decimal = 10, .integer = 0}, {.decimal = 10, .integer = 0},
        },
        .segment_threshold = {16, 32, 48, 64, 80, 96, 112, 128, 144, 160, 176, 192, 208, 224, 240},
    };
    esp_isp_hist_cbs_t hist_cb = {
        .on_statistics_done = isp_hist_stats_done,
    };

    ESP_RETURN_ON_ERROR(esp_isp_new_hist_controller(isp_video->isp_proc, &hist_config, &isp_video->hist_ctlr), TAG, "failed to new histogram");

    ESP_GOTO_ON_ERROR(esp_isp_hist_register_event_callbacks(isp_video->hist_ctlr, &hist_cb, isp_video), fail_0, TAG, "failed to register histogram callback");
    ESP_GOTO_ON_ERROR(esp_isp_hist_controller_enable(isp_video->hist_ctlr), fail_0, TAG, "failed to enable histogram");
    ESP_GOTO_ON_ERROR(esp_isp_hist_controller_start_continuous_statistics(isp_video->hist_ctlr), fail_1, TAG, "failed to start histogram");

    isp_video->hist_started = true;

    return ESP_OK;

fail_1:
    esp_isp_hist_controller_disable(isp_video->hist_ctlr);
fail_0:
    esp_isp_del_hist_controller(isp_video->hist_ctlr);
    isp_video->hist_ctlr = NULL;
    return ret;
}

static esp_err_t isp_stop_hist(struct isp_video *isp_video)
{
    if (!isp_video->hist_started) {
        return ESP_OK;
    }

    ESP_RETURN_ON_ERROR(esp_isp_hist_controller_stop_continuous_statistics(isp_video->hist_ctlr), TAG, "failed to stop histogram");
    ESP_RETURN_ON_ERROR(esp_isp_hist_controller_disable(isp_video->hist_ctlr), TAG, "failed to disable histogram");
    ESP_RETURN_ON_ERROR(esp_isp_del_hist_controller(isp_video->hist_ctlr), TAG, "failed to delete histogram");

    isp_video->hist_ctlr = NULL;
    isp_video->hist_started = false;

    return ESP_OK;
}

static esp_err_t isp_reconfigure_hist(struct isp_video *isp_video)
{
    ESP_RETURN_ON_ERROR(isp_stop_hist(isp_video), TAG, "failed to stop HIST");
    ESP_RETURN_ON_ERROR(isp_start_hist(isp_video), TAG, "failed to start HIST");

    return ESP_OK;
}

static bool isp_awb_stats_done(isp_awb_ctlr_t awb_ctlr, const esp_isp_awb_evt_data_t *edata, void *user_data)
{
    esp_err_t ret;
    struct isp_video *isp_video = (struct isp_video *)user_data;

    ret = isp_stats_done(isp_video, edata, ISP_STATS_AWB_FLAG);

    return ret == ESP_OK ? true : false;
}

static void isp_init_awb_param(struct isp_video *isp_video, esp_isp_awb_config_t *awb_config)
{
    esp_video_isp_awb_t *awb = &isp_video->awb;

    memset(awb_config, 0, sizeof(esp_isp_awb_config_t));

#if ESP_VIDEO_ISP_DRIVER_NEW_AWB_SAMPLE_POINT
    awb_config->sample_point = ISP_AWB_SAMPLE_POINT_0;
#else
    awb_config->sample_point = ISP_AWB_SAMPLE_POINT_BEFORE_CCM;
#endif

    awb_config->white_patch.luminance.max = (float)awb->green_max * (1 + awb->rg_max + awb->bg_max);
    awb_config->white_patch.luminance.min = (float)awb->green_min * (1 + awb->rg_min + awb->bg_min);

    awb_config->white_patch.red_green_ratio.max = awb->rg_max;
    awb_config->white_patch.red_green_ratio.min = awb->rg_min;

    awb_config->white_patch.blue_green_ratio.max = awb->bg_max;
    awb_config->white_patch.blue_green_ratio.min = awb->bg_min;

    awb_config->window = awb->windows[0];
#if ESP_VIDEO_ISP_DEVICE_AWB_SUBWIN
    /* Align subwindow to AWB grid and keep it within the main window. */
    awb_config->subwindow = awb->windows[0];
    awb_config->subwindow.top_left.x = (awb_config->subwindow.top_left.x + ISP_AWB_WINDOW_X_NUM - 1) /
                                       ISP_AWB_WINDOW_X_NUM * ISP_AWB_WINDOW_X_NUM;
    awb_config->subwindow.top_left.y = (awb_config->subwindow.top_left.y + ISP_AWB_WINDOW_Y_NUM - 1) /
                                       ISP_AWB_WINDOW_Y_NUM * ISP_AWB_WINDOW_Y_NUM;
    awb_config->subwindow.btm_right.x = awb_config->subwindow.btm_right.x / ISP_AWB_WINDOW_X_NUM *
                                        ISP_AWB_WINDOW_X_NUM - 1;
    awb_config->subwindow.btm_right.y = awb_config->subwindow.btm_right.y / ISP_AWB_WINDOW_Y_NUM *
                                        ISP_AWB_WINDOW_Y_NUM - 1;
#endif
}

static esp_err_t isp_start_awb(struct isp_video *isp_video)
{
    esp_err_t ret;
    /* Zero-init so subwindow stays all-zero (= disabled) when
     * isp_init_awb_param() does not populate it. Otherwise random stack
     * data in subwindow trips the rev>=3.0 "subwindow exceeds window range"
     * validation in s_esp_isp_awb_config_hardware. */
    esp_isp_awb_config_t awb_config = {0};
    esp_isp_awb_cbs_t awb_cb = {
        .on_statistics_done = isp_awb_stats_done,
    };

    if (isp_video->awb_started) {
        return ESP_OK;
    }

    isp_init_awb_param(isp_video, &awb_config);

    ESP_RETURN_ON_ERROR(esp_isp_new_awb_controller(isp_video->isp_proc, &awb_config, &isp_video->awb_ctlr), TAG, "failed to new AWB");

    ESP_GOTO_ON_ERROR(esp_isp_awb_register_event_callbacks(isp_video->awb_ctlr, &awb_cb, isp_video), fail_0, TAG, "failed to register AWB callback");
    ESP_GOTO_ON_ERROR(esp_isp_awb_controller_enable(isp_video->awb_ctlr), fail_0, TAG, "failed to enable AWB");
    ESP_GOTO_ON_ERROR(esp_isp_awb_controller_start_continuous_statistics(isp_video->awb_ctlr), fail_1, TAG, "failed to start AWB");

    isp_video->awb_started = true;

    return ESP_OK;

fail_1:
    esp_isp_awb_controller_disable(isp_video->awb_ctlr);
fail_0:
    esp_isp_del_awb_controller(isp_video->awb_ctlr);
    isp_video->awb_ctlr = NULL;
    return ret;
}

static esp_err_t isp_reconfigure_awb(struct isp_video *isp_video)
{
    if (isp_video->awb_started) {
        /* Zero-init: see comment in isp_start_awb() above. */
        esp_isp_awb_config_t awb_config = {0};

        isp_init_awb_param(isp_video, &awb_config);

        ESP_RETURN_ON_ERROR(esp_isp_awb_controller_stop_continuous_statistics(isp_video->awb_ctlr), TAG, "failed to stop AWB");
        ESP_RETURN_ON_ERROR(esp_isp_awb_controller_reconfig(isp_video->awb_ctlr, &awb_config), TAG, "failed to reconfig AWB");
        ESP_RETURN_ON_ERROR(esp_isp_awb_controller_start_continuous_statistics(isp_video->awb_ctlr), TAG, "failed to start AWB");
    } else {
        ESP_RETURN_ON_ERROR(isp_start_awb(isp_video), TAG, "failed to start AWB in reconfigure stage");
    }

    return ESP_OK;
}

static esp_err_t isp_stop_awb(struct isp_video *isp_video)
{
    if (!isp_video->awb_started) {
        return ESP_OK;
    }

    ESP_RETURN_ON_ERROR(esp_isp_awb_controller_stop_continuous_statistics(isp_video->awb_ctlr), TAG, "failed to stop AWB");
    ESP_RETURN_ON_ERROR(esp_isp_awb_controller_disable(isp_video->awb_ctlr), TAG, "failed to disable AWB");
    ESP_RETURN_ON_ERROR(esp_isp_del_awb_controller(isp_video->awb_ctlr), TAG, "failed to delete AWB");

    isp_video->awb_ctlr = NULL;

    isp_video->awb_started = false;

    return ESP_OK;
}

static esp_err_t isp_start_bf(struct isp_video *isp_video)
{
    if (isp_video->bf_started) {
        return ESP_OK;
    }

    esp_isp_bf_config_t bf_config = {
        .denoising_level = isp_video->denoising_level,
        .padding_mode = ISP_BF_EDGE_PADDING_MODE_SRND_DATA,
        .padding_line_tail_valid_start_pixel = 0,
        .padding_line_tail_valid_end_pixel = 0,
    };

#if ESP_VIDEO_ISP_DEVICE_ONCE_CONFIG
    bf_config.flags.update_once_configured = true;
#endif

    memcpy(bf_config.bf_template, isp_video->bf_matrix, sizeof(bf_config.bf_template));

    ISP_CONFIGURE_HANDLE(esp_isp_bf_configure(isp_video->isp_proc, &bf_config), "BF");
    ESP_RETURN_ON_ERROR(esp_isp_bf_enable(isp_video->isp_proc), TAG, "failed to enable BF");
    isp_video->bf_started = true;

    return ESP_OK;
}

static esp_err_t isp_stop_bf(struct isp_video *isp_video)
{
    if (!isp_video->bf_started) {
        return ESP_OK;
    }

    ESP_RETURN_ON_ERROR(esp_isp_bf_disable(isp_video->isp_proc), TAG, "failed to disable BF");
    isp_video->bf_started = false;

    return ESP_OK;
}

static void isp_init_ccm_param(struct isp_video *isp_video, esp_isp_ccm_config_t *ccm_config)
{
    memset(ccm_config, 0, sizeof(esp_isp_ccm_config_t));
    ccm_config->saturation = true;

#if ESP_VIDEO_ISP_DEVICE_ONCE_CONFIG
    ccm_config->flags.update_once_configured = true;
#endif

#ifndef ESP_VIDEO_ISP_DEVICE_WBG
    if (isp_video->ccm_enable) {
        memcpy(ccm_config->matrix, isp_video->ccm_matrix, sizeof(ccm_config->matrix));
        /* Apply red and blue balance */
        for (int i = 0; i < ISP_CCM_DIMENSION; i++) {
            if (isp_video->red_balance_enable) {
                ccm_config->matrix[i][0] *= isp_video->red_balance_gain;
            }

            if (isp_video->blue_balance_enable) {
                ccm_config->matrix[i][2] *= isp_video->blue_balance_gain;
            }
        }
    } else {
        ccm_config->matrix[0][0] = 1.0;
        ccm_config->matrix[1][1] = 1.0;
        ccm_config->matrix[2][2] = 1.0;
        if (isp_video->red_balance_enable) {
            ccm_config->matrix[0][0] = isp_video->red_balance_gain;
        }
        if (isp_video->blue_balance_enable) {
            ccm_config->matrix[2][2] = isp_video->blue_balance_gain;
        }
    }
#else // ISP_DEVICE_WBG
    if (isp_video->ccm_enable) {
        memcpy(ccm_config->matrix, isp_video->ccm_matrix, sizeof(ccm_config->matrix));
    }
#endif
}

static esp_err_t isp_start_ccm(struct isp_video *isp_video)
{
    esp_isp_ccm_config_t ccm_config;

    if (isp_video->ccm_started) {
        return ESP_OK;
    }

    isp_init_ccm_param(isp_video, &ccm_config);
    ISP_CONFIGURE_HANDLE(esp_isp_ccm_configure(isp_video->isp_proc, &ccm_config), "CCM");
    ESP_RETURN_ON_ERROR(esp_isp_ccm_enable(isp_video->isp_proc), TAG, "failed to enable CCM");
    isp_video->ccm_started = true;

    return ESP_OK;
}

static esp_err_t isp_reconfigure_ccm(struct isp_video *isp_video)
{
    esp_isp_ccm_config_t ccm_config;

    isp_init_ccm_param(isp_video, &ccm_config);
    ISP_CONFIGURE_HANDLE(esp_isp_ccm_configure(isp_video->isp_proc, &ccm_config), "CCM");
    if (!isp_video->ccm_started) {
        ESP_RETURN_ON_ERROR(esp_isp_ccm_enable(isp_video->isp_proc), TAG, "failed to enable CCM");
        isp_video->ccm_started = true;
    }

    return ESP_OK;
}

#if !ESP_VIDEO_ISP_DEVICE_WBG
static esp_err_t isp_reconfigure_white_balance(struct isp_video *isp_video)
{
    return isp_reconfigure_ccm(isp_video);
}
#endif

static esp_err_t isp_stop_ccm(struct isp_video *isp_video)
{
    if (!isp_video->ccm_started) {
        return ESP_OK;
    }

    ESP_RETURN_ON_ERROR(esp_isp_ccm_disable(isp_video->isp_proc), TAG, "failed to disable CCM");
    isp_video->ccm_started = false;

    return ESP_OK;
}

static bool isp_ae_stats_done(isp_ae_ctlr_t ae_ctlr, const esp_isp_ae_env_detector_evt_data_t *edata, void *user_data)
{
    esp_err_t ret;
    struct isp_video *isp_video = (struct isp_video *)user_data;

    ret = isp_stats_done(isp_video, edata, ISP_STATS_AE_FLAG);

    return ret == ESP_OK ? true : false;
}

static esp_err_t isp_start_ae(struct isp_video *isp_video)
{
    esp_err_t ret = ESP_OK;

    if (isp_video->ae_started) {
        return ESP_OK;
    }

    esp_isp_ae_config_t ae_config = {
#if ESP_VIDEO_ISP_DRIVER_NEW_AE_SAMPLE_POINT
        .sample_point = ISP_AE_SAMPLE_POINT_0,
#else
        .sample_point = ISP_AE_SAMPLE_POINT_AFTER_DEMOSAIC,
#endif
        .intr_priority = 0,
        .window = isp_video->ae_config.windows[0],
    };
    esp_isp_ae_env_detector_evt_cbs_t cbs = {
        .on_env_statistics_done = isp_ae_stats_done,
    };

    ESP_RETURN_ON_ERROR(esp_isp_new_ae_controller(isp_video->isp_proc, &ae_config, &isp_video->ae_ctlr), TAG, "failed to new AE");

    ESP_GOTO_ON_ERROR(esp_isp_ae_env_detector_register_event_callbacks(isp_video->ae_ctlr, &cbs, isp_video), fail_0, TAG, "failed to register AE callback");
    ESP_GOTO_ON_ERROR(esp_isp_ae_controller_enable(isp_video->ae_ctlr), fail_0, TAG, "failed to enable AE");
    ESP_GOTO_ON_ERROR(esp_isp_ae_controller_start_continuous_statistics(isp_video->ae_ctlr), fail_1, TAG, "failed to start AE");
    isp_video->ae_started = true;

    return ESP_OK;

fail_1:
    esp_isp_ae_controller_disable(isp_video->ae_ctlr);
fail_0:
    esp_isp_del_ae_controller(isp_video->ae_ctlr);
    isp_video->ae_ctlr = NULL;
    return ret;
}

static esp_err_t isp_stop_ae(struct isp_video *isp_video)
{
    if (!isp_video->ae_started) {
        return ESP_OK;
    }

    ESP_RETURN_ON_ERROR(esp_isp_ae_controller_stop_continuous_statistics(isp_video->ae_ctlr), TAG, "failed to stop AE");
    ESP_RETURN_ON_ERROR(esp_isp_ae_controller_disable(isp_video->ae_ctlr), TAG, "failed to disable AE");
    ESP_RETURN_ON_ERROR(esp_isp_del_ae_controller(isp_video->ae_ctlr), TAG, "failed to delete AE");
    isp_video->ae_ctlr = NULL;
    isp_video->ae_started = false;

    return ESP_OK;
}

static esp_err_t isp_reconfigure_ae(struct isp_video *isp_video)
{
    ESP_RETURN_ON_ERROR(isp_stop_ae(isp_video), TAG, "failed to stop AE");
    ESP_RETURN_ON_ERROR(isp_start_ae(isp_video), TAG, "failed to start AE");

    return ESP_OK;
}

static bool isp_sharpen_stats_done(isp_proc_handle_t proc, const esp_isp_sharpen_evt_data_t *edata, void *user_data)
{
    esp_err_t ret;
    struct isp_video *isp_video = (struct isp_video *)user_data;

    ret = isp_stats_done(isp_video, edata, ISP_STATS_SHARPEN_FLAG);

    return ret == ESP_OK ? true : false;
}

static void isp_init_sharpen_param(struct isp_video *isp_video, esp_isp_sharpen_config_t *sharpen_config)
{
    uint8_t h_amount = 1 << ISP_SHARPEN_H_FREQ_COEF_DEC_BITS;
    uint8_t m_amount = 1 << ISP_SHARPEN_M_FREQ_COEF_DEC_BITS;
    uint8_t h_integer = (uint8_t)(isp_video->h_coeff * h_amount);
    uint8_t m_integer = (uint8_t)(isp_video->m_coeff * m_amount);

    memset(sharpen_config, 0, sizeof(esp_isp_sharpen_config_t));

    sharpen_config->h_freq_coeff.integer = h_integer / m_amount;
    sharpen_config->h_freq_coeff.decimal = h_integer % m_amount;

    sharpen_config->m_freq_coeff.integer = m_integer / m_amount;
    sharpen_config->m_freq_coeff.decimal = m_integer % m_amount;

    sharpen_config->h_thresh = isp_video->h_thresh;
    sharpen_config->l_thresh = isp_video->l_thresh;
    sharpen_config->padding_mode = ISP_SHARPEN_EDGE_PADDING_MODE_SRND_DATA;

#if ESP_VIDEO_ISP_DEVICE_ONCE_CONFIG
    sharpen_config->flags.update_once_configured = true;
#endif

    for (int i = 0; i < ISP_SHARPEN_TEMPLATE_X_NUMS; i++) {
        for (int j = 0; j < ISP_SHARPEN_TEMPLATE_Y_NUMS; j++) {
            sharpen_config->sharpen_template[i][j] = isp_video->sharpen_matrix[i][j];
        }
    }
}

static esp_err_t isp_start_sharpen(struct isp_video *isp_video)
{
    esp_isp_sharpen_config_t sharpen_config;

    if (isp_video->sharpen_started) {
        return ESP_OK;
    }

    isp_init_sharpen_param(isp_video, &sharpen_config);
    ISP_CONFIGURE_HANDLE(esp_isp_sharpen_configure(isp_video->isp_proc, &sharpen_config), "sharpen");
    ESP_RETURN_ON_ERROR(esp_isp_sharpen_enable(isp_video->isp_proc), TAG, "failed to enable sharpen");
    isp_video->sharpen_started = true;

    return ESP_OK;
}

static esp_err_t isp_reconfigure_sharpen(struct isp_video *isp_video)
{
    esp_isp_sharpen_config_t sharpen_config;

    isp_init_sharpen_param(isp_video, &sharpen_config);
    ESP_RETURN_ON_ERROR(esp_isp_sharpen_configure(isp_video->isp_proc, &sharpen_config), TAG, "failed to configure sharpen");
    if (!isp_video->sharpen_started) {
        ESP_RETURN_ON_ERROR(esp_isp_sharpen_enable(isp_video->isp_proc), TAG, "failed to enable sharpen");
        isp_video->sharpen_started = true;
    }

    return ESP_OK;
}

static esp_err_t isp_stop_sharpen(struct isp_video *isp_video)
{
    if (!isp_video->sharpen_started) {
        return ESP_OK;
    }

    ESP_RETURN_ON_ERROR(esp_isp_sharpen_disable(isp_video->isp_proc), TAG, "failed to disable sharpen");
    isp_video->sharpen_started = false;

    return ESP_OK;
}

static void isp_init_gamma_param(struct isp_video *isp_video, isp_gamma_curve_points_t *gamma_config, int channel)
{
    esp_video_isp_gamma_point_t *points = channel == 0 ? isp_video->gamma.red_points :
                                          channel == 1 ? isp_video->gamma.green_points : isp_video->gamma.blue_points;

    memset(gamma_config, 0, sizeof(isp_gamma_curve_points_t));
    for (int i = 0; i < ISP_GAMMA_CURVE_POINTS_NUM; i++) {
        gamma_config->pt[i].x = points[i].x;
        gamma_config->pt[i].y = points[i].y;
    }
}

static esp_err_t isp_start_gamma(struct isp_video *isp_video)
{
    isp_gamma_curve_points_t gamma_config;

    if (isp_video->gamma_started) {
        return ESP_OK;
    }

    /**
     * The first time to start GAMMA, we need to configure the GAMMA for all channels.
     */

    isp_init_gamma_param(isp_video, &gamma_config, 0);
    ESP_RETURN_ON_ERROR(esp_isp_gamma_configure(isp_video->isp_proc, COLOR_COMPONENT_R, &gamma_config), TAG, "failed to configure R GAMMA");

    isp_init_gamma_param(isp_video, &gamma_config, 1);
    ESP_RETURN_ON_ERROR(esp_isp_gamma_configure(isp_video->isp_proc, COLOR_COMPONENT_G, &gamma_config), TAG, "failed to configure G GAMMA");

    isp_init_gamma_param(isp_video, &gamma_config, 2);
    ESP_RETURN_ON_ERROR(esp_isp_gamma_configure(isp_video->isp_proc, COLOR_COMPONENT_B, &gamma_config), TAG, "failed to configure B GAMMA");

    ESP_RETURN_ON_ERROR(esp_isp_gamma_enable(isp_video->isp_proc), TAG, "failed to enable GAMMA");
    isp_video->gamma.flags = 0; // Clear all flags
    isp_video->gamma_started = true;

    return ESP_OK;
}

static esp_err_t isp_reconfigure_gamma(struct isp_video *isp_video)
{
    isp_gamma_curve_points_t gamma_config;

    /**
     * If the GAMMA extension flags are set, we need to configure the GAMMA for the corresponding channel.
     */

    if (isp_video->gamma.flags & ESP_VIDEO_ISP_GAMMA_EXT_FLAG_RED) {
        isp_init_gamma_param(isp_video, &gamma_config, 0);
        ESP_RETURN_ON_ERROR(esp_isp_gamma_configure(isp_video->isp_proc, COLOR_COMPONENT_R, &gamma_config), TAG, "failed to configure R GAMMA");
        isp_video->gamma.flags &= ~ESP_VIDEO_ISP_GAMMA_EXT_FLAG_RED;
    }
    if (isp_video->gamma.flags & ESP_VIDEO_ISP_GAMMA_EXT_FLAG_GREEN) {
        isp_init_gamma_param(isp_video, &gamma_config, 1);
        ESP_RETURN_ON_ERROR(esp_isp_gamma_configure(isp_video->isp_proc, COLOR_COMPONENT_G, &gamma_config), TAG, "failed to configure G GAMMA");
        isp_video->gamma.flags &= ~ESP_VIDEO_ISP_GAMMA_EXT_FLAG_GREEN;
    }
    if (isp_video->gamma.flags & ESP_VIDEO_ISP_GAMMA_EXT_FLAG_BLUE) {
        isp_init_gamma_param(isp_video, &gamma_config, 2);
        ESP_RETURN_ON_ERROR(esp_isp_gamma_configure(isp_video->isp_proc, COLOR_COMPONENT_B, &gamma_config), TAG, "failed to configure B GAMMA");
        isp_video->gamma.flags &= ~ESP_VIDEO_ISP_GAMMA_EXT_FLAG_BLUE;
    }

    if (!isp_video->gamma_started) {
        ESP_RETURN_ON_ERROR(esp_isp_gamma_enable(isp_video->isp_proc), TAG, "failed to enable GAMMA");
        isp_video->gamma_started = true;
    }

    return ESP_OK;
}

static esp_err_t isp_stop_gamma(struct isp_video *isp_video)
{
    if (!isp_video->gamma_started) {
        return ESP_OK;
    }

    ESP_RETURN_ON_ERROR(esp_isp_gamma_disable(isp_video->isp_proc), TAG, "failed to disable GAMMA");
    isp_video->gamma.flags = 0; // Clear all flags
    isp_video->gamma_started = false;

    return ESP_OK;
}

static void isp_init_demosaic_param(struct isp_video *isp_video, esp_isp_demosaic_config_t *demosaic_config)
{
    uint32_t gradient_ratio_amount = 1 << ISP_DEMOSAIC_GRAD_RATIO_DEC_BITS;
    uint32_t gradient_ratio_val = (uint32_t)(isp_video->gradient_ratio * gradient_ratio_amount);

    memset(demosaic_config, 0, sizeof(esp_isp_demosaic_config_t));
    demosaic_config->grad_ratio.integer = gradient_ratio_val / gradient_ratio_amount;
    demosaic_config->grad_ratio.decimal = gradient_ratio_val % gradient_ratio_amount;
}

static esp_err_t isp_start_demosaic(struct isp_video *isp_video)
{
    esp_isp_demosaic_config_t demosaic_config;

    if (isp_video->demosaic_started) {
        return ESP_OK;
    }

    isp_init_demosaic_param(isp_video, &demosaic_config);
    ESP_RETURN_ON_ERROR(esp_isp_demosaic_configure(isp_video->isp_proc, &demosaic_config), TAG, "failed to configure demosaic");
    ESP_RETURN_ON_ERROR(esp_isp_demosaic_enable(isp_video->isp_proc), TAG, "failed to enable demosaic");
    isp_video->demosaic_started = true;

    return ESP_OK;
}

static esp_err_t isp_reconfigure_demosaic(struct isp_video *isp_video)
{
    esp_isp_demosaic_config_t demosaic_config;

    isp_init_demosaic_param(isp_video, &demosaic_config);
    ESP_RETURN_ON_ERROR(esp_isp_demosaic_configure(isp_video->isp_proc, &demosaic_config), TAG, "failed to configure demosaic");
    if (!isp_video->demosaic_started) {
        ESP_RETURN_ON_ERROR(esp_isp_demosaic_enable(isp_video->isp_proc), TAG, "failed to enable demosaic");
        isp_video->demosaic_started = true;
    }

    return ESP_OK;
}

static esp_err_t isp_stop_demosaic(struct isp_video *isp_video)
{
    if (!isp_video->demosaic_started) {
        return ESP_OK;
    }

    ESP_RETURN_ON_ERROR(esp_isp_demosaic_disable(isp_video->isp_proc), TAG, "failed to disable demosaic");
    isp_video->demosaic_started = false;

    return ESP_OK;
}

static esp_err_t isp_start_color(struct isp_video *isp_video)
{
#if ESP_VIDEO_ISP_DEVICE_ONCE_CONFIG
    isp_video->color_config.flags.update_once_configured = true;
#endif

    ISP_CONFIGURE_HANDLE(esp_isp_color_configure(isp_video->isp_proc, &isp_video->color_config), "color");
    ESP_RETURN_ON_ERROR(esp_isp_color_enable(isp_video->isp_proc), TAG, "failed to enable color");

    return ESP_OK;
}

static esp_err_t isp_reconfigure_color(struct isp_video *isp_video)
{
#if ESP_VIDEO_ISP_DEVICE_ONCE_CONFIG
    isp_video->color_config.flags.update_once_configured = true;
#endif

    ISP_CONFIGURE_HANDLE(esp_isp_color_configure(isp_video->isp_proc, &isp_video->color_config), "color");

    return ESP_OK;
}

static esp_err_t isp_stop_color(struct isp_video *isp_video)
{
    ESP_RETURN_ON_ERROR(esp_isp_color_disable(isp_video->isp_proc), TAG, "failed to disable color");

    return ESP_OK;
}

#if ESP_VIDEO_ISP_DEVICE_WBG
static esp_err_t isp_start_wbg(struct isp_video *isp_video)
{
    if (isp_video->wbg_started) {
        return ESP_OK;
    }

    uint32_t wbg_r = isp_video->red_balance_gain * (1 << ESP_VIDEO_ISP_WBG_DEC_BITS);
    uint32_t wbg_b = isp_video->blue_balance_gain * (1 << ESP_VIDEO_ISP_WBG_DEC_BITS);

    esp_isp_wbg_config_t wbg_cfg = {0};
#if ESP_VIDEO_ISP_DEVICE_ONCE_CONFIG
    wbg_cfg.flags.update_once_configured = true;
#endif
    ISP_CONFIGURE_HANDLE(esp_isp_wbg_configure(isp_video->isp_proc, &wbg_cfg), "WBG");
    ESP_RETURN_ON_ERROR(esp_isp_wbg_enable(isp_video->isp_proc), TAG, "failed to enable wbg");

    isp_wbg_gain_t wbg_gain = {
        .gain_r = wbg_r,
        .gain_g = (1 << ESP_VIDEO_ISP_WBG_DEC_BITS),
        .gain_b = wbg_b,
    };

    ISP_CONFIGURE_HANDLE(esp_isp_wbg_set_wb_gain(isp_video->isp_proc, wbg_gain), "WBG");

    isp_video->wbg_started = true;
    return ESP_OK;
}

static esp_err_t isp_reconfigure_wbg(struct isp_video *isp_video)
{
    if (!isp_video->wbg_started) {
        return isp_start_wbg(isp_video);
    }

    uint32_t wbg_r = isp_video->red_balance_gain * (1 << ESP_VIDEO_ISP_WBG_DEC_BITS);
    uint32_t wbg_b = isp_video->blue_balance_gain * (1 << ESP_VIDEO_ISP_WBG_DEC_BITS);

    isp_wbg_gain_t wbg_gain = {
        .gain_r = wbg_r,
        .gain_g = (1 << ESP_VIDEO_ISP_WBG_DEC_BITS),
        .gain_b = wbg_b,
    };

    ISP_CONFIGURE_HANDLE(esp_isp_wbg_set_wb_gain(isp_video->isp_proc, wbg_gain), "WBG");

    return ESP_OK;
}

static esp_err_t isp_stop_wbg(struct isp_video *isp_video)
{
    if (!isp_video->wbg_started) {
        return ESP_OK;
    }

    // If all the gains are 1.0f, disable the wbg
    ESP_RETURN_ON_ERROR(esp_isp_wbg_disable(isp_video->isp_proc), TAG, "failed to disable wbg");
    isp_video->wbg_started = false;
    return ESP_OK;
}
#endif

#if ESP_VIDEO_ISP_DEVICE_LSC
static esp_err_t isp_start_lsc(struct isp_video *isp_video)
{
    uint32_t h = ISP_LSC_GET_GRIDS(META_VIDEO_GET_FORMAT_HEIGHT(isp_video->video));
    uint32_t w = ISP_LSC_GET_GRIDS(META_VIDEO_GET_FORMAT_WIDTH(isp_video->video));
    esp_isp_lsc_config_t lsc_config = {
        .gain_array = &isp_video->lsc_gain_array
    };

    if (isp_video->lsc_started) {
        return ESP_OK;
    }

    ESP_RETURN_ON_FALSE(isp_video->lsc_gain_size = (w * h), ESP_ERR_INVALID_ARG, TAG, "LSC configuration is invalid");

    ESP_RETURN_ON_ERROR(esp_isp_lsc_configure(isp_video->isp_proc, &lsc_config), TAG, "failed to configure LSC");
    ESP_RETURN_ON_ERROR(esp_isp_lsc_enable(isp_video->isp_proc), TAG, "failed to enable LSC");
    isp_video->lsc_started = true;

    return ESP_OK;
}

static esp_err_t isp_reconfigure_lsc(struct isp_video *isp_video)
{
    uint32_t h = ISP_LSC_GET_GRIDS(META_VIDEO_GET_FORMAT_HEIGHT(isp_video->video));
    uint32_t w = ISP_LSC_GET_GRIDS(META_VIDEO_GET_FORMAT_WIDTH(isp_video->video));
    esp_isp_lsc_config_t lsc_config = {
        .gain_array = &isp_video->lsc_gain_array
    };

    ESP_RETURN_ON_FALSE(isp_video->lsc_gain_size = (w * h), ESP_ERR_INVALID_ARG, TAG, "LSC configuration is invalid");

    ESP_RETURN_ON_ERROR(esp_isp_lsc_configure(isp_video->isp_proc, &lsc_config), TAG, "failed to configure LSC");
    if (!isp_video->lsc_started) {
        ESP_RETURN_ON_ERROR(esp_isp_lsc_enable(isp_video->isp_proc), TAG, "failed to enable LSC");
        isp_video->lsc_started = true;
    }

    return ESP_OK;
}

static esp_err_t isp_stop_lsc(struct isp_video *isp_video)
{
    if (!isp_video->lsc_started) {
        return ESP_OK;
    }

    ESP_RETURN_ON_ERROR(esp_isp_lsc_disable(isp_video->isp_proc), TAG, "failed to disable LSC");
    isp_video->lsc_started = false;

    return ESP_OK;
}
#endif

#if ESP_VIDEO_ISP_DEVICE_BLC
static esp_err_t isp_start_blc(struct isp_video *isp_video)
{
    if (isp_video->blc_started) {
        return ESP_OK;
    }

    bool stretch_en = isp_video->blc_config.stretch_enable;

    esp_isp_blc_config_t blc_config = {
        .window = {
            .top_left = {
                .x = 0,
                .y = 0,
            },
            .btm_right = {
                .x = META_VIDEO_GET_FORMAT_WIDTH(isp_video->video), // Note: No need to subtract 1
                .y = META_VIDEO_GET_FORMAT_HEIGHT(isp_video->video), // Note: No need to subtract 1
            },
        },
        .filter_threshold = {
            .top_left_chan_thresh = 0,
            .top_right_chan_thresh = 0,
            .bottom_left_chan_thresh = 0,
            .bottom_right_chan_thresh = 0
        },
        .filter_enable = false,
        .stretch = {
            .top_left_chan_stretch_en = stretch_en,
            .top_right_chan_stretch_en = stretch_en,
            .bottom_left_chan_stretch_en = stretch_en,
            .bottom_right_chan_stretch_en = stretch_en
        }
    };

#if ESP_VIDEO_ISP_DEVICE_ONCE_CONFIG
    blc_config.flags.update_once_configured = true;
#endif

    ISP_CONFIGURE_HANDLE(esp_isp_blc_configure(isp_video->isp_proc, &blc_config), "BLC");
    ESP_RETURN_ON_ERROR(esp_isp_blc_enable(isp_video->isp_proc), TAG, "failed to enable BLC");

    esp_isp_blc_offset_t offset = {
        .top_left_chan_offset = isp_video->blc_config.top_left_offset,
        .top_right_chan_offset = isp_video->blc_config.top_right_offset,
        .bottom_left_chan_offset = isp_video->blc_config.bottom_left_offset,
        .bottom_right_chan_offset = isp_video->blc_config.bottom_right_offset
    };

    ESP_RETURN_ON_ERROR(esp_isp_blc_set_correction_offset(isp_video->isp_proc, &offset), TAG, "failed to set BLC correction offset");

    isp_video->blc_started = true;

    return ESP_OK;
}

static esp_err_t isp_reconfigure_blc(struct isp_video *isp_video)
{
    if (!isp_video->blc_started) {
        return isp_start_blc(isp_video);
    }

    esp_isp_blc_offset_t offset = {
        .top_left_chan_offset = isp_video->blc_config.top_left_offset,
        .top_right_chan_offset = isp_video->blc_config.top_right_offset,
        .bottom_left_chan_offset = isp_video->blc_config.bottom_left_offset,
        .bottom_right_chan_offset = isp_video->blc_config.bottom_right_offset
    };

    ISP_CONFIGURE_HANDLE(esp_isp_blc_set_correction_offset(isp_video->isp_proc, &offset), "BLC");

    return ESP_OK;
}

static esp_err_t isp_stop_blc(struct isp_video *isp_video)
{
    if (!isp_video->blc_started) {
        return ESP_OK;
    }

    ESP_RETURN_ON_ERROR(esp_isp_blc_disable(isp_video->isp_proc), TAG, "failed to disable BLC");
    isp_video->blc_started = false;

    return ESP_OK;
}
#endif

#if ESP_VIDEO_ISP_DEVICE_DPC
static esp_err_t isp_start_dpc(struct isp_video *isp_video)
{
    if (isp_video->dpc_started) {
        return ESP_OK;
    }

    if (!isp_video->dpc_dyn_config.enable && !isp_video->dpc_static_config.enable) {
        return ESP_OK;
    }

    if (isp_video->dpc_dyn_config.enable) {
        ISP_CONFIGURE_HANDLE(esp_isp_dpc_dynamic_configure(isp_video->isp_proc, &isp_video->dpc_dyn_config.dynamic), "DPC dynamic");
    } else {
        isp_ll_dpc_enable_dynamic_correction(isp_video->isp_proc->hal.hw, false);
    }

    if (isp_video->dpc_static_config.enable) {
        ISP_CONFIGURE_HANDLE(esp_isp_dpc_static_configure(isp_video->isp_proc, &isp_video->dpc_static_config.static_cfg), "DPC static");
    } else {
        esp_isp_dpc_static_config_t empty_static = {
            .dead_pixel_coords = NULL,
            .dead_pixel_count = 0,
        };
        ISP_CONFIGURE_HANDLE(esp_isp_dpc_static_configure(isp_video->isp_proc, &empty_static), "DPC static");
    }

    esp_isp_dpc_config_t common_config = {0};
#if ESP_VIDEO_ISP_DEVICE_ONCE_CONFIG
    common_config.flags.update_once_configured = true;
#endif
    ISP_CONFIGURE_HANDLE(esp_isp_dpc_configure(isp_video->isp_proc, &common_config), "DPC");
    ESP_RETURN_ON_ERROR(esp_isp_dpc_enable(isp_video->isp_proc), TAG, "failed to enable DPC");

    isp_video->dpc_started = true;

    return ESP_OK;
}

static esp_err_t isp_reconfigure_dpc(struct isp_video *isp_video)
{
    if (isp_video->dpc_started) {
        ESP_RETURN_ON_ERROR(esp_isp_dpc_disable(isp_video->isp_proc), TAG, "failed to disable DPC");
        isp_video->dpc_started = false;
    }

    return isp_start_dpc(isp_video);
}

static esp_err_t isp_stop_dpc(struct isp_video *isp_video)
{
    if (!isp_video->dpc_started) {
        return ESP_OK;
    }

    ESP_RETURN_ON_ERROR(esp_isp_dpc_disable(isp_video->isp_proc), TAG, "failed to disable DPC");
    isp_video->dpc_started = false;

    return ESP_OK;
}

static int isp_dpc_coord_cmp(const esp_isp_dpc_pixel_coord_t *a, const esp_isp_dpc_pixel_coord_t *b)
{
    if (a->y < b->y || (a->y == b->y && a->x < b->x)) {
        return -1;
    }
    if (a->y > b->y || (a->y == b->y && a->x > b->x)) {
        return 1;
    }
    return 0;
}

static esp_err_t isp_check_dpc_static_config(struct isp_video *isp_video, const esp_video_isp_dpc_static_t *dpc_static)
{
    const esp_isp_dpc_static_config_t *cfg = &dpc_static->static_cfg;

    ESP_RETURN_ON_FALSE(cfg->dead_pixel_count <= ESP_ISP_DPC_MAX_DEAD_PIXELS,
                        ESP_ERR_INVALID_ARG, TAG, "dead_pixel_count %" PRIu32 " exceeds max %d",
                        cfg->dead_pixel_count, ESP_ISP_DPC_MAX_DEAD_PIXELS);
    ESP_RETURN_ON_FALSE(cfg->dead_pixel_count == 0 || cfg->dead_pixel_coords != NULL,
                        ESP_ERR_INVALID_ARG, TAG, "dead_pixel_coords is NULL while dead_pixel_count > 0");

    uint32_t h_res = 0;
    uint32_t v_res = 0;
    if (isp_video->isp_proc) {
        h_res = META_VIDEO_GET_FORMAT_WIDTH(isp_video->video);
        v_res = META_VIDEO_GET_FORMAT_HEIGHT(isp_video->video);
    }

    for (uint32_t i = 0; i < cfg->dead_pixel_count; i++) {
        const esp_isp_dpc_pixel_coord_t *coord = &cfg->dead_pixel_coords[i];

        if (h_res > 0 && v_res > 0) {
            ESP_RETURN_ON_FALSE(coord->x < h_res && coord->y < v_res,
                                ESP_ERR_INVALID_ARG, TAG,
                                "dead pixel (%u, %u) is outside the input frame %ux%u",
                                coord->x, coord->y, (unsigned)h_res, (unsigned)v_res);
        }
        ESP_RETURN_ON_FALSE(i == 0 || isp_dpc_coord_cmp(coord, &cfg->dead_pixel_coords[i - 1]) > 0,
                            ESP_ERR_INVALID_ARG, TAG,
                            "dead pixel coordinates must be unique and sorted by y/x");
    }

    return ESP_OK;
}
#endif

static bool isp_af_stats_done(isp_af_ctlr_t af_ctlr, const esp_isp_af_env_detector_evt_data_t *edata, void *user_data)
{
    esp_err_t ret;
    struct isp_video *isp_video = (struct isp_video *)user_data;

    ret = isp_stats_done(isp_video, edata, ISP_STATS_AF_FLAG);

    return ret == ESP_OK ? true : false;
}

static esp_err_t isp_start_af(struct isp_video *isp_video)
{
    if (!isp_video->af_support || isp_video->af_started) {
        return ESP_OK;
    }

    esp_err_t ret = ESP_OK;
    esp_isp_af_config_t af_config = {0};
    esp_isp_af_env_detector_evt_cbs_t af_cb = {
        .on_env_statistics_done = isp_af_stats_done,
        .on_env_change = NULL,
    };

    memcpy(af_config.window, isp_video->af_config.windows, sizeof(af_config.window));
    af_config.edge_thresh = isp_video->af_config.edge_thresh;
    ESP_RETURN_ON_ERROR(esp_isp_new_af_controller(isp_video->isp_proc, &af_config, &isp_video->af_ctlr), TAG, "failed to new AF");

    ESP_GOTO_ON_ERROR(esp_isp_af_env_detector_register_event_callbacks(isp_video->af_ctlr, &af_cb, isp_video), fail_0, TAG, "failed to register cb");
    ESP_GOTO_ON_ERROR(esp_isp_af_controller_enable(isp_video->af_ctlr), fail_0, TAG, "failed to enable AF");
    ESP_GOTO_ON_ERROR(esp_isp_af_controller_start_continuous_statistics(isp_video->af_ctlr), fail_1, TAG, "failed to start AF");

    isp_video->af_started = 1;

    return ESP_OK;

fail_1:
    esp_isp_af_controller_disable(isp_video->af_ctlr);
fail_0:
    esp_isp_del_af_controller(isp_video->af_ctlr);
    isp_video->af_ctlr = NULL;
    return ret;
}

static esp_err_t isp_stop_af(struct isp_video *isp_video)
{
    if (!isp_video->af_support || !isp_video->af_started) {
        return ESP_OK;
    }

    ESP_RETURN_ON_ERROR(esp_isp_af_controller_stop_continuous_statistics(isp_video->af_ctlr), TAG, "failed to stop AF");
    ESP_RETURN_ON_ERROR(esp_isp_af_controller_disable(isp_video->af_ctlr), TAG, "failed to disable AF");
    ESP_RETURN_ON_ERROR(esp_isp_del_af_controller(isp_video->af_ctlr), TAG, "failed to delete AF");
    isp_video->af_ctlr = NULL;

    isp_video->af_started = false;

    return ESP_OK;
}

static esp_err_t isp_reconfigure_af(struct isp_video *isp_video)
{
    if (!isp_video->af_support) {
        return ESP_OK;
    }

    ESP_RETURN_ON_ERROR(isp_stop_af(isp_video), TAG, "failed to stop AF");
    ESP_RETURN_ON_ERROR(isp_start_af(isp_video), TAG, "failed to start AF");

    return ESP_OK;
}

static esp_err_t isp_start_crop(struct isp_video *isp_video, const struct v4l2_rect *crop_rect)
{
    esp_err_t ret = ESP_OK;
#if ESP_VIDEO_ISP_DEVICE_CROP
    esp_isp_crop_config_t crop_config = {
        .window = {
            .top_left = {
                .x = crop_rect->left,
                .y = crop_rect->top
            },
            .btm_right = {
                .x = crop_rect->left + crop_rect->width - 1,
                .y = crop_rect->top + crop_rect->height - 1
            }
        }
    };

    ESP_RETURN_ON_ERROR(esp_isp_crop_configure(isp_video->isp_proc, &crop_config), TAG, "failed to configure ISP crop");
    ESP_RETURN_ON_ERROR(esp_isp_crop_enable(isp_video->isp_proc), TAG, "failed to enable ISP crop");

    isp_video->crop_started = true;
#endif
    return ret;
}

static esp_err_t isp_stop_crop(struct isp_video *isp_video)
{
#if ESP_VIDEO_ISP_DEVICE_CROP
    if (isp_video->crop_started) {
        ESP_RETURN_ON_ERROR(esp_isp_crop_disable(isp_video->isp_proc), TAG, "failed to disable ISP crop");
        isp_video->crop_started = false;
    }
#endif

    return ESP_OK;
}

static esp_err_t isp_start_pipeline(struct isp_video *isp_video)
{
    esp_err_t ret;

    if (isp_video->ccm_enable || isp_video->red_balance_enable || isp_video->blue_balance_enable) {
        ESP_RETURN_ON_ERROR(isp_start_ccm(isp_video), TAG, "failed to start CCM");
    }
    if (isp_video->bf_enable) {
        ESP_GOTO_ON_ERROR(isp_start_bf(isp_video), fail_0, TAG, "failed to start BF");
    }

    if (isp_video->awb.enable) {
        ESP_GOTO_ON_ERROR(isp_start_awb(isp_video), fail_1, TAG, "failed to start AWB");
    }

    if (isp_video->ae_config.enable) {
        ESP_GOTO_ON_ERROR(isp_start_ae(isp_video), fail_2, TAG, "failed to start AE");
    }

    if (isp_video->hist_config.enable) {
        ESP_GOTO_ON_ERROR(isp_start_hist(isp_video), fail_3, TAG, "failed to start histogram");
    }

    if (isp_video->sharpen_enable) {
        ESP_GOTO_ON_ERROR(isp_start_sharpen(isp_video), fail_4, TAG, "failed to start sharpen");
    }

    if (isp_video->gamma.enable) {
        ESP_GOTO_ON_ERROR(isp_start_gamma(isp_video), fail_5, TAG, "failed to start GAMMA");
    }

    if (isp_video->demosaic_enable) {
        ESP_GOTO_ON_ERROR(isp_start_demosaic(isp_video), fail_6, TAG, "failed to start demosaic");
    }

    ESP_GOTO_ON_ERROR(isp_start_color(isp_video), fail_7, TAG, "failed to start color");

    if (isp_video->af_config.enable) {
        ESP_GOTO_ON_ERROR(isp_start_af(isp_video), fail_8, TAG, "failed to start AF");
    }

#if ESP_VIDEO_ISP_DEVICE_LSC
    if (isp_video->lsc_enable) {
        ESP_GOTO_ON_ERROR(isp_start_lsc(isp_video), fail_8, TAG, "failed to start LSC");
    }
#endif

#if ESP_VIDEO_ISP_DEVICE_WBG
    ESP_GOTO_ON_ERROR(isp_start_wbg(isp_video), fail_8, TAG, "failed to start wbg");
#endif

#if ESP_VIDEO_ISP_DEVICE_BLC
    if (isp_video->blc_config.enable) {
        ESP_GOTO_ON_ERROR(isp_start_blc(isp_video), fail_8, TAG, "failed to start BLC");
    }
#endif

#if ESP_VIDEO_ISP_DEVICE_DPC
    if (isp_video->dpc_dyn_config.enable || isp_video->dpc_static_config.enable) {
        ESP_GOTO_ON_ERROR(isp_start_dpc(isp_video), fail_8, TAG, "failed to start DPC");
    }
#endif

    return ESP_OK;

fail_8:
#if ESP_VIDEO_ISP_DEVICE_DPC
    isp_stop_dpc(isp_video);
#endif
#if ESP_VIDEO_ISP_DEVICE_BLC
    isp_stop_blc(isp_video);
#endif
#if ESP_VIDEO_ISP_DEVICE_WBG
    isp_stop_wbg(isp_video);
#endif
#if ESP_VIDEO_ISP_DEVICE_LSC
    isp_stop_lsc(isp_video);
#endif
    isp_stop_af(isp_video);
    isp_stop_color(isp_video);
fail_7:
    isp_stop_demosaic(isp_video);
fail_6:
    isp_stop_gamma(isp_video);
fail_5:
    isp_stop_sharpen(isp_video);
fail_4:
    isp_stop_hist(isp_video);
fail_3:
    isp_stop_ae(isp_video);
fail_2:
    isp_stop_awb(isp_video);
fail_1:
    isp_stop_bf(isp_video);
fail_0:
    isp_stop_ccm(isp_video);
    return ret;
}

static esp_err_t isp_stop_pipeline(struct isp_video *isp_video)
{
#if ESP_VIDEO_ISP_DEVICE_LSC
    ESP_RETURN_ON_ERROR(isp_stop_lsc(isp_video), TAG, "failed to stop LSC");
#endif

#if ESP_VIDEO_ISP_DEVICE_WBG
    ESP_RETURN_ON_ERROR(isp_stop_wbg(isp_video), TAG, "failed to stop wbg");
#endif

#if ESP_VIDEO_ISP_DEVICE_BLC
    ESP_RETURN_ON_ERROR(isp_stop_blc(isp_video), TAG, "failed to stop BLC");
#endif

#if ESP_VIDEO_ISP_DEVICE_DPC
    ESP_RETURN_ON_ERROR(isp_stop_dpc(isp_video), TAG, "failed to stop DPC");
#endif

    ESP_RETURN_ON_ERROR(isp_stop_af(isp_video), TAG, "failed to stop AF");

    ESP_RETURN_ON_ERROR(isp_stop_color(isp_video), TAG, "failed to stop color");

    ESP_RETURN_ON_ERROR(isp_stop_demosaic(isp_video), TAG, "failed to stop demosaic");

    ESP_RETURN_ON_ERROR(isp_stop_gamma(isp_video), TAG, "failed to stop GAMMA");

    ESP_RETURN_ON_ERROR(isp_stop_sharpen(isp_video), TAG, "failed to stop sharpen");

    ESP_RETURN_ON_ERROR(isp_stop_hist(isp_video), TAG, "failed to stop histogram");

    ESP_RETURN_ON_ERROR(isp_stop_ae(isp_video), TAG, "failed to stop AE");

    ESP_RETURN_ON_ERROR(isp_stop_awb(isp_video), TAG, "failed to stop AWB");

    ESP_RETURN_ON_ERROR(isp_stop_bf(isp_video), TAG, "failed to stop BF");
    ESP_RETURN_ON_ERROR(isp_stop_ccm(isp_video), TAG, "failed to stop CCM");

    return ESP_OK;
}

static esp_err_t isp_video_init(struct esp_video *video)
{
    uint32_t buf_size = sizeof(esp_video_isp_stats_t);

    META_VIDEO_SET_BUF_INFO(video, buf_size, ISP_DMA_ALIGN_BYTES, ISP_MEM_CAPS);

    return ESP_OK;
}

static esp_err_t isp_video_deinit(struct esp_video *video)
{
    return ESP_OK;
}

static esp_err_t isp_video_start(struct esp_video *video, uint32_t type)
{
    esp_err_t ret = ESP_OK;
    struct isp_video *isp_video = VIDEO_PRIV_DATA(struct isp_video *, video);

    ISP_LOCK(isp_video);

    if (type == V4L2_BUF_TYPE_META_CAPTURE) {
        portENTER_CRITICAL(&isp_video->spinlock);
        isp_video->stats_buffer = NULL;
        isp_video->capture_meta = true;
        portEXIT_CRITICAL(&isp_video->spinlock);
    }

    ISP_UNLOCK(isp_video);
    return ret;
}

static esp_err_t isp_video_stop(struct esp_video *video, uint32_t type)
{
    esp_err_t ret = ESP_OK;
    struct isp_video *isp_video = VIDEO_PRIV_DATA(struct isp_video *, video);

    ISP_LOCK(isp_video);

    if (type == V4L2_BUF_TYPE_META_CAPTURE) {
        isp_video->capture_meta = false;
    }

    ISP_UNLOCK(isp_video);
    return ret;
}

static esp_err_t isp_video_enum_format(struct esp_video *video, uint32_t type, uint32_t index, uint32_t *pixel_format)
{
    esp_err_t ret = ESP_ERR_NOT_SUPPORTED;

    if (type == V4L2_BUF_TYPE_META_CAPTURE) {
        switch (index) {
        case 0:
            *pixel_format = V4L2_META_FMT_ESP_ISP_STATS;
            ret = ESP_OK;
            break;
        default:
            break;
        }
    }

    return ret;
}

static esp_err_t isp_video_set_format(struct esp_video *video, const struct v4l2_format *format)
{
    const struct v4l2_pix_format *pix = &format->fmt.pix;

    if (pix->width != META_VIDEO_GET_FORMAT_WIDTH(video) ||
            pix->height != META_VIDEO_GET_FORMAT_HEIGHT(video) ||
            pix->pixelformat != META_VIDEO_GET_FORMAT_PIXEL_FORMAT(video)) {
        ESP_LOGE(TAG, "width or height or format is not supported");
        return ESP_ERR_INVALID_ARG;
    }

    return ESP_OK;
}

static esp_err_t isp_video_notify(struct esp_video *video, enum esp_video_event event, void *arg)
{
    return ESP_OK;
}

static esp_err_t isp_video_set_ext_ctrl(struct esp_video *video, const struct v4l2_ext_controls *ctrls)
{
    esp_err_t ret = ESP_OK;
    struct isp_video *isp_video = VIDEO_PRIV_DATA(struct isp_video *, video);

    ISP_LOCK(isp_video);

    for (int i = 0; i < ctrls->count; i++) {
        struct v4l2_ext_control *ctrl = &ctrls->controls[i];

        switch (ctrl->id) {
        case V4L2_CID_USER_ESP_ISP_BF: {
            const esp_video_isp_bf_t *bf = (const esp_video_isp_bf_t *)ctrl->p_u8;

            isp_video->bf_enable = bf->enable;
            if (bf->enable) {
                isp_video->denoising_level = bf->level;
                for (int i = 0; i < ISP_BF_TEMPLATE_X_NUMS; i++) {
                    for (int j = 0; j < ISP_BF_TEMPLATE_Y_NUMS; j++) {
                        isp_video->bf_matrix[i][j] = bf->matrix[i][j];
                    }
                }

                if (ISP_STARTED(isp_video)) {
                    ESP_GOTO_ON_ERROR(isp_stop_bf(isp_video), exit, TAG, "failed to stop BF");
                    ESP_GOTO_ON_ERROR(isp_start_bf(isp_video), exit, TAG, "failed to start BF");
                }
            } else {
                if (ISP_STARTED(isp_video)) {
                    ESP_GOTO_ON_ERROR(isp_stop_bf(isp_video), exit, TAG, "failed to stop BF");
                }
            }
            break;
        }
        case V4L2_CID_USER_ESP_ISP_CCM: {
            const esp_video_isp_ccm_t *ccm = (const esp_video_isp_ccm_t *)ctrl->p_u8;

            isp_video->ccm_enable = ccm->enable;
            if (ccm->enable) {
                for (int i = 0; i < ISP_CCM_DIMENSION; i++) {
                    for (int j = 0; j < ISP_CCM_DIMENSION; j++) {
                        isp_video->ccm_matrix[i][j] = ccm->matrix[i][j];
                    }
                }

                if (ISP_STARTED(isp_video)) {
                    ESP_GOTO_ON_ERROR(isp_reconfigure_ccm(isp_video), exit, TAG, "failed to reconfigure CCM");
                }
            } else {
                if (ISP_STARTED(isp_video)) {
                    ESP_GOTO_ON_ERROR(isp_stop_ccm(isp_video), exit, TAG, "failed to stop CCM");
                }
            }
            break;
        }
        case V4L2_CID_RED_BALANCE:
#if ESP_VIDEO_ISP_DEVICE_WBG
            isp_video->red_balance_gain = (float)ctrl->value / V4L2_CID_RED_BALANCE_DEN;
            if (ctrl->value > 0) {
                if (ISP_STARTED(isp_video)) {
                    ESP_GOTO_ON_ERROR(isp_reconfigure_wbg(isp_video), exit, TAG, "failed to reconfigure WBG");
                }
            } else {
                if (ISP_STARTED(isp_video)) {
                    isp_video->red_balance_gain = 1.0f;
                    ESP_GOTO_ON_ERROR(isp_reconfigure_wbg(isp_video), exit, TAG, "failed to reconfigure WBG");
                }
            }
#else
            if (ctrl->value > 0) {
                isp_video->red_balance_gain = (float)ctrl->value / V4L2_CID_RED_BALANCE_DEN;
                isp_video->red_balance_enable = true;
            } else {
                isp_video->red_balance_enable = false;
            }

            if (ISP_STARTED(isp_video)) {
                ESP_GOTO_ON_ERROR(isp_reconfigure_ccm(isp_video), exit, TAG, "failed to reconfigure CCM");
            }
#endif
            break;
        case V4L2_CID_BLUE_BALANCE:
#if ESP_VIDEO_ISP_DEVICE_WBG
            isp_video->blue_balance_gain = (float)ctrl->value / V4L2_CID_BLUE_BALANCE_DEN;
            if (ctrl->value > 0) {
                if (ISP_STARTED(isp_video)) {
                    ESP_GOTO_ON_ERROR(isp_reconfigure_wbg(isp_video), exit, TAG, "failed to reconfigure WBG");
                }
            } else {
                if (ISP_STARTED(isp_video)) {
                    isp_video->blue_balance_gain = 1.0f;
                    ESP_GOTO_ON_ERROR(isp_reconfigure_wbg(isp_video), exit, TAG, "failed to reconfigure WBG");
                }
            }
#else
            if (ctrl->value > 0) {
                isp_video->blue_balance_gain = (float )ctrl->value / V4L2_CID_BLUE_BALANCE_DEN;
                isp_video->blue_balance_enable = true;
            } else {
                isp_video->blue_balance_enable = false;
            }

            if (ISP_STARTED(isp_video)) {
                ESP_GOTO_ON_ERROR(isp_reconfigure_ccm(isp_video), exit, TAG, "failed to reconfigure CCM");
            }
#endif
            break;
        case V4L2_CID_USER_ESP_ISP_SHARPEN: {
            const esp_video_isp_sharpen_t *sharpen = (const esp_video_isp_sharpen_t *)ctrl->p_u8;

            isp_video->sharpen_enable = sharpen->enable;
            if (sharpen->enable) {
                isp_video->h_thresh = sharpen->h_thresh;
                isp_video->l_thresh = sharpen->l_thresh;
                isp_video->h_coeff = sharpen->h_coeff;
                isp_video->m_coeff = sharpen->m_coeff;
                for (int i = 0; i < ISP_SHARPEN_TEMPLATE_X_NUMS; i++) {
                    for (int j = 0; j < ISP_SHARPEN_TEMPLATE_Y_NUMS; j++) {
                        isp_video->sharpen_matrix[i][j] = sharpen->matrix[i][j];
                    }
                }

                if (ISP_STARTED(isp_video)) {
                    ESP_GOTO_ON_ERROR(isp_reconfigure_sharpen(isp_video), exit, TAG, "failed to reconfigure sharpen");
                }
            } else {
                if (ISP_STARTED(isp_video)) {
                    ESP_GOTO_ON_ERROR(isp_stop_sharpen(isp_video), exit, TAG, "failed to stop sharpen");
                }
            }
            break;
        }
        case V4L2_CID_USER_ESP_ISP_GAMMA: {
            const esp_video_isp_gamma_t *gamma = (const esp_video_isp_gamma_t *)ctrl->p_u8;

            memcpy(&isp_video->gamma.red_points, gamma->points, sizeof(esp_video_isp_gamma_point_t) * ISP_GAMMA_CURVE_POINTS_NUM);
            memcpy(&isp_video->gamma.green_points, gamma->points, sizeof(esp_video_isp_gamma_point_t) * ISP_GAMMA_CURVE_POINTS_NUM);
            memcpy(&isp_video->gamma.blue_points, gamma->points, sizeof(esp_video_isp_gamma_point_t) * ISP_GAMMA_CURVE_POINTS_NUM);
            isp_video->gamma.flags = ESP_VIDEO_ISP_GAMMA_EXT_FLAG_RED | ESP_VIDEO_ISP_GAMMA_EXT_FLAG_GREEN | ESP_VIDEO_ISP_GAMMA_EXT_FLAG_BLUE;
            isp_video->gamma.enable = gamma->enable;
            if (isp_video->gamma.enable) {
                if (ISP_STARTED(isp_video)) {
                    ESP_GOTO_ON_ERROR(isp_reconfigure_gamma(isp_video), exit, TAG, "failed to reconfigure GAMMA");
                }
            } else {
                if (ISP_STARTED(isp_video)) {
                    ESP_GOTO_ON_ERROR(isp_stop_gamma(isp_video), exit, TAG, "failed to stop GAMMA");
                }
            }
            break;
        }
        case V4L2_CID_USER_ESP_ISP_GAMMA_EXT: {
            const esp_video_isp_gamma_ext_t *gamma_ext = (const esp_video_isp_gamma_ext_t *)ctrl->p_u8;

            if (gamma_ext->flags & ESP_VIDEO_ISP_GAMMA_EXT_FLAG_RED) {
                memcpy(&isp_video->gamma.red_points, gamma_ext->red_points, sizeof(esp_video_isp_gamma_point_t) * ISP_GAMMA_CURVE_POINTS_NUM);
                isp_video->gamma.flags |= ESP_VIDEO_ISP_GAMMA_EXT_FLAG_RED;
            }
            if (gamma_ext->flags & ESP_VIDEO_ISP_GAMMA_EXT_FLAG_GREEN) {
                memcpy(&isp_video->gamma.green_points, gamma_ext->green_points, sizeof(esp_video_isp_gamma_point_t) * ISP_GAMMA_CURVE_POINTS_NUM);
                isp_video->gamma.flags |= ESP_VIDEO_ISP_GAMMA_EXT_FLAG_GREEN;
            }
            if (gamma_ext->flags & ESP_VIDEO_ISP_GAMMA_EXT_FLAG_BLUE) {
                memcpy(&isp_video->gamma.blue_points, gamma_ext->blue_points, sizeof(esp_video_isp_gamma_point_t) * ISP_GAMMA_CURVE_POINTS_NUM);
                isp_video->gamma.flags |= ESP_VIDEO_ISP_GAMMA_EXT_FLAG_BLUE;
            }
            isp_video->gamma.enable = gamma_ext->enable;
            if (gamma_ext->enable) {
                if (ISP_STARTED(isp_video)) {
                    ESP_GOTO_ON_ERROR(isp_reconfigure_gamma(isp_video), exit, TAG, "failed to reconfigure GAMMA");
                }
            } else {
                if (ISP_STARTED(isp_video)) {
                    ESP_GOTO_ON_ERROR(isp_stop_gamma(isp_video), exit, TAG, "failed to stop GAMMA");
                }
            }
            break;
        }
        case V4L2_CID_USER_ESP_ISP_DEMOSAIC: {
            const esp_video_isp_demosaic_t *demosaic = (const esp_video_isp_demosaic_t *)ctrl->p_u8;

            isp_video->demosaic_enable = demosaic->enable;
            if (demosaic->enable) {
                isp_video->gradient_ratio = demosaic->gradient_ratio;

                if (ISP_STARTED(isp_video)) {
                    ESP_GOTO_ON_ERROR(isp_reconfigure_demosaic(isp_video), exit, TAG, "failed to reconfigure demosaic");
                }
            } else {
                if (ISP_STARTED(isp_video)) {
                    ESP_GOTO_ON_ERROR(isp_stop_demosaic(isp_video), exit, TAG, "failed to stop demosaic");
                }
            }
            break;
        }
        case V4L2_CID_USER_ESP_ISP_WB: {
            esp_video_isp_wb_t *wb = (esp_video_isp_wb_t *)ctrl->p_u8;

            isp_video->red_balance_enable = wb->enable;
            isp_video->blue_balance_enable = wb->enable;
            if (wb->enable) {
                isp_video->red_balance_gain = wb->red_gain;
                isp_video->blue_balance_gain = wb->blue_gain;

                if (ISP_STARTED(isp_video)) {
#if ESP_VIDEO_ISP_DEVICE_WBG
                    ESP_GOTO_ON_ERROR(isp_reconfigure_wbg(isp_video), exit, TAG, "failed to reconfigure WBG");
#else
                    ESP_GOTO_ON_ERROR(isp_reconfigure_white_balance(isp_video), exit, TAG, "failed to reconfigure white balance");
#endif
                }
            } else {
                if (ISP_STARTED(isp_video)) {
                    isp_video->red_balance_gain = 1.0f;
                    isp_video->blue_balance_gain = 1.0f;
#if ESP_VIDEO_ISP_DEVICE_WBG
                    ESP_GOTO_ON_ERROR(isp_stop_wbg(isp_video), exit, TAG, "failed to stop WBG");
#else
                    ESP_GOTO_ON_ERROR(isp_reconfigure_white_balance(isp_video), exit, TAG, "failed to reconfigure white balance");
#endif
                }
            }
            break;
        }
        case V4L2_CID_BRIGHTNESS: {
            isp_video->color_config.color_brightness = ctrl->value;
            if (ISP_STARTED(isp_video)) {
                ESP_GOTO_ON_ERROR(isp_reconfigure_color(isp_video), exit, TAG, "failed to reconfigure color");
            }
            break;
        }
        case V4L2_CID_CONTRAST: {
            isp_video->color_config.color_contrast.val = ctrl->value;
            if (ISP_STARTED(isp_video)) {
                ESP_GOTO_ON_ERROR(isp_reconfigure_color(isp_video), exit, TAG, "failed to reconfigure color");
            }
            break;
        }
        case V4L2_CID_SATURATION: {
            isp_video->color_config.color_saturation.val = ctrl->value;
            if (ISP_STARTED(isp_video)) {
                ESP_GOTO_ON_ERROR(isp_reconfigure_color(isp_video), exit, TAG, "failed to reconfigure color");
            }
            break;
        }
        case V4L2_CID_HUE: {
            isp_video->color_config.color_hue = ctrl->value;
            if (ISP_STARTED(isp_video)) {
                ESP_GOTO_ON_ERROR(isp_reconfigure_color(isp_video), exit, TAG, "failed to reconfigure color");
            }
            break;
        }
        case V4L2_CID_USER_ESP_ISP_AWB: {
            const esp_video_isp_awb_t *awb = (const esp_video_isp_awb_t *)ctrl->p_u8;

            if (awb->rg_min > awb->rg_max || awb->bg_min > awb->bg_max) {
                ESP_LOGE(TAG, "Invalid ratio range");
                break;
            }
            if (awb->green_min > awb->green_max) {
                ESP_LOGE(TAG, "Invalid green value range");
                break;
            }

            if (awb->windows->btm_right.x == 0 && awb->windows->btm_right.y == 0) {
                ESP_LOGD(TAG, "Window is not set, use default window");

                isp_window_t win_tmp = isp_video->awb.windows[0];
                isp_video->awb = *awb;
                isp_video->awb.windows[0] = win_tmp;
            } else {
                isp_video->awb = *awb;
            }

            if (awb->enable) {
                if (ISP_STARTED(isp_video)) {
                    ESP_GOTO_ON_ERROR(isp_reconfigure_awb(isp_video), exit, TAG, "failed to reconfigure AWB");
                }
            } else {
                if (ISP_STARTED(isp_video)) {
                    ESP_GOTO_ON_ERROR(isp_stop_awb(isp_video), exit, TAG, "failed to reconfigure AWB");
                }
            }
            break;
        }
#if ESP_VIDEO_ISP_DEVICE_LSC
        case V4L2_CID_USER_ESP_ISP_LSC: {
            const esp_video_isp_lsc_t *lsc = (const esp_video_isp_lsc_t *)ctrl->p_u8;

            isp_video->lsc_enable = lsc->enable;
            if (lsc->enable) {
                isp_video->lsc_gain_size = lsc->lsc_gain_size;
                isp_video->lsc_gain_array.gain_r = (isp_lsc_gain_t *)lsc->gain_r;
                isp_video->lsc_gain_array.gain_gr = (isp_lsc_gain_t *)lsc->gain_gr;
                isp_video->lsc_gain_array.gain_gb = (isp_lsc_gain_t *)lsc->gain_gb;
                isp_video->lsc_gain_array.gain_b = (isp_lsc_gain_t *)lsc->gain_b;

                if (ISP_STARTED(isp_video)) {
                    ESP_GOTO_ON_ERROR(isp_reconfigure_lsc(isp_video), exit, TAG, "failed to reconfigure LSC");
                }
            } else {
                if (ISP_STARTED(isp_video)) {
                    ESP_GOTO_ON_ERROR(isp_stop_lsc(isp_video), exit, TAG, "failed to stop LSC");
                }
            }

            break;
        }
#endif
#if ESP_VIDEO_ISP_DEVICE_BLC
        case V4L2_CID_USER_ESP_ISP_BLC: {
            esp_video_isp_blc_t *blc = (esp_video_isp_blc_t *)ctrl->p_u8;

            isp_video->blc_config = *blc;
            if (blc->enable) {
                if (ISP_STARTED(isp_video)) {
                    ESP_GOTO_ON_ERROR(isp_reconfigure_blc(isp_video), exit, TAG, "failed to reconfigure BLC");
                }
            } else {
                if (ISP_STARTED(isp_video)) {
                    ESP_GOTO_ON_ERROR(isp_stop_blc(isp_video), exit, TAG, "failed to stop BLC");
                }
            }
            break;
        }
#endif
#if ESP_VIDEO_ISP_DEVICE_DPC
        case V4L2_CID_USER_ESP_ISP_DPC_DYNAMIC: {
            ESP_GOTO_ON_FALSE(ctrl->p_u8 != NULL && ctrl->size >= sizeof(esp_video_isp_dpc_dynamic_t),
                              ESP_ERR_INVALID_ARG, exit, TAG, "invalid dynamic DPC control buffer");
            const esp_video_isp_dpc_dynamic_t *dpc = (const esp_video_isp_dpc_dynamic_t *)ctrl->p_u8;

            isp_video->dpc_dyn_config = *dpc;
            if (ISP_STARTED(isp_video)) {
                if (isp_video->dpc_dyn_config.enable || isp_video->dpc_static_config.enable) {
                    ESP_GOTO_ON_ERROR(isp_reconfigure_dpc(isp_video), exit, TAG, "failed to reconfigure DPC");
                } else {
                    ESP_GOTO_ON_ERROR(isp_stop_dpc(isp_video), exit, TAG, "failed to stop DPC");
                }
            }
            break;
        }
        case V4L2_CID_USER_ESP_ISP_DPC_STATIC: {
            ESP_GOTO_ON_FALSE(ctrl->p_u8 != NULL && ctrl->size >= sizeof(esp_video_isp_dpc_static_t),
                              ESP_ERR_INVALID_ARG, exit, TAG, "invalid static DPC control buffer");
            const esp_video_isp_dpc_static_t *dpc_static = (const esp_video_isp_dpc_static_t *)ctrl->p_u8;
            esp_video_isp_dpc_static_t prev_static = isp_video->dpc_static_config;
            esp_isp_dpc_pixel_coord_t *stored_coords = (esp_isp_dpc_pixel_coord_t *)prev_static.static_cfg.dead_pixel_coords;

            /* 1. Validate and apply candidate parameters */
            if (dpc_static->enable) {
                ESP_GOTO_ON_ERROR(isp_check_dpc_static_config(isp_video, dpc_static), exit, TAG, "invalid static DPC config");
                isp_video->dpc_static_config.static_cfg = dpc_static->static_cfg;
            }
            isp_video->dpc_static_config.enable = dpc_static->enable;

            /* 2. Reconfigure hardware if ISP is started; restore cached config on failure */
            if (ISP_STARTED(isp_video)) {
                if (isp_video->dpc_dyn_config.enable || isp_video->dpc_static_config.enable) {
                    ret = isp_reconfigure_dpc(isp_video);
                } else {
                    ret = isp_stop_dpc(isp_video);
                }

                if (ret != ESP_OK) {
                    ESP_LOGE(TAG, "failed to apply static DPC: 0x%x", ret);
                    isp_video->dpc_static_config = prev_static;
                    if (isp_video->dpc_dyn_config.enable || isp_video->dpc_static_config.enable) {
                        isp_reconfigure_dpc(isp_video);
                    } else {
                        isp_stop_dpc(isp_video);
                    }
                    goto exit;
                }
            }

            /* 3. Commit coordinates into pre-allocated buffer */
            if (dpc_static->enable) {
                if (dpc_static->static_cfg.dead_pixel_count > 0) {
                    memcpy(stored_coords, dpc_static->static_cfg.dead_pixel_coords,
                           dpc_static->static_cfg.dead_pixel_count * sizeof(esp_isp_dpc_pixel_coord_t));
                }
                isp_video->dpc_static_config.static_cfg.dead_pixel_coords = stored_coords;
            }
            break;
        }
#endif
        case V4L2_CID_USER_ESP_ISP_AF: {
            esp_video_isp_af_t *af = (esp_video_isp_af_t *)ctrl->p_u8;

            isp_video->af_config = *af;
            if (af->enable) {
                if (ISP_STARTED(isp_video)) {
                    ESP_GOTO_ON_ERROR(isp_reconfigure_af(isp_video), exit, TAG, "failed to reconfigure AF");
                }
            } else {
                if (ISP_STARTED(isp_video)) {
                    ESP_GOTO_ON_ERROR(isp_stop_af(isp_video), exit, TAG, "failed to stop AF");
                }
            }
            break;
        }
        case V4L2_CID_USER_ESP_ISP_RAW_BYPASS: {
            isp_video->isp_raw_bypass = ctrl->value != 0 ? true : false;
            break;
        }
        case V4L2_CID_USER_ESP_ISP_AE: {
            esp_video_isp_ae_t *ae = (esp_video_isp_ae_t *)ctrl->p_u8;

            isp_video->ae_config = *ae;
            if (ae->enable) {
                if (ISP_STARTED(isp_video)) {
                    ESP_GOTO_ON_ERROR(isp_reconfigure_ae(isp_video), exit, TAG, "failed to reconfigure AE");
                }
            } else {
                if (ISP_STARTED(isp_video)) {
                    ESP_GOTO_ON_ERROR(isp_stop_ae(isp_video), exit, TAG, "failed to stop AE");
                }
            }
            break;
        }
        case V4L2_CID_USER_ESP_ISP_HIST: {
            esp_video_isp_hist_t *hist = (esp_video_isp_hist_t *)ctrl->p_u8;

            isp_video->hist_config = *hist;
            if (hist->enable) {
                if (ISP_STARTED(isp_video)) {
                    ESP_GOTO_ON_ERROR(isp_reconfigure_hist(isp_video), exit, TAG, "failed to reconfigure HIST");
                }
            } else {
                if (ISP_STARTED(isp_video)) {
                    ESP_GOTO_ON_ERROR(isp_stop_hist(isp_video), exit, TAG, "failed to stop HIST");
                }
            }
            break;
        }
        default:
            ret = ESP_ERR_NOT_SUPPORTED;
            break;
        }

        if (ret != ESP_OK) {
            break;
        }
    }

exit:
    ISP_UNLOCK(isp_video);
    return ret;
}

static esp_err_t isp_video_get_ext_ctrl(struct esp_video *video, struct v4l2_ext_controls *ctrls)
{
    esp_err_t ret = ESP_OK;
    struct isp_video *isp_video = VIDEO_PRIV_DATA(struct isp_video *, video);

    ISP_LOCK(isp_video);

    for (int i = 0; i < ctrls->count; i++) {
        struct v4l2_ext_control *ctrl = &ctrls->controls[i];

        switch (ctrl->id) {
        case V4L2_CID_USER_ESP_ISP_BF: {
            esp_video_isp_bf_t *bf = (esp_video_isp_bf_t *)ctrl->p_u8;

            bf->enable = isp_video->bf_enable;
            bf->level = isp_video->denoising_level;
            for (int i = 0; i < ISP_BF_TEMPLATE_X_NUMS; i++) {
                for (int j = 0; j < ISP_BF_TEMPLATE_Y_NUMS; j++) {
                    bf->matrix[i][j] = isp_video->bf_matrix[i][j];
                }
            }
            break;
        }
        case V4L2_CID_USER_ESP_ISP_CCM: {
            esp_video_isp_ccm_t *ccm = (esp_video_isp_ccm_t *)ctrl->p_u8;

            ccm->enable = isp_video->ccm_enable;
            for (int i = 0; i < ISP_CCM_DIMENSION; i++) {
                for (int j = 0; j < ISP_CCM_DIMENSION; j++) {
                    ccm->matrix[i][j] = isp_video->ccm_matrix[i][j];
                }
            }
            break;
        }
        case V4L2_CID_RED_BALANCE:
            ctrl->value = isp_video->red_balance_gain * V4L2_CID_RED_BALANCE_DEN;
            break;
        case V4L2_CID_BLUE_BALANCE:
            ctrl->value = isp_video->blue_balance_gain * V4L2_CID_BLUE_BALANCE_DEN;
            break;
        case V4L2_CID_USER_ESP_ISP_SHARPEN: {
            esp_video_isp_sharpen_t *sharpen = (esp_video_isp_sharpen_t *)ctrl->p_u8;

            sharpen->enable = isp_video->sharpen_enable;
            sharpen->h_thresh = isp_video->h_thresh;
            sharpen->l_thresh = isp_video->l_thresh;
            sharpen->h_coeff = isp_video->h_coeff;
            sharpen->m_coeff = isp_video->m_coeff;
            for (int i = 0; i < ISP_SHARPEN_TEMPLATE_X_NUMS; i++) {
                for (int j = 0; j < ISP_SHARPEN_TEMPLATE_Y_NUMS; j++) {
                    sharpen->matrix[i][j] = isp_video->sharpen_matrix[i][j];
                }
            }
            break;
        }
        case V4L2_CID_USER_ESP_ISP_GAMMA: {
            esp_video_isp_gamma_t *gamma = (esp_video_isp_gamma_t *)ctrl->p_u8;

            memcpy(gamma->points, isp_video->gamma.red_points, sizeof(esp_video_isp_gamma_point_t) * ISP_GAMMA_CURVE_POINTS_NUM);
            gamma->enable = isp_video->gamma.enable;
            ESP_LOGW(TAG, "Get red channel GAMMA configuration, it is suggested to use V4L2_CID_USER_ESP_ISP_GAMMA_EXT to get the GAMMA extension configuration");
            break;
        }
        case V4L2_CID_USER_ESP_ISP_GAMMA_EXT: {
            esp_video_isp_gamma_ext_t *gamma_ext = (esp_video_isp_gamma_ext_t *)ctrl->p_u8;

            memcpy(gamma_ext, &isp_video->gamma, sizeof(esp_video_isp_gamma_ext_t));
            break;
        }
        case V4L2_CID_USER_ESP_ISP_DEMOSAIC: {
            esp_video_isp_demosaic_t *demosaic = (esp_video_isp_demosaic_t *)ctrl->p_u8;

            demosaic->enable = isp_video->demosaic_enable;
            demosaic->gradient_ratio = isp_video->gradient_ratio;
            break;
        }
        case V4L2_CID_USER_ESP_ISP_WB: {
            esp_video_isp_wb_t *wb = (esp_video_isp_wb_t *)ctrl->p_u8;

            wb->enable = isp_video->red_balance_enable | isp_video->blue_balance_enable;
            wb->red_gain = isp_video->red_balance_enable ? isp_video->red_balance_gain : 1.0;
            wb->blue_gain = isp_video->blue_balance_enable ? isp_video->blue_balance_gain : 1.0;
            break;
        }
        case V4L2_CID_BRIGHTNESS: {
            ctrl->value = isp_video->color_config.color_brightness;
            break;
        }
        case V4L2_CID_CONTRAST: {
            ctrl->value = isp_video->color_config.color_contrast.val;
            break;
        }
        case V4L2_CID_SATURATION: {
            ctrl->value = isp_video->color_config.color_saturation.val;
            break;
        }
        case V4L2_CID_HUE: {
            ctrl->value = isp_video->color_config.color_hue;
            break;
        }
        case V4L2_CID_USER_ESP_ISP_AWB: {
            memcpy(ctrl->p_u8, &isp_video->awb, sizeof(esp_video_isp_awb_t));
            break;
        }
#if ESP_VIDEO_ISP_DEVICE_LSC
        case V4L2_CID_USER_ESP_ISP_LSC: {
            esp_video_isp_lsc_t *lsc = (esp_video_isp_lsc_t *)ctrl->p_u8;

            lsc->enable = isp_video->lsc_enable;
            lsc->lsc_gain_size = isp_video->lsc_gain_size;
            lsc->gain_r = isp_video->lsc_gain_array.gain_r;
            lsc->gain_gr = isp_video->lsc_gain_array.gain_gr;
            lsc->gain_gb = isp_video->lsc_gain_array.gain_gb;
            lsc->gain_b = isp_video->lsc_gain_array.gain_b;
            break;
        }
#endif
#if ESP_VIDEO_ISP_DEVICE_BLC
        case V4L2_CID_USER_ESP_ISP_BLC: {
            esp_video_isp_blc_t *blc = (esp_video_isp_blc_t *)ctrl->p_u8;

            *blc = isp_video->blc_config;
            break;
        }
#endif
#if ESP_VIDEO_ISP_DEVICE_DPC
        case V4L2_CID_USER_ESP_ISP_DPC_DYNAMIC: {
            esp_video_isp_dpc_dynamic_t *dpc = (esp_video_isp_dpc_dynamic_t *)ctrl->p_u8;

            *dpc = isp_video->dpc_dyn_config;
            break;
        }
        case V4L2_CID_USER_ESP_ISP_DPC_STATIC: {
            if (ctrl->p_u8 == NULL || ctrl->size < sizeof(esp_video_isp_dpc_static_t)) {
                ESP_LOGE(TAG, "invalid static DPC control buffer");
                ret = ESP_ERR_INVALID_ARG;
                break;
            }
            esp_video_isp_dpc_static_t *dpc_static = (esp_video_isp_dpc_static_t *)ctrl->p_u8;

            *dpc_static = isp_video->dpc_static_config;
            break;
        }
#endif
        case V4L2_CID_USER_ESP_ISP_AF: {
            esp_video_isp_af_t *af = (esp_video_isp_af_t *)ctrl->p_u8;

            *af = isp_video->af_config;
            break;
        }
        case V4L2_CID_USER_ESP_ISP_RAW_BYPASS: {
            ctrl->value = isp_video->isp_raw_bypass ? 1 : 0;
            break;
        }
        case V4L2_CID_USER_ESP_ISP_AE: {
            esp_video_isp_ae_t *ae = (esp_video_isp_ae_t *)ctrl->p_u8;

            *ae = isp_video->ae_config;
            break;
        }
        case V4L2_CID_USER_ESP_ISP_HIST: {
            esp_video_isp_hist_t *hist = (esp_video_isp_hist_t *)ctrl->p_u8;

            *hist = isp_video->hist_config;
            break;
        }
        default:
            ret = ESP_ERR_NOT_SUPPORTED;
            break;
        }

        if (ret != ESP_OK) {
            break;
        }
    }

    ISP_UNLOCK(isp_video);
    return ret;
}

static esp_err_t isp_video_query_ext_ctrl(struct esp_video *video, struct v4l2_query_ext_ctrl *qctrl)
{
    return esp_video_device_common_query_ext_ctrl(s_isp_qctrl, s_isp_qctrl_nums, qctrl);
}

static esp_err_t isp_video_set_selection(struct esp_video *video, struct v4l2_selection *selection)
{
    struct isp_video *isp_video = VIDEO_PRIV_DATA(struct isp_video *, video);

    if (isp_video->isp_proc) {
        ESP_LOGE(TAG, "MIPI-CSI or ISP-DVP should be stream off");
        return ESP_ERR_INVALID_STATE;
    }

    isp_video->rect_set = true;

    return ESP_OK;
}

static void isp_init_stats_windows(struct isp_video *isp_video, uint32_t left, uint32_t top, uint32_t right, uint32_t bottom)
{
    isp_window_t window = {
        .top_left = {
            .x = left,
            .y = top,
        },
        .btm_right = {
            .x = right,
            .y = bottom,
        },
    };

#if ESP_VIDEO_ISP_DEVICE_AWB_SUBWIN
    window.top_left.x = (window.top_left.x + ISP_AWB_WINDOW_X_NUM - 1) / ISP_AWB_WINDOW_X_NUM * ISP_AWB_WINDOW_X_NUM;
    window.top_left.y = (window.top_left.y + ISP_AWB_WINDOW_Y_NUM - 1) / ISP_AWB_WINDOW_Y_NUM * ISP_AWB_WINDOW_Y_NUM;

    window.btm_right.x = window.btm_right.x / ISP_AWB_WINDOW_X_NUM * ISP_AWB_WINDOW_X_NUM - 1;
    window.btm_right.y = window.btm_right.y / ISP_AWB_WINDOW_Y_NUM * ISP_AWB_WINDOW_Y_NUM - 1;

    ESP_LOGD(TAG, "window: x=[%" PRIu32 " %" PRIu32 "], y=[%" PRIu32 " %" PRIu32 "]", window.top_left.x, window.btm_right.x, window.top_left.y, window.btm_right.y);
#endif

    for (int i = 0; i < ISP_HIST_WINDOW_NUM; i++) {
        isp_video->hist_config.windows[i] = window;
    }
    for (int i = 0; i < ISP_AWB_WINDOW_NUM; i++) {
        isp_video->awb.windows[i] = window;
    }
    for (int i = 0; i < ISP_AE_WINDOW_NUM; i++) {
        isp_video->ae_config.windows[i] = window;
    }
    for (int i = 0; i < ISP_AF_WINDOW_NUM; i++) {
        isp_video->af_config.windows[i] = window;
    }
}

static void isp_init_params(struct isp_video *isp_video)
{
    /* Keep AE/HIST enabled by default to preserve previous pipeline behavior. */
    isp_video->ae_config.enable = true;
    isp_video->hist_config.enable = true;

    isp_video->red_balance_gain = 1.0;
    isp_video->blue_balance_gain = 1.0;

    isp_video->ccm_matrix[0][0] = 1.0;
    isp_video->ccm_matrix[1][1] = 1.0;
    isp_video->ccm_matrix[2][2] = 1.0;

    isp_video->color_config.color_contrast.val = ISP_CONTRAST_DEFAULT;
    isp_video->color_config.color_saturation.val = ISP_SATURATION_DEFAULT;
    isp_video->color_config.color_hue = ISP_HUE_DEFAULT;
    isp_video->color_config.color_brightness = ISP_BRIGHTNESS_DEFAULT;

    isp_video->isp_raw_bypass = true;
}

static const struct esp_video_ops s_isp_video_ops = {
    .init           = isp_video_init,
    .deinit         = isp_video_deinit,
    .start          = isp_video_start,
    .stop           = isp_video_stop,
    .enum_format    = isp_video_enum_format,
    .set_format     = isp_video_set_format,
    .notify         = isp_video_notify,
    .set_ext_ctrl   = isp_video_set_ext_ctrl,
    .get_ext_ctrl   = isp_video_get_ext_ctrl,
    .query_ext_ctrl = isp_video_query_ext_ctrl,
    .set_selection  = isp_video_set_selection,
};

/**
 * @brief Create ISP video device
 *
 * @param None
 *
 * @return
 *      - ESP_OK on success
 *      - Others if failed
 */
esp_err_t esp_video_create_isp_video_device(void)
{
    struct isp_video *isp_video = &s_isp_video;
    uint32_t device_caps = V4L2_CAP_META_CAPTURE | V4L2_CAP_EXT_PIX_FORMAT | V4L2_CAP_STREAMING;
    uint32_t caps = device_caps | V4L2_CAP_DEVICE_CAPS;

    isp_init_params(isp_video);

    isp_video->mutex = xSemaphoreCreateRecursiveMutex();
    if (!isp_video->mutex) {
        return ESP_ERR_NO_MEM;
    }

#if ESP_VIDEO_ISP_DEVICE_DPC
    /*
     * Pre-allocate dead_pixel_coords buffer during device creation to reduce
     * runtime memory allocations/frees and lower memory fragmentation risk.
     */
    esp_isp_dpc_pixel_coord_t *dpc_coords = NULL;
#if CONFIG_SPIRAM
    dpc_coords = heap_caps_calloc(ESP_ISP_DPC_MAX_DEAD_PIXELS, sizeof(esp_isp_dpc_pixel_coord_t),
                                  MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#endif
    if (!dpc_coords) {
        dpc_coords = heap_caps_calloc(ESP_ISP_DPC_MAX_DEAD_PIXELS, sizeof(esp_isp_dpc_pixel_coord_t), ISP_MEM_CAPS);
    }
    if (!dpc_coords) {
        vSemaphoreDelete(isp_video->mutex);
        return ESP_ERR_NO_MEM;
    }
    isp_video->dpc_static_config.static_cfg.dead_pixel_coords = dpc_coords;
    isp_video->dpc_static_config.static_cfg.dead_pixel_count = 0;
#endif

    isp_video->spinlock = (portMUX_TYPE)portMUX_INITIALIZER_UNLOCKED;

    isp_video->video = esp_video_create(ISP_NAME, ESP_VIDEO_ISP1_DEVICE_ID, &s_isp_video_ops, isp_video, caps, device_caps);
    if (!isp_video->video) {
#if ESP_VIDEO_ISP_DEVICE_DPC
        heap_caps_free((void *)isp_video->dpc_static_config.static_cfg.dead_pixel_coords);
        isp_video->dpc_static_config.static_cfg.dead_pixel_coords = NULL;
#endif
        vSemaphoreDelete(isp_video->mutex);
        return ESP_FAIL;
    }

    return ESP_OK;
}

/**
 * @brief Destroy ISP video device
 *
 * @param None
 *
 * @return
 *      - ESP_OK on success
 *      - Others if failed
 */
esp_err_t esp_video_destroy_isp_video_device(void)
{
    esp_err_t ret;
    struct esp_video *video;

    video = esp_video_device_get_object(ISP_NAME);
    if (!video) {
        return ESP_ERR_NOT_FOUND;
    }

    ret = esp_video_destroy(video);
    if (ret != ESP_OK) {
        return ret;
    }

#if ESP_VIDEO_ISP_DEVICE_DPC
    heap_caps_free((void *)s_isp_video.dpc_static_config.static_cfg.dead_pixel_coords);
#endif
    vSemaphoreDelete(s_isp_video.mutex);
    memset(&s_isp_video, 0, sizeof(struct isp_video));

    return ESP_OK;
}

esp_err_t esp_video_isp_video_device_add_isp_proc(isp_proc_handle_t isp_proc, uint32_t width, uint32_t height,
        bool crop_required, const struct v4l2_rect *crop_rect,
        const esp_video_csi_isp_in_out_format_t *in_out_format)
{
    esp_err_t ret = ESP_OK;

    assert(isp_proc);
    assert(width > 0);
    assert(height > 0);
    assert(in_out_format);
    if (crop_required) {
        assert(crop_rect);
    }

    ISP_LOCK(&s_isp_video);

    struct isp_video *isp_video = &s_isp_video;
    isp_video->isp_proc = isp_proc;

    CAPTURE_VIDEO_SET_FORMAT(isp_video->video, width, height, V4L2_META_FMT_ESP_ISP_STATS);

    if (!isp_video->rect_set) {
        struct v4l2_rect rect = {
            .left = width * ISP_REGION_START,
            .top = height * ISP_REGION_START,
            .height = height * (ISP_REGION_END - ISP_REGION_START),
            .width = width * (ISP_REGION_END - ISP_REGION_START),
        };

        META_VIDEO_SET_RECT(isp_video->video, &rect);
    }

    {
        struct v4l2_rect *r = META_VIDEO_GET_RECT(isp_video->video);

        isp_init_stats_windows(isp_video, r->left, r->top,
                               r->left + r->width - 1, r->top + r->height - 1);
    }

    /* This should be done before start ISP pipeline */
    esp_isp_evt_cbs_t cbs = {
        .on_sharpen_frame_done = isp_sharpen_stats_done
    };
    ESP_GOTO_ON_ERROR(esp_isp_register_event_callbacks(isp_proc, &cbs, isp_video), fail_0, TAG, "failed to register sharpen callback");

    if (crop_required) {
        ESP_GOTO_ON_ERROR(isp_start_crop(isp_video, crop_rect), fail_1, TAG, "failed to configure ISP crop");
    }

    if ((isp_color_is_raw_type(in_out_format->isp_input_fmt)) && !isp_color_is_raw_type(in_out_format->isp_output_fmt)) {
        isp_video->af_support = 1;
    } else {
        isp_video->af_support = 0;
    }

    isp_video->stats_started = true;
    ESP_GOTO_ON_ERROR(isp_start_pipeline(isp_video), fail_2, TAG, "failed to start ISP pipeline");

    ISP_UNLOCK(&s_isp_video);
    return ESP_OK;

fail_2:
    isp_video->stats_started = false;
    if (crop_required) {
        isp_stop_crop(isp_video);
    }
fail_1:
    cbs.on_sharpen_frame_done = NULL;
    esp_isp_register_event_callbacks(isp_proc, &cbs, NULL);
fail_0:
    isp_video->isp_proc = NULL;
    ISP_UNLOCK(&s_isp_video);
    return ret;
}

esp_err_t esp_video_isp_video_device_remove_isp_proc(isp_proc_handle_t isp_proc)
{
    esp_err_t ret = ESP_OK;

    ISP_LOCK(&s_isp_video);

    ESP_GOTO_ON_FALSE(isp_proc == s_isp_video.isp_proc, ESP_ERR_INVALID_ARG, fail_0, TAG, "ISP processor is not the same as the one in the video device");

    struct isp_video *isp_video = &s_isp_video;

    ESP_GOTO_ON_ERROR(isp_stop_pipeline(isp_video), fail_0, TAG, "failed to stop ISP pipeline");

    ESP_GOTO_ON_ERROR(isp_stop_crop(isp_video), fail_0, TAG, "failed to stop ISP crop");

    esp_isp_evt_cbs_t cbs = {0};
    ESP_GOTO_ON_ERROR(esp_isp_register_event_callbacks(isp_video->isp_proc, &cbs, NULL), fail_0, TAG, "failed to unregister sharpen callback");

    isp_video->isp_proc = NULL;

    ISP_UNLOCK(&s_isp_video);
    return ESP_OK;

fail_0:
    ISP_UNLOCK(&s_isp_video);
    return ret;
}

/**
 * @brief Check if the ISP bypass mode is enabled
 *
 * @return true if the ISP bypass mode is enabled, false otherwise
 */
bool esp_video_isp_video_device_is_raw_bypass(void)
{
    return s_isp_video.isp_raw_bypass;
}

/**
 * @brief Set ISP statistics windows
 *
 * @param left The left coordinate of the window
 * @param top The top coordinate of the window
 * @param right The right coordinate of the window
 * @param bottom The bottom coordinate of the window
 *
 * @return
 *      - ESP_OK on success
 *      - Others if failed
 */
esp_err_t esp_video_isp_video_device_set_stats_windows(uint32_t left, uint32_t top, uint32_t right, uint32_t bottom)
{
    esp_err_t ret = ESP_OK;
    struct isp_video *isp_video = &s_isp_video;

    isp_init_stats_windows(isp_video, left, top, right, bottom);

    return ret;
}
