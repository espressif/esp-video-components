/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdio.h>
#include <stdlib.h>
#include <inttypes.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/mman.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "unity.h"
#include "sdkconfig.h"

#include "example_video_common.h"
#include "esp_cam_sensor.h"
#include "esp_video_device.h"
#include "esp_video_device_common.h"
#include "esp_video_ioctl.h"
#include "esp_video_isp_pipeline.h"
#include "esp_video_isp_ioctl.h"
#include "esp_video_pipeline_isp.h"
#include "linux/videodev2.h"
#if CONFIG_CAMERA_SC2336_TEST_HOOKS
#include "sc2336.h"
#endif

#if CONFIG_ESP_VIDEO_ENABLE_ISP_PIPELINE_CONTROLLER && CONFIG_ESP_VIDEO_ENABLE_MIPI_CSI_VIDEO_DEVICE

/**
 * Set to 1 to print dumped ISP statistics (AE luminance grid, AWB, etc.).
 * Default is off to keep CI/log output quiet.
 */
#ifndef TEST_ISP_PIPELINE_DUMP_STATS_PRINT
#define TEST_ISP_PIPELINE_DUMP_STATS_PRINT  0
#endif

#define TEST_APP_VIDEO_DEVICE           EXAMPLE_CAM_DEV_PATH
#define TEST_ISP_STATS_QUEUE_SIZE       4
#define TEST_ISP_STATS_DUMP_COUNT       30
#define TEST_ISP_STATS_DUMP_TIMEOUT_MS  1000
#define TEST_VIDEO_BUFFER_COUNT         3
#define TEST_IPA_LUMA_WAIT_MS           8000
#define TEST_IPA_LUMA_POLL_MS           1000

void setUp(void);

#if TEST_ISP_PIPELINE_DUMP_STATS_PRINT
static void print_isp_stats(const esp_video_isp_stats_t *stats)
{
    printf("ISP stats seq=%" PRIu64 " flags=0x%" PRIx32 "\n", stats->seq, stats->flags);

    if (stats->flags & ESP_VIDEO_ISP_STATS_FLAG_AE) {
        const isp_ae_result_t *ae = &stats->ae.ae_result;

        printf("AE luminance:\n");
        for (int i = 0; i < ISP_AE_BLOCK_X_NUM; i++) {
            char print_buf[ISP_AE_BLOCK_Y_NUM * 6];
            uint32_t offset = 0;

            for (int j = 0; j < ISP_AE_BLOCK_Y_NUM; j++) {
                int ret = snprintf(print_buf + offset, sizeof(print_buf) - offset,
                                   " %3d", ae->luminance[i][j]);
                if (ret > 0) {
                    offset += ret;
                }
            }
            printf("  [%s ]\n", print_buf);
        }
    }

    if (stats->flags & ESP_VIDEO_ISP_STATS_FLAG_AWB) {
        const isp_awb_stat_result_t *awb = &stats->awb.awb_result;

        printf("AWB white_patch_num=%" PRIu32 " sum_r=%" PRIu32 " sum_g=%" PRIu32 " sum_b=%" PRIu32 "\n",
               awb->white_patch_num, awb->sum_r, awb->sum_g, awb->sum_b);
    }

    if (stats->flags & ESP_VIDEO_ISP_STATS_FLAG_HIST) {
        printf("HIST:");
        for (int i = 0; i < ISP_HIST_SEGMENT_NUMS; i++) {
            printf(" %u", (unsigned)stats->hist.hist_result.hist_value[i]);
        }
        printf("\n");
    }

    if (stats->flags & ESP_VIDEO_ISP_STATS_FLAG_AF) {
        printf("AF:\n");
        for (int i = 0; i < ISP_AF_WINDOW_NUM; i++) {
            printf("  win[%d] definition=%d luminance=%d\n",
                   i, stats->af.af_result.definition[i], stats->af.af_result.luminance[i]);
        }
    }
}
#endif /* TEST_ISP_PIPELINE_DUMP_STATS_PRINT */

TEST_CASE("ISP pipeline AGC set/get", "[video][isp_pipeline]")
{
    esp_video_isp_pipeline_agc_status_t status;

    setUp();

    TEST_ESP_OK(example_video_init());

    TEST_ESP_OK(esp_video_isp_pipeline_get_agc_status(&status));
    TEST_ASSERT_EQUAL_INT(ESP_VIDEO_ISP_PIPELINE_AGC_ENABLE, status);

    TEST_ESP_OK(esp_video_isp_pipeline_set_agc_status(ESP_VIDEO_ISP_PIPELINE_AGC_DISABLE));
    TEST_ESP_OK(esp_video_isp_pipeline_get_agc_status(&status));
    TEST_ASSERT_EQUAL_INT(ESP_VIDEO_ISP_PIPELINE_AGC_DISABLE, status);

    TEST_ESP_OK(esp_video_isp_pipeline_set_agc_status(ESP_VIDEO_ISP_PIPELINE_AGC_ENABLE));
    TEST_ESP_OK(esp_video_isp_pipeline_get_agc_status(&status));
    TEST_ASSERT_EQUAL_INT(ESP_VIDEO_ISP_PIPELINE_AGC_ENABLE, status);

    TEST_ESP_OK(example_video_deinit());
}

TEST_CASE("ISP pipeline dump stats after MIPI-CSI stream on", "[video][isp_pipeline]")
{
    int fd;
    int ret;
    int type;
    int dump_ok_count = 0;
    struct v4l2_buffer buf;
    struct v4l2_requestbuffers req;
    esp_video_isp_stats_t stats;
    uint64_t last_seq = 0;
    bool has_last_seq = false;

    setUp();

    TEST_ESP_OK(example_video_init());

    fd = open(TEST_APP_VIDEO_DEVICE, O_RDWR);
    TEST_ASSERT_GREATER_OR_EQUAL(0, fd);

    memset(&req, 0, sizeof(req));
    req.type   = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    req.memory = V4L2_MEMORY_MMAP;
    req.count  = TEST_VIDEO_BUFFER_COUNT;
    ret = ioctl(fd, VIDIOC_REQBUFS, &req);
    TEST_ESP_OK(ret);

    for (int i = 0; i < TEST_VIDEO_BUFFER_COUNT; i++) {
        memset(&buf, 0, sizeof(buf));
        buf.type   = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        buf.memory = V4L2_MEMORY_MMAP;
        buf.index  = i;
        ret = ioctl(fd, VIDIOC_QUERYBUF, &buf);
        TEST_ESP_OK(ret);

        ret = ioctl(fd, VIDIOC_QBUF, &buf);
        TEST_ESP_OK(ret);
    }

    type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    ret = ioctl(fd, VIDIOC_STREAMON, &type);
    TEST_ESP_OK(ret);

    TEST_ESP_OK(esp_video_isp_pipeline_start_dump_stats(TEST_ISP_STATS_QUEUE_SIZE));
    /* start twice should fail */
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, esp_video_isp_pipeline_start_dump_stats(TEST_ISP_STATS_QUEUE_SIZE));

    for (int i = 0; i < TEST_ISP_STATS_DUMP_COUNT; i++) {
        memset(&buf, 0, sizeof(buf));
        buf.type   = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        buf.memory = V4L2_MEMORY_MMAP;
        ret = ioctl(fd, VIDIOC_DQBUF, &buf);
        TEST_ESP_OK(ret);

        memset(&stats, 0, sizeof(stats));
        ret = esp_video_isp_pipeline_dump_stats(&stats, TEST_ISP_STATS_DUMP_TIMEOUT_MS);
        if (ret == ESP_OK) {
            dump_ok_count++;
            TEST_ASSERT_NOT_EQUAL(0, stats.flags);

            if (has_last_seq) {
                TEST_ASSERT_GREATER_THAN_UINT64(last_seq, stats.seq);
            }
            last_seq = stats.seq;
            has_last_seq = true;

#if TEST_ISP_PIPELINE_DUMP_STATS_PRINT
            print_isp_stats(&stats);
#endif
        } else {
            TEST_ASSERT_EQUAL(ESP_ERR_TIMEOUT, ret);
        }

        ret = ioctl(fd, VIDIOC_QBUF, &buf);
        TEST_ESP_OK(ret);
    }

    TEST_ASSERT_GREATER_THAN(0, dump_ok_count);

    TEST_ESP_OK(esp_video_isp_pipeline_stop_dump_stats());
    /* stop twice should fail */
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, esp_video_isp_pipeline_stop_dump_stats());

    type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    ret = ioctl(fd, VIDIOC_STREAMOFF, &type);
    TEST_ESP_OK(ret);

    close(fd);

    TEST_ESP_OK(example_video_deinit());
}

TEST_CASE("ISP pipeline dump stats invalid args", "[video][isp_pipeline]")
{
    esp_video_isp_stats_t stats;

    setUp();

    TEST_ESP_OK(example_video_init());

    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, esp_video_isp_pipeline_start_dump_stats(0));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, esp_video_isp_pipeline_stop_dump_stats());
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, esp_video_isp_pipeline_dump_stats(&stats, 10));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, esp_video_isp_pipeline_dump_stats(NULL, 10));

    TEST_ESP_OK(esp_video_isp_pipeline_start_dump_stats(2));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, esp_video_isp_pipeline_dump_stats(NULL, 10));
    TEST_ESP_OK(esp_video_isp_pipeline_stop_dump_stats());

    TEST_ESP_OK(example_video_deinit());
}

TEST_CASE("ISP pipeline set/get AGC status", "[video][isp_pipeline]")
{
    esp_video_isp_pipeline_agc_status_t status;

    setUp();

    TEST_ESP_OK(example_video_init());
    TEST_ASSERT_TRUE(esp_video_isp_pipeline_is_initialized());

    /* Initial AGC status should be enabled */
    TEST_ESP_OK(esp_video_isp_pipeline_get_agc_status(&status));
    TEST_ASSERT_EQUAL_INT(ESP_VIDEO_ISP_PIPELINE_AGC_ENABLE, status);

    /* Disable AGC and verify */
    TEST_ESP_OK(esp_video_isp_pipeline_set_agc_status(ESP_VIDEO_ISP_PIPELINE_AGC_DISABLE));
    TEST_ESP_OK(esp_video_isp_pipeline_get_agc_status(&status));
    TEST_ASSERT_EQUAL_INT(ESP_VIDEO_ISP_PIPELINE_AGC_DISABLE, status);

    /* Enable AGC and verify */
    TEST_ESP_OK(esp_video_isp_pipeline_set_agc_status(ESP_VIDEO_ISP_PIPELINE_AGC_ENABLE));
    TEST_ESP_OK(esp_video_isp_pipeline_get_agc_status(&status));
    TEST_ASSERT_EQUAL_INT(ESP_VIDEO_ISP_PIPELINE_AGC_ENABLE, status);

    /* Invalid argument */
    TEST_ESP_ERR(ESP_ERR_INVALID_ARG, esp_video_isp_pipeline_get_agc_status(NULL));

    TEST_ESP_OK(example_video_deinit());
}

TEST_CASE("ISP pipeline set/get AGC max/min exposure", "[video][isp_pipeline]")
{
    uint32_t min_us;
    uint32_t max_us;
    uint32_t value;

    setUp();

    TEST_ESP_OK(example_video_init());
    TEST_ASSERT_TRUE(esp_video_isp_pipeline_is_initialized());

    TEST_ESP_OK(esp_video_isp_pipeline_get_agc_max_exposure(&max_us));
    TEST_ESP_OK(esp_video_isp_pipeline_get_agc_min_exposure(&min_us));
    TEST_ASSERT_GREATER_OR_EQUAL(min_us, max_us);

    /* Set may align down to exposure step; use aligned values for round-trip checks */
    TEST_ESP_OK(esp_video_isp_pipeline_set_agc_max_exposure(max_us));
    TEST_ESP_OK(esp_video_isp_pipeline_get_agc_max_exposure(&max_us));
    TEST_ESP_OK(esp_video_isp_pipeline_set_agc_max_exposure(max_us));
    TEST_ESP_OK(esp_video_isp_pipeline_get_agc_max_exposure(&value));
    TEST_ASSERT_EQUAL_UINT32(max_us, value);

    TEST_ESP_OK(esp_video_isp_pipeline_set_agc_min_exposure(min_us));
    TEST_ESP_OK(esp_video_isp_pipeline_get_agc_min_exposure(&min_us));
    TEST_ESP_OK(esp_video_isp_pipeline_set_agc_min_exposure(min_us));
    TEST_ESP_OK(esp_video_isp_pipeline_get_agc_min_exposure(&value));
    TEST_ASSERT_EQUAL_UINT32(min_us, value);

    /* Narrow the max exposure to the current min and restore */
    TEST_ESP_OK(esp_video_isp_pipeline_set_agc_max_exposure(min_us));
    TEST_ESP_OK(esp_video_isp_pipeline_get_agc_max_exposure(&value));
    TEST_ASSERT_EQUAL_UINT32(min_us, value);

    TEST_ESP_OK(esp_video_isp_pipeline_set_agc_max_exposure(max_us));
    TEST_ESP_OK(esp_video_isp_pipeline_get_agc_max_exposure(&value));
    TEST_ASSERT_EQUAL_UINT32(max_us, value);

    /* Out of range values should fail */
    TEST_ESP_ERR(ESP_ERR_INVALID_ARG, esp_video_isp_pipeline_set_agc_max_exposure(UINT32_MAX));
    TEST_ESP_ERR(ESP_ERR_INVALID_ARG, esp_video_isp_pipeline_set_agc_min_exposure(UINT32_MAX));
    if (min_us > 0) {
        TEST_ESP_ERR(ESP_ERR_INVALID_ARG, esp_video_isp_pipeline_set_agc_max_exposure(0));
    }

    /* Invalid argument */
    TEST_ESP_ERR(ESP_ERR_INVALID_ARG, esp_video_isp_pipeline_get_agc_max_exposure(NULL));
    TEST_ESP_ERR(ESP_ERR_INVALID_ARG, esp_video_isp_pipeline_get_agc_min_exposure(NULL));

    TEST_ESP_OK(example_video_deinit());
}

TEST_CASE("ISP pipeline get IPA environment variables after stream on", "[video][isp_pipeline]")
{
    int fd;
    int ret;
    int type;
    int32_t ct;
    float env_luma_avg;
    struct v4l2_buffer buf;
    struct v4l2_requestbuffers req;

    setUp();

    TEST_ESP_OK(example_video_init());
    TEST_ASSERT_TRUE(esp_video_isp_pipeline_is_initialized());

    fd = open(TEST_APP_VIDEO_DEVICE, O_RDWR);
    TEST_ASSERT_GREATER_OR_EQUAL(0, fd);

    memset(&req, 0, sizeof(req));
    req.type   = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    req.memory = V4L2_MEMORY_MMAP;
    req.count  = TEST_VIDEO_BUFFER_COUNT;
    ret = ioctl(fd, VIDIOC_REQBUFS, &req);
    TEST_ESP_OK(ret);

    for (int i = 0; i < TEST_VIDEO_BUFFER_COUNT; i++) {
        memset(&buf, 0, sizeof(buf));
        buf.type   = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        buf.memory = V4L2_MEMORY_MMAP;
        buf.index  = i;
        ret = ioctl(fd, VIDIOC_QUERYBUF, &buf);
        TEST_ESP_OK(ret);

        ret = ioctl(fd, VIDIOC_QBUF, &buf);
        TEST_ESP_OK(ret);
    }

    type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    ret = ioctl(fd, VIDIOC_STREAMON, &type);
    TEST_ESP_OK(ret);

    vTaskDelay(pdMS_TO_TICKS(1000));

    TEST_ESP_OK(esp_video_isp_pipeline_get_env_int32("ct", &ct));
    TEST_ESP_OK(esp_video_isp_pipeline_get_env_float("env.luma.avg", &env_luma_avg));
    printf("IPA env: ct=%" PRId32 ", env.luma.avg=%f\n", ct, env_luma_avg);

    /* Non-existent variable should fail */
    TEST_ESP_ERR(ESP_ERR_NOT_FOUND, esp_video_isp_pipeline_get_env_int32("ct_not_exist", &ct));
    TEST_ESP_ERR(ESP_ERR_NOT_FOUND, esp_video_isp_pipeline_get_env_float("env.luma.avg_not_exist", &env_luma_avg));
    TEST_ESP_ERR(ESP_ERR_INVALID_ARG, esp_video_isp_pipeline_get_env_int32(NULL, &ct));
    TEST_ESP_ERR(ESP_ERR_INVALID_ARG, esp_video_isp_pipeline_get_env_float("env.luma.avg", NULL));

    type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    ret = ioctl(fd, VIDIOC_STREAMOFF, &type);
    TEST_ESP_OK(ret);

    close(fd);

    TEST_ESP_OK(example_video_deinit());
}

static int test_stream_on(int *out_fd)
{
    int fd;
    int ret;
    int type;
    struct v4l2_buffer buf;
    struct v4l2_requestbuffers req;

    fd = open(TEST_APP_VIDEO_DEVICE, O_RDWR);
    TEST_ASSERT_GREATER_OR_EQUAL(0, fd);

    memset(&req, 0, sizeof(req));
    req.type   = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    req.memory = V4L2_MEMORY_MMAP;
    req.count  = TEST_VIDEO_BUFFER_COUNT;
    ret = ioctl(fd, VIDIOC_REQBUFS, &req);
    TEST_ESP_OK(ret);

    for (int i = 0; i < TEST_VIDEO_BUFFER_COUNT; i++) {
        memset(&buf, 0, sizeof(buf));
        buf.type   = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        buf.memory = V4L2_MEMORY_MMAP;
        buf.index  = i;
        ret = ioctl(fd, VIDIOC_QUERYBUF, &buf);
        TEST_ESP_OK(ret);

        ret = ioctl(fd, VIDIOC_QBUF, &buf);
        TEST_ESP_OK(ret);
    }

    type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    ret = ioctl(fd, VIDIOC_STREAMON, &type);
    TEST_ESP_OK(ret);

    *out_fd = fd;
    return fd;
}

static void test_stream_off(int fd)
{
    int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    int ret = ioctl(fd, VIDIOC_STREAMOFF, &type);
    TEST_ESP_OK(ret);
    close(fd);
}

static const esp_ipa_config_t *find_ipa_config_by_description(const char *sensor_name, const char *description)
{
    for (int i = 0; ; i++) {
        const esp_ipa_config_t *cfg = esp_video_isp_pipeline_enum_ipa_configs(sensor_name, i);

        if (!cfg) {
            break;
        }
        if (cfg->description && !strcmp(cfg->description, description)) {
            return cfg;
        }
    }

    return NULL;
}

static float wait_env_luma(const char *prompt, uint32_t wait_ms)
{
    float luma = 0;
    uint32_t elapsed = 0;

    printf(">>> %s\n", prompt);
    fflush(stdout);

    while (elapsed < wait_ms) {
        vTaskDelay(pdMS_TO_TICKS(TEST_IPA_LUMA_POLL_MS));
        elapsed += TEST_IPA_LUMA_POLL_MS;
        TEST_ESP_OK(esp_video_isp_pipeline_get_env_float("env.luma.avg", &luma));
        printf("    env.luma.avg=%f (%" PRIu32 " ms)\n", luma, elapsed);
        fflush(stdout);
    }

    return luma;
}

TEST_CASE("ISP pipeline switch IPA JSON by environment luma", "[video][isp_pipeline]")
{
    int fd;
    float luma_before;
    float luma_dark;
    float luma_bright;
    const esp_ipa_config_t *bright_cfg;
    const esp_ipa_config_t *dark_cfg;

    setUp();

    TEST_ESP_OK(example_video_init());
    TEST_ASSERT_TRUE(esp_video_isp_pipeline_is_initialized());

    TEST_ESP_ERR(ESP_ERR_INVALID_ARG, esp_video_isp_pipeline_set_ipa_config(NULL));
    TEST_ASSERT_NULL(esp_video_isp_pipeline_enum_ipa_configs(NULL, 0));
    TEST_ASSERT_NULL(esp_video_isp_pipeline_enum_ipa_configs("not_exist_sensor", 0));

    bright_cfg = find_ipa_config_by_description("test_json", "bright");
    dark_cfg = find_ipa_config_by_description("test_json", "dark");
    if (!bright_cfg || !dark_cfg) {
        TEST_ESP_OK(example_video_deinit());
        TEST_IGNORE_MESSAGE("SC2336 bright/dark IPA JSON is not available");
    }

    TEST_ESP_OK(esp_video_isp_pipeline_set_ipa_config(bright_cfg));

    test_stream_on(&fd);
    vTaskDelay(pdMS_TO_TICKS(1000));

    TEST_ESP_OK(esp_video_isp_pipeline_get_env_float("env.luma.avg", &luma_before));
    printf("Current env.luma.avg=%f, IPA JSON description=%s\n", luma_before, bright_cfg->description);

    luma_dark = wait_env_luma("Please decrease the ambient brightness", TEST_IPA_LUMA_WAIT_MS);
    printf("After decreasing brightness: env.luma.avg=%f, switch to dark IPA JSON\n", luma_dark);
    TEST_ESP_OK(esp_video_isp_pipeline_set_ipa_config(dark_cfg));

    luma_bright = wait_env_luma("Please increase the ambient brightness", TEST_IPA_LUMA_WAIT_MS);
    printf("After increasing brightness: env.luma.avg=%f, switch to bright IPA JSON\n", luma_bright);
    TEST_ESP_OK(esp_video_isp_pipeline_set_ipa_config(bright_cfg));

    test_stream_off(fd);
    TEST_ESP_OK(example_video_deinit());
}

TEST_CASE("ISP pipeline get and set IPA state", "[video][isp_pipeline]")
{
    int fd;
    esp_ipa_state_t *state;
    esp_ipa_state_t *again;
    uint32_t crc;

    setUp();

    state = calloc(1, sizeof(*state));
    again = calloc(1, sizeof(*again));
    TEST_ASSERT_NOT_NULL(state);
    TEST_ASSERT_NOT_NULL(again);

    TEST_ESP_ERR(ESP_ERR_INVALID_ARG, esp_video_isp_pipeline_get_ipa_state(NULL));
    TEST_ESP_ERR(ESP_ERR_INVALID_ARG, esp_video_isp_pipeline_set_ipa_state(NULL));
    TEST_ESP_ERR(ESP_ERR_INVALID_STATE, esp_video_isp_pipeline_get_ipa_state(state));
    TEST_ESP_ERR(ESP_ERR_INVALID_STATE, esp_video_isp_pipeline_set_ipa_state(state));

    TEST_ESP_OK(example_video_init());
    TEST_ASSERT_TRUE(esp_video_isp_pipeline_is_initialized());

    test_stream_on(&fd);
    vTaskDelay(pdMS_TO_TICKS(500));
    test_stream_off(fd);
    vTaskDelay(pdMS_TO_TICKS(100));

    TEST_ESP_OK(esp_video_isp_pipeline_get_ipa_state(state));
    TEST_ASSERT_EQUAL_UINT32(ESP_IPA_STATE_VERSION, state->version);
    TEST_ASSERT_NOT_EQUAL(0, state->width);
    TEST_ASSERT_NOT_EQUAL(0, state->height);

    TEST_ESP_OK(esp_video_isp_pipeline_set_ipa_state(state));
    TEST_ESP_OK(esp_video_isp_pipeline_get_ipa_state(again));
    TEST_ASSERT_EQUAL_MEMORY(state, again, sizeof(*state));

    crc = state->crc32;
    state->crc32 ^= 0x1;
    TEST_ESP_ERR(ESP_ERR_INVALID_CRC, esp_video_isp_pipeline_set_ipa_state(state));
    state->crc32 = crc;

    state->version += 1;
    TEST_ESP_ERR(ESP_ERR_INVALID_VERSION, esp_video_isp_pipeline_set_ipa_state(state));
    state->version = ESP_IPA_STATE_VERSION;

    TEST_ESP_OK(esp_video_isp_pipeline_set_ipa_state(state));

    TEST_ESP_OK(example_video_deinit());
    TEST_ESP_ERR(ESP_ERR_INVALID_STATE, esp_video_isp_pipeline_get_ipa_state(state));

    free(again);
    free(state);
}

#if CONFIG_CAMERA_SC2336 && CONFIG_CAMERA_SC2336_MIPI_RAW8_1280X720_30FPS && CONFIG_CAMERA_SC2336_MIPI_RAW10_640X480_50FPS

#define SC2336_FMT_720P     "MIPI_2lane_24Minput_RAW8_1280x720_30fps"
#define SC2336_FMT_VGA      "MIPI_2lane_24Minput_RAW10_640x480_50fps"
#if CONFIG_CAMERA_SC2336_MIPI_RAW8_1024X600_30FPS
#define SC2336_FMT_1024X600 "MIPI_2lane_24Minput_RAW8_1024x600_30fps"
#endif
#if CONFIG_CAMERA_SC2336_MIPI_RAW10_1920X1080_25FPS_1_LANE
#define SC2336_FMT_1080P25_1LANE "MIPI_1lane_24Minput_RAW10_1920x1080_25fps"
#endif
#if CONFIG_CAMERA_SC2336_MIPI_RAW10_1920X1080_25FPS_2_LANE
#define SC2336_FMT_1080P25_2LANE "MIPI_2lane_24Minput_RAW10_1920x1080_25fps"
#endif
#define SC2336_AE_WAIT_MS   2000
#define SC2336_AE_POLL_MS   100
#define SC2336_METER_OFFSET 12.0f

static bool find_sc2336_format(int fd, const char *name, esp_cam_sensor_format_t *out)
{
    struct v4l2_sensor_format_enum sensor_enum;

    for (uint32_t i = 0; ; i++) {
        memset(&sensor_enum, 0, sizeof(sensor_enum));
        sensor_enum.index = i;
        if (ioctl(fd, VIDIOC_ENUM_SENSOR_FMT, &sensor_enum) != 0) {
            return false;
        }
        if (sensor_enum.format.name && strcmp(sensor_enum.format.name, name) == 0) {
            *out = sensor_enum.format;
            return true;
        }
    }
}

static uint32_t query_sensor_max_exposure_us(int fd)
{
    struct v4l2_query_ext_ctrl qctrl;
    esp_cam_sensor_format_t fmt;

    memset(&qctrl, 0, sizeof(qctrl));
    qctrl.id = V4L2_CID_EXPOSURE;
    TEST_ESP_OK(ioctl(fd, VIDIOC_QUERY_EXT_CTRL, &qctrl));

    memset(&fmt, 0, sizeof(fmt));
    TEST_ESP_OK(ioctl(fd, VIDIOC_G_SENSOR_FMT, &fmt));
    TEST_ASSERT_NOT_NULL(fmt.isp_info);
    TEST_ASSERT_GREATER_THAN(0, fmt.isp_info->isp_v1_info.tline_ns);

    return (uint32_t)(((uint64_t)qctrl.maximum * fmt.isp_info->isp_v1_info.tline_ns) / 1000);
}

static void start_capture(int fd)
{
    int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    struct v4l2_requestbuffers req;
    struct v4l2_buffer buf;

    memset(&req, 0, sizeof(req));
    req.count  = TEST_VIDEO_BUFFER_COUNT;
    req.type   = type;
    req.memory = V4L2_MEMORY_MMAP;
    TEST_ESP_OK(ioctl(fd, VIDIOC_REQBUFS, &req));

    for (int i = 0; i < TEST_VIDEO_BUFFER_COUNT; i++) {
        memset(&buf, 0, sizeof(buf));
        buf.type   = type;
        buf.memory = V4L2_MEMORY_MMAP;
        buf.index  = i;
        TEST_ESP_OK(ioctl(fd, VIDIOC_QUERYBUF, &buf));
        TEST_ESP_OK(ioctl(fd, VIDIOC_QBUF, &buf));
    }

    TEST_ESP_OK(ioctl(fd, VIDIOC_STREAMON, &type));
}

static void stop_capture(int fd)
{
    int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    struct v4l2_requestbuffers req;

    TEST_ESP_OK(ioctl(fd, VIDIOC_STREAMOFF, &type));

    memset(&req, 0, sizeof(req));
    req.count  = 0;
    req.type   = type;
    req.memory = V4L2_MEMORY_MMAP;
    TEST_ESP_OK(ioctl(fd, VIDIOC_REQBUFS, &req));
}

static int32_t sc2336_get_ctrl(int fd, uint32_t ctrl_class, uint32_t id)
{
    struct v4l2_ext_controls controls;
    struct v4l2_ext_control control;

    memset(&controls, 0, sizeof(controls));
    memset(&control, 0, sizeof(control));
    controls.ctrl_class = ctrl_class;
    controls.count = 1;
    controls.controls = &control;
    control.id = id;
    TEST_ESP_OK(ioctl(fd, VIDIOC_G_EXT_CTRLS, &controls));
    return control.value;
}

static void sc2336_set_ctrl(int fd, uint32_t ctrl_class, uint32_t id, int32_t value)
{
    struct v4l2_ext_controls controls;
    struct v4l2_ext_control control;

    memset(&controls, 0, sizeof(controls));
    memset(&control, 0, sizeof(control));
    controls.ctrl_class = ctrl_class;
    controls.count = 1;
    controls.controls = &control;
    control.id = id;
    control.value = value;
    TEST_ESP_OK(ioctl(fd, VIDIOC_S_EXT_CTRLS, &controls));
}

static int32_t sc2336_non_default(int fd, uint32_t id, struct v4l2_query_ext_ctrl *qctrl)
{
    memset(qctrl, 0, sizeof(*qctrl));
    qctrl->id = id;
    TEST_ESP_OK(ioctl(fd, VIDIOC_QUERY_EXT_CTRL, qctrl));
    if (qctrl->default_value != qctrl->minimum) {
        return (int32_t)qctrl->minimum;
    }
    TEST_ASSERT_NOT_EQUAL(qctrl->default_value, qctrl->maximum);
    return (int32_t)qctrl->maximum;
}

static bool s_fail_next_isp_restart;

static esp_err_t init_sc2336_isp_pipeline(void)
{
    esp_video_cam_t cam;
    esp_video_isp_config_t config;
    const esp_ipa_config_t *ipa_config;
    esp_err_t ret;

    ret = esp_video_device_common_get_video_cam("MIPI-CSI", &cam);
    if (ret != ESP_OK) {
        return ret;
    }
    if (!cam.sensor) {
        return ESP_ERR_INVALID_STATE;
    }
    ipa_config = esp_ipa_pipeline_get_config(esp_cam_sensor_get_name(cam.sensor));
    if (!ipa_config) {
        return ESP_ERR_INVALID_STATE;
    }

    memset(&config, 0, sizeof(config));
    config.cam_dev = ESP_VIDEO_MIPI_CSI_DEVICE_NAME;
    config.isp_dev = ESP_VIDEO_ISP1_DEVICE_NAME;
    config.ipa_config = ipa_config;
    ret = esp_video_isp_pipeline_init(&config);
    if (ret != ESP_OK) {
        return ret;
    }
    if (!esp_video_isp_pipeline_is_initialized()) {
        return ESP_ERR_INVALID_STATE;
    }
    return ESP_OK;
}

static esp_err_t restart_sc2336_isp_pipeline(void)
{
    esp_err_t ret;

    ret = esp_video_isp_pipeline_deinit();
    if (ret != ESP_OK) {
        return ret;
    }
    if (esp_video_isp_pipeline_is_initialized()) {
        return ESP_ERR_INVALID_STATE;
    }
    if (s_fail_next_isp_restart) {
        s_fail_next_isp_restart = false;
        return ESP_FAIL;
    }

    return init_sc2336_isp_pipeline();
}

/* Wait until AGC has left the defaults. The samples are not a save baseline:
 * another frame may update exposure or gain before the caller disables AGC.
 */
static void wait_sc2336_agc_pair(int fd, int32_t exposure_default, int32_t gain_default)
{
    int32_t gain = gain_default;
    int32_t exposure = exposure_default;
    int32_t prev_gain = gain_default;
    int32_t prev_exposure = exposure_default;
    uint32_t elapsed = 0;
    uint32_t stable_ms = 0;
    const uint32_t wait_ms = 5000;
    const uint32_t need_stable_ms = 300;

    while (elapsed <= wait_ms) {
        gain = sc2336_get_ctrl(fd, V4L2_CID_USER_CLASS, V4L2_CID_GAIN);
        exposure = sc2336_get_ctrl(fd, V4L2_CID_CAMERA_CLASS, V4L2_CID_EXPOSURE);
        if (exposure != exposure_default && gain != gain_default &&
                exposure == prev_exposure && gain == prev_gain) {
            stable_ms += SC2336_AE_POLL_MS;
            if (stable_ms >= need_stable_ms) {
                return;
            }
        } else {
            stable_ms = 0;
        }
        prev_gain = gain;
        prev_exposure = exposure;
        vTaskDelay(pdMS_TO_TICKS(SC2336_AE_POLL_MS));
        elapsed += SC2336_AE_POLL_MS;
    }

    printf("AGC exposure %" PRIi32 " gain %" PRIi32 ", defaults exposure %" PRIi32 " gain %" PRIi32 "\n",
           exposure, gain, exposure_default, gain_default);
    TEST_ASSERT_NOT_EQUAL(exposure_default, exposure);
    TEST_ASSERT_NOT_EQUAL(gain_default, gain);
}

static void wait_sensor_max_exposure(uint32_t expect_us)
{
    esp_video_isp_pipeline_sensor_ae_t ae = {0};
    uint32_t elapsed = 0;

    while (elapsed <= SC2336_AE_WAIT_MS) {
        TEST_ESP_OK(esp_video_isp_pipeline_get_sensor_ae_sized(&ae, sizeof(ae)));
        if (ae.max_exposure_us == expect_us) {
            return;
        }
        vTaskDelay(pdMS_TO_TICKS(SC2336_AE_POLL_MS));
        elapsed += SC2336_AE_POLL_MS;
    }

    printf("sensor max exposure %" PRIu32 " us, expect %" PRIu32 " us\n", ae.max_exposure_us, expect_us);
    TEST_ASSERT_EQUAL_UINT32(expect_us, ae.max_exposure_us);
}

TEST_CASE("SC2336 sensor format refresh keeps IPA state", "[video][isp_pipeline][sc2336]")
{
    int fd;
    float meter_offset = 0;
    uint32_t exposure_720p;
    uint32_t exposure_vga;
    esp_cam_sensor_format_t fmt_720p;
    esp_cam_sensor_format_t fmt_vga;
    esp_video_isp_pipeline_sensor_ae_t ae;
    struct v4l2_format format;

    setUp();
    TEST_ESP_OK(example_video_init());
    TEST_ASSERT_TRUE(esp_video_isp_pipeline_is_initialized());

    fd = open(TEST_APP_VIDEO_DEVICE, O_RDWR);
    TEST_ASSERT_GREATER_OR_EQUAL(0, fd);

    if (!find_sc2336_format(fd, SC2336_FMT_720P, &fmt_720p) ||
            !find_sc2336_format(fd, SC2336_FMT_VGA, &fmt_vga)) {
        close(fd);
        TEST_ESP_OK(example_video_deinit());
        TEST_IGNORE_MESSAGE("SC2336 720p and VGA formats are not enumerated");
    }

    TEST_ESP_OK(ioctl(fd, VIDIOC_S_SENSOR_FMT, &fmt_720p));
    exposure_720p = query_sensor_max_exposure_us(fd);
    TEST_ESP_OK(ioctl(fd, VIDIOC_S_SENSOR_FMT, &fmt_vga));
    exposure_vga = query_sensor_max_exposure_us(fd);
    TEST_ASSERT_NOT_EQUAL(exposure_720p, exposure_vga);

    /* Back to 720p. Pipeline still holds the exposure range from init until ISP starts. */
    TEST_ESP_OK(ioctl(fd, VIDIOC_S_SENSOR_FMT, &fmt_720p));
    TEST_ESP_OK(esp_video_isp_pipeline_set_agc_meter_target_offset(SC2336_METER_OFFSET));

    start_capture(fd);
    wait_sensor_max_exposure(exposure_720p);

    stop_capture(fd);
    TEST_ESP_OK(ioctl(fd, VIDIOC_S_SENSOR_FMT, &fmt_vga));

    TEST_ESP_OK(esp_video_isp_pipeline_get_sensor_ae_sized(&ae, sizeof(ae)));
    TEST_ASSERT_EQUAL_UINT32(exposure_720p, ae.max_exposure_us);

    start_capture(fd);
    wait_sensor_max_exposure(exposure_vga);

    memset(&format, 0, sizeof(format));
    format.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    TEST_ESP_OK(ioctl(fd, VIDIOC_G_FMT, &format));
    TEST_ASSERT_EQUAL_UINT32(fmt_vga.width, format.fmt.pix.width);
    TEST_ASSERT_EQUAL_UINT32(fmt_vga.height, format.fmt.pix.height);

    TEST_ESP_OK(esp_video_isp_pipeline_get_agc_meter_target_offset(&meter_offset));
    TEST_ASSERT_FLOAT_WITHIN(0.01f, SC2336_METER_OFFSET, meter_offset);

    stop_capture(fd);
    close(fd);
    TEST_ESP_OK(example_video_deinit());
}

#if ESP_VIDEO_FPS_CTRL_HW_ENABLED
TEST_CASE("SC2336 low FPS stream keeps full-rate exposure ceiling", "[video][isp_pipeline][sc2336]")
{
    int fd;
    const uint32_t low_fps = 20;
    uint32_t full_max_us;
    uint32_t low_max_us;
    esp_cam_sensor_format_t fmt_720p;
    esp_video_isp_pipeline_sensor_ae_t ae = {0};
    esp_ipa_state_t *state;
    struct v4l2_streamparm sparm = {
        .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
        .parm.capture.capability = V4L2_CAP_TIMEPERFRAME,
        .parm.capture.timeperframe.numerator = 1,
        .parm.capture.timeperframe.denominator = low_fps,
    };

    setUp();
    TEST_ESP_OK(example_video_init());
    TEST_ASSERT_TRUE(esp_video_isp_pipeline_is_initialized());

    fd = open(TEST_APP_VIDEO_DEVICE, O_RDWR);
    TEST_ASSERT_GREATER_OR_EQUAL(0, fd);

    if (!find_sc2336_format(fd, SC2336_FMT_720P, &fmt_720p)) {
        close(fd);
        TEST_ESP_OK(example_video_deinit());
        TEST_IGNORE_MESSAGE("SC2336 720p format is not enumerated");
    }

    TEST_ESP_OK(ioctl(fd, VIDIOC_S_SENSOR_FMT, &fmt_720p));
    full_max_us = query_sensor_max_exposure_us(fd);
    TEST_ASSERT_GREATER_THAN(0, full_max_us);

    TEST_ESP_OK(ioctl(fd, VIDIOC_S_PARM, &sparm));
    low_max_us = query_sensor_max_exposure_us(fd);
    TEST_ASSERT_GREATER_THAN(full_max_us, low_max_us);

    start_capture(fd);
    wait_sensor_max_exposure(low_max_us);
    TEST_ESP_OK(esp_video_isp_pipeline_get_sensor_ae_sized(&ae, sizeof(ae)));
    TEST_ASSERT_EQUAL_UINT32(low_max_us, ae.max_exposure_us);
    TEST_ASSERT_EQUAL_UINT32(full_max_us, ae.full_max_exposure_us);

    state = calloc(1, sizeof(*state));
    TEST_ASSERT_NOT_NULL(state);
    TEST_ESP_OK(esp_video_isp_pipeline_get_ipa_state(state));
    TEST_ASSERT_EQUAL_UINT32(full_max_us, state->agc.full_max_exposure);
    TEST_ASSERT_EQUAL_UINT32(low_max_us, state->agc.max_exposure);

    /* Re-init ISP while the camera stream stays up: full-rate ceiling must remain.
     * Do not start_capture again — REQBUFS would fail while stream->started. */
    TEST_ESP_OK(restart_sc2336_isp_pipeline());
    wait_sensor_max_exposure(low_max_us);
    memset(&ae, 0, sizeof(ae));
    TEST_ESP_OK(esp_video_isp_pipeline_get_sensor_ae_sized(&ae, sizeof(ae)));
    TEST_ASSERT_EQUAL_UINT32(low_max_us, ae.max_exposure_us);
    TEST_ASSERT_EQUAL_UINT32(full_max_us, ae.full_max_exposure_us);

    memset(state, 0, sizeof(*state));
    TEST_ESP_OK(esp_video_isp_pipeline_get_ipa_state(state));
    TEST_ASSERT_EQUAL_UINT32(full_max_us, state->agc.full_max_exposure);

    stop_capture(fd);
    free(state);
    close(fd);
    TEST_ESP_OK(example_video_deinit());
}

/*
 * App VIDIOC_S_PARM must refresh ISP cur_fps / exposure window / clamped
 * exposure without reopening the stream (AGC writes disabled to isolate).
 */
TEST_CASE("SC2336 app S_PARM refreshes ISP AE state", "[video][isp_pipeline][sc2336]")
{
    int fd;
    const uint32_t low_fps = 20;
    const uint32_t full_fps = 30;
    uint32_t full_max_us;
    uint32_t low_max_us;
    int32_t low_max_reg;
    int32_t exp_reg;
    esp_cam_sensor_format_t fmt_720p;
    esp_video_isp_pipeline_sensor_ae_t ae = {0};
    struct v4l2_query_ext_ctrl qctrl;
    struct v4l2_streamparm sparm = {
        .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
        .parm.capture.capability = V4L2_CAP_TIMEPERFRAME,
        .parm.capture.timeperframe.numerator = 1,
        .parm.capture.timeperframe.denominator = low_fps,
    };

    setUp();
    TEST_ESP_OK(example_video_init());
    TEST_ASSERT_TRUE(esp_video_isp_pipeline_is_initialized());

    fd = open(TEST_APP_VIDEO_DEVICE, O_RDWR);
    TEST_ASSERT_GREATER_OR_EQUAL(0, fd);

    if (!find_sc2336_format(fd, SC2336_FMT_720P, &fmt_720p)) {
        close(fd);
        TEST_ESP_OK(example_video_deinit());
        TEST_IGNORE_MESSAGE("SC2336 720p format is not enumerated");
    }

    TEST_ESP_OK(ioctl(fd, VIDIOC_S_SENSOR_FMT, &fmt_720p));
    TEST_ESP_OK(esp_video_isp_pipeline_set_agc_status(ESP_VIDEO_ISP_PIPELINE_AGC_DISABLE));

    TEST_ESP_OK(ioctl(fd, VIDIOC_S_PARM, &sparm));
    low_max_us = query_sensor_max_exposure_us(fd);
    memset(&qctrl, 0, sizeof(qctrl));
    qctrl.id = V4L2_CID_EXPOSURE;
    TEST_ESP_OK(ioctl(fd, VIDIOC_QUERY_EXT_CTRL, &qctrl));
    low_max_reg = (int32_t)qctrl.maximum;
    TEST_ASSERT_GREATER_THAN(0, low_max_reg);

    /* Long exposure at 20 fps so a 30 fps up-shift must clamp it. */
    sc2336_set_ctrl(fd, V4L2_CID_CAMERA_CLASS, V4L2_CID_EXPOSURE, low_max_reg);

    start_capture(fd);
    vTaskDelay(pdMS_TO_TICKS(200));

    TEST_ESP_OK(esp_video_isp_pipeline_get_sensor_ae_sized(&ae, sizeof(ae)));
    TEST_ASSERT_EQUAL_UINT32(low_max_us, ae.max_exposure_us);

    sparm.parm.capture.timeperframe.denominator = full_fps;
    TEST_ESP_OK(ioctl(fd, VIDIOC_S_PARM, &sparm));
    full_max_us = query_sensor_max_exposure_us(fd);
    TEST_ASSERT_GREATER_THAN(full_max_us, low_max_us);

    exp_reg = sc2336_get_ctrl(fd, V4L2_CID_CAMERA_CLASS, V4L2_CID_EXPOSURE);
    memset(&qctrl, 0, sizeof(qctrl));
    qctrl.id = V4L2_CID_EXPOSURE;
    TEST_ESP_OK(ioctl(fd, VIDIOC_QUERY_EXT_CTRL, &qctrl));
    TEST_ASSERT_LESS_OR_EQUAL(qctrl.maximum, exp_reg);

    memset(&ae, 0, sizeof(ae));
    TEST_ESP_OK(esp_video_isp_pipeline_get_sensor_ae_sized(&ae, sizeof(ae)));
    TEST_ASSERT_EQUAL_UINT32(full_max_us, ae.max_exposure_us);
    TEST_ASSERT_EQUAL_UINT32(full_max_us, ae.full_max_exposure_us);
    TEST_ASSERT_LESS_OR_EQUAL_UINT32(full_max_us, ae.exposure_us);

    sparm.parm.capture.timeperframe.denominator = low_fps;
    TEST_ESP_OK(ioctl(fd, VIDIOC_S_PARM, &sparm));
    TEST_ASSERT_EQUAL_UINT32(low_max_us, query_sensor_max_exposure_us(fd));

    memset(&ae, 0, sizeof(ae));
    TEST_ESP_OK(esp_video_isp_pipeline_get_sensor_ae_sized(&ae, sizeof(ae)));
    TEST_ASSERT_EQUAL_UINT32(low_max_us, ae.max_exposure_us);
    TEST_ASSERT_EQUAL_UINT32(full_max_us, ae.full_max_exposure_us);

    stop_capture(fd);
    close(fd);
    TEST_ESP_OK(example_video_deinit());
}

/*
 * Stop, release buffers, then VIDIOC_S_SENSOR_FMT (no extra post-STREAMOFF call).
 * A previous 20 fps notify must not overwrite the mode FPS the new or same ISP
 * already read from the device. AE before the first STARTED and after it match.
 */
TEST_CASE("SC2336 format change drops stale low FPS notify", "[video][isp_pipeline][sc2336]")
{
    int fd;
    const uint32_t low_fps = 20;
    uint32_t low_max_us;
    uint32_t mode_max_us;
    esp_cam_sensor_format_t fmt_720p;
    esp_video_isp_pipeline_sensor_ae_t ae = {0};
    struct v4l2_streamparm sparm = {
        .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
        .parm.capture.capability = V4L2_CAP_TIMEPERFRAME,
        .parm.capture.timeperframe.numerator = 1,
        .parm.capture.timeperframe.denominator = low_fps,
    };

    setUp();
    TEST_ESP_OK(example_video_init());
    TEST_ASSERT_TRUE(esp_video_isp_pipeline_is_initialized());

    fd = open(TEST_APP_VIDEO_DEVICE, O_RDWR);
    TEST_ASSERT_GREATER_OR_EQUAL(0, fd);

    if (!find_sc2336_format(fd, SC2336_FMT_720P, &fmt_720p)) {
        close(fd);
        TEST_ESP_OK(example_video_deinit());
        TEST_IGNORE_MESSAGE("SC2336 720p format is not enumerated");
    }

    TEST_ESP_OK(ioctl(fd, VIDIOC_S_SENSOR_FMT, &fmt_720p));
    TEST_ESP_OK(esp_video_isp_pipeline_set_agc_status(ESP_VIDEO_ISP_PIPELINE_AGC_DISABLE));
    TEST_ESP_OK(ioctl(fd, VIDIOC_S_PARM, &sparm));
    low_max_us = query_sensor_max_exposure_us(fd);

    start_capture(fd);
    vTaskDelay(pdMS_TO_TICKS(200));
    TEST_ESP_OK(esp_video_isp_pipeline_get_sensor_ae_sized(&ae, sizeof(ae)));
    TEST_ASSERT_EQUAL_UINT32(low_max_us, ae.max_exposure_us);

    stop_capture(fd);
    TEST_ESP_OK(ioctl(fd, VIDIOC_S_SENSOR_FMT, &fmt_720p));
    mode_max_us = query_sensor_max_exposure_us(fd);
    TEST_ASSERT_LESS_THAN(low_max_us, mode_max_us);

    memset(&ae, 0, sizeof(ae));
    TEST_ESP_OK(esp_video_isp_pipeline_get_sensor_ae_sized(&ae, sizeof(ae)));
    TEST_ASSERT_EQUAL_UINT32(mode_max_us, ae.max_exposure_us);

    start_capture(fd);
    vTaskDelay(pdMS_TO_TICKS(200));
    memset(&ae, 0, sizeof(ae));
    TEST_ESP_OK(esp_video_isp_pipeline_get_sensor_ae_sized(&ae, sizeof(ae)));
    TEST_ASSERT_EQUAL_UINT32(mode_max_us, ae.max_exposure_us);
    stop_capture(fd);

    sparm.parm.capture.timeperframe.denominator = low_fps;
    TEST_ESP_OK(ioctl(fd, VIDIOC_S_PARM, &sparm));
    TEST_ASSERT_EQUAL_UINT32(low_max_us, query_sensor_max_exposure_us(fd));
    TEST_ESP_OK(ioctl(fd, VIDIOC_S_SENSOR_FMT, &fmt_720p));
    TEST_ASSERT_EQUAL_UINT32(mode_max_us, query_sensor_max_exposure_us(fd));

    TEST_ESP_OK(restart_sc2336_isp_pipeline());
    memset(&ae, 0, sizeof(ae));
    TEST_ESP_OK(esp_video_isp_pipeline_get_sensor_ae_sized(&ae, sizeof(ae)));
    TEST_ASSERT_EQUAL_UINT32(mode_max_us, ae.max_exposure_us);

    start_capture(fd);
    vTaskDelay(pdMS_TO_TICKS(200));
    memset(&ae, 0, sizeof(ae));
    TEST_ESP_OK(esp_video_isp_pipeline_get_sensor_ae_sized(&ae, sizeof(ae)));
    TEST_ASSERT_EQUAL_UINT32(mode_max_us, ae.max_exposure_us);

    stop_capture(fd);
    close(fd);
    TEST_ESP_OK(example_video_deinit());
}

/*
 * STREAMOFF, S_PARM to the mode FPS, then STREAMON without an AE query.
 * STARTED must consume the FPS notify before refreshing cur_fps, otherwise
 * AGC stays in the low-FPS tier. Assert the rematch itself, not the public
 * exposure ceiling.
 */
TEST_CASE("SC2336 STREAMON after stopped S_PARM rematches slow shutter", "[video][isp_pipeline][sc2336]")
{
    int fd;
    const uint32_t low_fps = 20;
    const uint32_t full_fps = 30;
    bool saw_low = false;
    esp_cam_sensor_format_t fmt_720p;
    esp_ipa_state_t *state;
    struct v4l2_streamparm sparm = {
        .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
        .parm.capture.capability = V4L2_CAP_TIMEPERFRAME,
        .parm.capture.timeperframe.numerator = 1,
        .parm.capture.timeperframe.denominator = low_fps,
    };

    setUp();
    TEST_ESP_OK(example_video_init());
    TEST_ASSERT_TRUE(esp_video_isp_pipeline_is_initialized());

    fd = open(TEST_APP_VIDEO_DEVICE, O_RDWR);
    TEST_ASSERT_GREATER_OR_EQUAL(0, fd);

    if (!find_sc2336_format(fd, SC2336_FMT_720P, &fmt_720p)) {
        close(fd);
        TEST_ESP_OK(example_video_deinit());
        TEST_IGNORE_MESSAGE("SC2336 720p format is not enumerated");
    }

    TEST_ESP_OK(ioctl(fd, VIDIOC_S_SENSOR_FMT, &fmt_720p));
    start_capture(fd);
    TEST_ESP_OK(ioctl(fd, VIDIOC_S_PARM, &sparm));

    state = calloc(1, sizeof(*state));
    TEST_ASSERT_NOT_NULL(state);
    for (int i = 0; i < 20; i++) {
        vTaskDelay(pdMS_TO_TICKS(100));
        TEST_ESP_OK(esp_video_isp_pipeline_get_ipa_state(state));
        if (state->agc.slow_shutter_low) {
            saw_low = true;
            break;
        }
    }
    if (!saw_low) {
        stop_capture(fd);
        free(state);
        close(fd);
        TEST_ESP_OK(example_video_deinit());
        TEST_IGNORE_MESSAGE("SC2336 IPA slow shutter did not enter the low-FPS tier");
    }

    stop_capture(fd);
    sparm.parm.capture.timeperframe.denominator = full_fps;
    TEST_ESP_OK(ioctl(fd, VIDIOC_S_PARM, &sparm));
    start_capture(fd);
    vTaskDelay(pdMS_TO_TICKS(200));

    memset(state, 0, sizeof(*state));
    TEST_ESP_OK(esp_video_isp_pipeline_get_ipa_state(state));
    TEST_ASSERT_EQUAL_UINT8(0, state->agc.slow_shutter_low);

    stop_capture(fd);
    free(state);
    close(fd);
    TEST_ESP_OK(example_video_deinit());
}

/*
 * After AGC is in the low-FPS tier, a streaming app VIDIOC_S_PARM back to the
 * mode FPS must rematch slow shutter on the next frames. Self-notify from AGC
 * is covered by the dummy confirm/settle case; this checks the manual path.
 */
TEST_CASE("SC2336 streaming S_PARM to full FPS rematches slow shutter", "[video][isp_pipeline][sc2336]")
{
    int fd;
    const uint32_t low_fps = 20;
    const uint32_t full_fps = 30;
    bool saw_low = false;
    bool rematched = false;
    esp_cam_sensor_format_t fmt_720p;
    esp_ipa_state_t *state;
    struct v4l2_streamparm sparm = {
        .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
        .parm.capture.capability = V4L2_CAP_TIMEPERFRAME,
        .parm.capture.timeperframe.numerator = 1,
        .parm.capture.timeperframe.denominator = low_fps,
    };

    setUp();
    TEST_ESP_OK(example_video_init());
    TEST_ASSERT_TRUE(esp_video_isp_pipeline_is_initialized());

    fd = open(TEST_APP_VIDEO_DEVICE, O_RDWR);
    TEST_ASSERT_GREATER_OR_EQUAL(0, fd);

    if (!find_sc2336_format(fd, SC2336_FMT_720P, &fmt_720p)) {
        close(fd);
        TEST_ESP_OK(example_video_deinit());
        TEST_IGNORE_MESSAGE("SC2336 720p format is not enumerated");
    }

    TEST_ESP_OK(ioctl(fd, VIDIOC_S_SENSOR_FMT, &fmt_720p));
    start_capture(fd);
    TEST_ESP_OK(ioctl(fd, VIDIOC_S_PARM, &sparm));

    state = calloc(1, sizeof(*state));
    TEST_ASSERT_NOT_NULL(state);
    for (int i = 0; i < 20; i++) {
        vTaskDelay(pdMS_TO_TICKS(100));
        TEST_ESP_OK(esp_video_isp_pipeline_get_ipa_state(state));
        if (state->agc.slow_shutter_low) {
            saw_low = true;
            break;
        }
    }
    if (!saw_low) {
        stop_capture(fd);
        free(state);
        close(fd);
        TEST_ESP_OK(example_video_deinit());
        TEST_IGNORE_MESSAGE("SC2336 IPA slow shutter did not enter the low-FPS tier");
    }

    sparm.parm.capture.timeperframe.denominator = full_fps;
    TEST_ESP_OK(ioctl(fd, VIDIOC_S_PARM, &sparm));
    for (int i = 0; i < 10; i++) {
        vTaskDelay(pdMS_TO_TICKS(50));
        memset(state, 0, sizeof(*state));
        TEST_ESP_OK(esp_video_isp_pipeline_get_ipa_state(state));
        if (!state->agc.slow_shutter_low) {
            rematched = true;
            break;
        }
    }
    TEST_ASSERT_TRUE(rematched);

    stop_capture(fd);
    free(state);
    close(fd);
    TEST_ESP_OK(example_video_deinit());
}

#if CONFIG_ESP_VIDEO_TEST_HOOKS
#define APP_SPARM_JOIN_WAIT_MS          1000
/* One FPS write can issue several SCCB transfers, each up to 2 s. */
#define APP_SPARM_JOIN_SCCB_WAIT_MS     10000

typedef struct {
    int fd;
    uint32_t fps;
    volatile bool done;
    volatile bool failed;
    SemaphoreHandle_t done_sem;
} app_sparm_ctx_t;

static bool s_fail_next_app_sparm_create;

static void app_sparm_task(void *arg)
{
    app_sparm_ctx_t *ctx = (app_sparm_ctx_t *)arg;
    struct v4l2_streamparm sparm = {
        .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
        .parm.capture.capability = V4L2_CAP_TIMEPERFRAME,
        .parm.capture.timeperframe.numerator = 1,
        .parm.capture.timeperframe.denominator = ctx->fps,
    };

    if (ioctl(ctx->fd, VIDIOC_S_PARM, &sparm) != 0) {
        ctx->failed = true;
    }
    ctx->done = true;
    if (ctx->done_sem) {
        xSemaphoreGive(ctx->done_sem);
    }
    vTaskDelete(NULL);
}

static BaseType_t app_sparm_create(app_sparm_ctx_t *ctx)
{
    if (s_fail_next_app_sparm_create) {
        s_fail_next_app_sparm_create = false;
        return pdFAIL;
    }
    return xTaskCreate(app_sparm_task, "app_sparm", 4096, ctx, 5, NULL);
}

static void app_sparm_release_stalls(void)
{
    esp_video_isp_pipeline_test_release_hw_fps_publish_stall();
    esp_video_isp_pipeline_test_release_ipa_sparm_stall();
    esp_video_isp_pipeline_test_release_ipa_hw_write_stall();
}

static app_sparm_ctx_t *app_sparm_ctx_create(int fd, uint32_t fps)
{
    app_sparm_ctx_t *ctx = calloc(1, sizeof(*ctx));

    if (!ctx) {
        return NULL;
    }
    ctx->fd = fd;
    ctx->fps = fps;
    ctx->done_sem = xSemaphoreCreateBinary();
    if (!ctx->done_sem) {
        free(ctx);
        return NULL;
    }
    return ctx;
}

static void app_sparm_ctx_destroy(app_sparm_ctx_t *ctx)
{
    if (!ctx) {
        return;
    }
    if (ctx->done_sem) {
        vSemaphoreDelete(ctx->done_sem);
    }
    free(ctx);
}

static bool app_sparm_join(app_sparm_ctx_t *ctx, uint32_t timeout_ms)
{
    if (!ctx->done_sem) {
        return ctx->done;
    }
    if (xSemaphoreTake(ctx->done_sem, pdMS_TO_TICKS(timeout_ms)) != pdTRUE) {
        return false;
    }
    return ctx->done;
}

/*
 * Keep ctx, done_sem, and the camera FD valid until the task exits. A short
 * wait may time out while VIDIOC_S_PARM is still inside the camera mutex or
 * SCCB; the caller must not free those objects until this returns true.
 */
static bool app_sparm_join_until_done(app_sparm_ctx_t *ctx, bool *timed_out)
{
    if (app_sparm_join(ctx, APP_SPARM_JOIN_WAIT_MS)) {
        if (timed_out) {
            *timed_out = false;
        }
        return true;
    }
    if (timed_out) {
        *timed_out = true;
    }
    return app_sparm_join(ctx, APP_SPARM_JOIN_SCCB_WAIT_MS);
}

static void app_sparm_cleanup_capture(int fd, esp_ipa_state_t *state)
{
    stop_capture(fd);
    free(state);
    close(fd);
    TEST_ESP_OK(example_video_deinit());
}

/*
 * Stall AGC after its S_PARM returns and before readback, then submit a
 * different FPS on the application FD. Hold the app notify after the APP
 * source is written and before generation bumps, then resume AGC. Observe
 * that race with atomics only: the app holds the camera mutex, and AGC
 * waits for that mutex while still holding s_isp_lock. Release both stalls,
 * join the app task, clean up, then assert. One app submit must rematch once.
 */
TEST_CASE("SC2336 app S_PARM during AGC FPS readback rematches once", "[video][isp_pipeline][sc2336]")
{
    int fd;
    const uint32_t low_fps = 20;
    const uint32_t full_fps = 30;
    bool saw_low = false;
    bool agc_stalled = false;
    bool publish_stalled = false;
    bool snapshot_waiting = false;
    bool app_held_during_race = false;
    bool created = false;
    bool joined = false;
    bool timed_out = false;
    bool task_failed = false;
    uint32_t reset_before = 0;
    uint32_t reset_after = 0;
    uint32_t reset_later = 0;
    uint32_t cur_fps = 0;
    uint32_t elapsed = 0;
    esp_cam_sensor_format_t fmt_720p;
    esp_ipa_state_t *state;
    app_sparm_ctx_t *app_ctx = NULL;
    struct v4l2_streamparm sparm = {
        .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
        .parm.capture.capability = V4L2_CAP_TIMEPERFRAME,
        .parm.capture.timeperframe.numerator = 1,
        .parm.capture.timeperframe.denominator = low_fps,
    };

    setUp();
    TEST_ESP_OK(example_video_init());
    TEST_ASSERT_TRUE(esp_video_isp_pipeline_is_initialized());

    fd = open(TEST_APP_VIDEO_DEVICE, O_RDWR);
    TEST_ASSERT_GREATER_OR_EQUAL(0, fd);

    if (!find_sc2336_format(fd, SC2336_FMT_720P, &fmt_720p)) {
        close(fd);
        TEST_ESP_OK(example_video_deinit());
        TEST_IGNORE_MESSAGE("SC2336 720p format is not enumerated");
    }

    TEST_ESP_OK(ioctl(fd, VIDIOC_S_SENSOR_FMT, &fmt_720p));
    start_capture(fd);

    state = calloc(1, sizeof(*state));
    TEST_ASSERT_NOT_NULL(state);
    esp_video_isp_pipeline_clear_slow_shutter_reset_count();
    for (int i = 0; i < 30; i++) {
        vTaskDelay(pdMS_TO_TICKS(100));
        TEST_ESP_OK(esp_video_isp_pipeline_get_ipa_state(state));
        if (state->agc.slow_shutter_low) {
            saw_low = true;
            break;
        }
    }
    if (!saw_low) {
        app_sparm_cleanup_capture(fd, state);
        TEST_IGNORE_MESSAGE("SC2336 IPA slow shutter did not enter the low-FPS tier");
    }

    /* AGC-only path: self S_PARM must keep confirm/settle and skip rematch. */
    TEST_ASSERT_EQUAL_UINT32(0, esp_video_isp_pipeline_get_slow_shutter_reset_count());
    TEST_ASSERT_EQUAL_UINT8(1, state->agc.slow_shutter_low);
    vTaskDelay(pdMS_TO_TICKS(200));
    TEST_ESP_OK(esp_video_isp_pipeline_get_ipa_state(state));
    TEST_ASSERT_EQUAL_UINT32(0, esp_video_isp_pipeline_get_slow_shutter_reset_count());
    TEST_ASSERT_EQUAL_UINT8(1, state->agc.slow_shutter_low);

    /* Return to full FPS so the next AGC process can request 20 again. */
    sparm.parm.capture.timeperframe.denominator = full_fps;
    TEST_ESP_OK(ioctl(fd, VIDIOC_S_PARM, &sparm));
    {
        bool rematched = false;

        for (int i = 0; i < 20; i++) {
            vTaskDelay(pdMS_TO_TICKS(50));
            memset(state, 0, sizeof(*state));
            TEST_ESP_OK(esp_video_isp_pipeline_get_ipa_state(state));
            if (!state->agc.slow_shutter_low) {
                rematched = true;
                break;
            }
        }
        TEST_ASSERT_TRUE(rematched);
    }

    app_ctx = app_sparm_ctx_create(fd, full_fps);
    TEST_ASSERT_NOT_NULL(app_ctx);

    /* Arm before AGC downshifts again so the stall catches S_PARM vs readback. */
    reset_before = esp_video_isp_pipeline_get_slow_shutter_reset_count();
    esp_video_isp_pipeline_test_arm_ipa_sparm_stall();
    agc_stalled = esp_video_isp_pipeline_test_wait_ipa_sparm_stall(10000);
    if (agc_stalled) {
        esp_video_isp_pipeline_test_arm_hw_fps_publish_stall();
        created = app_sparm_create(app_ctx) == pdPASS;
        if (created) {
            publish_stalled = esp_video_isp_pipeline_test_wait_hw_fps_publish_stall(2000);
            if (publish_stalled) {
                app_held_during_race = !app_ctx->done;
                /* Resume AGC while the app still holds the camera mutex.
                 * Snapshot waiting is observed without taking either lock. */
                esp_video_isp_pipeline_test_release_ipa_sparm_stall();
                snapshot_waiting = esp_video_isp_pipeline_test_wait_hw_fps_snapshot_waiting(2000);
                app_held_during_race = app_held_during_race && !app_ctx->done;
            }
        }
    }

    app_sparm_release_stalls();
    if (created) {
        joined = app_sparm_join_until_done(app_ctx, &timed_out);
        task_failed = app_ctx->failed;
    }

    if (joined && !task_failed) {
        while (elapsed <= 1000) {
            cur_fps = esp_video_isp_pipeline_get_sensor_cur_fps();
            reset_after = esp_video_isp_pipeline_get_slow_shutter_reset_count();
            if (cur_fps == full_fps && reset_after != reset_before) {
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(10));
            elapsed += 10;
        }
        vTaskDelay(pdMS_TO_TICKS(100));
        reset_later = esp_video_isp_pipeline_get_slow_shutter_reset_count();
        cur_fps = esp_video_isp_pipeline_get_sensor_cur_fps();
    }

    if (!created || joined) {
        app_sparm_ctx_destroy(app_ctx);
        app_ctx = NULL;
        app_sparm_cleanup_capture(fd, state);
    }

    if (!agc_stalled) {
        TEST_IGNORE_MESSAGE("AGC did not issue VIDIOC_S_PARM during the stall window");
    }
    TEST_ASSERT_TRUE(created);
    TEST_ASSERT_TRUE(publish_stalled);
    TEST_ASSERT_TRUE(snapshot_waiting);
    TEST_ASSERT_TRUE(app_held_during_race);
    TEST_ASSERT_TRUE(joined);
    TEST_ASSERT_FALSE(timed_out);
    TEST_ASSERT_FALSE(task_failed);
    TEST_ASSERT_EQUAL_UINT32(full_fps, cur_fps);
    TEST_ASSERT_EQUAL_UINT32(reset_before + 1, reset_after);
    TEST_ASSERT_EQUAL_UINT32(reset_before + 1, reset_later);
}

/*
 * Same two-stall window, but the app ioctl uses an invalid FD. The app task
 * must exit without entering the publish stall. Release AGC, join, clean up,
 * then assert the failure and that the pipeline still answers.
 */
TEST_CASE("SC2336 app S_PARM ioctl failure during AGC stall unwinds", "[video][isp_pipeline][sc2336]")
{
    int fd;
    const uint32_t full_fps = 30;
    bool saw_low = false;
    bool agc_stalled = false;
    bool created = false;
    bool joined = false;
    bool timed_out = false;
    bool task_failed = false;
    bool pipeline_alive = false;
    esp_cam_sensor_format_t fmt_720p;
    esp_ipa_state_t *state;
    app_sparm_ctx_t *app_ctx = NULL;

    setUp();
    TEST_ESP_OK(example_video_init());
    TEST_ASSERT_TRUE(esp_video_isp_pipeline_is_initialized());

    fd = open(TEST_APP_VIDEO_DEVICE, O_RDWR);
    TEST_ASSERT_GREATER_OR_EQUAL(0, fd);

    if (!find_sc2336_format(fd, SC2336_FMT_720P, &fmt_720p)) {
        close(fd);
        TEST_ESP_OK(example_video_deinit());
        TEST_IGNORE_MESSAGE("SC2336 720p format is not enumerated");
    }

    TEST_ESP_OK(ioctl(fd, VIDIOC_S_SENSOR_FMT, &fmt_720p));
    start_capture(fd);

    state = calloc(1, sizeof(*state));
    TEST_ASSERT_NOT_NULL(state);
    for (int i = 0; i < 30; i++) {
        vTaskDelay(pdMS_TO_TICKS(100));
        TEST_ESP_OK(esp_video_isp_pipeline_get_ipa_state(state));
        if (state->agc.slow_shutter_low) {
            saw_low = true;
            break;
        }
    }
    if (!saw_low) {
        app_sparm_cleanup_capture(fd, state);
        TEST_IGNORE_MESSAGE("SC2336 IPA slow shutter did not enter the low-FPS tier");
    }

    app_ctx = app_sparm_ctx_create(-1, full_fps);
    TEST_ASSERT_NOT_NULL(app_ctx);

    esp_video_isp_pipeline_test_arm_ipa_sparm_stall();
    agc_stalled = esp_video_isp_pipeline_test_wait_ipa_sparm_stall(10000);
    if (agc_stalled) {
        esp_video_isp_pipeline_test_arm_hw_fps_publish_stall();
        created = app_sparm_create(app_ctx) == pdPASS;
        if (created) {
            joined = app_sparm_join(app_ctx, APP_SPARM_JOIN_WAIT_MS);
            timed_out = !joined;
        }
    }

    app_sparm_release_stalls();
    if (created && !joined) {
        joined = app_sparm_join(app_ctx, APP_SPARM_JOIN_SCCB_WAIT_MS);
    }
    if (created && joined) {
        task_failed = app_ctx->failed;
    }
    pipeline_alive = esp_video_isp_pipeline_get_ipa_state(state) == ESP_OK;

    if (!created || joined) {
        app_sparm_ctx_destroy(app_ctx);
        app_ctx = NULL;
        app_sparm_cleanup_capture(fd, state);
    }

    if (!agc_stalled) {
        TEST_IGNORE_MESSAGE("AGC did not issue VIDIOC_S_PARM during the stall window");
    }
    TEST_ASSERT_TRUE(created);
    TEST_ASSERT_TRUE(joined);
    TEST_ASSERT_FALSE(timed_out);
    TEST_ASSERT_TRUE(task_failed);
    TEST_ASSERT_TRUE(pipeline_alive);
}

/*
 * Task-create failure after both stalls are armed must still release AGC.
 * Clean up first, then assert the injected create failure and that the
 * pipeline recovered.
 */
TEST_CASE("SC2336 app S_PARM task create failure releases AGC stall", "[video][isp_pipeline][sc2336]")
{
    int fd;
    bool saw_low = false;
    bool agc_stalled = false;
    bool created = true;
    bool pipeline_alive = false;
    esp_cam_sensor_format_t fmt_720p;
    esp_ipa_state_t *state;
    app_sparm_ctx_t app_ctx = {
        .fps = 30,
    };

    setUp();
    TEST_ESP_OK(example_video_init());
    TEST_ASSERT_TRUE(esp_video_isp_pipeline_is_initialized());

    fd = open(TEST_APP_VIDEO_DEVICE, O_RDWR);
    TEST_ASSERT_GREATER_OR_EQUAL(0, fd);

    if (!find_sc2336_format(fd, SC2336_FMT_720P, &fmt_720p)) {
        close(fd);
        TEST_ESP_OK(example_video_deinit());
        TEST_IGNORE_MESSAGE("SC2336 720p format is not enumerated");
    }

    TEST_ESP_OK(ioctl(fd, VIDIOC_S_SENSOR_FMT, &fmt_720p));
    start_capture(fd);

    state = calloc(1, sizeof(*state));
    TEST_ASSERT_NOT_NULL(state);
    for (int i = 0; i < 30; i++) {
        vTaskDelay(pdMS_TO_TICKS(100));
        TEST_ESP_OK(esp_video_isp_pipeline_get_ipa_state(state));
        if (state->agc.slow_shutter_low) {
            saw_low = true;
            break;
        }
    }
    if (!saw_low) {
        app_sparm_cleanup_capture(fd, state);
        TEST_IGNORE_MESSAGE("SC2336 IPA slow shutter did not enter the low-FPS tier");
    }

    app_ctx.fd = fd;
    esp_video_isp_pipeline_test_arm_ipa_sparm_stall();
    agc_stalled = esp_video_isp_pipeline_test_wait_ipa_sparm_stall(10000);
    if (agc_stalled) {
        esp_video_isp_pipeline_test_arm_hw_fps_publish_stall();
        s_fail_next_app_sparm_create = true;
        created = app_sparm_create(&app_ctx) == pdPASS;
    }

    app_sparm_release_stalls();
    pipeline_alive = esp_video_isp_pipeline_get_ipa_state(state) == ESP_OK;
    app_sparm_cleanup_capture(fd, state);

    if (!agc_stalled) {
        TEST_IGNORE_MESSAGE("AGC did not issue VIDIOC_S_PARM during the stall window");
    }
    TEST_ASSERT_FALSE(created);
    TEST_ASSERT_TRUE(pipeline_alive);
}

/*
 * Hold AGC after the sensor write to 20 fps and before the IPA notify, then
 * submit app 30 fps. Observe with atomics that the app ioctl stays blocked
 * on the camera mutex. Release the stall, join the app task, clean up, then
 * assert that hardware is 30 fps and slow shutter rematches exactly once.
 */
TEST_CASE("SC2336 app S_PARM after AGC sensor write rematches 30 fps once", "[video][isp_pipeline][sc2336]")
{
    int fd;
    const uint32_t low_fps = 20;
    const uint32_t full_fps = 30;
    bool saw_low = false;
    bool agc_stalled = false;
    bool created = false;
    bool joined = false;
    bool timed_out = false;
    bool task_failed = false;
    bool app_blocked = false;
    uint32_t reset_before = 0;
    uint32_t reset_after = 0;
    uint32_t reset_later = 0;
    uint32_t cur_fps = 0;
    uint32_t elapsed = 0;
    esp_cam_sensor_format_t fmt_720p;
    esp_ipa_state_t *state;
    app_sparm_ctx_t *app_ctx = NULL;
    struct v4l2_streamparm sparm = {
        .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
        .parm.capture.capability = V4L2_CAP_TIMEPERFRAME,
        .parm.capture.timeperframe.numerator = 1,
        .parm.capture.timeperframe.denominator = low_fps,
    };

    setUp();
    TEST_ESP_OK(example_video_init());
    TEST_ASSERT_TRUE(esp_video_isp_pipeline_is_initialized());

    fd = open(TEST_APP_VIDEO_DEVICE, O_RDWR);
    TEST_ASSERT_GREATER_OR_EQUAL(0, fd);

    if (!find_sc2336_format(fd, SC2336_FMT_720P, &fmt_720p)) {
        close(fd);
        TEST_ESP_OK(example_video_deinit());
        TEST_IGNORE_MESSAGE("SC2336 720p format is not enumerated");
    }

    TEST_ESP_OK(ioctl(fd, VIDIOC_S_SENSOR_FMT, &fmt_720p));
    start_capture(fd);

    state = calloc(1, sizeof(*state));
    TEST_ASSERT_NOT_NULL(state);
    esp_video_isp_pipeline_clear_slow_shutter_reset_count();
    for (int i = 0; i < 30; i++) {
        vTaskDelay(pdMS_TO_TICKS(100));
        TEST_ESP_OK(esp_video_isp_pipeline_get_ipa_state(state));
        if (state->agc.slow_shutter_low) {
            saw_low = true;
            break;
        }
    }
    if (!saw_low) {
        app_sparm_cleanup_capture(fd, state);
        TEST_IGNORE_MESSAGE("SC2336 IPA slow shutter did not enter the low-FPS tier");
    }

    sparm.parm.capture.timeperframe.denominator = full_fps;
    TEST_ESP_OK(ioctl(fd, VIDIOC_S_PARM, &sparm));
    {
        bool rematched = false;

        for (int i = 0; i < 20; i++) {
            vTaskDelay(pdMS_TO_TICKS(50));
            memset(state, 0, sizeof(*state));
            TEST_ESP_OK(esp_video_isp_pipeline_get_ipa_state(state));
            if (!state->agc.slow_shutter_low) {
                rematched = true;
                break;
            }
        }
        TEST_ASSERT_TRUE(rematched);
    }

    app_ctx = app_sparm_ctx_create(fd, full_fps);
    TEST_ASSERT_NOT_NULL(app_ctx);

    reset_before = esp_video_isp_pipeline_get_slow_shutter_reset_count();
    esp_video_isp_pipeline_test_arm_ipa_hw_write_stall();
    agc_stalled = esp_video_isp_pipeline_test_wait_ipa_hw_write_stall(10000);
    if (agc_stalled) {
        created = app_sparm_create(app_ctx) == pdPASS;
        if (created) {
            vTaskDelay(pdMS_TO_TICKS(50));
            app_blocked = !app_ctx->done;
        }
    }

    app_sparm_release_stalls();
    if (created) {
        joined = app_sparm_join_until_done(app_ctx, &timed_out);
        task_failed = app_ctx->failed;
    }

    if (joined && !task_failed) {
        while (elapsed <= 1000) {
            cur_fps = esp_video_isp_pipeline_get_sensor_cur_fps();
            reset_after = esp_video_isp_pipeline_get_slow_shutter_reset_count();
            if (cur_fps == full_fps && reset_after != reset_before) {
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(10));
            elapsed += 10;
        }
        vTaskDelay(pdMS_TO_TICKS(100));
        reset_later = esp_video_isp_pipeline_get_slow_shutter_reset_count();
        cur_fps = esp_video_isp_pipeline_get_sensor_cur_fps();
    }

    if (!created || joined) {
        app_sparm_ctx_destroy(app_ctx);
        app_ctx = NULL;
        app_sparm_cleanup_capture(fd, state);
    }

    if (!agc_stalled) {
        TEST_IGNORE_MESSAGE("AGC did not write sensor FPS during the stall window");
    }
    TEST_ASSERT_TRUE(created);
    TEST_ASSERT_TRUE(app_blocked);
    TEST_ASSERT_TRUE(joined);
    TEST_ASSERT_FALSE(timed_out);
    TEST_ASSERT_FALSE(task_failed);
    TEST_ASSERT_EQUAL_UINT32(full_fps, cur_fps);
    TEST_ASSERT_EQUAL_UINT32(reset_before + 1, reset_after);
    TEST_ASSERT_EQUAL_UINT32(reset_before + 1, reset_later);
}
#endif /* CONFIG_ESP_VIDEO_TEST_HOOKS */
#endif /* ESP_VIDEO_FPS_CTRL_HW_ENABLED */

TEST_CASE("SC2336 stream start keeps preset exposure and gain", "[video][isp_pipeline][sc2336]")
{
    int fd;
    int32_t gain;
    int32_t exposure;
    int32_t gain_before;
    int32_t exposure_before;
    int32_t gain_applied;
    int32_t exposure_applied;
    struct v4l2_query_ext_ctrl gain_qctrl;
    struct v4l2_query_ext_ctrl exposure_qctrl;
    esp_cam_sensor_format_t fmt_720p;
    esp_ipa_state_t *state;

    setUp();
    TEST_ESP_OK(example_video_init());
    TEST_ASSERT_TRUE(esp_video_isp_pipeline_is_initialized());

    fd = open(TEST_APP_VIDEO_DEVICE, O_RDWR);
    TEST_ASSERT_GREATER_OR_EQUAL(0, fd);

    if (!find_sc2336_format(fd, SC2336_FMT_720P, &fmt_720p)) {
        close(fd);
        TEST_ESP_OK(example_video_deinit());
        TEST_IGNORE_MESSAGE("SC2336 720p format is not enumerated");
    }

    TEST_ESP_OK(ioctl(fd, VIDIOC_S_SENSOR_FMT, &fmt_720p));
    TEST_ESP_OK(esp_video_isp_pipeline_set_agc_status(ESP_VIDEO_ISP_PIPELINE_AGC_DISABLE));

    gain = sc2336_non_default(fd, V4L2_CID_GAIN, &gain_qctrl);
    exposure = sc2336_non_default(fd, V4L2_CID_EXPOSURE, &exposure_qctrl);
    sc2336_set_ctrl(fd, V4L2_CID_USER_CLASS, V4L2_CID_GAIN, gain);
    sc2336_set_ctrl(fd, V4L2_CID_CAMERA_CLASS, V4L2_CID_EXPOSURE, exposure);
    gain_before = sc2336_get_ctrl(fd, V4L2_CID_USER_CLASS, V4L2_CID_GAIN);
    exposure_before = sc2336_get_ctrl(fd, V4L2_CID_CAMERA_CLASS, V4L2_CID_EXPOSURE);
    TEST_ASSERT_EQUAL_INT32(gain, gain_before);
    TEST_ASSERT_EQUAL_INT32(exposure, exposure_before);

    start_capture(fd);
    vTaskDelay(pdMS_TO_TICKS(500));
    TEST_ASSERT_EQUAL_INT32(gain_before, sc2336_get_ctrl(fd, V4L2_CID_USER_CLASS, V4L2_CID_GAIN));
    TEST_ASSERT_EQUAL_INT32(exposure_before, sc2336_get_ctrl(fd, V4L2_CID_CAMERA_CLASS, V4L2_CID_EXPOSURE));

    stop_capture(fd);

    /* Put the sensor back to defaults, then let AGC apply its own non-default pair. */
    sc2336_set_ctrl(fd, V4L2_CID_USER_CLASS, V4L2_CID_GAIN, (int32_t)gain_qctrl.default_value);
    sc2336_set_ctrl(fd, V4L2_CID_CAMERA_CLASS, V4L2_CID_EXPOSURE, (int32_t)exposure_qctrl.default_value);
    TEST_ESP_OK(esp_video_isp_pipeline_set_agc_status(ESP_VIDEO_ISP_PIPELINE_AGC_ENABLE));
    TEST_ESP_OK(esp_video_isp_pipeline_set_agc_meter_target_offset(ESP_IPA_AGC_METER_TARGET_OFFSET_MAX));

    start_capture(fd);
    wait_sc2336_agc_pair(fd, (int32_t)exposure_qctrl.default_value, (int32_t)gain_qctrl.default_value);
    TEST_ESP_OK(esp_video_isp_pipeline_set_agc_status(ESP_VIDEO_ISP_PIPELINE_AGC_DISABLE));
    vTaskDelay(pdMS_TO_TICKS(200));
    /* Freeze the pair that remains after disable. Save, restore, and the next
     * stream start compare against these readings, not the poll samples.
     */
    gain_applied = sc2336_get_ctrl(fd, V4L2_CID_USER_CLASS, V4L2_CID_GAIN);
    exposure_applied = sc2336_get_ctrl(fd, V4L2_CID_CAMERA_CLASS, V4L2_CID_EXPOSURE);
    /* This pair is what set_ipa_state() must write back. If both are the
     * defaults, a stream start that also writes the defaults still matches.
     */
    if (gain_applied == (int32_t)gain_qctrl.default_value &&
            exposure_applied == (int32_t)exposure_qctrl.default_value) {
        printf("IPA exposure %" PRIi32 " gain %" PRIi32 " still at defaults\n",
               exposure_applied, gain_applied);
    }
    TEST_ASSERT_TRUE(gain_applied != (int32_t)gain_qctrl.default_value ||
                     exposure_applied != (int32_t)exposure_qctrl.default_value);

    state = calloc(1, sizeof(*state));
    TEST_ASSERT_NOT_NULL(state);
    TEST_ESP_OK(esp_video_isp_pipeline_get_ipa_state(state));
    stop_capture(fd);

    /*
     * Rebuild the pipeline before restore. Writing the sensor defaults on this
     * same pipeline leaves prev_gain_index and prev_exposure_val at the saved
     * values, so set_ipa_state() drops the write.
     */
    TEST_ESP_OK(restart_sc2336_isp_pipeline());
    int32_t gain_rebuilt = sc2336_get_ctrl(fd, V4L2_CID_USER_CLASS, V4L2_CID_GAIN);
    int32_t exposure_rebuilt = sc2336_get_ctrl(fd, V4L2_CID_CAMERA_CLASS, V4L2_CID_EXPOSURE);
    /* Rebuild re-applies IPA init, so the readings need not match the saved pair. */
    TEST_ASSERT_TRUE(gain_rebuilt != gain_applied || exposure_rebuilt != exposure_applied);

    TEST_ESP_OK(esp_video_isp_pipeline_set_ipa_state(state));
    TEST_ASSERT_EQUAL_INT32(gain_applied, sc2336_get_ctrl(fd, V4L2_CID_USER_CLASS, V4L2_CID_GAIN));
    TEST_ASSERT_EQUAL_INT32(exposure_applied, sc2336_get_ctrl(fd, V4L2_CID_CAMERA_CLASS, V4L2_CID_EXPOSURE));

    start_capture(fd);
    vTaskDelay(pdMS_TO_TICKS(500));
    TEST_ASSERT_EQUAL_INT32(gain_applied, sc2336_get_ctrl(fd, V4L2_CID_USER_CLASS, V4L2_CID_GAIN));
    TEST_ASSERT_EQUAL_INT32(exposure_applied, sc2336_get_ctrl(fd, V4L2_CID_CAMERA_CLASS, V4L2_CID_EXPOSURE));

    stop_capture(fd);
    free(state);
    close(fd);
    TEST_ESP_OK(example_video_deinit());
}

#if ESP_VIDEO_FPS_CTRL_HW_ENABLED
/*
 * Ground truth at mode max_fps after set_fps (tline_ns / driver VTS), not the
 * format-table VTS that may still be in place before the first S_PARM.
 */
static uint32_t sc2336_full_max_after_fps_roundtrip(int fd, uint32_t full_fps, uint32_t low_fps)
{
    struct v4l2_streamparm sparm = {
        .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
        .parm.capture.capability = V4L2_CAP_TIMEPERFRAME,
        .parm.capture.timeperframe.numerator = 1,
        .parm.capture.timeperframe.denominator = low_fps,
    };
    uint32_t full_max_us;

    TEST_ESP_OK(ioctl(fd, VIDIOC_S_PARM, &sparm));
    sparm.parm.capture.timeperframe.denominator = full_fps;
    TEST_ESP_OK(ioctl(fd, VIDIOC_S_PARM, &sparm));
    full_max_us = query_sensor_max_exposure_us(fd);
    TEST_ASSERT_GREATER_THAN(0, full_max_us);
    sparm.parm.capture.timeperframe.denominator = low_fps;
    TEST_ESP_OK(ioctl(fd, VIDIOC_S_PARM, &sparm));
    return full_max_us;
}
#endif /* ESP_VIDEO_FPS_CTRL_HW_ENABLED */

#if CONFIG_CAMERA_SC2336_MIPI_RAW8_1024X600_30FPS && ESP_VIDEO_FPS_CTRL_HW_ENABLED
/*
 * 1024x600 table VTS (1000) and pclk/hts (~1167 at 30 fps) disagree with
 * driver tline_ns VTS (1001/1501 at 30/20). Cold ISP init while already at
 * 20 fps must use the driver full-rate ceiling (same as a real 30 fps QUERY:
 * 995 lines / ~33166 µs), not ISP pclk-based under-estimate (~30399 µs).
 */
TEST_CASE("SC2336 1024x600 low FPS cold start uses driver full-rate ceiling", "[video][isp_pipeline][sc2336]")
{
    int fd;
    const uint32_t low_fps = 20;
    const uint32_t full_fps = 30;
    uint32_t expect_full_us;
    uint32_t low_max_us;
    esp_cam_sensor_format_t fmt_1024;
    esp_video_isp_pipeline_sensor_ae_t ae = {0};
    struct v4l2_streamparm sparm = {
        .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
        .parm.capture.capability = V4L2_CAP_TIMEPERFRAME,
        .parm.capture.timeperframe.numerator = 1,
        .parm.capture.timeperframe.denominator = low_fps,
    };

    setUp();
    TEST_ESP_OK(example_video_init());
    TEST_ASSERT_TRUE(esp_video_isp_pipeline_is_initialized());

    fd = open(TEST_APP_VIDEO_DEVICE, O_RDWR);
    TEST_ASSERT_GREATER_OR_EQUAL(0, fd);

    if (!find_sc2336_format(fd, SC2336_FMT_1024X600, &fmt_1024)) {
        close(fd);
        TEST_ESP_OK(example_video_deinit());
        TEST_IGNORE_MESSAGE("SC2336 1024x600 format is not enumerated");
    }

    TEST_ESP_OK(ioctl(fd, VIDIOC_S_SENSOR_FMT, &fmt_1024));
    expect_full_us = sc2336_full_max_after_fps_roundtrip(fd, full_fps, low_fps);
    low_max_us = query_sensor_max_exposure_us(fd);
    TEST_ASSERT_GREATER_THAN(expect_full_us, low_max_us);

    TEST_ESP_OK(ioctl(fd, VIDIOC_S_PARM, &sparm));
    start_capture(fd);
    TEST_ESP_OK(restart_sc2336_isp_pipeline());
    wait_sensor_max_exposure(low_max_us);

    TEST_ESP_OK(esp_video_isp_pipeline_get_sensor_ae_sized(&ae, sizeof(ae)));
    TEST_ASSERT_EQUAL_UINT32(low_max_us, ae.max_exposure_us);
    TEST_ASSERT_EQUAL_UINT32(expect_full_us, ae.full_max_exposure_us);

    stop_capture(fd);
    close(fd);
    TEST_ESP_OK(example_video_deinit());
}

/*
 * Same nominal 30 fps must not reuse the previous mode's full_max when
 * switching 720p ↔ 1024x600. Keep the same ISP instance (no restart) so the
 * driver FULL_MAX query (and mode cache fallback) tracks the new format.
 */
TEST_CASE("SC2336 same-fps format switch refreshes full-rate ceiling", "[video][isp_pipeline][sc2336]")
{
    int fd;
    const uint32_t low_fps = 20;
    const uint32_t full_fps = 30;
    uint32_t full_720_us;
    uint32_t full_1024_us;
    uint32_t low_max_us;
    esp_cam_sensor_format_t fmt_720p;
    esp_cam_sensor_format_t fmt_1024;
    esp_video_isp_pipeline_sensor_ae_t ae = {0};
    struct v4l2_streamparm sparm = {
        .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
        .parm.capture.capability = V4L2_CAP_TIMEPERFRAME,
        .parm.capture.timeperframe.numerator = 1,
        .parm.capture.timeperframe.denominator = low_fps,
    };

    setUp();
    TEST_ESP_OK(example_video_init());
    TEST_ASSERT_TRUE(esp_video_isp_pipeline_is_initialized());

    fd = open(TEST_APP_VIDEO_DEVICE, O_RDWR);
    TEST_ASSERT_GREATER_OR_EQUAL(0, fd);

    if (!find_sc2336_format(fd, SC2336_FMT_720P, &fmt_720p) ||
            !find_sc2336_format(fd, SC2336_FMT_1024X600, &fmt_1024)) {
        close(fd);
        TEST_ESP_OK(example_video_deinit());
        TEST_IGNORE_MESSAGE("SC2336 720p or 1024x600 format is not enumerated");
    }

    TEST_ESP_OK(ioctl(fd, VIDIOC_S_SENSOR_FMT, &fmt_720p));
    full_720_us = query_sensor_max_exposure_us(fd);
    TEST_ESP_OK(ioctl(fd, VIDIOC_S_PARM, &sparm));
    start_capture(fd);
    wait_sensor_max_exposure(query_sensor_max_exposure_us(fd));
    TEST_ESP_OK(esp_video_isp_pipeline_get_sensor_ae_sized(&ae, sizeof(ae)));
    TEST_ASSERT_EQUAL_UINT32(full_720_us, ae.full_max_exposure_us);
    stop_capture(fd);

    TEST_ESP_OK(ioctl(fd, VIDIOC_S_SENSOR_FMT, &fmt_1024));
    full_1024_us = sc2336_full_max_after_fps_roundtrip(fd, full_fps, low_fps);
    TEST_ASSERT_NOT_EQUAL(full_720_us, full_1024_us);
    low_max_us = query_sensor_max_exposure_us(fd);

    start_capture(fd);
    wait_sensor_max_exposure(low_max_us);
    memset(&ae, 0, sizeof(ae));
    TEST_ESP_OK(esp_video_isp_pipeline_get_sensor_ae_sized(&ae, sizeof(ae)));
    TEST_ASSERT_EQUAL_UINT32(low_max_us, ae.max_exposure_us);
    TEST_ASSERT_EQUAL_UINT32(full_1024_us, ae.full_max_exposure_us);
    TEST_ASSERT_NOT_EQUAL(full_720_us, ae.full_max_exposure_us);

    stop_capture(fd);
    close(fd);
    TEST_ESP_OK(example_video_deinit());
}

#if CONFIG_CAMERA_SC2336_TEST_HOOKS
/*
 * Partial VTS write (L ok / H fail) on 20→30 leaves mixed 0x05e9: G_PARM still
 * 20 while QUERY max is 1507. Rebuilding ISP must not scale that max by 20/30
 * (1004 lines); it must match the driver full-rate ceiling after a clean 30 fps
 * restore (995 lines / ~33166 µs).
 */
TEST_CASE("SC2336 mixed VTS rebuild keeps driver full-rate ceiling", "[video][isp_pipeline][sc2336]")
{
    int fd;
    const uint32_t low_fps = 20;
    const uint32_t full_fps = 30;
    uint32_t low_max_us;
    uint32_t mixed_max_us;
    uint32_t isp_full_us;
    uint32_t driver_full_us;
    esp_cam_sensor_format_t fmt_1024;
    esp_video_isp_pipeline_sensor_ae_t ae = {0};
    struct v4l2_streamparm sparm = {
        .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
        .parm.capture.capability = V4L2_CAP_TIMEPERFRAME,
        .parm.capture.timeperframe.numerator = 1,
        .parm.capture.timeperframe.denominator = low_fps,
    };

    setUp();
    TEST_ESP_OK(example_video_init());
    TEST_ASSERT_TRUE(esp_video_isp_pipeline_is_initialized());

    fd = open(TEST_APP_VIDEO_DEVICE, O_RDWR);
    TEST_ASSERT_GREATER_OR_EQUAL(0, fd);

    if (!find_sc2336_format(fd, SC2336_FMT_1024X600, &fmt_1024)) {
        close(fd);
        TEST_ESP_OK(example_video_deinit());
        TEST_IGNORE_MESSAGE("SC2336 1024x600 format is not enumerated");
    }

    TEST_ESP_OK(ioctl(fd, VIDIOC_S_SENSOR_FMT, &fmt_1024));
    TEST_ESP_OK(esp_video_isp_pipeline_set_agc_status(ESP_VIDEO_ISP_PIPELINE_AGC_DISABLE));
    TEST_ESP_OK(ioctl(fd, VIDIOC_S_PARM, &sparm));
    low_max_us = query_sensor_max_exposure_us(fd);
    TEST_ASSERT_GREATER_THAN(0, low_max_us);

    start_capture(fd);
    wait_sensor_max_exposure(low_max_us);

    sc2336_test_inject_fail_vts_h_writes(1);
    sparm.parm.capture.timeperframe.denominator = full_fps;
    TEST_ASSERT_EQUAL_INT(-1, ioctl(fd, VIDIOC_S_PARM, &sparm));

    mixed_max_us = query_sensor_max_exposure_us(fd);
    TEST_ASSERT_GREATER_THAN(low_max_us, mixed_max_us);

    memset(&sparm, 0, sizeof(sparm));
    sparm.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    TEST_ESP_OK(ioctl(fd, VIDIOC_G_PARM, &sparm));
    TEST_ASSERT_EQUAL_UINT32(low_fps, sparm.parm.capture.timeperframe.denominator /
                             sparm.parm.capture.timeperframe.numerator);

    {
        struct v4l2_query_ext_ctrl qctrl;

        memset(&qctrl, 0, sizeof(qctrl));
        qctrl.id = V4L2_CID_EXPOSURE;
        TEST_ESP_OK(ioctl(fd, VIDIOC_QUERY_EXT_CTRL, &qctrl));
        /* Old bug: scale mixed QUERY max by 20/30 → 1004 lines / ~33466 µs. */
        uint32_t wrong_full_us = (uint32_t)(((uint64_t)qctrl.maximum * low_fps / full_fps) *
                                            fmt_1024.isp_info->isp_v1_info.tline_ns / 1000ULL);

        TEST_ESP_OK(restart_sc2336_isp_pipeline());
        wait_sensor_max_exposure(mixed_max_us);
        memset(&ae, 0, sizeof(ae));
        TEST_ESP_OK(esp_video_isp_pipeline_get_sensor_ae_sized(&ae, sizeof(ae)));
        TEST_ASSERT_EQUAL_UINT32(mixed_max_us, ae.max_exposure_us);
        isp_full_us = ae.full_max_exposure_us;
        TEST_ASSERT_GREATER_THAN(0, isp_full_us);
        TEST_ASSERT_LESS_THAN(mixed_max_us, isp_full_us);
        TEST_ASSERT_NOT_EQUAL(wrong_full_us, isp_full_us);
    }

    sc2336_test_inject_fail_vts_h_writes(0);
    sparm.parm.capture.timeperframe.numerator = 1;
    sparm.parm.capture.timeperframe.denominator = full_fps;
    TEST_ESP_OK(ioctl(fd, VIDIOC_S_PARM, &sparm));
    driver_full_us = query_sensor_max_exposure_us(fd);
    TEST_ASSERT_EQUAL_UINT32(driver_full_us, isp_full_us);

    stop_capture(fd);
    close(fd);
    TEST_ESP_OK(example_video_deinit());
}
#endif /* CONFIG_CAMERA_SC2336_TEST_HOOKS */
#endif /* CONFIG_CAMERA_SC2336_MIPI_RAW8_1024X600_30FPS && ESP_VIDEO_FPS_CTRL_HW_ENABLED */

#if CONFIG_CAMERA_SC2336_TEST_HOOKS && ESP_VIDEO_FPS_CTRL_HW_ENABLED
/*
 * RAW8 720p: 30 fps commits VTS 0x04e3. A 21 fps request (0x06fa) that writes
 * the low byte and fails the high byte leaves 0x04fa. G_PARM ceils ~29.44 fps
 * to 30, QUERY max is 1268 lines, and the driver full-rate ceiling stays 1245.
 * After the first STARTED and the old notify are consumed, the same ISP
 * instance must read the mixed window back. A later unknown VTS must keep
 * that last known QUERY window and must not treat G_PARM failure as missing
 * hardware FPS control. Rebuild is not required for either check.
 */
TEST_CASE("SC2336 720p mixed VTS keeps driver full-rate ceiling when FPS rounds to 30", "[video][isp_pipeline][sc2336]")
{
    int fd;
    const uint32_t full_fps = 30;
    const uint32_t req_fps = 21;
    uint32_t full_max_lines;
    uint32_t mixed_max_lines;
    uint32_t full_max_us;
    uint32_t mixed_max_us;
    uint32_t mixed_frame_us;
    uint32_t unknown_frame_us;
    uint32_t driver_full_lines;
    esp_cam_sensor_format_t fmt_720p;
    esp_video_isp_pipeline_sensor_ae_t ae = {0};
    struct v4l2_query_ext_ctrl qctrl;
    struct v4l2_ext_controls controls;
    struct v4l2_ext_control control;
    struct v4l2_streamparm sparm = {
        .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
        .parm.capture.capability = V4L2_CAP_TIMEPERFRAME,
        .parm.capture.timeperframe.numerator = 1,
        .parm.capture.timeperframe.denominator = full_fps,
    };

    setUp();
    TEST_ESP_OK(example_video_init());
    TEST_ASSERT_TRUE(esp_video_isp_pipeline_is_initialized());

    fd = open(TEST_APP_VIDEO_DEVICE, O_RDWR);
    TEST_ASSERT_GREATER_OR_EQUAL(0, fd);

    if (!find_sc2336_format(fd, SC2336_FMT_720P, &fmt_720p)) {
        close(fd);
        TEST_ESP_OK(example_video_deinit());
        TEST_IGNORE_MESSAGE("SC2336 720p format is not enumerated");
    }

    TEST_ESP_OK(ioctl(fd, VIDIOC_S_SENSOR_FMT, &fmt_720p));
    TEST_ESP_OK(esp_video_isp_pipeline_set_agc_status(ESP_VIDEO_ISP_PIPELINE_AGC_DISABLE));
    TEST_ESP_OK(ioctl(fd, VIDIOC_S_PARM, &sparm));

    memset(&qctrl, 0, sizeof(qctrl));
    qctrl.id = V4L2_CID_EXPOSURE;
    TEST_ESP_OK(ioctl(fd, VIDIOC_QUERY_EXT_CTRL, &qctrl));
    full_max_lines = (uint32_t)qctrl.maximum;
    TEST_ASSERT_EQUAL_UINT32(1245, full_max_lines);

    memset(&controls, 0, sizeof(controls));
    memset(&control, 0, sizeof(control));
    controls.ctrl_class = V4L2_CID_CAMERA_CLASS;
    controls.count = 1;
    controls.controls = &control;
    control.id = V4L2_CID_CAMERA_FULL_MAX_EXPOSURE;
    TEST_ESP_OK(ioctl(fd, VIDIOC_G_EXT_CTRLS, &controls));
    driver_full_lines = (uint32_t)control.value;
    TEST_ASSERT_EQUAL_UINT32(1245, driver_full_lines);

    full_max_us = query_sensor_max_exposure_us(fd);
    TEST_ASSERT_EQUAL_UINT32(33199, full_max_us);

    start_capture(fd);
    /* First STARTED refreshes the sensor; the AE query then consumes the
     * initial 30 fps notify so the later failed S_PARM is the only stale event. */
    vTaskDelay(pdMS_TO_TICKS(200));
    wait_sensor_max_exposure(full_max_us);
    memset(&ae, 0, sizeof(ae));
    TEST_ESP_OK(esp_video_isp_pipeline_get_sensor_ae_sized(&ae, sizeof(ae)));
    TEST_ASSERT_EQUAL_UINT32(full_max_us, ae.max_exposure_us);
    TEST_ASSERT_EQUAL_UINT32(full_fps, esp_video_isp_pipeline_get_sensor_cur_fps());

    sc2336_test_inject_fail_vts_h_writes(1);
    sparm.parm.capture.timeperframe.denominator = req_fps;
    TEST_ASSERT_EQUAL_INT(-1, ioctl(fd, VIDIOC_S_PARM, &sparm));

    memset(&sparm, 0, sizeof(sparm));
    sparm.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    TEST_ESP_OK(ioctl(fd, VIDIOC_G_PARM, &sparm));
    TEST_ASSERT_EQUAL_UINT32(full_fps, sparm.parm.capture.timeperframe.denominator /
                             sparm.parm.capture.timeperframe.numerator);

    memset(&qctrl, 0, sizeof(qctrl));
    qctrl.id = V4L2_CID_EXPOSURE;
    TEST_ESP_OK(ioctl(fd, VIDIOC_QUERY_EXT_CTRL, &qctrl));
    mixed_max_lines = (uint32_t)qctrl.maximum;
    TEST_ASSERT_EQUAL_UINT32(1268, mixed_max_lines);
    mixed_max_us = query_sensor_max_exposure_us(fd);
    TEST_ASSERT_EQUAL_UINT32(33812, mixed_max_us);

    memset(&control, 0, sizeof(control));
    control.id = V4L2_CID_CAMERA_FULL_MAX_EXPOSURE;
    TEST_ESP_OK(ioctl(fd, VIDIOC_G_EXT_CTRLS, &controls));
    TEST_ASSERT_EQUAL_UINT32(1245, (uint32_t)control.value);

    memset(&control, 0, sizeof(control));
    control.id = V4L2_CID_CAMERA_FRAME_TIME_US;
    TEST_ESP_OK(ioctl(fd, VIDIOC_G_EXT_CTRLS, &controls));
    mixed_frame_us = (uint32_t)control.value;
    TEST_ASSERT_GREATER_THAN(0, mixed_frame_us);

    /* Same ISP instance: AE must follow the driver 1268-line window. */
    memset(&ae, 0, sizeof(ae));
    TEST_ESP_OK(esp_video_isp_pipeline_get_sensor_ae_sized(&ae, sizeof(ae)));
    TEST_ASSERT_EQUAL_UINT32(mixed_max_us, ae.max_exposure_us);
    TEST_ASSERT_EQUAL_UINT32(full_max_us, ae.full_max_exposure_us);
    TEST_ASSERT_NOT_EQUAL(mixed_max_us, ae.full_max_exposure_us);
    TEST_ASSERT_EQUAL_UINT32(full_fps, esp_video_isp_pipeline_get_sensor_cur_fps());

    /* Readback and restore both fail: driver VTS becomes unknown. Keep VTS
     * reads failing so QUERY cannot resync the live window yet. */
    sc2336_test_inject_fail_vts_h_writes(2);
    sc2336_test_inject_fail_vts_reads(32);
    sparm.parm.capture.capability = V4L2_CAP_TIMEPERFRAME;
    sparm.parm.capture.timeperframe.numerator = 1;
    sparm.parm.capture.timeperframe.denominator = req_fps;
    TEST_ASSERT_EQUAL_INT(-1, ioctl(fd, VIDIOC_S_PARM, &sparm));

    memset(&sparm, 0, sizeof(sparm));
    sparm.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    TEST_ASSERT_EQUAL_INT(-1, ioctl(fd, VIDIOC_G_PARM, &sparm));
    TEST_ASSERT_EQUAL_INT(EBUSY, errno);
    TEST_ASSERT_NOT_EQUAL(ESRCH, errno);

    memset(&qctrl, 0, sizeof(qctrl));
    qctrl.id = V4L2_CID_EXPOSURE;
    TEST_ASSERT_EQUAL_INT(-1, ioctl(fd, VIDIOC_QUERY_EXT_CTRL, &qctrl));
    TEST_ASSERT_EQUAL_INT(EBUSY, errno);

    memset(&control, 0, sizeof(control));
    control.id = V4L2_CID_CAMERA_FRAME_TIME_US;
    TEST_ESP_OK(ioctl(fd, VIDIOC_G_EXT_CTRLS, &controls));
    unknown_frame_us = (uint32_t)control.value;
    TEST_ASSERT_GREATER_THAN(mixed_frame_us, unknown_frame_us);

    memset(&ae, 0, sizeof(ae));
    TEST_ESP_OK(esp_video_isp_pipeline_get_sensor_ae_sized(&ae, sizeof(ae)));
    /* Refresh keeps the previous window while QUERY cannot confirm VTS. */
    TEST_ASSERT_EQUAL_UINT32(mixed_max_us, ae.max_exposure_us);
    TEST_ASSERT_EQUAL_UINT32(full_max_us, ae.full_max_exposure_us);
    /* Unknown timing is not missing FPS control: ISP must not invent 30 fps. */
    TEST_ASSERT_EQUAL_UINT32(0, esp_video_isp_pipeline_get_sensor_cur_fps());

    /* Recover on the same stream: VTS resync then a successful 30 fps write. */
    sc2336_test_inject_fail_vts_h_writes(0);
    sc2336_test_inject_fail_vts_reads(0);
    sparm.parm.capture.timeperframe.numerator = 1;
    sparm.parm.capture.timeperframe.denominator = full_fps;
    TEST_ESP_OK(ioctl(fd, VIDIOC_S_PARM, &sparm));
    wait_sensor_max_exposure(full_max_us);
    memset(&ae, 0, sizeof(ae));
    TEST_ESP_OK(esp_video_isp_pipeline_get_sensor_ae_sized(&ae, sizeof(ae)));
    TEST_ASSERT_EQUAL_UINT32(full_max_us, ae.max_exposure_us);
    TEST_ASSERT_EQUAL_UINT32(full_max_us, ae.full_max_exposure_us);
    TEST_ASSERT_EQUAL_UINT32(full_fps, esp_video_isp_pipeline_get_sensor_cur_fps());

    stop_capture(fd);
    close(fd);
    TEST_ESP_OK(example_video_deinit());
}
#endif /* TEST_HOOKS && ESP_VIDEO_FPS_CTRL_HW_ENABLED */

#if CONFIG_CAMERA_SC2336_MIPI_RAW10_1920X1080_25FPS_1_LANE && \
        CONFIG_CAMERA_SC2336_MIPI_RAW10_1920X1080_25FPS_2_LANE && \
        ESP_VIDEO_FPS_CTRL_HW_ENABLED
/*
 * RAW10 1080p@25 1-lane vs 2-lane share width/height/format/port/fps and the
 * same tline_ns/VTS contract (both ~39832 µs at 25 fps after driver set_fps),
 * but differ in lane_num/pclk/hts — the ISP mode cache key. Do not assert the
 * two full-rate ceilings differ (that broke after tline-based VTS). Instead:
 * require distinct mode identity fields, match each ISP full_max to that
 * format's driver readback, and after a same-ISP stop/format/10fps/start
 * switch require full_max == the 2-lane roundtrip ceiling (not a stale
 * 1-lane-only derivation path). Unequal-ceiling cache coverage stays in the
 * 720p ↔ 1024x600 case above.
 */
TEST_CASE("SC2336 1080p25 1lane to 2lane refreshes full_max mode cache", "[video][isp_pipeline][sc2336]")
{
    int fd;
    const uint32_t low_fps = 10;
    const uint32_t full_fps = 25;
    uint32_t full_1lane_us;
    uint32_t full_2lane_us;
    uint32_t low_2lane_us;
    esp_cam_sensor_format_t fmt_1lane;
    esp_cam_sensor_format_t fmt_2lane;
    esp_video_isp_pipeline_sensor_ae_t ae = {0};
    struct v4l2_streamparm sparm = {
        .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
        .parm.capture.capability = V4L2_CAP_TIMEPERFRAME,
        .parm.capture.timeperframe.numerator = 1,
        .parm.capture.timeperframe.denominator = full_fps,
    };

    setUp();
    TEST_ESP_OK(example_video_init());
    TEST_ASSERT_TRUE(esp_video_isp_pipeline_is_initialized());

    fd = open(TEST_APP_VIDEO_DEVICE, O_RDWR);
    TEST_ASSERT_GREATER_OR_EQUAL(0, fd);

    if (!find_sc2336_format(fd, SC2336_FMT_1080P25_1LANE, &fmt_1lane) ||
            !find_sc2336_format(fd, SC2336_FMT_1080P25_2LANE, &fmt_2lane)) {
        close(fd);
        TEST_ESP_OK(example_video_deinit());
        TEST_IGNORE_MESSAGE("SC2336 1080p25 1-lane or 2-lane format is not enumerated");
    }
    TEST_ASSERT_NOT_NULL(fmt_1lane.isp_info);
    TEST_ASSERT_NOT_NULL(fmt_2lane.isp_info);
    TEST_ASSERT_EQUAL_UINT32(fmt_1lane.width, fmt_2lane.width);
    TEST_ASSERT_EQUAL_UINT32(fmt_1lane.height, fmt_2lane.height);
    TEST_ASSERT_EQUAL_UINT32(fmt_1lane.format, fmt_2lane.format);
    TEST_ASSERT_EQUAL_UINT32(fmt_1lane.port, fmt_2lane.port);
    TEST_ASSERT_EQUAL_UINT32(fmt_1lane.fps, fmt_2lane.fps);
    TEST_ASSERT_EQUAL_UINT32(1, fmt_1lane.mipi_info.lane_num);
    TEST_ASSERT_EQUAL_UINT32(2, fmt_2lane.mipi_info.lane_num);
    TEST_ASSERT_NOT_EQUAL(fmt_1lane.isp_info->isp_v1_info.pclk, fmt_2lane.isp_info->isp_v1_info.pclk);
    TEST_ASSERT_NOT_EQUAL(fmt_1lane.isp_info->isp_v1_info.hts, fmt_2lane.isp_info->isp_v1_info.hts);

    TEST_ESP_OK(ioctl(fd, VIDIOC_S_SENSOR_FMT, &fmt_1lane));
    full_1lane_us = sc2336_full_max_after_fps_roundtrip(fd, full_fps, low_fps);
    TEST_ASSERT_GREATER_THAN(0, full_1lane_us);
    sparm.parm.capture.timeperframe.denominator = full_fps;
    TEST_ESP_OK(ioctl(fd, VIDIOC_S_PARM, &sparm));
    TEST_ASSERT_EQUAL_UINT32(full_1lane_us, query_sensor_max_exposure_us(fd));
    start_capture(fd);
    wait_sensor_max_exposure(full_1lane_us);
    TEST_ESP_OK(esp_video_isp_pipeline_get_sensor_ae_sized(&ae, sizeof(ae)));
    TEST_ASSERT_EQUAL_UINT32(full_1lane_us, ae.full_max_exposure_us);
    stop_capture(fd);

    TEST_ESP_OK(ioctl(fd, VIDIOC_S_SENSOR_FMT, &fmt_2lane));
    full_2lane_us = sc2336_full_max_after_fps_roundtrip(fd, full_fps, low_fps);
    TEST_ASSERT_GREATER_THAN(0, full_2lane_us);
    low_2lane_us = query_sensor_max_exposure_us(fd);
    TEST_ASSERT_GREATER_THAN(full_2lane_us, low_2lane_us);

    sparm.parm.capture.timeperframe.denominator = low_fps;
    TEST_ESP_OK(ioctl(fd, VIDIOC_S_PARM, &sparm));
    start_capture(fd);
    wait_sensor_max_exposure(low_2lane_us);
    memset(&ae, 0, sizeof(ae));
    TEST_ESP_OK(esp_video_isp_pipeline_get_sensor_ae_sized(&ae, sizeof(ae)));
    TEST_ASSERT_EQUAL_UINT32(low_2lane_us, ae.max_exposure_us);
    /* Must track the active format's driver ceiling after the mode switch. */
    TEST_ASSERT_EQUAL_UINT32(full_2lane_us, ae.full_max_exposure_us);

    stop_capture(fd);
    close(fd);
    TEST_ESP_OK(example_video_deinit());
}
#endif /* 1080p25 1-lane && 2-lane && ESP_VIDEO_FPS_CTRL_HW_ENABLED */

#endif /* CONFIG_CAMERA_SC2336 && formats */

#if CONFIG_CAMERA_SC2336 && CONFIG_CAMERA_SC2336_TEST_HOOKS && ESP_VIDEO_FPS_CTRL_HW_ENABLED
#define SC2336_TEST_REG_SHUTTER_H      0x3e00
#define SC2336_TEST_REG_SHUTTER_M      0x3e01
#define SC2336_TEST_REG_SHUTTER_L      0x3e02
#define SC2336_TEST_REG_DIG_COARSE_GAIN 0x3e06
#define SC2336_TEST_REG_DIG_FINE_GAIN  0x3e07
#define SC2336_TEST_REG_ANG_GAIN       0x3e09
#define SC2336_TEST_REG_VTS_H          0x320e
#define SC2336_TEST_REG_VTS_L          0x320f

static uint32_t sc2336_test_shutter_lines(uint8_t exp_h, uint8_t exp_m, uint8_t exp_l)
{
    return ((uint32_t)(exp_h & 0x0f) << 12) |
           ((uint32_t)exp_m << 4) |
           ((uint32_t)(exp_l >> 4) & 0x0f);
}

static uint32_t sc2336_test_query_exposure_max_lines(int fd)
{
    struct v4l2_query_ext_ctrl qctrl;

    memset(&qctrl, 0, sizeof(qctrl));
    qctrl.id = V4L2_CID_EXPOSURE;
    TEST_ESP_OK(ioctl(fd, VIDIOC_QUERY_EXT_CTRL, &qctrl));
    TEST_ASSERT_GREATER_THAN(0, qctrl.maximum);
    return (uint32_t)qctrl.maximum;
}

static void sc2336_test_assert_shutter_before_vts(uint32_t ceiling)
{
    uint8_t exp_h = 0;
    uint8_t exp_m = 0;
    uint8_t exp_l = 0;
    bool have_h = false;
    bool have_m = false;
    bool have_l = false;
    bool saw_vts = false;
    bool saw_shutter = false;
    unsigned n = sc2336_test_sccb_log_count();

    TEST_ASSERT_GREATER_THAN(0, n);
    for (unsigned i = 0; i < n; i++) {
        uint16_t reg = 0;
        uint8_t val = 0;
        bool is_write = false;

        TEST_ASSERT_TRUE(sc2336_test_sccb_log_get(i, &reg, &val, &is_write));
        if (!is_write) {
            continue;
        }
        if (reg == SC2336_TEST_REG_VTS_H || reg == SC2336_TEST_REG_VTS_L) {
            saw_vts = true;
            continue;
        }
        if (saw_vts) {
            continue;
        }
        if (reg == SC2336_TEST_REG_SHUTTER_H) {
            exp_h = val;
            have_h = true;
        } else if (reg == SC2336_TEST_REG_SHUTTER_M) {
            exp_m = val;
            have_m = true;
        } else if (reg == SC2336_TEST_REG_SHUTTER_L) {
            exp_l = val;
            have_l = true;
        }
        if (have_h && have_m && have_l) {
            TEST_ASSERT_LESS_OR_EQUAL_UINT32(ceiling, sc2336_test_shutter_lines(exp_h, exp_m, exp_l));
            saw_shutter = true;
            have_h = false;
            have_m = false;
            have_l = false;
        }
    }
    TEST_ASSERT_TRUE(saw_shutter);
    TEST_ASSERT_TRUE(saw_vts);
}

static void sc2336_test_clear_hooks(void)
{
    sc2336_test_inject_fail_exp_reads(0);
    sc2336_test_force_exposure_unknown(false);
    sc2336_test_inject_fail_vts_h_writes(0);
    sc2336_test_inject_fail_vts_l_writes(0);
    sc2336_test_inject_fail_vts_reads(0);
    sc2336_test_inject_sccb_delay_ms(0);
    sc2336_test_sccb_log_stop();
}

static bool sc2336_test_log_has_shutter_write(void)
{
    unsigned n = sc2336_test_sccb_log_count();

    for (unsigned i = 0; i < n; i++) {
        uint16_t reg = 0;
        uint8_t val = 0;
        bool is_write = false;

        if (!sc2336_test_sccb_log_get(i, &reg, &val, &is_write) || !is_write) {
            continue;
        }
        if (reg == SC2336_TEST_REG_SHUTTER_H || reg == SC2336_TEST_REG_SHUTTER_M ||
                reg == SC2336_TEST_REG_SHUTTER_L) {
            return true;
        }
    }
    return false;
}

static bool sc2336_test_log_has_gain_write(void)
{
    unsigned n = sc2336_test_sccb_log_count();

    for (unsigned i = 0; i < n; i++) {
        uint16_t reg = 0;
        uint8_t val = 0;
        bool is_write = false;

        if (!sc2336_test_sccb_log_get(i, &reg, &val, &is_write) || !is_write) {
            continue;
        }
        if (reg == SC2336_TEST_REG_DIG_COARSE_GAIN || reg == SC2336_TEST_REG_DIG_FINE_GAIN ||
                reg == SC2336_TEST_REG_ANG_GAIN) {
            return true;
        }
    }
    return false;
}

/*
 * 720p 20→30 fps: low-byte VTS write fails, high byte commits, then readback
 * and restore also fail. Hardware VTS is 0x0454 (1102 lines). While the window
 * stays unknown, both V4L2 exposure set and the sensor driver entry must not
 * write a 1600-line shutter. After recovery, QUERY and SET follow the measured
 * 1102-line ceiling.
 */
TEST_CASE("SC2336 unknown short VTS refuses over-limit shutter until resync", "[video][isp_pipeline][sc2336]")
{
    int fd;
    const uint32_t full_fps = 30;
    const uint32_t low_fps = 20;
    const uint32_t over_limit = 1600;
    const uint32_t live_max = 1102;
    uint32_t ceiling_20;
    uint32_t exp_val;
    esp_video_cam_t cam;
    esp_cam_sensor_format_t fmt_720p;
    struct v4l2_query_ext_ctrl qctrl;
    struct v4l2_ext_controls controls;
    struct v4l2_ext_control control;
    struct v4l2_streamparm sparm = {
        .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
        .parm.capture.capability = V4L2_CAP_TIMEPERFRAME,
        .parm.capture.timeperframe.numerator = 1,
        .parm.capture.timeperframe.denominator = low_fps,
    };

    setUp();
    TEST_ESP_OK(example_video_init());
    TEST_ASSERT_TRUE(esp_video_isp_pipeline_is_initialized());

    fd = open(TEST_APP_VIDEO_DEVICE, O_RDWR);
    TEST_ASSERT_GREATER_OR_EQUAL(0, fd);

    if (!find_sc2336_format(fd, SC2336_FMT_720P, &fmt_720p)) {
        close(fd);
        TEST_ESP_OK(example_video_deinit());
        TEST_IGNORE_MESSAGE("SC2336 720p format is not enumerated");
    }

    TEST_ESP_OK(ioctl(fd, VIDIOC_S_SENSOR_FMT, &fmt_720p));
    TEST_ESP_OK(esp_video_isp_pipeline_set_agc_status(ESP_VIDEO_ISP_PIPELINE_AGC_DISABLE));
    TEST_ESP_OK(ioctl(fd, VIDIOC_S_PARM, &sparm));
    ceiling_20 = sc2336_test_query_exposure_max_lines(fd);
    TEST_ASSERT_GREATER_THAN_UINT32(over_limit, ceiling_20);

    start_capture(fd);
    vTaskDelay(pdMS_TO_TICKS(200));

    sc2336_test_inject_fail_vts_l_writes(2);
    sc2336_test_inject_fail_vts_reads(32);
    sparm.parm.capture.timeperframe.denominator = full_fps;
    TEST_ASSERT_EQUAL_INT(-1, ioctl(fd, VIDIOC_S_PARM, &sparm));

    memset(&sparm, 0, sizeof(sparm));
    sparm.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    TEST_ASSERT_EQUAL_INT(-1, ioctl(fd, VIDIOC_G_PARM, &sparm));
    TEST_ASSERT_EQUAL_INT(EBUSY, errno);

    memset(&qctrl, 0, sizeof(qctrl));
    qctrl.id = V4L2_CID_EXPOSURE;
    TEST_ASSERT_EQUAL_INT(-1, ioctl(fd, VIDIOC_QUERY_EXT_CTRL, &qctrl));
    TEST_ASSERT_EQUAL_INT(EBUSY, errno);

    memset(&controls, 0, sizeof(controls));
    memset(&control, 0, sizeof(control));
    controls.ctrl_class = V4L2_CID_CAMERA_CLASS;
    controls.count = 1;
    controls.controls = &control;
    control.id = V4L2_CID_EXPOSURE;
    control.value = (int32_t)over_limit;
    sc2336_test_sccb_log_reset();
    TEST_ASSERT_EQUAL_INT(-1, ioctl(fd, VIDIOC_S_EXT_CTRLS, &controls));
    TEST_ASSERT_EQUAL_INT(EBUSY, errno);
    sc2336_test_sccb_log_stop();
    TEST_ASSERT_FALSE(sc2336_test_log_has_shutter_write());

    /* V4L2 set queries the exposure desc first and never reaches the sensor
     * setter while VTS reads fail. Call the driver entry directly. */
    TEST_ESP_OK(esp_video_device_common_get_video_cam("MIPI-CSI", &cam));
    TEST_ASSERT_NOT_NULL(cam.sensor);
    exp_val = over_limit;
    sc2336_test_inject_fail_vts_reads(32);
    sc2336_test_sccb_log_reset();
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE,
                      esp_cam_sensor_set_para_value(cam.sensor, ESP_CAM_SENSOR_EXPOSURE_VAL,
                              &exp_val, sizeof(exp_val)));
    sc2336_test_sccb_log_stop();
    TEST_ASSERT_FALSE(sc2336_test_log_has_shutter_write());

    /* GROUP_EXP_GAIN must also abort on unknown VTS without writing gain or
     * corrupting ESP_ERR_INVALID_STATE via bitwise OR. */
    {
        uint32_t orig_gain = 0;
        uint32_t after_gain = 0;
        esp_cam_sensor_gh_exp_gain_t gh = {0};

        TEST_ESP_OK(esp_cam_sensor_get_para_value(cam.sensor, ESP_CAM_SENSOR_GAIN,
                    &orig_gain, sizeof(orig_gain)));
        gh.exposure_val = over_limit;
        gh.gain_index = orig_gain + 1;
        sc2336_test_inject_fail_vts_reads(32);
        sc2336_test_sccb_log_reset();
        TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE,
                          esp_cam_sensor_set_para_value(cam.sensor, ESP_CAM_SENSOR_GROUP_EXP_GAIN,
                                  &gh, sizeof(gh)));
        sc2336_test_sccb_log_stop();
        TEST_ASSERT_FALSE(sc2336_test_log_has_shutter_write());
        TEST_ASSERT_FALSE(sc2336_test_log_has_gain_write());
        TEST_ESP_OK(esp_cam_sensor_get_para_value(cam.sensor, ESP_CAM_SENSOR_GAIN,
                    &after_gain, sizeof(after_gain)));
        TEST_ASSERT_EQUAL_UINT32(orig_gain, after_gain);
    }

    /* Recover: QUERY resyncs 0x0454, SET accepts 1102 and rejects 1600. */
    sc2336_test_clear_hooks();
    TEST_ASSERT_EQUAL_UINT32(live_max, sc2336_test_query_exposure_max_lines(fd));
    sc2336_set_ctrl(fd, V4L2_CID_CAMERA_CLASS, V4L2_CID_EXPOSURE, (int32_t)live_max);
    TEST_ASSERT_EQUAL_INT32((int32_t)live_max, sc2336_get_ctrl(fd, V4L2_CID_CAMERA_CLASS, V4L2_CID_EXPOSURE));

    control.value = (int32_t)over_limit;
    TEST_ASSERT_EQUAL_INT(-1, ioctl(fd, VIDIOC_S_EXT_CTRLS, &controls));
    TEST_ASSERT_EQUAL_INT(EINVAL, errno);
    TEST_ASSERT_EQUAL_INT32((int32_t)live_max, sc2336_get_ctrl(fd, V4L2_CID_CAMERA_CLASS, V4L2_CID_EXPOSURE));

    stop_capture(fd);
    close(fd);
    TEST_ESP_OK(example_video_deinit());
}

/*
 * 30→20 fps with a stale exposure cache: fallback shutter writes must stay
 * inside the live 30 fps window until VTS is lengthened. Covers VTS high-byte
 * write failure as well.
 */
TEST_CASE("SC2336 downshift keeps shutter inside current VTS until commit", "[video][isp_pipeline][sc2336]")
{
    int fd;
    const uint32_t full_fps = 30;
    const uint32_t low_fps = 20;
    uint32_t ceiling_30;
    esp_cam_sensor_format_t sensor_fmt;
    struct v4l2_streamparm sparm = {
        .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
        .parm.capture.capability = V4L2_CAP_TIMEPERFRAME,
        .parm.capture.timeperframe.numerator = 1,
        .parm.capture.timeperframe.denominator = full_fps,
    };

    setUp();
    TEST_ESP_OK(example_video_init());
    TEST_ASSERT_TRUE(esp_video_isp_pipeline_is_initialized());

    fd = open(TEST_APP_VIDEO_DEVICE, O_RDWR);
    TEST_ASSERT_GREATER_OR_EQUAL(0, fd);

    memset(&sensor_fmt, 0, sizeof(sensor_fmt));
#if CONFIG_CAMERA_SC2336_MIPI_RAW8_1280X720_30FPS
    {
        struct v4l2_sensor_format_enum sensor_enum;

        for (uint32_t i = 0; ; i++) {
            memset(&sensor_enum, 0, sizeof(sensor_enum));
            sensor_enum.index = i;
            if (ioctl(fd, VIDIOC_ENUM_SENSOR_FMT, &sensor_enum) != 0) {
                break;
            }
            if (strcmp(sensor_enum.format.name, "MIPI_2lane_24Minput_RAW8_1280x720_30fps") == 0) {
                TEST_ESP_OK(ioctl(fd, VIDIOC_S_SENSOR_FMT, &sensor_enum.format));
                break;
            }
        }
    }
#endif
    TEST_ESP_OK(ioctl(fd, VIDIOC_G_SENSOR_FMT, &sensor_fmt));
    TEST_ESP_OK(esp_video_isp_pipeline_set_agc_status(ESP_VIDEO_ISP_PIPELINE_AGC_DISABLE));
    TEST_ESP_OK(ioctl(fd, VIDIOC_S_PARM, &sparm));
    ceiling_30 = sc2336_test_query_exposure_max_lines(fd);
    if (strcmp(sensor_fmt.name, "MIPI_2lane_24Minput_RAW8_1280x720_30fps") == 0) {
        TEST_ASSERT_EQUAL_UINT32(1245, ceiling_30);
    }

    sc2336_set_ctrl(fd, V4L2_CID_CAMERA_CLASS, V4L2_CID_EXPOSURE, (int32_t)ceiling_30);

    sc2336_test_force_exposure_unknown(true);
    sc2336_test_inject_fail_exp_reads(3);
    sc2336_test_sccb_log_reset();
    sparm.parm.capture.timeperframe.denominator = low_fps;
    TEST_ESP_OK(ioctl(fd, VIDIOC_S_PARM, &sparm));
    sc2336_test_sccb_log_stop();
    sc2336_test_assert_shutter_before_vts(ceiling_30);

    sparm.parm.capture.timeperframe.denominator = full_fps;
    sc2336_test_clear_hooks();
    TEST_ESP_OK(ioctl(fd, VIDIOC_S_PARM, &sparm));
    sc2336_set_ctrl(fd, V4L2_CID_CAMERA_CLASS, V4L2_CID_EXPOSURE, (int32_t)ceiling_30);

    sc2336_test_force_exposure_unknown(true);
    sc2336_test_inject_fail_exp_reads(3);
    sc2336_test_inject_fail_vts_h_writes(1);
    sc2336_test_sccb_log_reset();
    sparm.parm.capture.timeperframe.denominator = low_fps;
    TEST_ASSERT_EQUAL_INT(-1, ioctl(fd, VIDIOC_S_PARM, &sparm));
    sc2336_test_sccb_log_stop();
    sc2336_test_assert_shutter_before_vts(ceiling_30);

    sc2336_test_clear_hooks();
    sparm.parm.capture.timeperframe.denominator = full_fps;
    TEST_ESP_OK(ioctl(fd, VIDIOC_S_PARM, &sparm));

    close(fd);
    TEST_ESP_OK(example_video_deinit());
}
#endif /* SC2336 && TEST_HOOKS && FPS_CTRL_HARDWARE */

#if CONFIG_ESP_VIDEO_ENABLE_DVP_VIDEO_DEVICE
/*
 * CSI ISP must ignore format / FPS ioctls on another capture device.
 * A rematch does not change the public AE max_exposure while CSI stays at the
 * same FPS, so this case records slow-shutter reset calls and the IPA
 * slow_shutter_low tier. DVP S_SENSOR_FMT must leave both unchanged. Bound CSI
 * S_SENSOR_FMT is the positive path that must rematch.
 */
TEST_CASE("DVP format or FPS change leaves CSI ISP AE state", "[video][isp_pipeline][sc2336]")
{
    int csi_fd;
    int dvp_fd;
    uint32_t reset_before;
    uint8_t low_before;
    bool saw_low = false;
    esp_cam_sensor_format_t fmt_720p;
    esp_cam_sensor_format_t dvp_fmt;
    esp_ipa_state_t *state;
    esp_video_isp_pipeline_sensor_ae_t ae = {0};
#if ESP_VIDEO_FPS_CTRL_HW_ENABLED
    const uint32_t low_fps = 20;
    struct v4l2_streamparm sparm = {
        .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
        .parm.capture.capability = V4L2_CAP_TIMEPERFRAME,
        .parm.capture.timeperframe.numerator = 1,
        .parm.capture.timeperframe.denominator = low_fps,
    };
#endif

    setUp();
    TEST_ESP_OK(example_video_init());
    TEST_ASSERT_TRUE(esp_video_isp_pipeline_is_initialized());

    csi_fd = open(TEST_APP_VIDEO_DEVICE, O_RDWR);
    TEST_ASSERT_GREATER_OR_EQUAL(0, csi_fd);
    dvp_fd = open(ESP_VIDEO_DVP_DEVICE_NAME, O_RDWR);
    if (dvp_fd < 0) {
        close(csi_fd);
        TEST_ESP_OK(example_video_deinit());
        TEST_IGNORE_MESSAGE("DVP video device is not available");
    }

    if (!find_sc2336_format(csi_fd, SC2336_FMT_720P, &fmt_720p)) {
        close(dvp_fd);
        close(csi_fd);
        TEST_ESP_OK(example_video_deinit());
        TEST_IGNORE_MESSAGE("SC2336 720p format is not enumerated");
    }

    TEST_ESP_OK(ioctl(csi_fd, VIDIOC_S_SENSOR_FMT, &fmt_720p));
    start_capture(csi_fd);
#if ESP_VIDEO_FPS_CTRL_HW_ENABLED
    TEST_ESP_OK(ioctl(csi_fd, VIDIOC_S_PARM, &sparm));
#endif

    state = calloc(1, sizeof(*state));
    TEST_ASSERT_NOT_NULL(state);
    for (int i = 0; i < 20; i++) {
        vTaskDelay(pdMS_TO_TICKS(100));
        TEST_ESP_OK(esp_video_isp_pipeline_get_ipa_state(state));
        if (state->agc.slow_shutter_low) {
            saw_low = true;
            break;
        }
    }
    if (!saw_low) {
        stop_capture(csi_fd);
        free(state);
        close(dvp_fd);
        close(csi_fd);
        TEST_ESP_OK(example_video_deinit());
        TEST_IGNORE_MESSAGE("SC2336 IPA slow shutter did not enter the low-FPS tier");
    }

    low_before = state->agc.slow_shutter_low;
    TEST_ASSERT_EQUAL_UINT8(1, low_before);
    esp_video_isp_pipeline_clear_slow_shutter_reset_count();
    reset_before = esp_video_isp_pipeline_get_slow_shutter_reset_count();
    TEST_ASSERT_EQUAL_UINT32(0, reset_before);

    memset(&dvp_fmt, 0, sizeof(dvp_fmt));
    TEST_ESP_OK(ioctl(dvp_fd, VIDIOC_G_SENSOR_FMT, &dvp_fmt));
    TEST_ESP_OK(ioctl(dvp_fd, VIDIOC_S_SENSOR_FMT, &dvp_fmt));
    memset(&ae, 0, sizeof(ae));
    TEST_ESP_OK(esp_video_isp_pipeline_get_sensor_ae_sized(&ae, sizeof(ae)));
    vTaskDelay(pdMS_TO_TICKS(100));
    memset(state, 0, sizeof(*state));
    TEST_ESP_OK(esp_video_isp_pipeline_get_ipa_state(state));
    TEST_ASSERT_EQUAL_UINT32(reset_before, esp_video_isp_pipeline_get_slow_shutter_reset_count());
    TEST_ASSERT_EQUAL_UINT8(low_before, state->agc.slow_shutter_low);

#if ESP_VIDEO_FPS_CTRL_HW_ENABLED
    if (ioctl(dvp_fd, VIDIOC_S_PARM, &sparm) == 0) {
        memset(&ae, 0, sizeof(ae));
        TEST_ESP_OK(esp_video_isp_pipeline_get_sensor_ae_sized(&ae, sizeof(ae)));
        vTaskDelay(pdMS_TO_TICKS(100));
        memset(state, 0, sizeof(*state));
        TEST_ESP_OK(esp_video_isp_pipeline_get_ipa_state(state));
        TEST_ASSERT_EQUAL_UINT32(reset_before, esp_video_isp_pipeline_get_slow_shutter_reset_count());
        TEST_ASSERT_EQUAL_UINT8(low_before, state->agc.slow_shutter_low);
    }
#endif

    /* Positive path: bound CSI format change must rematch slow shutter. */
    stop_capture(csi_fd);
    TEST_ESP_OK(ioctl(csi_fd, VIDIOC_S_SENSOR_FMT, &fmt_720p));
    memset(&ae, 0, sizeof(ae));
    TEST_ESP_OK(esp_video_isp_pipeline_get_sensor_ae_sized(&ae, sizeof(ae)));
    TEST_ASSERT_GREATER_THAN_UINT32(reset_before, esp_video_isp_pipeline_get_slow_shutter_reset_count());

    start_capture(csi_fd);
    {
        bool rematched = false;

        for (int i = 0; i < 10; i++) {
            vTaskDelay(pdMS_TO_TICKS(50));
            memset(state, 0, sizeof(*state));
            TEST_ESP_OK(esp_video_isp_pipeline_get_ipa_state(state));
            if (!state->agc.slow_shutter_low) {
                rematched = true;
                break;
            }
        }
        TEST_ASSERT_TRUE(rematched);
    }

    stop_capture(csi_fd);
    free(state);
    close(dvp_fd);
    close(csi_fd);
    TEST_ESP_OK(example_video_deinit());
}

#if ESP_VIDEO_FPS_CTRL_HW_ENABLED
#define DVP_SPARM_JOIN_WAIT_MS          1000
/* One FPS write can issue several SCCB transfers, each up to 2 s. */
#define DVP_SPARM_JOIN_SCCB_WAIT_MS     10000

typedef struct {
    int dvp_fd;
    SemaphoreHandle_t done_sem;
    uint32_t stop;
    uint32_t failed;
    uint32_t done;
    uint32_t ioctl_count;
} dvp_sparm_race_t;

static void dvp_sparm_race_task(void *arg)
{
    dvp_sparm_race_t *ctx = (dvp_sparm_race_t *)arg;
    uint32_t fps = 20;
    struct v4l2_streamparm sparm = {
        .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
        .parm.capture.capability = V4L2_CAP_TIMEPERFRAME,
        .parm.capture.timeperframe.numerator = 1,
    };

    while (!__atomic_load_n(&ctx->stop, __ATOMIC_ACQUIRE)) {
        sparm.parm.capture.timeperframe.denominator = fps;
        if (ioctl(ctx->dvp_fd, VIDIOC_S_PARM, &sparm) != 0) {
            __atomic_store_n(&ctx->failed, 1, __ATOMIC_RELEASE);
            break;
        }
        __atomic_fetch_add(&ctx->ioctl_count, 1, __ATOMIC_RELEASE);
        fps = (fps == 20) ? 30 : 20;
        vTaskDelay(1);
    }
    __atomic_store_n(&ctx->done, 1, __ATOMIC_RELEASE);
    xSemaphoreGive(ctx->done_sem);
    vTaskDelete(NULL);
}

static dvp_sparm_race_t *dvp_sparm_race_create(int dvp_fd)
{
    dvp_sparm_race_t *ctx = calloc(1, sizeof(*ctx));

    if (!ctx) {
        return NULL;
    }
    ctx->dvp_fd = dvp_fd;
    ctx->done_sem = xSemaphoreCreateBinary();
    if (!ctx->done_sem) {
        free(ctx);
        return NULL;
    }
    return ctx;
}

static bool dvp_sparm_race_wait_done(dvp_sparm_race_t *ctx, uint32_t timeout_ms)
{
    if (xSemaphoreTake(ctx->done_sem, pdMS_TO_TICKS(timeout_ms)) != pdTRUE) {
        return false;
    }
    return __atomic_load_n(&ctx->done, __ATOMIC_ACQUIRE) != 0;
}

/*
 * Request stop, then keep ctx, done_sem, and the DVP FD valid until the task
 * exits. A short wait may time out while VIDIOC_S_PARM is still inside SCCB;
 * the caller must not free those objects until this returns true.
 */
static bool dvp_sparm_race_stop_and_join(dvp_sparm_race_t *ctx, bool *timed_out)
{
    __atomic_store_n(&ctx->stop, 1, __ATOMIC_RELEASE);
    if (dvp_sparm_race_wait_done(ctx, DVP_SPARM_JOIN_WAIT_MS)) {
        if (timed_out) {
            *timed_out = false;
        }
        return true;
    }
    if (timed_out) {
        *timed_out = true;
    }
    return dvp_sparm_race_wait_done(ctx, DVP_SPARM_JOIN_SCCB_WAIT_MS);
}

static void dvp_sparm_race_destroy(dvp_sparm_race_t *ctx)
{
    if (!ctx) {
        return;
    }
    if (ctx->done_sem) {
        vSemaphoreDelete(ctx->done_sem);
    }
    free(ctx);
}

/*
 * DVP hardware S_PARM must stay valid while the CSI ISP is deinitialized and
 * rebuilt. The notify path publishes onto the DVP camera object and must not
 * read the CSI ISP instance.
 */
TEST_CASE("DVP S_PARM stays valid across CSI ISP deinit", "[video][isp_pipeline][sc2336]")
{
    int csi_fd;
    int dvp_fd;
    bool joined;
    bool timed_out = false;
    bool task_failed;
    uint32_t ioctl_count;
    esp_err_t restart_ret = ESP_OK;
    dvp_sparm_race_t *ctx;
    struct v4l2_streamparm sparm = {
        .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
        .parm.capture.capability = V4L2_CAP_TIMEPERFRAME,
        .parm.capture.timeperframe.numerator = 1,
        .parm.capture.timeperframe.denominator = 20,
    };

    setUp();
    TEST_ESP_OK(example_video_init());
    TEST_ASSERT_TRUE(esp_video_isp_pipeline_is_initialized());

    csi_fd = open(TEST_APP_VIDEO_DEVICE, O_RDWR);
    TEST_ASSERT_GREATER_OR_EQUAL(0, csi_fd);
    dvp_fd = open(ESP_VIDEO_DVP_DEVICE_NAME, O_RDWR);
    if (dvp_fd < 0) {
        close(csi_fd);
        TEST_ESP_OK(example_video_deinit());
        TEST_IGNORE_MESSAGE("DVP video device is not available");
    }

    if (ioctl(dvp_fd, VIDIOC_S_PARM, &sparm) != 0) {
        close(dvp_fd);
        close(csi_fd);
        TEST_ESP_OK(example_video_deinit());
        TEST_IGNORE_MESSAGE("DVP sensor does not support hardware VIDIOC_S_PARM");
    }

    ctx = dvp_sparm_race_create(dvp_fd);
    TEST_ASSERT_NOT_NULL(ctx);
    if (xTaskCreate(dvp_sparm_race_task, "dvp_sparm", 4096, ctx, 5, NULL) != pdPASS) {
        dvp_sparm_race_destroy(ctx);
        close(dvp_fd);
        close(csi_fd);
        TEST_ESP_OK(example_video_deinit());
        TEST_FAIL_MESSAGE("failed to create DVP S_PARM race task");
    }
    for (int i = 0; i < 50 &&
            __atomic_load_n(&ctx->ioctl_count, __ATOMIC_ACQUIRE) == 0 &&
            __atomic_load_n(&ctx->failed, __ATOMIC_ACQUIRE) == 0; i++) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }

    for (int i = 0; i < 8; i++) {
        restart_ret = restart_sc2336_isp_pipeline();
        if (restart_ret != ESP_OK ||
                __atomic_load_n(&ctx->failed, __ATOMIC_ACQUIRE) != 0) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }

    joined = dvp_sparm_race_stop_and_join(ctx, &timed_out);
    task_failed = __atomic_load_n(&ctx->failed, __ATOMIC_ACQUIRE) != 0;
    ioctl_count = __atomic_load_n(&ctx->ioctl_count, __ATOMIC_ACQUIRE);
    if (joined) {
        dvp_sparm_race_destroy(ctx);
        ctx = NULL;
    }
    TEST_ASSERT_TRUE(joined);
    TEST_ASSERT_FALSE(timed_out);
    TEST_ESP_OK(restart_ret);
    TEST_ASSERT_TRUE(esp_video_isp_pipeline_is_initialized());
    TEST_ASSERT_FALSE(task_failed);
    TEST_ASSERT_GREATER_THAN_UINT32(0, ioctl_count);

    sparm.parm.capture.timeperframe.denominator = 30;
    TEST_ASSERT_EQUAL_INT(0, ioctl(dvp_fd, VIDIOC_S_PARM, &sparm));

    close(dvp_fd);
    close(csi_fd);
    TEST_ESP_OK(example_video_deinit());
}

/*
 * One CSI ISP rebuild error during DVP S_PARM must be reported after the
 * background task has exited, so the DVP FD can close and later cases can run.
 */
TEST_CASE("DVP S_PARM race joins after CSI ISP rebuild error", "[video][isp_pipeline][sc2336]")
{
    int csi_fd;
    int dvp_fd;
    bool joined;
    bool timed_out = false;
    bool pipeline_up;
    bool pipeline_restored = false;
    bool task_failed;
    uint32_t ioctl_count;
    esp_err_t restart_ret;
    esp_err_t recover_ret = ESP_FAIL;
    esp_err_t deinit_ret = ESP_FAIL;
    int sparm_ret = -1;
    int close_ret = -1;
    dvp_sparm_race_t *ctx;
    struct v4l2_streamparm sparm = {
        .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
        .parm.capture.capability = V4L2_CAP_TIMEPERFRAME,
        .parm.capture.timeperframe.numerator = 1,
        .parm.capture.timeperframe.denominator = 20,
    };

    setUp();
    TEST_ESP_OK(example_video_init());
    TEST_ASSERT_TRUE(esp_video_isp_pipeline_is_initialized());

    csi_fd = open(TEST_APP_VIDEO_DEVICE, O_RDWR);
    TEST_ASSERT_GREATER_OR_EQUAL(0, csi_fd);
    dvp_fd = open(ESP_VIDEO_DVP_DEVICE_NAME, O_RDWR);
    if (dvp_fd < 0) {
        close(csi_fd);
        TEST_ESP_OK(example_video_deinit());
        TEST_IGNORE_MESSAGE("DVP video device is not available");
    }

    if (ioctl(dvp_fd, VIDIOC_S_PARM, &sparm) != 0) {
        close(dvp_fd);
        close(csi_fd);
        TEST_ESP_OK(example_video_deinit());
        TEST_IGNORE_MESSAGE("DVP sensor does not support hardware VIDIOC_S_PARM");
    }

    ctx = dvp_sparm_race_create(dvp_fd);
    TEST_ASSERT_NOT_NULL(ctx);
    if (xTaskCreate(dvp_sparm_race_task, "dvp_sparm", 4096, ctx, 5, NULL) != pdPASS) {
        dvp_sparm_race_destroy(ctx);
        close(dvp_fd);
        close(csi_fd);
        TEST_ESP_OK(example_video_deinit());
        TEST_FAIL_MESSAGE("failed to create DVP S_PARM race task");
    }
    for (int i = 0; i < 50 &&
            __atomic_load_n(&ctx->ioctl_count, __ATOMIC_ACQUIRE) == 0 &&
            __atomic_load_n(&ctx->failed, __ATOMIC_ACQUIRE) == 0; i++) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }

    s_fail_next_isp_restart = true;
    restart_ret = restart_sc2336_isp_pipeline();
    pipeline_up = esp_video_isp_pipeline_is_initialized();

    joined = dvp_sparm_race_stop_and_join(ctx, &timed_out);
    task_failed = __atomic_load_n(&ctx->failed, __ATOMIC_ACQUIRE) != 0;
    ioctl_count = __atomic_load_n(&ctx->ioctl_count, __ATOMIC_ACQUIRE);
    if (joined) {
        dvp_sparm_race_destroy(ctx);
        ctx = NULL;
    }

    sparm.parm.capture.timeperframe.denominator = 30;
    if (joined) {
        sparm_ret = ioctl(dvp_fd, VIDIOC_S_PARM, &sparm);
        close_ret = close(dvp_fd);
        dvp_fd = -1;
    }
    close(csi_fd);

    /* ISP was already unloaded by the injected restart failure. Recover with
     * init only; restart would deinit again and fail. */
    recover_ret = init_sc2336_isp_pipeline();
    pipeline_restored = esp_video_isp_pipeline_is_initialized();
    deinit_ret = example_video_deinit();

    TEST_ASSERT_TRUE(joined);
    TEST_ASSERT_FALSE(timed_out);
    TEST_ASSERT_EQUAL(ESP_FAIL, restart_ret);
    TEST_ASSERT_FALSE(pipeline_up);
    TEST_ASSERT_FALSE(task_failed);
    TEST_ASSERT_GREATER_THAN_UINT32(0, ioctl_count);
    TEST_ASSERT_EQUAL_INT(0, sparm_ret);
    TEST_ASSERT_EQUAL_INT(0, close_ret);
    TEST_ASSERT_EQUAL(ESP_OK, recover_ret);
    TEST_ASSERT_TRUE(pipeline_restored);
    TEST_ASSERT_EQUAL(ESP_OK, deinit_ret);
}

#if CONFIG_CAMERA_SC2336_TEST_HOOKS
/*
 * Hold one SCCB access longer than the first join wait. The short wait must
 * time out while the background task is still inside VIDIOC_S_PARM. Shared
 * state and the DVP FD stay valid until the task exits; only then is the FD
 * closed. The task uses heap state, so a timed-out join cannot leave it
 * writing a returned test frame.
 */
TEST_CASE("DVP S_PARM join timeout keeps task state until SCCB returns", "[video][isp_pipeline][sc2336]")
{
    int csi_fd;
    int dvp_fd;
    bool delay_entered = false;
    bool timed_out = false;
    bool joined = false;
    bool task_done_at_timeout = true;
    int close_ret = -1;
    dvp_sparm_race_t *ctx;
    uint8_t stack_marker[32];
    struct v4l2_streamparm sparm = {
        .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
        .parm.capture.capability = V4L2_CAP_TIMEPERFRAME,
        .parm.capture.timeperframe.numerator = 1,
        .parm.capture.timeperframe.denominator = 20,
    };

    memset(stack_marker, 0xA5, sizeof(stack_marker));

    setUp();
    TEST_ESP_OK(example_video_init());
    TEST_ASSERT_TRUE(esp_video_isp_pipeline_is_initialized());

    csi_fd = open(TEST_APP_VIDEO_DEVICE, O_RDWR);
    TEST_ASSERT_GREATER_OR_EQUAL(0, csi_fd);
    dvp_fd = open(ESP_VIDEO_DVP_DEVICE_NAME, O_RDWR);
    if (dvp_fd < 0) {
        close(csi_fd);
        TEST_ESP_OK(example_video_deinit());
        TEST_IGNORE_MESSAGE("DVP video device is not available");
    }

    if (ioctl(dvp_fd, VIDIOC_S_PARM, &sparm) != 0) {
        close(dvp_fd);
        close(csi_fd);
        TEST_ESP_OK(example_video_deinit());
        TEST_IGNORE_MESSAGE("DVP sensor does not support hardware VIDIOC_S_PARM");
    }

    ctx = dvp_sparm_race_create(dvp_fd);
    TEST_ASSERT_NOT_NULL(ctx);
    if (xTaskCreate(dvp_sparm_race_task, "dvp_sparm", 4096, ctx, 5, NULL) != pdPASS) {
        dvp_sparm_race_destroy(ctx);
        close(dvp_fd);
        close(csi_fd);
        TEST_ESP_OK(example_video_deinit());
        TEST_FAIL_MESSAGE("failed to create DVP S_PARM race task");
    }
    for (int i = 0; i < 50 &&
            __atomic_load_n(&ctx->ioctl_count, __ATOMIC_ACQUIRE) == 0 &&
            __atomic_load_n(&ctx->failed, __ATOMIC_ACQUIRE) == 0; i++) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }

    sc2336_test_inject_sccb_delay_ms(DVP_SPARM_JOIN_WAIT_MS + 500);
    for (int i = 0; i < 200 && !sc2336_test_sccb_delay_entered(); i++) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    delay_entered = sc2336_test_sccb_delay_entered();

    __atomic_store_n(&ctx->stop, 1, __ATOMIC_RELEASE);
    timed_out = !dvp_sparm_race_wait_done(ctx, DVP_SPARM_JOIN_WAIT_MS);
    task_done_at_timeout = __atomic_load_n(&ctx->done, __ATOMIC_ACQUIRE) != 0;
    /* Poison the stack marker the way a returned frame would be reused.
     * The background task must keep using the heap context. */
    memset(stack_marker, 0x5A, sizeof(stack_marker));

    if (timed_out) {
        joined = dvp_sparm_race_wait_done(ctx, DVP_SPARM_JOIN_SCCB_WAIT_MS);
    } else {
        joined = task_done_at_timeout;
    }

    if (joined) {
        dvp_sparm_race_destroy(ctx);
        ctx = NULL;
        close_ret = close(dvp_fd);
        dvp_fd = -1;
    }
    sc2336_test_inject_sccb_delay_ms(0);

    /* Keep the DVP FD open if the task has not exited. */
    if (joined) {
        close(csi_fd);
        TEST_ESP_OK(example_video_deinit());
    }

    TEST_ASSERT_TRUE(delay_entered);
    TEST_ASSERT_TRUE(timed_out);
    TEST_ASSERT_FALSE(task_done_at_timeout);
    TEST_ASSERT_TRUE(joined);
    TEST_ASSERT_EQUAL_INT(0, close_ret);
    for (size_t i = 0; i < sizeof(stack_marker); i++) {
        TEST_ASSERT_EQUAL_UINT8(0x5A, stack_marker[i]);
    }
}
#endif /* CONFIG_CAMERA_SC2336_TEST_HOOKS */
#endif /* ESP_VIDEO_FPS_CTRL_HW_ENABLED */
#endif /* CONFIG_ESP_VIDEO_ENABLE_DVP_VIDEO_DEVICE */

#if CONFIG_CAMERA_SC2336 && ESP_VIDEO_FPS_CTRL_HW_ENABLED
/*
 * Control entry points (set_agc_max_exposure, set_agc_min_exposure,
 * set_ipa_config, set_ipa_state) must consume any pending hardware FPS notify
 * before validating against or forwarding isp->sensor to IPA, even before the
 * next ISP frame runs.
 */
TEST_CASE("ISP exposure limit and IPA config/state APIs consume pending HW FPS notify", "[video][isp_pipeline][sc2336]")
{
    int fd;
    const uint32_t full_fps = 30;
    const uint32_t low_fps = 20;
    uint32_t full_max_us;
    uint32_t low_only_us;
    uint32_t resets_before;
    esp_cam_sensor_format_t fmt_720p;
    esp_video_cam_t cam;
    const esp_ipa_config_t *ipa_config;
    esp_video_isp_pipeline_sensor_ae_t ae = {0};
    esp_ipa_state_t *state = NULL;
    struct v4l2_streamparm sparm = {
        .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
        .parm.capture.capability = V4L2_CAP_TIMEPERFRAME,
        .parm.capture.timeperframe.numerator = 1,
        .parm.capture.timeperframe.denominator = full_fps,
    };

    setUp();
    TEST_ESP_OK(example_video_init());
    TEST_ASSERT_TRUE(esp_video_isp_pipeline_is_initialized());

    fd = open(TEST_APP_VIDEO_DEVICE, O_RDWR);
    TEST_ASSERT_GREATER_OR_EQUAL(0, fd);

    if (!find_sc2336_format(fd, SC2336_FMT_720P, &fmt_720p)) {
        close(fd);
        TEST_ESP_OK(example_video_deinit());
        TEST_IGNORE_MESSAGE("SC2336 720p format is not enumerated");
    }

    TEST_ESP_OK(esp_video_device_common_get_video_cam("MIPI-CSI", &cam));
    TEST_ASSERT_NOT_NULL(cam.sensor);
    ipa_config = esp_ipa_pipeline_get_config(esp_cam_sensor_get_name(cam.sensor));
    TEST_ASSERT_NOT_NULL(ipa_config);

    /* Establish 720p @ 30 fps and drain the initial format/FPS notifications. */
    TEST_ESP_OK(ioctl(fd, VIDIOC_S_SENSOR_FMT, &fmt_720p));
    TEST_ESP_OK(ioctl(fd, VIDIOC_S_PARM, &sparm));
    TEST_ESP_OK(esp_video_isp_pipeline_get_sensor_ae_sized(&ae, sizeof(ae)));
    full_max_us = ae.max_exposure_us;
    TEST_ASSERT_GREATER_THAN_UINT32(0, full_max_us);
    low_only_us = full_max_us + 5000;

    /* At 30 fps, low_only_us exceeds the full-rate exposure ceiling. */
    TEST_ESP_ERR(ESP_ERR_INVALID_ARG, esp_video_isp_pipeline_set_agc_max_exposure(low_only_us));

    /* 1) set_agc_max_exposure consumes pending 20 fps notify -> accepts low_only_us. */
    sparm.parm.capture.timeperframe.denominator = low_fps;
    TEST_ESP_OK(ioctl(fd, VIDIOC_S_PARM, &sparm));
    resets_before = esp_video_isp_pipeline_get_slow_shutter_reset_count();
    TEST_ESP_OK(esp_video_isp_pipeline_set_agc_max_exposure(low_only_us));
    TEST_ASSERT_EQUAL_UINT32(resets_before + 1, esp_video_isp_pipeline_get_slow_shutter_reset_count());

    /* 2) set_agc_max_exposure consumes pending 30 fps notify -> rejects low_only_us. */
    sparm.parm.capture.timeperframe.denominator = full_fps;
    TEST_ESP_OK(ioctl(fd, VIDIOC_S_PARM, &sparm));
    resets_before = esp_video_isp_pipeline_get_slow_shutter_reset_count();
    TEST_ESP_ERR(ESP_ERR_INVALID_ARG, esp_video_isp_pipeline_set_agc_max_exposure(low_only_us));
    TEST_ASSERT_EQUAL_UINT32(resets_before + 1, esp_video_isp_pipeline_get_slow_shutter_reset_count());

    /* 3) set_agc_min_exposure consumes pending 20 fps and 30 fps notifications. */
    sparm.parm.capture.timeperframe.denominator = low_fps;
    TEST_ESP_OK(ioctl(fd, VIDIOC_S_PARM, &sparm));
    resets_before = esp_video_isp_pipeline_get_slow_shutter_reset_count();
    TEST_ESP_OK(esp_video_isp_pipeline_set_agc_min_exposure(ae.min_exposure_us));
    TEST_ASSERT_EQUAL_UINT32(resets_before + 1, esp_video_isp_pipeline_get_slow_shutter_reset_count());

    sparm.parm.capture.timeperframe.denominator = full_fps;
    TEST_ESP_OK(ioctl(fd, VIDIOC_S_PARM, &sparm));
    resets_before = esp_video_isp_pipeline_get_slow_shutter_reset_count();
    TEST_ESP_ERR(ESP_ERR_INVALID_ARG, esp_video_isp_pipeline_set_agc_min_exposure(low_only_us));
    TEST_ASSERT_EQUAL_UINT32(resets_before + 1, esp_video_isp_pipeline_get_slow_shutter_reset_count());

    /* 4) set_ipa_config consumes pending 20 fps notify before re-initializing IPA. */
    sparm.parm.capture.timeperframe.denominator = low_fps;
    TEST_ESP_OK(ioctl(fd, VIDIOC_S_PARM, &sparm));
    resets_before = esp_video_isp_pipeline_get_slow_shutter_reset_count();
    TEST_ESP_OK(esp_video_isp_pipeline_set_ipa_config(ipa_config));
    TEST_ASSERT_EQUAL_UINT32(resets_before + 1, esp_video_isp_pipeline_get_slow_shutter_reset_count());
    TEST_ASSERT_EQUAL_UINT32(low_fps, esp_video_isp_pipeline_get_sensor_cur_fps());

    /* 5) set_ipa_state consumes pending 20 fps notify so restoring a 30 fps
     * snapshot sees cur_fps == 20 and switches hardware back to 30 fps. */
    sparm.parm.capture.timeperframe.denominator = full_fps;
    TEST_ESP_OK(ioctl(fd, VIDIOC_S_PARM, &sparm));
    TEST_ESP_OK(esp_video_isp_pipeline_set_ipa_config(ipa_config));
    TEST_ASSERT_EQUAL_UINT32(full_fps, esp_video_isp_pipeline_get_sensor_cur_fps());

    state = calloc(1, sizeof(*state));
    TEST_ASSERT_NOT_NULL(state);
    TEST_ESP_OK(esp_video_isp_pipeline_get_ipa_state(state));
    TEST_ASSERT_EQUAL_UINT8(0, state->agc.slow_shutter_low);

    sparm.parm.capture.timeperframe.denominator = low_fps;
    TEST_ESP_OK(ioctl(fd, VIDIOC_S_PARM, &sparm));
    resets_before = esp_video_isp_pipeline_get_slow_shutter_reset_count();
    TEST_ESP_OK(esp_video_isp_pipeline_set_ipa_state(state));
    TEST_ASSERT_EQUAL_UINT32(resets_before + 1, esp_video_isp_pipeline_get_slow_shutter_reset_count());

    if (ipa_config->agc && ipa_config->agc->slow_shutter.enable) {
        struct v4l2_streamparm gparm = {
            .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
        };

        TEST_ESP_OK(ioctl(fd, VIDIOC_G_PARM, &gparm));
        TEST_ASSERT_EQUAL_UINT32(full_fps,
                                 gparm.parm.capture.timeperframe.denominator /
                                 gparm.parm.capture.timeperframe.numerator);
    }

    free(state);
    close(fd);
    TEST_ESP_OK(example_video_deinit());
}

#if CONFIG_CAMERA_SC2336_TEST_HOOKS
/*
 * Per-source hardware FPS counters (app, ipa, stale) must not overwrite one
 * another: an application VIDIOC_S_PARM followed by a failed VIDIOC_S_PARM
 * (stale notify) before ISP consumption must still rematch slow shutter even
 * when the hardware FPS remains equal to prev_fps, whereas a standalone stale
 * notify with unchanged FPS must not rematch.
 */
TEST_CASE("SC2336 app S_PARM followed by failed S_PARM still rematches slow shutter", "[video][isp_pipeline][sc2336]")
{
    int fd;
    const uint32_t full_fps = 30;
    uint32_t resets_before;
    esp_cam_sensor_format_t fmt_720p;
    struct v4l2_streamparm sparm = {
        .type = V4L2_BUF_TYPE_VIDEO_CAPTURE,
        .parm.capture.capability = V4L2_CAP_TIMEPERFRAME,
        .parm.capture.timeperframe.numerator = 1,
        .parm.capture.timeperframe.denominator = full_fps,
    };

    setUp();
    sc2336_test_clear_hooks();
    TEST_ESP_OK(example_video_init());
    TEST_ASSERT_TRUE(esp_video_isp_pipeline_is_initialized());

    fd = open(TEST_APP_VIDEO_DEVICE, O_RDWR);
    TEST_ASSERT_GREATER_OR_EQUAL(0, fd);

    if (!find_sc2336_format(fd, SC2336_FMT_720P, &fmt_720p)) {
        close(fd);
        TEST_ESP_OK(example_video_deinit());
        TEST_IGNORE_MESSAGE("SC2336 720p format is not enumerated");
    }

    TEST_ESP_OK(ioctl(fd, VIDIOC_S_SENSOR_FMT, &fmt_720p));
    TEST_ASSERT_EQUAL_UINT32(full_fps, esp_video_isp_pipeline_get_sensor_cur_fps());

    /* 1) App S_PARM(30) then failed S_PARM(30) before consume: cur_fps stays
     * 30 (== prev_fps), but the pending app counter must still trigger one
     * slow-shutter rematch instead of being overwritten by the stale notify. */
    resets_before = esp_video_isp_pipeline_get_slow_shutter_reset_count();
    TEST_ESP_OK(ioctl(fd, VIDIOC_S_PARM, &sparm));
    sc2336_test_inject_fail_vts_h_writes(1);
    TEST_ASSERT_EQUAL_INT(-1, ioctl(fd, VIDIOC_S_PARM, &sparm));
    sc2336_test_clear_hooks();

    TEST_ASSERT_EQUAL_UINT32(full_fps, esp_video_isp_pipeline_get_sensor_cur_fps());
    TEST_ASSERT_EQUAL_UINT32(resets_before + 1, esp_video_isp_pipeline_get_slow_shutter_reset_count());

    /* 2) Standalone failed S_PARM(30) with unchanged VTS (stale only, no FPS
     * drift): readback succeeds and must not trigger an extra rematch. */
    resets_before = esp_video_isp_pipeline_get_slow_shutter_reset_count();
    sc2336_test_inject_fail_vts_h_writes(1);
    TEST_ASSERT_EQUAL_INT(-1, ioctl(fd, VIDIOC_S_PARM, &sparm));
    sc2336_test_clear_hooks();

    TEST_ASSERT_EQUAL_UINT32(full_fps, esp_video_isp_pipeline_get_sensor_cur_fps());
    TEST_ASSERT_EQUAL_UINT32(resets_before, esp_video_isp_pipeline_get_slow_shutter_reset_count());

    close(fd);
    TEST_ESP_OK(example_video_deinit());
}
#endif /* CONFIG_CAMERA_SC2336_TEST_HOOKS */
#endif /* CONFIG_CAMERA_SC2336 && ESP_VIDEO_FPS_CTRL_HW_ENABLED */

#if CONFIG_CAMERA_SC2336 && CONFIG_ESP_VIDEO_FPS_CTRL_AUTO && CONFIG_ESP_VIDEO_ENABLE_DVP_VIDEO_DEVICE
/*
 * Under ESP_VIDEO_FPS_CTRL_AUTO, each capture device binds independently at
 * creation time: CSI SC2336 uses hardware FPS (accepts non-divisor 20 fps and
 * rejects out-of-range FPS with no software fallback), while a DVP sensor
 * without ESP_CAM_SENSOR_FPS uses software frame skip without affecting CSI ISP.
 */
TEST_CASE("AUTO FPS mode binds CSI SC2336 to HW and DVP independently", "[video][isp_pipeline][sc2336]")
{
    int csi_fd;
    int dvp_fd;
    esp_cam_sensor_format_t fmt_720p;
    esp_cam_sensor_format_t dvp_fmt;
    struct v4l2_streamparm sparm;
    uint32_t resets_before;

    setUp();
    TEST_ESP_OK(example_video_init());
    TEST_ASSERT_TRUE(esp_video_isp_pipeline_is_initialized());

    csi_fd = open(TEST_APP_VIDEO_DEVICE, O_RDWR);
    TEST_ASSERT_GREATER_OR_EQUAL(0, csi_fd);
    dvp_fd = open(ESP_VIDEO_DVP_DEVICE_NAME, O_RDWR);
    if (dvp_fd < 0) {
        close(csi_fd);
        TEST_ESP_OK(example_video_deinit());
        TEST_IGNORE_MESSAGE("DVP video device is not available");
    }

    if (!find_sc2336_format(csi_fd, SC2336_FMT_720P, &fmt_720p)) {
        close(dvp_fd);
        close(csi_fd);
        TEST_ESP_OK(example_video_deinit());
        TEST_IGNORE_MESSAGE("SC2336 720p format is not enumerated");
    }

    TEST_ESP_OK(ioctl(csi_fd, VIDIOC_S_SENSOR_FMT, &fmt_720p));

    /* CSI SC2336 must bind to hardware FPS: non-divisor 20 fps succeeds,
     * and out-of-range (mode_fps + 1) is rejected rather than falling back. */
    memset(&sparm, 0, sizeof(sparm));
    sparm.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    sparm.parm.capture.capability = V4L2_CAP_TIMEPERFRAME;
    sparm.parm.capture.timeperframe.numerator = 1;
    sparm.parm.capture.timeperframe.denominator = 20;
    TEST_ESP_OK(ioctl(csi_fd, VIDIOC_S_PARM, &sparm));
    TEST_ASSERT_EQUAL_UINT32(20, esp_video_isp_pipeline_get_sensor_cur_fps());

    sparm.parm.capture.timeperframe.denominator = fmt_720p.fps + 1;
    TEST_ASSERT_EQUAL_INT(-1, ioctl(csi_fd, VIDIOC_S_PARM, &sparm));

    resets_before = esp_video_isp_pipeline_get_slow_shutter_reset_count();

    /* DVP device S_PARM works according to its own sensor capability: a sensor
     * without ESP_CAM_SENSOR_FPS uses software skip for integer divisors. */
    memset(&dvp_fmt, 0, sizeof(dvp_fmt));
    TEST_ESP_OK(ioctl(dvp_fd, VIDIOC_G_SENSOR_FMT, &dvp_fmt));
    if (dvp_fmt.fps >= 2 && (dvp_fmt.fps % 2) == 0) {
        uint32_t dvp_half = dvp_fmt.fps / 2;

        memset(&sparm, 0, sizeof(sparm));
        sparm.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        sparm.parm.capture.capability = V4L2_CAP_TIMEPERFRAME;
        sparm.parm.capture.timeperframe.numerator = 1;
        sparm.parm.capture.timeperframe.denominator = dvp_half;
        TEST_ESP_OK(ioctl(dvp_fd, VIDIOC_S_PARM, &sparm));

        memset(&sparm, 0, sizeof(sparm));
        sparm.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        TEST_ESP_OK(ioctl(dvp_fd, VIDIOC_G_PARM, &sparm));
        TEST_ASSERT_EQUAL_UINT32(dvp_half, sparm.parm.capture.timeperframe.denominator);
    }

    /* DVP S_PARM must not disturb the CSI ISP pipeline. */
    TEST_ASSERT_EQUAL_UINT32(20, esp_video_isp_pipeline_get_sensor_cur_fps());
    TEST_ASSERT_EQUAL_UINT32(resets_before, esp_video_isp_pipeline_get_slow_shutter_reset_count());

    close(dvp_fd);
    close(csi_fd);
    TEST_ESP_OK(example_video_deinit());
}
#endif /* CONFIG_CAMERA_SC2336 && CONFIG_ESP_VIDEO_FPS_CTRL_AUTO && CONFIG_ESP_VIDEO_ENABLE_DVP_VIDEO_DEVICE */

#endif /* CONFIG_ESP_VIDEO_ENABLE_ISP_PIPELINE_CONTROLLER && CONFIG_ESP_VIDEO_ENABLE_MIPI_CSI_VIDEO_DEVICE */
