/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdio.h>
#include <stdlib.h>
#include <inttypes.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/mman.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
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

static void restart_sc2336_isp_pipeline(void)
{
    esp_video_cam_t cam;
    esp_video_isp_config_t config;
    const esp_ipa_config_t *ipa_config;

    TEST_ESP_OK(esp_video_isp_pipeline_deinit());
    TEST_ASSERT_FALSE(esp_video_isp_pipeline_is_initialized());

    TEST_ESP_OK(esp_video_device_common_get_video_cam("MIPI-CSI", &cam));
    TEST_ASSERT_NOT_NULL(cam.sensor);
    ipa_config = esp_ipa_pipeline_get_config(esp_cam_sensor_get_name(cam.sensor));
    TEST_ASSERT_NOT_NULL(ipa_config);

    memset(&config, 0, sizeof(config));
    config.cam_dev = ESP_VIDEO_MIPI_CSI_DEVICE_NAME;
    config.isp_dev = ESP_VIDEO_ISP1_DEVICE_NAME;
    config.ipa_config = ipa_config;
    TEST_ESP_OK(esp_video_isp_pipeline_init(&config));
    TEST_ASSERT_TRUE(esp_video_isp_pipeline_is_initialized());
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
        TEST_ESP_OK(esp_video_isp_pipeline_get_sensor_ae(&ae));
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

    TEST_ESP_OK(esp_video_isp_pipeline_get_sensor_ae(&ae));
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
    restart_sc2336_isp_pipeline();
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

#endif /* CONFIG_CAMERA_SC2336 && formats */
#endif /* CONFIG_ESP_VIDEO_ENABLE_ISP_PIPELINE_CONTROLLER && CONFIG_ESP_VIDEO_ENABLE_MIPI_CSI_VIDEO_DEVICE */
