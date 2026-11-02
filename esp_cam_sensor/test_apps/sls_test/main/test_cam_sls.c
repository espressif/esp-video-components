/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdio.h>
#include <inttypes.h>
#include "sdkconfig.h"
#include <esp_system.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_sccb_intf.h"
#include "esp_sccb_i2c.h"
#include "esp_cam_sensor.h"
#include "esp_cam_sls.h"
#include "unity.h"
#include "unity_test_utils.h"
#include "unity_test_utils_memory.h"

#if CONFIG_SLS_TEST_TCS3448
#include "tcs3448.h"
#define SLS_TEST_SCCB_ADDR          TCS3448_SCCB_ADDR
#define SLS_TEST_DETECT(cfg)        tcs3448_detect(cfg)
#elif CONFIG_SLS_TEST_AS7341
#include "as7341.h"
#define SLS_TEST_SCCB_ADDR          AS7341_SCCB_ADDR
#define SLS_TEST_DETECT(cfg)        as7341_detect(cfg)
#endif

#define SCCB0_SCL             CONFIG_SCCB0_SCL
#define SCCB0_SDA             CONFIG_SCCB0_SDA
#define SCCB0_FREQ_HZ         CONFIG_SCCB0_FREQUENCY
#define SCCB0_PORT_NUM        I2C_NUM_0

#define TEST_MEMORY_LEAK_THRESHOLD (-100)
#define SLS_POLL_ROUNDS            20
#if CONFIG_SLS_TEST_AS7341
#define SLS_POLL_PERIOD_MS         1000  /* 2× SMUX + FD needs more headroom */
#else
#define SLS_POLL_PERIOD_MS         500
#endif
/* Bound wait for first background sample after cache invalidate. */
#define SLS_READY_TIMEOUT_MS       (SLS_POLL_PERIOD_MS * 20)

static size_t before_free_8bit;
static size_t before_free_32bit;

static void check_leak(size_t before_free, size_t after_free, const char *type)
{
    ssize_t delta = after_free - before_free;
    printf("MALLOC_CAP_%s: Before %u bytes free, After %u bytes free (delta %d)\n",
           type, before_free, after_free, delta);
    TEST_ASSERT_MESSAGE(delta >= TEST_MEMORY_LEAK_THRESHOLD, "memory leak");
}

void setUp(void)
{
    before_free_8bit = heap_caps_get_free_size(MALLOC_CAP_8BIT);
    before_free_32bit = heap_caps_get_free_size(MALLOC_CAP_32BIT);
}

void tearDown(void)
{
    size_t after_free_8bit = heap_caps_get_free_size(MALLOC_CAP_8BIT);
    size_t after_free_32bit = heap_caps_get_free_size(MALLOC_CAP_32BIT);
    check_leak(before_free_8bit, after_free_8bit, "8BIT");
    check_leak(before_free_32bit, after_free_32bit, "32BIT");
}

#if CONFIG_SLS_TEST_TCS3448 || CONFIG_SLS_TEST_AS7341

static i2c_master_bus_handle_t sls_test_i2c_bus_init(esp_sccb_io_handle_t *sccb_io)
{
    i2c_master_bus_config_t i2c_bus_config = {
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .i2c_port = SCCB0_PORT_NUM,
        .scl_io_num = SCCB0_SCL,
        .sda_io_num = SCCB0_SDA,
        .glitch_ignore_cnt = 7,
    };
    i2c_master_bus_handle_t bus_handle;

    TEST_ESP_OK(i2c_new_master_bus(&i2c_bus_config, &bus_handle));

    sccb_i2c_config_t sccb_config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = SLS_TEST_SCCB_ADDR,
        .scl_speed_hz = SCCB0_FREQ_HZ,
    };
    TEST_ESP_OK(sccb_new_i2c_io(bus_handle, &sccb_config, sccb_io));

    return bus_handle;
}

static void sls_test_i2c_bus_deinit(i2c_master_bus_handle_t bus_handle, esp_sccb_io_handle_t sccb_io)
{
    TEST_ESP_OK(esp_sccb_del_i2c_io(sccb_io));
    TEST_ESP_OK(i2c_del_master_bus(bus_handle));
}

/**
 * @brief Poll GET_* until ESP_OK or timeout (no FORCE_SAMPLE — background only).
 */
static void sls_wait_get_ok(esp_cam_sls_device_t *sls, uint32_t cmd, void *arg,
                            uint32_t timeout_ms, const char *what)
{
    TickType_t start = xTaskGetTickCount();
    esp_err_t ret = ESP_FAIL;

    do {
        ret = esp_cam_sls_ioctl(sls, cmd, arg);
        if (ret == ESP_OK) {
            return;
        }
        vTaskDelay(pdMS_TO_TICKS(SLS_POLL_PERIOD_MS));
    } while ((xTaskGetTickCount() - start) * portTICK_PERIOD_MS < timeout_ms);

    printf("timeout waiting for %s (last=%s)\r\n", what, esp_err_to_name(ret));
    TEST_FAIL_MESSAGE(what);
}

/**
 * @brief Drop detect() prefill via LP cycle so later GET must come from the timer task.
 */
static void sls_invalidate_cache_via_low_power(esp_cam_sls_device_t *sls)
{
    int lp = 1;

    TEST_ESP_OK(esp_cam_sls_ioctl(sls, ESP_CAM_SLS_IOCTL_LOW_POWER_SWITCH, &lp));
    lp = 0;
    TEST_ESP_OK(esp_cam_sls_ioctl(sls, ESP_CAM_SLS_IOCTL_LOW_POWER_SWITCH, &lp));
}

TEST_CASE("Camera sls spectrum + flicker periodic sample", "[video]")
{
    i2c_master_bus_handle_t bus_handle;
    esp_sccb_io_handle_t sccb_io;
    esp_cam_sls_device_t *sls = NULL;
    esp_cam_sls_dev_info_t info = {0};
    esp_cam_sls_spectrum_t spectrum = {0};
    esp_cam_sls_flicker_t flicker = {0};
    int spectrum_ok = 0;
    int flicker_ok = 0;

    bus_handle = sls_test_i2c_bus_init(&sccb_io);

    esp_cam_sls_config_t sls_config = {
        .sccb_handle = sccb_io,
        .sample_rate_ticks = pdMS_TO_TICKS(SLS_POLL_PERIOD_MS),
        .platform_data = NULL,
    };
    sls = SLS_TEST_DETECT(&sls_config);
    TEST_ASSERT_MESSAGE(sls != NULL, "detect fail");
    printf("SLS: %s (sccb=0x%02x)\r\n", esp_cam_sls_get_name(sls), SLS_TEST_SCCB_ADDR);

    TEST_ESP_OK(esp_cam_sls_ioctl(sls, ESP_CAM_SLS_IOCTL_GET_INFO, &info));
    printf("info: mode=%d channels=%d caps=0x%08" PRIx32 "\r\n",
           (int)info.mode, info.channel_count, info.caps);
    TEST_ASSERT_EQUAL(ESP_CAM_SLS_MODE_COMBINED, info.mode);
    TEST_ASSERT_TRUE(info.caps & ESP_CAM_SLS_CAP_SPECTRUM);
    TEST_ASSERT_TRUE(info.caps & ESP_CAM_SLS_CAP_FLICKER_5060);
#if CONFIG_SLS_TEST_TCS3448 && CONFIG_TCS3448_COMBINED_18CH_FORMAT
    TEST_ASSERT_EQUAL(13, info.channel_count);
#elif CONFIG_SLS_TEST_AS7341
    TEST_ASSERT_EQUAL(10, info.channel_count);
#endif

    /*
     * detect() may prefill cache synchronously. Clear via LP so the following
     * waits exercise the background sample task only (no FORCE_SAMPLE).
     * Change ambient light here if asserting specific 50/60 Hz flags.
     */
    printf("invalidate detect prefill via low-power cycle\r\n");
    sls_invalidate_cache_via_low_power(sls);

    sls_wait_get_ok(sls, ESP_CAM_SLS_IOCTL_GET_SPECTRUM, &spectrum,
                    SLS_READY_TIMEOUT_MS, "background spectrum");
    TEST_ASSERT_TRUE(spectrum.valid);
    TEST_ASSERT_TRUE(spectrum.integration_us > 0);
    TEST_ASSERT_TRUE(spectrum.gain_x100 > 0);
    /* CLEAR below is spectrum.adc.clear (raw), not spectrum.basic.clear. */
    printf("ready spectrum: CLEAR=%u gain_x100=%" PRIu32 " tint_us=%" PRIu32 "\r\n",
           spectrum.adc.clear, spectrum.gain_x100, spectrum.integration_us);

    sls_wait_get_ok(sls, ESP_CAM_SLS_IOCTL_GET_FLICKER, &flicker,
                    SLS_READY_TIMEOUT_MS, "background flicker");
    TEST_ASSERT_TRUE(flicker.valid);
    printf("ready flicker: 50Hz=%d 60Hz=%d sat=%d\r\n",
           (int)flicker.flicker_100hz, (int)flicker.flicker_120hz, (int)flicker.sat);
    /* Specific 50/60 Hz bits need a known mains/modulated source — not asserted here. */

    for (int i = 0; i < SLS_POLL_ROUNDS; i++) {
        /*
         * GET_SPECTRUM fills both spectrum.adc (raw ADC) and spectrum.basic
         * (adc stripped of gain/tint). This loop logs .adc only.
         */
        esp_err_t ret_sp = esp_cam_sls_ioctl(sls, ESP_CAM_SLS_IOCTL_GET_SPECTRUM, &spectrum);
        esp_err_t ret_fd = esp_cam_sls_ioctl(sls, ESP_CAM_SLS_IOCTL_GET_FLICKER, &flicker);

        printf("[%d] spectrum=%s flicker=%s\r\n", i,
               ret_sp == ESP_OK ? "OK" : "NO_DATA",
               ret_fd == ESP_OK ? "OK" : "NO_DATA");

        if (ret_sp == ESP_OK) {
            spectrum_ok++;
            /* Log raw ADC counts (not spectrum.basic). */
            printf("  ADC  F1=%u F2=%u FZ=%u F3=%u F4=%u FY=%u F5=%u\r\n",
                   spectrum.adc.f1, spectrum.adc.f2, spectrum.adc.fz, spectrum.adc.f3,
                   spectrum.adc.f4, spectrum.adc.fy, spectrum.adc.f5);
            printf("       FXL=%u F6=%u F7=%u F8=%u NIR=%u CLEAR=%u\r\n",
                   spectrum.adc.fxl, spectrum.adc.f6, spectrum.adc.f7, spectrum.adc.f8,
                   spectrum.adc.nir, spectrum.adc.clear);
            printf("  gain_x100=%" PRIu32 " tint_us=%" PRIu32 "\r\n",
                   spectrum.gain_x100, spectrum.integration_us);
        }

        if (ret_fd == ESP_OK) {
            flicker_ok++;
            /* 100Hz light → 50Hz mains; 120Hz light → 60Hz mains */
            printf("  flicker 50Hz=%d 60Hz=%d sat=%d\r\n",
                   (int)flicker.flicker_100hz, (int)flicker.flicker_120hz, (int)flicker.sat);
        }

        vTaskDelay(pdMS_TO_TICKS(SLS_POLL_PERIOD_MS));
    }

    TEST_ASSERT_TRUE_MESSAGE(spectrum_ok > 0, "no valid spectrum during periodic GET");
    TEST_ASSERT_TRUE_MESSAGE(flicker_ok > 0, "no valid flicker during periodic GET");

    TEST_ESP_OK(esp_cam_sls_del_dev(sls));
    sls_test_i2c_bus_deinit(bus_handle, sccb_io);
}

#endif /* CONFIG_SLS_TEST_TCS3448 || CONFIG_SLS_TEST_AS7341 */

void app_main(void)
{
    printf("\r\n");
    printf("\\ \\     /_ _| __ \\  ____|  _ \\  \r\n");
    printf(" \\ \\   /   |  |   | __|   |   |\r\n");
    printf("  \\ \\ /    |  |   | |     |   | \r\n");
    printf("   \\_/   ___|____/ _____|\\___/  \r\n");

    unity_run_menu();
}
