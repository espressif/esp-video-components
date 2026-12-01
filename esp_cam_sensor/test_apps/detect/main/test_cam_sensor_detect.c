/*
 * SPDX-FileCopyrightText: 2024-2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <esp_log.h>
#include <esp_system.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_sccb_intf.h"
#include "esp_sccb_i2c.h"
#include "esp_cam_sensor.h"
#include "esp_cam_ircut.h"
#if CONFIG_SOC_ISP_SUPPORTED
#include "esp_cam_als.h"
#include "esp_cam_led.h"
#if CONFIG_CAM_ALS_PT1411
#include "pt1411.h"
#endif

#if CONFIG_CAM_LED_IR2835
#include "ir2835.h"
#endif

#if CONFIG_CAM_LED_TCJ60
#include "tcj60.h"
#endif
#endif // CONFIG_SOC_ISP_SUPPORTED

#if CONFIG_CAM_MOTOR_DW9714 && !CONFIG_CAM_MOTOR_DW9714_AUTO_DETECT
#include "dw9714.h"
#endif
#if CONFIG_CAMERA_SENSOR_MOTOR_DETECT_METHOD_STATIC_STORE && CONFIG_CAM_MOTOR_FP5510_AUTO_DETECT
#include "esp_cam_motor_detect.h"
#include "fp5510.h"
#endif

#include "unity.h"
#include "unity_test_utils.h"
#include "unity_test_utils_memory.h"

#if CONFIG_CAMERA_BF20A6
#include "bf20a6.h"
#define SCCB0_CAM_DEVICE_ADDR BF20A6_SCCB_ADDR
#elif CONFIG_CAMERA_BF3031
#include "bf3031.h"
#define SCCB0_CAM_DEVICE_ADDR BF3031_SCCB_ADDR
#elif CONFIG_CAMERA_BF3901
#include "bf3901.h"
#define SCCB0_CAM_DEVICE_ADDR BF3901_SCCB_ADDR
#elif CONFIG_CAMERA_BF3925
#include "bf3925.h"
#define SCCB0_CAM_DEVICE_ADDR BF3925_SCCB_ADDR
#elif CONFIG_CAMERA_BF3A03
#include "bf3a03.h"
#define SCCB0_CAM_DEVICE_ADDR BF3A03_SCCB_ADDR
#elif CONFIG_CAMERA_GC0308
#include "gc0308.h"
#define SCCB0_CAM_DEVICE_ADDR GC0308_SCCB_ADDR
#elif CONFIG_CAMERA_GC032A
#include "gc032a.h"
#define SCCB0_CAM_DEVICE_ADDR GC032A_SCCB_ADDR
#elif CONFIG_CAMERA_GC2053
#include "gc2053.h"
#define SCCB0_CAM_DEVICE_ADDR GC2053_SCCB_ADDR
#elif CONFIG_CAMERA_GC2145
#include "gc2145.h"
#define SCCB0_CAM_DEVICE_ADDR GC2145_SCCB_ADDR
#elif CONFIG_CAMERA_LT6911
#include "lt6911.h"
#define SCCB0_CAM_DEVICE_ADDR LT6911_SCCB_ADDR
#elif CONFIG_CAMERA_GC2607
#include "gc2607.h"
#define SCCB0_CAM_DEVICE_ADDR GC2607_SCCB_ADDR
#elif CONFIG_CAMERA_JXH63P
#include "jxh63p.h"
#define SCCB0_CAM_DEVICE_ADDR JXH63P_SCCB_ADDR
#elif CONFIG_CAMERA_MAT130A
#include "mat130a.h"
#define SCCB0_CAM_DEVICE_ADDR MAT130A_SCCB_ADDR
#elif CONFIG_CAMERA_MIRA220
#include "mira220.h"
#define SCCB0_CAM_DEVICE_ADDR MIRA220_SCCB_ADDR
#elif CONFIG_CAMERA_MIT245
#include "mit245.h"
#define SCCB0_CAM_DEVICE_ADDR MIT245_SCCB_ADDR
#elif CONFIG_CAMERA_MT9D111
#include "mt9d111.h"
#define SCCB0_CAM_DEVICE_ADDR MT9D111_SCCB_ADDR
#elif CONFIG_CAMERA_OS02N10
#include "os02n10.h"
#define SCCB0_CAM_DEVICE_ADDR OS02N10_SCCB_ADDR
#elif CONFIG_CAMERA_OV2640
#include "ov2640.h"
#define SCCB0_CAM_DEVICE_ADDR OV2640_SCCB_ADDR
#elif CONFIG_CAMERA_OV2710
#include "ov2710.h"
#define SCCB0_CAM_DEVICE_ADDR OV2710_SCCB_ADDR
#elif CONFIG_CAMERA_OV3640
#include "ov3640.h"
#define SCCB0_CAM_DEVICE_ADDR OV3640_SCCB_ADDR
#elif CONFIG_CAMERA_OV3660
#include "ov3660.h"
#define SCCB0_CAM_DEVICE_ADDR OV3660_SCCB_ADDR
#elif CONFIG_CAMERA_OV5640
#include "ov5640.h"
#define SCCB0_CAM_DEVICE_ADDR OV5640_SCCB_ADDR
#elif CONFIG_CAMERA_OV5645
#include "ov5645.h"
#define SCCB0_CAM_DEVICE_ADDR OV5645_SCCB_ADDR
#elif CONFIG_CAMERA_OV5647
#include "ov5647.h"
#define SCCB0_CAM_DEVICE_ADDR OV5647_SCCB_ADDR
#elif CONFIG_CAMERA_OV9281
#include "ov9281.h"
#define SCCB0_CAM_DEVICE_ADDR OV9281_SCCB_ADDR
#elif CONFIG_CAMERA_SC030IOT
#include "sc030iot.h"
#define SCCB0_CAM_DEVICE_ADDR SC030IOT_SCCB_ADDR
#elif CONFIG_CAMERA_SC035HGS
#include "sc035hgs.h"
#define SCCB0_CAM_DEVICE_ADDR SC035HGS_SCCB_ADDR
#elif CONFIG_CAMERA_SC101IOT
#include "sc101iot.h"
#define SCCB0_CAM_DEVICE_ADDR SC101IOT_SCCB_ADDR
#elif CONFIG_CAMERA_SC121AT
#include "sc121at.h"
#define SCCB0_CAM_DEVICE_ADDR SC121AT_SCCB_ADDR
#elif CONFIG_CAMERA_SC132GS
#include "sc132gs.h"
#define SCCB0_CAM_DEVICE_ADDR SC132GS_SCCB_ADDR
#elif CONFIG_CAMERA_SC202CS
#include "sc202cs.h"
#define SCCB0_CAM_DEVICE_ADDR SC202CS_SCCB_ADDR
#elif CONFIG_CAMERA_SC1346
#include "sc1346.h"
#define SCCB0_CAM_DEVICE_ADDR SC1346_SCCB_ADDR
#elif CONFIG_CAMERA_SC2331
#include "sc2331.h"
#define SCCB0_CAM_DEVICE_ADDR SC2331_SCCB_ADDR
#elif CONFIG_CAMERA_SC2336
#include "sc2336.h"
#define SCCB0_CAM_DEVICE_ADDR SC2336_SCCB_ADDR
#elif CONFIG_CAMERA_SC2337P
#include "sc2337p.h"
#define SCCB0_CAM_DEVICE_ADDR SC2337P_SCCB_ADDR
#elif CONFIG_CAMERA_SP0A39
#include "sp0a39.h"
#define SCCB0_CAM_DEVICE_ADDR SP0A39_SCCB_ADDR
#elif CONFIG_CAMERA_STI2250
#include "sti2250.h"
#define SCCB0_CAM_DEVICE_ADDR STI2250_SCCB_ADDR
#elif CONFIG_CAMERA_PIVARIETY
#include "pivariety.h"
#define SCCB0_CAM_DEVICE_ADDR PIVARIETY_SCCB_ADDR
#elif CONFIG_CAMERA_ARDUCAM_IMX500
#include "arducam_imx500.h"
#define SCCB0_CAM_DEVICE_ADDR ARDUCAM_IMX500_SCCB_ADDR
#elif CONFIG_CAMERA_TC358743
#include "tc358743.h"
#define SCCB0_CAM_DEVICE_ADDR TC358743_SCCB_ADDR
#else
#define SCCB0_CAM_DEVICE_ADDR 0x01
#endif

#if CONFIG_CAM_IRCUT_AP1511B
#include "ap1511b.h"
#endif

/* SCCB */
#define SCCB0_SCL             CONFIG_SCCB0_SCL
#define SCCB0_SDA             CONFIG_SCCB0_SDA
#define SCCB0_FREQ_HZ         CONFIG_SCCB0_FREQUENCY
#define SCCB0_PORT_NUM        I2C_NUM_0
#define IRCUT_GPIO_FBC        14
#define TEST_MEMORY_LEAK_THRESHOLD (-100)

static size_t before_free_8bit;
static size_t before_free_32bit;

static void check_leak(size_t before_free, size_t after_free, const char *type)
{
    ssize_t delta = after_free - before_free;
    printf("MALLOC_CAP_%s: Before %u bytes free, After %u bytes free (delta %d)\n", type, before_free, after_free, delta);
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

TEST_CASE("Camera sensor detect test", "[video]")
{
    i2c_master_bus_config_t i2c_bus_config = {
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .i2c_port = SCCB0_PORT_NUM,
        .scl_io_num = SCCB0_SCL,
        .sda_io_num = SCCB0_SDA,
        .glitch_ignore_cnt = 7,
    };
    i2c_master_bus_handle_t bus_handle;
    esp_sccb_io_handle_t sccb_io;

    TEST_ESP_OK(i2c_new_master_bus(&i2c_bus_config, &bus_handle));

    sccb_i2c_config_t sccb_config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = SCCB0_CAM_DEVICE_ADDR,
        .scl_speed_hz = SCCB0_FREQ_HZ,
    };

    TEST_ESP_OK(sccb_new_i2c_io(bus_handle, &sccb_config, &sccb_io));

    esp_cam_sensor_config_t cam0_config = {
        .sccb_handle = sccb_io,
        .reset_pin = -1,
        .pwdn_pin = -1,
        .xclk_pin = -1,
    };
    esp_cam_sensor_device_t *cam0 = NULL;
#if CONFIG_CAMERA_BF20A6
    cam0 = bf20a6_detect(&cam0_config);
#elif CONFIG_CAMERA_BF3031
    cam0 = bf3031_detect(&cam0_config);
#elif CONFIG_CAMERA_BF3901
    cam0 = bf3901_detect(&cam0_config);
#elif CONFIG_CAMERA_BF3925
    cam0 = bf3925_detect(&cam0_config);
#elif CONFIG_CAMERA_BF3A03
    cam0 = bf3a03_detect(&cam0_config);
#elif CONFIG_CAMERA_GC0308
    cam0 = gc0308_detect(&cam0_config);
#elif CONFIG_CAMERA_GC032A
    cam0 = gc032a_detect(&cam0_config);
#elif CONFIG_CAMERA_GC2053
    cam0 = gc2053_detect(&cam0_config);
#elif CONFIG_CAMERA_GC2145
    cam0 = gc2145_detect(&cam0_config);
#elif CONFIG_CAMERA_LT6911
    cam0 = lt6911_detect(&cam0_config);
#elif CONFIG_CAMERA_GC2607
    cam0 = gc2607_detect(&cam0_config);
#elif CONFIG_CAMERA_JXH63P
    cam0 = jxh63p_detect(&cam0_config);
#elif CONFIG_CAMERA_MAT130A
    cam0 = mat130a_detect(&cam0_config);
#elif CONFIG_CAMERA_MIRA220
    cam0 = mira220_detect(&cam0_config);
#elif CONFIG_CAMERA_MIT245
    cam0 = mit245_detect(&cam0_config);
#elif CONFIG_CAMERA_MT9D111
    cam0 = mt9d111_detect(&cam0_config);
#elif CONFIG_CAMERA_OS02N10
    cam0 = os02n10_detect(&cam0_config);
#elif CONFIG_CAMERA_OV2640
    cam0 = ov2640_detect(&cam0_config);
#elif CONFIG_CAMERA_OV2710
    cam0 = ov2710_detect(&cam0_config);
#elif CONFIG_CAMERA_OV3640
    cam0 = ov3640_detect(&cam0_config);
#elif CONFIG_CAMERA_OV3660
    cam0 = ov3660_detect(&cam0_config);
#elif CONFIG_CAMERA_OV5640
    cam0 = ov5640_detect(&cam0_config);
#elif CONFIG_CAMERA_OV5645
    cam0 = ov5645_detect(&cam0_config);
#elif CONFIG_CAMERA_OV5647
    cam0 = ov5647_detect(&cam0_config);
#elif CONFIG_CAMERA_OV9281
    cam0 = ov9281_detect(&cam0_config);
#elif CONFIG_CAMERA_SC030IOT
    cam0 = sc030iot_detect(&cam0_config);
#elif CONFIG_CAMERA_SC035HGS
    cam0 = sc035hgs_detect(&cam0_config);
#elif CONFIG_CAMERA_SC101IOT
    cam0 = sc101iot_detect(&cam0_config);
#elif CONFIG_CAMERA_SC121AT
    cam0 = sc121at_detect(&cam0_config);
#elif CONFIG_CAMERA_SC132GS
    cam0 = sc132gs_detect(&cam0_config);
#elif CONFIG_CAMERA_SC202CS
    cam0 = sc202cs_detect(&cam0_config);
#elif CONFIG_CAMERA_SC2331
    cam0 = sc2331_detect(&cam0_config);
#elif CONFIG_CAMERA_SC2336
    cam0 = sc2336_detect(&cam0_config);
#elif CONFIG_CAMERA_SC2337P
    cam0 = sc2337p_detect(&cam0_config);
#elif CONFIG_CAMERA_SC1346
    cam0 = sc1346_detect(&cam0_config);
#elif CONFIG_CAMERA_SP0A39
    cam0 = sp0a39_detect(&cam0_config);
#elif CONFIG_CAMERA_STI2250
    cam0 = sti2250_detect(&cam0_config);
#elif CONFIG_CAMERA_PIVARIETY
    cam0 = pivariety_detect(&cam0_config);
#elif CONFIG_CAMERA_ARDUCAM_IMX500
    cam0 = arducam_imx500_detect(&cam0_config);
#elif CONFIG_CAMERA_TC358743
    cam0 = tc358743_detect(&cam0_config);
#endif

    TEST_ASSERT_MESSAGE(cam0 != NULL, "detect fail");
    TEST_ESP_OK(esp_cam_sensor_del_dev(cam0));
    TEST_ESP_OK(esp_sccb_del_i2c_io(sccb_io));

    TEST_ESP_OK(i2c_del_master_bus(bus_handle));
}

TEST_CASE("Camera ircut detect test", "[video]")
{
    esp_cam_ircut_config_t ircut_config = {
        .gpio_pwdn = -1,
        .gpio_fbc = -1,
        .gpio_en = -1,
        .platform_data = NULL,
    };
    esp_cam_ircut_device_t *ircut = NULL;
#if CONFIG_CAM_IRCUT_AP1511B
    ircut_config.gpio_fbc = IRCUT_GPIO_FBC;
    ircut = ap1511b_detect(&ircut_config);
#endif

    TEST_ASSERT_MESSAGE(ircut != NULL, "detect fail");
    TEST_ESP_OK(esp_cam_ircut_del_dev(ircut));
}

#if CONFIG_SOC_ISP_SUPPORTED
TEST_CASE("Camera als detect test", "[video]")
{
    adc_oneshot_unit_handle_t adc1_handle;
    adc_oneshot_unit_init_cfg_t init_config1 = {
        .unit_id = ADC_UNIT_1, // Use ADC1
    };
    ESP_ERROR_CHECK(adc_oneshot_new_unit(&init_config1, &adc1_handle));
    esp_cam_als_config_t als_config = {
        .adc_handle = adc1_handle,
        .channel = ADC_CHANNEL_0,
        .cali_enable = true,
        .platform_data = NULL,
    };
    esp_cam_als_device_t *als = NULL;
#if CONFIG_CAM_ALS_PT1411
    als = pt1411_detect(&als_config);
#endif
    TEST_ASSERT_MESSAGE(als != NULL, "detect fail");
    TEST_ESP_OK(esp_cam_als_del_dev(als));
    TEST_ESP_OK(adc_oneshot_del_unit(adc1_handle));
}

TEST_CASE("Camera led detect test", "[video]")
{
    esp_cam_led_config_t led_config = {
        .type = ESP_CAM_LED_HW_TYPE_GPIO,
        .gpio_ctrl = 14,
        .gpio_en = -1,
        .platform_data = NULL,
    };
    esp_cam_led_device_t *led = NULL;
#if CONFIG_CAM_LED_IR2835
    led = ir2835_detect(&led_config);
#endif
    TEST_ASSERT_MESSAGE(led != NULL, "detect fail");
    TEST_ESP_OK(esp_cam_led_del_dev(led));
}

#if CONFIG_CAM_LED_TCJ60
TEST_CASE("Camera tcj60 led detect test", "[video]")
{
    esp_cam_led_config_t led_config = {
        .type = ESP_CAM_LED_HW_TYPE_LEDC,
        .gpio_ctrl = 15,
        .gpio_en = -1,
        .platform_data = NULL,
    };
    esp_cam_led_device_t *led = tcj60_detect(&led_config);
    TEST_ASSERT_MESSAGE(led != NULL, "detect fail");
    TEST_ESP_OK(esp_cam_led_del_dev(led));

    /*
     * Some resources are lazy allocated in LEDC driver at the first use, and LEDC driver does not provide
     * context free mechanism, so the leak is checked after the first detect
     */
    before_free_8bit = heap_caps_get_free_size(MALLOC_CAP_8BIT);
    before_free_32bit = heap_caps_get_free_size(MALLOC_CAP_32BIT);
    uint32_t size = esp_get_free_heap_size();

    // detect and delete for 10 times to test whether memory leaking exists
    for (int i = 0; i < 10; i++) {
        led = tcj60_detect(&led_config);
        TEST_ASSERT_MESSAGE(led != NULL, "detect fail");
        TEST_ESP_OK(esp_cam_led_del_dev(led));
    }
    TEST_ASSERT_INT32_WITHIN(100, size, esp_get_free_heap_size());
}
#endif
#endif

#if (CONFIG_CAM_MOTOR_DW9714 && !CONFIG_CAM_MOTOR_DW9714_AUTO_DETECT) || \
    (CONFIG_CAMERA_SENSOR_MOTOR_DETECT_METHOD_STATIC_STORE && CONFIG_CAM_MOTOR_FP5510_AUTO_DETECT)
#if CONFIG_CAMERA_SENSOR_MOTOR_DETECT_METHOD_STATIC_STORE && CONFIG_CAM_MOTOR_FP5510_AUTO_DETECT
extern esp_cam_motor_device_t *__esp_cam_motor_detect_fn_fp5510_detect(void *config);
#endif

TEST_CASE("Camera motor link test", "[video]")
{
#if CONFIG_CAM_MOTOR_DW9714 && !CONFIG_CAM_MOTOR_DW9714_AUTO_DETECT
    /* Keep an actual symbol reference to dw9714_detect so the compiler cannot
     * fold away the non-null check and drop dw9714.o during linking. */
    esp_cam_motor_device_t *(* volatile manual_detect)(esp_cam_motor_config_t *) = dw9714_detect;
    TEST_ASSERT_NOT_NULL(manual_detect);
#endif
#if CONFIG_CAMERA_SENSOR_MOTOR_DETECT_METHOD_STATIC_STORE && CONFIG_CAM_MOTOR_FP5510_AUTO_DETECT
    esp_cam_motor_detect_fn_t *start = NULL;
    esp_cam_motor_detect_fn_t *end = NULL;

    esp_cam_motor_detect_get_array(&start, &end);
    TEST_ASSERT_NOT_NULL(start);
    TEST_ASSERT_NOT_NULL(end);
    TEST_ASSERT_EQUAL_UINT32(1, (uint32_t)(end - start));
    TEST_ASSERT_EQUAL_HEX16(FP5510_SCCB_ADDR, start[0].sccb_addr);
    TEST_ASSERT_EQUAL_PTR(__esp_cam_motor_detect_fn_fp5510_detect, start[0].detect);
#endif
}
#endif

void app_main(void)
{
    /**
     * \ \     /_ _| __ \  ____|  _ \
     *  \ \   /   |  |   | __|   |   |
     *   \ \ /    |  |   | |     |   |
     *    \_/   ___|____/ _____|\___/
    */

    printf("\r\n");
    printf("\\ \\     /_ _| __ \\  ____|  _ \\  \r\n");
    printf(" \\ \\   /   |  |   | __|   |   |\r\n");
    printf("  \\ \\ /    |  |   | |     |   | \r\n");
    printf("   \\_/   ___|____/ _____|\\___/  \r\n");

    unity_run_menu();
}
