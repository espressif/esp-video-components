/*
 * SPDX-FileCopyrightText: 2024-2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: ESPRESSIF MIT
 */

#pragma once

#include <stdint.h>
#include <string.h>
#include "esp_err.h"
#include "esp_ipa.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief ISP initialization configuration
 */
typedef struct esp_video_isp_config {
    const char *isp_dev;                /*!< ISP video device name */
    const char *cam_dev;                /*!< Camera interface video device name, such as "/dev/video0"(MIPI-CSI) */
    const esp_ipa_config_t *ipa_config; /*!< IPA configuration */
} esp_video_isp_config_t;

/**
 * @brief Initialize and start ISP system module.
 *
 * @param config ISP configuration
 *
 * @return
 *      - ESP_OK on success
 *      - Others if failed
 */
esp_err_t esp_video_isp_pipeline_init(const esp_video_isp_config_t *config);

/**
 * @brief Deinitialize ISP system module.
 *
 * @param None
 *
 * @return
 *      - ESP_OK on success
 *      - Others if failed
 */
esp_err_t esp_video_isp_pipeline_deinit(void);

/**
 * @brief Check if ISP pipeline is initialized.
 *
 * @return
 *      - true if ISP pipeline is initialized
 *      - false if ISP pipeline is not initialized
 */
bool esp_video_isp_pipeline_is_initialized(void);

struct esp_video;

/**
 * @brief Publish a hardware FPS change from VIDIOC_S_PARM.
 *
 * Call after a successful sensor ESP_CAM_SENSOR_FPS write. The notify is stored
 * on @p video and does not read ISP state, so it stays valid while another
 * camera's pipeline is deinitialized. The ISP task and get_sensor_ae() consume
 * the bound camera under the ISP lock so cur_fps, exposure limits, and clamped
 * cur_exposure stay one coherent snapshot before the next AGC process. A notify
 * captured for a previous ISP instance is not applied after re-init; the new
 * instance reads the current format and G_PARM.
 *
 * The unlocked form takes @p video->mutex. VIDIOC_S_PARM holds that mutex
 * across the sensor write and must use the locked form.
 *
 * @param video  Camera video device that accepted the FPS write
 * @param hw_fps Hardware sensor output FPS (not software-skip delivery FPS)
 */
void esp_video_isp_pipeline_notify_hw_fps_changed(struct esp_video *video, uint32_t hw_fps);

/**
 * @brief Publish a hardware FPS change while the caller holds @p video->mutex.
 */
void esp_video_isp_pipeline_notify_hw_fps_changed_locked(struct esp_video *video, uint32_t hw_fps);

/**
 * @brief Invalidate the bound ISP FPS / exposure snapshot after a failed S_PARM.
 *
 * Call when ESP_CAM_SENSOR_FPS write fails but VTS may have changed or become
 * unknown. S_PARM still returns the driver error. The notify is stored on
 * @p video without reading ISP state. The next consume of the bound camera
 * reads the live exposure window back.
 *
 * @param video Camera video device whose FPS write failed
 */
void esp_video_isp_pipeline_notify_hw_timing_stale(struct esp_video *video);

/**
 * @brief Publish a stale hardware timing notify while the caller holds @p video->mutex.
 */
void esp_video_isp_pipeline_notify_hw_timing_stale_locked(struct esp_video *video);

/**
 * @brief Bump this camera's sensor-format generation after VIDIOC_S_SENSOR_FMT.
 *
 * Safe when the ISP pipeline is not initialized. The ISP consumes the bump only
 * when @p video is the bound camera. The next AE query or ISP process then
 * reads that device back; apps still stop the stream and release buffers
 * before changing the format.
 *
 * @param video Camera video device whose sensor format was set
 */
void esp_video_isp_pipeline_notify_sensor_format_changed(struct esp_video *video);

/**
 * @brief Number of AGC slow-shutter rematch ioctls issued by the ISP pipeline.
 *
 * POSIX tests use this to observe a rematch that does not change the public
 * AE exposure window, for example a DVP format notify that must not touch CSI.
 */
uint32_t esp_video_isp_pipeline_get_slow_shutter_reset_count(void);

/**
 * @brief Clear the slow-shutter rematch counter.
 */
void esp_video_isp_pipeline_clear_slow_shutter_reset_count(void);

/**
 * @brief Current ISP sensor FPS after consuming a pending hardware notify.
 *
 * POSIX tests use this to tell unknown VTS timing (`cur_fps == 0`) apart from
 * an unsupported hardware FPS control that falls back to mode FPS.
 */
uint32_t esp_video_isp_pipeline_get_sensor_cur_fps(void);

#if (CONFIG_ESP_VIDEO_FPS_CTRL_HARDWARE || CONFIG_ESP_VIDEO_FPS_CTRL_AUTO) && CONFIG_ESP_VIDEO_TEST_HOOKS
/**
 * @brief Arm a stall between AGC VIDIOC_S_PARM and the following sensor readback.
 *
 * POSIX tests use this to submit an app S_PARM on another FD while AGC still
 * holds the ISP lock. Production code must not call these helpers.
 * Implemented only when hardware FPS control (HARDWARE or AUTO) and
 * CONFIG_ESP_VIDEO_TEST_HOOKS are enabled.
 */
void esp_video_isp_pipeline_test_arm_ipa_sparm_stall(void);

/**
 * @brief Wait until AGC has returned from S_PARM and entered the stall.
 *
 * @return true if the stall was reached before @p timeout_ms elapsed
 */
bool esp_video_isp_pipeline_test_wait_ipa_sparm_stall(uint32_t timeout_ms);

/**
 * @brief Release a stall armed by esp_video_isp_pipeline_test_arm_ipa_sparm_stall().
 */
void esp_video_isp_pipeline_test_release_ipa_sparm_stall(void);

/**
 * @brief Arm a stall while publishing a hardware FPS notify under video->mutex.
 *
 * POSIX tests use this to hold the notify inside video->mutex before the
 * per-source hardware FPS counter is bumped.
 * Production code must not call these helpers.
 * Implemented only when hardware FPS control (HARDWARE or AUTO) and
 * CONFIG_ESP_VIDEO_TEST_HOOKS are enabled.
 */
void esp_video_isp_pipeline_test_arm_hw_fps_publish_stall(void);

/**
 * @brief Wait until a hardware FPS notify has entered the publish stall.
 *
 * @return true if the stall was reached before @p timeout_ms elapsed
 */
bool esp_video_isp_pipeline_test_wait_hw_fps_publish_stall(uint32_t timeout_ms);

/**
 * @brief Release a stall armed by esp_video_isp_pipeline_test_arm_hw_fps_publish_stall().
 */
void esp_video_isp_pipeline_test_release_hw_fps_publish_stall(void);

/**
 * @brief Wait until a hardware FPS snapshot is blocked on the camera mutex.
 *
 * POSIX tests use this after releasing AGC while an app publish stall still
 * holds the camera mutex. The wait only polls an atomic flag.
 * Implemented only when hardware FPS control (HARDWARE or AUTO) and
 * CONFIG_ESP_VIDEO_TEST_HOOKS are enabled.
 *
 * @return true if a snapshot wait was observed before @p timeout_ms elapsed
 */
bool esp_video_isp_pipeline_test_wait_hw_fps_snapshot_waiting(uint32_t timeout_ms);

/**
 * @brief Stall AGC after a successful sensor FPS write and before IPA publish.
 *
 * POSIX tests arm this to insert an app S_PARM in that window.
 * Implemented only when hardware FPS control (HARDWARE or AUTO) and
 * CONFIG_ESP_VIDEO_TEST_HOOKS are enabled.
 */
void esp_video_isp_pipeline_test_stall_after_ipa_hw_write(void);
void esp_video_isp_pipeline_test_arm_ipa_hw_write_stall(void);
bool esp_video_isp_pipeline_test_wait_ipa_hw_write_stall(uint32_t timeout_ms);
void esp_video_isp_pipeline_test_release_ipa_hw_write_stall(void);
#endif /* (CONFIG_ESP_VIDEO_FPS_CTRL_HARDWARE || CONFIG_ESP_VIDEO_FPS_CTRL_AUTO) && CONFIG_ESP_VIDEO_TEST_HOOKS */

#ifdef __cplusplus
}
#endif
