/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: ESPRESSIF MIT
 */

#pragma once

#include "esp_video.h"
#include "esp_video_cam.h"
#include "esp_video_internal.h"
#include "esp_cam_ctlr.h"
#include "hal/cam_ctlr_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Parameters filled by start_init_config for common to configure the video buffer.
 */
typedef struct esp_video_device_common_init_data {
    uint32_t v4l2_format;   /*!< Output pixel format. 0 = common converts from sensor format */
    uint32_t sizeimage;     /*!< Buffer size hint.    0 = auto-calculate from w*h*bpp */
} esp_video_device_common_init_data_t;

/**
 * @brief Common video device structure
 */
struct esp_video_device_common;

/**
 * @brief Device-specific interface hooks.
 */
typedef struct esp_video_device_intf {
    esp_err_t (*init)(struct esp_video_device_common *common);

    /**
     * Validate sensor_fmt (the format being applied, not necessarily
     * common->sensor_format yet) and fill config for the video buffer.
     * Must not mutate common or adapter committed state; failures leave
     * the device unchanged. Applied state is written by commit_init_config.
     */
    esp_err_t (*start_init_config)(struct esp_video_device_common *common,
                                   const esp_cam_sensor_format_t *sensor_fmt,
                                   esp_video_device_common_init_data_t *config);

    /**
     * Commit adapter-private format state after common has accepted the
     * prepared update (buffer config and in_color). Must not fail if
     * start_init_config already succeeded for the same sensor_fmt.
     * NULL → adapter has no private format state to commit.
     */
    void (*commit_init_config)(struct esp_video_device_common *common,
                               const esp_cam_sensor_format_t *sensor_fmt,
                               const esp_video_device_common_init_data_t *config);

    esp_err_t (*deinit)(struct esp_video_device_common *common);
    esp_err_t (*start)(struct esp_video_device_common *common, esp_cam_ctlr_handle_t *cam_ctrl_handle_ret);
    esp_err_t (*stop)(struct esp_video_device_common *common);

    esp_err_t (*enum_format)(struct esp_video_device_common *common, uint32_t index, uint32_t *pixel_format);

    /**
     * Called by common_video_set_format AFTER resolution check passes.
     * Device validates pixelformat and does extra config (e.g. ISP, sizeimage).
     * Return ESP_OK to accept, error to reject.
     * NULL → common uses default pixelformat check.
     */
    esp_err_t (*check_set_format)(struct esp_video_device_common *common, const struct v4l2_format *format);

    esp_err_t (*reprocess)(struct esp_video_device_common *common, uint8_t *src, size_t src_size, uint8_t *dst, size_t dst_size, size_t *dst_out_size);

    /**
     * Called by common on_get_new_trans BEFORE fetching the next queued buffer.
     * Device can perform per-frame preparation (e.g. swap_byte_start).
     * NULL → no preparation. Must be IRAM-safe.
     */
    void (*prepare_on_get_new_trans)(struct esp_video_device_common *common);

    esp_err_t (*set_selection)(struct esp_video_device_common *common, struct v4l2_selection *selection);

    /**
     * Called by common_video_enum_framesizes AFTER index==0 check.
     * Device validates pixel_format (e.g. CSI checks supported output formats).
     * NULL → common checks pixel_format == current format.
     */
    esp_err_t (*check_enum_framesizes)(struct esp_video_device_common *common, struct v4l2_frmsizeenum *frmsize);

    esp_err_t (*subscribe_event)(struct esp_video_device_common *common, struct v4l2_event_subscription *sub);

    esp_err_t (*unsubscribe_event)(struct esp_video_device_common *common, struct v4l2_event_subscription *sub);

    esp_err_t (*restart)(struct esp_video_device_common *common, bool restart_sensor);
} esp_video_device_intf_t;

/**
 * @brief Configuration structure for esp_video_device_common_create.
 */
typedef struct esp_video_device_common_config {
    const char *name;                               /*!< Device name */
    uint8_t id;                                     /*!< Device ID */
    void *priv;                                     /*!< Private data pointer to device-specific structure, device-specific structure will be allocated by the caller and will be passed to esp_video_device_common_create and esp_video_device_common_free */
    const esp_video_device_intf_t *intf;            /*!< Device interface pointer */
    esp_video_cam_t cam;                            /*!< Video camera device */
    uint32_t mem_caps;                              /*!< Memory capabilities */
    bool use_backup_element;                        /*!< true: when no queued buffer, reuse last element instead of failing */
} esp_video_device_common_config_t;

#if CONFIG_ESP_VIDEO_FPS_CTRL_HARDWARE || CONFIG_ESP_VIDEO_FPS_CTRL_AUTO
#define ESP_VIDEO_FPS_CTRL_HW_ENABLED 1
#else
#define ESP_VIDEO_FPS_CTRL_HW_ENABLED 0
#endif

#if CONFIG_ESP_VIDEO_FPS_CTRL_SOFTWARE_SKIP || CONFIG_ESP_VIDEO_FPS_CTRL_AUTO
#define ESP_VIDEO_FPS_CTRL_SW_ENABLED 1
#else
#define ESP_VIDEO_FPS_CTRL_SW_ENABLED 0
#endif

/**
 * @brief Per-device frame rate control mode bound at device creation.
 */
typedef enum {
    ESP_VIDEO_FPS_CTRL_SW_SKIP = 0,                 /*!< Software frame skip (delivery rate only) */
    ESP_VIDEO_FPS_CTRL_HW_SENSOR = 1,               /*!< Hardware sensor ESP_CAM_SENSOR_FPS (e.g. VTS) */
} esp_video_fps_ctrl_mode_t;

/**
 * @brief Monotonic per-source hardware FPS notification counters.
 *
 * Each source bumps its own counter under video->mutex so concurrent app,
 * AGC (IPA), and stale (failed S_PARM) notifications never overwrite one
 * another.
 */
typedef struct esp_video_hw_fps_seq {
    uint32_t ipa;                                   /*!< Bumped on AGC-requested hardware VIDIOC_S_PARM */
    uint32_t app;                                   /*!< Bumped on application hardware VIDIOC_S_PARM */
    uint32_t stale;                                 /*!< Bumped when a failed hardware VIDIOC_S_PARM may have altered VTS */
} esp_video_hw_fps_seq_t;

/**
 * @brief Common device structure — MUST be first member of every device struct.
 */
typedef struct esp_video_device_common {
    const esp_video_device_intf_t *intf;            /*!< Device interface pointer */
    esp_video_cam_t cam;                            /*!< Video camera device */
    uint32_t mem_caps;                              /*!< Memory capabilities */
    size_t buf_alignment;                           /*!< Buffer alignment */
    const esp_cam_sensor_format_t *sensor_format;   /*!< Sensor format */
    esp_video_fps_ctrl_mode_t fps_ctrl_mode;        /*!< Active FPS control mode bound at device creation */
    uint32_t format_gen;                            /*!< Bumped after a successful S_SENSOR_FMT on this device */
    esp_video_hw_fps_seq_t hw_fps_seq;              /*!< Per-source hardware FPS counters updated under video->mutex */
    cam_ctlr_color_t in_color;                      /*!< Input color */

    bool use_backup_element;                        /*!< true: when no queued buffer, reuse last element instead of failing */
    struct esp_video_buffer_element *backup_element;    /*!< Runtime: current backup element (managed by common callbacks) */

    esp_cam_ctlr_handle_t cam_ctrl_handle;          /*!< Camera controller handle */
    bool is_event_subscribed;                       /*!< true: event is subscribed */
    SemaphoreHandle_t cam_ctlr_mutex;               /*!< Semaphore to wait for restart */

    struct v4l2_event_callback event_callback;      /*!< Event callback */

    struct esp_video *video;                        /*!< Pointer to the esp_video instance */
    void *priv;                                     /*!< Private data pointer to device-specific structure, device-specific structure will be allocated by the caller and will be passed to esp_video_device_common_create and esp_video_device_common_free */
} esp_video_device_common_t;

#define VIDEO_DEVICE_COMMON(video)                      VIDEO_PRIV_DATA(esp_video_device_common_t *, video)
#define VIDEO_DEVICE_CAM(video)                         (&VIDEO_DEVICE_COMMON(video)->cam)

/**
 * @brief Create a common video device
 *
 * @param config Configuration structure for esp_video_device_common_create
 * @param common_ret Pointer to the common video device
 *
 * @return
 *      - ESP_OK on success
 *      - Others if failed
 */
esp_err_t esp_video_device_common_create(const esp_video_device_common_config_t *config, esp_video_device_common_t **common_ret);

/**
 * @brief Free a common video device
 *
 * @param common Pointer to the common video device
 *
 * @return
 *      - ESP_OK on success
 *      - Others if failed
 */
esp_err_t esp_video_device_common_free(esp_video_device_common_t *common);


/**
 * @brief Get the private data pointer from the common video device
 *
 * @param name Device name
 * @param priv Pointer to the private data pointer
 *
 * @return
 *      - ESP_OK on success
 *      - Others if failed
 */
esp_err_t esp_video_device_common_get_priv(const char *name, void **priv);

/**
 * @brief Get the camera sensor from the common video device
 *
 * @param name Device name
 * @param sensor Pointer to the video camera device
 *
 * @return
 *      - ESP_OK on success
 *      - Others if failed
 */
esp_err_t esp_video_device_common_get_video_cam(const char *name, esp_video_cam_t *sensor);

/**
 * @brief Callback function for the transport finished event
 *
 * @param handle Handle to the transport
 * @param trans Transport structure
 * @param user_data User data
 *
 * @return
 *      - true if the transport is finished
 *      - false if the transport is not finished
 */
bool esp_video_device_common_on_trans_finished(esp_cam_ctlr_handle_t handle,
        esp_cam_ctlr_trans_t *trans, void *user_data);

/**
 * @brief Callback function for the new transport event
 *
 * @param handle Handle to the transport
 * @param trans Transport structure
 * @param user_data User data
 *
 * @return
 *      - true if the new transport is queued
 *      - false if the new transport is not queued
 */
bool esp_video_device_common_on_get_new_trans(esp_cam_ctlr_handle_t handle,
        esp_cam_ctlr_trans_t *trans, void *user_data);

/**
 * Query extended control information for video device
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
esp_err_t esp_video_device_common_query_ext_ctrl(const struct v4l2_query_ext_ctrl *qctrl_table, int qctrl_table_size, struct v4l2_query_ext_ctrl *qctrl);

#ifdef __cplusplus
}
#endif
