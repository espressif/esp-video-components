/*
 * SPDX-FileCopyrightText: 2024-2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: ESPRESSIF MIT
 */

#include <stdlib.h>
#include <string.h>
#include "esp_log.h"
#include "esp_attr.h"
#include "esp_check.h"
#include "esp_timer.h"
#include "esp_memory_utils.h"
#include "esp_private/esp_cache_private.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_video.h"
#include "esp_video_ioctl.h"
#include "esp_video_internal.h"
#include "esp_video_caps.h"
#include "esp_video_device_common.h"
#if CONFIG_ESP_VIDEO_ENABLE_ISP_PIPELINE_CONTROLLER
#include "esp_video_pipeline_isp.h"
#endif
#if ESP_VIDEO_CSI_DRIVER_HAS_EVENT
#include "hal/mipi_csi_host_ll.h"
#endif

static const char *TAG = "video_common";

static esp_err_t esp_video_device_common_get_input_frame_type(esp_cam_sensor_output_format_t sensor_format,
        cam_ctlr_color_t *in_color, uint32_t *v4l2_format)
{
    switch (sensor_format) {
    case ESP_CAM_SENSOR_PIXFORMAT_RGB565_LE:
        *in_color = CAM_CTLR_COLOR_RGB565;
        *v4l2_format = V4L2_PIX_FMT_RGB565;
        break;
    case ESP_CAM_SENSOR_PIXFORMAT_RGB565_BE:
        *in_color = CAM_CTLR_COLOR_RGB565;
        *v4l2_format = V4L2_PIX_FMT_RGB565X;
        break;
    case ESP_CAM_SENSOR_PIXFORMAT_YUV422_UYVY:
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 0, 0)
        *in_color = CAM_CTLR_COLOR_YUV422_UYVY;
#else
        *in_color = CAM_CTLR_COLOR_YUV422;
#endif
        *v4l2_format = V4L2_PIX_FMT_UYVY;
        break;
    case ESP_CAM_SENSOR_PIXFORMAT_YUV422_YUYV:
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 0, 0)
        *in_color = CAM_CTLR_COLOR_YUV422_YUYV;
#else
        *in_color = CAM_CTLR_COLOR_YUV422;
#endif
        *v4l2_format = V4L2_PIX_FMT_YUYV;
        break;
    case ESP_CAM_SENSOR_PIXFORMAT_RGB888:
        *in_color = CAM_CTLR_COLOR_RGB888;
        *v4l2_format = V4L2_PIX_FMT_RGB24;
        break;
    case ESP_CAM_SENSOR_PIXFORMAT_JPEG:
        *in_color = 0;
        *v4l2_format = V4L2_PIX_FMT_JPEG;
        break;
    case ESP_CAM_SENSOR_PIXFORMAT_RAW8:
        *in_color = CAM_CTLR_COLOR_RAW8;
        *v4l2_format = V4L2_PIX_FMT_SBGGR8;
        break;
    case ESP_CAM_SENSOR_PIXFORMAT_RAW10:
        *in_color = CAM_CTLR_COLOR_RAW10;
        *v4l2_format = V4L2_PIX_FMT_SBGGR10;
        break;
    case ESP_CAM_SENSOR_PIXFORMAT_RAW12:
        *in_color = CAM_CTLR_COLOR_RAW12;
        *v4l2_format = V4L2_PIX_FMT_SBGGR12;
        break;
    case ESP_CAM_SENSOR_PIXFORMAT_YUV420:
        *in_color = CAM_CTLR_COLOR_YUV420;
        *v4l2_format = V4L2_PIX_FMT_YUV420;
        break;
    case ESP_CAM_SENSOR_PIXFORMAT_GRAYSCALE:
        *in_color = CAM_CTLR_COLOR_GRAY8;
        *v4l2_format = V4L2_PIX_FMT_GREY;
        break;
    default:
        return ESP_ERR_NOT_SUPPORTED;
    }

    return ESP_OK;
}

typedef struct {
    const esp_cam_sensor_format_t *sensor_fmt;
    cam_ctlr_color_t in_color;
    uint32_t v4l2_fmt;
    esp_video_device_common_init_data_t config;
} format_update_pending_t;

/**
 * Validate and compute the new format in pending state only.
 * Does not write common->in_color or adapter committed state.
 */
static esp_err_t prepare_format_config(esp_video_device_common_t *common, const esp_cam_sensor_format_t *set_fmt,
                                       format_update_pending_t *pending)
{
    memset(pending, 0, sizeof(*pending));
    pending->sensor_fmt = set_fmt ? set_fmt : common->sensor_format;

    ESP_RETURN_ON_FALSE(pending->sensor_fmt, ESP_ERR_INVALID_ARG, TAG, "sensor format is NULL");

    if (common->intf->start_init_config) {
        ESP_RETURN_ON_ERROR(common->intf->start_init_config(common, pending->sensor_fmt, &pending->config),
                            TAG, "start_init_config failed");
    }

    if (pending->config.v4l2_format) {
        pending->v4l2_fmt = pending->config.v4l2_format;
    } else {
        ESP_RETURN_ON_ERROR(esp_video_device_common_get_input_frame_type(pending->sensor_fmt->format,
                            &pending->in_color, &pending->v4l2_fmt),
                            TAG, "failed to convert sensor format");
    }

    return ESP_OK;
}

/**
 * Commit a prepared format: stream buffer, then common->in_color, then adapter.
 * esp_video_config_buffer does not mutate the stream on failure, so a failed
 * commit leaves common and adapter as they were.
 */
static esp_err_t commit_format_config(esp_video_device_common_t *common, const format_update_pending_t *pending)
{
    struct v4l2_format format = {
        .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
        .fmt.pix = {
            .width = pending->sensor_fmt->width,
            .height = pending->sensor_fmt->height,
            .pixelformat = pending->v4l2_fmt,
            .sizeimage = pending->config.sizeimage,
        },
    };

    ESP_RETURN_ON_ERROR(esp_video_config_buffer(common->video, &format, common->mem_caps),
                        TAG, "failed to configure stream buffer");

    common->in_color = pending->in_color;
    if (common->intf->commit_init_config) {
        common->intf->commit_init_config(common, pending->sensor_fmt, &pending->config);
    }

    return ESP_OK;
}

static esp_err_t update_format_config(esp_video_device_common_t *common, const esp_cam_sensor_format_t *set_fmt)
{
    format_update_pending_t pending;

    ESP_RETURN_ON_ERROR(prepare_format_config(common, set_fmt, &pending), TAG, "failed to prepare format");
    return commit_format_config(common, &pending);
}

bool IRAM_ATTR esp_video_device_common_on_trans_finished(esp_cam_ctlr_handle_t handle,
        esp_cam_ctlr_trans_t *trans, void *user_data)
{
    bool need_yield = false;
    struct esp_video *video = (struct esp_video *)user_data;
    esp_video_device_common_t *common = VIDEO_DEVICE_COMMON(video);
    struct esp_video_param *param = CAPTURE_VIDEO_PARAM(video);

    if (common->use_backup_element) {
        if (common->backup_element && (trans->buffer == common->backup_element->buffer)) {
            return false;
        }
    }

    if (!param->skip_count) {
        CAPTURE_VIDEO_DONE_BUF(video, trans->buffer, trans->received_size);
        need_yield = true;
    } else {
        CAPTURE_VIDEO_SKIP_BUF(video, trans->buffer);
    }

    if (param->skip_frames) {
        param->skip_count = (param->skip_count + 1) % param->skip_frames;
    }

    return need_yield;
}

bool IRAM_ATTR esp_video_device_common_on_get_new_trans(esp_cam_ctlr_handle_t handle,
        esp_cam_ctlr_trans_t *trans, void *user_data)
{
    bool ret = false;
    struct esp_video_buffer_element *element;
    struct esp_video *video = (struct esp_video *)user_data;
    esp_video_device_common_t *common = VIDEO_DEVICE_COMMON(video);

    if (common->intf->prepare_on_get_new_trans) {
        common->intf->prepare_on_get_new_trans(common);
    }

    element = CAPTURE_VIDEO_GET_QUEUED_ELEMENT(video);
    if (!element) {
        if (common->use_backup_element && common->backup_element) {
            element = common->backup_element;
        }
    }

    if (element) {
        common->backup_element = element;
        trans->buffer = element->buffer;
        trans->buflen = ELEMENT_SIZE(element);
        ret = true;
    }

    return ret;
}

#if ESP_VIDEO_CSI_DRIVER_HAS_EVENT
static bool IRAM_ATTR esp_video_device_common_on_error(esp_cam_ctlr_handle_t handle, const esp_cam_ctlr_error_event_data_t *edata, void *user_data)
{
    BaseType_t high_task_woken = pdFALSE;
    struct esp_video *video = (struct esp_video *)user_data;
    esp_video_device_common_t *common = VIDEO_DEVICE_COMMON(video);
    QueueHandle_t event_queue = video->event_queue;
    uint32_t event_type = 0;
    BaseType_t ret = pdPASS;
    uint32_t saved_seq = video->event.sequence;

    if (common->event_callback.callback_func) {
        if (common->event_callback.callback_func(common->event_callback.user_data, (uint32_t)edata->csi_host_err_evts)) {
            /**
             * Disable MIPI CSI host interrupt, so sending event will ignore the queue is full
             */
            mipi_csi_host_ll_enable_intr(&MIPI_CSI_HOST, MIPI_CSI_HOST_LL_INTR_ERR_ALL, false);
            if (xQueueIsQueueFullFromISR(event_queue)) {
                ESP_EARLY_LOGI(TAG, "MIPI CSI host interrupt disabled, but event queue is full");
                ret = xQueueReceiveFromISR(event_queue, &video->event, &high_task_woken);
                if (ret != pdPASS) {
                    /**
                     * There may be no event in the queue, so it is not an error
                     */
                    ESP_EARLY_LOGD(TAG, "failed to receive event from ISR");
                }
            }
            event_type = V4L2_EVENT_ESP_MIPI_CSI_INTERRUPT_DISABLE;
        }
    }

    if (!event_type && common->is_event_subscribed && event_queue) {
        event_type = V4L2_EVENT_ESP_MIPI_CSI_ERROR;
    }

    if (event_type) {
        struct v4l2_event *event = &video->event;
        int64_t timestamp = esp_timer_get_time();
        v4l2_event_esp_mipi_csi_error_t *csi_error = (v4l2_event_esp_mipi_csi_error_t *)event->u.data;

        event->type = event_type;
        event->timestamp.tv_sec = timestamp / 1000000;
        event->timestamp.tv_nsec = timestamp % 1000000 * 1000;
        event->sequence = saved_seq + 1;
        csi_error->host_err_mask = (uint32_t)edata->csi_host_err_evts;

        ret = xQueueSendFromISR(event_queue, event, &high_task_woken);
        if (ret != pdPASS) {
            /**
             * By default, print information in the interrupt context is not suggested,
             * so use debug level log if users want to see the error message
             */
            ESP_EARLY_LOGD(TAG, "failed to send event to event queue");
            if (event_type == V4L2_EVENT_ESP_MIPI_CSI_INTERRUPT_DISABLE) {
                /**
                 * Enable MIPI CSI host interrupt, so the event will trigger again
                 */
                mipi_csi_host_ll_enable_intr(&MIPI_CSI_HOST, MIPI_CSI_HOST_LL_INTR_ERR_ALL, true);
            }
        } else if (high_task_woken == pdTRUE) {
            portYIELD_FROM_ISR();
        }
    }

    return high_task_woken;
}
#endif /* ESP_VIDEO_CSI_DRIVER_HAS_EVENT */

/**
 * Query extended control information for ISP video device
 *
 * This function implements the VIDIOC_QUERY_EXT_CTRL ioctl handler for V4L2.
 * It supports both direct ID lookup and NEXT_CTRL iteration.
 *
 * @param qctrl_table Pointer to v4l2_query_ext_ctrl table
 * @param qctrl_table_size Size of v4l2_query_ext_ctrl table
 * @param qctrl Pointer to v4l2_query_ext_ctrl structure (in/out parameter)
 *
 * @return ESP_OK on success, error code on failure
 */
esp_err_t esp_video_device_common_query_ext_ctrl(const struct v4l2_query_ext_ctrl *qctrl_table, int qctrl_table_size, struct v4l2_query_ext_ctrl *qctrl)
{
    uint32_t id;
    esp_err_t ret = ESP_ERR_NOT_SUPPORTED;
    bool is_next_ctrl = false;
    int found_idx = -1;
    uint32_t smallest_larger_id = UINT32_MAX;
    int smallest_larger_idx = -1;

    /* Validate input parameters */
    if (!qctrl_table || !qctrl_table_size || !qctrl) {
        return ESP_ERR_INVALID_ARG;
    }

    /* Handle V4L2_CTRL_FLAG_NEXT_CTRL flag */
    id = qctrl->id;
    if (id & V4L2_CTRL_FLAG_NEXT_CTRL) {
        is_next_ctrl = true;
        id &= ~V4L2_CTRL_FLAG_NEXT_CTRL;
    }

    if (is_next_ctrl) {
        /*
         * Find the control with the smallest ID that is greater than the input ID
         * This implements the V4L2 standard behavior for VIDIOC_QUERY_EXT_CTRL
         */
        for (int i = 0; i < qctrl_table_size; i++) {
            /* Check if current control ID is greater than the input ID */
            if (qctrl_table[i].id > id) {
                /* Track the smallest ID that is greater than input ID */
                if (qctrl_table[i].id < smallest_larger_id) {
                    smallest_larger_id = qctrl_table[i].id;
                    smallest_larger_idx = i;
                }
            }
        }

        /* Return the found control or error if none found */
        if (smallest_larger_idx >= 0) {
            found_idx = smallest_larger_idx;
        } else {
            /* No control with ID greater than the input ID */
            return ESP_ERR_INVALID_ARG;
        }
    } else {
        /* Direct lookup: find control with exact ID match */
        for (int i = 0; i < qctrl_table_size; i++) {
            if (id == qctrl_table[i].id) {
                found_idx = i;
                break;
            }
        }
    }

    /* Copy control information to output structure if found */
    if (found_idx >= 0) {
        /*
         * Use memcpy for efficiency. This is safe because:
         * 1. qctrl_table is a static array that should be fully initialized
         * 2. The structure sizes are guaranteed to match
         * 3. This avoids missing any fields during manual assignment
         */
        memcpy(qctrl, &qctrl_table[found_idx], sizeof(struct v4l2_query_ext_ctrl));
        ret = ESP_OK;
    }

    return ret;
}

/* ------------------------------------------------------------------ */
/*  Common esp_video_ops — dispatch to device hooks or use defaults    */
/* ------------------------------------------------------------------ */

static esp_err_t common_video_init(struct esp_video *video)
{
    esp_video_device_common_t *common = VIDEO_DEVICE_COMMON(video);

    if (common->intf->init) {
        ESP_RETURN_ON_ERROR(common->intf->init(common), TAG, "device init failed");
    }

    esp_err_t ret = update_format_config(common, NULL);
    if (ret != ESP_OK) {
        if (common->intf->init && common->intf->deinit) {
            common->intf->deinit(common);
        }
        return ret;
    }

    return ESP_OK;
}

static esp_err_t common_video_deinit(struct esp_video *video)
{
    esp_err_t ret = ESP_OK;
    esp_video_device_common_t *common = VIDEO_DEVICE_COMMON(video);

    /* Stop ISR enqueue before device teardown. */
    common->is_event_subscribed = false;

    if (common->intf->deinit) {
        ret = common->intf->deinit(common);
    }

    return ret;
}

static esp_err_t common_video_start_impl(struct esp_video *video, bool restart_sensor)
{
    esp_err_t ret;
    esp_video_device_common_t *common = VIDEO_DEVICE_COMMON(video);

    if (common->cam_ctrl_handle) {
        return ESP_OK;
    }

    assert(common->intf->start); // stop is not required

    if (common->use_backup_element) {
        uint32_t buffer_count = CAPTURE_VIDEO_BUF_COUNT(video);
        if (buffer_count <= 1) {
            ESP_LOGE(TAG, "buffer count=%" PRIu32 " is invalid, it should be greater than 1", buffer_count);
            return ESP_ERR_INVALID_ARG;
        }
    }

    ESP_RETURN_ON_ERROR(common->intf->start(common, &common->cam_ctrl_handle), TAG, "device start failed");

    esp_cam_ctlr_evt_cbs_t cam_ctrl_cbs = {
        .on_get_new_trans = esp_video_device_common_on_get_new_trans,
        .on_trans_finished = esp_video_device_common_on_trans_finished,
    };

#if ESP_VIDEO_CSI_DRIVER_HAS_EVENT
    if (common->is_event_subscribed) {
        cam_ctrl_cbs.on_error = esp_video_device_common_on_error;
    }
#endif /* ESP_VIDEO_CSI_DRIVER_HAS_EVENT */

    ESP_GOTO_ON_ERROR(esp_cam_ctlr_register_event_callbacks(common->cam_ctrl_handle, &cam_ctrl_cbs, video), fail_0, TAG, "failed to register CAM ctlr event callback");
    ESP_GOTO_ON_ERROR(esp_cam_ctlr_enable(common->cam_ctrl_handle), fail_0, TAG, "failed to enable CAM ctlr");
    ESP_GOTO_ON_ERROR(esp_cam_ctlr_start(common->cam_ctrl_handle), fail_1, TAG, "failed to start CAM ctlr");

    if (restart_sensor) {
        int flags = 1;
        ESP_GOTO_ON_ERROR(esp_cam_sensor_ioctl(common->cam.sensor, ESP_CAM_SENSOR_IOC_S_STREAM, &flags), fail_2, TAG, "failed to start sensor stream");
    }

    return ESP_OK;

fail_2:
    esp_cam_ctlr_stop(common->cam_ctrl_handle);
fail_1:
    esp_cam_ctlr_disable(common->cam_ctrl_handle);
fail_0:
    if (common->intf->stop) {
        common->intf->stop(common);
    }
    esp_cam_ctlr_del(common->cam_ctrl_handle);
    common->cam_ctrl_handle = NULL;
    return ret;
}

/* Stream-off returns after the sensor I2C write. The sensor stays in HS
 * until the current frame ends. Wait CONFIG_ESP_VIDEO_STREAM_STOP_DRAIN_FRAMES
 * periods of the *sensor output* rate. Use the longer of
 * ESP_CAM_SENSOR_FRAME_TIME_US (measured VTS or worst-case VTS_MAX) and the
 * integer ESP_CAM_SENSOR_FPS / mode fps period so S_PARM down-shifts,
 * mixed-VTS readback, and format rows whose hts/pclk understate CSI
 * (vs tline_ns / format.fps) all cover a full frame; software skip does not
 * change the CSI period, so skip_frames is ignored here. The default is one
 * frame. Zero skips the wait. Do not cap the result: SC2331 5 fps is 200 ms
 * for that one frame.
 *
 * FreeRTOS pdMS_TO_TICKS truncates, and the first tick of vTaskDelay can be a
 * partial period, so a raw delay of 35 ms at 100 Hz is only 3 ticks (30 ms) —
 * short of SC2336 720p/~29 fps (~34.51 ms). Drain waits ceil(ms→ticks)+1 for
 * phase, then confirms wall time with esp_timer before ISP delete. */
#define VIDEO_STREAM_DRAIN_MIN_MS     4
#define VIDEO_STREAM_DRAIN_DEFAULT_MS 50

#if CONFIG_ESP_VIDEO_STREAM_STOP_DRAIN_FRAMES > 0
static uint32_t video_stream_sensor_out_fps(esp_video_device_common_t *common)
{
    uint32_t fps = 0;
    esp_cam_sensor_param_desc_t qdesc = {
        .id = ESP_CAM_SENSOR_FPS,
    };

    if (common->cam.sensor &&
            esp_cam_sensor_query_para_desc(common->cam.sensor, &qdesc) == ESP_OK) {
        uint32_t cur_fps = 0;

        if (esp_cam_sensor_get_para_value(common->cam.sensor, ESP_CAM_SENSOR_FPS,
                                          &cur_fps, sizeof(cur_fps)) == ESP_OK) {
            fps = cur_fps;
        }
    }

    if (fps == 0 && common->sensor_format) {
        fps = common->sensor_format->fps;
    }

    return fps;
}

/**
 * Prefer the sensor frame period in microseconds (measured VTS or worst-case
 * VTS_MAX when unknown). Integer FPS under-covers mixed VTS (e.g. 2018 lines →
 * ceil FPS 19 → 53 ms while the period is ~53.81 ms).
 *
 * Also never wait less than the known integer FPS / mode period: format-table
 * hts/pclk can understate CSI vs tline_ns and format.fps (SC2336 1080p 1-lane
 * RAW10@25: hts/pclk → 17 ms while mode fps and tline imply 40 ms). Hardware
 * FPS and software-skip builds both use this path; skip_frames is ignored.
 */
static uint32_t video_stream_drain_ms(esp_video_device_common_t *common)
{
    uint32_t frames = CONFIG_ESP_VIDEO_STREAM_STOP_DRAIN_FRAMES;
    uint32_t frame_ms = 0;
    uint32_t fps_ms = 0;
    uint32_t drain_ms;
    uint32_t fps;
    esp_cam_sensor_param_desc_t qdesc = {
        .id = ESP_CAM_SENSOR_FRAME_TIME_US,
    };

    if (common->cam.sensor &&
            esp_cam_sensor_query_para_desc(common->cam.sensor, &qdesc) == ESP_OK) {
        uint32_t frame_us = 0;

        if (esp_cam_sensor_get_para_value(common->cam.sensor, ESP_CAM_SENSOR_FRAME_TIME_US,
                                          &frame_us, sizeof(frame_us)) == ESP_OK &&
                frame_us > 0) {
            frame_ms = (frame_us + 999U) / 1000U;
        }
    }

    fps = video_stream_sensor_out_fps(common);
    if (fps > 0) {
        fps_ms = (1000U + fps - 1U) / fps;
    }

    if (frame_ms == 0) {
        if (fps_ms == 0) {
            return VIDEO_STREAM_DRAIN_DEFAULT_MS;
        }
        frame_ms = fps_ms;
    } else if (fps_ms > frame_ms) {
        frame_ms = fps_ms;
    }

    drain_ms = frame_ms * frames;
    if (drain_ms < VIDEO_STREAM_DRAIN_MIN_MS) {
        return VIDEO_STREAM_DRAIN_MIN_MS;
    }
    return drain_ms;
}

static void video_stream_drain_wait(uint32_t drain_ms)
{
    int64_t t0 = esp_timer_get_time();
    int64_t need_us = (int64_t)drain_ms * 1000;
    /* Ceil ms→ticks (pdMS_TO_TICKS truncates), then +1 tick for first-tick phase. */
    TickType_t ticks = (TickType_t)(((uint64_t)drain_ms * (uint64_t)configTICK_RATE_HZ + 999U) / 1000U);

    if (ticks < 1) {
        ticks = 1;
    } else {
        ticks += 1;
    }
    vTaskDelay(ticks);

    while ((esp_timer_get_time() - t0) < need_us) {
        vTaskDelay(1);
    }
}
#endif

static esp_err_t common_video_stop_impl(struct esp_video *video, bool restart_sensor)
{
    esp_video_device_common_t *common = VIDEO_DEVICE_COMMON(video);

    if (!common->cam_ctrl_handle) {
        return ESP_OK;
    }

    if (restart_sensor) {
        assert(common->cam.sensor);

        int flags = 0;
        ESP_RETURN_ON_ERROR(esp_cam_sensor_ioctl(common->cam.sensor, ESP_CAM_SENSOR_IOC_S_STREAM, &flags),
                            TAG, "failed to stop sensor stream");
    }

    /* Cut the CSI/DVP data path before the ISP is disabled or the host is
     * reset. Reprogramming hnum / data type, or resetting the PHY, while a
     * frame is still in HS makes the next stream report data type error,
     * hnum / vnum setting error and fifo overflow together. */
    ESP_RETURN_ON_ERROR(esp_cam_ctlr_stop(common->cam_ctrl_handle), TAG, "failed to stop CAM ctlr");

#if CONFIG_ESP_VIDEO_STREAM_STOP_DRAIN_FRAMES > 0
    if (restart_sensor) {
        uint32_t drain_ms = video_stream_drain_ms(common);

        ESP_LOGD(TAG, "drain %" PRIu32 " ms (%d frames, sensor out) before ISP delete",
                 drain_ms, CONFIG_ESP_VIDEO_STREAM_STOP_DRAIN_FRAMES);
        video_stream_drain_wait(drain_ms);
    }
#endif

    if (common->intf->stop) {
        ESP_RETURN_ON_ERROR(common->intf->stop(common), TAG, "device stop failed");
    }
    ESP_RETURN_ON_ERROR(esp_cam_ctlr_disable(common->cam_ctrl_handle), TAG, "failed to disable CAM ctlr");
    ESP_RETURN_ON_ERROR(esp_cam_ctlr_del(common->cam_ctrl_handle), TAG, "failed to delete CAM ctlr");
    common->cam_ctrl_handle = NULL;

    return ESP_OK;
}

static esp_err_t common_video_start(struct esp_video *video, uint32_t type)
{
    esp_video_device_common_t *common = VIDEO_DEVICE_COMMON(video);

    if (xSemaphoreTake(common->cam_ctlr_mutex, portMAX_DELAY) != pdPASS) {
        return ESP_ERR_TIMEOUT;
    }

    esp_err_t ret = common_video_start_impl(video, true);
    xSemaphoreGive(common->cam_ctlr_mutex);
    return ret;
}

static esp_err_t common_video_stop(struct esp_video *video, uint32_t type)
{
    esp_video_device_common_t *common = VIDEO_DEVICE_COMMON(video);

    if (xSemaphoreTake(common->cam_ctlr_mutex, portMAX_DELAY) != pdPASS) {
        return ESP_ERR_TIMEOUT;
    }

    esp_err_t ret = common_video_stop_impl(video, true);
    xSemaphoreGive(common->cam_ctlr_mutex);
    return ret;
}

static esp_err_t common_video_restart(struct esp_video *video, struct v4l2_restart_config *config)
{
    esp_video_device_common_t *common = VIDEO_DEVICE_COMMON(video);
    bool restart_sensor = config->restart_sensor;

    if (xSemaphoreTake(common->cam_ctlr_mutex, portMAX_DELAY) != pdPASS) {
        return ESP_ERR_TIMEOUT;
    }

    esp_err_t ret = common_video_stop_impl(video, restart_sensor);
    ESP_GOTO_ON_ERROR(ret, fail_0, TAG, "failed to stop video");

    /** Get buffer from driver and skip it */
    struct esp_video_buffer_element *element = common->backup_element;
    if (element) {
        CAPTURE_VIDEO_SKIP_BUF(video, element->buffer);
        common->backup_element = NULL;
    }

    ret = common_video_start_impl(video, restart_sensor);
    ESP_GOTO_ON_ERROR(ret, fail_0, TAG, "failed to start video");

    xSemaphoreGive(common->cam_ctlr_mutex);
    return ESP_OK;

fail_0:
    xSemaphoreGive(common->cam_ctlr_mutex);
    return ret;
}

static esp_err_t common_video_enum_format(struct esp_video *video, uint32_t type, uint32_t index, uint32_t *pixel_format)
{
    esp_video_device_common_t *common = VIDEO_DEVICE_COMMON(video);

    if (type != V4L2_BUF_TYPE_VIDEO_CAPTURE) {
        return ESP_ERR_NOT_SUPPORTED;
    }

    if (common->intf->enum_format) {
        return common->intf->enum_format(common, index, pixel_format);
    }

    if (index >= 1) {
        return ESP_ERR_INVALID_ARG;
    }

    *pixel_format = CAPTURE_VIDEO_GET_FORMAT_PIXEL_FORMAT(video);
    return ESP_OK;
}

static esp_err_t common_video_set_format(struct esp_video *video, const struct v4l2_format *format)
{
    esp_video_device_common_t *common = VIDEO_DEVICE_COMMON(video);
    const struct v4l2_pix_format *pix = &format->fmt.pix;

    if (pix->width != CAPTURE_VIDEO_GET_FORMAT_WIDTH(video) ||
            pix->height != CAPTURE_VIDEO_GET_FORMAT_HEIGHT(video)) {
        ESP_LOGE(TAG, "input width=%" PRIu32 ", height=%" PRIu32 " is not supported", pix->width, pix->height);
        return ESP_ERR_INVALID_ARG;
    }

    if (common->intf->check_set_format) {
        ESP_RETURN_ON_ERROR(common->intf->check_set_format(common, format), TAG, "format check failed");
    } else {
        if (pix->pixelformat != CAPTURE_VIDEO_GET_FORMAT_PIXEL_FORMAT(video)) {
            ESP_LOGE(TAG, "format=" V4L2_FMT_STR " is not supported", V4L2_FMT_STR_ARG(pix->pixelformat));
            return ESP_ERR_INVALID_ARG;
        }
    }

    CAPTURE_VIDEO_SET_FORMAT(video, pix->width, pix->height, pix->pixelformat);

    return ESP_OK;
}

static esp_err_t common_video_notify(struct esp_video *video, enum esp_video_event event, void *arg)
{
    esp_video_device_common_t *common = VIDEO_DEVICE_COMMON(video);

    if (common->intf->reprocess) {
        if (event == ESP_VIDEO_DATA_PREPROCESSING) {
            struct esp_video_buffer_element *element = CAPTURE_VIDEO_GET_FIRST_DONE_ELEMENT_PTR(common->video);
            if (element) {
                size_t ret_size;
                esp_err_t ret = common->intf->reprocess(common, element->buffer, element->valid_size,
                                                        element->buffer, CAPTURE_VIDEO_BUF_SIZE(common->video), &ret_size);
                if (ret == ESP_OK) {
                    element->valid_size = ret_size;
                } else {
                    element->valid_size = 0;
                }
            }
        }
    }

    return ESP_OK;
}

static esp_err_t common_video_set_ext_ctrl(struct esp_video *video, const struct v4l2_ext_controls *ctrls)
{
    esp_video_device_common_t *common = VIDEO_DEVICE_COMMON(video);

    return esp_video_cam_set_ext_ctrls(&common->cam, ctrls);
}

static esp_err_t common_video_get_ext_ctrl(struct esp_video *video, struct v4l2_ext_controls *ctrls)
{
    esp_video_device_common_t *common = VIDEO_DEVICE_COMMON(video);

    return esp_video_cam_get_ext_ctrls(&common->cam, ctrls);
}

static esp_err_t common_video_query_ext_ctrl(struct esp_video *video, struct v4l2_query_ext_ctrl *qctrl)
{
    esp_video_device_common_t *common = VIDEO_DEVICE_COMMON(video);

    return esp_video_cam_query_ext_ctrls(&common->cam, qctrl);
}

static const esp_cam_sensor_format_t *resolve_sensor_format(esp_cam_sensor_device_t *sensor,
        const esp_cam_sensor_format_t *format)
{
    esp_cam_sensor_format_array_t format_array = {0};

    if (format == NULL || sensor == NULL) {
        return format;
    }

    if (esp_cam_sensor_query_format(sensor, &format_array) != ESP_OK ||
            format_array.format_array == NULL || format_array.count == 0) {
        return format;
    }

    for (uint32_t i = 0; i < format_array.count; i++) {
        const esp_cam_sensor_format_t *entry = &format_array.format_array[i];

        /* Prefer regs pointer identity: preserved across ioctl copy of enum result. */
        if (entry->regs == format->regs &&
                entry->format == format->format &&
                entry->width == format->width &&
                entry->height == format->height &&
                entry->fps == format->fps) {
            return entry;
        }
    }

    /* Custom format not in the sensor table (e.g. VIDIOC_S_SENSOR_FMT with static custom regs). */
    return format;
}

static esp_err_t common_video_set_sensor_format(struct esp_video *video, const esp_cam_sensor_format_t *format)
{
    esp_err_t ret;
    format_update_pending_t pending;
    esp_video_device_common_t *common = VIDEO_DEVICE_COMMON(video);
    const esp_cam_sensor_format_t *prev = common->sensor_format;
    const esp_cam_sensor_format_t *resolved = resolve_sensor_format(common->cam.sensor, format);

    /* Validate adapter and compute common state before touching the sensor. */
    ESP_RETURN_ON_ERROR(prepare_format_config(common, resolved, &pending), TAG, "failed to prepare format");

    ESP_RETURN_ON_ERROR(esp_cam_sensor_set_format(common->cam.sensor, resolved), TAG, "failed to set sensor format");

    ret = commit_format_config(common, &pending);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "failed to initialize sensor format");
        if (prev && esp_cam_sensor_set_format(common->cam.sensor, prev) != ESP_OK) {
            ESP_LOGE(TAG, "failed to rollback sensor format");
        }
        return ret;
    }

    common->sensor_format = common->cam.sensor->cur_format;

#if CONFIG_ESP_VIDEO_ENABLE_ISP_PIPELINE_CONTROLLER
    esp_video_isp_pipeline_notify_sensor_format_changed(video);
#endif

    /* Sensor set_format resets cur_fps to the mode default; clear software skip state. */
    struct esp_video_param *param = CAPTURE_VIDEO_PARAM(video);
    param->skip_frames = 0;
    param->skip_count = 0;

    return ESP_OK;
}

static esp_err_t common_video_get_sensor_format(struct esp_video *video, esp_cam_sensor_format_t *format)
{
    esp_video_device_common_t *common = VIDEO_DEVICE_COMMON(video);

    assert(format);

    return esp_cam_sensor_get_format(common->cam.sensor, format);
}

static esp_err_t common_video_enum_sensor_format(struct esp_video *video, struct v4l2_sensor_format_enum *enum_fmt)
{
    esp_video_device_common_t *common = VIDEO_DEVICE_COMMON(video);
    esp_cam_sensor_format_array_t format_array = {0};

    ESP_RETURN_ON_FALSE(enum_fmt, ESP_ERR_INVALID_ARG, TAG, "enum_fmt is NULL");
    ESP_RETURN_ON_FALSE(common->cam.sensor, ESP_ERR_NOT_SUPPORTED, TAG, "sensor is NULL");
    ESP_RETURN_ON_ERROR(esp_cam_sensor_query_format(common->cam.sensor, &format_array), TAG, "failed to query sensor format");
    ESP_RETURN_ON_FALSE(format_array.format_array && format_array.count > 0, ESP_ERR_NOT_SUPPORTED, TAG, "no sensor format");

    if (enum_fmt->index >= format_array.count) {
        ESP_LOGD(TAG, "index=%" PRIu32 " is out of range", enum_fmt->index);
        return ESP_ERR_INVALID_ARG;
    }

    enum_fmt->format = format_array.format_array[enum_fmt->index];
    return ESP_OK;
}

static esp_err_t common_video_query_menu(struct esp_video *video, struct v4l2_querymenu *qmenu)
{
    esp_video_device_common_t *common = VIDEO_DEVICE_COMMON(video);

    return esp_video_cam_query_menu(&common->cam, qmenu);
}

static esp_err_t common_video_set_motor_format(struct esp_video *video, const esp_cam_motor_format_t *format)
{
    esp_video_device_common_t *common = VIDEO_DEVICE_COMMON(video);

    /**
     * video device can not support motor but camera sensor is required
     */
    if (!common->cam.motor) {
        return ESP_ERR_NOT_SUPPORTED;
    }

    return esp_cam_motor_set_format(common->cam.motor, format);
}

static esp_err_t common_video_get_motor_format(struct esp_video *video, esp_cam_motor_format_t *format)
{
    esp_video_device_common_t *common = VIDEO_DEVICE_COMMON(video);

    if (!common->cam.motor) {
        return ESP_ERR_NOT_SUPPORTED;
    }

    return esp_cam_motor_get_format(common->cam.motor, format);
}

static esp_video_fps_ctrl_mode_t resolve_device_fps_ctrl_mode(esp_cam_sensor_device_t *sensor)
{
#if CONFIG_ESP_VIDEO_FPS_CTRL_HARDWARE
    (void)sensor;
    return ESP_VIDEO_FPS_CTRL_HW_SENSOR;
#elif CONFIG_ESP_VIDEO_FPS_CTRL_SOFTWARE_SKIP
    (void)sensor;
    return ESP_VIDEO_FPS_CTRL_SW_SKIP;
#elif CONFIG_ESP_VIDEO_FPS_CTRL_AUTO
    if (!sensor) {
        return ESP_VIDEO_FPS_CTRL_SW_SKIP;
    }

    esp_cam_sensor_param_desc_t qdesc = {
        .id = ESP_CAM_SENSOR_FPS,
    };
    if (esp_cam_sensor_query_para_desc(sensor, &qdesc) == ESP_OK &&
            qdesc.type == ESP_CAM_SENSOR_PARAM_TYPE_NUMBER) {
        return ESP_VIDEO_FPS_CTRL_HW_SENSOR;
    }
    return ESP_VIDEO_FPS_CTRL_SW_SKIP;
#else
#error "Unsupported ESP_VIDEO_FPS_CTRL_MODE selection"
#endif
}

#if ESP_VIDEO_FPS_CTRL_HW_ENABLED
static esp_err_t common_video_set_parm_hw(struct esp_video *video, esp_video_device_common_t *common,
        struct esp_video_param *param, uint32_t req_fps)
{
    esp_cam_sensor_param_desc_t qdesc = {
        .id = ESP_CAM_SENSOR_FPS,
    };
    uint32_t hw_min;
    uint32_t hw_max;
    uint32_t hw_step;

    if (esp_cam_sensor_query_para_desc(common->cam.sensor, &qdesc) != ESP_OK) {
        ESP_LOGE(TAG, "sensor does not support ESP_CAM_SENSOR_FPS");
        return ESP_ERR_NOT_SUPPORTED;
    }
    if (qdesc.type != ESP_CAM_SENSOR_PARAM_TYPE_NUMBER) {
        ESP_LOGE(TAG, "ESP_CAM_SENSOR_FPS type=%" PRIu32 " is invalid", qdesc.type);
        return ESP_ERR_NOT_SUPPORTED;
    }

    hw_min = (uint32_t)qdesc.number.minimum;
    hw_max = (uint32_t)qdesc.number.maximum;
    hw_step = qdesc.number.step;
    if (req_fps < hw_min || req_fps > hw_max ||
            (hw_step > 0 && ((req_fps - hw_min) % hw_step) != 0)) {
        ESP_LOGE(TAG, "denominator=%" PRIu32 " is out of range [%ld, %ld] step=%" PRIu32,
                 req_fps, (long)qdesc.number.minimum, (long)qdesc.number.maximum, qdesc.number.step);
        return ESP_ERR_INVALID_ARG;
    }

    {
        esp_err_t set_ret;
        bool fps_locked = false;

        /* Serialize hardware sensor FPS writes (and ISP FPS notifications
         * when enabled) under video->mutex so concurrent S_PARM callers
         * cannot interleave hardware commits or overwrite the notify slot. */
        if (video->mutex) {
            xSemaphoreTake(video->mutex, portMAX_DELAY);
            fps_locked = true;
        }
        set_ret = esp_cam_sensor_set_para_value(common->cam.sensor, ESP_CAM_SENSOR_FPS,
                                                &req_fps, sizeof(req_fps));
        if (set_ret != ESP_OK) {
            ESP_LOGE(TAG, "failed to set sensor FPS");
#if CONFIG_ESP_VIDEO_ENABLE_ISP_PIPELINE_CONTROLLER
            /* Partial VTS writes can change or unknown the window even
             * though S_PARM still returns this error. */
            if (fps_locked) {
                esp_video_isp_pipeline_notify_hw_timing_stale_locked(video);
            } else {
                esp_video_isp_pipeline_notify_hw_timing_stale(video);
            }
#endif
            if (fps_locked) {
                xSemaphoreGive(video->mutex);
            }
            return set_ret;
        }
#if CONFIG_ESP_VIDEO_ENABLE_ISP_PIPELINE_CONTROLLER && ESP_VIDEO_FPS_CTRL_HW_ENABLED && CONFIG_ESP_VIDEO_TEST_HOOKS
        esp_video_isp_pipeline_test_stall_after_ipa_hw_write();
#endif
        param->skip_frames = 0;
        param->skip_count = 0;
#if CONFIG_ESP_VIDEO_ENABLE_ISP_PIPELINE_CONTROLLER
        if (fps_locked) {
            esp_video_isp_pipeline_notify_hw_fps_changed_locked(video, req_fps);
        } else {
            esp_video_isp_pipeline_notify_hw_fps_changed(video, req_fps);
        }
#endif
        if (fps_locked) {
            xSemaphoreGive(video->mutex);
        }
    }
    ESP_LOGD(TAG, "hardware FPS=%" PRIu32, req_fps);
    return ESP_OK;
}
#endif /* ESP_VIDEO_FPS_CTRL_HW_ENABLED */

#if ESP_VIDEO_FPS_CTRL_SW_ENABLED
static esp_err_t common_video_set_parm_sw(esp_video_device_common_t *common,
        struct esp_video_param *param, uint32_t req_fps)
{
    const esp_cam_sensor_format_t *sensor_format = common->sensor_format;

    if (!sensor_format || sensor_format->fps == 0 ||
            (req_fps > sensor_format->fps) || (sensor_format->fps % req_fps != 0)) {
        ESP_LOGE(TAG, "denominator=%" PRIu32 " is invalid", req_fps);
        return ESP_ERR_INVALID_ARG;
    }

    param->skip_frames = sensor_format->fps / req_fps;
    param->skip_count = 0;
    ESP_LOGD(TAG, "skip_frames=%d", param->skip_frames);

    return ESP_OK;
}
#endif /* ESP_VIDEO_FPS_CTRL_SW_ENABLED */

static esp_err_t common_video_set_parm(struct esp_video *video, struct v4l2_streamparm *stream_parm, struct esp_video_stream *stream)
{
    esp_video_device_common_t *common = VIDEO_DEVICE_COMMON(video);
    struct v4l2_captureparm *cp = &stream_parm->parm.capture;
    struct esp_video_param *param = &stream->param;
    uint32_t req_fps = cp->timeperframe.denominator;

    if (!common->cam.sensor) {
        return ESP_ERR_NOT_SUPPORTED;
    }

    if (!(cp->capability & V4L2_CAP_TIMEPERFRAME)) {
        return ESP_ERR_INVALID_ARG;
    }

    if (cp->timeperframe.numerator != 1) {
        ESP_LOGE(TAG, "numerator=%" PRIu32 " is invalid", cp->timeperframe.numerator);
        return ESP_ERR_INVALID_ARG;
    }

    if (req_fps == 0) {
        ESP_LOGE(TAG, "denominator=%" PRIu32 " is invalid", req_fps);
        return ESP_ERR_INVALID_ARG;
    }

#if ESP_VIDEO_FPS_CTRL_HW_ENABLED && ESP_VIDEO_FPS_CTRL_SW_ENABLED
    if (common->fps_ctrl_mode == ESP_VIDEO_FPS_CTRL_HW_SENSOR) {
        return common_video_set_parm_hw(video, common, param, req_fps);
    }
    return common_video_set_parm_sw(common, param, req_fps);
#elif ESP_VIDEO_FPS_CTRL_HW_ENABLED
    return common_video_set_parm_hw(video, common, param, req_fps);
#else
    return common_video_set_parm_sw(common, param, req_fps);
#endif
}

#if ESP_VIDEO_FPS_CTRL_HW_ENABLED
static esp_err_t common_video_get_parm_hw(esp_video_device_common_t *common, struct v4l2_captureparm *cp)
{
    esp_cam_sensor_param_desc_t qdesc = {
        .id = ESP_CAM_SENSOR_FPS,
    };
    uint32_t cur_fps = 0;

    if (esp_cam_sensor_query_para_desc(common->cam.sensor, &qdesc) != ESP_OK ||
            qdesc.type != ESP_CAM_SENSOR_PARAM_TYPE_NUMBER) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    ESP_RETURN_ON_ERROR(esp_cam_sensor_get_para_value(common->cam.sensor, ESP_CAM_SENSOR_FPS,
                        &cur_fps, sizeof(cur_fps)), TAG, "failed to get sensor FPS");
    cp->timeperframe.denominator = cur_fps;
    return ESP_OK;
}
#endif /* ESP_VIDEO_FPS_CTRL_HW_ENABLED */

#if ESP_VIDEO_FPS_CTRL_SW_ENABLED
static esp_err_t common_video_get_parm_sw(esp_video_device_common_t *common,
        struct v4l2_captureparm *cp, struct esp_video_stream *stream)
{
    struct esp_video_param *param = &stream->param;
    const esp_cam_sensor_format_t *sensor_format = common->sensor_format;

    if (!sensor_format) {
        return ESP_ERR_INVALID_STATE;
    }

    cp->timeperframe.denominator = sensor_format->fps;
    if (param->skip_frames > 1) {
        cp->timeperframe.denominator /= param->skip_frames;
    }
    return ESP_OK;
}
#endif /* ESP_VIDEO_FPS_CTRL_SW_ENABLED */

static esp_err_t common_video_get_parm(struct esp_video *video, struct v4l2_streamparm *stream_parm, struct esp_video_stream *stream)
{
    esp_video_device_common_t *common = VIDEO_DEVICE_COMMON(video);
    struct v4l2_captureparm *cp = &stream_parm->parm.capture;

    if (!common->cam.sensor) {
        return ESP_ERR_NOT_SUPPORTED;
    }

    cp->capability |= V4L2_CAP_TIMEPERFRAME;
    cp->timeperframe.numerator = 1;

#if ESP_VIDEO_FPS_CTRL_HW_ENABLED && ESP_VIDEO_FPS_CTRL_SW_ENABLED
    if (common->fps_ctrl_mode == ESP_VIDEO_FPS_CTRL_HW_SENSOR) {
        return common_video_get_parm_hw(common, cp);
    }
    return common_video_get_parm_sw(common, cp, stream);
#elif ESP_VIDEO_FPS_CTRL_HW_ENABLED
    (void)stream;
    return common_video_get_parm_hw(common, cp);
#else
    return common_video_get_parm_sw(common, cp, stream);
#endif
}

static esp_err_t common_video_set_selection(struct esp_video *video, struct v4l2_selection *selection)
{
    esp_video_device_common_t *common = VIDEO_DEVICE_COMMON(video);

    if (common->intf->set_selection) {
        return common->intf->set_selection(common, selection);
    }

    return ESP_ERR_NOT_SUPPORTED;
}

static esp_err_t common_video_enum_framesizes(struct esp_video *video, struct v4l2_frmsizeenum *frmsize, struct esp_video_stream *stream)
{
    esp_video_device_common_t *common = VIDEO_DEVICE_COMMON(video);

    if (frmsize->index != 0) {
        return ESP_ERR_INVALID_ARG;
    }

    if (common->intf->check_enum_framesizes) {
        ESP_RETURN_ON_ERROR(common->intf->check_enum_framesizes(common, frmsize), TAG, "format check failed");
    } else {
        if (frmsize->pixel_format != CAPTURE_VIDEO_GET_FORMAT_PIXEL_FORMAT(video)) {
            return ESP_ERR_INVALID_ARG;
        }
    }

    frmsize->type = V4L2_FRMSIZE_TYPE_DISCRETE;
    frmsize->discrete.width = CAPTURE_VIDEO_GET_FORMAT_WIDTH(video);
    frmsize->discrete.height = CAPTURE_VIDEO_GET_FORMAT_HEIGHT(video);
    return ESP_OK;
}

static esp_err_t common_video_subscribe_event(struct esp_video *video, struct v4l2_event_subscription *sub)
{
    esp_video_device_common_t *common = VIDEO_DEVICE_COMMON(video);

    if (!common->intf->subscribe_event) {
        return ESP_ERR_NOT_SUPPORTED;
    }

    esp_err_t ret = common->intf->subscribe_event(common, sub);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "failed to subscribe event: %d", ret);
        return ret;
    }

    common->is_event_subscribed = true;

    return ESP_OK;
}

static esp_err_t common_video_unsubscribe_event(struct esp_video *video, struct v4l2_event_subscription *sub)
{
    esp_video_device_common_t *common = VIDEO_DEVICE_COMMON(video);

    if (!common->intf->unsubscribe_event) {
        return ESP_ERR_NOT_SUPPORTED;
    }

    esp_err_t ret = common->intf->unsubscribe_event(common, sub);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "failed to unsubscribe event: %d", ret);
        return ret;
    }

    common->event_callback.callback_func = NULL;
    common->event_callback.user_data = NULL;
    common->is_event_subscribed = false;

    return ESP_OK;
}

static esp_err_t common_video_set_event_callback(struct esp_video *video, struct v4l2_event_callback *callback)
{
    esp_video_device_common_t *common = VIDEO_DEVICE_COMMON(video);

    if (!esp_ptr_in_iram(callback->callback_func)) {
        ESP_EARLY_LOGE(TAG, "callback function is not in IRAM");
        return ESP_ERR_INVALID_ARG;
    }

    common->event_callback = *callback;

    return ESP_OK;
}

/* ------------------------------------------------------------------ */
/*  The single ops table shared by ALL video devices                   */
/* ------------------------------------------------------------------ */

static const struct esp_video_ops s_common_video_ops = {
    .init               = common_video_init,
    .deinit             = common_video_deinit,
    .start              = common_video_start,
    .stop               = common_video_stop,
    .enum_format        = common_video_enum_format,
    .set_format         = common_video_set_format,
    .notify             = common_video_notify,
    .set_ext_ctrl       = common_video_set_ext_ctrl,
    .get_ext_ctrl       = common_video_get_ext_ctrl,
    .query_ext_ctrl     = common_video_query_ext_ctrl,
    .set_sensor_format  = common_video_set_sensor_format,
    .get_sensor_format  = common_video_get_sensor_format,
    .enum_sensor_format = common_video_enum_sensor_format,
    .query_menu         = common_video_query_menu,
    .set_motor_format   = common_video_set_motor_format,
    .get_motor_format   = common_video_get_motor_format,
    .set_parm           = common_video_set_parm,
    .get_parm           = common_video_get_parm,
    .set_selection      = common_video_set_selection,
    .enum_framesizes    = common_video_enum_framesizes,
    .subscribe_event    = common_video_subscribe_event,
    .unsubscribe_event  = common_video_unsubscribe_event,
    .restart            = common_video_restart,
    .set_event_callback = common_video_set_event_callback,
};

/* ------------------------------------------------------------------ */
/*  Device creation                                                    */
/* ------------------------------------------------------------------ */

esp_err_t esp_video_device_common_create(const esp_video_device_common_config_t *config, esp_video_device_common_t **common_ret)
{
    esp_video_device_common_t *common;
    size_t buf_alignment;
    uint32_t caps = V4L2_CAP_VIDEO_CAPTURE | V4L2_CAP_EXT_PIX_FORMAT | V4L2_CAP_STREAMING;
    uint32_t device_caps = caps | V4L2_CAP_DEVICE_CAPS;

    /**
     * This is internal video device function, so using assert to check the parameters
     */
    assert(config);
    assert(common_ret);
    assert(config->name);
    assert(config->intf);
    assert(config->cam.sensor);
    assert(config->mem_caps);

    ESP_RETURN_ON_ERROR(esp_cache_get_alignment(config->mem_caps, &buf_alignment), TAG, "failed to get cache alignment");

    common = heap_caps_calloc(1, sizeof(esp_video_device_common_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!common) {
        return ESP_ERR_NO_MEM;
    }

    common->cam_ctlr_mutex = xSemaphoreCreateMutex();
    if (!common->cam_ctlr_mutex) {
        heap_caps_free(common);
        return ESP_ERR_NO_MEM;
    }

    common->video = esp_video_create(config->name, config->id, &s_common_video_ops, common, caps, device_caps);
    if (!common->video) {
        vSemaphoreDelete(common->cam_ctlr_mutex);
        heap_caps_free(common);
        return ESP_ERR_NO_MEM;
    }

    common->intf = config->intf;
    common->cam = config->cam;
    common->mem_caps = config->mem_caps;
    common->buf_alignment = buf_alignment;
    common->sensor_format = config->cam.sensor->cur_format;
    common->fps_ctrl_mode = resolve_device_fps_ctrl_mode(config->cam.sensor);
    common->use_backup_element = config->use_backup_element;
    common->backup_element = NULL;
    common->priv = config->priv;

    ESP_LOGI(TAG, "video device %s FPS control mode: %s",
             config->name,
             common->fps_ctrl_mode == ESP_VIDEO_FPS_CTRL_HW_SENSOR ? "hardware" : "software skip");

    *common_ret = common;

    return ESP_OK;
}

esp_err_t esp_video_device_common_free(esp_video_device_common_t *common)
{
    assert(common);

    ESP_RETURN_ON_ERROR(esp_video_destroy(common->video), TAG, "failed to destroy video");
    vSemaphoreDelete(common->cam_ctlr_mutex);
    heap_caps_free(common);

    return ESP_OK;
}

esp_err_t esp_video_device_common_get_priv(const char *name, void **priv)
{
    esp_video_device_common_t *common;
    struct esp_video *video;

    assert(name);
    assert(priv);

    video = esp_video_device_get_object(name);
    ESP_RETURN_ON_FALSE(video, ESP_ERR_INVALID_ARG, TAG, "video is NULL");

    common = VIDEO_PRIV_DATA(esp_video_device_common_t *, video);
    *priv = common->priv;

    return ESP_OK;
}

esp_err_t esp_video_device_common_get_video_cam(const char *name, esp_video_cam_t *sensor)
{
    esp_video_device_common_t *common;
    struct esp_video *video;

    assert(name);
    assert(sensor);

    video = esp_video_device_get_object(name);
    ESP_RETURN_ON_FALSE(video, ESP_ERR_INVALID_ARG, TAG, "video is NULL");

    common = VIDEO_PRIV_DATA(esp_video_device_common_t *, video);
    *sensor = common->cam;

    return ESP_OK;
}
