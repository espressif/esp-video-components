/*
 * SPDX-FileCopyrightText: 2024-2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "unity.h"
#include "unity_test_utils.h"
#include "unity_test_utils_memory.h"

#include "esp_ipa.h"
#include "esp_ipa_detect.h"
#include "esp_ipa_req.h"
#include "esp_ipa_state.h"

extern esp_err_t esp_ipa_pipeline_request_base(esp_ipa_pipeline_handle_t handle, const esp_ipa_sensor_t *sensor,
        esp_ipa_metadata_t *metadata, uint32_t req, void *data);

#define TEST_MEMORY_LEAK_THRESHOLD (-256)

#define IPA_TARGET_NAME     "test_apps_dummy"
#define IPA_TARGET_NAME_2   "test_apps_dummy_2"
#define IPA_TARGET_NAME_3   "test_apps_dummy_3"

static size_t before_free_8bit;
static size_t before_free_32bit;
static const char *TAG = "dummy";

static esp_err_t dummy_awb_s_ct(esp_ipa_pipeline_handle_t handle, uint32_t ct)
{
    return esp_ipa_pipeline_ioctl(handle, ESP_IPA_AWB_S_CT, &ct);
}

static esp_err_t dummy_awb_s_reset(esp_ipa_pipeline_handle_t handle)
{
    return esp_ipa_pipeline_ioctl(handle, ESP_IPA_AWB_S_RESET, NULL);
}

static esp_ipa_sensor_focus_t s_esp_ipa_sensor_info = {
    .max_pos = 1000,
    .min_pos = 0,
    .cur_pos = 0,
    .step_pos = 1,
    .start_time = 0,
    .period_in_us = 1000,
    .codes_per_step = 1,
    .mode = 0x2,
};

static const esp_ipa_sensor_t s_esp_ipa_sensor = {
    .width = 1080,
    .height = 720,
    .cur_exposure = 28e3,
    .max_exposure = 97e3,
    .min_exposure = 10e3,
    .cur_gain = 1.0,
    .max_gain = 16.0,
    .min_gain = 1.0,
    .focus_info = &s_esp_ipa_sensor_info,
    .max_ae_target_level = 1000,
    .min_ae_target_level = 0,
    .step_ae_target_level = 10,
};

static void check_leak(size_t before_free, size_t after_free, const char *type)
{
    ssize_t delta = after_free - before_free;
    printf("MALLOC_CAP_%s: Before %zu bytes free, After %zu bytes free (delta %zd)\n", type, before_free, after_free, delta);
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

TEST_CASE("enumerate IPA configs of the same sensor", "[IPA]")
{
    const esp_ipa_config_t *first = esp_ipa_pipeline_get_config(IPA_TARGET_NAME);
    const esp_ipa_config_t *enum0 = esp_ipa_pipeline_enum_configs(IPA_TARGET_NAME, 0);
    const esp_ipa_config_t *enum1 = esp_ipa_pipeline_enum_configs(IPA_TARGET_NAME, 1);
    const esp_ipa_config_t *enum2 = esp_ipa_pipeline_enum_configs(IPA_TARGET_NAME, 2);
    const esp_ipa_config_t *enum3 = esp_ipa_pipeline_enum_configs(IPA_TARGET_NAME, 3);
    const esp_ipa_config_t *dummy2 = esp_ipa_pipeline_get_config(IPA_TARGET_NAME_2);

    TEST_ASSERT_NOT_NULL(first);
    TEST_ASSERT_EQUAL_PTR(first, enum0);
    TEST_ASSERT_NOT_NULL(first->ext);
    TEST_ASSERT_EQUAL(1, first->ext->hue);
    TEST_ASSERT_EQUAL_STRING("0", first->description);

    TEST_ASSERT_NOT_NULL(enum1);
    TEST_ASSERT_NOT_EQUAL(first, enum1);
    TEST_ASSERT_NOT_NULL(enum1->ext);
    TEST_ASSERT_EQUAL(10, enum1->ext->hue);
    TEST_ASSERT_EQUAL(20, enum1->ext->brightness);
    TEST_ASSERT_EQUAL_STRING("alt", enum1->description);

    TEST_ASSERT_NOT_NULL(enum2);
    TEST_ASSERT_NOT_EQUAL(enum1, enum2);
    TEST_ASSERT_NOT_NULL(enum2->ext);
    TEST_ASSERT_EQUAL(40, enum2->ext->hue);
    TEST_ASSERT_EQUAL(80, enum2->ext->brightness);
    TEST_ASSERT_EQUAL(12, enum2->ext->stats_region.left);
    TEST_ASSERT_EQUAL_STRING("10", enum2->description);

    TEST_ASSERT_NOT_NULL(enum3);
    TEST_ASSERT_NOT_EQUAL(enum2, enum3);
    TEST_ASSERT_NOT_NULL(enum3->ext);
    TEST_ASSERT_EQUAL(30, enum3->ext->hue);
    TEST_ASSERT_EQUAL(5, enum3->ext->brightness);
    TEST_ASSERT_EQUAL(8, enum3->ext->stats_region.left);
    TEST_ASSERT_EQUAL_STRING("2", enum3->description);

    TEST_ASSERT_NULL(esp_ipa_pipeline_enum_configs(IPA_TARGET_NAME, 4));
    TEST_ASSERT_NULL(esp_ipa_pipeline_enum_configs(IPA_TARGET_NAME, -1));
    TEST_ASSERT_NULL(esp_ipa_pipeline_enum_configs("not_exist_sensor", 0));

    TEST_ASSERT_NOT_NULL(dummy2);
    TEST_ASSERT_EQUAL_PTR(dummy2, esp_ipa_pipeline_enum_configs(IPA_TARGET_NAME_2, 0));
    TEST_ASSERT_NULL(esp_ipa_pipeline_enum_configs(IPA_TARGET_NAME_2, 1));
}

TEST_CASE("set IPA pipeline config dynamically", "[IPA]")
{
    const esp_ipa_config_t *base = esp_ipa_pipeline_get_config(IPA_TARGET_NAME);
    const esp_ipa_config_t *night = esp_ipa_pipeline_enum_configs(IPA_TARGET_NAME, 3);
    const esp_ipa_config_t *day = esp_ipa_pipeline_enum_configs(IPA_TARGET_NAME, 2);
    esp_ipa_pipeline_handle_t handle = NULL;
    esp_ipa_metadata_t metadata = {0};
    static esp_ipa_config_t cfg;

    TEST_ASSERT_NOT_NULL(base);
    TEST_ASSERT_NOT_NULL(night);
    TEST_ASSERT_NOT_NULL(day);

    TEST_ESP_OK(esp_ipa_pipeline_create(base, &handle));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, esp_ipa_pipeline_set_config(NULL, base, &s_esp_ipa_sensor, &metadata));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, esp_ipa_pipeline_set_config(handle, NULL, &s_esp_ipa_sensor, &metadata));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, esp_ipa_pipeline_set_config(handle, night, &s_esp_ipa_sensor, &metadata));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, esp_ipa_pipeline_set_config(handle, base, NULL, &metadata));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, esp_ipa_pipeline_set_config(handle, base, &s_esp_ipa_sensor, NULL));

    {
        static const char *bad_names[16];
        memcpy(&cfg, base, sizeof(cfg));
        TEST_ASSERT_TRUE(base->nums <= 16);
        for (int i = 0; i < base->nums; i++) {
            bad_names[i] = base->names[i];
        }
        bad_names[0] = strcmp(handle->ipa_array[0]->name, "esp_ipa_ext") ? "esp_ipa_ext" : "esp_ipa_ian";
        cfg.names = bad_names;
        TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, esp_ipa_pipeline_set_config(handle, &cfg, &s_esp_ipa_sensor, &metadata));

        memcpy(&cfg, base, sizeof(cfg));
        cfg.ext = NULL;
        TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, esp_ipa_pipeline_set_config(handle, &cfg, &s_esp_ipa_sensor, &metadata));
    }

    /* Switch to night ext: handle pointer stays, inherits new IPA/map after init. */
    {
        esp_ipa_pipeline_handle_t same = handle;

        memcpy(&cfg, base, sizeof(cfg));
        cfg.ext = night->ext;
        memset(&metadata, 0, sizeof(metadata));
        TEST_ESP_OK(esp_ipa_pipeline_set_config(handle, &cfg, &s_esp_ipa_sensor, &metadata));
        TEST_ASSERT_EQUAL_PTR(same, handle);
        TEST_ASSERT_EQUAL_PTR(&cfg, handle->config);
        TEST_ASSERT_EQUAL(30, metadata.hue);
        TEST_ASSERT_EQUAL(5, metadata.brightness);
    }
    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
    handle = NULL;

    /* Switch to day ext after a live pipeline is already initialized. */
    TEST_ESP_OK(esp_ipa_pipeline_create(base, &handle));
    memset(&metadata, 0, sizeof(metadata));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &s_esp_ipa_sensor, &metadata));
    TEST_ASSERT_EQUAL(1, metadata.hue);

    memcpy(&cfg, base, sizeof(cfg));
    cfg.ext = day->ext;
    memset(&metadata, 0, sizeof(metadata));
    TEST_ESP_OK(esp_ipa_pipeline_set_config(handle, &cfg, &s_esp_ipa_sensor, &metadata));
    TEST_ASSERT_EQUAL(40, metadata.hue);
    TEST_ASSERT_EQUAL(80, metadata.brightness);
    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
    handle = NULL;

    /* no-env → env: swapped-in modules are already initialized. */
    {
        static esp_ipa_ian_config_t ian_no_env;
        static esp_ipa_ian_luma_config_t luma_no_env;
        esp_ipa_stats_t stats = {
            .flags = IPA_STATS_FLAGS_AE,
            .ae_stats = {
                { 50 }, { 50 }, { 50 }, { 50 }, { 50 },
                { 50 }, { 50 }, { 50 }, { 50 }, { 50 },
                { 50 }, { 50 }, { 50 }, { 50 }, { 50 },
                { 50 }, { 50 }, { 50 }, { 50 }, { 50 },
                { 50 }, { 50 }, { 50 }, { 50 }, { 50 },
            },
        };

        TEST_ASSERT_NOT_NULL(base->ian);
        TEST_ASSERT_NOT_NULL(base->ian->luma);
        TEST_ASSERT_NOT_NULL(base->ian->luma->env);

        memcpy(&luma_no_env, base->ian->luma, sizeof(luma_no_env));
        luma_no_env.env = NULL;
        memcpy(&ian_no_env, base->ian, sizeof(ian_no_env));
        ian_no_env.luma = &luma_no_env;
        memcpy(&cfg, base, sizeof(cfg));
        cfg.ian = &ian_no_env;

        TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &handle));
        TEST_ESP_OK(esp_ipa_pipeline_init(handle, &s_esp_ipa_sensor, &metadata));
        memset(&metadata, 0, sizeof(metadata));
        TEST_ESP_OK(esp_ipa_pipeline_set_config(handle, base, &s_esp_ipa_sensor, &metadata));
        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
        TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
        handle = NULL;
    }

    /*
     * Rebuild failure (missing submodule) must not change the live handle contents.
     */
    {
        const esp_ipa_config_t *old_cfg;
        esp_ipa_t *old_ext;

        TEST_ESP_OK(esp_ipa_pipeline_create(base, &handle));
        TEST_ESP_OK(esp_ipa_pipeline_init(handle, &s_esp_ipa_sensor, &metadata));
        old_cfg = handle->config;
        old_ext = handle->ipa_array[0];

        memcpy(&cfg, base, sizeof(cfg));
        cfg.awb = NULL;
        TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG,
                          esp_ipa_pipeline_set_config(handle, &cfg, &s_esp_ipa_sensor, &metadata));
        TEST_ASSERT_EQUAL_PTR(old_cfg, handle->config);
        TEST_ASSERT_EQUAL_PTR(old_ext, handle->ipa_array[0]);
        TEST_ASSERT_EQUAL(1, metadata.hue);

        TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
        handle = NULL;
    }
}

TEST_CASE("detect IPAs", "[IPA]")
{
    const int counted = 1000;
    const esp_ipa_config_t *ipa_config = esp_ipa_pipeline_get_config(IPA_TARGET_NAME_2);

    esp_ipa_pipeline_handle_t handle = NULL;
    esp_ipa_stats_t stats = {
        .flags = IPA_STATS_FLAGS_AWB | IPA_STATS_FLAGS_AE | IPA_STATS_FLAGS_SHARPEN,
        .awb_stats = {
            {
                .counted = counted,
                .sum_b = counted * 140,
                .sum_g = counted * 200,
                .sum_r = counted * 110,
            }
        },
        .ae_stats = {
            { 50 }, { 50 }, { 50 }, { 50 }, { 50 },
            { 50 }, { 50 }, { 50 }, { 50 }, { 50 },
            { 50 }, { 50 }, { 50 }, { 50 }, { 50 },
            { 50 }, { 50 }, { 50 }, { 50 }, { 50 },
            { 50 }, { 50 }, { 50 }, { 50 }, { 50 }
        },
        .sharpen_stats = {
            .value = 75
        }
    };
    esp_ipa_metadata_t metadata = {0};

    TEST_ESP_OK(esp_ipa_pipeline_create(ipa_config, &handle));
    esp_ipa_pipeline_print(handle);
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &s_esp_ipa_sensor, &metadata));
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
}

TEST_CASE("Auto color correction test", "[IPA]")
{
    esp_ipa_pipeline_handle_t handle = NULL;
    esp_ipa_metadata_t metadata = {0};
    esp_ipa_stats_t stats = {0};
    const esp_ipa_config_t *ipa_config = esp_ipa_pipeline_get_config(IPA_TARGET_NAME);

    TEST_ESP_OK(esp_ipa_pipeline_create(ipa_config, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &s_esp_ipa_sensor, &metadata));

    esp_ipa_set_int32(handle->ipa_array[0], "ct", 0);

    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_ST);
    TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_CCM);
    TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_BLC);

    esp_ipa_set_float(handle->ipa_array[0], "dummy_gamma_luma", 15.4);
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_CCM, metadata.flags & IPA_METADATA_FLAGS_CCM);
    TEST_ASSERT_EQUAL_HEX32(0, memcmp(&metadata.ccm, &ipa_config->acc->ccm->luma_low_ccm, sizeof(esp_ipa_ccm_t)));

    esp_ipa_set_float(handle->ipa_array[0], "dummy_gamma_luma", 15.51);
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_CCM, metadata.flags & IPA_METADATA_FLAGS_CCM);

    static const struct {
        int ct;
        float m0;
        uint32_t saturation;
    } test_data[] = {
        {
            .ct = 1510,
            .m0 = 1.2,
            .saturation = 2,
        },
        {
            .ct = 1990,
            .m0 = 1.0,
            .saturation = 0,
        },
        {
            .ct = 10,
            .m0 = 1.1,
            .saturation = 1,
        },
        {
            .ct = 900,
            .m0 = 1.0,
            .saturation = 0,
        },
        {
            .ct = 2100,
            .m0 = 1.2,
            .saturation = 2,
        },
        {
            .ct = 2490,
            .m0 = 1.0,
            .saturation = 0,
        },
        {
            .ct = 1510,
            .m0 = 1.0,
            .saturation = 0,
        },
        {
            .ct = 999,
            .m0 = 1.1,
            .saturation = 1,
        },
        {
            .ct = 2400,
            .m0 = 1.2,
            .saturation = 2,
        },
        {
            .ct = 2600,
            .m0 = 1.3,
            .saturation = 3,
        },
        {
            .ct = 2499,
            .m0 = 1.2,
            .saturation = 2,
        },
        {
            .ct = 4001,
            .m0 = 1.4,
            .saturation = 4,
        },
        {
            .ct = 3410,
            .m0 = 1.3,
            .saturation = 3,
        },
        {
            .ct = 4510,
            .m0 = 1.5,
            .saturation = 5,
        },
        {
            .ct = 4490,
            .m0 = 1.4,
            .saturation = 4,
        },
        {
            .ct = 5000,
            .m0 = 1.5,
            .saturation = 5,
        },
        {
            .ct = 4490,
            .m0 = 1.4,
            .saturation = 4,
        },
        {
            .ct = 5001,
            .m0 = 1.5,
            .saturation = 5,
        },
        {
            .ct = 4490,
            .m0 = 1.4,
            .saturation = 4,
        },
        {
            .ct = 5999,
            .m0 = 1.5,
            .saturation = 5,
        },
        {
            .ct = 4490,
            .m0 = 1.4,
            .saturation = 4,
        },
        {
            .ct = 6000,
            .m0 = 1.5,
            .saturation = 5,
        },
        {
            .ct = 4490,
            .m0 = 1.4,
            .saturation = 4,
        },
        {
            .ct = 10001,
            .m0 = 1.5,
            .saturation = 5,
        },
    };

    for (int i = 0; i < ARRAY_SIZE(test_data); i++) {
        metadata.flags = 0;
        esp_ipa_set_int32(handle->ipa_array[0], "ct", test_data[i].ct);
        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
        if (test_data[i].m0 != 1.0) {
            TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_CCM, metadata.flags & IPA_METADATA_FLAGS_CCM);
            TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_ST, metadata.flags & IPA_METADATA_FLAGS_ST);
            TEST_ASSERT_EQUAL_HEX32(test_data[i].saturation, metadata.saturation);
            TEST_ASSERT_EQUAL_HEX32(test_data[i].m0, metadata.ccm.matrix[0][0]);
        } else {
            TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_CCM);
            TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_ST);
        }
    }

    static const struct {
        int ct;
        uint32_t gain_r;
        uint32_t gain_gr;
        uint32_t gain_gb;
        uint32_t gain_b;
    } test_lsc_data[] = {
        {
            .ct = 1000,
            .gain_r  = 256,
            .gain_gr = 384,
            .gain_gb = 512,
            .gain_b  = 640
        },
        {
            .ct = 2000,
            .gain_r  = 0
        },
        {
            .ct = 3000,
            .gain_r  = 0
        },
        {
            .ct = 4001,
            .gain_r  = 26,
            .gain_gr = 77,
            .gain_gb = 128,
            .gain_b  = 205
        },
        {
            .ct = 5000,
            .gain_r  = 0
        },
        {
            .ct = 6000,
            .gain_r  = 0
        },
        {
            .ct = 3999,
            .gain_r  = 256,
            .gain_gr = 384,
            .gain_gb = 512,
            .gain_b  = 640
        },
    };

    metadata.flags = 0;
    esp_ipa_set_int32(handle->ipa_array[0], "ct", 10000);
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));

    for (int i = 0; i < ARRAY_SIZE(test_lsc_data); i++) {
        metadata.flags = 0;
        esp_ipa_set_int32(handle->ipa_array[0], "ct", test_lsc_data[i].ct);
        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
        if (test_lsc_data[i].gain_r != 0) {
            TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_LSC, metadata.flags & IPA_METADATA_FLAGS_LSC);
            TEST_ASSERT_EQUAL_HEX32(test_lsc_data[i].gain_r,  metadata.lsc.gain_r[0].val);
            TEST_ASSERT_EQUAL_HEX32(test_lsc_data[i].gain_gr, metadata.lsc.gain_gr[0].val);
            TEST_ASSERT_EQUAL_HEX32(test_lsc_data[i].gain_gb, metadata.lsc.gain_gb[0].val);
            TEST_ASSERT_EQUAL_HEX32(test_lsc_data[i].gain_b,  metadata.lsc.gain_b[0].val);
        } else {
            TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_LSC);
        }
    }

    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));

    ipa_config = esp_ipa_pipeline_get_config(IPA_TARGET_NAME_2);

    TEST_ESP_OK(esp_ipa_pipeline_create(ipa_config, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &s_esp_ipa_sensor, &metadata));

    static const struct {
        int ct;
        float m0;
    } test_data_2[] = {
        {
            .ct = 2000,
            .m0 = 1.2,
        },
        {
            .ct = 100,
            .m0 = 1.1,
        },
        {
            .ct = 500,
            .m0 = 0,
        },
        {
            .ct = 1000,
            .m0 = 0,
        },
        {
            .ct = 1100,
            .m0 = 0,
        },
        {
            .ct = 1499,
            .m0 = 0,
        },
        {
            .ct = 1500,
            .m0 = 1.15,
        },
        {
            .ct = 1999,
            .m0 = 0,
        },
        {
            .ct = 2000,
            .m0 = 1.2,
        },
        {
            .ct = 4000,
            .m0 = 1.4,
        },
        {
            .ct = 4500,
            .m0 = 1.45,
        },
        {
            .ct = 4999,
            .m0 = 0,
        },
        {
            .ct = 5000,
            .m0 = 1.5,
        },
        {
            .ct = 6000,
            .m0 = 0,
        }
    };

    for (int i = 0; i < ARRAY_SIZE(test_data_2); i++) {
        metadata.flags = 0;
        esp_ipa_set_int32(handle->ipa_array[0], "ct", test_data_2[i].ct);
        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
        if (test_data_2[i].m0 != 0) {
            TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_CCM, metadata.flags & IPA_METADATA_FLAGS_CCM);
            TEST_ASSERT_EQUAL_HEX32(test_data_2[i].m0, metadata.ccm.matrix[0][0]);
        } else {
            TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_CCM);
        }
    }

    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));

    ipa_config = esp_ipa_pipeline_get_config(IPA_TARGET_NAME);

    TEST_ESP_OK(esp_ipa_pipeline_create(ipa_config, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &s_esp_ipa_sensor, &metadata));

    static const struct {
        float gain;
        uint32_t blc_top_left;
        uint32_t blc_top_right;
        uint32_t blc_bottom_left;
        uint32_t blc_bottom_right;
    } test_blc_data [] = {
        {
            .gain = 1.0,
            .blc_top_left = 0,
            .blc_top_right = 0,
            .blc_bottom_left = 0,
            .blc_bottom_right = 0,
        },
        {
            .gain = 17.0,
            .blc_top_left = 32,
            .blc_top_right = 32,
            .blc_bottom_left = 32,
            .blc_bottom_right = 32,
        },
        {
            .gain = 33.0,
            .blc_top_left = 48,
            .blc_top_right = 48,
            .blc_bottom_left = 48,
            .blc_bottom_right = 48,
        },
        {
            .gain = 49.0,
            .blc_top_left = 64,
            .blc_top_right = 64,
            .blc_bottom_left = 64,
            .blc_bottom_right = 64,
        },
        {
            .gain = 50.0,
            .blc_top_left = 0,
            .blc_top_right = 0,
            .blc_bottom_left = 0,
            .blc_bottom_right = 0,
        },
        {
            .gain = 1.0,
            .blc_top_left = 16,
            .blc_top_right = 16,
            .blc_bottom_left = 16,
            .blc_bottom_right = 16,
        },
        {
            .gain = 9.0,
            .blc_top_left = 0,
            .blc_top_right = 0,
            .blc_bottom_left = 0,
            .blc_bottom_right = 0,
        },
        {
            .gain = 17.0,
            .blc_top_left = 32,
            .blc_top_right = 32,
            .blc_bottom_left = 32,
            .blc_bottom_right = 32,
        },
    };

    esp_ipa_sensor_t esp_ipa_sensor_blc = s_esp_ipa_sensor;

    for (int i = 0; i < ARRAY_SIZE(test_blc_data); i++) {
        memset(&metadata, 0, sizeof(esp_ipa_metadata_t));
        esp_ipa_sensor_blc.cur_gain = test_blc_data[i].gain;
        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &esp_ipa_sensor_blc, &metadata));

        if (test_blc_data[i].blc_top_left != 0) {
            TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_BLC, metadata.flags & IPA_METADATA_FLAGS_BLC);
            TEST_ASSERT_TRUE(metadata.blc.stretch);
            TEST_ASSERT_EQUAL_HEX32(test_blc_data[i].blc_top_left, metadata.blc.top_left_chan_offset);
            TEST_ASSERT_EQUAL_HEX32(test_blc_data[i].blc_top_right, metadata.blc.top_right_chan_offset);
            TEST_ASSERT_EQUAL_HEX32(test_blc_data[i].blc_bottom_left, metadata.blc.bottom_left_chan_offset);
            TEST_ASSERT_EQUAL_HEX32(test_blc_data[i].blc_bottom_right, metadata.blc.bottom_right_chan_offset);
        } else {
            TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_BLC);
        }
    }

    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
}

TEST_CASE("ACC saturation luma table", "[IPA][ACC]")
{
    const esp_ipa_config_t *base = esp_ipa_pipeline_get_config(IPA_TARGET_NAME);
    static esp_ipa_config_t cfg;
    static esp_ipa_acc_config_t acc;
    static const esp_ipa_acc_sat_luma_t luma_table[] = {
        { .luma = 0, .saturation = 0 },
        { .luma = 5, .saturation = 32 },
        { .luma = 10, .saturation = 64 },
        { .luma = 20, .saturation = 128 },
    };
    esp_ipa_pipeline_handle_t handle = NULL;
    esp_ipa_metadata_t metadata = {0};
    esp_ipa_stats_t stats = {0};
    const struct {
        float luma;
        uint32_t saturation;
    } rows[] = {
        { 0, 0 },
        { 7, 32 },
        { 8, 64 },
        { 20, 128 },
        { 21, 1 },
    };

    TEST_ASSERT_NOT_NULL(base);
    TEST_ASSERT_NOT_NULL(base->acc);
    memcpy(&cfg, base, sizeof(cfg));
    memcpy(&acc, base->acc, sizeof(acc));
    acc.sat_luma_env = "sat_luma";
    acc.sat_luma_table = luma_table;
    acc.sat_luma_table_size = sizeof(luma_table) / sizeof(luma_table[0]);
    cfg.acc = &acc;

    TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &s_esp_ipa_sensor, &metadata));
    TEST_ASSERT_FALSE(esp_ipa_has_int32_var(handle->ipa_array[0], "ct"));

    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]) - 1; i++) {
        esp_ipa_set_float(handle->ipa_array[0], "sat_luma", rows[i].luma);
        metadata.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
        TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_ST, metadata.flags & IPA_METADATA_FLAGS_ST);
        TEST_ASSERT_EQUAL_UINT32(rows[i].saturation, metadata.saturation);
        TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_CCM);
    }

    /* Above the last luma row, and still no color temperature: keep the luma value. */
    esp_ipa_set_float(handle->ipa_array[0], "sat_luma", 21.0f);
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_ST);
    TEST_ASSERT_EQUAL_UINT32(128, metadata.saturation);

    esp_ipa_set_int32(handle->ipa_array[0], "ct", 1000);
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_ST, metadata.flags & IPA_METADATA_FLAGS_ST);
    TEST_ASSERT_EQUAL_UINT32(rows[4].saturation, metadata.saturation);

    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
}

TEST_CASE("ACC CCM gain LUT blend test", "[IPA][ACC]")
{
    esp_ipa_pipeline_handle_t handle = NULL;
    esp_ipa_metadata_t metadata = {0};
    esp_ipa_stats_t stats = {0};
    esp_ipa_sensor_t sensor = s_esp_ipa_sensor;
    const esp_ipa_config_t *ipa_config = esp_ipa_pipeline_get_config(IPA_TARGET_NAME);
    const float base = 1.2f;

    TEST_ASSERT_NOT_NULL(ipa_config->acc->ccm);
    TEST_ASSERT_TRUE(ipa_config->acc->ccm->gain_lut_enable);
    TEST_ASSERT_NOT_NULL(ipa_config->acc->ccm->gain_lut);
    TEST_ASSERT_EQUAL(3, ipa_config->acc->ccm->gain_lut_size);

    TEST_ESP_OK(esp_ipa_pipeline_create(ipa_config, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &sensor, &metadata));

    esp_ipa_set_float(handle->ipa_array[0], "dummy_gamma_luma", 20.0);
    esp_ipa_set_int32(handle->ipa_array[0], "ct", 2000);

    static const struct {
        float gain;
        float m0;
        float m01;
    } test_data[] = {
        { 1.0f,  1.2f,  1.2f },
        { 8.0f,  1.1f,  0.6f },
        { 16.0f, 1.0f,  0.0f },
        { 12.0f, 1.05f, 0.3f },
        { 4.0f,  1.157142857f, 0.942857143f },
    };

    for (int i = 0; i < ARRAY_SIZE(test_data); i++) {
        metadata.flags = 0;
        sensor.cur_gain = test_data[i].gain;
        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
        TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_CCM, metadata.flags & IPA_METADATA_FLAGS_CCM);
        TEST_ASSERT_FLOAT_WITHIN(0.001f, test_data[i].m0, metadata.ccm.matrix[0][0]);
        TEST_ASSERT_FLOAT_WITHIN(0.001f, test_data[i].m01, metadata.ccm.matrix[0][1]);
        TEST_ASSERT_FLOAT_WITHIN(0.001f, test_data[i].m0, metadata.ccm.matrix[1][1]);
        TEST_ASSERT_FLOAT_WITHIN(0.001f, test_data[i].m0, metadata.ccm.matrix[2][2]);
    }

    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));

    ipa_config = esp_ipa_pipeline_get_config(IPA_TARGET_NAME_2);
    TEST_ASSERT_FALSE(ipa_config->acc->ccm->gain_lut_enable);

    TEST_ESP_OK(esp_ipa_pipeline_create(ipa_config, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &sensor, &metadata));

    esp_ipa_set_float(handle->ipa_array[0], "dummy_gamma_luma", 20.0);
    esp_ipa_set_int32(handle->ipa_array[0], "ct", 2000);
    sensor.cur_gain = 16.0f;
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_CCM, metadata.flags & IPA_METADATA_FLAGS_CCM);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, base, metadata.ccm.matrix[0][0]);

    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
}

TEST_CASE("ACC CCM model 1 restores matrix after low luma", "[IPA][ACC]")
{
    esp_ipa_pipeline_handle_t handle = NULL;
    esp_ipa_metadata_t metadata = {0};
    esp_ipa_stats_t stats = {0};
    const esp_ipa_config_t *ipa_config = esp_ipa_pipeline_get_config(IPA_TARGET_NAME_2);
    const float interpolated = 1.45f;
    const float shifted = 1.46f;
    const float low = 1.0f;

    TEST_ASSERT_EQUAL(ESP_IPA_ACC_CCM_MODEL_1, ipa_config->acc->ccm->model);
    TEST_ASSERT_EQUAL_UINT32(500, ipa_config->acc->ccm->min_ct_step);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 15.5f, ipa_config->acc->ccm->luma_low_threshold);

    TEST_ESP_OK(esp_ipa_pipeline_create(ipa_config, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &s_esp_ipa_sensor, &metadata));

    /* 4500 K is halfway from 4000 K (1.4) to 5000 K (1.5). The step is 500 K. */
    esp_ipa_set_float(handle->ipa_array[0], "dummy_gamma_luma", 20.0f);
    esp_ipa_set_int32(handle->ipa_array[0], "ct", 4500);
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_CCM, metadata.flags & IPA_METADATA_FLAGS_CCM);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, interpolated, metadata.ccm.matrix[0][0]);

    esp_ipa_set_float(handle->ipa_array[0], "dummy_gamma_luma", 10.0f);
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_CCM, metadata.flags & IPA_METADATA_FLAGS_CCM);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, low, metadata.ccm.matrix[0][0]);

    esp_ipa_set_float(handle->ipa_array[0], "dummy_gamma_luma", 20.0f);
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_CCM, metadata.flags & IPA_METADATA_FLAGS_CCM);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, interpolated, metadata.ccm.matrix[0][0]);

    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_CCM);

    /* A smaller CT move while the low-luma matrix is applied still wins on exit. */
    esp_ipa_set_float(handle->ipa_array[0], "dummy_gamma_luma", 10.0f);
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
    TEST_ASSERT_FLOAT_WITHIN(0.001f, low, metadata.ccm.matrix[0][0]);

    esp_ipa_set_int32(handle->ipa_array[0], "ct", 4600);
    esp_ipa_set_float(handle->ipa_array[0], "dummy_gamma_luma", 20.0f);
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_CCM, metadata.flags & IPA_METADATA_FLAGS_CCM);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, shifted, metadata.ccm.matrix[0][0]);

    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_CCM);

    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
}

TEST_CASE("ACC LSC gain and CT lookup test", "[IPA][ACC]")
{
    esp_ipa_pipeline_handle_t handle = NULL;
    esp_ipa_metadata_t metadata = {0};
    esp_ipa_stats_t stats = {0};
    esp_ipa_sensor_t sensor = s_esp_ipa_sensor;
    const esp_ipa_config_t *ipa_config = esp_ipa_pipeline_get_config(IPA_TARGET_NAME_3);
    const esp_ipa_acc_lsc_t *lsc = &ipa_config->acc->lsc_table[0];

    TEST_ASSERT_NOT_NULL(lsc->gain_table);
    TEST_ASSERT_EQUAL(3, lsc->gain_table_size);
    TEST_ASSERT_NULL(lsc->lsc_gain_table);
    TEST_ASSERT_EQUAL(0, lsc->lsc_gain_table_size);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 24.0f, ipa_config->acc->lsc_disable_gain);

    static const struct {
        float gain;
        int ct;
        uint32_t gain_r;
        uint32_t gain_gr;
        uint32_t gain_gb;
        uint32_t gain_b;
        bool expect_lsc;
    } test_data[] = {
        { 1.0f,  3000, 256, 384, 512, 640, true },
        { 1.0f,  5000,  26,  77, 128, 205, true },
        { 8.0f,  3000, 512, 640, 768, 896, true },
        { 12.0f, 3000, 512, 640, 768, 896, true },
        { 4.0f,  3000, 256, 384, 512, 640, true },
        { 8.0f,  4500,  51, 102, 154, 230, true },
        { 16.0f, 3000, 384, 448, 512, 576, true },
        { 16.0f, 5000, 154, 179, 205, 243, true },
        { 24.0f, 3000,   0,   0,   0,   0, false },
    };

    for (int i = 0; i < ARRAY_SIZE(test_data); i++) {
        TEST_ESP_OK(esp_ipa_pipeline_create(ipa_config, &handle));
        if (test_data[i].expect_lsc) {
            sensor.cur_gain = test_data[i].gain;
            TEST_ESP_OK(esp_ipa_pipeline_init(handle, &sensor, &metadata));
        } else {
            sensor.cur_gain = 1.0f;
            TEST_ESP_OK(esp_ipa_pipeline_init(handle, &sensor, &metadata));
            sensor.cur_gain = test_data[i].gain;
        }
        esp_ipa_set_int32(handle->ipa_array[0], "ct", test_data[i].ct);
        metadata.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));

        if (test_data[i].expect_lsc) {
            TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_LSC, metadata.flags & IPA_METADATA_FLAGS_LSC);
            TEST_ASSERT_TRUE(metadata.lsc.enable);
            TEST_ASSERT_EQUAL_HEX32(test_data[i].gain_r,  metadata.lsc.gain_r[0].val);
            TEST_ASSERT_EQUAL_HEX32(test_data[i].gain_gr, metadata.lsc.gain_gr[0].val);
            TEST_ASSERT_EQUAL_HEX32(test_data[i].gain_gb, metadata.lsc.gain_gb[0].val);
            TEST_ASSERT_EQUAL_HEX32(test_data[i].gain_b,  metadata.lsc.gain_b[0].val);
        } else {
            TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_LSC, metadata.flags & IPA_METADATA_FLAGS_LSC);
            TEST_ASSERT_FALSE(metadata.lsc.enable);
        }

        TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
    }
}

TEST_CASE("Auto denoising test", "[IPA]")
{
    esp_ipa_pipeline_handle_t handle = NULL;
    esp_ipa_metadata_t metadata = {0};
    esp_ipa_stats_t stats;
    esp_ipa_sensor_t sensor = s_esp_ipa_sensor;
    const esp_ipa_config_t *ipa_config = esp_ipa_pipeline_get_config(IPA_TARGET_NAME);

    TEST_ESP_OK(esp_ipa_pipeline_create(ipa_config, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &s_esp_ipa_sensor, &metadata));

    metadata.flags = 0;
    sensor.cur_gain = 0.1;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_CN);
    TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_SH);

    static const struct {
        float gain;
        uint8_t level;
        float m0;
        float gradient_ratio;
    } test_data[] = {
        {
            .gain = 1.51,
            .level = 2,
            .m0 = 2,
            .gradient_ratio = 2.0
        },
        {
            .gain = 1.99,
            .level = 0,
            .m0 = 0,
            .gradient_ratio = 0.0
        },
        {
            .gain = 0.01,
            .level = 1,
            .m0 = 1,
            .gradient_ratio = 1.0
        },
        {
            .gain = 0.9,
            .level = 0,
            .m0 = 0,
            .gradient_ratio = 0.0
        },
        {
            .gain = 2.1,
            .level = 2,
            .m0 = 2,
            .gradient_ratio = 2.0
        },
        {
            .gain = 2.49,
            .level = 0,
            .m0 = 0,
            .gradient_ratio = 0.0
        },
        {
            .gain = 1.51,
            .level = 0,
            .m0 = 0,
            .gradient_ratio = 0.0
        },
        {
            .gain = 0.9999,
            .level = 1,
            .m0 = 1,
            .gradient_ratio = 1.0
        },
        {
            .gain = 2.4,
            .level = 2,
            .m0 = 2,
            .gradient_ratio = 2.0
        },
        {
            .gain = 2.6,
            .level = 3,
            .m0 = 3,
            .gradient_ratio = 3.0
        },
        {
            .gain = 2.4999,
            .level = 2,
            .m0 = 2,
            .gradient_ratio = 2.0
        },
        {
            .gain = 4.0001,
            .level = 4,
            .m0 = 4,
            .gradient_ratio = 4.0
        },
        {
            .gain = 3.41,
            .level = 3,
            .m0 = 3,
            .gradient_ratio = 3.0
        },
        {
            .gain = 4.51,
            .level = 5,
            .m0 = 5,
            .gradient_ratio = 5.0
        },
        {
            .gain = 4.49,
            .level = 4,
            .m0 = 4,
            .gradient_ratio = 4.0
        },
        {
            .gain = 5.0000,
            .level = 5,
            .m0 = 5,
            .gradient_ratio = 5.0
        },
        {
            .gain = 4.49,
            .level = 4,
            .m0 = 4,
            .gradient_ratio = 4.0
        },
        {
            .gain = 5.0001,
            .level = 5,
            .m0 = 5,
            .gradient_ratio = 5.0
        },
        {
            .gain = 4.49,
            .level = 4,
            .m0 = 4,
            .gradient_ratio = 4.0
        },
        {
            .gain = 5.9999,
            .level = 5,
            .m0 = 5,
            .gradient_ratio = 5.0
        },
        {
            .gain = 4.49,
            .level = 4,
            .m0 = 4,
            .gradient_ratio = 4.0
        },
        {
            .gain = 6.0000,
            .level = 5,
            .m0 = 5,
            .gradient_ratio = 5.0
        },
        {
            .gain = 4.49,
            .level = 4,
            .m0 = 4,
            .gradient_ratio = 4.0
        },
        {
            .gain = 10.0001,
            .level = 5,
            .m0 = 5,
            .gradient_ratio = 5.0
        },
    };

    for (int i = 0; i < ARRAY_SIZE(test_data); i++) {
        metadata.flags = 0;
        stats.flags = 0;
        sensor.cur_gain = test_data[i].gain;
        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
        if (test_data[i].level) {
            TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_DM, metadata.flags & IPA_METADATA_FLAGS_DM);
            TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_BF, metadata.flags & IPA_METADATA_FLAGS_BF);
            TEST_ASSERT_EQUAL_HEX32(test_data[i].gradient_ratio, metadata.demosaic.gradient_ratio);
            TEST_ASSERT_EQUAL_HEX32(test_data[i].level, metadata.bf.level);
            TEST_ASSERT_EQUAL_HEX32(test_data[i].m0, metadata.bf.matrix[0][0]);
        } else {
            TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_DM);
            TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_BF);
        }
    }

    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
}

TEST_CASE("DPC model 0 nearest and debounce test", "[IPA][DPC]")
{
    const esp_ipa_config_t *base = esp_ipa_pipeline_get_config(IPA_TARGET_NAME);
    static esp_ipa_config_t cfg;
    static esp_ipa_dpc_config_t dpc_cfg;
    static const esp_ipa_dpc_unit_t table[] = {
        {
            .gain = 1000,
            .dpc = {
                .method = ESP_IPA_DPC_DYNAMIC_METHOD_1,
                .method_1 = {
                    .high_threshold = 4,
                    .low_threshold = 4,
                },
            },
        },
        {
            .gain = 2000,
            .dpc = {
                .method = ESP_IPA_DPC_DYNAMIC_METHOD_1,
                .method_1 = {
                    .high_threshold = 8,
                    .low_threshold = 8,
                },
            },
        },
        {
            .gain = 8000,
            .dpc = {
                .method = ESP_IPA_DPC_DYNAMIC_METHOD_2,
                .method_2 = {
                    .first_stage_upper_ratio = 1.0f,
                    .first_stage_lower_ratio = 0.5f,
                    .bright_deviation_factor = 0.5f,
                    .dark_deviation_factor = 0.5f,
                },
            },
        },
    };
    esp_ipa_pipeline_handle_t handle = NULL;
    esp_ipa_metadata_t metadata = {0};
    esp_ipa_stats_t stats = {0};
    esp_ipa_sensor_t sensor = s_esp_ipa_sensor;

    TEST_ASSERT_NOT_NULL(base);
    TEST_ASSERT_NOT_NULL(base->dpc);

    memcpy(&cfg, base, sizeof(cfg));
    dpc_cfg.model = ESP_IPA_DPC_MODEL_0;
    dpc_cfg.debounce_gain = 0;
    dpc_cfg.table = table;
    dpc_cfg.table_size = ARRAY_SIZE(table);
    cfg.dpc = &dpc_cfg;

    TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_DPC, metadata.flags & IPA_METADATA_FLAGS_DPC);
    TEST_ASSERT_EQUAL_INT(ESP_IPA_DPC_DYNAMIC_METHOD_1, metadata.dpc.method);
    TEST_ASSERT_EQUAL_UINT8(4, metadata.dpc.method_1.high_threshold);
    TEST_ASSERT_EQUAL_UINT8(4, metadata.dpc.method_1.low_threshold);

    static const struct {
        float gain;
        bool updated;
        esp_ipa_dpc_dynamic_method_t method;
        uint8_t high_threshold;
        uint8_t low_threshold;
    } nearest_cases[] = {
        { .gain = 1.51f, .updated = true,  .method = ESP_IPA_DPC_DYNAMIC_METHOD_1, .high_threshold = 8, .low_threshold = 8 },
        { .gain = 1.40f, .updated = true,  .method = ESP_IPA_DPC_DYNAMIC_METHOD_1, .high_threshold = 4, .low_threshold = 4 },
        { .gain = 1.40f, .updated = false, .method = ESP_IPA_DPC_DYNAMIC_METHOD_1, .high_threshold = 4, .low_threshold = 4 },
        { .gain = 0.50f, .updated = false, .method = ESP_IPA_DPC_DYNAMIC_METHOD_1, .high_threshold = 4, .low_threshold = 4 },
        { .gain = 5.00f, .updated = true,  .method = ESP_IPA_DPC_DYNAMIC_METHOD_1, .high_threshold = 8, .low_threshold = 8 },
        { .gain = 7.00f, .updated = true,  .method = ESP_IPA_DPC_DYNAMIC_METHOD_2, .high_threshold = 0, .low_threshold = 0 },
        { .gain = 7.00f, .updated = false, .method = ESP_IPA_DPC_DYNAMIC_METHOD_2, .high_threshold = 0, .low_threshold = 0 },
    };

    for (int i = 0; i < ARRAY_SIZE(nearest_cases); i++) {
        metadata.flags = 0;
        sensor.cur_gain = nearest_cases[i].gain;
        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
        if (nearest_cases[i].updated) {
            TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_DPC, metadata.flags & IPA_METADATA_FLAGS_DPC);
            TEST_ASSERT_EQUAL_INT(nearest_cases[i].method, metadata.dpc.method);
            if (nearest_cases[i].method == ESP_IPA_DPC_DYNAMIC_METHOD_1) {
                TEST_ASSERT_EQUAL_UINT8(nearest_cases[i].high_threshold, metadata.dpc.method_1.high_threshold);
                TEST_ASSERT_EQUAL_UINT8(nearest_cases[i].low_threshold, metadata.dpc.method_1.low_threshold);
            } else {
                TEST_ASSERT_FLOAT_WITHIN(0.001f, 1.0f, metadata.dpc.method_2.first_stage_upper_ratio);
                TEST_ASSERT_FLOAT_WITHIN(0.001f, 0.5f, metadata.dpc.method_2.first_stage_lower_ratio);
            }
        } else {
            TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_DPC);
        }
    }

    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));

    /* Debounce keeps the previous node until the candidate is closer by more than debounce_gain. */
    dpc_cfg.debounce_gain = 200;
    TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &sensor, &metadata));

    metadata.flags = 0;
    sensor.cur_gain = 1.60f;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_DPC);

    metadata.flags = 0;
    sensor.cur_gain = 1.80f;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_DPC, metadata.flags & IPA_METADATA_FLAGS_DPC);
    TEST_ASSERT_EQUAL_UINT8(8, metadata.dpc.method_1.high_threshold);
    TEST_ASSERT_EQUAL_UINT8(8, metadata.dpc.method_1.low_threshold);

    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
}

TEST_CASE("DPC model 1 linear interpolation test", "[IPA][DPC]")
{
    const esp_ipa_config_t *base = esp_ipa_pipeline_get_config(IPA_TARGET_NAME);
    static esp_ipa_config_t cfg;
    static esp_ipa_dpc_config_t dpc_cfg;
    static const esp_ipa_dpc_unit_t table[] = {
        {
            .gain = 1000,
            .dpc = {
                .method = ESP_IPA_DPC_DYNAMIC_METHOD_1,
                .method_1 = {
                    .high_threshold = 4,
                    .low_threshold = 4,
                },
            },
        },
        {
            .gain = 3000,
            .dpc = {
                .method = ESP_IPA_DPC_DYNAMIC_METHOD_1,
                .method_1 = {
                    .high_threshold = 12,
                    .low_threshold = 8,
                },
            },
        },
        {
            .gain = 5000,
            .dpc = {
                .method = ESP_IPA_DPC_DYNAMIC_METHOD_2,
                .method_2 = {
                    .first_stage_upper_ratio = 1.0f,
                    .first_stage_lower_ratio = 0.0f,
                    .bright_deviation_factor = 0.0f,
                    .dark_deviation_factor = 0.0f,
                },
            },
        },
        {
            .gain = 7000,
            .dpc = {
                .method = ESP_IPA_DPC_DYNAMIC_METHOD_2,
                .method_2 = {
                    .first_stage_upper_ratio = 1.0f,
                    .first_stage_lower_ratio = 0.8f,
                    .bright_deviation_factor = 1.0f,
                    .dark_deviation_factor = 1.0f,
                },
            },
        },
    };
    esp_ipa_pipeline_handle_t handle = NULL;
    esp_ipa_metadata_t metadata = {0};
    esp_ipa_stats_t stats = {0};
    esp_ipa_sensor_t sensor = s_esp_ipa_sensor;

    TEST_ASSERT_NOT_NULL(base);
    TEST_ASSERT_NOT_NULL(base->dpc);

    memcpy(&cfg, base, sizeof(cfg));
    dpc_cfg.model = ESP_IPA_DPC_MODEL_1;
    dpc_cfg.debounce_gain = 0;
    dpc_cfg.table = table;
    dpc_cfg.table_size = ARRAY_SIZE(table);
    cfg.dpc = &dpc_cfg;

    TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_DPC, metadata.flags & IPA_METADATA_FLAGS_DPC);
    TEST_ASSERT_EQUAL_UINT8(4, metadata.dpc.method_1.high_threshold);

    /* Midpoint between gain 1.0 and 3.0: thresholds lerp to 8 / 6. */
    metadata.flags = 0;
    sensor.cur_gain = 2.0f;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_DPC, metadata.flags & IPA_METADATA_FLAGS_DPC);
    TEST_ASSERT_EQUAL_INT(ESP_IPA_DPC_DYNAMIC_METHOD_1, metadata.dpc.method);
    TEST_ASSERT_EQUAL_UINT8(8, metadata.dpc.method_1.high_threshold);
    TEST_ASSERT_EQUAL_UINT8(6, metadata.dpc.method_1.low_threshold);

    /* Same interpolated result should not re-flag. */
    metadata.flags = 0;
    sensor.cur_gain = 2.0f;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_DPC);

    /* Clamp below first / above last node. */
    metadata.flags = 0;
    sensor.cur_gain = 0.5f;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_DPC, metadata.flags & IPA_METADATA_FLAGS_DPC);
    TEST_ASSERT_EQUAL_UINT8(4, metadata.dpc.method_1.high_threshold);
    TEST_ASSERT_EQUAL_UINT8(4, metadata.dpc.method_1.low_threshold);

    metadata.flags = 0;
    sensor.cur_gain = 9.0f;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_DPC, metadata.flags & IPA_METADATA_FLAGS_DPC);
    TEST_ASSERT_EQUAL_INT(ESP_IPA_DPC_DYNAMIC_METHOD_2, metadata.dpc.method);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 0.8f, metadata.dpc.method_2.first_stage_lower_ratio);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 1.0f, metadata.dpc.method_2.bright_deviation_factor);

    /* Different methods on adjacent nodes fall back to nearest. */
    metadata.flags = 0;
    sensor.cur_gain = 3.5f;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_DPC, metadata.flags & IPA_METADATA_FLAGS_DPC);
    TEST_ASSERT_EQUAL_INT(ESP_IPA_DPC_DYNAMIC_METHOD_1, metadata.dpc.method);
    TEST_ASSERT_EQUAL_UINT8(12, metadata.dpc.method_1.high_threshold);
    TEST_ASSERT_EQUAL_UINT8(8, metadata.dpc.method_1.low_threshold);

    /* Midpoint between two method-2 nodes. */
    metadata.flags = 0;
    sensor.cur_gain = 6.0f;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_DPC, metadata.flags & IPA_METADATA_FLAGS_DPC);
    TEST_ASSERT_EQUAL_INT(ESP_IPA_DPC_DYNAMIC_METHOD_2, metadata.dpc.method);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 0.4f, metadata.dpc.method_2.first_stage_lower_ratio);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 0.5f, metadata.dpc.method_2.bright_deviation_factor);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 0.5f, metadata.dpc.method_2.dark_deviation_factor);

    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
}

TEST_CASE("DPC state rejects a replaced tuning table", "[IPA][DPC][STATE]")
{
    const esp_ipa_config_t *base = esp_ipa_pipeline_get_config(IPA_TARGET_NAME);
    static esp_ipa_config_t cfg;
    static esp_ipa_dpc_config_t dpc_cfg;
    static const esp_ipa_dpc_unit_t table[] = {
        {
            .gain = 1000,
            .dpc = {
                .method = ESP_IPA_DPC_DYNAMIC_METHOD_1,
                .method_1 = {
                    .high_threshold = 4,
                    .low_threshold = 4,
                },
            },
        },
        {
            .gain = 4000,
            .dpc = {
                .method = ESP_IPA_DPC_DYNAMIC_METHOD_1,
                .method_1 = {
                    .high_threshold = 8,
                    .low_threshold = 8,
                },
            },
        },
    };
    static const esp_ipa_dpc_unit_t short_table[] = {
        {
            .gain = 1000,
            .dpc = {
                .method = ESP_IPA_DPC_DYNAMIC_METHOD_1,
                .method_1 = {
                    .high_threshold = 1,
                    .low_threshold = 1,
                },
            },
        },
    };
    static const esp_ipa_dpc_unit_t same_len[] = {
        {
            .gain = 1000,
            .dpc = {
                .method = ESP_IPA_DPC_DYNAMIC_METHOD_1,
                .method_1 = {
                    .high_threshold = 4,
                    .low_threshold = 4,
                },
            },
        },
        {
            .gain = 4000,
            .dpc = {
                .method = ESP_IPA_DPC_DYNAMIC_METHOD_1,
                .method_1 = {
                    .high_threshold = 9,
                    .low_threshold = 8,
                },
            },
        },
    };
    static const esp_ipa_dpc_unit_t same_bytes[] = {
        {
            .gain = 1000,
            .dpc = {
                .method = ESP_IPA_DPC_DYNAMIC_METHOD_1,
                .method_1 = {
                    .high_threshold = 4,
                    .low_threshold = 4,
                },
            },
        },
        {
            .gain = 4000,
            .dpc = {
                .method = ESP_IPA_DPC_DYNAMIC_METHOD_1,
                .method_1 = {
                    .high_threshold = 8,
                    .low_threshold = 8,
                },
            },
        },
    };
    esp_ipa_pipeline_handle_t handle = NULL;
    esp_ipa_metadata_t metadata = {0};
    esp_ipa_metadata_t restored = {0};
    esp_ipa_stats_t stats = {0};
    esp_ipa_sensor_t sensor = s_esp_ipa_sensor;
    esp_ipa_state_t *state;

    TEST_ASSERT_NOT_NULL(base);
    TEST_ASSERT_NOT_NULL(base->dpc);

    state = calloc(1, sizeof(*state));
    TEST_ASSERT_NOT_NULL(state);

    dpc_cfg.model = ESP_IPA_DPC_MODEL_0;
    dpc_cfg.debounce_gain = 200;
    dpc_cfg.table = table;
    dpc_cfg.table_size = ARRAY_SIZE(table);
    dpc_cfg.enable_log = false;
    memcpy(&cfg, base, sizeof(cfg));
    cfg.dpc = &dpc_cfg;

    TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &sensor, &metadata));

    metadata.flags = 0;
    sensor.cur_gain = 4.0f;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    TEST_ASSERT_EQUAL_UINT8(8, metadata.dpc.method_1.high_threshold);

    TEST_ESP_OK(esp_ipa_pipeline_get_state(handle, &s_esp_ipa_sensor, state));
    TEST_ASSERT_EQUAL_INT(1, state->dpc.index);

    /* Saved index 1 is past a one-node table, and debounce would read table[1]. */
    dpc_cfg.table = short_table;
    dpc_cfg.table_size = ARRAY_SIZE(short_table);
    memset(&metadata, 0, sizeof(metadata));
    TEST_ESP_OK(esp_ipa_pipeline_set_config(handle, &cfg, &s_esp_ipa_sensor, &metadata));

    restored.dpc.method_1.high_threshold = 1;
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE,
                      esp_ipa_pipeline_set_state(handle, state, &s_esp_ipa_sensor, &restored));
    TEST_ASSERT_EQUAL_UINT8(1, restored.dpc.method_1.high_threshold);

    metadata.flags = 0;
    sensor.cur_gain = 4.0f;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));

    /* Same length, different node. Index 1 is in range and still incompatible. */
    dpc_cfg.table = same_len;
    dpc_cfg.table_size = ARRAY_SIZE(same_len);
    dpc_cfg.debounce_gain = 200;
    memset(&metadata, 0, sizeof(metadata));
    TEST_ESP_OK(esp_ipa_pipeline_set_config(handle, &cfg, &s_esp_ipa_sensor, &metadata));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE,
                      esp_ipa_pipeline_set_state(handle, state, &s_esp_ipa_sensor, &restored));

    /* Debounce change only. Table bytes stay the same. */
    dpc_cfg.table = table;
    dpc_cfg.table_size = ARRAY_SIZE(table);
    dpc_cfg.debounce_gain = 500;
    memset(&metadata, 0, sizeof(metadata));
    TEST_ESP_OK(esp_ipa_pipeline_set_config(handle, &cfg, &s_esp_ipa_sensor, &metadata));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE,
                      esp_ipa_pipeline_set_state(handle, state, &s_esp_ipa_sensor, &restored));

    /* enable_log is not part of the tune. */
    dpc_cfg.debounce_gain = 200;
    dpc_cfg.enable_log = true;
    memset(&metadata, 0, sizeof(metadata));
    TEST_ESP_OK(esp_ipa_pipeline_set_config(handle, &cfg, &s_esp_ipa_sensor, &metadata));
    memset(&restored, 0, sizeof(restored));
    TEST_ESP_OK(esp_ipa_pipeline_set_state(handle, state, &s_esp_ipa_sensor, &restored));
    TEST_ASSERT_EQUAL_UINT8(8, restored.dpc.method_1.high_threshold);
    TEST_ASSERT_TRUE(restored.flags & IPA_METADATA_FLAGS_DPC);

    /* Same gain and DPC bytes, different table object. */
    dpc_cfg.enable_log = false;
    dpc_cfg.table = same_bytes;
    dpc_cfg.table_size = ARRAY_SIZE(same_bytes);
    memset(&metadata, 0, sizeof(metadata));
    TEST_ESP_OK(esp_ipa_pipeline_set_config(handle, &cfg, &s_esp_ipa_sensor, &metadata));
    memset(&restored, 0, sizeof(restored));
    TEST_ESP_OK(esp_ipa_pipeline_set_state(handle, state, &s_esp_ipa_sensor, &restored));
    TEST_ASSERT_EQUAL_UINT8(8, restored.dpc.method_1.high_threshold);

    free(state);
    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
}

TEST_CASE("Auto enhancement test", "[IPA]")
{
    esp_ipa_pipeline_handle_t handle = NULL;
    esp_ipa_metadata_t metadata = {0};
    esp_ipa_stats_t stats;
    esp_ipa_sensor_t sensor = s_esp_ipa_sensor;
    const esp_ipa_config_t *ipa_config = esp_ipa_pipeline_get_config(IPA_TARGET_NAME);

    TEST_ESP_OK(esp_ipa_pipeline_create(ipa_config, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &s_esp_ipa_sensor, &metadata));

    metadata.flags = 0;
    sensor.cur_gain = 0.1;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_CN);
    TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_SH);

    static const struct {
        float gain;
        uint8_t h_thresh;
        uint8_t m0;
        uint32_t contrast;
    } test_data[] = {
        {
            .gain = 1.51,
            .h_thresh = 2,
            .m0 = 2,
            .contrast = 2
        },
        {
            .gain = 1.99,
            .h_thresh = 0,
            .m0 = 0,
            .contrast = 0
        },
        {
            .gain = 0.01,
            .h_thresh = 1,
            .m0 = 1,
            .contrast = 1
        },
        {
            .gain = 0.9,
            .h_thresh = 0,
            .m0 = 0,
            .contrast = 0
        },
        {
            .gain = 2.1,
            .h_thresh = 2,
            .m0 = 2,
            .contrast = 2
        },
        {
            .gain = 2.49,
            .h_thresh = 0,
            .m0 = 0,
            .contrast = 0
        },
        {
            .gain = 1.51,
            .h_thresh = 0,
            .m0 = 0,
            .contrast = 0
        },
        {
            .gain = 0.9999,
            .h_thresh = 1,
            .m0 = 1,
            .contrast = 1
        },
        {
            .gain = 2.4,
            .h_thresh = 2,
            .m0 = 2,
            .contrast = 2
        },
        {
            .gain = 2.6,
            .h_thresh = 3,
            .m0 = 3,
            .contrast = 3
        },
        {
            .gain = 2.4999,
            .h_thresh = 2,
            .m0 = 2,
            .contrast = 2
        },
        {
            .gain = 4.0001,
            .h_thresh = 4,
            .m0 = 4,
            .contrast = 4
        },
        {
            .gain = 3.41,
            .h_thresh = 3,
            .m0 = 3,
            .contrast = 3
        },
        {
            .gain = 4.51,
            .h_thresh = 5,
            .m0 = 5,
            .contrast = 5
        },
        {
            .gain = 4.49,
            .h_thresh = 4,
            .m0 = 4,
            .contrast = 4
        },
        {
            .gain = 5.0000,
            .h_thresh = 5,
            .m0 = 5,
            .contrast = 5
        },
        {
            .gain = 4.49,
            .h_thresh = 4,
            .m0 = 4,
            .contrast = 4
        },
        {
            .gain = 5.0001,
            .h_thresh = 5,
            .m0 = 5,
            .contrast = 5
        },
        {
            .gain = 4.49,
            .h_thresh = 4,
            .m0 = 4,
            .contrast = 4
        },
        {
            .gain = 5.9999,
            .h_thresh = 5,
            .m0 = 5,
            .contrast = 5
        },
        {
            .gain = 4.49,
            .h_thresh = 4,
            .m0 = 4,
            .contrast = 4
        },
        {
            .gain = 6.0000,
            .h_thresh = 5,
            .m0 = 5,
            .contrast = 5
        },
        {
            .gain = 4.49,
            .h_thresh = 4,
            .m0 = 4,
            .contrast = 4
        },
        {
            .gain = 10.0001,
            .h_thresh = 5,
            .m0 = 5,
            .contrast = 5
        },
    };

    for (int i = 0; i < ARRAY_SIZE(test_data); i++) {
        metadata.flags = 0;
        stats.flags = 0;
        sensor.cur_gain = test_data[i].gain;
        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
        if (test_data[i].h_thresh) {
            TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_CN, metadata.flags & IPA_METADATA_FLAGS_CN);
            TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_SH, metadata.flags & IPA_METADATA_FLAGS_SH);
            TEST_ASSERT_EQUAL_HEX32(test_data[i].contrast, metadata.contrast);
            TEST_ASSERT_EQUAL_HEX32(test_data[i].h_thresh, metadata.sharpen.h_thresh);
            TEST_ASSERT_EQUAL_HEX32(test_data[i].m0, metadata.sharpen.matrix[0][0]);
        } else {
            TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_CN);
            TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_SH);
        }
    }

    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));

    TEST_ESP_OK(esp_ipa_pipeline_create(ipa_config, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &s_esp_ipa_sensor, &metadata));

    static const struct {
        float luma;
        uint8_t gamma_y0;
        uint8_t gamma_y1;
        uint8_t gamma_y13;
        uint8_t gamma_y15;
    } test_gamma_data[] = {
        {
            1.2,
            0,
            0,
            0,
            0
        },
        {
            10.1,
            0,
            0,
            0,
            0
        },
        {
            15.1,
            8,
            24,
            216,
            255
        },
        {
            15.3,
            0,
            0,
            0,
            0
        },
        {
            20.1,
            16,
            32,
            224,
            255
        },
        {
            20.3,
            0,
            0,
            0,
            0
        },
        {
            25.1,
            24,
            40,
            232,
            255
        },
        {
            30.1,
            32,
            48,
            240,
            255
        },
        {
            30.3,
            0,
            0,
            0,
            0
        },
        {
            40.1,
            0,
            0,
            0,
            0
        },
    };

    for (int i = 0; i < ARRAY_SIZE(test_gamma_data); i++) {
        esp_ipa_set_float(handle->ipa_array[0], "dummy_gamma_luma", test_gamma_data[i].luma);
        metadata.flags = 0;
        stats.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));

        ESP_LOGV(TAG, "%d: %f %d:%d:%d:%d\n", i, test_gamma_data[i].luma, test_gamma_data[i].gamma_y0, test_gamma_data[i].gamma_y1,
                 test_gamma_data[i].gamma_y13, test_gamma_data[i].gamma_y15);

        if (test_gamma_data[i].gamma_y15) {
            TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_GAMMA, metadata.flags & IPA_METADATA_FLAGS_GAMMA);
            TEST_ASSERT_EQUAL_UINT8(test_gamma_data[i].gamma_y0, metadata.gamma.red.y[0]);
            TEST_ASSERT_EQUAL_UINT8(test_gamma_data[i].gamma_y1, metadata.gamma.red.y[1]);
            TEST_ASSERT_EQUAL_UINT8(test_gamma_data[i].gamma_y13, metadata.gamma.red.y[13]);
            TEST_ASSERT_EQUAL_UINT8(test_gamma_data[i].gamma_y15, metadata.gamma.red.y[15]);
        } else {
            TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_GAMMA);
        }
    }

    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
}

TEST_CASE("AEN gamma model 1 mismatched X uses the left curve", "[IPA][AEN]")
{
    esp_ipa_pipeline_handle_t handle = NULL;
    esp_ipa_metadata_t metadata = {0};
    esp_ipa_stats_t stats = {0};
    esp_ipa_config_t cfg;
    esp_ipa_aen_config_t aen;
    esp_ipa_aen_gamma_config_t gamma;
    esp_ipa_aen_gamma_unit_t table[3];
    const esp_ipa_config_t *base = esp_ipa_pipeline_get_config(IPA_TARGET_NAME);

    TEST_ASSERT_EQUAL(ESP_IPA_AEN_GAMMA_MODEL_1, base->aen->gamma->model);
    TEST_ASSERT_EQUAL_UINT32(3, base->aen->gamma->gamma_table_size);

    memcpy(&cfg, base, sizeof(cfg));
    aen = *base->aen;
    gamma = *base->aen->gamma;
    memcpy(table, base->aen->gamma->gamma_table, sizeof(table));
    /* 30.1 red X[1] leaves the 16, 32, ... grid. 10.1 and 20.1 still match. */
    table[2].gamma.red.x[1] = 48;
    gamma.gamma_table = table;
    aen.gamma = &gamma;
    cfg.aen = &aen;

    TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &s_esp_ipa_sensor, &metadata));

    /* Halfway from 10.1 to 20.1 still interpolates: y[0] is 0 and 16. */
    esp_ipa_set_float(handle->ipa_array[0], "dummy_gamma_luma", 15.1f);
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_GAMMA, metadata.flags & IPA_METADATA_FLAGS_GAMMA);
    TEST_ASSERT_EQUAL_UINT8(8, metadata.gamma.red.y[0]);

    /* 25.1 is between 20.1 and 30.1. Those X nodes differ, so this is curve 20.1. */
    esp_ipa_set_float(handle->ipa_array[0], "dummy_gamma_luma", 25.1f);
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_GAMMA, metadata.flags & IPA_METADATA_FLAGS_GAMMA);
    TEST_ASSERT_EQUAL_UINT8(table[1].gamma.red.y[0], metadata.gamma.red.y[0]);
    TEST_ASSERT_EQUAL_UINT8(table[1].gamma.red.y[1], metadata.gamma.red.y[1]);
    TEST_ASSERT_EQUAL_UINT8(table[1].gamma.red.x[1], metadata.gamma.red.x[1]);
    TEST_ASSERT_EQUAL_UINT8(16, metadata.gamma.red.y[0]);

    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));

    /* The first pair now differs. 15.1 stays on the 10.1 curve instead of y[0] = 8. */
    table[1].gamma.red.x[0] = 1;
    TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &s_esp_ipa_sensor, &metadata));

    esp_ipa_set_float(handle->ipa_array[0], "dummy_gamma_luma", 15.1f);
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_GAMMA);

    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
}

TEST_CASE("Gamma 3-channel test", "[IPA]")
{
    /* Use test_apps_dummy_2 config; runtime selects the last gamma table entry (luma=30.1, shared x/y for R/G/B) */
    esp_ipa_pipeline_handle_t handle = NULL;
    esp_ipa_metadata_t metadata = {0};
    esp_ipa_stats_t stats;
    const esp_ipa_config_t *ipa_config = esp_ipa_pipeline_get_config(IPA_TARGET_NAME_2);

    TEST_ESP_OK(esp_ipa_pipeline_create(ipa_config, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &s_esp_ipa_sensor, &metadata));

    esp_ipa_set_float(handle->ipa_array[0], "dummy_gamma_luma", 26.0f);
    metadata.flags = 0;
    stats.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));

    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_GAMMA, metadata.flags & IPA_METADATA_FLAGS_GAMMA);

    /* Verify Red channel: values from luma=30.1 table entry (shared x/y) */
    TEST_ASSERT_EQUAL_UINT8(0, metadata.gamma.red.x[0]);
    TEST_ASSERT_EQUAL_UINT8(3, metadata.gamma.red.x[1]);
    TEST_ASSERT_EQUAL_UINT8(0, metadata.gamma.red.y[0]);
    TEST_ASSERT_EQUAL_UINT8(20, metadata.gamma.red.y[1]);
    TEST_ASSERT_EQUAL_UINT8(240, metadata.gamma.red.y[13]);
    TEST_ASSERT_EQUAL_UINT8(255, metadata.gamma.red.y[15]);

    /* Verify Green channel: different x/y values from red */
    TEST_ASSERT_EQUAL_UINT8(0, metadata.gamma.green.x[0]);
    TEST_ASSERT_EQUAL_UINT8(4, metadata.gamma.green.x[1]);
    TEST_ASSERT_EQUAL_UINT8(10, metadata.gamma.green.y[0]);
    TEST_ASSERT_EQUAL_UINT8(30, metadata.gamma.green.y[1]);
    TEST_ASSERT_EQUAL_UINT8(244, metadata.gamma.green.y[13]);
    TEST_ASSERT_EQUAL_UINT8(255, metadata.gamma.green.y[15]);

    /* Verify Blue channel: different x/y values from red/green */
    TEST_ASSERT_EQUAL_UINT8(0, metadata.gamma.blue.x[0]);
    TEST_ASSERT_EQUAL_UINT8(5, metadata.gamma.blue.x[1]);
    TEST_ASSERT_EQUAL_UINT8(5, metadata.gamma.blue.y[0]);
    TEST_ASSERT_EQUAL_UINT8(25, metadata.gamma.blue.y[1]);
    TEST_ASSERT_EQUAL_UINT8(242, metadata.gamma.blue.y[13]);
    TEST_ASSERT_EQUAL_UINT8(255, metadata.gamma.blue.y[15]);

    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
}

/*
 * AEN backlight GAMMA: detect from hist low/high ratios + env luma, debounce with
 * detect_count_threshold, then select dedicated backlight gamma table by degree (low+high).
 * Config: test_apps_dummy.json aen.gamma.backlight (detect_count_threshold=2, model=0).
 */
TEST_CASE("AEN gamma backlight enhancement", "[IPA][AEN]")
{
    esp_ipa_pipeline_handle_t handle = NULL;
    esp_ipa_metadata_t metadata = {0};
    esp_ipa_stats_t stats = {0};
    const esp_ipa_config_t *ipa_config = esp_ipa_pipeline_get_config(IPA_TARGET_NAME);
    const esp_ipa_aen_gamma_backlight_config_t *bl;

    TEST_ASSERT_NOT_NULL(ipa_config);
    TEST_ASSERT_NOT_NULL(ipa_config->aen);
    TEST_ASSERT_NOT_NULL(ipa_config->aen->gamma);
    TEST_ASSERT_NOT_NULL(ipa_config->aen->gamma->backlight);
    bl = ipa_config->aen->gamma->backlight;
    TEST_ASSERT_EQUAL_UINT16(2, bl->detect_count_threshold);
    TEST_ASSERT_EQUAL_UINT16(2, bl->detect_count_margin); /* omitted in JSON → equals detect_count_threshold */
    TEST_ASSERT_EQUAL(ESP_IPA_AEN_GAMMA_MODEL_0, bl->model);
    TEST_ASSERT_EQUAL_UINT32(2, bl->gamma_table_size);
    TEST_ASSERT_NOT_NULL(bl->gamma_table);

    TEST_ESP_OK(esp_ipa_pipeline_create(ipa_config, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &s_esp_ipa_sensor, &metadata));

    /* Backlight hist: low≈0.32 (>0.2), high≈0.21 (>0.15), degree≈0.53 → table[0] */
    memset(&stats, 0, sizeof(stats));
    stats.flags = IPA_STATS_FLAGS_HIST;
    for (int i = 0; i <= 4; i++) {
        stats.hist_stats[i].value = 60;
    }
    for (int i = 5; i <= 13; i++) {
        stats.hist_stats[i].value = 50;
    }
    for (int i = 14; i <= 15; i++) {
        stats.hist_stats[i].value = 100;
    }

    /* Env luma below threshold: never enter backlight mode */
    esp_ipa_set_float(handle->ipa_array[0], "dummy_backlight_env_luma", 1.0f);
    for (int i = 0; i < bl->detect_count_threshold + 2; i++) {
        metadata.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
        TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_GAMMA);
    }

    /* Env luma above threshold, but count still <= detect_count_threshold for first frames */
    esp_ipa_set_float(handle->ipa_array[0], "dummy_backlight_env_luma", 10.0f);
    for (int i = 0; i < bl->detect_count_threshold; i++) {
        metadata.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
        TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_GAMMA);
    }

    /* Frame detect_count_threshold+1: count > detect_count_threshold → backlight on, apply table[0] */
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_GAMMA, metadata.flags & IPA_METADATA_FLAGS_GAMMA);
    TEST_ASSERT_EQUAL_UINT8(50, metadata.gamma.red.y[0]);
    TEST_ASSERT_EQUAL_UINT8(60, metadata.gamma.red.y[1]);
    TEST_ASSERT_EQUAL_UINT8(180, metadata.gamma.red.y[13]);
    TEST_ASSERT_EQUAL_UINT8(255, metadata.gamma.red.y[15]);

    /* Stronger backlight degree≈0.80 → table[1] */
    for (int i = 0; i <= 4; i++) {
        stats.hist_stats[i].value = 80;
    }
    for (int i = 5; i <= 13; i++) {
        stats.hist_stats[i].value = 20;
    }
    for (int i = 14; i <= 15; i++) {
        stats.hist_stats[i].value = 150;
    }
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_GAMMA, metadata.flags & IPA_METADATA_FLAGS_GAMMA);
    TEST_ASSERT_EQUAL_UINT8(70, metadata.gamma.red.y[0]);
    TEST_ASSERT_EQUAL_UINT8(80, metadata.gamma.red.y[1]);
    TEST_ASSERT_EQUAL_UINT8(200, metadata.gamma.red.y[13]);
    TEST_ASSERT_EQUAL_UINT8(255, metadata.gamma.red.y[15]);

    /* Leave backlight: middle-only hist fails low/high thresholds.
     * After activate+upgrade frames count==4; need 2 misses to reach count<=detect_count_threshold. */
    memset(stats.hist_stats, 0, sizeof(stats.hist_stats));
    for (int i = 5; i <= 13; i++) {
        stats.hist_stats[i].value = 100;
    }
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
    /* Mode off: gamma state reset; dummy_gamma_luma unset → no normal gamma update */
    TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_GAMMA);

    /* After exit, normal gamma path still works via luma_env */
    esp_ipa_set_float(handle->ipa_array[0], "dummy_gamma_luma", 20.1f);
    metadata.flags = 0;
    stats.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_GAMMA, metadata.flags & IPA_METADATA_FLAGS_GAMMA);
    TEST_ASSERT_EQUAL_UINT8(16, metadata.gamma.red.y[0]);
    TEST_ASSERT_EQUAL_UINT8(32, metadata.gamma.red.y[1]);
    TEST_ASSERT_EQUAL_UINT8(224, metadata.gamma.red.y[13]);
    TEST_ASSERT_EQUAL_UINT8(255, metadata.gamma.red.y[15]);

    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
}

TEST_CASE("Auto white balance test", "[IPA]")
{
    esp_ipa_pipeline_handle_t handle = NULL;
    esp_ipa_metadata_t metadata = {0};
    esp_ipa_stats_t stats;
    const esp_ipa_config_t *ipa_config = esp_ipa_pipeline_get_config(IPA_TARGET_NAME);

    TEST_ESP_OK(esp_ipa_pipeline_create(ipa_config, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &s_esp_ipa_sensor, &metadata));

    for (int i = 0; i < ipa_config->awb->min_counted; i++) {
        metadata.flags = 0;
        stats.flags = 0;
        stats.awb_stats[0].counted = ipa_config->awb->min_counted + 1;
        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
        TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_RG);
        TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_BG);
    }

    for (int i = 0; i < ipa_config->awb->min_counted; i++) {
        metadata.flags = 0;
        stats.flags = IPA_STATS_FLAGS_AWB;
        stats.awb_stats[0].counted = i;
        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
        TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_RG);
        TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_BG);
    }

    for (int i = 0; i < 100; i++) {
        metadata.flags = 0;
        stats.awb_stats[0].counted = i + ipa_config->awb->min_counted;
        stats.awb_stats[0].sum_g = 10000000;
        stats.awb_stats[0].sum_r = 10000000 / (1 + ipa_config->awb->min_red_gain_step * ((float)i / 100));
        stats.awb_stats[0].sum_b = 10000000 / (1 + ipa_config->awb->min_blue_gain_step * ((float)i / 100));
        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));

        if (i > 0) {
            TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_RG);
            TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_BG);
        }
    }

    for (int i = 0; i < 100; i++) {
        metadata.flags = 0;
        stats.awb_stats[0].counted = i + ipa_config->awb->min_counted;
        stats.awb_stats[0].sum_g = 10000000;
        /* Prior loop latches gain near 1.0. Step from that value by more than min_*_gain_step. */
        stats.awb_stats[0].sum_r = 10000000 / (1.0f + (0.1f + ipa_config->awb->min_red_gain_step) * i);
        stats.awb_stats[0].sum_b = 10000000 / (1.0f + (0.1f + ipa_config->awb->min_blue_gain_step) * i);
        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));

        if (i > 0) {
            TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_RG, metadata.flags & IPA_METADATA_FLAGS_RG);
            TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_BG, metadata.flags & IPA_METADATA_FLAGS_BG);
        }
    }

    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
}


TEST_CASE("AWB sub-window config and subwin stats path", "[IPA]")
{
    esp_ipa_pipeline_handle_t handle = NULL;
    esp_ipa_metadata_t metadata = {0};
    esp_ipa_stats_t stats = {0};
    const esp_ipa_config_t *ipa_config = esp_ipa_pipeline_get_config(IPA_TARGET_NAME);
    const esp_ipa_awb_config_t *awb = ipa_config->awb;

    TEST_ASSERT_NOT_NULL(awb);
    TEST_ASSERT_TRUE(awb->enable_sub_win);
    TEST_ASSERT_EQUAL_UINT32(100, awb->min_subwin_wp_counted);
    TEST_ASSERT_EQUAL_UINT32(3, awb->min_subwin_participated);
    TEST_ASSERT_EQUAL_UINT16(40, awb->subwin_green_dark);
    TEST_ASSERT_EQUAL_UINT16(100, awb->subwin_green_mid);
    TEST_ASSERT_EQUAL_UINT16(200, awb->subwin_green_bright);
    TEST_ASSERT_EQUAL_FLOAT(1.0f, awb->subwin_weight[2][2]);

    TEST_ESP_OK(esp_ipa_pipeline_create(ipa_config, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &s_esp_ipa_sensor, &metadata));

    const uint32_t g_cnt = awb->min_counted;
    stats.flags = IPA_STATS_FLAGS_AWB | IPA_STATS_FLAGS_AWB_SUBWIN;
    stats.awb_stats[0].counted = g_cnt;
    stats.awb_stats[0].sum_r = g_cnt * 100;
    stats.awb_stats[0].sum_g = g_cnt * 100;
    stats.awb_stats[0].sum_b = g_cnt * 100;

    const uint32_t cell_cnt = awb->min_subwin_wp_counted + 800;
    const uint32_t cell_sum = cell_cnt * 100;
    for (int xi = 0; xi < ISP_AWB_SUBWIN_X_NUM; xi++) {
        for (int yj = 0; yj < ISP_AWB_SUBWIN_Y_NUM; yj++) {
            stats.awb_subwin[xi][yj].counted = cell_cnt;
            stats.awb_subwin[xi][yj].sum_r = cell_sum;
            stats.awb_subwin[xi][yj].sum_g = cell_sum;
            stats.awb_subwin[xi][yj].sum_b = cell_sum;
        }
    }

    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
    TEST_ASSERT_NOT_EQUAL_HEX32(0, metadata.flags & (IPA_METADATA_FLAGS_RG | IPA_METADATA_FLAGS_BG));

    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));

    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
}

TEST_CASE("AWB model_2 zone", "[IPA]")
{
    const esp_ipa_config_t *base = esp_ipa_pipeline_get_config(IPA_TARGET_NAME);
    static esp_ipa_config_t cfg;
    static esp_ipa_awb_config_t awb;
    esp_ipa_pipeline_handle_t handle = NULL;
    esp_ipa_metadata_t metadata = {0};
    esp_ipa_stats_t stats = {0};

    TEST_ASSERT_NOT_NULL(base);
    TEST_ASSERT_NOT_NULL(base->awb);
    memcpy(&cfg, base, sizeof(cfg));
    memcpy(&awb, base->awb, sizeof(awb));
    awb.model = ESP_IPA_AWB_MODEL_2;
    awb.enable_sub_win = false;
    cfg.awb = &awb;

    /* Values copied from test_apps_dummy.json, including leave_count and enter_count. */
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 1.0f, awb.new_w);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 0.0f, awb.prev_w);
    TEST_ASSERT_FALSE(awb.export_ct);
    TEST_ASSERT_EQUAL_UINT32(1, awb.zone_switch_count);
    TEST_ASSERT_EQUAL_UINT32(500, awb.type_counter_max);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 0.0f, awb.outlier_rg);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 0.0f, awb.outlier_bg);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 0.0f, awb.zone_hysteresis_ratio);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 1.5f, awb.zone_switch_count_ratio);
    TEST_ASSERT_EQUAL_UINT32(1, awb.zones_count);
    TEST_ASSERT_EQUAL_UINT32(1, awb.ref_points_count);
    TEST_ASSERT_NOT_NULL(awb.zones);
    TEST_ASSERT_NOT_NULL(awb.ref_points);
    TEST_ASSERT_EQUAL(ESP_IPA_AWB_ZONE_MCT, awb.zones[0].type);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 0.45f, awb.zones[0].rg_min);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 0.70f, awb.zones[0].rg_max);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 0.45f, awb.zones[0].bg_min);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 0.70f, awb.zones[0].bg_max);
    TEST_ASSERT_EQUAL_UINT32(4, awb.zones[0].leave_count);
    TEST_ASSERT_EQUAL_UINT32(8, awb.zones[0].enter_count);
    TEST_ASSERT_TRUE(awb.zones[0].enabled);
    TEST_ASSERT_EQUAL_UINT32(5200, awb.ref_points[0].ct);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 0.55f, awb.ref_points[0].rg);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 0.55f, awb.ref_points[0].bg);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 0.35f, awb.ref_points[0].radius);

    memset(&stats, 0, sizeof(stats));
    stats.flags = IPA_STATS_FLAGS_AWB;
    {
        const uint32_t cnt = awb.min_counted;
        stats.awb_stats[0].counted = cnt;
        stats.awb_stats[0].sum_g = cnt * 200U;
        stats.awb_stats[0].sum_r = (uint32_t)((double)stats.awb_stats[0].sum_g * 0.55);
        stats.awb_stats[0].sum_b = (uint32_t)((double)stats.awb_stats[0].sum_g * 0.55);
    }

    TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &s_esp_ipa_sensor, &metadata));
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
    TEST_ASSERT_NOT_EQUAL_HEX32(0, metadata.flags & (IPA_METADATA_FLAGS_RG | IPA_METADATA_FLAGS_BG));
    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
}

static void awb_m2_fill_chroma(esp_ipa_stats_t *stats, uint32_t counted, float rg, float bg)
{
    memset(stats, 0, sizeof(*stats));
    stats->flags = IPA_STATS_FLAGS_AWB;
    stats->awb_stats[0].counted = counted;
    stats->awb_stats[0].sum_g = counted * 1000U;
    stats->awb_stats[0].sum_r = (uint32_t)((double)stats->awb_stats[0].sum_g * (double)rg);
    stats->awb_stats[0].sum_b = (uint32_t)((double)stats->awb_stats[0].sum_g * (double)bg);
}

/* Two ref boxes, one frame each. The first ready frame locks the fuller box.
 * Later frames keep that zone until the other box has been the peak for
 * max(leave_count, enter_count) frames. Both counts at 0 use the previous
 * comparison instead of this absolute count. */
static void awb_m2_run_zone_switch(uint32_t lct_leave, uint32_t lct_enter,
                                   uint32_t mct_leave, uint32_t mct_enter,
                                   uint32_t type_counter_max, uint32_t need)
{
    const esp_ipa_config_t *base = esp_ipa_pipeline_get_config(IPA_TARGET_NAME);
    static esp_ipa_config_t cfg;
    static esp_ipa_awb_config_t awb;
    static esp_ipa_awb_zone_t zones[2];
    static esp_ipa_awb_ct_point_t refs[2];
    esp_ipa_pipeline_handle_t handle = NULL;
    esp_ipa_metadata_t metadata = {0};
    esp_ipa_stats_t stats = {0};
    const float lct_rg = 0.90f;
    const float lct_bg = 0.40f;
    const float mct_rg = 0.50f;
    const float mct_bg = 0.50f;

    TEST_ASSERT_NOT_NULL(base);
    TEST_ASSERT_NOT_NULL(base->awb);
    memcpy(&cfg, base, sizeof(cfg));
    memcpy(&awb, base->awb, sizeof(awb));
    memset(zones, 0, sizeof(zones));
    memset(refs, 0, sizeof(refs));

    zones[0].type = ESP_IPA_AWB_ZONE_LCT;
    zones[0].rg_min = 0.80f;
    zones[0].rg_max = 1.00f;
    zones[0].bg_min = 0.30f;
    zones[0].bg_max = 0.50f;
    zones[0].leave_count = lct_leave;
    zones[0].enter_count = lct_enter;
    zones[0].enabled = true;
    zones[1].type = ESP_IPA_AWB_ZONE_MCT;
    zones[1].rg_min = 0.40f;
    zones[1].rg_max = 0.60f;
    zones[1].bg_min = 0.40f;
    zones[1].bg_max = 0.60f;
    zones[1].leave_count = mct_leave;
    zones[1].enter_count = mct_enter;
    zones[1].enabled = true;
    refs[0].ct = 3000;
    refs[0].rg = lct_rg;
    refs[0].bg = lct_bg;
    refs[0].radius = 0.05f;
    refs[1].ct = 5000;
    refs[1].rg = mct_rg;
    refs[1].bg = mct_bg;
    refs[1].radius = 0.05f;

    awb.model = ESP_IPA_AWB_MODEL_2;
    awb.enable_sub_win = false;
    awb.startup_zone_enabled = false;
    awb.min_counted = 10;
    awb.min_red_gain_step = 0.05f;
    awb.min_blue_gain_step = 0.05f;
    awb.red_gain_scale = 1.0f;
    awb.blue_gain_scale = 1.0f;
    awb.new_w = 1.0f;
    awb.prev_w = 0.0f;
    awb.export_ct = true;
    awb.zone_switch_count = 1;
    awb.zone_switch_count_ratio = 1.5f;
    awb.type_counter_max = type_counter_max;
    awb.zones = zones;
    awb.zones_count = 2;
    awb.ref_points = refs;
    awb.ref_points_count = 2;
    cfg.awb = &awb;

    TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &s_esp_ipa_sensor, &metadata));

    awb_m2_fill_chroma(&stats, 100, lct_rg, lct_bg);
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & (IPA_METADATA_FLAGS_RG | IPA_METADATA_FLAGS_BG));

    awb_m2_fill_chroma(&stats, 10, mct_rg, mct_bg);
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
    TEST_ASSERT_FLOAT_WITHIN(0.02f, 1.0f / lct_rg, metadata.red_gain);
    TEST_ASSERT_FLOAT_WITHIN(0.02f, 1.0f / lct_bg, metadata.blue_gain);
    TEST_ASSERT_EQUAL_INT32(3000, esp_ipa_get_int32(handle->ipa_array[0], "ct"));

    for (uint32_t i = 0; i < need; i++) {
        if ((i % 2U) == 0U) {
            awb_m2_fill_chroma(&stats, 10, lct_rg, lct_bg);
        } else {
            awb_m2_fill_chroma(&stats, 100, mct_rg, mct_bg);
        }
        metadata.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
        if (metadata.flags & (IPA_METADATA_FLAGS_RG | IPA_METADATA_FLAGS_BG)) {
            TEST_ASSERT_FLOAT_WITHIN(0.02f, 1.0f / lct_rg, metadata.red_gain);
            TEST_ASSERT_FLOAT_WITHIN(0.02f, 1.0f / lct_bg, metadata.blue_gain);
        }
        TEST_ASSERT_EQUAL_INT32(3000, esp_ipa_get_int32(handle->ipa_array[0], "ct"));
    }

    if ((need % 2U) == 0U) {
        awb_m2_fill_chroma(&stats, 10, lct_rg, lct_bg);
    } else {
        awb_m2_fill_chroma(&stats, 100, mct_rg, mct_bg);
    }
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
    TEST_ASSERT_FLOAT_WITHIN(0.02f, 1.0f / mct_rg, metadata.red_gain);
    TEST_ASSERT_FLOAT_WITHIN(0.02f, 1.0f / mct_bg, metadata.blue_gain);
    TEST_ASSERT_EQUAL_INT32(5000, esp_ipa_get_int32(handle->ipa_array[0], "ct"));
    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
}

TEST_CASE("AWB model_2 zone leave and enter counts", "[IPA]")
{
    /* leave 2 and enter 4: the switch waits for the larger one. */
    awb_m2_run_zone_switch(2, 50, 50, 4, 1000, 4);
}

TEST_CASE("AWB model_2 omitted zone counts keep relative switch", "[IPA]")
{
    /* After the low-CT zone has 2 hits, the third higher-CT hit switches.
     * type_counter_max stays 1000, so this is not the ceiling. */
    awb_m2_run_zone_switch(0, 0, 0, 0, 1000, 3);
}

TEST_CASE("AWB model_2 optional startup zone", "[IPA]")
{
    const esp_ipa_config_t *base = esp_ipa_pipeline_get_config(IPA_TARGET_NAME);
    static esp_ipa_config_t cfg;
    static esp_ipa_awb_config_t awb;

    TEST_ASSERT_NOT_NULL(base);
    TEST_ASSERT_NOT_NULL(base->awb);
    memcpy(&cfg, base, sizeof(cfg));
    memcpy(&awb, base->awb, sizeof(awb));
    awb.model = ESP_IPA_AWB_MODEL_2;
    awb.min_red_gain_step = 0.01f;
    awb.min_blue_gain_step = 0.01f;
    awb.red_gain_scale = 1.0f;
    awb.blue_gain_scale = 1.0f;
    cfg.awb = &awb;

    for (int enabled = 0; enabled <= 1; enabled++) {
        esp_ipa_pipeline_handle_t handle = NULL;
        esp_ipa_metadata_t metadata = {0};
        esp_ipa_stats_t stats = {0};
        awb.startup_zone_enabled = enabled;
        awb.startup_zone = ESP_IPA_AWB_ZONE_MCT;
        TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &handle));
        TEST_ESP_OK(esp_ipa_pipeline_init(handle, &s_esp_ipa_sensor, &metadata));
        TEST_ASSERT_EQUAL_HEX32(enabled ? IPA_METADATA_FLAGS_RG | IPA_METADATA_FLAGS_BG : 0,
                                metadata.flags & (IPA_METADATA_FLAGS_RG | IPA_METADATA_FLAGS_BG));
        if (enabled) {
            TEST_ASSERT_EQUAL_FLOAT(1.0f / awb.ref_points[0].rg, metadata.red_gain);
            TEST_ASSERT_EQUAL_FLOAT(1.0f / awb.ref_points[0].bg, metadata.blue_gain);
            TEST_ASSERT_EQUAL_INT32(awb.ref_points[0].ct, esp_ipa_get_int32(handle->ipa_array[0], "ct"));
        }

        /* No white points: keep initial gains (or leave them unset). */
        stats.flags = IPA_STATS_FLAGS_AWB;
        metadata.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
        TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & (IPA_METADATA_FLAGS_RG | IPA_METADATA_FLAGS_BG));

        /* Reinitialize to test the hold without counting the empty sample above. */
        awb.startup_hold_frames = enabled ? 2 : 0;
        metadata.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_init(handle, &s_esp_ipa_sensor, &metadata));

        /* Both modes must still adapt to measured white points. */
        stats.awb_stats[0].counted = awb.min_counted;
        stats.awb_stats[0].sum_g = awb.min_counted * 200U;
        stats.awb_stats[0].sum_r = awb.min_counted * 120U;
        stats.awb_stats[0].sum_b = awb.min_counted * 100U;
        for (uint32_t i = 0; i < awb.startup_hold_frames; i++) {
            metadata.flags = 0;
            TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
            TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & (IPA_METADATA_FLAGS_RG | IPA_METADATA_FLAGS_BG));
            TEST_ASSERT_NOT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_AWB);
        }
        metadata.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
        TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_RG | IPA_METADATA_FLAGS_BG,
                                metadata.flags & (IPA_METADATA_FLAGS_RG | IPA_METADATA_FLAGS_BG));
        TEST_ASSERT_EQUAL_FLOAT(1.0f / 0.6f, metadata.red_gain);
        TEST_ASSERT_EQUAL_FLOAT(2.0f, metadata.blue_gain);
        TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
    }
}

TEST_CASE("AWB model_2 fixed CT hold", "[IPA]")
{
    const esp_ipa_config_t *base = esp_ipa_pipeline_get_config(IPA_TARGET_NAME);
    static esp_ipa_config_t cfg;
    static esp_ipa_awb_config_t awb;
    static const esp_ipa_awb_ct_point_t refs[] = {
        { .ct = 5000, .rg = 0.50f, .bg = 0.60f, .radius = 0.20f },
        { .ct = 6500, .rg = 0.60f, .bg = 0.50f, .radius = 0.20f },
    };
    esp_ipa_pipeline_handle_t handle = NULL;
    esp_ipa_metadata_t metadata = {0};
    esp_ipa_stats_t stats = {0};
    const float m_lo = 1000000.0f / 5000.0f;
    const float m_hi = 1000000.0f / 6500.0f;
    const float m = 1000000.0f / 6200.0f;
    const float t = (m - m_lo) / (m_hi - m_lo);
    const float rg = 0.50f + t * (0.60f - 0.50f);
    const float bg = 0.60f + t * (0.50f - 0.60f);

    TEST_ASSERT_NOT_NULL(base);
    TEST_ASSERT_NOT_NULL(base->awb);
    memcpy(&cfg, base, sizeof(cfg));
    memcpy(&awb, base->awb, sizeof(awb));
    awb.model = ESP_IPA_AWB_MODEL_2;
    awb.ref_points = refs;
    awb.ref_points_count = 2;
    awb.min_red_gain_step = 0;
    awb.min_blue_gain_step = 0;
    awb.red_gain_scale = 1.0f;
    awb.blue_gain_scale = 1.0f;
    awb.export_ct = true;
    cfg.awb = &awb;

    TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &s_esp_ipa_sensor, &metadata));
    TEST_ESP_OK(dummy_awb_s_ct(handle, 6200));
    TEST_ASSERT_EQUAL_INT32(6200, esp_ipa_get_int32(handle->ipa_array[0], "ct"));

    stats.flags = IPA_STATS_FLAGS_AWB;
    stats.awb_stats[0].counted = awb.min_counted + 10;
    stats.awb_stats[0].sum_g = 4000;
    stats.awb_stats[0].sum_r = 1000;
    stats.awb_stats[0].sum_b = 8000;
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_AWB);
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_RG | IPA_METADATA_FLAGS_BG,
                            metadata.flags & (IPA_METADATA_FLAGS_RG | IPA_METADATA_FLAGS_BG));
    TEST_ASSERT_FLOAT_WITHIN(1e-4f, 1.0f / rg, metadata.red_gain);
    TEST_ASSERT_FLOAT_WITHIN(1e-4f, 1.0f / bg, metadata.blue_gain);

    TEST_ESP_OK(dummy_awb_s_reset(handle));
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_AWB, metadata.flags & IPA_METADATA_FLAGS_AWB);
    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
}

TEST_CASE("AWB model_2 fixed CT get/set_state", "[IPA][AWB]")
{
    const esp_ipa_config_t *base = esp_ipa_pipeline_get_config(IPA_TARGET_NAME);
    static esp_ipa_config_t cfg;
    static esp_ipa_awb_config_t awb;
    static const esp_ipa_awb_ct_point_t refs[] = {
        { .ct = 5000, .rg = 0.50f, .bg = 0.60f, .radius = 0.20f },
        { .ct = 6500, .rg = 0.60f, .bg = 0.50f, .radius = 0.20f },
    };
    const float m_lo = 1000000.0f / 5000.0f;
    const float m_hi = 1000000.0f / 6500.0f;
    const float m = 1000000.0f / 6200.0f;
    const float t = (m - m_lo) / (m_hi - m_lo);
    const float rg = 0.50f + t * (0.60f - 0.50f);
    const float bg = 0.60f + t * (0.50f - 0.60f);
    esp_ipa_pipeline_handle_t handle = NULL;
    esp_ipa_metadata_t metadata = {0};
    esp_ipa_stats_t stats = {0};
    esp_ipa_state_t *state;

    TEST_ASSERT_NOT_NULL(base);
    TEST_ASSERT_NOT_NULL(base->awb);
    memcpy(&cfg, base, sizeof(cfg));
    memcpy(&awb, base->awb, sizeof(awb));
    awb.model = ESP_IPA_AWB_MODEL_2;
    awb.ref_points = refs;
    awb.ref_points_count = 2;
    awb.min_red_gain_step = 0;
    awb.min_blue_gain_step = 0;
    awb.red_gain_scale = 1.0f;
    awb.blue_gain_scale = 1.0f;
    awb.export_ct = true;
    cfg.awb = &awb;

    state = calloc(1, sizeof(*state));
    TEST_ASSERT_NOT_NULL(state);

    TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &s_esp_ipa_sensor, &metadata));
    TEST_ESP_OK(dummy_awb_s_ct(handle, 6200));
    TEST_ESP_OK(esp_ipa_pipeline_get_state(handle, &s_esp_ipa_sensor, state));
    TEST_ASSERT_EQUAL_UINT8(1, state->awb.fixed.valid);
    TEST_ASSERT_EQUAL_UINT32(6200, state->awb.fixed.ct);

    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
    handle = NULL;
    TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &s_esp_ipa_sensor, &metadata));
    TEST_ESP_OK(esp_ipa_pipeline_set_state(handle, state, &s_esp_ipa_sensor, &metadata));
    TEST_ASSERT_EQUAL_INT32(6200, esp_ipa_get_int32(handle->ipa_array[0], "ct"));

    stats.flags = IPA_STATS_FLAGS_AWB;
    stats.awb_stats[0].counted = awb.min_counted + 10;
    stats.awb_stats[0].sum_g = 4000;
    stats.awb_stats[0].sum_r = 1000;
    stats.awb_stats[0].sum_b = 8000;
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_AWB);
    TEST_ASSERT_EQUAL_INT32(6200, esp_ipa_get_int32(handle->ipa_array[0], "ct"));
    if (metadata.flags & (IPA_METADATA_FLAGS_RG | IPA_METADATA_FLAGS_BG)) {
        TEST_ASSERT_FLOAT_WITHIN(1e-4f, 1.0f / rg, metadata.red_gain);
        TEST_ASSERT_FLOAT_WITHIN(1e-4f, 1.0f / bg, metadata.blue_gain);
    }

    TEST_ESP_OK(dummy_awb_s_reset(handle));
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_AWB, metadata.flags & IPA_METADATA_FLAGS_AWB);
    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
    free(state);
}

TEST_CASE("AWB model_2 fixed CT publishes WBG", "[IPA][AWB]")
{
    const esp_ipa_config_t *base = esp_ipa_pipeline_get_config(IPA_TARGET_NAME);
    static esp_ipa_config_t cfg;
    static esp_ipa_awb_config_t awb;
    static const esp_ipa_awb_ct_point_t refs[] = {
        { .ct = 5000, .rg = 0.50f, .bg = 0.60f, .radius = 0.20f },
        { .ct = 6500, .rg = 0.60f, .bg = 0.50f, .radius = 0.20f },
    };
    esp_ipa_pipeline_handle_t handle = NULL;
    esp_ipa_metadata_t metadata = {0};
    esp_ipa_stats_t stats = {0};

    TEST_ASSERT_NOT_NULL(base);
    TEST_ASSERT_NOT_NULL(base->awb);
    memcpy(&cfg, base, sizeof(cfg));
    memcpy(&awb, base->awb, sizeof(awb));
    awb.model = ESP_IPA_AWB_MODEL_2;
    awb.ref_points = refs;
    awb.ref_points_count = 2;
    awb.min_red_gain_step = 0.5f;
    awb.min_blue_gain_step = 0.5f;
    awb.red_gain_scale = 1.0f;
    awb.blue_gain_scale = 1.0f;
    awb.export_ct = true;
    awb.startup_zone_enabled = false;
    awb.startup_hold_frames = 0;
    cfg.awb = &awb;

    TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &s_esp_ipa_sensor, &metadata));

    stats.flags = IPA_STATS_FLAGS_AWB;
    stats.awb_stats[0].counted = awb.min_counted + 10;
    stats.awb_stats[0].sum_g = 4000;
    stats.awb_stats[0].sum_r = 1000;
    stats.awb_stats[0].sum_b = 8000;

    TEST_ESP_OK(dummy_awb_s_ct(handle, 5000));
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_RG | IPA_METADATA_FLAGS_BG,
                            metadata.flags & (IPA_METADATA_FLAGS_RG | IPA_METADATA_FLAGS_BG));
    TEST_ASSERT_FLOAT_WITHIN(1e-4f, 2.0f, metadata.red_gain);
    TEST_ASSERT_FLOAT_WITHIN(1e-4f, 1.0f / 0.60f, metadata.blue_gain);

    TEST_ESP_OK(dummy_awb_s_ct(handle, 6500));
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_RG | IPA_METADATA_FLAGS_BG,
                            metadata.flags & (IPA_METADATA_FLAGS_RG | IPA_METADATA_FLAGS_BG));
    TEST_ASSERT_FLOAT_WITHIN(1e-4f, 1.0f / 0.60f, metadata.red_gain);
    TEST_ASSERT_FLOAT_WITHIN(1e-4f, 2.0f, metadata.blue_gain);
    TEST_ASSERT_EQUAL_INT32(6500, esp_ipa_get_int32(handle->ipa_array[0], "ct"));

    TEST_ESP_OK(dummy_awb_s_reset(handle));
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_AWB, metadata.flags & IPA_METADATA_FLAGS_AWB);
    TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & (IPA_METADATA_FLAGS_RG | IPA_METADATA_FLAGS_BG));
    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
}

TEST_CASE("AWB model_3 fixed CT", "[IPA]")
{
    const esp_ipa_config_t *base = esp_ipa_pipeline_get_config(IPA_TARGET_NAME);
    static esp_ipa_config_t cfg;
    static esp_ipa_awb_config_t awb;
    static const esp_ipa_awb_fixed_t s_awb_fixed_presets[] = {
        { .ct = 5000, .rg = 0.5f, .bg = 0.4f },
        { .ct = 6500, .rg = 0.55f, .bg = 0.38f },
    };
    esp_ipa_pipeline_handle_t handle = NULL;
    esp_ipa_metadata_t metadata = {0};
    esp_ipa_stats_t stats = {0};

    TEST_ASSERT_NOT_NULL(base);
    TEST_ASSERT_NOT_NULL(base->awb);
    memcpy(&cfg, base, sizeof(cfg));
    memcpy(&awb, base->awb, sizeof(awb));
    awb.model = ESP_IPA_AWB_MODEL_3;
    awb.fixed_ct.default_ct = 5000;
    awb.fixed_ct.presets = s_awb_fixed_presets;
    awb.fixed_ct.presets_count = 2;
    cfg.awb = &awb;

    TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &s_esp_ipa_sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_RG, metadata.flags & IPA_METADATA_FLAGS_RG);
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_BG, metadata.flags & IPA_METADATA_FLAGS_BG);
    TEST_ASSERT_EQUAL_FLOAT(2.0f, metadata.red_gain);
    TEST_ASSERT_EQUAL_FLOAT(2.5f, metadata.blue_gain);
    TEST_ASSERT_EQUAL_INT32(5000, esp_ipa_get_int32(handle->ipa_array[0], "ct"));

    stats.flags = IPA_STATS_FLAGS_AWB;
    stats.awb_stats[0].counted = awb.min_counted + 10;
    stats.awb_stats[0].sum_r = 1000;
    stats.awb_stats[0].sum_g = 4000;
    stats.awb_stats[0].sum_b = 8000;
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & (IPA_METADATA_FLAGS_RG | IPA_METADATA_FLAGS_BG));
    TEST_ASSERT_EQUAL_INT32(5000, esp_ipa_get_int32(handle->ipa_array[0], "ct"));

    dummy_awb_s_ct(handle, 6500);
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_RG | IPA_METADATA_FLAGS_BG,
                            metadata.flags & (IPA_METADATA_FLAGS_RG | IPA_METADATA_FLAGS_BG));
    TEST_ASSERT_EQUAL_FLOAT(1.0f / 0.55f, metadata.red_gain);
    TEST_ASSERT_EQUAL_FLOAT(1.0f / 0.38f, metadata.blue_gain);
    TEST_ASSERT_EQUAL_INT32(6500, esp_ipa_get_int32(handle->ipa_array[0], "ct"));

    {
        const float m_lo = 1000000.0f / 5000.0f;
        const float m_hi = 1000000.0f / 6500.0f;
        const float m = 1000000.0f / 6200.0f;
        const float t = (m - m_lo) / (m_hi - m_lo);
        const float rg = 0.5f + t * (0.55f - 0.5f);
        const float bg = 0.4f + t * (0.38f - 0.4f);

        awb.min_red_gain_step = 0;
        awb.min_blue_gain_step = 0;
        TEST_ESP_OK(dummy_awb_s_ct(handle, 6200));
        metadata.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
        TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_RG | IPA_METADATA_FLAGS_BG,
                                metadata.flags & (IPA_METADATA_FLAGS_RG | IPA_METADATA_FLAGS_BG));
        TEST_ASSERT_FLOAT_WITHIN(1e-4f, 1.0f / rg, metadata.red_gain);
        TEST_ASSERT_FLOAT_WITHIN(1e-4f, 1.0f / bg, metadata.blue_gain);
        TEST_ASSERT_EQUAL_INT32(6200, esp_ipa_get_int32(handle->ipa_array[0], "ct"));
    }

    TEST_ESP_OK(dummy_awb_s_ct(handle, 2000));
    TEST_ASSERT_EQUAL_INT32(5000, esp_ipa_get_int32(handle->ipa_array[0], "ct"));
    TEST_ESP_OK(dummy_awb_s_ct(handle, 9000));
    TEST_ASSERT_EQUAL_INT32(6500, esp_ipa_get_int32(handle->ipa_array[0], "ct"));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, dummy_awb_s_ct(handle, 0));
    TEST_ESP_OK(dummy_awb_s_reset(handle));
    TEST_ASSERT_EQUAL_INT32(5000, esp_ipa_get_int32(handle->ipa_array[0], "ct"));

    /* Rebuild with a new model-3 table: set_config init selects default_ct. */
    {
        static const esp_ipa_awb_fixed_t s_awb_fixed_presets_v2[] = {
            { .ct = 5000, .rg = 0.6f, .bg = 0.5f },
            { .ct = 6500, .rg = 0.7f, .bg = 0.45f },
        };
        static esp_ipa_awb_config_t awb2;
        static esp_ipa_config_t cfg2;

        memcpy(&awb2, &awb, sizeof(awb2));
        awb2.fixed_ct.default_ct = 6500;
        awb2.fixed_ct.presets = s_awb_fixed_presets_v2;
        awb2.fixed_ct.presets_count = 2;
        memcpy(&cfg2, &cfg, sizeof(cfg2));
        cfg2.awb = &awb2;
        memset(&metadata, 0, sizeof(metadata));
        TEST_ESP_OK(esp_ipa_pipeline_set_config(handle, &cfg2, &s_esp_ipa_sensor, &metadata));
        TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_RG | IPA_METADATA_FLAGS_BG,
                                metadata.flags & (IPA_METADATA_FLAGS_RG | IPA_METADATA_FLAGS_BG));
        TEST_ASSERT_EQUAL_FLOAT(1.0f / 0.7f, metadata.red_gain);
        TEST_ASSERT_EQUAL_FLOAT(1.0f / 0.45f, metadata.blue_gain);
        TEST_ASSERT_EQUAL_INT32(6500, esp_ipa_get_int32(handle->ipa_array[0], "ct"));
    }

    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
    handle = NULL;

    /* model 0 → model 3 via set_config applies default_ct in returned metadata. */
    {
        static esp_ipa_config_t cfg_m3;
        static esp_ipa_awb_config_t awb_m3;
        static const esp_ipa_awb_fixed_t presets_m3[] = {
            { .ct = 5000, .rg = 0.5f, .bg = 0.4f },
            { .ct = 6500, .rg = 0.55f, .bg = 0.38f },
        };

        TEST_ASSERT_EQUAL(ESP_IPA_AWB_MODEL_0, base->awb->model);
        TEST_ESP_OK(esp_ipa_pipeline_create(base, &handle));
        memset(&metadata, 0, sizeof(metadata));
        TEST_ESP_OK(esp_ipa_pipeline_init(handle, &s_esp_ipa_sensor, &metadata));

        memcpy(&awb_m3, base->awb, sizeof(awb_m3));
        awb_m3.model = ESP_IPA_AWB_MODEL_3;
        awb_m3.fixed_ct.default_ct = 6500;
        awb_m3.fixed_ct.presets = presets_m3;
        awb_m3.fixed_ct.presets_count = 2;
        memcpy(&cfg_m3, base, sizeof(cfg_m3));
        cfg_m3.awb = &awb_m3;
        memset(&metadata, 0, sizeof(metadata));
        TEST_ESP_OK(esp_ipa_pipeline_set_config(handle, &cfg_m3, &s_esp_ipa_sensor, &metadata));
        TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_RG | IPA_METADATA_FLAGS_BG,
                                metadata.flags & (IPA_METADATA_FLAGS_RG | IPA_METADATA_FLAGS_BG));
        TEST_ASSERT_EQUAL_FLOAT(1.0f / 0.55f, metadata.red_gain);
        TEST_ASSERT_EQUAL_FLOAT(1.0f / 0.38f, metadata.blue_gain);
        TEST_ASSERT_EQUAL_INT32(6500, esp_ipa_get_int32(handle->ipa_array[0], "ct"));

        TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
    }

    /*
     * Failed rebuild (missing submodule) must not replace modules or
     * rewrite the user-selected CT.
     */
    {
        static esp_ipa_config_t cfg_m3;
        static esp_ipa_config_t cfg_fail;
        static esp_ipa_awb_config_t awb_m3;
        static const esp_ipa_awb_fixed_t presets_m3[] = {
            { .ct = 5000, .rg = 0.5f, .bg = 0.4f },
            { .ct = 6500, .rg = 0.55f, .bg = 0.38f },
        };
        esp_ipa_t *old_awb_ipa = NULL;
        int awb_idx = -1;

        memcpy(&awb_m3, base->awb, sizeof(awb_m3));
        awb_m3.model = ESP_IPA_AWB_MODEL_3;
        awb_m3.min_red_gain_step = 0.0f;
        awb_m3.min_blue_gain_step = 0.0f;
        awb_m3.fixed_ct.default_ct = 5000;
        awb_m3.fixed_ct.presets = presets_m3;
        awb_m3.fixed_ct.presets_count = 2;
        memcpy(&cfg_m3, base, sizeof(cfg_m3));
        cfg_m3.awb = &awb_m3;

        TEST_ESP_OK(esp_ipa_pipeline_create(&cfg_m3, &handle));
        memset(&metadata, 0, sizeof(metadata));
        TEST_ESP_OK(esp_ipa_pipeline_init(handle, &s_esp_ipa_sensor, &metadata));
        TEST_ESP_OK(dummy_awb_s_ct(handle, 6500));
        TEST_ASSERT_EQUAL_INT32(6500, esp_ipa_get_int32(handle->ipa_array[0], "ct"));
        for (int i = 0; i < handle->config->nums; i++) {
            if (!strcmp(handle->ipa_array[i]->name, "esp_ipa_awb")) {
                awb_idx = i;
                old_awb_ipa = handle->ipa_array[i];
                break;
            }
        }
        TEST_ASSERT_TRUE(awb_idx >= 0);
        TEST_ASSERT_NOT_NULL(old_awb_ipa);

        memcpy(&cfg_fail, &cfg_m3, sizeof(cfg_fail));
        cfg_fail.awb = NULL;
        TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG,
                          esp_ipa_pipeline_set_config(handle, &cfg_fail, &s_esp_ipa_sensor, &metadata));
        TEST_ASSERT_EQUAL_PTR(old_awb_ipa, handle->ipa_array[awb_idx]);
        TEST_ASSERT_EQUAL_INT32(6500, esp_ipa_get_int32(handle->ipa_array[0], "ct"));

        memset(&stats, 0, sizeof(stats));
        metadata.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
        TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_RG | IPA_METADATA_FLAGS_BG,
                                metadata.flags & (IPA_METADATA_FLAGS_RG | IPA_METADATA_FLAGS_BG));
        TEST_ASSERT_EQUAL_FLOAT(1.0f / 0.55f, metadata.red_gain);
        TEST_ASSERT_EQUAL_FLOAT(1.0f / 0.38f, metadata.blue_gain);
        TEST_ASSERT_EQUAL_INT32(6500, esp_ipa_get_int32(handle->ipa_array[0], "ct"));

        TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
    }
}

TEST_CASE("Auto gain control test", "[IPA]")
{
    int seq = 0;
    esp_ipa_pipeline_handle_t handle = NULL;
    esp_ipa_metadata_t metadata = {0};
    esp_ipa_stats_t stats;
    const esp_ipa_config_t *ipa_config = esp_ipa_pipeline_get_config(IPA_TARGET_NAME);
    const esp_ipa_agc_config_t *agc_config = ipa_config->agc;

    TEST_ESP_OK(esp_ipa_pipeline_create(ipa_config, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &s_esp_ipa_sensor, &metadata));

    for (int i = 0; i < 100; i++) {
        metadata.flags = 0;
        stats.flags = 0;
        stats.seq = seq++;
        stats.ae_stats[0].luminance = ((i % 3) + 1 ) * 45;
        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
        TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_GN);
        TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_ET);
    }

    for (int i = 0; i < 100; i++) {
        metadata.flags = 0;
        stats.flags = IPA_STATS_FLAGS_AE;
        stats.seq = seq++;
        for (int j = 0; j < ISP_AE_REGIONS; j++) {
            stats.ae_stats[j].luminance = ((i % 3) + 1 ) * 45;
        }

        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
        if ((i % (agc_config->exposure_frame_delay + 1)) == 0) {
            TEST_ASSERT_NOT_EQUAL_HEX32(0, metadata.flags & (IPA_METADATA_FLAGS_GN | IPA_METADATA_FLAGS_ET));
        } else {
            TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & (IPA_METADATA_FLAGS_GN | IPA_METADATA_FLAGS_ET));
        }
    }

    for (int i = 0; i < 100; i++) {
        uint8_t test_luma;
        int test_count;

        metadata.flags = 0;
        stats.flags = IPA_STATS_FLAGS_AE;
        stats.seq = seq++;
        if (i % 2) {
            test_luma = agc_config->luma_high_threshold + 1;
            test_count = agc_config->luma_high_regions - 1;
        } else {
            test_luma = agc_config->luma_low_threshold - 1;
            test_count = agc_config->luma_low_regions - 1;
        }
        for (int j = 0; j < ISP_AE_REGIONS; j++) {
            if (j < test_count) {
                stats.ae_stats[j].luminance = test_luma;
            } else {
                /* Complement blocks stay inside the hold band. Luma 0 is a real
                 * dark scene and would force an exposure/gain update. */
                stats.ae_stats[j].luminance = 135;
            }
        }
        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
        TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & (IPA_METADATA_FLAGS_GN | IPA_METADATA_FLAGS_ET));
    }

    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));

    static esp_ipa_config_t new_ipa_config;
    memcpy(&new_ipa_config, ipa_config, sizeof(new_ipa_config));
    static esp_ipa_agc_config_t new_agc_config;
    memcpy(&new_agc_config, ipa_config->agc, sizeof(new_agc_config));

    new_agc_config.exposure_adjust_delay = 0;
    new_agc_config.exposure_frame_delay = 0;
    new_agc_config.gain_frame_delay = 0;
    new_agc_config.luma_high = 101;
    new_agc_config.luma_low = 99;
    new_agc_config.luma_target = 100;
    /* Expected exposure/gain table is computed from the fixed target above. */
    new_agc_config.luma_pwl_enable = false;
    new_agc_config.meter_mode = ESP_IPA_AGC_METER_AVERAGE;
    new_ipa_config.agc = &new_agc_config;

    static const struct {
        uint8_t ae_luma;
        float gain;
        uint32_t exposure;
    } test_data_avg[] = {
        {
            .ae_luma = 36,
            .gain = 1.1111,
            .exposure = 70000,
        },
        {
            .ae_luma = 50,
            .gain = 1.12,
            .exposure = 50000,
        },
        {
            .ae_luma = 60,
            .gain = 1.1667,
            .exposure = 40000,
        },
        {
            .ae_luma = 69,
            .gain = 1.0144,
            .exposure = 40000,
        },
        {
            .ae_luma = 80,
            .gain = 1.1667,
            .exposure = 30000,
        },
        {
            .ae_luma = 90,
            .gain = 1.0370,
            .exposure = 30000,
        },
        {
            .ae_luma = 130,
            .gain = 1.0769,
            .exposure = 20000,
        },
        {
            .ae_luma = 145,
            .gain = 1.9310,
            .exposure = 10000,
        },
        {
            .ae_luma = 190,
            .gain = 1.4737,
            .exposure = 10000,
        }
    };

    for (int i = 0; i < ARRAY_SIZE(test_data_avg); i++) {
        TEST_ESP_OK(esp_ipa_pipeline_create(&new_ipa_config, &handle));
        TEST_ESP_OK(esp_ipa_pipeline_init(handle, &s_esp_ipa_sensor, &metadata));

        metadata.flags = 0;
        stats.flags = IPA_STATS_FLAGS_AE;
        stats.seq = seq++;
        for (int j = 0; j < ISP_AE_REGIONS; j++) {
            stats.ae_stats[j].luminance = test_data_avg[i].ae_luma;
        }

        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
        TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_GN | IPA_METADATA_FLAGS_ET, metadata.flags & (IPA_METADATA_FLAGS_GN | IPA_METADATA_FLAGS_ET));
        TEST_ASSERT_EQUAL_INT32(test_data_avg[i].exposure, metadata.exposure);
        TEST_ASSERT_FLOAT_WITHIN(0.001, test_data_avg[i].gain, metadata.gain);
        TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
    }

    new_agc_config.meter_mode = ESP_IPA_AGC_METER_HIGHLIGHT_PRIOR;
    static const struct {
        uint8_t ae_luma;
        float gain;
        uint32_t exposure;
    } test_data_high_light[] = {
        {
            .ae_luma = 36,
            .gain = 1.1111,
            .exposure = 70000,
        },
        {
            .ae_luma = 50,
            .gain = 1.12,
            .exposure = 50000,
        },
        {
            .ae_luma = 60,
            .gain = 1.1667,
            .exposure = 40000,
        },
        {
            .ae_luma = 63,
            .gain = 1.1111,
            .exposure = 40000,
        },
        {
            .ae_luma = 80,
            .gain = 1.1667,
            .exposure = 30000,
        },
        {
            .ae_luma = 90,
            .gain = 1.0370,
            .exposure = 30000,
        },
        {
            .ae_luma = 130,
            .gain = 1.1308,
            .exposure = 20000,
        },
        {
            .ae_luma = 145,
            .gain = 1.0138,
            .exposure = 20000,
        },
        {
            .ae_luma = 190,
            .gain = 1.4737,
            .exposure = 10000,
        }
    };

    for (int i = 0; i < ARRAY_SIZE(test_data_high_light); i++) {
        TEST_ESP_OK(esp_ipa_pipeline_create(&new_ipa_config, &handle));
        TEST_ESP_OK(esp_ipa_pipeline_init(handle, &s_esp_ipa_sensor, &metadata));

        metadata.flags = 0;
        stats.flags = IPA_STATS_FLAGS_AE;
        stats.seq = seq++;
        for (int j = 0; j < ISP_AE_REGIONS; j++) {
            stats.ae_stats[j].luminance = test_data_high_light[i].ae_luma;
        }

        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
        TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_GN | IPA_METADATA_FLAGS_ET, metadata.flags & (IPA_METADATA_FLAGS_GN | IPA_METADATA_FLAGS_ET));
        TEST_ASSERT_EQUAL_INT32(test_data_high_light[i].exposure, metadata.exposure);
        TEST_ASSERT_FLOAT_WITHIN(0.001, test_data_high_light[i].gain, metadata.gain);
        TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
    }

    new_agc_config.meter_mode = ESP_IPA_AGC_METER_LOWLIGHT_PRIOR;
    static const struct {
        uint8_t ae_luma;
        float gain;
        uint32_t exposure;
    } test_data_low_light[] = {
        {
            .ae_luma = 36,
            .gain = 1.1111,
            .exposure = 70000,
        },
        {
            .ae_luma = 50,
            .gain = 1.0267,
            .exposure = 60000,
        },
        {
            .ae_luma = 60,
            .gain = 1.0267,
            .exposure = 50000,
        },
        {
            .ae_luma = 63,
            .gain = 1.2222,
            .exposure = 40000,
        },
        {
            .ae_luma = 80,
            .gain = 1.1667,
            .exposure = 30000,
        },
        {
            .ae_luma = 90,
            .gain = 1.0370,
            .exposure = 30000,
        },
        {
            .ae_luma = 130,
            .gain = 1.0769,
            .exposure = 20000,
        },
        {
            .ae_luma = 145,
            .gain = 1.9310,
            .exposure = 10000,
        },
        {
            .ae_luma = 190,
            .gain = 1.4737,
            .exposure = 10000,
        }
    };

    for (int i = 0; i < ARRAY_SIZE(test_data_low_light); i++) {
        TEST_ESP_OK(esp_ipa_pipeline_create(&new_ipa_config, &handle));
        TEST_ESP_OK(esp_ipa_pipeline_init(handle, &s_esp_ipa_sensor, &metadata));

        metadata.flags = 0;
        stats.flags = IPA_STATS_FLAGS_AE;
        stats.seq = seq++;
        for (int j = 0; j < ISP_AE_REGIONS; j++) {
            stats.ae_stats[j].luminance = test_data_low_light[i].ae_luma;
        }

        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
        TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_GN | IPA_METADATA_FLAGS_ET, metadata.flags & (IPA_METADATA_FLAGS_GN | IPA_METADATA_FLAGS_ET));
        TEST_ASSERT_EQUAL_INT32(test_data_low_light[i].exposure, metadata.exposure);
        TEST_ASSERT_FLOAT_WITHIN(0.001, test_data_low_light[i].gain, metadata.gain);
        TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
    }

}

static uint32_t ae_index(uint32_t x, uint32_t y)
{
    return x * ISP_AE_BLOCK_Y_NUM + y;
}

TEST_CASE("AGC luma weight and target offset", "[IPA][AGC]")
{
    const esp_ipa_config_t *base = esp_ipa_pipeline_get_config(IPA_TARGET_NAME);
    static esp_ipa_config_t cfg;
    static esp_ipa_agc_config_t agc;
    esp_ipa_pipeline_handle_t handle = NULL;
    esp_ipa_metadata_t metadata = {0};
    esp_ipa_stats_t stats;
    esp_ipa_agc_meter_luma_weight_t table;
    float offset = 0.0f;

    TEST_ASSERT_NOT_NULL(base);
    TEST_ASSERT_NOT_NULL(base->agc);
    memcpy(&cfg, base, sizeof(cfg));
    memcpy(&agc, base->agc, sizeof(agc));
    for (int i = 0; i < ISP_AE_REGIONS; i++) {
        agc.luma_weight_table[i] = 1;
    }
    agc.exposure_adjust_delay = 0;
    agc.exposure_frame_delay = 0;
    agc.gain_frame_delay = 0;
    agc.inc_gain_ratio = 1.0f;
    agc.dec_gain_ratio = 1.0f;
    agc.luma_target = 100;
    agc.luma_low = 99;
    agc.luma_high = 101;
    agc.luma_low_threshold = 0;
    agc.luma_low_regions = 0;
    agc.luma_high_threshold = 200;
    agc.luma_high_regions = 0;
    agc.meter_mode = ESP_IPA_AGC_METER_AVERAGE;
    agc.anti_flicker_mode = ESP_IPA_AGC_ANTI_FLICKER_NONE;
    agc.ac_freq = 0;
    agc.luma_pwl_enable = false;
    agc.gain_only = false;
    agc.max_gain = 0;
    cfg.agc = &agc;

    TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &s_esp_ipa_sensor, &metadata));
    TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AGC_G_METER_TARGET_OFFSET, &offset));
    TEST_ASSERT_EQUAL_FLOAT(0.0f, offset);
    TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AGC_G_METER_LUMA_WEIGHT, &table));
    for (int i = 0; i < ISP_AE_REGIONS; i++) {
        TEST_ASSERT_EQUAL_UINT8(1, table.weight[i]);
    }

    offset = 32.1f;
    TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AGC_S_METER_TARGET_OFFSET, &offset));
    TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AGC_G_METER_TARGET_OFFSET, &offset));
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 32.1f, offset);

    offset = 1000.0f;
    TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AGC_S_METER_TARGET_OFFSET, &offset));
    TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AGC_G_METER_TARGET_OFFSET, &offset));
    TEST_ASSERT_EQUAL_FLOAT(ESP_IPA_AGC_METER_TARGET_OFFSET_MAX, offset);

    offset = NAN;
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, esp_ipa_pipeline_ioctl(handle, ESP_IPA_AGC_S_METER_TARGET_OFFSET, &offset));
    TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AGC_G_METER_TARGET_OFFSET, &offset));
    TEST_ASSERT_EQUAL_FLOAT(ESP_IPA_AGC_METER_TARGET_OFFSET_MAX, offset);

    offset = 0.0f;
    TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AGC_S_METER_TARGET_OFFSET, &offset));

    memset(&stats, 0, sizeof(stats));
    stats.flags = IPA_STATS_FLAGS_AE;
    for (int i = 0; i < ISP_AE_REGIONS; i++) {
        stats.ae_stats[i].luminance = 100;
    }
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & (IPA_METADATA_FLAGS_GN | IPA_METADATA_FLAGS_ET));

    offset = 4.0f;
    TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AGC_S_METER_TARGET_OFFSET, &offset));
    for (int i = 0; i < ISP_AE_REGIONS; i++) {
        stats.ae_stats[i].luminance = 104;
    }
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & (IPA_METADATA_FLAGS_GN | IPA_METADATA_FLAGS_ET));
    for (int i = 0; i < ISP_AE_REGIONS; i++) {
        stats.ae_stats[i].luminance = 100;
    }
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
    /* 4% below the shifted hold band is taken by exposure; gain can stay 1.0 */
    TEST_ASSERT_NOT_EQUAL_HEX32(0, metadata.flags & (IPA_METADATA_FLAGS_GN | IPA_METADATA_FLAGS_ET));

    offset = 1.0f;
    TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AGC_S_METER_TARGET_OFFSET, &offset));
    for (int i = 0; i < ISP_AE_REGIONS; i++) {
        stats.ae_stats[i].luminance = 20;
    }
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_GN | IPA_METADATA_FLAGS_ET,
                            metadata.flags & (IPA_METADATA_FLAGS_GN | IPA_METADATA_FLAGS_ET));
    TEST_ASSERT_EQUAL_UINT32(s_esp_ipa_sensor.max_exposure, metadata.exposure);

    memset(table.weight, 1, sizeof(table.weight));
    table.weight[ae_index(0, 0)] = 8;
    TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AGC_S_METER_LUMA_WEIGHT, &table));
    TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AGC_G_METER_LUMA_WEIGHT, &table));
    TEST_ASSERT_EQUAL_UINT8(8, table.weight[ae_index(0, 0)]);
    for (int i = 1; i < ISP_AE_REGIONS; i++) {
        TEST_ASSERT_EQUAL_UINT8(1, table.weight[i]);
    }

    offset = 10.0f;
    TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AGC_S_METER_TARGET_OFFSET, &offset));
    TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AGC_S_RESET_METER_WEIGHT, NULL));
    TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AGC_G_METER_TARGET_OFFSET, &offset));
    TEST_ASSERT_EQUAL_FLOAT(10.0f, offset);
    TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AGC_G_METER_LUMA_WEIGHT, &table));
    for (int i = 0; i < ISP_AE_REGIONS; i++) {
        TEST_ASSERT_EQUAL_UINT8(1, table.weight[i]);
    }

    agc.luma_high_regions = ISP_AE_REGIONS;
    stats.ae_stats[ae_index(0, 0)].luminance = 250;
    for (int i = 1; i < ISP_AE_REGIONS; i++) {
        stats.ae_stats[i].luminance = 100;
    }
    memset(table.weight, 1, sizeof(table.weight));
    table.weight[ae_index(0, 0)] = 8;
    TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AGC_S_METER_LUMA_WEIGHT, &table));
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_ET, metadata.flags & IPA_METADATA_FLAGS_ET);
    TEST_ASSERT_LESS_THAN_UINT32(s_esp_ipa_sensor.cur_exposure, metadata.exposure);

    TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AGC_S_RESET_METER_WEIGHT, NULL));
    TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AGC_G_METER_LUMA_WEIGHT, &table));
    for (int i = 0; i < ISP_AE_REGIONS; i++) {
        TEST_ASSERT_EQUAL_UINT8(1, table.weight[i]);
    }

    memset(table.weight, 0, sizeof(table.weight));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, esp_ipa_pipeline_ioctl(handle, ESP_IPA_AGC_S_METER_LUMA_WEIGHT, &table));

    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
}

/*
 * esp_ipa_agc_config_t::max_gain: when > 0, clamps output gain after sensor min/max (see maxgain.txt).
 * RAM copy; very dark AE stats so AGC requests gain above the lower cap.
 */
TEST_CASE("AGC max_gain caps sensor gain", "[IPA][AGC]")
{
    const esp_ipa_config_t *base = esp_ipa_pipeline_get_config(IPA_TARGET_NAME);
    static esp_ipa_config_t cfg;
    static esp_ipa_agc_config_t agc;
    esp_ipa_pipeline_handle_t handle = NULL;
    esp_ipa_metadata_t metadata = {0};
    esp_ipa_stats_t stats = {0};

    TEST_ASSERT_NOT_NULL(base);
    TEST_ASSERT_NOT_NULL(base->agc);

    memcpy(&cfg, base, sizeof(cfg));
    memcpy(&agc, base->agc, sizeof(agc));
    agc.exposure_adjust_delay = 0;
    agc.exposure_frame_delay = 0;
    agc.gain_frame_delay = 0;
    agc.luma_low = 99;
    agc.luma_high = 101;
    agc.luma_target = 100;
    agc.luma_pwl_enable = false;
    agc.meter_mode = ESP_IPA_AGC_METER_HIGHLIGHT_PRIOR;
    cfg.agc = &agc;

    stats.flags = IPA_STATS_FLAGS_AE;
    for (int j = 0; j < ISP_AE_REGIONS; j++) {
        stats.ae_stats[j].luminance = 1;
    }

    agc.max_gain = 1.1f;
    TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &s_esp_ipa_sensor, &metadata));
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
    TEST_ASSERT_NOT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_GN);
    const float gain_lo_cap = metadata.gain;
    TEST_ASSERT_LESS_OR_EQUAL_FLOAT(1.1f, gain_lo_cap);
    TEST_ASSERT_GREATER_OR_EQUAL_FLOAT(s_esp_ipa_sensor.min_gain, gain_lo_cap);
    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));

    agc.max_gain = 2.2f;
    TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &s_esp_ipa_sensor, &metadata));
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
    TEST_ASSERT_NOT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_GN);
    const float gain_hi_cap = metadata.gain;
    TEST_ASSERT_LESS_OR_EQUAL_FLOAT(2.2f, gain_hi_cap);
    TEST_ASSERT_GREATER_OR_EQUAL_FLOAT(s_esp_ipa_sensor.min_gain, gain_hi_cap);
    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));

    TEST_ASSERT_GREATER_THAN_FLOAT(gain_lo_cap + 0.05f, gain_hi_cap);
}

/*
 * gain_only + fixed_exposure_time: init may set exposure once; process only adjusts gain.
 */
TEST_CASE("AGC gain_only mode only adjusts gain", "[IPA][AGC]")
{
    const esp_ipa_config_t *base = esp_ipa_pipeline_get_config(IPA_TARGET_NAME);
    static esp_ipa_config_t cfg;
    static esp_ipa_agc_config_t agc;
    esp_ipa_pipeline_handle_t handle = NULL;
    esp_ipa_metadata_t metadata = {0};
    esp_ipa_stats_t stats = {0};
    esp_ipa_sensor_t sensor = s_esp_ipa_sensor;
    const uint32_t fixed_exposure_time = 20000;

    TEST_ASSERT_NOT_NULL(base);
    TEST_ASSERT_NOT_NULL(base->agc);

    memcpy(&cfg, base, sizeof(cfg));
    memcpy(&agc, base->agc, sizeof(agc));
    agc.gain_only = true;
    agc.fixed_exposure_time = fixed_exposure_time;
    agc.exposure_adjust_delay = 0;
    agc.exposure_frame_delay = 0;
    agc.gain_frame_delay = 0;
    agc.inc_gain_ratio = 1.0f;
    agc.dec_gain_ratio = 1.0f;
    agc.luma_low = 99;
    agc.luma_high = 101;
    agc.luma_target = 100;
    agc.luma_pwl_enable = false;
    agc.anti_flicker_mode = ESP_IPA_AGC_ANTI_FLICKER_NONE;
    agc.ac_freq = 0;
    agc.meter_mode = ESP_IPA_AGC_METER_HIGHLIGHT_PRIOR;
    cfg.agc = &agc;

    /* Init with mismatched exposure should apply fixed_exposure_time once */
    sensor.cur_exposure = s_esp_ipa_sensor.cur_exposure;
    sensor.cur_gain = 1.0f;
    TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &sensor, &metadata));
    TEST_ASSERT_NOT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_ET);
    TEST_ASSERT_EQUAL_INT32(fixed_exposure_time, metadata.exposure);
    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));

    /* Process with exposure already at fixed_exposure_time: only gain changes */
    sensor.cur_exposure = fixed_exposure_time;
    sensor.cur_gain = 1.0f;
    stats.flags = IPA_STATS_FLAGS_AE;
    for (int j = 0; j < ISP_AE_REGIONS; j++) {
        stats.ae_stats[j].luminance = 50;
    }

    memset(&metadata, 0, sizeof(metadata));
    TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_ET);

    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    TEST_ASSERT_NOT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_GN);
    TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_ET);
    /* total_gain=2.0, target_total=4.0, exposure_gain=2.0 → gain=2.0 */
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 2.0f, metadata.gain);
    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));

    /* Bright scene with elevated gain: gain decreases, exposure stays fixed */
    sensor.cur_gain = 4.0f;
    for (int j = 0; j < ISP_AE_REGIONS; j++) {
        stats.ae_stats[j].luminance = 200;
    }
    memset(&metadata, 0, sizeof(metadata));
    TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &sensor, &metadata));
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    TEST_ASSERT_NOT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_GN);
    TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_ET);
    /* total_gain=8.0, target_total=4.0, exposure_gain=2.0 → gain=2.0 */
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 2.0f, metadata.gain);
    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
}

/*
 * slow_shutter is off when the JSON omits it. Enabling it switches FPS once
 * exposure is at the anti-flicker max and gain stays at gain_enter, ramps
 * exposure by one step after the sensor max grows, then returns to full FPS.
 */
TEST_CASE("AGC slow shutter enters, ramps exposure, and exits", "[IPA][AGC]")
{
    const esp_ipa_config_t *base = esp_ipa_pipeline_get_config(IPA_TARGET_NAME);
    static esp_ipa_config_t cfg;
    static esp_ipa_agc_config_t agc;
    esp_ipa_pipeline_handle_t handle = NULL;
    esp_ipa_metadata_t metadata = {0};
    esp_ipa_stats_t stats = {0};
    esp_ipa_sensor_t sensor = s_esp_ipa_sensor;
    const uint32_t full_max = 30000;
    const uint32_t low_max = 50000;
    const uint32_t step = 10000;
    const uint32_t low_fps = 20;

    TEST_ASSERT_NOT_NULL(base);
    TEST_ASSERT_NOT_NULL(base->agc);
    TEST_ASSERT_FALSE(base->agc->slow_shutter.enable);

    memcpy(&cfg, base, sizeof(cfg));
    memcpy(&agc, base->agc, sizeof(agc));
    agc.exposure_adjust_delay = 0;
    agc.exposure_frame_delay = 0;
    agc.gain_frame_delay = 0;
    agc.inc_gain_ratio = 0.32f;
    agc.dec_gain_ratio = 0.42f;
    agc.luma_low = 99;
    agc.luma_high = 101;
    agc.luma_target = 100;
    agc.luma_low_threshold = 0;
    agc.luma_low_regions = 0;
    agc.luma_high_threshold = 255;
    agc.luma_high_regions = 0;
    agc.luma_pwl_enable = false;
    agc.meter_mode = ESP_IPA_AGC_METER_AVERAGE;
    agc.anti_flicker_mode = ESP_IPA_AGC_ANTI_FLICKER_PART;
    agc.ac_freq = 50;
    agc.gain_only = false;
    agc.max_gain = 0;
    agc.slow_shutter.enable = true;
    agc.slow_shutter.low_fps = low_fps;
    agc.slow_shutter.gain_enter = 4.0f;
    agc.slow_shutter.gain_exit = 2.0f;
    agc.slow_shutter.debounce_frames = 2;
    cfg.agc = &agc;

    sensor.min_exposure = 24;
    sensor.step_exposure = 24;
    sensor.max_exposure = full_max;
    sensor.cur_exposure = full_max;
    sensor.full_max_exposure = full_max;
    sensor.min_gain = 1.0f;
    sensor.max_gain = 16.0f;
    sensor.cur_gain = 4.0f;
    sensor.max_fps = 30;
    sensor.cur_fps = 30;

    stats.flags = IPA_STATS_FLAGS_AE;
    for (int j = 0; j < ISP_AE_REGIONS; j++) {
        stats.ae_stats[j].luminance = 100;
    }

    /* gain_only and slow_shutter cannot be combined. */
    agc.gain_only = true;
    agc.fixed_exposure_time = full_max;
    TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &handle));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, esp_ipa_pipeline_init(handle, &sensor, &metadata));
    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
    handle = NULL;
    agc.gain_only = false;
    agc.fixed_exposure_time = 0;

    /* Direct C config: a non-positive gain_exit never becomes reachable after down-shift. */
    agc.slow_shutter.gain_exit = 0.0f;
    TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &handle));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, esp_ipa_pipeline_init(handle, &sensor, &metadata));
    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
    handle = NULL;
    agc.slow_shutter.gain_exit = -1.0f;
    TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &handle));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, esp_ipa_pipeline_init(handle, &sensor, &metadata));
    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
    handle = NULL;
    agc.slow_shutter.gain_exit = 2.0f;

    memset(&metadata, 0, sizeof(metadata));
    TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &sensor, &metadata));

    /* Frame 1: debounce count 1, no FPS request. */
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_FPS);

    /* Frame 2: debounce satisfied, request low_fps. */
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_FPS, metadata.flags & IPA_METADATA_FLAGS_FPS);
    TEST_ASSERT_EQUAL_UINT32(low_fps, metadata.fps);

    /* Low-tier VTS raises the sensor max. Exposure advances by one step on Frame 3. */
    sensor.max_exposure = low_max;
    sensor.cur_fps = low_fps;
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_ET, metadata.flags & IPA_METADATA_FLAGS_ET);
    TEST_ASSERT_EQUAL_UINT32(full_max + step, metadata.exposure);
    TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_FPS);

    /* Save state in low-FPS tier (20 FPS, 40 ms), then wake from 30 FPS mode
     * and restore before STREAMON: metadata must publish low_fps alongside ET/GN. */
    {
        esp_ipa_state_t *snap = calloc(1, sizeof(*snap));
        esp_ipa_pipeline_handle_t wake_pipe = NULL;
        esp_ipa_metadata_t wake_meta = {0};
        esp_ipa_sensor_t wake_sensor = sensor;

        TEST_ASSERT_NOT_NULL(snap);
        TEST_ESP_OK(esp_ipa_pipeline_get_state(handle, &sensor, snap));
        TEST_ASSERT_EQUAL_UINT8(1, snap->agc.slow_shutter_low);
        TEST_ASSERT_EQUAL_UINT32(full_max + step, snap->agc.applied_exposure);

        /* Sensor wakes up at 30 FPS with full-rate max_exposure (30 ms). */
        wake_sensor.cur_fps = 30;
        wake_sensor.max_fps = 30;
        wake_sensor.max_exposure = full_max;
        wake_sensor.full_max_exposure = full_max;
        wake_sensor.cur_exposure = full_max;
        wake_sensor.cur_gain = 1.0f;

        TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &wake_pipe));
        TEST_ESP_OK(esp_ipa_pipeline_init(wake_pipe, &wake_sensor, &wake_meta));
        memset(&wake_meta, 0, sizeof(wake_meta));
        TEST_ESP_OK(esp_ipa_pipeline_set_state(wake_pipe, snap, &wake_sensor, &wake_meta));
        TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_FPS | IPA_METADATA_FLAGS_ET | IPA_METADATA_FLAGS_GN,
                                wake_meta.flags & (IPA_METADATA_FLAGS_FPS | IPA_METADATA_FLAGS_ET | IPA_METADATA_FLAGS_GN));
        TEST_ASSERT_EQUAL_UINT32(low_fps, wake_meta.fps);
        TEST_ASSERT_EQUAL_UINT32(full_max + step, wake_meta.exposure);
        TEST_ASSERT_FLOAT_WITHIN(0.01f, snap->agc.prev_gain, wake_meta.gain);

        /* Reject restoring a low-FPS snapshot when the target mode cannot enter low_fps. */
        wake_sensor.max_fps = low_fps;
        wake_sensor.cur_fps = low_fps;
        TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE,
                          esp_ipa_pipeline_set_state(wake_pipe, snap, &wake_sensor, &wake_meta));

        TEST_ESP_OK(esp_ipa_pipeline_destroy(wake_pipe));
        free(snap);
    }

    /* Start at 20 FPS, 40 ms, 1.25x (geq ≈ 1.67 <= gain_exit=2.0) with stable luma.
     * Feed back applied ET/GN each frame: AGC must actively pull exposure back to
     * 30 ms with equivalent compensation gain, then emit 30 FPS exactly once.
     * Also cover the case where the first S_PARM fails (cur_fps stays 20) and
     * the retry on the next frame succeeds. */
    sensor.cur_exposure = full_max + step;
    sensor.cur_gain = 1.25f;
    uint32_t fps_switch_count = 0;
    bool fps_request_seen = false;
    bool fps_retry_tested = false;
    for (int f = 0; f < 10; f++) {
        metadata.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
        if (f == 0) {
            TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_ET | IPA_METADATA_FLAGS_GN,
                                    metadata.flags & (IPA_METADATA_FLAGS_ET | IPA_METADATA_FLAGS_GN));
            TEST_ASSERT_EQUAL_UINT32(full_max, metadata.exposure);
            TEST_ASSERT_FLOAT_WITHIN(0.02f, 1.25f * 40000.0f / 30000.0f, metadata.gain);
            TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_FPS);
        }
        if (metadata.flags & IPA_METADATA_FLAGS_ET) {
            TEST_ASSERT_LESS_OR_EQUAL_UINT32(full_max, metadata.exposure);
            sensor.cur_exposure = metadata.exposure;
        }
        if (metadata.flags & IPA_METADATA_FLAGS_GN) {
            sensor.cur_gain = metadata.gain;
        }
        if (metadata.flags & IPA_METADATA_FLAGS_FPS) {
            TEST_ASSERT_EQUAL_UINT32(sensor.max_fps, metadata.fps);
            if (!fps_request_seen) {
                /* First up-shift request: simulate ioctl failure by leaving
                 * cur_fps at low_fps. AGC must retry on the next frame. */
                fps_request_seen = true;
            } else if (!fps_retry_tested) {
                /* Retry succeeded: sensor now reports full FPS. */
                fps_retry_tested = true;
                sensor.cur_fps = metadata.fps;
                sensor.max_exposure = full_max;
                fps_switch_count++;
            }
        }
    }
    TEST_ASSERT_EQUAL_UINT32(1, fps_switch_count);
    TEST_ASSERT_TRUE(fps_retry_tested);

    /* Mirror scenario: down-shift write failure then retry succeeds.
     * Re-enter conditions: gain ≥ gain_enter and exposure near max. */
    sensor.cur_gain = 4.0f;
    sensor.cur_exposure = full_max;
    sensor.max_exposure = full_max;
    sensor.cur_fps = sensor.max_fps;
    bool down_request_seen = false;
    bool down_retry_tested = false;
    for (int f = 0; f < 12; f++) {
        metadata.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
        if (metadata.flags & IPA_METADATA_FLAGS_FPS) {
            TEST_ASSERT_EQUAL_UINT32(low_fps, metadata.fps);
            if (!down_request_seen) {
                /* First down-shift request: simulate ioctl failure. */
                down_request_seen = true;
            } else if (!down_retry_tested) {
                /* Retry succeeded: sensor now reports low FPS. */
                down_retry_tested = true;
                sensor.cur_fps = metadata.fps;
                sensor.max_exposure = low_max;
            }
        }
    }
    TEST_ASSERT_TRUE(down_retry_tested);

    /* PART mode short exposure (< 10 ms anti-flicker step) with gain at 1.0x:
     * a 4 ms -> 2 ms step must not be dropped by dedup or clamped back to 10 ms. */
    agc.dec_gain_ratio = 1.0f;
    sensor.cur_exposure = 4000;
    sensor.cur_gain = 1.0f;
    for (int j = 0; j < ISP_AE_REGIONS; j++) {
        stats.ae_stats[j].luminance = 200;
    }
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_ET, metadata.flags & IPA_METADATA_FLAGS_ET);
    TEST_ASSERT_UINT32_WITHIN(sensor.step_exposure, 2000, metadata.exposure);
    sensor.cur_exposure = metadata.exposure;
    if (metadata.flags & IPA_METADATA_FLAGS_GN) {
        sensor.cur_gain = metadata.gain;
    }

    /* Short ET (~1992 µs) is valid PART line-step; with luma back in hold and
     * geq << gain_exit, exit must not require the 10 ms AF grid floor. */
    {
        const uint32_t short_et = sensor.cur_exposure;
        bool short_up_seen = false;

        TEST_ASSERT_UINT32_WITHIN(sensor.step_exposure, 2000, short_et);
        TEST_ASSERT_TRUE(short_et < step); /* below 50 Hz AF half-period */
        sensor.cur_gain = 1.0f;
        for (int j = 0; j < ISP_AE_REGIONS; j++) {
            stats.ae_stats[j].luminance = 100;
        }
        for (int f = 0; f < 6; f++) {
            metadata.flags = 0;
            TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
            if (metadata.flags & IPA_METADATA_FLAGS_ET) {
                /* Stay near 2 ms; must not be yanked to the 10 ms AF min. */
                TEST_ASSERT_UINT32_WITHIN(sensor.step_exposure * 2, short_et, metadata.exposure);
                sensor.cur_exposure = metadata.exposure;
            }
            if (metadata.flags & IPA_METADATA_FLAGS_GN) {
                sensor.cur_gain = metadata.gain;
            }
            if (metadata.flags & IPA_METADATA_FLAGS_FPS) {
                TEST_ASSERT_EQUAL_UINT32(sensor.max_fps, metadata.fps);
                sensor.cur_fps = metadata.fps;
                sensor.max_exposure = full_max;
                short_up_seen = true;
                TEST_ASSERT_UINT32_WITHIN(sensor.step_exposure * 2, short_et, sensor.cur_exposure);
                break;
            }
        }
        TEST_ASSERT_TRUE(short_up_seen);
    }

    /* Sub-period max exposure cap (5 ms at 50 Hz):
     * 1) In FULL anti-flicker mode, 5 ms has no valid 10 ms anti-flicker grid point,
     *    so S_MAX_EXPOSURE must reject it and preserve the previous max_exposure.
     * 2) In PART mode, 5 ms is valid on sensor line steps (4992 us at 24 us step);
     *    G_MAX_EXPOSURE reflects it, and across 30 -> 20 FPS and luma changes
     *    every applied exposure remains <= 5 ms. */
    {
        uint32_t cap_5ms = 5000 / sensor.step_exposure * sensor.step_exposure; /* 4992 us */
        uint32_t read_max = 0;

        sensor.cur_fps = 30;
        sensor.max_fps = 30;
        sensor.max_exposure = full_max;
        sensor.full_max_exposure = full_max;
        sensor.cur_exposure = 10000;
        sensor.cur_gain = 1.0f;

        agc.anti_flicker_mode = ESP_IPA_AGC_ANTI_FLICKER_FULL;
        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
        TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG,
                          esp_ipa_pipeline_ioctl(handle, ESP_IPA_AGC_S_MAX_EXPOSURE, &cap_5ms));
        TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AGC_G_MAX_EXPOSURE, &read_max));
        TEST_ASSERT_EQUAL_UINT32(full_max, read_max);

        agc.anti_flicker_mode = ESP_IPA_AGC_ANTI_FLICKER_PART;
        TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AGC_S_MAX_EXPOSURE, &cap_5ms));
        TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AGC_G_MAX_EXPOSURE, &read_max));
        TEST_ASSERT_EQUAL_UINT32(cap_5ms, read_max);

        /* Sweep dark (luma=30), stable (luma=100), and bright (luma=200) across 30 -> 20 FPS. */
        const uint8_t luma_seq[] = {30, 30, 30, 30, 100, 100, 200, 200, 30, 30};
        for (size_t s = 0; s < sizeof(luma_seq) / sizeof(luma_seq[0]); s++) {
            for (int j = 0; j < ISP_AE_REGIONS; j++) {
                stats.ae_stats[j].luminance = luma_seq[s];
            }
            metadata.flags = 0;
            TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
            if (metadata.flags & IPA_METADATA_FLAGS_FPS) {
                sensor.cur_fps = metadata.fps;
                sensor.max_exposure = (metadata.fps == low_fps) ? low_max : full_max;
            }
            if (metadata.flags & IPA_METADATA_FLAGS_ET) {
                TEST_ASSERT_LESS_OR_EQUAL_UINT32(cap_5ms, metadata.exposure);
                sensor.cur_exposure = metadata.exposure;
            }
            if (metadata.flags & IPA_METADATA_FLAGS_GN) {
                sensor.cur_gain = metadata.gain;
            }
            TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AGC_G_MAX_EXPOSURE, &read_max));
            TEST_ASSERT_EQUAL_UINT32(cap_5ms, read_max);
            TEST_ASSERT_LESS_OR_EQUAL_UINT32(cap_5ms, sensor.cur_exposure);
        }
    }

    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
}

/*
 * After AGC requests 20 FPS, keep request confirmation and the settle frame.
 * A delayed ET still at 13999 µs for two frames must not upshift. Resetting
 * slow shutter on that self-notify (as a hardware FPS ioctl would) clears
 * settle and lets the second 13999 µs frame request 30 FPS. The confirm path
 * holds 20 FPS on that frame, then still holds 20 FPS when ET reads 19999 µs.
 */
TEST_CASE("AGC self FPS notify keeps settle so delayed ET cannot upshift", "[IPA][AGC]")
{
    const esp_ipa_config_t *base = esp_ipa_pipeline_get_config(IPA_TARGET_NAME);
    static esp_ipa_config_t cfg;
    static esp_ipa_agc_config_t agc;
    esp_ipa_pipeline_handle_t handle = NULL;
    esp_ipa_metadata_t metadata = {0};
    esp_ipa_stats_t stats = {0};
    esp_ipa_sensor_t sensor = s_esp_ipa_sensor;
    const uint32_t full_max = 30000;
    const uint32_t low_max = 50000;
    const uint32_t low_fps = 20;
    const uint32_t max_fps = 30;
    const uint32_t stale_et = 13999;
    const uint32_t later_et = 19999;

    TEST_ASSERT_NOT_NULL(base);
    TEST_ASSERT_NOT_NULL(base->agc);

    memcpy(&cfg, base, sizeof(cfg));
    memcpy(&agc, base->agc, sizeof(agc));
    agc.exposure_adjust_delay = 0;
    agc.exposure_frame_delay = 3;
    agc.gain_frame_delay = 0;
    agc.inc_gain_ratio = 0.32f;
    agc.dec_gain_ratio = 0.42f;
    agc.luma_low = 99;
    agc.luma_high = 101;
    agc.luma_target = 100;
    agc.luma_low_threshold = 0;
    agc.luma_low_regions = 0;
    agc.luma_high_threshold = 255;
    agc.luma_high_regions = 0;
    agc.luma_pwl_enable = false;
    agc.meter_mode = ESP_IPA_AGC_METER_AVERAGE;
    agc.anti_flicker_mode = ESP_IPA_AGC_ANTI_FLICKER_PART;
    agc.ac_freq = 50;
    agc.gain_only = false;
    agc.max_gain = 4.0f;
    agc.slow_shutter.enable = true;
    agc.slow_shutter.low_fps = low_fps;
    agc.slow_shutter.gain_enter = 4.0f;
    agc.slow_shutter.gain_exit = 2.0f;
    agc.slow_shutter.debounce_frames = 2;
    cfg.agc = &agc;

    sensor.min_exposure = 24;
    sensor.step_exposure = 24;
    sensor.max_exposure = full_max;
    sensor.cur_exposure = full_max;
    sensor.full_max_exposure = full_max;
    sensor.min_gain = 1.0f;
    sensor.max_gain = 16.0f;
    sensor.cur_gain = 4.0f;
    sensor.max_fps = max_fps;
    sensor.cur_fps = max_fps;

    stats.flags = IPA_STATS_FLAGS_AE;
    for (int j = 0; j < ISP_AE_REGIONS; j++) {
        stats.ae_stats[j].luminance = 40;
    }

    /* Bug path: reset after the AGC downshift, then two frames at 13999 µs. */
    TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &sensor, &metadata));
    {
        bool down_seen = false;

        for (int f = 0; f < 12; f++) {
            metadata.flags = 0;
            TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
            if (metadata.flags & IPA_METADATA_FLAGS_FPS) {
                TEST_ASSERT_EQUAL_UINT32(low_fps, metadata.fps);
                down_seen = true;
                break;
            }
        }
        TEST_ASSERT_TRUE(down_seen);
        TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AGC_S_RESET_SLOW_SHUTTER, NULL));
        sensor.cur_fps = low_fps;
        sensor.max_exposure = low_max;
        sensor.cur_exposure = stale_et;
        sensor.cur_gain = 4.0f;

        metadata.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
        TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_FPS);

        metadata.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
        TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_FPS, metadata.flags & IPA_METADATA_FLAGS_FPS);
        TEST_ASSERT_EQUAL_UINT32(max_fps, metadata.fps);
    }
    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
    handle = NULL;

    /* Confirm path: same delayed ET, no reset. Frame 2 stays 20 FPS; frame 3
     * reads 19999 µs and still stays 20 FPS. */
    sensor.max_exposure = full_max;
    sensor.cur_exposure = full_max;
    sensor.cur_gain = 4.0f;
    sensor.cur_fps = max_fps;
    TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &sensor, &metadata));
    {
        bool down_seen = false;

        for (int f = 0; f < 12; f++) {
            metadata.flags = 0;
            TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
            if (metadata.flags & IPA_METADATA_FLAGS_FPS) {
                TEST_ASSERT_EQUAL_UINT32(low_fps, metadata.fps);
                down_seen = true;
                break;
            }
        }
        TEST_ASSERT_TRUE(down_seen);
        sensor.cur_fps = low_fps;
        sensor.max_exposure = low_max;
        sensor.cur_exposure = stale_et;
        sensor.cur_gain = 4.0f;

        metadata.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
        TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_FPS);

        metadata.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
        TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_FPS);

        sensor.cur_exposure = later_et;
        metadata.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
        TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_FPS);

        /* Manual full-FPS switch rematches the tier on the next process. */
        TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AGC_S_RESET_SLOW_SHUTTER, NULL));
        sensor.cur_fps = max_fps;
        sensor.max_exposure = full_max;
        sensor.cur_exposure = full_max;
        sensor.cur_gain = 4.0f;
        metadata.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
        {
            esp_ipa_state_t *snap = calloc(1, sizeof(*snap));

            TEST_ASSERT_NOT_NULL(snap);
            TEST_ESP_OK(esp_ipa_pipeline_get_state(handle, &sensor, snap));
            TEST_ASSERT_EQUAL_UINT8(0, snap->agc.slow_shutter_low);
            free(snap);
        }
    }
    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
}

/*
 * A pending ESP_IPA_AGC_S_RESET_SLOW_SHUTTER must be cleared by state_set().
 * Otherwise the next process() resets ss_settle and ss_fps_requested, letting
 * a restored low-FPS tier immediately exit on the first settle frame.
 */
TEST_CASE("AGC state_set clears pending slow shutter reset", "[IPA][AGC]")
{
    const esp_ipa_config_t *base = esp_ipa_pipeline_get_config(IPA_TARGET_NAME);
    static esp_ipa_config_t cfg;
    static esp_ipa_agc_config_t agc;
    esp_ipa_pipeline_handle_t src = NULL;
    esp_ipa_pipeline_handle_t dst = NULL;
    esp_ipa_state_t *snap = NULL;
    esp_ipa_state_t *after = NULL;
    esp_ipa_metadata_t metadata = {0};
    esp_ipa_stats_t stats = {0};
    esp_ipa_sensor_t sensor = s_esp_ipa_sensor;
    const uint32_t full_max = 30000;
    const uint32_t low_max = 50000;
    const uint32_t low_fps = 20;
    const uint32_t full_fps = 30;

    TEST_ASSERT_NOT_NULL(base);
    TEST_ASSERT_NOT_NULL(base->agc);

    memcpy(&cfg, base, sizeof(cfg));
    memcpy(&agc, base->agc, sizeof(agc));
    agc.exposure_adjust_delay = 0;
    agc.exposure_frame_delay = 0;
    agc.gain_frame_delay = 0;
    agc.inc_gain_ratio = 0.32f;
    agc.dec_gain_ratio = 0.42f;
    agc.luma_low = 99;
    agc.luma_high = 101;
    agc.luma_target = 100;
    agc.luma_low_threshold = 0;
    agc.luma_low_regions = 0;
    agc.luma_high_threshold = 255;
    agc.luma_high_regions = 0;
    agc.luma_pwl_enable = false;
    agc.meter_mode = ESP_IPA_AGC_METER_AVERAGE;
    agc.anti_flicker_mode = ESP_IPA_AGC_ANTI_FLICKER_FULL;
    agc.ac_freq = 50;
    agc.gain_only = false;
    agc.max_gain = 0;
    agc.slow_shutter.enable = true;
    agc.slow_shutter.low_fps = low_fps;
    agc.slow_shutter.gain_enter = 4.0f;
    agc.slow_shutter.gain_exit = 2.0f;
    agc.slow_shutter.debounce_frames = 1;
    cfg.agc = &agc;

    sensor.min_exposure = 1000;
    sensor.step_exposure = 100;
    sensor.max_exposure = full_max;
    sensor.full_max_exposure = full_max;
    sensor.cur_exposure = full_max;
    sensor.min_gain = 1.0f;
    sensor.max_gain = 16.0f;
    sensor.cur_gain = 4.0f;
    sensor.max_fps = full_fps;
    sensor.cur_fps = full_fps;

    stats.flags = IPA_STATS_FLAGS_AE;
    for (int j = 0; j < ISP_AE_REGIONS; j++) {
        stats.ae_stats[j].luminance = 100;
    }

    TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &src));
    TEST_ESP_OK(esp_ipa_pipeline_init(src, &sensor, &metadata));

    /* Drive src into the low-FPS tier and capture a low-FPS state snapshot. */
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(src, &stats, &sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_FPS, metadata.flags & IPA_METADATA_FLAGS_FPS);
    TEST_ASSERT_EQUAL_UINT32(low_fps, metadata.fps);

    sensor.cur_fps = low_fps;
    sensor.max_exposure = low_max;
    sensor.cur_exposure = 40000;
    sensor.cur_gain = 4.0f;
    snap = calloc(1, sizeof(*snap));
    after = calloc(1, sizeof(*after));
    TEST_ASSERT_NOT_NULL(snap);
    TEST_ASSERT_NOT_NULL(after);
    TEST_ESP_OK(esp_ipa_pipeline_get_state(src, &sensor, snap));
    TEST_ASSERT_EQUAL_UINT8(1, snap->agc.slow_shutter_low);

    /* Init dst at full FPS, arm a pending reset, then restore the low-FPS state. */
    sensor.cur_fps = full_fps;
    sensor.max_exposure = full_max;
    sensor.cur_exposure = full_max;
    sensor.cur_gain = 1.0f;
    TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &dst));
    TEST_ESP_OK(esp_ipa_pipeline_init(dst, &sensor, &metadata));
    TEST_ESP_OK(esp_ipa_pipeline_ioctl(dst, ESP_IPA_AGC_S_RESET_SLOW_SHUTTER, NULL));

    memset(&metadata, 0, sizeof(metadata));
    TEST_ESP_OK(esp_ipa_pipeline_set_state(dst, snap, &sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_FPS, metadata.flags & IPA_METADATA_FLAGS_FPS);
    TEST_ASSERT_EQUAL_UINT32(low_fps, metadata.fps);

    /* First frame after restore is at low_fps with exposure/gain that would
     * immediately satisfy gain_exit (debounce_frames = 1). Settle must hold
     * for one frame instead of being cleared by the stale reset flag. */
    sensor.cur_fps = low_fps;
    sensor.max_exposure = low_max;
    sensor.cur_exposure = 20000;
    sensor.cur_gain = 1.0f;
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(dst, &stats, &sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_FPS);
    TEST_ESP_OK(esp_ipa_pipeline_get_state(dst, &sensor, after));
    TEST_ASSERT_EQUAL_UINT8(1, after->agc.slow_shutter_low);

    /* Next frame after settle completes: exit to full_fps normally. */
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(dst, &stats, &sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_FPS, metadata.flags & IPA_METADATA_FLAGS_FPS);
    TEST_ASSERT_EQUAL_UINT32(full_fps, metadata.fps);

    free(after);
    free(snap);
    TEST_ESP_OK(esp_ipa_pipeline_destroy(dst));
    TEST_ESP_OK(esp_ipa_pipeline_destroy(src));
}

/*
 * When sensor VTS timing is unknown (cur_fps == 0 with max_fps > 0), AGC must
 * hold its slow-shutter tier, avoid issuing FPS switches, and defer any
 * pending slow-shutter reset until cur_fps becomes known again.
 */
TEST_CASE("AGC slow shutter holds tier while sensor cur_fps is unknown", "[IPA][AGC]")
{
    const esp_ipa_config_t *base = esp_ipa_pipeline_get_config(IPA_TARGET_NAME);
    static esp_ipa_config_t cfg;
    static esp_ipa_agc_config_t agc;
    esp_ipa_pipeline_handle_t handle = NULL;
    esp_ipa_state_t *snap = NULL;
    esp_ipa_metadata_t metadata = {0};
    esp_ipa_stats_t stats = {0};
    esp_ipa_sensor_t sensor = s_esp_ipa_sensor;
    const uint32_t full_max = 30000;
    const uint32_t low_max = 50000;
    const uint32_t low_fps = 20;
    const uint32_t full_fps = 30;

    TEST_ASSERT_NOT_NULL(base);
    TEST_ASSERT_NOT_NULL(base->agc);

    memcpy(&cfg, base, sizeof(cfg));
    memcpy(&agc, base->agc, sizeof(agc));
    agc.exposure_adjust_delay = 0;
    agc.exposure_frame_delay = 0;
    agc.gain_frame_delay = 0;
    agc.inc_gain_ratio = 0.32f;
    agc.dec_gain_ratio = 0.42f;
    agc.luma_low = 99;
    agc.luma_high = 101;
    agc.luma_target = 100;
    agc.luma_low_threshold = 0;
    agc.luma_low_regions = 0;
    agc.luma_high_threshold = 255;
    agc.luma_high_regions = 0;
    agc.luma_pwl_enable = false;
    agc.meter_mode = ESP_IPA_AGC_METER_AVERAGE;
    agc.anti_flicker_mode = ESP_IPA_AGC_ANTI_FLICKER_FULL;
    agc.ac_freq = 50;
    agc.gain_only = false;
    agc.max_gain = 0;
    agc.slow_shutter.enable = true;
    agc.slow_shutter.low_fps = low_fps;
    agc.slow_shutter.gain_enter = 4.0f;
    agc.slow_shutter.gain_exit = 2.0f;
    agc.slow_shutter.debounce_frames = 1;
    cfg.agc = &agc;

    sensor.min_exposure = 1000;
    sensor.step_exposure = 100;
    sensor.max_exposure = full_max;
    sensor.full_max_exposure = full_max;
    sensor.cur_exposure = full_max;
    sensor.min_gain = 1.0f;
    sensor.max_gain = 16.0f;
    sensor.cur_gain = 4.0f;
    sensor.max_fps = full_fps;
    sensor.cur_fps = 0;

    stats.flags = IPA_STATS_FLAGS_AE;
    for (int j = 0; j < ISP_AE_REGIONS; j++) {
        stats.ae_stats[j].luminance = 100;
    }

    snap = calloc(1, sizeof(*snap));
    TEST_ASSERT_NOT_NULL(snap);

    TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &sensor, &metadata));

    /* Unknown cur_fps at full exposure + high gain must not request low_fps. */
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_FPS);

    /* Recover cur_fps -> enter low_fps normally. */
    sensor.cur_fps = full_fps;
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_FPS, metadata.flags & IPA_METADATA_FLAGS_FPS);
    TEST_ASSERT_EQUAL_UINT32(low_fps, metadata.fps);

    /* Confirm low_fps, then arm a slow-shutter reset while cur_fps goes unknown. */
    sensor.cur_fps = low_fps;
    sensor.max_exposure = low_max;
    sensor.cur_exposure = 40000;
    sensor.cur_gain = 4.0f;
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));

    TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AGC_S_RESET_SLOW_SHUTTER, NULL));
    sensor.cur_fps = 0;
    sensor.cur_exposure = 20000;
    sensor.cur_gain = 1.0f;
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_FPS);
    TEST_ESP_OK(esp_ipa_pipeline_get_state(handle, &sensor, snap));
    TEST_ASSERT_EQUAL_UINT8(1, snap->agc.slow_shutter_low);

    /* Once cur_fps recovers at full_fps, the deferred reset rematches to full. */
    sensor.cur_fps = full_fps;
    sensor.max_exposure = full_max;
    sensor.cur_exposure = full_max;
    sensor.cur_gain = 2.0f;
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    TEST_ESP_OK(esp_ipa_pipeline_get_state(handle, &sensor, snap));
    TEST_ASSERT_EQUAL_UINT8(0, snap->agc.slow_shutter_low);

    free(snap);
    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
}

/*
 * A min exposure that fits the low-FPS window but empties the full-rate window
 * must be rejected. Otherwise full_max_exposure would be filled with the low
 * max and gain_exit would spuriously request full FPS.
 */
TEST_CASE("AGC slow shutter rejects min above full-rate max", "[IPA][AGC]")
{
    const esp_ipa_config_t *base = esp_ipa_pipeline_get_config(IPA_TARGET_NAME);
    static esp_ipa_config_t cfg;
    static esp_ipa_agc_config_t agc;
    esp_ipa_pipeline_handle_t handle = NULL;
    esp_ipa_metadata_t metadata = {0};
    esp_ipa_stats_t stats = {0};
    esp_ipa_sensor_t sensor = s_esp_ipa_sensor;
    const uint32_t full_max = 30000;
    const uint32_t low_max = 50000;
    const uint32_t low_fps = 20;
    /* Writable: Linux dummy builds ioctl args as void * (-Werror=discarded-qualifiers). */
    uint32_t bad_min = 35000;
    /*
     * 19992 is 24 µs-aligned and below the 50 Hz PART 10 ms grid point at 20000.
     * S_MIN stores the request; G_MIN returns the AF-aligned effective floor (20000).
     * 20000 itself ceil-aligns to 20016 then to 30000 on that grid.
     */
    uint32_t ok_min = 19992;
    const uint32_t ok_min_aligned = 20000;
    uint32_t read_min = 0;

    TEST_ASSERT_NOT_NULL(base);
    TEST_ASSERT_NOT_NULL(base->agc);

    memcpy(&cfg, base, sizeof(cfg));
    memcpy(&agc, base->agc, sizeof(agc));
    agc.exposure_adjust_delay = 0;
    agc.exposure_frame_delay = 0;
    agc.gain_frame_delay = 0;
    agc.inc_gain_ratio = 0.32f;
    agc.dec_gain_ratio = 0.42f;
    agc.luma_low = 99;
    agc.luma_high = 101;
    agc.luma_target = 100;
    agc.luma_low_threshold = 0;
    agc.luma_low_regions = 0;
    agc.luma_high_threshold = 255;
    agc.luma_high_regions = 0;
    agc.luma_pwl_enable = false;
    agc.meter_mode = ESP_IPA_AGC_METER_AVERAGE;
    agc.anti_flicker_mode = ESP_IPA_AGC_ANTI_FLICKER_PART;
    agc.ac_freq = 50;
    agc.gain_only = false;
    agc.max_gain = 0;
    agc.slow_shutter.enable = true;
    agc.slow_shutter.low_fps = low_fps;
    agc.slow_shutter.gain_enter = 4.0f;
    agc.slow_shutter.gain_exit = 2.0f;
    agc.slow_shutter.debounce_frames = 2;
    cfg.agc = &agc;

    sensor.min_exposure = 24;
    sensor.step_exposure = 24;
    sensor.max_exposure = full_max;
    sensor.cur_exposure = full_max;
    sensor.full_max_exposure = full_max;
    sensor.min_gain = 1.0f;
    sensor.max_gain = 16.0f;
    sensor.cur_gain = 4.0f;
    sensor.max_fps = 30;
    sensor.cur_fps = 30;

    stats.flags = IPA_STATS_FLAGS_AE;
    for (int j = 0; j < ISP_AE_REGIONS; j++) {
        stats.ae_stats[j].luminance = 100;
    }

    TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &sensor, &metadata));

    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_FPS, metadata.flags & IPA_METADATA_FLAGS_FPS);
    TEST_ASSERT_EQUAL_UINT32(low_fps, metadata.fps);

    sensor.max_exposure = low_max;
    sensor.cur_fps = low_fps;
    sensor.cur_exposure = 40000;
    sensor.cur_gain = 1.0f;
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));

    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG,
                      esp_ipa_pipeline_ioctl(handle, ESP_IPA_AGC_S_MIN_EXPOSURE, &bad_min));
    TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AGC_G_MIN_EXPOSURE, &read_min));
    TEST_ASSERT_LESS_THAN_UINT32(bad_min, read_min);

    /* Even with geq meeting gain_exit, do not request full FPS after a rejected floor. */
    for (int f = 0; f < 4; f++) {
        metadata.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
        TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_FPS);
    }

    TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AGC_S_MIN_EXPOSURE, &ok_min));
    TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AGC_G_MIN_EXPOSURE, &read_min));
    TEST_ASSERT_EQUAL_UINT32(ok_min_aligned, read_min);

    /* Pull exposure into the full-rate window, then up-shift should be allowed. */
    sensor.cur_exposure = full_max;
    sensor.cur_gain = 1.25f;
    bool up_seen = false;
    for (int f = 0; f < 8; f++) {
        metadata.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
        if (metadata.flags & IPA_METADATA_FLAGS_ET) {
            sensor.cur_exposure = metadata.exposure;
        }
        if (metadata.flags & IPA_METADATA_FLAGS_GN) {
            sensor.cur_gain = metadata.gain;
        }
        if (metadata.flags & IPA_METADATA_FLAGS_FPS) {
            TEST_ASSERT_EQUAL_UINT32(sensor.max_fps, metadata.fps);
            up_seen = true;
            sensor.cur_fps = metadata.fps;
            sensor.max_exposure = full_max;
            break;
        }
    }
    TEST_ASSERT_TRUE(up_seen);

    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
}

/*
 * PART: an app floor that leaves both the full-rate line-step window and the
 * low-FPS AF grid non-empty must not clear full_window_valid. Otherwise
 * gain_exit never runs (e.g. 60 fps 14976–16512 vs 20 fps AF 20000–40000).
 */
TEST_CASE("AGC PART slow shutter exits when full line window below low AF min", "[IPA][AGC]")
{
    const esp_ipa_config_t *base = esp_ipa_pipeline_get_config(IPA_TARGET_NAME);
    static esp_ipa_config_t cfg;
    static esp_ipa_agc_config_t agc;
    esp_ipa_pipeline_handle_t handle = NULL;
    esp_ipa_metadata_t metadata = {0};
    esp_ipa_stats_t stats = {0};
    esp_ipa_sensor_t sensor = s_esp_ipa_sensor;
    esp_ipa_state_t *snap = NULL;
    const uint32_t full_max = 16512; /* 24 µs aligned; AF grid empty at 60 fps */
    const uint32_t low_max = 40000;
    const uint32_t low_fps = 20;
    const uint32_t max_fps = 60;
    uint32_t app_min = 14976; /* 24 µs aligned; AF-aligns to 20000 on the low tier */
    uint32_t read_min = 0;
    bool up_seen = false;

    TEST_ASSERT_NOT_NULL(base);
    TEST_ASSERT_NOT_NULL(base->agc);

    memcpy(&cfg, base, sizeof(cfg));
    memcpy(&agc, base->agc, sizeof(agc));
    agc.exposure_adjust_delay = 0;
    agc.exposure_frame_delay = 0;
    agc.gain_frame_delay = 0;
    agc.inc_gain_ratio = 0.32f;
    agc.dec_gain_ratio = 0.42f;
    agc.luma_low = 99;
    agc.luma_high = 101;
    agc.luma_target = 100;
    agc.luma_low_threshold = 0;
    agc.luma_low_regions = 0;
    agc.luma_high_threshold = 255;
    agc.luma_high_regions = 0;
    agc.luma_pwl_enable = false;
    agc.meter_mode = ESP_IPA_AGC_METER_AVERAGE;
    agc.anti_flicker_mode = ESP_IPA_AGC_ANTI_FLICKER_PART;
    agc.ac_freq = 50;
    agc.gain_only = false;
    agc.max_gain = 0;
    agc.slow_shutter.enable = true;
    agc.slow_shutter.low_fps = low_fps;
    agc.slow_shutter.gain_enter = 4.0f;
    agc.slow_shutter.gain_exit = 2.0f;
    agc.slow_shutter.debounce_frames = 2;
    cfg.agc = &agc;

    sensor.min_exposure = 24;
    sensor.step_exposure = 24;
    sensor.max_exposure = full_max;
    sensor.cur_exposure = full_max;
    sensor.full_max_exposure = full_max;
    sensor.min_gain = 1.0f;
    sensor.max_gain = 16.0f;
    sensor.cur_gain = 1.0f;
    sensor.max_fps = max_fps;
    sensor.cur_fps = max_fps;

    stats.flags = IPA_STATS_FLAGS_AE;
    for (int j = 0; j < ISP_AE_REGIONS; j++) {
        stats.ae_stats[j].luminance = 100;
    }

    TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &sensor, &metadata));
    TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AGC_S_MIN_EXPOSURE, &app_min));
    TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AGC_G_MIN_EXPOSURE, &read_min));
    TEST_ASSERT_EQUAL_UINT32(app_min, read_min);

    /* Dark + high gain: enter low FPS. */
    sensor.cur_gain = 4.0f;
    sensor.cur_exposure = full_max;
    for (int j = 0; j < ISP_AE_REGIONS; j++) {
        stats.ae_stats[j].luminance = 40;
    }
    bool down_seen = false;
    for (int f = 0; f < 8; f++) {
        metadata.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
        if (metadata.flags & IPA_METADATA_FLAGS_ET) {
            sensor.cur_exposure = metadata.exposure;
        }
        if (metadata.flags & IPA_METADATA_FLAGS_GN) {
            sensor.cur_gain = metadata.gain;
        }
        if (metadata.flags & IPA_METADATA_FLAGS_FPS) {
            TEST_ASSERT_EQUAL_UINT32(low_fps, metadata.fps);
            sensor.cur_fps = metadata.fps;
            sensor.max_exposure = low_max;
            down_seen = true;
            break;
        }
    }
    TEST_ASSERT_TRUE(down_seen);

    /* Apply the low-FPS sensor range so the current tier picks up the AF grid. */
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));

    /* Low-tier AF floor is 20000; app request stays 14976. */
    TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AGC_G_MIN_EXPOSURE, &read_min));
    TEST_ASSERT_EQUAL_UINT32(20000, read_min);

    snap = calloc(1, sizeof(*snap));
    TEST_ASSERT_NOT_NULL(snap);
    TEST_ESP_OK(esp_ipa_pipeline_get_state(handle, &sensor, snap));
    TEST_ASSERT_EQUAL_UINT8(1, snap->agc.slow_shutter_low);
    TEST_ASSERT_EQUAL_UINT32(full_max, snap->agc.full_max_exposure);

    /* Bright scene: pull into the 60 FPS line-step window, then drop luma on
     * the exit frame so AE wants more light while FPS is requested. */
    for (int j = 0; j < ISP_AE_REGIONS; j++) {
        stats.ae_stats[j].luminance = 100;
    }
    sensor.cur_exposure = 20000;
    sensor.cur_gain = 1.0f;

    bool in_full_window = false;
    for (int f = 0; f < 24 && !in_full_window; f++) {
        metadata.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
        if (metadata.flags & IPA_METADATA_FLAGS_ET) {
            TEST_ASSERT_GREATER_OR_EQUAL_UINT32(app_min, metadata.exposure);
            sensor.cur_exposure = metadata.exposure;
        }
        if (metadata.flags & IPA_METADATA_FLAGS_GN) {
            sensor.cur_gain = metadata.gain;
        }
        if (sensor.cur_exposure <= full_max) {
            in_full_window = true;
        }
        TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_FPS);
    }
    TEST_ASSERT_TRUE(in_full_window);

    /* Debounce with stable luma, then luma 80 on the frame that completes exit. */
    for (int f = 0; f < 8; f++) {
        uint8_t luma = (f + 1 >= (int)agc.slow_shutter.debounce_frames) ? 80 : 100;
        for (int j = 0; j < ISP_AE_REGIONS; j++) {
            stats.ae_stats[j].luminance = luma;
        }
        metadata.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
        if (metadata.flags & IPA_METADATA_FLAGS_FPS) {
            float prev_gain = sensor.cur_gain;
            uint32_t prev_exp = sensor.cur_exposure;

            TEST_ASSERT_EQUAL_UINT32(max_fps, metadata.fps);
            if (metadata.flags & IPA_METADATA_FLAGS_ET) {
                /* Must not replan against the low-FPS 40000 µs ceiling this frame. */
                TEST_ASSERT_LESS_OR_EQUAL_UINT32(full_max, metadata.exposure);
                TEST_ASSERT_GREATER_OR_EQUAL_UINT32(app_min, metadata.exposure);
                TEST_ASSERT_NOT_EQUAL(low_max, metadata.exposure);
                if (metadata.flags & IPA_METADATA_FLAGS_GN) {
                    /* GN tracks the clamped ET (product ≥ prior light within filter slack). */
                    float prev_light = prev_gain * (float)prev_exp;
                    float new_light = metadata.gain * (float)metadata.exposure;
                    TEST_ASSERT_TRUE(new_light + 1.0f >= prev_light * 0.85f);
                    sensor.cur_gain = metadata.gain;
                }
                sensor.cur_exposure = metadata.exposure;
            } else {
                TEST_ASSERT_LESS_OR_EQUAL_UINT32(full_max, sensor.cur_exposure);
            }
            TEST_ASSERT_GREATER_OR_EQUAL_UINT32(app_min, sensor.cur_exposure);
            sensor.cur_fps = metadata.fps;
            sensor.max_exposure = full_max;
            up_seen = true;
            break;
        }
        if (metadata.flags & IPA_METADATA_FLAGS_ET) {
            TEST_ASSERT_LESS_OR_EQUAL_UINT32(full_max, metadata.exposure);
            sensor.cur_exposure = metadata.exposure;
        }
        if (metadata.flags & IPA_METADATA_FLAGS_GN) {
            sensor.cur_gain = metadata.gain;
        }
    }
    TEST_ASSERT_TRUE(up_seen);

    /* Apply the full-FPS sensor range so the current tier drops the AF floor. */
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));

    TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AGC_G_MIN_EXPOSURE, &read_min));
    TEST_ASSERT_EQUAL_UINT32(app_min, read_min);

    free(snap);
    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
}

/*
 * PART exit: consumer write/read truncates AF floor 20000 µs to 19999 µs on a
 * 22 µs line (tline = step*1000). Membership must use that writable line, or
 * gain_exit debounce stays cleared forever while luma is in hold.
 */
TEST_CASE("AGC PART exit tolerates full_min line-step readback", "[IPA][AGC]")
{
    const esp_ipa_config_t *base = esp_ipa_pipeline_get_config(IPA_TARGET_NAME);
    static esp_ipa_config_t cfg;
    static esp_ipa_agc_config_t agc;
    esp_ipa_pipeline_handle_t handle = NULL;
    esp_ipa_metadata_t metadata = {0};
    esp_ipa_stats_t stats = {0};
    esp_ipa_sensor_t sensor = s_esp_ipa_sensor;
    const uint32_t full_max = 30000;
    const uint32_t low_max = 50000;
    const uint32_t low_fps = 20;
    const uint32_t max_fps = 30;
    /* Ceil-aligns onto the 50 Hz AF grid as full_min=20000. */
    uint32_t app_min = 17996;
    bool up_seen = false;

    TEST_ASSERT_NOT_NULL(base);
    TEST_ASSERT_NOT_NULL(base->agc);

    memcpy(&cfg, base, sizeof(cfg));
    memcpy(&agc, base->agc, sizeof(agc));
    agc.exposure_adjust_delay = 0;
    agc.exposure_frame_delay = 0;
    agc.gain_frame_delay = 0;
    agc.inc_gain_ratio = 0.32f;
    agc.dec_gain_ratio = 0.42f;
    agc.luma_low = 99;
    agc.luma_high = 101;
    agc.luma_target = 100;
    agc.luma_low_threshold = 0;
    agc.luma_low_regions = 0;
    agc.luma_high_threshold = 255;
    agc.luma_high_regions = 0;
    agc.luma_pwl_enable = false;
    agc.meter_mode = ESP_IPA_AGC_METER_AVERAGE;
    agc.anti_flicker_mode = ESP_IPA_AGC_ANTI_FLICKER_PART;
    agc.ac_freq = 50;
    agc.gain_only = false;
    agc.max_gain = 0;
    agc.slow_shutter.enable = true;
    agc.slow_shutter.low_fps = low_fps;
    agc.slow_shutter.gain_enter = 4.0f;
    agc.slow_shutter.gain_exit = 2.0f;
    agc.slow_shutter.debounce_frames = 2;
    cfg.agc = &agc;

    sensor.min_exposure = 22;
    sensor.step_exposure = 22;
    sensor.max_exposure = full_max;
    sensor.cur_exposure = full_max;
    sensor.full_max_exposure = full_max;
    sensor.min_gain = 1.0f;
    sensor.max_gain = 16.0f;
    sensor.cur_gain = 1.0f;
    sensor.max_fps = max_fps;
    sensor.cur_fps = max_fps;

    stats.flags = IPA_STATS_FLAGS_AE;
    for (int j = 0; j < ISP_AE_REGIONS; j++) {
        stats.ae_stats[j].luminance = 100;
    }

    TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &sensor, &metadata));
    TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AGC_S_MIN_EXPOSURE, &app_min));

    sensor.cur_gain = 4.0f;
    sensor.cur_exposure = full_max;
    for (int j = 0; j < ISP_AE_REGIONS; j++) {
        stats.ae_stats[j].luminance = 40;
    }
    bool down_seen = false;
    for (int f = 0; f < 8; f++) {
        metadata.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
        if (metadata.flags & IPA_METADATA_FLAGS_ET) {
            sensor.cur_exposure = metadata.exposure;
        }
        if (metadata.flags & IPA_METADATA_FLAGS_GN) {
            sensor.cur_gain = metadata.gain;
        }
        if (metadata.flags & IPA_METADATA_FLAGS_FPS) {
            TEST_ASSERT_EQUAL_UINT32(low_fps, metadata.fps);
            sensor.cur_fps = metadata.fps;
            sensor.max_exposure = low_max;
            down_seen = true;
            break;
        }
    }
    TEST_ASSERT_TRUE(down_seen);

    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));

    /* Stable luma; geq meets gain_exit. Simulate write 20000 → read 19999. */
    for (int j = 0; j < ISP_AE_REGIONS; j++) {
        stats.ae_stats[j].luminance = 100;
    }
    sensor.cur_exposure = 19999;
    sensor.cur_gain = 1.0f;

    for (int f = 0; f < 8; f++) {
        metadata.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
        if (metadata.flags & IPA_METADATA_FLAGS_ET) {
            /* Same writable line as 20000; keep the truncated readback. */
            if (metadata.exposure == 20000 || metadata.exposure == 19998) {
                sensor.cur_exposure = 19999;
            } else {
                sensor.cur_exposure = metadata.exposure;
            }
        }
        if (metadata.flags & IPA_METADATA_FLAGS_GN) {
            sensor.cur_gain = metadata.gain;
        }
        if (metadata.flags & IPA_METADATA_FLAGS_FPS) {
            TEST_ASSERT_EQUAL_UINT32(max_fps, metadata.fps);
            up_seen = true;
            break;
        }
    }
    TEST_ASSERT_TRUE(up_seen);

    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
}

/*
 * PART line-step full window (app 594–9900 clears the 50 Hz AF grid): a 17 µs
 * shortfall (577 vs full_min 594) is a different writable line, so gain_exit
 * must not finish debounce / request full FPS while readback stays at 577.
 */
TEST_CASE("AGC PART exit waits when below full_min by less than one line us", "[IPA][AGC]")
{
    const esp_ipa_config_t *base = esp_ipa_pipeline_get_config(IPA_TARGET_NAME);
    static esp_ipa_config_t cfg;
    static esp_ipa_agc_config_t agc;
    esp_ipa_pipeline_handle_t handle = NULL;
    esp_ipa_metadata_t metadata = {0};
    esp_ipa_stats_t stats = {0};
    esp_ipa_sensor_t sensor = s_esp_ipa_sensor;
    const uint32_t full_max = 9900;
    const uint32_t low_max = 40000;
    const uint32_t low_fps = 20;
    const uint32_t max_fps = 30;
    uint32_t app_min = 594;
    uint32_t app_max = 9900;
    uint32_t read_min = 0;
    bool up_seen = false;

    TEST_ASSERT_NOT_NULL(base);
    TEST_ASSERT_NOT_NULL(base->agc);

    memcpy(&cfg, base, sizeof(cfg));
    memcpy(&agc, base->agc, sizeof(agc));
    agc.exposure_adjust_delay = 0;
    agc.exposure_frame_delay = 0;
    agc.gain_frame_delay = 0;
    agc.inc_gain_ratio = 0.32f;
    agc.dec_gain_ratio = 0.42f;
    agc.luma_low = 99;
    agc.luma_high = 101;
    agc.luma_target = 100;
    agc.luma_low_threshold = 0;
    agc.luma_low_regions = 0;
    agc.luma_high_threshold = 255;
    agc.luma_high_regions = 0;
    agc.luma_pwl_enable = false;
    agc.meter_mode = ESP_IPA_AGC_METER_AVERAGE;
    agc.anti_flicker_mode = ESP_IPA_AGC_ANTI_FLICKER_PART;
    agc.ac_freq = 50;
    agc.gain_only = false;
    agc.max_gain = 0;
    agc.slow_shutter.enable = true;
    agc.slow_shutter.low_fps = low_fps;
    agc.slow_shutter.gain_enter = 4.0f;
    agc.slow_shutter.gain_exit = 2.0f;
    agc.slow_shutter.debounce_frames = 2;
    cfg.agc = &agc;

    sensor.min_exposure = 22;
    sensor.step_exposure = 22;
    sensor.max_exposure = 30000;
    sensor.cur_exposure = full_max;
    sensor.full_max_exposure = 30000;
    sensor.min_gain = 1.0f;
    sensor.max_gain = 16.0f;
    sensor.cur_gain = 1.0f;
    sensor.max_fps = max_fps;
    sensor.cur_fps = max_fps;

    stats.flags = IPA_STATS_FLAGS_AE;
    for (int j = 0; j < ISP_AE_REGIONS; j++) {
        stats.ae_stats[j].luminance = 100;
    }

    TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &sensor, &metadata));
    TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AGC_S_MAX_EXPOSURE, &app_max));
    TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AGC_S_MIN_EXPOSURE, &app_min));
    TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AGC_G_MIN_EXPOSURE, &read_min));
    TEST_ASSERT_EQUAL_UINT32(app_min, read_min);

    sensor.cur_gain = 4.0f;
    sensor.cur_exposure = full_max;
    sensor.max_exposure = full_max;
    for (int j = 0; j < ISP_AE_REGIONS; j++) {
        stats.ae_stats[j].luminance = 40;
    }
    bool down_seen = false;
    for (int f = 0; f < 8; f++) {
        metadata.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
        if (metadata.flags & IPA_METADATA_FLAGS_ET) {
            sensor.cur_exposure = metadata.exposure;
        }
        if (metadata.flags & IPA_METADATA_FLAGS_GN) {
            sensor.cur_gain = metadata.gain;
        }
        if (metadata.flags & IPA_METADATA_FLAGS_FPS) {
            TEST_ASSERT_EQUAL_UINT32(low_fps, metadata.fps);
            sensor.cur_fps = metadata.fps;
            sensor.max_exposure = low_max;
            down_seen = true;
            break;
        }
    }
    TEST_ASSERT_TRUE(down_seen);

    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));

    /* geq meets gain_exit but exposure is one writable line below full_min. */
    for (int j = 0; j < ISP_AE_REGIONS; j++) {
        stats.ae_stats[j].luminance = 100;
    }
    sensor.cur_exposure = 577;
    sensor.cur_gain = 1.0f;

    for (int f = 0; f < 6; f++) {
        metadata.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
        if (metadata.flags & IPA_METADATA_FLAGS_ET) {
            /* Stay short of full_min so membership keeps failing. */
            if (metadata.exposure >= app_min) {
                sensor.cur_exposure = 577;
            } else {
                sensor.cur_exposure = metadata.exposure;
            }
        }
        if (metadata.flags & IPA_METADATA_FLAGS_GN) {
            sensor.cur_gain = metadata.gain;
        }
        if (metadata.flags & IPA_METADATA_FLAGS_FPS) {
            up_seen = true;
            break;
        }
    }
    TEST_ASSERT_FALSE(up_seen);

    /* Crossing onto the full_min writable line must still allow exit. */
    sensor.cur_exposure = app_min;
    sensor.cur_gain = 1.0f;
    for (int f = 0; f < 6; f++) {
        metadata.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
        if (metadata.flags & IPA_METADATA_FLAGS_ET) {
            sensor.cur_exposure = metadata.exposure;
        }
        if (metadata.flags & IPA_METADATA_FLAGS_GN) {
            sensor.cur_gain = metadata.gain;
        }
        if (metadata.flags & IPA_METADATA_FLAGS_FPS) {
            TEST_ASSERT_EQUAL_UINT32(max_fps, metadata.fps);
            up_seen = true;
            break;
        }
    }
    TEST_ASSERT_TRUE(up_seen);

    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
}

static uint32_t isp_producer_exposure_readback_us(uint32_t us, uint32_t tline_ns);

/*
 * PART app window 580–9900 µs at SC2336 tline 22222 ns / step 22:
 * 580 ceils to line-step 594 (line 27, readback 599). Line-26 readback 577
 * shares a writable line with raw 580, so exit must wait for the aligned
 * floor. ET takes three frames to apply; while readback stays 577 there
 * must be no full-FPS request. After 599, debounce may up-shift.
 */
TEST_CASE("AGC PART exit waits for aligned app min line after delayed ET", "[IPA][AGC]")
{
    const esp_ipa_config_t *base = esp_ipa_pipeline_get_config(IPA_TARGET_NAME);
    static esp_ipa_config_t cfg;
    static esp_ipa_agc_config_t agc;
    esp_ipa_pipeline_handle_t handle = NULL;
    esp_ipa_metadata_t metadata = {0};
    esp_ipa_stats_t stats = {0};
    esp_ipa_sensor_t sensor = s_esp_ipa_sensor;
    const uint32_t tline_ns = 22222;
    const uint32_t full_max = 9900;
    const uint32_t low_max = 40000;
    const uint32_t low_fps = 20;
    const uint32_t max_fps = 30;
    const uint32_t et_delay = 3;
    uint32_t app_min = 580;
    uint32_t app_max = 9900;
    const uint32_t aligned_min = 594;
    const uint32_t stale_read = isp_producer_exposure_readback_us(580, tline_ns);
    const uint32_t aligned_read = isp_producer_exposure_readback_us(aligned_min, tline_ns);
    uint32_t pending_et = 0;
    uint32_t pending_left = 0;
    bool saw_aligned_write = false;
    bool up_seen = false;
    int frames_at_stale = 0;

    TEST_ASSERT_NOT_NULL(base);
    TEST_ASSERT_NOT_NULL(base->agc);
    TEST_ASSERT_EQUAL_UINT32(577, stale_read);
    TEST_ASSERT_EQUAL_UINT32(599, aligned_read);

    memcpy(&cfg, base, sizeof(cfg));
    memcpy(&agc, base->agc, sizeof(agc));
    agc.exposure_adjust_delay = 0;
    agc.exposure_frame_delay = et_delay;
    agc.gain_frame_delay = 0;
    agc.inc_gain_ratio = 0.32f;
    agc.dec_gain_ratio = 0.42f;
    agc.luma_low = 99;
    agc.luma_high = 101;
    agc.luma_target = 100;
    agc.luma_low_threshold = 0;
    agc.luma_low_regions = 0;
    agc.luma_high_threshold = 255;
    agc.luma_high_regions = 0;
    agc.luma_pwl_enable = false;
    agc.meter_mode = ESP_IPA_AGC_METER_AVERAGE;
    agc.anti_flicker_mode = ESP_IPA_AGC_ANTI_FLICKER_PART;
    agc.ac_freq = 50;
    agc.gain_only = false;
    agc.max_gain = 0;
    agc.slow_shutter.enable = true;
    agc.slow_shutter.low_fps = low_fps;
    agc.slow_shutter.gain_enter = 4.0f;
    agc.slow_shutter.gain_exit = 2.0f;
    agc.slow_shutter.debounce_frames = 2;
    cfg.agc = &agc;

    sensor.min_exposure = 22;
    sensor.step_exposure = 22;
    sensor.tline_ns = tline_ns;
    sensor.max_exposure = 30000;
    sensor.cur_exposure = full_max;
    sensor.full_max_exposure = 30000;
    sensor.min_gain = 1.0f;
    sensor.max_gain = 16.0f;
    sensor.cur_gain = 1.0f;
    sensor.max_fps = max_fps;
    sensor.cur_fps = max_fps;

    stats.flags = IPA_STATS_FLAGS_AE;
    for (int j = 0; j < ISP_AE_REGIONS; j++) {
        stats.ae_stats[j].luminance = 100;
    }

    TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &sensor, &metadata));
    TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AGC_S_MAX_EXPOSURE, &app_max));
    TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AGC_S_MIN_EXPOSURE, &app_min));

    sensor.cur_gain = 4.0f;
    sensor.cur_exposure = full_max;
    sensor.max_exposure = full_max;
    for (int j = 0; j < ISP_AE_REGIONS; j++) {
        stats.ae_stats[j].luminance = 40;
    }
    bool down_seen = false;
    for (int f = 0; f < 16; f++) {
        metadata.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
        if (pending_left > 0) {
            pending_left--;
            if (pending_left == 0) {
                sensor.cur_exposure = isp_producer_exposure_readback_us(pending_et, tline_ns);
            }
        }
        if (metadata.flags & IPA_METADATA_FLAGS_ET) {
            pending_et = metadata.exposure;
            pending_left = et_delay;
        }
        if (metadata.flags & IPA_METADATA_FLAGS_GN) {
            sensor.cur_gain = metadata.gain;
        }
        if (metadata.flags & IPA_METADATA_FLAGS_FPS) {
            TEST_ASSERT_EQUAL_UINT32(low_fps, metadata.fps);
            sensor.cur_fps = metadata.fps;
            sensor.max_exposure = low_max;
            down_seen = true;
            break;
        }
    }
    TEST_ASSERT_TRUE(down_seen);

    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    if (pending_left > 0) {
        pending_left--;
        if (pending_left == 0) {
            sensor.cur_exposure = isp_producer_exposure_readback_us(pending_et, tline_ns);
        }
    }
    if (metadata.flags & IPA_METADATA_FLAGS_ET) {
        pending_et = metadata.exposure;
        pending_left = et_delay;
    }

    /* geq meets gain_exit; hardware still on line 26 until delayed ET lands. */
    for (int j = 0; j < ISP_AE_REGIONS; j++) {
        stats.ae_stats[j].luminance = 100;
    }
    sensor.cur_exposure = stale_read;
    sensor.cur_gain = 1.0f;
    pending_et = 0;
    pending_left = 0;

    for (int f = 0; f < 12; f++) {
        metadata.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
        if (pending_left > 0) {
            pending_left--;
            if (pending_left == 0) {
                sensor.cur_exposure = isp_producer_exposure_readback_us(pending_et, tline_ns);
            }
        }
        if (metadata.flags & IPA_METADATA_FLAGS_ET) {
            TEST_ASSERT_GREATER_OR_EQUAL_UINT32(aligned_min, metadata.exposure);
            saw_aligned_write = true;
            pending_et = metadata.exposure;
            pending_left = et_delay;
        }
        if (metadata.flags & IPA_METADATA_FLAGS_GN) {
            sensor.cur_gain = metadata.gain;
        }
        if (sensor.cur_exposure == stale_read) {
            frames_at_stale++;
            TEST_ASSERT_FALSE(metadata.flags & IPA_METADATA_FLAGS_FPS);
        }
        if (metadata.flags & IPA_METADATA_FLAGS_FPS) {
            TEST_ASSERT_EQUAL_UINT32(aligned_read, sensor.cur_exposure);
            TEST_ASSERT_EQUAL_UINT32(max_fps, metadata.fps);
            up_seen = true;
            break;
        }
    }
    TEST_ASSERT_TRUE(saw_aligned_write);
    TEST_ASSERT_GREATER_THAN(1, frames_at_stale);
    TEST_ASSERT_TRUE(up_seen);

    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
}

/*
 * ISP producer init for a fractional-µs line (SC2336 1080p RAW8 tline 26666 ns):
 * REG_TO_US(step)=26 and sensor.tline_ns must both be filled — calloc leaves
 * tline_ns at 0 if the companion only stores the private sensor_tline_ns.
 * Write path: round(us*1000/tline); readback: line*tline/1000.
 * App floor must be the sensor-step value 8320 (not 8333): 8333 ceils to 8346
 * then to the next 60 Hz AF point 16666, so 8319 would never test the 8320 line.
 */
static uint32_t isp_producer_exposure_readback_us(uint32_t us, uint32_t tline_ns)
{
    uint32_t line;

    TEST_ASSERT_GREATER_THAN(0, tline_ns);
    line = (uint32_t)((us * 1000ULL + tline_ns / 2ULL) / tline_ns);
    return (uint32_t)((line * (uint64_t)tline_ns) / 1000ULL);
}

static void agc_part_sc2336_fractional_line_ss_setup(esp_ipa_config_t *cfg,
        esp_ipa_agc_config_t *agc, esp_ipa_sensor_t *sensor, uint32_t tline_ns)
{
    const esp_ipa_config_t *base = esp_ipa_pipeline_get_config(IPA_TARGET_NAME);
    const uint32_t full_max = 16666;
    const uint32_t max_fps = 30;

    TEST_ASSERT_NOT_NULL(base);
    TEST_ASSERT_NOT_NULL(base->agc);

    memcpy(cfg, base, sizeof(*cfg));
    memcpy(agc, base->agc, sizeof(*agc));
    agc->exposure_adjust_delay = 0;
    agc->exposure_frame_delay = 0;
    agc->gain_frame_delay = 0;
    agc->inc_gain_ratio = 0.32f;
    agc->dec_gain_ratio = 0.42f;
    agc->luma_low = 99;
    agc->luma_high = 101;
    agc->luma_target = 100;
    agc->luma_low_threshold = 0;
    agc->luma_low_regions = 0;
    agc->luma_high_threshold = 255;
    agc->luma_high_regions = 0;
    agc->luma_pwl_enable = false;
    agc->meter_mode = ESP_IPA_AGC_METER_AVERAGE;
    agc->anti_flicker_mode = ESP_IPA_AGC_ANTI_FLICKER_PART;
    agc->ac_freq = 60;
    agc->gain_only = false;
    agc->max_gain = 0;
    agc->slow_shutter.enable = true;
    agc->slow_shutter.low_fps = 15;
    agc->slow_shutter.gain_enter = 4.0f;
    agc->slow_shutter.gain_exit = 2.0f;
    agc->slow_shutter.debounce_frames = 2;
    cfg->agc = agc;

    /* Mirror esp_video_isp_pipeline: step_exposure = REG_TO_US(1) = tline/1000. */
    sensor->min_exposure = tline_ns / 1000U;
    sensor->step_exposure = tline_ns / 1000U;
    sensor->tline_ns = tline_ns;
    sensor->max_exposure = full_max;
    sensor->cur_exposure = full_max;
    sensor->full_max_exposure = full_max;
    sensor->min_gain = 1.0f;
    sensor->max_gain = 16.0f;
    sensor->cur_gain = 1.0f;
    sensor->max_fps = max_fps;
    sensor->cur_fps = max_fps;
}

TEST_CASE("AGC PART exit tolerates SC2336 8320 to 8319 readback with tline_ns", "[IPA][AGC]")
{
    static esp_ipa_config_t cfg;
    static esp_ipa_agc_config_t agc;
    esp_ipa_pipeline_handle_t handle = NULL;
    esp_ipa_metadata_t metadata = {0};
    esp_ipa_stats_t stats = {0};
    esp_ipa_sensor_t sensor = s_esp_ipa_sensor;
    const uint32_t tline_ns = 26666;
    const uint32_t low_max = 50000;
    const uint32_t low_fps = 15;
    const uint32_t max_fps = 30;
    /* Line-step floor under the 60 Hz AF point 8333 — does not ceil to 16666. */
    uint32_t app_min = 8320;
    const uint32_t write_us = 8320;
    const uint32_t read_us = isp_producer_exposure_readback_us(write_us, tline_ns);
    bool up_seen = false;
    int up_frame = -1;

    TEST_ASSERT_EQUAL_UINT32(8319, read_us);
    agc_part_sc2336_fractional_line_ss_setup(&cfg, &agc, &sensor, tline_ns);

    stats.flags = IPA_STATS_FLAGS_AE;
    for (int j = 0; j < ISP_AE_REGIONS; j++) {
        stats.ae_stats[j].luminance = 100;
    }

    TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &sensor, &metadata));
    TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AGC_S_MIN_EXPOSURE, &app_min));

    sensor.cur_gain = 4.0f;
    sensor.cur_exposure = sensor.full_max_exposure;
    for (int j = 0; j < ISP_AE_REGIONS; j++) {
        stats.ae_stats[j].luminance = 40;
    }
    bool down_seen = false;
    for (int f = 0; f < 8; f++) {
        metadata.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
        if (metadata.flags & IPA_METADATA_FLAGS_ET) {
            sensor.cur_exposure = isp_producer_exposure_readback_us(metadata.exposure, tline_ns);
        }
        if (metadata.flags & IPA_METADATA_FLAGS_GN) {
            sensor.cur_gain = metadata.gain;
        }
        if (metadata.flags & IPA_METADATA_FLAGS_FPS) {
            TEST_ASSERT_EQUAL_UINT32(low_fps, metadata.fps);
            sensor.cur_fps = metadata.fps;
            sensor.max_exposure = low_max;
            down_seen = true;
            break;
        }
    }
    TEST_ASSERT_TRUE(down_seen);

    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    if (metadata.flags & IPA_METADATA_FLAGS_ET) {
        sensor.cur_exposure = isp_producer_exposure_readback_us(metadata.exposure, tline_ns);
    }

    /* Stable luma; geq meets gain_exit. ISP write 8320 → read 8319. */
    for (int j = 0; j < ISP_AE_REGIONS; j++) {
        stats.ae_stats[j].luminance = 100;
    }
    sensor.cur_exposure = read_us;
    sensor.cur_gain = 1.0f;

    for (int f = 0; f < 8; f++) {
        metadata.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
        if (metadata.flags & IPA_METADATA_FLAGS_ET) {
            sensor.cur_exposure = isp_producer_exposure_readback_us(metadata.exposure, tline_ns);
        }
        if (metadata.flags & IPA_METADATA_FLAGS_GN) {
            sensor.cur_gain = metadata.gain;
        }
        if (metadata.flags & IPA_METADATA_FLAGS_FPS) {
            TEST_ASSERT_EQUAL_UINT32(max_fps, metadata.fps);
            up_seen = true;
            up_frame = f;
            break;
        }
    }
    TEST_ASSERT_TRUE(up_seen);
    /* debounce_frames=2 → FPS on the second satisfied frame (0-based index 1). */
    TEST_ASSERT_EQUAL_INT(1, up_frame);

    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
}

static uint32_t isp_integer_line_readback_us(uint32_t us, uint32_t step_us)
{
    uint32_t line;

    TEST_ASSERT_GREATER_THAN(0, step_us);
    line = (us + step_us / 2U) / step_us;
    return line * step_us;
}

static void agc_full_60hz_line_ss_setup(esp_ipa_config_t *cfg, esp_ipa_agc_config_t *agc,
                                        esp_ipa_sensor_t *sensor, uint32_t step_us,
                                        uint32_t full_max)
{
    const esp_ipa_config_t *base = esp_ipa_pipeline_get_config(IPA_TARGET_NAME);
    const uint32_t max_fps = 30;

    TEST_ASSERT_NOT_NULL(base);
    TEST_ASSERT_NOT_NULL(base->agc);

    memcpy(cfg, base, sizeof(*cfg));
    memcpy(agc, base->agc, sizeof(*agc));
    agc->exposure_adjust_delay = 0;
    agc->exposure_frame_delay = 0;
    agc->gain_frame_delay = 0;
    agc->inc_gain_ratio = 0.32f;
    agc->dec_gain_ratio = 0.42f;
    agc->luma_low = 99;
    agc->luma_high = 101;
    agc->luma_target = 100;
    agc->luma_low_threshold = 0;
    agc->luma_low_regions = 0;
    agc->luma_high_threshold = 255;
    agc->luma_high_regions = 0;
    agc->luma_pwl_enable = false;
    agc->meter_mode = ESP_IPA_AGC_METER_AVERAGE;
    agc->anti_flicker_mode = ESP_IPA_AGC_ANTI_FLICKER_FULL;
    agc->ac_freq = 60;
    agc->gain_only = false;
    agc->max_gain = 0;
    agc->slow_shutter.enable = true;
    agc->slow_shutter.low_fps = 20;
    agc->slow_shutter.gain_enter = 4.0f;
    agc->slow_shutter.gain_exit = 2.0f;
    agc->slow_shutter.debounce_frames = 2;
    cfg->agc = agc;

    sensor->min_exposure = step_us;
    sensor->step_exposure = step_us;
    sensor->max_exposure = full_max;
    sensor->cur_exposure = full_max;
    sensor->full_max_exposure = full_max;
    sensor->min_gain = 1.0f;
    sensor->max_gain = 16.0f;
    sensor->cur_gain = 1.0f;
    sensor->max_fps = max_fps;
    sensor->cur_fps = max_fps;
}

/*
 * FULL/60 Hz, exact 26 µs line, tline_ns left 0: AF max 8333 writes to line 321
 * and reads 8346. Nearest integer-step mapping keeps both on line 321 so
 * gain_exit can request 30 FPS on the second satisfied frame.
 */
TEST_CASE("AGC FULL exit tolerates 8333 to 8346 readback with integer 26 us step", "[IPA][AGC]")
{
    static esp_ipa_config_t cfg;
    static esp_ipa_agc_config_t agc;
    esp_ipa_pipeline_handle_t handle = NULL;
    esp_ipa_metadata_t metadata = {0};
    esp_ipa_stats_t stats = {0};
    esp_ipa_sensor_t sensor = s_esp_ipa_sensor;
    const uint32_t step_us = 26;
    const uint32_t full_max = 15002;
    const uint32_t low_max = 50000;
    const uint32_t low_fps = 20;
    const uint32_t max_fps = 30;
    const uint32_t write_us = 8333;
    const uint32_t read_us = isp_integer_line_readback_us(write_us, step_us);
    bool up_seen = false;
    int up_frame = -1;

    TEST_ASSERT_EQUAL_UINT32(8346, read_us);
    agc_full_60hz_line_ss_setup(&cfg, &agc, &sensor, step_us, full_max);
    sensor.tline_ns = 0;

    stats.flags = IPA_STATS_FLAGS_AE;
    for (int j = 0; j < ISP_AE_REGIONS; j++) {
        stats.ae_stats[j].luminance = 100;
    }

    TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &sensor, &metadata));

    sensor.cur_gain = 4.0f;
    sensor.cur_exposure = sensor.full_max_exposure;
    for (int j = 0; j < ISP_AE_REGIONS; j++) {
        stats.ae_stats[j].luminance = 40;
    }
    bool down_seen = false;
    for (int f = 0; f < 8; f++) {
        metadata.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
        if (metadata.flags & IPA_METADATA_FLAGS_ET) {
            sensor.cur_exposure = isp_integer_line_readback_us(metadata.exposure, step_us);
        }
        if (metadata.flags & IPA_METADATA_FLAGS_GN) {
            sensor.cur_gain = metadata.gain;
        }
        if (metadata.flags & IPA_METADATA_FLAGS_FPS) {
            TEST_ASSERT_EQUAL_UINT32(low_fps, metadata.fps);
            sensor.cur_fps = metadata.fps;
            sensor.max_exposure = low_max;
            down_seen = true;
            break;
        }
    }
    TEST_ASSERT_TRUE(down_seen);

    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    if (metadata.flags & IPA_METADATA_FLAGS_ET) {
        sensor.cur_exposure = isp_integer_line_readback_us(metadata.exposure, step_us);
    }

    for (int j = 0; j < ISP_AE_REGIONS; j++) {
        stats.ae_stats[j].luminance = 100;
    }
    sensor.cur_exposure = read_us;
    sensor.cur_gain = 1.0f;

    for (int f = 0; f < 8; f++) {
        metadata.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
        if (metadata.flags & IPA_METADATA_FLAGS_ET) {
            sensor.cur_exposure = isp_integer_line_readback_us(metadata.exposure, step_us);
        }
        if (metadata.flags & IPA_METADATA_FLAGS_GN) {
            sensor.cur_gain = metadata.gain;
        }
        if (metadata.flags & IPA_METADATA_FLAGS_FPS) {
            TEST_ASSERT_EQUAL_UINT32(max_fps, metadata.fps);
            up_seen = true;
            up_frame = f;
            break;
        }
    }
    TEST_ASSERT_TRUE(up_seen);
    TEST_ASSERT_EQUAL_INT(1, up_frame);

    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
}

/*
 * Fractional tline 26666 ns with tline_ns left 0: FULL 8333 writes to physical
 * line 312 and reads 8319. Nearest integer step 26 splits 321 vs 320, so
 * gain_exit must not request 30 FPS. The producer must fill tline_ns.
 */
TEST_CASE("AGC FULL exit stays down when fractional tline_ns left unset", "[IPA][AGC]")
{
    static esp_ipa_config_t cfg;
    static esp_ipa_agc_config_t agc;
    esp_ipa_pipeline_handle_t handle = NULL;
    esp_ipa_metadata_t metadata = {0};
    esp_ipa_stats_t stats = {0};
    esp_ipa_sensor_t sensor = s_esp_ipa_sensor;
    const uint32_t tline_ns = 26666;
    const uint32_t step_us = 26;
    const uint32_t full_max = 15002;
    const uint32_t low_max = 50000;
    const uint32_t low_fps = 20;
    const uint32_t write_us = 8333;
    const uint32_t read_us = isp_producer_exposure_readback_us(write_us, tline_ns);
    bool up_seen = false;

    TEST_ASSERT_EQUAL_UINT32(8319, read_us);
    agc_full_60hz_line_ss_setup(&cfg, &agc, &sensor, step_us, full_max);
    sensor.tline_ns = 0;

    stats.flags = IPA_STATS_FLAGS_AE;
    for (int j = 0; j < ISP_AE_REGIONS; j++) {
        stats.ae_stats[j].luminance = 100;
    }

    TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &sensor, &metadata));

    sensor.cur_gain = 4.0f;
    sensor.cur_exposure = sensor.full_max_exposure;
    for (int j = 0; j < ISP_AE_REGIONS; j++) {
        stats.ae_stats[j].luminance = 40;
    }
    bool down_seen = false;
    for (int f = 0; f < 8; f++) {
        metadata.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
        if (metadata.flags & IPA_METADATA_FLAGS_ET) {
            sensor.cur_exposure = isp_producer_exposure_readback_us(metadata.exposure, tline_ns);
        }
        if (metadata.flags & IPA_METADATA_FLAGS_GN) {
            sensor.cur_gain = metadata.gain;
        }
        if (metadata.flags & IPA_METADATA_FLAGS_FPS) {
            TEST_ASSERT_EQUAL_UINT32(low_fps, metadata.fps);
            sensor.cur_fps = metadata.fps;
            sensor.max_exposure = low_max;
            down_seen = true;
            break;
        }
    }
    TEST_ASSERT_TRUE(down_seen);

    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    if (metadata.flags & IPA_METADATA_FLAGS_ET) {
        sensor.cur_exposure = isp_producer_exposure_readback_us(metadata.exposure, tline_ns);
    }

    for (int j = 0; j < ISP_AE_REGIONS; j++) {
        stats.ae_stats[j].luminance = 100;
    }
    sensor.cur_exposure = read_us;
    sensor.cur_gain = 1.0f;

    for (int f = 0; f < 8; f++) {
        metadata.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
        if (metadata.flags & IPA_METADATA_FLAGS_ET) {
            sensor.cur_exposure = isp_producer_exposure_readback_us(metadata.exposure, tline_ns);
        } else {
            sensor.cur_exposure = read_us;
        }
        if (metadata.flags & IPA_METADATA_FLAGS_GN) {
            sensor.cur_gain = metadata.gain;
        }
        if (metadata.flags & IPA_METADATA_FLAGS_FPS) {
            up_seen = true;
            break;
        }
    }
    TEST_ASSERT_FALSE(up_seen);
    TEST_ASSERT_EQUAL_UINT32(read_us, sensor.cur_exposure);

    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
}

/*
 * PART with slow_shutter off: when gain is exhausted the line-step fallback
 * must still use sensor∩app headroom above the AF grid (30000 → 33000 µs).
 */
TEST_CASE("AGC PART line-step fallback uses sensor max above AF grid", "[IPA][AGC]")
{
    const esp_ipa_config_t *base = esp_ipa_pipeline_get_config(IPA_TARGET_NAME);
    static esp_ipa_config_t cfg;
    static esp_ipa_agc_config_t agc;
    esp_ipa_pipeline_handle_t handle = NULL;
    esp_ipa_metadata_t metadata = {0};
    esp_ipa_stats_t stats = {0};
    esp_ipa_sensor_t sensor = s_esp_ipa_sensor;
    const uint32_t sensor_max = 33000;
    const uint32_t grid_max = 30000;
    bool et_seen = false;

    TEST_ASSERT_NOT_NULL(base);
    TEST_ASSERT_NOT_NULL(base->agc);

    memcpy(&cfg, base, sizeof(cfg));
    memcpy(&agc, base->agc, sizeof(agc));
    agc.exposure_adjust_delay = 0;
    agc.exposure_frame_delay = 0;
    agc.gain_frame_delay = 0;
    agc.inc_gain_ratio = 1.0f;
    agc.dec_gain_ratio = 1.0f;
    agc.luma_low = 99;
    agc.luma_high = 101;
    agc.luma_target = 100;
    agc.luma_low_threshold = 0;
    agc.luma_low_regions = 0;
    agc.luma_high_threshold = 255;
    agc.luma_high_regions = 0;
    agc.luma_pwl_enable = false;
    agc.meter_mode = ESP_IPA_AGC_METER_AVERAGE;
    agc.anti_flicker_mode = ESP_IPA_AGC_ANTI_FLICKER_PART;
    agc.ac_freq = 50;
    agc.gain_only = false;
    agc.max_gain = 16.0f;
    agc.slow_shutter.enable = false;
    cfg.agc = &agc;

    sensor.min_exposure = 24;
    sensor.step_exposure = 24;
    sensor.max_exposure = sensor_max;
    sensor.full_max_exposure = sensor_max;
    sensor.cur_exposure = grid_max;
    sensor.min_gain = 1.0f;
    sensor.max_gain = 16.0f;
    sensor.cur_gain = 16.0f;
    sensor.max_fps = 30;
    sensor.cur_fps = 30;

    stats.flags = IPA_STATS_FLAGS_AE;
    for (int j = 0; j < ISP_AE_REGIONS; j++) {
        stats.ae_stats[j].luminance = 40;
    }

    TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &sensor, &metadata));

    for (int f = 0; f < 8; f++) {
        metadata.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
        if (metadata.flags & IPA_METADATA_FLAGS_ET) {
            TEST_ASSERT_GREATER_THAN_UINT32(grid_max, metadata.exposure);
            TEST_ASSERT_LESS_OR_EQUAL_UINT32(sensor_max, metadata.exposure);
            sensor.cur_exposure = metadata.exposure;
            et_seen = true;
            break;
        }
        if (metadata.flags & IPA_METADATA_FLAGS_GN) {
            sensor.cur_gain = metadata.gain;
        }
    }
    TEST_ASSERT_TRUE(et_seen);
    TEST_ASSERT_EQUAL_UINT32(sensor_max, sensor.cur_exposure);

    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
}

/*
 * S_MAX that sits less than one sensor line below cur_exposure (SC2336-like
 * 22 µs step: 1399 → 1386) must still publish ET; line-step dedup alone would
 * drop the clamp and leave exposure above the new window.
 */
TEST_CASE("AGC S_MAX sub-line clamp still publishes exposure", "[IPA][AGC]")
{
    const esp_ipa_config_t *base = esp_ipa_pipeline_get_config(IPA_TARGET_NAME);
    static esp_ipa_config_t cfg;
    static esp_ipa_agc_config_t agc;
    esp_ipa_pipeline_handle_t handle = NULL;
    esp_ipa_metadata_t metadata = {0};
    esp_ipa_stats_t stats = {0};
    esp_ipa_sensor_t sensor = s_esp_ipa_sensor;
    uint32_t new_max = 1386;
    uint32_t read_max = 0;

    TEST_ASSERT_NOT_NULL(base);
    TEST_ASSERT_NOT_NULL(base->agc);

    memcpy(&cfg, base, sizeof(cfg));
    memcpy(&agc, base->agc, sizeof(agc));
    agc.exposure_adjust_delay = 0;
    agc.exposure_frame_delay = 0;
    agc.gain_frame_delay = 0;
    agc.inc_gain_ratio = 0.32f;
    agc.dec_gain_ratio = 0.42f;
    agc.luma_low = 99;
    agc.luma_high = 101;
    agc.luma_target = 100;
    agc.luma_low_threshold = 0;
    agc.luma_low_regions = 0;
    agc.luma_high_threshold = 255;
    agc.luma_high_regions = 0;
    agc.luma_pwl_enable = false;
    agc.meter_mode = ESP_IPA_AGC_METER_AVERAGE;
    agc.anti_flicker_mode = ESP_IPA_AGC_ANTI_FLICKER_NONE;
    agc.ac_freq = 50;
    agc.gain_only = false;
    agc.max_gain = 0;
    agc.slow_shutter.enable = false;
    cfg.agc = &agc;

    sensor.min_exposure = 22;
    sensor.step_exposure = 22;
    sensor.max_exposure = 30000;
    sensor.full_max_exposure = 30000;
    sensor.cur_exposure = 1399;
    sensor.min_gain = 1.0f;
    sensor.max_gain = 16.0f;
    sensor.cur_gain = 1.0f;
    sensor.max_fps = 30;
    sensor.cur_fps = 30;

    stats.flags = IPA_STATS_FLAGS_AE;
    for (int j = 0; j < ISP_AE_REGIONS; j++) {
        stats.ae_stats[j].luminance = 100;
    }

    TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &sensor, &metadata));
    TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AGC_S_MAX_EXPOSURE, &new_max));
    TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AGC_G_MAX_EXPOSURE, &read_max));
    TEST_ASSERT_EQUAL_UINT32(new_max, read_max);
    TEST_ASSERT_TRUE(sensor.cur_exposure > read_max);
    TEST_ASSERT_TRUE((sensor.cur_exposure - new_max) < sensor.step_exposure);

    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_ET, metadata.flags & IPA_METADATA_FLAGS_ET);
    TEST_ASSERT_LESS_OR_EQUAL_UINT32(new_max, metadata.exposure);
    TEST_ASSERT_EQUAL_UINT32(new_max, metadata.exposure);

    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
}

/*
 * Rebuilding AGC via set_config while the sensor is already at low FPS must
 * keep the low tier, so a later gain_exit can still request full FPS.
 */
TEST_CASE("AGC set_config at low FPS can still exit", "[IPA][AGC]")
{
    const esp_ipa_config_t *base = esp_ipa_pipeline_get_config(IPA_TARGET_NAME);
    static esp_ipa_config_t cfg;
    static esp_ipa_agc_config_t agc;
    esp_ipa_pipeline_handle_t handle = NULL;
    esp_ipa_metadata_t metadata = {0};
    esp_ipa_stats_t stats = {0};
    esp_ipa_sensor_t sensor = s_esp_ipa_sensor;
    const uint32_t full_max = 30000;
    const uint32_t low_max = 50000;
    const uint32_t low_fps = 20;
    bool up_seen = false;

    TEST_ASSERT_NOT_NULL(base);
    TEST_ASSERT_NOT_NULL(base->agc);

    memcpy(&cfg, base, sizeof(cfg));
    memcpy(&agc, base->agc, sizeof(agc));
    agc.exposure_adjust_delay = 0;
    agc.exposure_frame_delay = 0;
    agc.gain_frame_delay = 0;
    agc.inc_gain_ratio = 0.32f;
    agc.dec_gain_ratio = 0.42f;
    agc.luma_low = 99;
    agc.luma_high = 101;
    agc.luma_target = 100;
    agc.luma_low_threshold = 0;
    agc.luma_low_regions = 0;
    agc.luma_high_threshold = 255;
    agc.luma_high_regions = 0;
    agc.luma_pwl_enable = false;
    agc.meter_mode = ESP_IPA_AGC_METER_AVERAGE;
    agc.anti_flicker_mode = ESP_IPA_AGC_ANTI_FLICKER_PART;
    agc.ac_freq = 50;
    agc.gain_only = false;
    agc.max_gain = 0;
    agc.slow_shutter.enable = true;
    agc.slow_shutter.low_fps = low_fps;
    agc.slow_shutter.gain_enter = 4.0f;
    agc.slow_shutter.gain_exit = 2.0f;
    agc.slow_shutter.debounce_frames = 2;
    cfg.agc = &agc;

    sensor.min_exposure = 24;
    sensor.step_exposure = 24;
    sensor.max_exposure = low_max;
    sensor.cur_exposure = full_max;
    sensor.full_max_exposure = full_max;
    sensor.min_gain = 1.0f;
    sensor.max_gain = 16.0f;
    sensor.cur_gain = 1.0f;
    sensor.max_fps = 30;
    sensor.cur_fps = low_fps;

    stats.flags = IPA_STATS_FLAGS_AE;
    for (int j = 0; j < ISP_AE_REGIONS; j++) {
        stats.ae_stats[j].luminance = 100;
    }

    TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &sensor, &metadata));

    /* Same module and low_fps; only the luma target changes. */
    agc.luma_target = 110;
    agc.luma_low = 109;
    agc.luma_high = 111;
    memset(&metadata, 0, sizeof(metadata));
    TEST_ESP_OK(esp_ipa_pipeline_set_config(handle, &cfg, &sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_FPS);

    for (int j = 0; j < ISP_AE_REGIONS; j++) {
        stats.ae_stats[j].luminance = 110;
    }
    for (int f = 0; f < 6; f++) {
        metadata.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
        if (metadata.flags & IPA_METADATA_FLAGS_ET) {
            TEST_ASSERT_LESS_OR_EQUAL_UINT32(full_max, metadata.exposure);
            sensor.cur_exposure = metadata.exposure;
        }
        if (metadata.flags & IPA_METADATA_FLAGS_GN) {
            sensor.cur_gain = metadata.gain;
        }
        if (metadata.flags & IPA_METADATA_FLAGS_FPS) {
            TEST_ASSERT_EQUAL_UINT32(sensor.max_fps, metadata.fps);
            sensor.cur_fps = metadata.fps;
            sensor.max_exposure = full_max;
            up_seen = true;
            break;
        }
    }
    TEST_ASSERT_TRUE(up_seen);

    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_FPS);

    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
}

/*
 * set_config may change low_fps (20 → 15) while hardware is still at 20.
 * Tier must stay LOW so low gain can still request full FPS (not stick on FULL).
 */
TEST_CASE("AGC set_config low_fps change keeps exit from orphaned rate", "[IPA][AGC]")
{
    const esp_ipa_config_t *base = esp_ipa_pipeline_get_config(IPA_TARGET_NAME);
    static esp_ipa_config_t cfg;
    static esp_ipa_agc_config_t agc;
    esp_ipa_pipeline_handle_t handle = NULL;
    esp_ipa_metadata_t metadata = {0};
    esp_ipa_stats_t stats = {0};
    esp_ipa_sensor_t sensor = s_esp_ipa_sensor;
    esp_ipa_state_t *snap = NULL;
    const uint32_t full_max = 30000;
    const uint32_t low_max = 50000;
    const uint32_t old_low_fps = 20;
    const uint32_t new_low_fps = 15;
    bool up_seen = false;

    TEST_ASSERT_NOT_NULL(base);
    TEST_ASSERT_NOT_NULL(base->agc);

    memcpy(&cfg, base, sizeof(cfg));
    memcpy(&agc, base->agc, sizeof(agc));
    agc.exposure_adjust_delay = 0;
    agc.exposure_frame_delay = 0;
    agc.gain_frame_delay = 0;
    agc.inc_gain_ratio = 0.32f;
    agc.dec_gain_ratio = 0.42f;
    agc.luma_low = 99;
    agc.luma_high = 101;
    agc.luma_target = 100;
    agc.luma_low_threshold = 0;
    agc.luma_low_regions = 0;
    agc.luma_high_threshold = 255;
    agc.luma_high_regions = 0;
    agc.luma_pwl_enable = false;
    agc.meter_mode = ESP_IPA_AGC_METER_AVERAGE;
    agc.anti_flicker_mode = ESP_IPA_AGC_ANTI_FLICKER_PART;
    agc.ac_freq = 50;
    agc.gain_only = false;
    agc.max_gain = 0;
    agc.slow_shutter.enable = true;
    agc.slow_shutter.low_fps = old_low_fps;
    agc.slow_shutter.gain_enter = 4.0f;
    agc.slow_shutter.gain_exit = 2.0f;
    agc.slow_shutter.debounce_frames = 2;
    cfg.agc = &agc;

    sensor.min_exposure = 24;
    sensor.step_exposure = 24;
    sensor.max_exposure = low_max;
    sensor.cur_exposure = full_max;
    sensor.full_max_exposure = full_max;
    sensor.min_gain = 1.0f;
    sensor.max_gain = 16.0f;
    sensor.cur_gain = 1.0f;
    sensor.max_fps = 30;
    sensor.cur_fps = old_low_fps;

    stats.flags = IPA_STATS_FLAGS_AE;
    for (int j = 0; j < ISP_AE_REGIONS; j++) {
        stats.ae_stats[j].luminance = 100;
    }

    TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &sensor, &metadata));

    snap = calloc(1, sizeof(*snap));
    TEST_ASSERT_NOT_NULL(snap);
    TEST_ESP_OK(esp_ipa_pipeline_get_state(handle, &sensor, snap));
    TEST_ASSERT_EQUAL_UINT8(1, snap->agc.slow_shutter_low);

    /* Hardware still at 20; config low_fps becomes 15. */
    agc.slow_shutter.low_fps = new_low_fps;
    memset(&metadata, 0, sizeof(metadata));
    TEST_ESP_OK(esp_ipa_pipeline_set_config(handle, &cfg, &sensor, &metadata));
    TEST_ESP_OK(esp_ipa_pipeline_get_state(handle, &sensor, snap));
    TEST_ASSERT_EQUAL_UINT8(1, snap->agc.slow_shutter_low);
    TEST_ASSERT_EQUAL_UINT32(old_low_fps, sensor.cur_fps);

    for (int f = 0; f < 6; f++) {
        metadata.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
        if (metadata.flags & IPA_METADATA_FLAGS_ET) {
            TEST_ASSERT_LESS_OR_EQUAL_UINT32(full_max, metadata.exposure);
            sensor.cur_exposure = metadata.exposure;
        }
        if (metadata.flags & IPA_METADATA_FLAGS_GN) {
            sensor.cur_gain = metadata.gain;
        }
        if (metadata.flags & IPA_METADATA_FLAGS_FPS) {
            TEST_ASSERT_EQUAL_UINT32(sensor.max_fps, metadata.fps);
            sensor.cur_fps = metadata.fps;
            sensor.max_exposure = full_max;
            up_seen = true;
            break;
        }
    }
    TEST_ASSERT_TRUE(up_seen);

    free(snap);
    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
}

/*
 * anti_flicker=none with slow_shutter must still ramp exposure by the sensor
 * line step after a FPS down-shift, not jump from full_max toward low_max.
 */
TEST_CASE("AGC slow shutter NONE ramps by sensor line step", "[IPA][AGC]")
{
    const esp_ipa_config_t *base = esp_ipa_pipeline_get_config(IPA_TARGET_NAME);
    static esp_ipa_config_t cfg;
    static esp_ipa_agc_config_t agc;
    esp_ipa_pipeline_handle_t handle = NULL;
    esp_ipa_metadata_t metadata = {0};
    esp_ipa_stats_t stats = {0};
    esp_ipa_sensor_t sensor = s_esp_ipa_sensor;
    const uint32_t full_max = 30000;
    const uint32_t low_max = 50000;
    const uint32_t line_step = 1000;
    const uint32_t low_fps = 20;

    TEST_ASSERT_NOT_NULL(base);
    TEST_ASSERT_NOT_NULL(base->agc);

    memcpy(&cfg, base, sizeof(cfg));
    memcpy(&agc, base->agc, sizeof(agc));
    agc.exposure_adjust_delay = 0;
    agc.exposure_frame_delay = 0;
    agc.gain_frame_delay = 0;
    agc.inc_gain_ratio = 0.32f;
    agc.dec_gain_ratio = 0.42f;
    agc.luma_low = 99;
    agc.luma_high = 101;
    agc.luma_target = 100;
    agc.luma_low_threshold = 0;
    agc.luma_low_regions = 0;
    agc.luma_high_threshold = 255;
    agc.luma_high_regions = 0;
    agc.luma_pwl_enable = false;
    agc.meter_mode = ESP_IPA_AGC_METER_AVERAGE;
    agc.anti_flicker_mode = ESP_IPA_AGC_ANTI_FLICKER_NONE;
    agc.ac_freq = 0;
    agc.gain_only = false;
    agc.max_gain = 0;
    agc.slow_shutter.enable = true;
    agc.slow_shutter.low_fps = low_fps;
    agc.slow_shutter.gain_enter = 4.0f;
    agc.slow_shutter.gain_exit = 2.0f;
    agc.slow_shutter.debounce_frames = 2;
    cfg.agc = &agc;

    sensor.min_exposure = line_step;
    sensor.step_exposure = line_step;
    sensor.max_exposure = full_max;
    sensor.cur_exposure = full_max;
    sensor.full_max_exposure = full_max;
    sensor.min_gain = 1.0f;
    sensor.max_gain = 16.0f;
    sensor.cur_gain = 4.0f;
    sensor.max_fps = 30;
    sensor.cur_fps = 30;

    stats.flags = IPA_STATS_FLAGS_AE;
    for (int j = 0; j < ISP_AE_REGIONS; j++) {
        stats.ae_stats[j].luminance = 100;
    }

    TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &sensor, &metadata));

    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_FPS);

    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_FPS, metadata.flags & IPA_METADATA_FLAGS_FPS);
    TEST_ASSERT_EQUAL_UINT32(low_fps, metadata.fps);

    sensor.max_exposure = low_max;
    sensor.cur_fps = low_fps;
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_ET, metadata.flags & IPA_METADATA_FLAGS_ET);
    /* One sensor line only — not a jump toward low_max (e.g. 45 ms). */
    TEST_ASSERT_EQUAL_UINT32(full_max + line_step, metadata.exposure);

    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
}

TEST_CASE("Auto sensor target control test", "[IPA]")
{
    esp_ipa_pipeline_handle_t handle = NULL;
    esp_ipa_metadata_t metadata = {0};
    const esp_ipa_config_t *ipa_config = esp_ipa_pipeline_get_config(IPA_TARGET_NAME);
    const esp_ipa_atc_config_t *atc_config = ipa_config->atc;

    TEST_ESP_OK(esp_ipa_pipeline_create(ipa_config, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &s_esp_ipa_sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_AETL, metadata.flags & IPA_METADATA_FLAGS_AETL);
    TEST_ASSERT_EQUAL_INT32(100, metadata.ae_target_level);

    for (int i = 0; i < atc_config->delay_frames + 1; i++) {
        esp_ipa_stats_t stats = {0};
        metadata.flags = 0;
        esp_ipa_set_float(handle->ipa_array[0], "etc_env_luma", 100.0 + i * atc_config->min_ae_value_step);

        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
        if (i < atc_config->delay_frames) {
            TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_AETL);
        } else {
            TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_AETL, metadata.flags & IPA_METADATA_FLAGS_AETL);
            TEST_ASSERT_NOT_EQUAL_INT32(100, metadata.ae_target_level);
        }
    }

    for (int i = 0; i < 10; i++) {
        esp_ipa_stats_t stats = {0};
        metadata.flags = 0;
        esp_ipa_set_float(handle->ipa_array[0], "etc_env_luma", 200.0);

        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
        if (i == 0) {
            TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_AETL, metadata.flags & IPA_METADATA_FLAGS_AETL);
            TEST_ASSERT_EQUAL_INT32(200, metadata.ae_target_level);
        } else {
            TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_AETL);
        }
    }

    for (int i = 0; i < 10; i++) {
        esp_ipa_stats_t stats = {0};
        metadata.flags = 0;
        esp_ipa_set_float(handle->ipa_array[0], "etc_env_luma", 300.0);

        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
        if (i == 0) {
            TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_AETL, metadata.flags & IPA_METADATA_FLAGS_AETL);
            TEST_ASSERT_EQUAL_INT32(300, metadata.ae_target_level);
        } else {
            TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_AETL);
        }
    }

    for (int i = 0; i < 10; i++) {
        esp_ipa_stats_t stats = {0};
        metadata.flags = 0;
        esp_ipa_set_float(handle->ipa_array[0], "etc_env_luma", 400.0);

        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
        TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_AETL);
    }

    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
}

TEST_CASE("IR day/night switch", "[IPA][IR]")
{
    const esp_ipa_config_t *base = esp_ipa_pipeline_get_config(IPA_TARGET_NAME);
    static esp_ipa_config_t cfg;
    static esp_ipa_ir_config_t ir;
    static esp_ipa_ir_model0_config_t model0;
    esp_ipa_pipeline_handle_t handle = NULL;
    esp_ipa_metadata_t metadata = {0};
    esp_ipa_stats_t stats = {0};
    esp_ipa_sensor_t sensor = s_esp_ipa_sensor;

    TEST_ASSERT_NOT_NULL(base);
    TEST_ASSERT_NOT_NULL(base->ir);

    memcpy(&cfg, base, sizeof(cfg));
    memcpy(&ir, base->ir, sizeof(ir));
    TEST_ASSERT_NOT_NULL(ir.model0_param);
    memcpy(&model0, ir.model0_param, sizeof(model0));
    ir.model0_param = &model0;
    model0.luma_env = "ir_env_luma";
    model0.night_ir_factor = 1.0f;
    model0.day_luma_threshold = 50.0f;
    model0.day_keep_time_us = 0;
    model0.day_switch_night_time_us = 0;
    model0.night_luma_threshold = 50.0f;
    model0.night_keep_time_us = 0;
    model0.night_switch_day_time_us = 0;
    cfg.ir = &ir;

    TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_IR, metadata.flags & IPA_METADATA_FLAGS_IR);
    TEST_ASSERT_FALSE(metadata.ir_enable);

    /* Dark luma publishes saturation, night color and the IR flag on this frame. */
    metadata.flags = 0;
    esp_ipa_set_float(handle->ipa_array[0], "ir_env_luma", 10.0f);
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_IR, metadata.flags & IPA_METADATA_FLAGS_IR);
    TEST_ASSERT_TRUE(metadata.ir_enable);
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_ST, metadata.flags & IPA_METADATA_FLAGS_ST);
    TEST_ASSERT_EQUAL_UINT32(0, metadata.saturation);
    {
        int mod_status = 1;

        TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AWB_G_STATUS, &mod_status));
        TEST_ASSERT_EQUAL_INT32(0, mod_status);
        TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_IAN_G_CT_STATUS, &mod_status));
        TEST_ASSERT_EQUAL_INT32(0, mod_status);
        TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_ACC_G_CCM_STATUS, &mod_status));
        TEST_ASSERT_EQUAL_INT32(0, mod_status);
        TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_ACC_G_SAT_STATUS, &mod_status));
        TEST_ASSERT_EQUAL_INT32(0, mod_status);
    }
    TEST_ASSERT_EQUAL_HEX32(0, memcmp(&metadata.awb, &model0.night_awb, sizeof(metadata.awb)));
    TEST_ASSERT_EQUAL_HEX32(0, memcmp(&metadata.ccm, &model0.night_ccm, sizeof(metadata.ccm)));
    TEST_ASSERT_EQUAL_FLOAT(model0.night_red_gain, metadata.red_gain);
    TEST_ASSERT_EQUAL_FLOAT(model0.night_blue_gain, metadata.blue_gain);

    /* A zero wait enters night on the next frame. The lamp-on frame already set IR. */
    metadata.flags = 0;
    metadata.ir_enable = false;
    esp_ipa_set_float(handle->ipa_array[0], "ir_env_luma", 80.0f);
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_IR);
    TEST_ASSERT_FALSE(metadata.ir_enable);

    /* The previous frame only entered night. Bright stats are not judged until this frame. */
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_IR);
    TEST_ASSERT_FALSE(metadata.ir_enable);

    /* Night: bright luma but AWB R is 0, stay in night. */
    stats.flags = IPA_STATS_FLAGS_AWB;
    stats.awb_stats[0].sum_r = 0;
    stats.awb_stats[0].sum_g = 500;
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_IR);
    TEST_ASSERT_FALSE(metadata.ir_enable);

    /* Night: bright luma but AWB G is 0, stay in night. */
    stats.awb_stats[0].sum_r = 500;
    stats.awb_stats[0].sum_g = 0;
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_IR);
    TEST_ASSERT_FALSE(metadata.ir_enable);

    /* Night: bright luma and AWB R and G are non-zero leaves night. */
    stats.awb_stats[0].sum_r = 500;
    stats.awb_stats[0].sum_g = 500;
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_IR, metadata.flags & IPA_METADATA_FLAGS_IR);
    TEST_ASSERT_FALSE(metadata.ir_enable);

    /* night_switch_day_time_us is 0: this frame only returns to day. */
    metadata.flags = 0;
    esp_ipa_set_float(handle->ipa_array[0], "ir_env_luma", 10.0f);
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_IR);
    TEST_ASSERT_FALSE(metadata.ir_enable);
    {
        int mod_status = 0;
        esp_ipa_state_t *state = calloc(1, sizeof(*state));

        TEST_ASSERT_NOT_NULL(state);
        TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AWB_G_STATUS, &mod_status));
        TEST_ASSERT_EQUAL_INT32(1, mod_status);
        TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_IAN_G_CT_STATUS, &mod_status));
        TEST_ASSERT_EQUAL_INT32(1, mod_status);
        TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_ACC_G_CCM_STATUS, &mod_status));
        TEST_ASSERT_EQUAL_INT32(1, mod_status);
        TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_ACC_G_SAT_STATUS, &mod_status));
        TEST_ASSERT_EQUAL_INT32(1, mod_status);
        TEST_ESP_OK(esp_ipa_pipeline_get_state(handle, &sensor, state));
        TEST_ASSERT_EQUAL_INT32(-1, state->acc.ccm.index);
        TEST_ASSERT_EQUAL_INT32(-1, state->ian.ct.index);
        TEST_ASSERT_EQUAL_UINT8(0, state->awb.range.valid);
        free(state);
    }

    /* day_keep_time_us is 0, so this dark frame turns the lamp on. */
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_IR, metadata.flags & IPA_METADATA_FLAGS_IR);
    TEST_ASSERT_TRUE(metadata.ir_enable);

    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
}

TEST_CASE("IR day to night transition", "[IPA][IR]")
{
    const esp_ipa_config_t *base = esp_ipa_pipeline_get_config(IPA_TARGET_NAME);
    static esp_ipa_config_t cfg;
    static esp_ipa_ir_config_t ir;
    static esp_ipa_ir_model0_config_t model0;
    esp_ipa_pipeline_handle_t handle = NULL;
    esp_ipa_metadata_t metadata = {0};
    esp_ipa_stats_t stats = {0};
    esp_ipa_sensor_t sensor = s_esp_ipa_sensor;

    TEST_ASSERT_NOT_NULL(base);
    TEST_ASSERT_NOT_NULL(base->ir);

    memcpy(&cfg, base, sizeof(cfg));
    memcpy(&ir, base->ir, sizeof(ir));
    TEST_ASSERT_NOT_NULL(ir.model0_param);
    memcpy(&model0, ir.model0_param, sizeof(model0));
    ir.model0_param = &model0;
    model0.luma_env = "ir_env_luma";
    model0.night_ir_factor = 1.0f;
    model0.day_luma_threshold = 50.0f;
    model0.day_keep_time_us = 0;
    model0.day_switch_night_time_us = 80000;
    model0.night_luma_threshold = 50.0f;
    model0.night_keep_time_us = 0;
    model0.night_switch_day_time_us = 0;
    cfg.ir = &ir;

    TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &sensor, &metadata));

    /* Bright luma stays in day. */
    esp_ipa_set_float(handle->ipa_array[0], "ir_env_luma", 80.0f);
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_IR);
    TEST_ASSERT_FALSE(metadata.ir_enable);

    /* Dark luma publishes saturation and the IR flag together. Night-leave timing has not started. */
    esp_ipa_set_float(handle->ipa_array[0], "ir_env_luma", 10.0f);
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_IR, metadata.flags & IPA_METADATA_FLAGS_IR);
    TEST_ASSERT_TRUE(metadata.ir_enable);
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_ST, metadata.flags & IPA_METADATA_FLAGS_ST);
    TEST_ASSERT_EQUAL_UINT32(0, metadata.saturation);

    /* During the wait, a bright scene does not cancel the IR flag already published. */
    esp_ipa_set_float(handle->ipa_array[0], "ir_env_luma", 80.0f);
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_IR);
    TEST_ASSERT_TRUE(metadata.ir_enable);

    usleep(model0.day_switch_night_time_us + 20000);

    /* Wait elapsed: this frame enters night and does not write the IR flag again. */
    metadata.flags = 0;
    metadata.ir_enable = false;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_IR);
    TEST_ASSERT_FALSE(metadata.ir_enable);

    /* Bright luma and AWB R and G are non-zero leaves night. */
    stats.flags = IPA_STATS_FLAGS_AWB;
    stats.awb_stats[0].sum_r = 500;
    stats.awb_stats[0].sum_g = 500;
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    TEST_ASSERT_FALSE(metadata.ir_enable);

    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
}

static void ir_led_range(esp_ipa_sensor_t *sensor)
{
    sensor->ir_led_brightness.min = 0;
    sensor->ir_led_brightness.max = 100;
    sensor->ir_led_brightness.step = 5;
    sensor->ir_led_brightness.cur = 0;
}

static void ir_prepare_lamp_model(const esp_ipa_config_t *base, esp_ipa_config_t *cfg, esp_ipa_ir_config_t *ir,
                                  esp_ipa_ir_model0_config_t *model0, const esp_ipa_ir_brightness_adjust_t *ba,
                                  uint32_t switch_us)
{
    memcpy(cfg, base, sizeof(*cfg));
    memcpy(ir, base->ir, sizeof(*ir));
    TEST_ASSERT_NOT_NULL(ir->model0_param);
    memcpy(model0, ir->model0_param, sizeof(*model0));
    ir->model0_param = model0;
    model0->luma_env = "ir_env_luma";
    model0->night_ir_factor = 1.0f;
    model0->day_luma_threshold = 50.0f;
    model0->day_keep_time_us = 0;
    model0->day_switch_night_time_us = switch_us;
    model0->night_luma_threshold = 50.0f;
    model0->night_keep_time_us = 0;
    model0->night_switch_day_time_us = 0;
    model0->ba = ba;
    cfg->ir = ir;
}

static void ir_dark_frame(esp_ipa_pipeline_handle_t handle, esp_ipa_sensor_t *sensor, esp_ipa_metadata_t *metadata)
{
    esp_ipa_stats_t stats = {0};

    metadata->flags = 0;
    esp_ipa_set_float(handle->ipa_array[0], "ir_env_luma", 10.0f);
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, sensor, metadata));
}

/* Save on src and restore onto a new pipeline with the same configuration. */
static void ir_restore_lamp_level(const esp_ipa_config_t *cfg, esp_ipa_pipeline_handle_t src,
                                  const esp_ipa_sensor_t *sensor, uint32_t level, uint8_t ir_state)
{
    esp_ipa_state_t *state = calloc(1, sizeof(*state));
    esp_ipa_pipeline_handle_t dst = NULL;
    esp_ipa_metadata_t restored = {0};
    esp_ipa_sensor_t fresh = *sensor;

    TEST_ASSERT_NOT_NULL(state);
    TEST_ESP_OK(esp_ipa_pipeline_get_state(src, sensor, state));
    TEST_ASSERT_EQUAL_UINT8(1, state->ir.ir_enable);
    TEST_ASSERT_EQUAL_UINT8(ir_state, state->ir.state);
    TEST_ASSERT_EQUAL_UINT32(level, state->ir.brightness);

    fresh.ir_led_brightness.cur = 0;
    TEST_ESP_OK(esp_ipa_pipeline_create(cfg, &dst));
    TEST_ESP_OK(esp_ipa_pipeline_init(dst, &fresh, &restored));
    memset(&restored, 0, sizeof(restored));
    TEST_ESP_OK(esp_ipa_pipeline_set_state(dst, state, &fresh, &restored));
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_IR, restored.flags & IPA_METADATA_FLAGS_IR);
    TEST_ASSERT_TRUE(restored.ir_enable);
    TEST_ASSERT_EQUAL_UINT32(level, restored.ir_brightness);

    TEST_ESP_OK(esp_ipa_pipeline_destroy(dst));
    free(state);
}

TEST_CASE("IR snapshot keeps the published lamp level", "[IPA][IR]")
{
    const esp_ipa_config_t *base = esp_ipa_pipeline_get_config(IPA_TARGET_NAME);
    static esp_ipa_config_t cfg;
    static esp_ipa_ir_config_t ir;
    static esp_ipa_ir_model0_config_t model0;
    static const esp_ipa_ir_brightness_adjust_t ba_on = {
        .enable = true,
        .start = 50,
        .factor_threshold = 40,
        .ratio_step_min = 0.1f,
        .min_limited = 5,
        .step_min_count = 5,
    };
    static const esp_ipa_ir_brightness_adjust_t ba_off = {
        .enable = false,
        .start = 50,
        .factor_threshold = 40,
        .ratio_step_min = 0.1f,
        .min_limited = 5,
        .step_min_count = 5,
    };
    esp_ipa_pipeline_handle_t handle = NULL;
    esp_ipa_metadata_t metadata = {0};
    esp_ipa_sensor_t sensor = s_esp_ipa_sensor;

    TEST_ASSERT_NOT_NULL(base);
    TEST_ASSERT_NOT_NULL(base->ir);

    /* Wait still running. 0-100 step 5, start 50 is published and restored as 50. */
    ir_prepare_lamp_model(base, &cfg, &ir, &model0, &ba_on, 1000000);
    ir_led_range(&sensor);
    TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &sensor, &metadata));
    ir_dark_frame(handle, &sensor, &metadata);
    TEST_ASSERT_TRUE(metadata.ir_enable);
    TEST_ASSERT_EQUAL_UINT32(50, metadata.ir_brightness);
    ir_restore_lamp_level(&cfg, handle, &sensor, 50, 1); /* IR_STATE_DAY_SWITCH_NIGHT */
    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));

    /* Night with brightness control off. No ratio request can fill the level, so the snapshot is the sensor maximum. */
    handle = NULL;
    memset(&metadata, 0, sizeof(metadata));
    sensor = s_esp_ipa_sensor;
    ir_prepare_lamp_model(base, &cfg, &ir, &model0, &ba_off, 0);
    ir_led_range(&sensor);
    TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &sensor, &metadata));
    ir_dark_frame(handle, &sensor, &metadata);
    TEST_ASSERT_EQUAL_UINT32(100, metadata.ir_brightness);
    metadata.flags = 0;
    metadata.ir_enable = false;
    ir_dark_frame(handle, &sensor, &metadata);
    {
        float ratio = 0.5f;
        esp_ipa_state_t *state = calloc(1, sizeof(*state));

        TEST_ASSERT_NOT_NULL(state);
        sensor.ir_led_brightness.cur = 100;
        TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG,
                          esp_ipa_pipeline_request_base(handle, &sensor, &metadata,
                                  ESP_IPA_REQ_IR_ADJUST_BRIGHTNESS_RATIO, &ratio));
        TEST_ESP_OK(esp_ipa_pipeline_get_state(handle, &sensor, state));
        TEST_ASSERT_EQUAL_UINT32(100, state->ir.brightness);
        free(state);
    }
    ir_restore_lamp_level(&cfg, handle, &sensor, 100, 2); /* IR_STATE_NIGHT */
    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));

    /* First successful ratio request replaces the level stored at lamp-on. */
    handle = NULL;
    memset(&metadata, 0, sizeof(metadata));
    sensor = s_esp_ipa_sensor;
    ir_prepare_lamp_model(base, &cfg, &ir, &model0, &ba_on, 0);
    ir_led_range(&sensor);
    TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &sensor, &metadata));
    ir_dark_frame(handle, &sensor, &metadata);
    TEST_ASSERT_EQUAL_UINT32(50, metadata.ir_brightness);
    metadata.flags = 0;
    metadata.ir_enable = false;
    ir_dark_frame(handle, &sensor, &metadata);
    {
        float ratio = 0.5f;
        esp_ipa_state_t *state = calloc(1, sizeof(*state));

        TEST_ASSERT_NOT_NULL(state);
        TEST_ESP_OK(esp_ipa_pipeline_get_state(handle, &sensor, state));
        TEST_ASSERT_EQUAL_UINT8(2, state->ir.state);
        TEST_ASSERT_EQUAL_UINT32(50, state->ir.brightness);
        free(state);

        sensor.ir_led_brightness.cur = 50;
        metadata.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_request_base(handle, &sensor, &metadata,
                    ESP_IPA_REQ_IR_ADJUST_BRIGHTNESS_RATIO, &ratio));
        TEST_ASSERT_TRUE(metadata.ir_enable);
        TEST_ASSERT_EQUAL_UINT32(25, metadata.ir_brightness);
    }
    ir_restore_lamp_level(&cfg, handle, &sensor, 25, 2); /* IR_STATE_NIGHT */
    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
}

TEST_CASE("IR missing luma does not switch", "[IPA][IR]")
{
    const esp_ipa_config_t *base = esp_ipa_pipeline_get_config(IPA_TARGET_NAME);
    static esp_ipa_config_t cfg;
    static esp_ipa_ir_config_t ir;
    static esp_ipa_ir_model0_config_t model0;
    esp_ipa_pipeline_handle_t handle = NULL;
    esp_ipa_metadata_t metadata = {0};
    esp_ipa_stats_t stats = {0};
    esp_ipa_sensor_t sensor = s_esp_ipa_sensor;

    TEST_ASSERT_NOT_NULL(base);
    TEST_ASSERT_NOT_NULL(base->ir);

    memcpy(&cfg, base, sizeof(cfg));
    memcpy(&ir, base->ir, sizeof(ir));
    TEST_ASSERT_NOT_NULL(ir.model0_param);
    memcpy(&model0, ir.model0_param, sizeof(model0));
    ir.model0_param = &model0;
    model0.luma_env = NULL;
    model0.night_ir_factor = 1.0f;
    model0.day_luma_threshold = 50.0f;
    model0.day_keep_time_us = 0;
    model0.day_switch_night_time_us = 0;
    model0.night_luma_threshold = 50.0f;
    model0.night_keep_time_us = 0;
    model0.night_switch_day_time_us = 0;
    cfg.ir = &ir;

    stats.flags = IPA_STATS_FLAGS_AE | IPA_STATS_FLAGS_AWB;
    stats.awb_stats[0].sum_r = 500;
    for (int i = 0; i < ISP_AE_REGIONS; i++) {
        stats.ae_stats[i].luminance = 10;
    }

    TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &sensor, &metadata));

    /* No luma_env: AE and AWB do not start the switch to night. */
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    TEST_ASSERT_FALSE(metadata.ir_enable);

    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
}

TEST_CASE("IR NIGHT_SWITCH_DAY snapshot keeps zero saturation", "[IPA][IR]")
{
    const esp_ipa_config_t *base = esp_ipa_pipeline_get_config(IPA_TARGET_NAME);
    static esp_ipa_config_t cfg;
    static esp_ipa_ir_config_t ir;
    static esp_ipa_ir_model0_config_t model0;
    esp_ipa_pipeline_handle_t handle = NULL;
    esp_ipa_metadata_t metadata = {0};
    esp_ipa_metadata_t restored = {0};
    esp_ipa_stats_t stats = {0};
    esp_ipa_sensor_t sensor = s_esp_ipa_sensor;
    esp_ipa_state_t *state;
    int sat_status = -1;
    int64_t start_us;

    TEST_ASSERT_NOT_NULL(base);
    TEST_ASSERT_NOT_NULL(base->ir);

    memcpy(&cfg, base, sizeof(cfg));
    memcpy(&ir, base->ir, sizeof(ir));
    TEST_ASSERT_NOT_NULL(ir.model0_param);
    memcpy(&model0, ir.model0_param, sizeof(model0));
    ir.model0_param = &model0;
    model0.luma_env = "ir_env_luma";
    model0.night_ir_factor = 1.0f;
    model0.day_luma_threshold = 50.0f;
    model0.day_keep_time_us = 200000;
    model0.day_switch_night_time_us = 500000;
    model0.night_luma_threshold = 50.0f;
    model0.night_keep_time_us = 400000;
    model0.night_switch_day_time_us = 600000;
    model0.night_red_gain = 2.5f;
    model0.night_blue_gain = 3.5f;
    model0.night_ccm.matrix[0][0] = 0.25f;
    model0.night_awb.green_min = 1;
    model0.night_awb.green_max = 2;
    cfg.ir = &ir;

    sensor.cur_saturation = 123;

    state = calloc(1, sizeof(*state));
    TEST_ASSERT_NOT_NULL(state);

    TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &sensor, &metadata));

    /* Dark long enough to finish the wait and enter the night state.
     * The IR flag was published when the wait started, not on this frame. */
    esp_ipa_set_float(handle->ipa_array[0], "ir_env_luma", 10.0f);
    start_us = esp_timer_get_time();
    do {
        metadata.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
        TEST_ESP_OK(esp_ipa_pipeline_get_state(handle, &sensor, state));
        if (state->ir.state == 2) { /* IR_STATE_NIGHT */
            break;
        }
        usleep(2000);
    } while ((esp_timer_get_time() - start_us) <
             (int64_t)model0.day_keep_time_us + model0.day_switch_night_time_us + 100000);
    TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_IR);
    TEST_ESP_OK(esp_ipa_pipeline_get_state(handle, &sensor, state));
    TEST_ASSERT_EQUAL_UINT8(1, state->ir.ir_enable);
    TEST_ASSERT_EQUAL_FLOAT(0.0f, state->agc.prev_total_gain);
    TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_ACC_G_SAT_STATUS, &sat_status));
    TEST_ASSERT_EQUAL_INT32(0, sat_status);

    /* Bright luma and AWB R and G are non-zero long enough to leave night. */
    stats.flags = IPA_STATS_FLAGS_AWB;
    stats.awb_stats[0].sum_r = 500;
    stats.awb_stats[0].sum_g = 500;
    esp_ipa_set_float(handle->ipa_array[0], "ir_env_luma", 80.0f);
    start_us = esp_timer_get_time();
    do {
        metadata.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
        if ((metadata.flags & IPA_METADATA_FLAGS_IR) && !metadata.ir_enable) {
            break;
        }
        usleep(2000);
    } while ((esp_timer_get_time() - start_us) < (int64_t)model0.night_keep_time_us + 100000);
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_IR, metadata.flags & IPA_METADATA_FLAGS_IR);
    TEST_ASSERT_FALSE(metadata.ir_enable);
    TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_ACC_G_SAT_STATUS, &sat_status));
    TEST_ASSERT_EQUAL_INT32(0, sat_status);

    TEST_ESP_OK(esp_ipa_pipeline_get_state(handle, &sensor, state));
    TEST_ASSERT_TRUE(state->modules & ESP_IPA_STATE_MOD_IR);
    TEST_ASSERT_TRUE(state->modules & ESP_IPA_STATE_MOD_ACC);
    TEST_ASSERT_EQUAL_UINT8(0, state->ir.ir_enable);
    TEST_ASSERT_EQUAL_UINT8(3, state->ir.state); /* IR_STATE_NIGHT_SWITCH_DAY */
    TEST_ASSERT_EQUAL_UINT8(0, state->acc.sat.enable);
    TEST_ASSERT_TRUE(state->modules & ESP_IPA_STATE_MOD_AGC);
    TEST_ASSERT_EQUAL_FLOAT(0.0f, state->agc.prev_total_gain);
    {
        int awb_status = 0;

        TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AWB_G_STATUS, &awb_status));
        if (base->awb && base->awb->model == ESP_IPA_AWB_MODEL_2) {
            TEST_ASSERT_EQUAL_INT32(1, awb_status);
        } else {
            TEST_ASSERT_EQUAL_INT32(0, awb_status);
        }
    }

    memset(&restored, 0, sizeof(restored));
    TEST_ESP_OK(esp_ipa_pipeline_set_state(handle, state, &sensor, &restored));
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_IR, restored.flags & IPA_METADATA_FLAGS_IR);
    TEST_ASSERT_FALSE(restored.ir_enable);
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_ST, restored.flags & IPA_METADATA_FLAGS_ST);
    TEST_ASSERT_EQUAL_UINT32(0, restored.saturation);
    TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_ACC_G_SAT_STATUS, &sat_status));
    TEST_ASSERT_EQUAL_INT32(0, sat_status);
    if (!base->awb || base->awb->model != ESP_IPA_AWB_MODEL_2) {
        int awb_status = 1;

        TEST_ASSERT_EQUAL_FLOAT(model0.night_red_gain, restored.red_gain);
        TEST_ASSERT_EQUAL_FLOAT(model0.night_blue_gain, restored.blue_gain);
        TEST_ASSERT_EQUAL_FLOAT(0.25f, restored.ccm.matrix[0][0]);
        TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_AWB, restored.flags & IPA_METADATA_FLAGS_AWB);
        TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_RG | IPA_METADATA_FLAGS_BG,
                                restored.flags & (IPA_METADATA_FLAGS_RG | IPA_METADATA_FLAGS_BG));
        TEST_ASSERT_EQUAL_UINT8(model0.night_awb.green_min, restored.awb.green_min);
        TEST_ASSERT_EQUAL_UINT8(model0.night_awb.green_max, restored.awb.green_max);
        TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AWB_G_STATUS, &awb_status));
        TEST_ASSERT_EQUAL_INT32(0, awb_status);
    }

    /* Night-to-day transition still running: saturation stays stopped. */
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_ST);
    TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_ACC_G_SAT_STATUS, &sat_status));
    TEST_ASSERT_EQUAL_INT32(0, sat_status);
    if (!base->awb || base->awb->model != ESP_IPA_AWB_MODEL_2) {
        int awb_status = 1;

        TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AWB_G_STATUS, &awb_status));
        TEST_ASSERT_EQUAL_INT32(0, awb_status);
    }

    start_us = esp_timer_get_time();
    do {
        metadata.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
        usleep(2000);
    } while ((esp_timer_get_time() - start_us) < (int64_t)model0.night_switch_day_time_us + 100000);
    /* Day is back, so saturation is running again. */
    TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_ACC_G_SAT_STATUS, &sat_status));
    TEST_ASSERT_EQUAL_INT32(1, sat_status);
    {
        int awb_status = 0;

        TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AWB_G_STATUS, &awb_status));
        TEST_ASSERT_EQUAL_INT32(1, awb_status);
    }

    /* Hold color temperature and force one table publish. ct 2000 selects JSON value 2. */
    sat_status = 0;
    TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_IAN_S_CT_STATUS, &sat_status));
    TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_ACC_S_SAT_STATUS, &sat_status));
    sat_status = 1;
    TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_ACC_S_SAT_STATUS, &sat_status));
    esp_ipa_set_int32(handle->ipa_array[0], "ct", 2000);
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_ST, metadata.flags & IPA_METADATA_FLAGS_ST);
    TEST_ASSERT_EQUAL_UINT32(2, metadata.saturation);

    free(state);
    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
}

static void ir_fill_ae(esp_ipa_stats_t *stats, uint8_t luma)
{
    stats->flags = IPA_STATS_FLAGS_AE;
    for (int i = 0; i < ISP_AE_REGIONS; i++) {
        stats->ae_stats[i].luminance = luma;
    }
}

TEST_CASE("AGC cleared anchor keeps the sensor gain below min step", "[IPA]")
{
    const esp_ipa_config_t *base = esp_ipa_pipeline_get_config(IPA_TARGET_NAME);
    static esp_ipa_config_t cfg;
    static esp_ipa_agc_config_t agc;
    esp_ipa_pipeline_handle_t handle = NULL;
    esp_ipa_metadata_t metadata = {0};
    esp_ipa_stats_t stats = {0};
    esp_ipa_sensor_t sensor = s_esp_ipa_sensor;
    esp_ipa_state_t *state;

    TEST_ASSERT_NOT_NULL(base);
    TEST_ASSERT_NOT_NULL(base->agc);
    memcpy(&cfg, base, sizeof(cfg));
    memcpy(&agc, base->agc, sizeof(agc));
    agc.min_gain_step = 2.0f;
    agc.exposure_frame_delay = 0;
    agc.gain_frame_delay = 0;
    agc.luma_pwl_enable = false;
    agc.meter_mode = ESP_IPA_AGC_METER_AVERAGE;
    agc.gain_only = true;
    agc.fixed_exposure_time = sensor.cur_exposure;
    cfg.agc = &agc;

    state = calloc(1, sizeof(*state));
    TEST_ASSERT_NOT_NULL(state);
    TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &sensor, &metadata));
    TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AGC_S_RESET_TOTAL_GAIN, NULL));

    ir_fill_ae(&stats, 49);
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_GN);
    TEST_ESP_OK(esp_ipa_pipeline_get_state(handle, &sensor, state));
    TEST_ASSERT_FLOAT_WITHIN(0.001f, sensor.cur_gain, state->agc.prev_gain);
    TEST_ASSERT_TRUE(state->agc.prev_total_gain > 0.0f);

    ir_fill_ae(&stats, 20);
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_GN, metadata.flags & IPA_METADATA_FLAGS_GN);
    TEST_ASSERT_TRUE(metadata.gain >= sensor.cur_gain + agc.min_gain_step);

    free(state);
    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
}

TEST_CASE("ADN and AEN stop survives a new pipeline", "[IPA][ADN][AEN]")
{
    const esp_ipa_config_t *base = esp_ipa_pipeline_get_config(IPA_TARGET_NAME);
    esp_ipa_pipeline_handle_t handle = NULL;
    esp_ipa_pipeline_handle_t restored_pipe = NULL;
    esp_ipa_metadata_t metadata = {0};
    esp_ipa_stats_t stats = {0};
    esp_ipa_sensor_t sensor = s_esp_ipa_sensor;
    esp_ipa_state_t *state;
    int stopped = 0;
    int adn_status = 1;
    int aen_status = 1;

    TEST_ASSERT_NOT_NULL(base);
    state = calloc(1, sizeof(*state));
    TEST_ASSERT_NOT_NULL(state);
    TEST_ESP_OK(esp_ipa_pipeline_create(base, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &sensor, &metadata));
    TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_ADN_S_STATUS, &stopped));
    TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AEN_S_STATUS, &stopped));

    sensor.cur_gain = 5.0f;
    esp_ipa_set_float(handle->ipa_array[0], "dummy_gamma_luma", 30.1f);
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & (IPA_METADATA_FLAGS_BF | IPA_METADATA_FLAGS_DM |
                            IPA_METADATA_FLAGS_SH | IPA_METADATA_FLAGS_CN | IPA_METADATA_FLAGS_GAMMA));

    TEST_ESP_OK(esp_ipa_pipeline_get_state(handle, &sensor, state));
    TEST_ASSERT_EQUAL_UINT8(0, state->adn.enable);
    TEST_ASSERT_EQUAL_UINT8(0, state->aen.enable);
    memset(&metadata, 0, sizeof(metadata));
    TEST_ESP_OK(esp_ipa_pipeline_set_state(handle, state, &sensor, &metadata));
    TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_ADN_G_STATUS, &adn_status));
    TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AEN_G_STATUS, &aen_status));
    TEST_ASSERT_EQUAL_INT(0, adn_status);
    TEST_ASSERT_EQUAL_INT(0, aen_status);

    TEST_ESP_OK(esp_ipa_pipeline_create(base, &restored_pipe));
    TEST_ESP_OK(esp_ipa_pipeline_init(restored_pipe, &sensor, &metadata));
    adn_status = 1;
    aen_status = 1;
    TEST_ESP_OK(esp_ipa_pipeline_ioctl(restored_pipe, ESP_IPA_ADN_G_STATUS, &adn_status));
    TEST_ESP_OK(esp_ipa_pipeline_ioctl(restored_pipe, ESP_IPA_AEN_G_STATUS, &aen_status));
    TEST_ASSERT_EQUAL_INT(1, adn_status);
    TEST_ASSERT_EQUAL_INT(1, aen_status);
    memset(&metadata, 0, sizeof(metadata));
    TEST_ESP_OK(esp_ipa_pipeline_set_state(restored_pipe, state, &sensor, &metadata));
    TEST_ESP_OK(esp_ipa_pipeline_ioctl(restored_pipe, ESP_IPA_ADN_G_STATUS, &adn_status));
    TEST_ESP_OK(esp_ipa_pipeline_ioctl(restored_pipe, ESP_IPA_AEN_G_STATUS, &aen_status));
    TEST_ASSERT_EQUAL_INT(0, adn_status);
    TEST_ASSERT_EQUAL_INT(0, aen_status);

    free(state);
    TEST_ESP_OK(esp_ipa_pipeline_destroy(restored_pipe));
    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
}

TEST_CASE("IR night image gamma and LSC republish", "[IPA][IR]")
{
    const esp_ipa_config_t *base = esp_ipa_pipeline_get_config(IPA_TARGET_NAME);
    static esp_ipa_config_t cfg;
    static esp_ipa_ir_config_t ir;
    static esp_ipa_ir_model0_config_t model0;
    static esp_ipa_denoising_bf_t night_bf;
    static esp_ipa_demosaic_t night_demosaic;
    static esp_ipa_gamma_t night_gamma;
    static uint32_t night_contrast;
    static const isp_lsc_gain_t night_gain[] = {{.val = 400}};
    static esp_ipa_ir_lsc_t night_lsc = {
        .disable_gain = 4.0f,
        .width = 1080,
        .height = 720,
        .gain_r = night_gain,
        .gain_gr = night_gain,
        .gain_gb = night_gain,
        .gain_b = night_gain,
        .lsc_gain_array_size = 1,
    };
    esp_ipa_pipeline_handle_t handle = NULL;
    esp_ipa_metadata_t metadata = {0};
    esp_ipa_stats_t stats = {0};
    esp_ipa_sensor_t sensor = s_esp_ipa_sensor;
    uint8_t day_gamma;
    uint32_t night_gr;
    const uint32_t gamma_flags = IPA_GAMMA_FLAGS_RED | IPA_GAMMA_FLAGS_GREEN | IPA_GAMMA_FLAGS_BLUE;

    TEST_ASSERT_NOT_NULL(base);
    TEST_ASSERT_NOT_NULL(base->ir);
    memcpy(&cfg, base, sizeof(cfg));
    memcpy(&ir, base->ir, sizeof(ir));
    TEST_ASSERT_NOT_NULL(ir.model0_param);
    memcpy(&model0, ir.model0_param, sizeof(model0));
    memset(&night_bf, 0, sizeof(night_bf));
    memset(&night_demosaic, 0, sizeof(night_demosaic));
    memset(&night_gamma, 0, sizeof(night_gamma));
    night_bf.level = 200;
    night_demosaic.gradient_ratio = 0.25f;
    night_contrast = 7;
    for (int i = 0; i < ISP_GAMMA_CURVE_POINTS_NUM; i++) {
        night_gamma.red.y[i] = 200;
        night_gamma.green.y[i] = 200;
        night_gamma.blue.y[i] = 200;
    }
    model0.night_bf = &night_bf;
    model0.night_demosaic = &night_demosaic;
    model0.night_sharpen = NULL;
    model0.night_gamma = &night_gamma;
    model0.night_contrast = &night_contrast;
    model0.night_lsc = &night_lsc;
    model0.luma_env = "ir_env_luma";
    model0.night_ir_factor = 1.0f;
    model0.day_luma_threshold = 50.0f;
    model0.day_keep_time_us = 0;
    model0.day_switch_night_time_us = 0;
    model0.night_luma_threshold = 50.0f;
    model0.night_keep_time_us = 0;
    model0.night_switch_day_time_us = 10000000;
    ir.model0_param = &model0;
    cfg.ir = &ir;

    /* 50 Hz anti-flicker steps exposure by 10 ms. 28000 us would be
     * rewritten and the snapshot gain would no longer equal cur_gain. */
    sensor.cur_exposure = 20000;
    sensor.cur_gain = 3.0f;
    TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &sensor, &metadata));
    day_gamma = metadata.gamma.red.y[0];
    TEST_ASSERT_NOT_EQUAL(200, day_gamma);
    /* Stay on the init gamma node so restore selects the cached day curve. */
    esp_ipa_set_float(handle->ipa_array[0], "dummy_gamma_luma", 10.1f);

    esp_ipa_set_float(handle->ipa_array[0], "ir_env_luma", 10.0f);
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    TEST_ASSERT_TRUE(metadata.ir_enable);
    TEST_ASSERT_EQUAL_UINT8(200, metadata.bf.level);
    TEST_ASSERT_EQUAL_HEX32(gamma_flags, metadata.gamma.flags & gamma_flags);
    TEST_ASSERT_EQUAL_UINT8(200, metadata.gamma.red.y[0]);
    TEST_ASSERT_EQUAL_UINT8(200, metadata.gamma.green.y[0]);
    TEST_ASSERT_EQUAL_UINT8(200, metadata.gamma.blue.y[0]);
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_LSC, metadata.flags & IPA_METADATA_FLAGS_LSC);
    TEST_ASSERT_TRUE(metadata.lsc.enable);
    TEST_ASSERT_EQUAL_PTR(night_gain, metadata.lsc.gain_gr);
    night_gr = metadata.lsc.gain_gr[0].val;
    TEST_ASSERT_EQUAL_UINT32(400, night_gr);
    {
        esp_ipa_state_t *state = calloc(1, sizeof(*state));
        esp_ipa_pipeline_handle_t restored_pipe = NULL;
        esp_ipa_metadata_t restored = {0};

        TEST_ASSERT_NOT_NULL(state);
        TEST_ESP_OK(esp_ipa_pipeline_get_state(handle, &sensor, state));
        TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &restored_pipe));
        TEST_ESP_OK(esp_ipa_pipeline_init(restored_pipe, &sensor, &restored));
        memset(&restored, 0, sizeof(restored));
        TEST_ESP_OK(esp_ipa_pipeline_set_state(restored_pipe, state, &sensor, &restored));
        TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_LSC, restored.flags & IPA_METADATA_FLAGS_LSC);
        TEST_ASSERT_TRUE(restored.lsc.enable);
        TEST_ASSERT_NOT_NULL(restored.lsc.gain_gr);
        TEST_ASSERT_EQUAL_UINT32(night_gr, restored.lsc.gain_gr[0].val);
        TEST_ESP_OK(esp_ipa_pipeline_destroy(restored_pipe));
        /* Same handle: ACC restores the day table, then IR writes the night table again. */
        memset(&restored, 0, sizeof(restored));
        TEST_ESP_OK(esp_ipa_pipeline_set_state(handle, state, &sensor, &restored));
        TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_LSC, restored.flags & IPA_METADATA_FLAGS_LSC);
        TEST_ASSERT_TRUE(restored.lsc.enable);
        TEST_ASSERT_EQUAL_UINT32(night_gr, restored.lsc.gain_gr[0].val);
        free(state);
    }

    /* No AE stats, so AGC does not set GN. LSC uses sensor.cur_gain. */
    sensor.cur_gain = 5.0f;
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    TEST_ASSERT_TRUE(metadata.ir_enable);
    TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_GN);
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_LSC, metadata.flags & IPA_METADATA_FLAGS_LSC);
    TEST_ASSERT_FALSE(metadata.lsc.enable);
    {
        esp_ipa_state_t *state = calloc(1, sizeof(*state));
        esp_ipa_pipeline_handle_t restored_pipe = NULL;
        esp_ipa_metadata_t restored = {0};
        esp_ipa_sensor_t other = sensor;

        TEST_ASSERT_NOT_NULL(state);
        TEST_ESP_OK(esp_ipa_pipeline_get_state(handle, &sensor, state));
        /* This pipeline was initialized at gain 3. Poking cur_gain does not
         * change the snapshot gain AGC will publish. */
        TEST_ASSERT_EQUAL_FLOAT(3.0f, state->agc.prev_gain);
        other.cur_gain = 1.0f;
        TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &restored_pipe));
        TEST_ESP_OK(esp_ipa_pipeline_init(restored_pipe, &other, &restored));
        memset(&restored, 0, sizeof(restored));
        TEST_ESP_OK(esp_ipa_pipeline_set_state(restored_pipe, state, &other, &restored));
        TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_GN, restored.flags & IPA_METADATA_FLAGS_GN);
        TEST_ASSERT_EQUAL_FLOAT(3.0f, restored.gain);
        TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_LSC, restored.flags & IPA_METADATA_FLAGS_LSC);
        TEST_ASSERT_TRUE(restored.lsc.enable);
        TEST_ASSERT_EQUAL_UINT32(night_gr, restored.lsc.gain_gr[0].val);
        TEST_ESP_OK(esp_ipa_pipeline_destroy(restored_pipe));
        free(state);
    }
    {
        esp_ipa_pipeline_handle_t src = NULL;
        esp_ipa_pipeline_handle_t dst = NULL;
        esp_ipa_state_t *state = calloc(1, sizeof(*state));
        esp_ipa_sensor_t high = s_esp_ipa_sensor;
        esp_ipa_sensor_t low = s_esp_ipa_sensor;
        esp_ipa_metadata_t meta = {0};
        esp_ipa_metadata_t restored = {0};

        TEST_ASSERT_NOT_NULL(state);
        high.cur_exposure = 20000;
        low.cur_exposure = 20000;
        high.cur_gain = 5.0f;
        low.cur_gain = 1.0f;
        TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &src));
        TEST_ESP_OK(esp_ipa_pipeline_init(src, &high, &meta));
        esp_ipa_set_float(src->ipa_array[0], "ir_env_luma", 10.0f);
        meta.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(src, &stats, &high, &meta));
        meta.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(src, &stats, &high, &meta));
        TEST_ESP_OK(esp_ipa_pipeline_get_state(src, &high, state));
        TEST_ASSERT_EQUAL_FLOAT(5.0f, state->agc.prev_gain);
        /* lsc_night_off is already set. set_state must still publish enable false. */
        memset(&meta, 0, sizeof(meta));
        TEST_ESP_OK(esp_ipa_pipeline_set_state(src, state, &high, &meta));
        TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_GN, meta.flags & IPA_METADATA_FLAGS_GN);
        TEST_ASSERT_EQUAL_FLOAT(5.0f, meta.gain);
        TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_LSC, meta.flags & IPA_METADATA_FLAGS_LSC);
        TEST_ASSERT_FALSE(meta.lsc.enable);
        TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &dst));
        TEST_ESP_OK(esp_ipa_pipeline_init(dst, &low, &restored));
        memset(&restored, 0, sizeof(restored));
        TEST_ESP_OK(esp_ipa_pipeline_set_state(dst, state, &low, &restored));
        TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_GN, restored.flags & IPA_METADATA_FLAGS_GN);
        TEST_ASSERT_EQUAL_FLOAT(5.0f, restored.gain);
        TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_LSC, restored.flags & IPA_METADATA_FLAGS_LSC);
        TEST_ASSERT_FALSE(restored.lsc.enable);
        TEST_ESP_OK(esp_ipa_pipeline_destroy(dst));
        TEST_ESP_OK(esp_ipa_pipeline_destroy(src));
        free(state);
    }

    sensor.cur_gain = 3.0f;
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_LSC, metadata.flags & IPA_METADATA_FLAGS_LSC);
    TEST_ASSERT_TRUE(metadata.lsc.enable);
    TEST_ASSERT_EQUAL_PTR(night_gain, metadata.lsc.gain_gr);
    TEST_ASSERT_EQUAL_UINT32(night_gr, metadata.lsc.gain_gr[0].val);

    stats.flags = IPA_STATS_FLAGS_AWB;
    stats.awb_stats[0].sum_r = 500;
    stats.awb_stats[0].sum_g = 500;
    esp_ipa_set_float(handle->ipa_array[0], "ir_env_luma", 80.0f);
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    TEST_ASSERT_FALSE(metadata.ir_enable);
    /* The IR-CUT wait is still night. Replaced blocks stay stopped. */
    {
        int bf_run = 1;
        int dm_run = 1;
        int gamma_run = 1;
        int contrast_run = 1;

        metadata.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
        TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & (IPA_METADATA_FLAGS_BF | IPA_METADATA_FLAGS_DM |
                                IPA_METADATA_FLAGS_CN | IPA_METADATA_FLAGS_GAMMA));
        TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_ADN_G_BF_STATUS, &bf_run));
        TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_ADN_G_DM_STATUS, &dm_run));
        TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AEN_G_GAMMA_STATUS, &gamma_run));
        TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AEN_G_CONTRAST_STATUS, &contrast_run));
        TEST_ASSERT_EQUAL_INT(0, bf_run);
        TEST_ASSERT_EQUAL_INT(0, dm_run);
        TEST_ASSERT_EQUAL_INT(0, gamma_run);
        TEST_ASSERT_EQUAL_INT(0, contrast_run);
    }
    /* A new pipeline has day registers from init. Restore writes the night image and keeps the lamp off. */
    {
        esp_ipa_state_t *state = calloc(1, sizeof(*state));
        esp_ipa_pipeline_handle_t restored_pipe = NULL;
        esp_ipa_metadata_t restored = {0};
        int bf_run = 1;

        TEST_ASSERT_NOT_NULL(state);
        TEST_ESP_OK(esp_ipa_pipeline_get_state(handle, &sensor, state));
        TEST_ASSERT_EQUAL_UINT8(0, state->ir.ir_enable);
        TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &restored_pipe));
        TEST_ESP_OK(esp_ipa_pipeline_init(restored_pipe, &sensor, &restored));
        memset(&restored, 0, sizeof(restored));
        TEST_ESP_OK(esp_ipa_pipeline_set_state(restored_pipe, state, &sensor, &restored));
        TEST_ASSERT_FALSE(restored.ir_enable);
        TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_BF, restored.flags & IPA_METADATA_FLAGS_BF);
        TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_DM, restored.flags & IPA_METADATA_FLAGS_DM);
        TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_CN, restored.flags & IPA_METADATA_FLAGS_CN);
        TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_GAMMA, restored.flags & IPA_METADATA_FLAGS_GAMMA);
        /* night_sharpen is omitted, so AEN still publishes the day sharpen. */
        TEST_ASSERT_NOT_NULL(cfg.aen);
        TEST_ASSERT_NOT_NULL(cfg.aen->sharpen_table);
        TEST_ASSERT_TRUE(state->aen.sharpen.index >= 0);
        TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_SH, restored.flags & IPA_METADATA_FLAGS_SH);
        TEST_ASSERT_EQUAL_UINT8(cfg.aen->sharpen_table[state->aen.sharpen.index].sharpen.h_thresh,
                                restored.sharpen.h_thresh);
        TEST_ASSERT_EQUAL_UINT8(200, restored.bf.level);
        TEST_ASSERT_EQUAL_UINT8(200, restored.gamma.red.y[0]);
        TEST_ASSERT_EQUAL_UINT32(7, restored.contrast);
        TEST_ESP_OK(esp_ipa_pipeline_ioctl(restored_pipe, ESP_IPA_ADN_G_BF_STATUS, &bf_run));
        TEST_ASSERT_EQUAL_INT(0, bf_run);
        TEST_ESP_OK(esp_ipa_pipeline_destroy(restored_pipe));
        free(state);
    }
    /* Entering day starts the replaced blocks. The next process writes the day tables. */
    model0.night_switch_day_time_us = 0;
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_BF, metadata.flags & IPA_METADATA_FLAGS_BF);
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_DM, metadata.flags & IPA_METADATA_FLAGS_DM);
    TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_SH);
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_CN, metadata.flags & IPA_METADATA_FLAGS_CN);
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_GAMMA, metadata.flags & IPA_METADATA_FLAGS_GAMMA);
    TEST_ASSERT_NOT_EQUAL(200, metadata.bf.level);
    TEST_ASSERT_NOT_EQUAL(7, metadata.contrast);
    TEST_ASSERT_EQUAL_UINT8(3, metadata.sharpen.h_thresh);
    TEST_ASSERT_EQUAL_UINT8(day_gamma, metadata.gamma.red.y[0]);
    TEST_ASSERT_EQUAL_UINT8(day_gamma, metadata.gamma.green.y[0]);
    TEST_ASSERT_EQUAL_UINT8(day_gamma, metadata.gamma.blue.y[0]);
    TEST_ASSERT_EQUAL_HEX32(gamma_flags, metadata.gamma.flags & gamma_flags);

    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));

    /* AGC can request a gain above disable_gain while the sensor step stays below it. */
    {
        static esp_ipa_agc_config_t agc;
        static esp_ipa_ir_lsc_t step_lsc = {
            .disable_gain = 4.02f,
            .width = 1080,
            .height = 720,
            .gain_r = night_gain,
            .gain_gr = night_gain,
            .gain_gb = night_gain,
            .gain_b = night_gain,
            .lsc_gain_array_size = 1,
        };
        esp_ipa_ir_model0_config_t step_model = model0;
        esp_ipa_pipeline_handle_t pipe = NULL;
        esp_ipa_metadata_t meta = {0};
        esp_ipa_stats_t ae = {0};
        esp_ipa_sensor_t step_sensor = s_esp_ipa_sensor;

        TEST_ASSERT_NOT_NULL(base->agc);
        memcpy(&agc, base->agc, sizeof(agc));
        agc.min_gain_step = 0.0001f;
        agc.exposure_frame_delay = 0;
        agc.gain_frame_delay = 0;
        agc.luma_pwl_enable = false;
        agc.meter_mode = ESP_IPA_AGC_METER_AVERAGE;
        agc.gain_only = true;
        step_sensor.cur_exposure = 20000;
        step_sensor.cur_gain = 4.0f;
        agc.fixed_exposure_time = step_sensor.cur_exposure;
        step_model.night_lsc = &step_lsc;
        step_model.day_keep_time_us = 0;
        step_model.day_switch_night_time_us = 0;
        ir.model0_param = &step_model;
        cfg.ir = &ir;
        cfg.agc = &agc;
        TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &pipe));
        TEST_ESP_OK(esp_ipa_pipeline_init(pipe, &step_sensor, &meta));
        esp_ipa_set_float(pipe->ipa_array[0], "ir_env_luma", 10.0f);
        ir_fill_ae(&ae, 20);
        meta.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(pipe, &ae, &step_sensor, &meta));
        meta.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(pipe, &ae, &step_sensor, &meta));
        TEST_ASSERT_TRUE(meta.ir_enable);
        TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_GN, meta.flags & IPA_METADATA_FLAGS_GN);
        TEST_ASSERT_TRUE(meta.gain >= step_lsc.disable_gain);
        TEST_ASSERT_TRUE(step_sensor.cur_gain < step_lsc.disable_gain);
        TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_LSC, meta.flags & IPA_METADATA_FLAGS_LSC);
        TEST_ASSERT_TRUE(meta.lsc.enable);
        TEST_ESP_OK(esp_ipa_pipeline_destroy(pipe));
        ir.model0_param = &model0;
        cfg.agc = base->agc;
    }

    /* ACC turned LSC off. The night table is still the one IR publishes. */
    {
        static esp_ipa_acc_config_t acc;
        static esp_ipa_ir_lsc_t off_lsc = {
            .disable_gain = 10.0f,
            .width = 1080,
            .height = 720,
            .gain_r = night_gain,
            .gain_gr = night_gain,
            .gain_gb = night_gain,
            .gain_b = night_gain,
            .lsc_gain_array_size = 1,
        };
        esp_ipa_ir_model0_config_t off_model = model0;
        esp_ipa_pipeline_handle_t src = NULL;
        esp_ipa_pipeline_handle_t dst = NULL;
        esp_ipa_state_t *state = calloc(1, sizeof(*state));
        esp_ipa_metadata_t meta = {0};
        esp_ipa_metadata_t restored = {0};
        esp_ipa_stats_t quiet = {0};
        esp_ipa_sensor_t low = s_esp_ipa_sensor;
        esp_ipa_sensor_t high = s_esp_ipa_sensor;

        TEST_ASSERT_NOT_NULL(base->acc);
        TEST_ASSERT_NOT_NULL(state);
        memcpy(&acc, base->acc, sizeof(acc));
        acc.lsc_disable_gain = 2.0f;
        off_model.night_lsc = &off_lsc;
        off_model.day_keep_time_us = 0;
        off_model.day_switch_night_time_us = 0;
        off_model.luma_env = "ir_env_luma";
        ir.model0_param = &off_model;
        cfg.ir = &ir;
        cfg.acc = &acc;
        low.cur_exposure = 20000;
        high.cur_exposure = 20000;
        low.cur_gain = 1.0f;
        high.cur_gain = 3.0f;
        TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &src));
        TEST_ESP_OK(esp_ipa_pipeline_init(src, &low, &meta));
        esp_ipa_set_int32(src->ipa_array[0], "ct", 1000);
        esp_ipa_set_float(src->ipa_array[0], "ir_env_luma", 10.0f);
        meta.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(src, &quiet, &low, &meta));
        meta.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(src, &quiet, &low, &meta));
        TEST_ASSERT_TRUE(meta.ir_enable);
        esp_ipa_set_int32(src->ipa_array[0], "ct", 1000);
        meta.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(src, &quiet, &high, &meta));
        TEST_ESP_OK(esp_ipa_pipeline_get_state(src, &high, state));
        TEST_ASSERT_TRUE(state->acc.lsc.disabled);
        TEST_ASSERT_TRUE(state->ir.ir_enable);
        TEST_ASSERT_TRUE(state->agc.prev_gain < off_lsc.disable_gain);

        memset(&meta, 0, sizeof(meta));
        TEST_ESP_OK(esp_ipa_pipeline_set_state(src, state, &high, &meta));
        TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_LSC, meta.flags & IPA_METADATA_FLAGS_LSC);
        TEST_ASSERT_TRUE(meta.lsc.enable);
        TEST_ASSERT_EQUAL_PTR(night_gain, meta.lsc.gain_gr);

        TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &dst));
        TEST_ESP_OK(esp_ipa_pipeline_init(dst, &low, &restored));
        memset(&restored, 0, sizeof(restored));
        TEST_ESP_OK(esp_ipa_pipeline_set_state(dst, state, &low, &restored));
        TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_LSC, restored.flags & IPA_METADATA_FLAGS_LSC);
        TEST_ASSERT_TRUE(restored.lsc.enable);
        TEST_ASSERT_EQUAL_PTR(night_gain, restored.lsc.gain_gr);

        TEST_ESP_OK(esp_ipa_pipeline_destroy(dst));
        TEST_ESP_OK(esp_ipa_pipeline_destroy(src));
        free(state);
        ir.model0_param = &model0;
        cfg.acc = base->acc;
    }

    /* A night table calibrated for another resolution is not published. */
    {
        esp_ipa_ir_lsc_t other = night_lsc;
        esp_ipa_ir_model0_config_t other_model = model0;
        esp_ipa_pipeline_handle_t pipe = NULL;
        esp_ipa_metadata_t meta = {0};
        esp_ipa_stats_t quiet = {0};
        esp_ipa_sensor_t here = s_esp_ipa_sensor;

        other.width = 1920;
        other.height = 1080;
        other_model.night_lsc = &other;
        other_model.day_keep_time_us = 0;
        other_model.day_switch_night_time_us = 0;
        other_model.luma_env = "ir_env_luma";
        ir.model0_param = &other_model;
        cfg.ir = &ir;
        here.cur_exposure = 20000;
        here.cur_gain = 1.0f;
        TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &pipe));
        TEST_ESP_OK(esp_ipa_pipeline_init(pipe, &here, &meta));
        esp_ipa_set_float(pipe->ipa_array[0], "ir_env_luma", 10.0f);
        meta.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(pipe, &quiet, &here, &meta));
        meta.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(pipe, &quiet, &here, &meta));
        TEST_ASSERT_TRUE(meta.ir_enable);
        TEST_ASSERT_TRUE(meta.lsc.gain_gr != night_gain);
        TEST_ESP_OK(esp_ipa_pipeline_destroy(pipe));
        ir.model0_param = &model0;
    }

    /* ACC disabled LSC before night. Leaving night must publish enable false. */
    {
        static esp_ipa_acc_config_t acc;
        static esp_ipa_ir_lsc_t leave_lsc = {
            .disable_gain = 10.0f,
            .width = 1080,
            .height = 720,
            .gain_r = night_gain,
            .gain_gr = night_gain,
            .gain_gb = night_gain,
            .gain_b = night_gain,
            .lsc_gain_array_size = 1,
        };
        esp_ipa_ir_model0_config_t leave_model = model0;
        esp_ipa_pipeline_handle_t pipe = NULL;
        esp_ipa_metadata_t meta = {0};
        esp_ipa_stats_t quiet = {0};
        esp_ipa_sensor_t sensor_now = s_esp_ipa_sensor;
        const isp_lsc_gain_t *day_gain = NULL;

        TEST_ASSERT_NOT_NULL(base->acc);
        memcpy(&acc, base->acc, sizeof(acc));
        acc.lsc_disable_gain = 2.0f;
        leave_model.night_lsc = &leave_lsc;
        leave_model.day_keep_time_us = 0;
        leave_model.day_switch_night_time_us = 0;
        leave_model.night_keep_time_us = 0;
        leave_model.luma_env = "ir_env_luma";
        ir.model0_param = &leave_model;
        cfg.ir = &ir;
        cfg.acc = &acc;
        sensor_now.cur_exposure = 20000;
        sensor_now.cur_gain = 1.0f;
        TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &pipe));
        TEST_ESP_OK(esp_ipa_pipeline_init(pipe, &sensor_now, &meta));
        if ((meta.flags & IPA_METADATA_FLAGS_LSC) && meta.lsc.enable) {
            day_gain = meta.lsc.gain_r;
        }
        esp_ipa_set_int32(pipe->ipa_array[0], "ct", 1000);
        sensor_now.cur_gain = 3.0f;
        esp_ipa_set_float(pipe->ipa_array[0], "ir_env_luma", 80.0f);
        meta.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(pipe, &quiet, &sensor_now, &meta));
        TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_LSC, meta.flags & IPA_METADATA_FLAGS_LSC);
        TEST_ASSERT_FALSE(meta.lsc.enable);
        esp_ipa_set_float(pipe->ipa_array[0], "ir_env_luma", 10.0f);
        meta.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(pipe, &quiet, &sensor_now, &meta));
        meta.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(pipe, &quiet, &sensor_now, &meta));
        TEST_ASSERT_TRUE(meta.ir_enable);
        TEST_ASSERT_EQUAL_PTR(night_gain, meta.lsc.gain_gr);
        quiet.flags = IPA_STATS_FLAGS_AWB;
        quiet.awb_stats[0].sum_r = 500;
        quiet.awb_stats[0].sum_g = 500;
        esp_ipa_set_float(pipe->ipa_array[0], "ir_env_luma", 80.0f);
        meta.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(pipe, &quiet, &sensor_now, &meta));
        TEST_ASSERT_FALSE(meta.ir_enable);
        TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_LSC, meta.flags & IPA_METADATA_FLAGS_LSC);
        TEST_ASSERT_FALSE(meta.lsc.enable);
        if (day_gain) {
            TEST_ASSERT_TRUE(meta.lsc.gain_r != day_gain);
        }
        TEST_ESP_OK(esp_ipa_pipeline_destroy(pipe));
        ir.model0_param = &model0;
        cfg.acc = base->acc;
    }

    /* Lamp-off snapshot with ACC LSC disabled stays off on a new pipeline and on one still holding the night table. */
    {
        static esp_ipa_acc_config_t acc_off;
        static esp_ipa_ir_lsc_t snap_lsc = {
            .disable_gain = 10.0f,
            .width = 1080,
            .height = 720,
            .gain_r = night_gain,
            .gain_gr = night_gain,
            .gain_gb = night_gain,
            .gain_b = night_gain,
            .lsc_gain_array_size = 1,
        };
        esp_ipa_ir_model0_config_t snap_model = model0;
        esp_ipa_pipeline_handle_t covered = NULL;
        esp_ipa_pipeline_handle_t source = NULL;
        esp_ipa_pipeline_handle_t fresh = NULL;
        esp_ipa_state_t *state = calloc(1, sizeof(*state));
        esp_ipa_metadata_t meta = {0};
        esp_ipa_stats_t quiet = {0};
        esp_ipa_stats_t awake = {0};
        esp_ipa_sensor_t low = s_esp_ipa_sensor;
        esp_ipa_sensor_t high = s_esp_ipa_sensor;
        const isp_lsc_gain_t *day_gain = NULL;

        TEST_ASSERT_NOT_NULL(state);
        TEST_ASSERT_NOT_NULL(base->acc);
        memcpy(&acc_off, base->acc, sizeof(acc_off));
        acc_off.lsc_disable_gain = 2.0f;
        snap_model.night_lsc = &snap_lsc;
        snap_model.day_keep_time_us = 0;
        snap_model.day_switch_night_time_us = 0;
        snap_model.night_keep_time_us = 0;
        snap_model.night_switch_day_time_us = 10000000;
        snap_model.luma_env = "ir_env_luma";
        ir.model0_param = &snap_model;
        cfg.ir = &ir;
        cfg.acc = &acc_off;
        low.cur_exposure = 20000;
        low.cur_gain = 1.0f;
        high.cur_exposure = 20000;
        high.cur_gain = 3.0f;

        TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &covered));
        TEST_ESP_OK(esp_ipa_pipeline_init(covered, &low, &meta));
        TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_LSC, meta.flags & IPA_METADATA_FLAGS_LSC);
        TEST_ASSERT_TRUE(meta.lsc.enable);
        day_gain = meta.lsc.gain_r;
        TEST_ASSERT_NOT_NULL(day_gain);
        esp_ipa_set_int32(covered->ipa_array[0], "ct", 1000);
        esp_ipa_set_float(covered->ipa_array[0], "ir_env_luma", 10.0f);
        meta.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(covered, &quiet, &low, &meta));
        meta.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(covered, &quiet, &low, &meta));
        TEST_ASSERT_TRUE(meta.ir_enable);
        TEST_ASSERT_EQUAL_PTR(night_gain, meta.lsc.gain_gr);

        TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &source));
        memset(&meta, 0, sizeof(meta));
        TEST_ESP_OK(esp_ipa_pipeline_init(source, &high, &meta));
        esp_ipa_set_int32(source->ipa_array[0], "ct", 1000);
        esp_ipa_set_float(source->ipa_array[0], "ir_env_luma", 10.0f);
        meta.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(source, &quiet, &high, &meta));
        meta.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(source, &quiet, &high, &meta));
        TEST_ASSERT_TRUE(meta.ir_enable);
        awake.flags = IPA_STATS_FLAGS_AWB;
        awake.awb_stats[0].sum_r = 500;
        awake.awb_stats[0].sum_g = 500;
        esp_ipa_set_float(source->ipa_array[0], "ir_env_luma", 80.0f);
        meta.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(source, &awake, &high, &meta));
        TEST_ASSERT_FALSE(meta.ir_enable);
        TEST_ESP_OK(esp_ipa_pipeline_get_state(source, &high, state));
        TEST_ASSERT_EQUAL_UINT8(0, state->ir.ir_enable);
        TEST_ASSERT_TRUE(state->acc.lsc.disabled);

        memset(&meta, 0, sizeof(meta));
        TEST_ESP_OK(esp_ipa_pipeline_set_state(covered, state, &high, &meta));
        TEST_ASSERT_FALSE(meta.ir_enable);
        TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_LSC, meta.flags & IPA_METADATA_FLAGS_LSC);
        TEST_ASSERT_FALSE(meta.lsc.enable);
        TEST_ASSERT_TRUE(meta.lsc.gain_r != day_gain);
        meta.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(covered, &quiet, &high, &meta));
        TEST_ASSERT_FALSE(meta.ir_enable);
        TEST_ASSERT_FALSE(meta.lsc.enable);
        TEST_ASSERT_TRUE(meta.lsc.gain_r != day_gain);

        TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &fresh));
        memset(&meta, 0, sizeof(meta));
        TEST_ESP_OK(esp_ipa_pipeline_init(fresh, &low, &meta));
        memset(&meta, 0, sizeof(meta));
        TEST_ESP_OK(esp_ipa_pipeline_set_state(fresh, state, &high, &meta));
        TEST_ASSERT_FALSE(meta.ir_enable);
        TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_LSC, meta.flags & IPA_METADATA_FLAGS_LSC);
        TEST_ASSERT_FALSE(meta.lsc.enable);
        meta.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(fresh, &quiet, &high, &meta));
        TEST_ASSERT_FALSE(meta.lsc.enable);

        TEST_ESP_OK(esp_ipa_pipeline_destroy(fresh));
        TEST_ESP_OK(esp_ipa_pipeline_destroy(source));
        TEST_ESP_OK(esp_ipa_pipeline_destroy(covered));
        free(state);
        ir.model0_param = &model0;
        cfg.acc = base->acc;
    }

    /* A day snapshot saved at init still carries the default LSC table. */
    {
        esp_ipa_pipeline_handle_t source = NULL;
        esp_ipa_pipeline_handle_t covered = NULL;
        esp_ipa_pipeline_handle_t fresh = NULL;
        esp_ipa_state_t *state = calloc(1, sizeof(*state));
        esp_ipa_metadata_t meta = {0};
        esp_ipa_stats_t quiet = {0};
        esp_ipa_sensor_t low = s_esp_ipa_sensor;
        esp_ipa_ir_model0_config_t day_model = model0;
        const isp_lsc_gain_t *day_gain = NULL;

        TEST_ASSERT_NOT_NULL(state);
        low.cur_exposure = 20000;
        low.cur_gain = 1.0f;
        day_model.day_keep_time_us = 0;
        day_model.day_switch_night_time_us = 0;
        day_model.luma_env = "ir_env_luma";
        ir.model0_param = &day_model;
        cfg.ir = &ir;
        cfg.acc = base->acc;

        TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &source));
        TEST_ESP_OK(esp_ipa_pipeline_init(source, &low, &meta));
        TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_LSC, meta.flags & IPA_METADATA_FLAGS_LSC);
        TEST_ASSERT_TRUE(meta.lsc.enable);
        day_gain = meta.lsc.gain_r;
        TEST_ASSERT_NOT_NULL(day_gain);
        TEST_ESP_OK(esp_ipa_pipeline_get_state(source, &low, state));
        TEST_ASSERT_EQUAL_UINT8(0, state->ir.ir_enable);
        TEST_ASSERT_FALSE(state->acc.lsc.disabled);
        TEST_ASSERT_EQUAL_UINT8(1, state->acc.lsc.published);
        TEST_ASSERT_EQUAL_INT(-1, state->acc.lsc.gain_index);
        TEST_ASSERT_EQUAL_INT(-1, state->acc.lsc.ct_index);

        TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &covered));
        memset(&meta, 0, sizeof(meta));
        TEST_ESP_OK(esp_ipa_pipeline_init(covered, &low, &meta));
        esp_ipa_set_float(covered->ipa_array[0], "ir_env_luma", 10.0f);
        meta.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(covered, &quiet, &low, &meta));
        meta.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(covered, &quiet, &low, &meta));
        TEST_ASSERT_TRUE(meta.ir_enable);
        TEST_ASSERT_EQUAL_PTR(night_gain, meta.lsc.gain_gr);

        memset(&meta, 0, sizeof(meta));
        TEST_ESP_OK(esp_ipa_pipeline_set_state(covered, state, &low, &meta));
        TEST_ASSERT_FALSE(meta.ir_enable);
        TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_LSC, meta.flags & IPA_METADATA_FLAGS_LSC);
        TEST_ASSERT_TRUE(meta.lsc.enable);
        TEST_ASSERT_EQUAL_PTR(day_gain, meta.lsc.gain_r);
        esp_ipa_set_float(covered->ipa_array[0], "ir_env_luma", 80.0f);
        meta.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(covered, &quiet, &low, &meta));
        TEST_ASSERT_FALSE(meta.ir_enable);
        TEST_ASSERT_TRUE(meta.lsc.gain_r != night_gain);
        TEST_ASSERT_FALSE((meta.flags & IPA_METADATA_FLAGS_LSC) && !meta.lsc.enable);

        TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &fresh));
        memset(&meta, 0, sizeof(meta));
        TEST_ESP_OK(esp_ipa_pipeline_init(fresh, &low, &meta));
        memset(&meta, 0, sizeof(meta));
        TEST_ESP_OK(esp_ipa_pipeline_set_state(fresh, state, &low, &meta));
        TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_LSC, meta.flags & IPA_METADATA_FLAGS_LSC);
        TEST_ASSERT_TRUE(meta.lsc.enable);
        TEST_ASSERT_EQUAL_PTR(day_gain, meta.lsc.gain_r);

        TEST_ESP_OK(esp_ipa_pipeline_destroy(fresh));
        TEST_ESP_OK(esp_ipa_pipeline_destroy(covered));
        TEST_ESP_OK(esp_ipa_pipeline_destroy(source));
        free(state);
        ir.model0_param = &model0;
    }

    /* Contrast is night. Sharpen, gamma, Bayer filter and demosaic keep following their tables. */
    {
        static uint32_t only_contrast = 9;
        esp_ipa_ir_model0_config_t only = model0;
        esp_ipa_pipeline_handle_t pipe = NULL;
        esp_ipa_metadata_t meta = {0};
        int bf_run = 0;
        int dm_run = 0;
        int sharpen_run = 0;
        int gamma_run = 0;
        int contrast_run = 0;

        only.night_bf = NULL;
        only.night_demosaic = NULL;
        only.night_sharpen = NULL;
        only.night_gamma = NULL;
        only.night_contrast = &only_contrast;
        ir.model0_param = &only;
        cfg.ir = &ir;
        sensor.cur_exposure = 20000;
        sensor.cur_gain = 1.0f;
        TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &pipe));
        TEST_ESP_OK(esp_ipa_pipeline_init(pipe, &sensor, &meta));
        esp_ipa_set_float(pipe->ipa_array[0], "dummy_gamma_luma", 10.1f);
        esp_ipa_set_float(pipe->ipa_array[0], "ir_env_luma", 10.0f);
        meta.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(pipe, &stats, &sensor, &meta));
        meta.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(pipe, &stats, &sensor, &meta));
        TEST_ASSERT_TRUE(meta.ir_enable);
        TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_CN, meta.flags & IPA_METADATA_FLAGS_CN);
        TEST_ASSERT_EQUAL_UINT32(9, meta.contrast);
        TEST_ESP_OK(esp_ipa_pipeline_ioctl(pipe, ESP_IPA_ADN_G_BF_STATUS, &bf_run));
        TEST_ESP_OK(esp_ipa_pipeline_ioctl(pipe, ESP_IPA_ADN_G_DM_STATUS, &dm_run));
        TEST_ESP_OK(esp_ipa_pipeline_ioctl(pipe, ESP_IPA_AEN_G_SHARPEN_STATUS, &sharpen_run));
        TEST_ESP_OK(esp_ipa_pipeline_ioctl(pipe, ESP_IPA_AEN_G_GAMMA_STATUS, &gamma_run));
        TEST_ESP_OK(esp_ipa_pipeline_ioctl(pipe, ESP_IPA_AEN_G_CONTRAST_STATUS, &contrast_run));
        TEST_ASSERT_EQUAL_INT(1, bf_run);
        TEST_ASSERT_EQUAL_INT(1, dm_run);
        TEST_ASSERT_EQUAL_INT(1, sharpen_run);
        TEST_ASSERT_EQUAL_INT(1, gamma_run);
        TEST_ASSERT_EQUAL_INT(0, contrast_run);

        sensor.cur_gain = 3.0f;
        esp_ipa_set_float(pipe->ipa_array[0], "dummy_gamma_luma", 20.1f);
        meta.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(pipe, &stats, &sensor, &meta));
        TEST_ASSERT_EQUAL_UINT32(9, meta.contrast);
        TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_BF, meta.flags & IPA_METADATA_FLAGS_BF);
        TEST_ASSERT_EQUAL_UINT8(3, meta.bf.level);
        TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_DM, meta.flags & IPA_METADATA_FLAGS_DM);
        TEST_ASSERT_EQUAL_FLOAT(3.0f, meta.demosaic.gradient_ratio);
        TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_SH, meta.flags & IPA_METADATA_FLAGS_SH);
        TEST_ASSERT_EQUAL_UINT8(3, meta.sharpen.h_thresh);
        TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_GAMMA, meta.flags & IPA_METADATA_FLAGS_GAMMA);
        TEST_ASSERT_EQUAL_UINT8(16, meta.gamma.red.y[0]);
        TEST_ESP_OK(esp_ipa_pipeline_destroy(pipe));
    }

    /* Bayer filter is night. Demosaic still follows the gain table. */
    {
        static esp_ipa_denoising_bf_t only_bf;
        esp_ipa_ir_model0_config_t only = model0;
        esp_ipa_pipeline_handle_t pipe = NULL;
        esp_ipa_metadata_t meta = {0};
        int bf_run = 1;
        int dm_run = 0;

        memset(&only_bf, 0, sizeof(only_bf));
        only_bf.level = 200;
        only.night_bf = &only_bf;
        only.night_demosaic = NULL;
        only.night_sharpen = NULL;
        only.night_gamma = NULL;
        only.night_contrast = NULL;
        ir.model0_param = &only;
        cfg.ir = &ir;
        sensor.cur_exposure = 20000;
        sensor.cur_gain = 1.0f;
        TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &pipe));
        TEST_ESP_OK(esp_ipa_pipeline_init(pipe, &sensor, &meta));
        esp_ipa_set_float(pipe->ipa_array[0], "ir_env_luma", 10.0f);
        meta.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(pipe, &stats, &sensor, &meta));
        meta.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(pipe, &stats, &sensor, &meta));
        TEST_ASSERT_TRUE(meta.ir_enable);
        TEST_ASSERT_EQUAL_UINT8(200, meta.bf.level);
        TEST_ESP_OK(esp_ipa_pipeline_ioctl(pipe, ESP_IPA_ADN_G_BF_STATUS, &bf_run));
        TEST_ESP_OK(esp_ipa_pipeline_ioctl(pipe, ESP_IPA_ADN_G_DM_STATUS, &dm_run));
        TEST_ASSERT_EQUAL_INT(0, bf_run);
        TEST_ASSERT_EQUAL_INT(1, dm_run);

        sensor.cur_gain = 3.0f;
        meta.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(pipe, &stats, &sensor, &meta));
        TEST_ASSERT_EQUAL_UINT8(200, meta.bf.level);
        TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_DM, meta.flags & IPA_METADATA_FLAGS_DM);
        TEST_ASSERT_EQUAL_FLOAT(3.0f, meta.demosaic.gradient_ratio);
        TEST_ESP_OK(esp_ipa_pipeline_destroy(pipe));
    }
}

TEST_CASE("IR NIGHT_SWITCH_DAY restore keeps model 2 day AWB", "[IPA][IR]")
{
    const esp_ipa_config_t *base = esp_ipa_pipeline_get_config(IPA_TARGET_NAME);
    static esp_ipa_config_t cfg;
    static esp_ipa_ir_config_t ir;
    static esp_ipa_ir_model0_config_t model0;
    static esp_ipa_awb_config_t awb;
    esp_ipa_pipeline_handle_t handle = NULL;
    esp_ipa_metadata_t metadata = {0};
    esp_ipa_metadata_t restored = {0};
    esp_ipa_stats_t stats = {0};
    esp_ipa_sensor_t sensor = s_esp_ipa_sensor;
    esp_ipa_state_t *state;
    float day_gain;

    TEST_ASSERT_NOT_NULL(base);
    TEST_ASSERT_NOT_NULL(base->ir);
    TEST_ASSERT_NOT_NULL(base->awb);
    memcpy(&cfg, base, sizeof(cfg));
    memcpy(&ir, base->ir, sizeof(ir));
    memcpy(&awb, base->awb, sizeof(awb));
    TEST_ASSERT_NOT_NULL(ir.model0_param);
    memcpy(&model0, ir.model0_param, sizeof(model0));
    awb.model = ESP_IPA_AWB_MODEL_2;
    awb.min_counted = 10;
    model0.luma_env = "ir_env_luma";
    model0.night_ir_factor = 1.0f;
    model0.day_luma_threshold = 50.0f;
    model0.day_keep_time_us = 0;
    model0.day_switch_night_time_us = 0;
    model0.night_luma_threshold = 50.0f;
    model0.night_keep_time_us = 0;
    model0.night_switch_day_time_us = 10000000;
    model0.night_red_gain = 2.5f;
    model0.night_blue_gain = 3.5f;
    model0.night_ccm.matrix[0][0] = 0.25f;
    model0.night_awb.green_min = 1;
    model0.night_awb.green_max = 2;
    ir.model0_param = &model0;
    cfg.ir = &ir;
    cfg.awb = &awb;

    state = calloc(1, sizeof(*state));
    TEST_ASSERT_NOT_NULL(state);
    TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &sensor, &metadata));

    esp_ipa_set_float(handle->ipa_array[0], "ir_env_luma", 10.0f);
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    TEST_ASSERT_TRUE(metadata.ir_enable);

    stats.flags = IPA_STATS_FLAGS_AWB;
    stats.awb_stats[0].counted = 0;
    stats.awb_stats[0].sum_r = 500;
    stats.awb_stats[0].sum_g = 500;
    stats.awb_stats[0].sum_b = 500;
    esp_ipa_set_float(handle->ipa_array[0], "ir_env_luma", 80.0f);
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    TEST_ASSERT_FALSE(metadata.ir_enable);

    stats.awb_stats[0].counted = 1;
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_AWB, metadata.flags & IPA_METADATA_FLAGS_AWB);
    TEST_ASSERT_EQUAL_UINT8(awb.range.green_max, metadata.awb.green_max);

    TEST_ESP_OK(esp_ipa_pipeline_get_state(handle, &sensor, state));
    TEST_ASSERT_EQUAL_UINT8(0, state->awb.gain.valid);
    memset(&restored, 0, sizeof(restored));
    TEST_ESP_OK(esp_ipa_pipeline_set_state(handle, state, &sensor, &restored));
    TEST_ASSERT_EQUAL_UINT32(0, restored.saturation);
    TEST_ASSERT_EQUAL_FLOAT(0.25f, restored.ccm.matrix[0][0]);
    TEST_ASSERT_EQUAL_HEX32(0, restored.flags & (IPA_METADATA_FLAGS_RG | IPA_METADATA_FLAGS_BG));
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_AWB, restored.flags & IPA_METADATA_FLAGS_AWB);
    TEST_ASSERT_EQUAL_UINT8(awb.range.green_max, restored.awb.green_max);
    TEST_ASSERT_NOT_EQUAL(0, memcmp(&restored.awb, &model0.night_awb, sizeof(restored.awb)));

    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & (IPA_METADATA_FLAGS_RG | IPA_METADATA_FLAGS_BG));
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_AWB, metadata.flags & IPA_METADATA_FLAGS_AWB);
    TEST_ASSERT_EQUAL_UINT8(awb.range.green_max, metadata.awb.green_max);

    stats.awb_stats[0].counted = 100;
    stats.awb_stats[0].sum_r = 1000;
    stats.awb_stats[0].sum_g = 1000;
    stats.awb_stats[0].sum_b = 1000;
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_RG, metadata.flags & IPA_METADATA_FLAGS_RG);
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_BG, metadata.flags & IPA_METADATA_FLAGS_BG);
    TEST_ASSERT_FLOAT_WITHIN(0.05f, 1.0f, metadata.red_gain);
    TEST_ASSERT_FLOAT_WITHIN(0.05f, 1.0f, metadata.blue_gain);
    day_gain = metadata.red_gain;

    TEST_ESP_OK(esp_ipa_pipeline_get_state(handle, &sensor, state));
    TEST_ASSERT_EQUAL_UINT8(1, state->awb.gain.valid);
    memset(&restored, 0, sizeof(restored));
    TEST_ESP_OK(esp_ipa_pipeline_set_state(handle, state, &sensor, &restored));
    TEST_ASSERT_EQUAL_UINT32(0, restored.saturation);
    TEST_ASSERT_EQUAL_FLOAT(0.25f, restored.ccm.matrix[0][0]);
    TEST_ASSERT_FLOAT_WITHIN(0.05f, day_gain, restored.red_gain);
    TEST_ASSERT_NOT_EQUAL(0, memcmp(&restored.awb, &model0.night_awb, sizeof(restored.awb)));
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_AWB, restored.flags & IPA_METADATA_FLAGS_AWB);

    free(state);
    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
}

TEST_CASE("IR DAY restore keeps model 2 global AWB", "[IPA][IR]")
{
    const esp_ipa_config_t *base = esp_ipa_pipeline_get_config(IPA_TARGET_NAME);
    static esp_ipa_config_t cfg;
    static esp_ipa_ir_config_t ir;
    static esp_ipa_ir_model0_config_t model0;
    static esp_ipa_awb_config_t awb;
    esp_ipa_pipeline_handle_t handle = NULL;
    esp_ipa_pipeline_handle_t restored_pipe = NULL;
    esp_ipa_metadata_t metadata = {0};
    esp_ipa_metadata_t restored = {0};
    esp_ipa_stats_t stats = {0};
    esp_ipa_sensor_t sensor = s_esp_ipa_sensor;
    esp_ipa_state_t *state;
    float ref_rg_max;

    TEST_ASSERT_NOT_NULL(base);
    TEST_ASSERT_NOT_NULL(base->ir);
    TEST_ASSERT_NOT_NULL(base->awb);
    TEST_ASSERT_NOT_NULL(base->awb->ref_points);
    TEST_ASSERT_TRUE(base->awb->ref_points_count > 0);
    memcpy(&cfg, base, sizeof(cfg));
    memcpy(&ir, base->ir, sizeof(ir));
    memcpy(&awb, base->awb, sizeof(awb));
    TEST_ASSERT_NOT_NULL(ir.model0_param);
    memcpy(&model0, ir.model0_param, sizeof(model0));
    awb.model = ESP_IPA_AWB_MODEL_2;
    awb.min_counted = 10;
    awb.zone_switch_count = 4;
    awb.red_gain_scale = 1.0f;
    awb.blue_gain_scale = 1.0f;
    model0.luma_env = "ir_env_luma";
    model0.night_ir_factor = 1.0f;
    model0.day_luma_threshold = 50.0f;
    model0.day_keep_time_us = 0;
    model0.day_switch_night_time_us = 0;
    model0.night_luma_threshold = 50.0f;
    model0.night_keep_time_us = 0;
    model0.night_switch_day_time_us = 0;
    ir.model0_param = &model0;
    cfg.ir = &ir;
    cfg.awb = &awb;
    ref_rg_max = fminf(awb.range.rg_max, awb.ref_points[0].rg + awb.ref_points[0].radius);

    state = calloc(1, sizeof(*state));
    TEST_ASSERT_NOT_NULL(state);
    TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &sensor, &metadata));

    esp_ipa_set_float(handle->ipa_array[0], "ir_env_luma", 10.0f);
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    TEST_ASSERT_TRUE(metadata.ir_enable);

    stats.flags = IPA_STATS_FLAGS_AWB;
    stats.awb_stats[0].counted = 1;
    stats.awb_stats[0].sum_r = 500;
    stats.awb_stats[0].sum_g = 500;
    stats.awb_stats[0].sum_b = 500;
    esp_ipa_set_float(handle->ipa_array[0], "ir_env_luma", 80.0f);
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    TEST_ASSERT_FALSE(metadata.ir_enable);

    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &sensor, &metadata));
    TEST_ESP_OK(esp_ipa_pipeline_get_state(handle, &sensor, state));
    TEST_ASSERT_EQUAL_UINT8(0, state->ir.state); /* IR_STATE_DAY */
    TEST_ASSERT_EQUAL_UINT8(0, state->awb.gain.valid);
    TEST_ASSERT_EQUAL_UINT8(2, state->awb.global_boot);
    TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & (IPA_METADATA_FLAGS_RG | IPA_METADATA_FLAGS_BG));
    TEST_ASSERT_EQUAL_FLOAT(awb.range.rg_max, metadata.awb.rg_max);

    TEST_ESP_OK(esp_ipa_pipeline_create(&cfg, &restored_pipe));
    TEST_ESP_OK(esp_ipa_pipeline_init(restored_pipe, &sensor, &restored));
    memset(&restored, 0, sizeof(restored));
    TEST_ESP_OK(esp_ipa_pipeline_set_state(restored_pipe, state, &sensor, &restored));
    TEST_ASSERT_EQUAL_HEX32(0, restored.flags & (IPA_METADATA_FLAGS_RG | IPA_METADATA_FLAGS_BG));

    stats.awb_stats[0].counted = 100;
    stats.awb_stats[0].sum_r = 1000;
    stats.awb_stats[0].sum_g = 2000;
    stats.awb_stats[0].sum_b = 500;
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(restored_pipe, &stats, &sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_RG, metadata.flags & IPA_METADATA_FLAGS_RG);
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_BG, metadata.flags & IPA_METADATA_FLAGS_BG);
    TEST_ASSERT_FLOAT_WITHIN(0.05f, 2.0f, metadata.red_gain);
    TEST_ASSERT_FLOAT_WITHIN(0.05f, 4.0f, metadata.blue_gain);
    TEST_ASSERT_FLOAT_WITHIN(0.001f, ref_rg_max, metadata.awb.rg_max);
    TEST_ESP_OK(esp_ipa_pipeline_get_state(restored_pipe, &sensor, state));
    TEST_ASSERT_EQUAL_UINT8(0, state->awb.global_boot);

    free(state);
    TEST_ESP_OK(esp_ipa_pipeline_destroy(restored_pipe));
    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
}

#if CONFIG_ESP_IPA_WL_ALGORITHM
#define WL_TEST_K           40.0f   /* Light contribution to E at full brightness */
#define WL_TEST_LIGHT_CT    5000
#define WL_TEST_MAX_FRAMES  200

static const char *s_wl_test_names[] = {"esp_ipa_wl", "esp_ipa_awb"};
static const esp_ipa_ian_luma_env_config_t s_wl_test_env = {
    .k = 1.0f,
    .speed_param = (const float[]){1.0f},
    .speed_param_size = 1,
};
static const esp_ipa_ian_luma_config_t s_wl_test_luma = {.env = &s_wl_test_env};
static const esp_ipa_ian_config_t s_wl_test_ian = {.luma = &s_wl_test_luma};

/* 5000K is interpolated in mired between the two points: t = 0.6, so rg = 0.58, bg = 0.57 */
static const esp_ipa_awb_ct_point_t s_wl_test_ref_points[] = {
    {.ct = 4000, .rg = 0.70f, .bg = 0.45f, .radius = 0.1f},
    {.ct = 6000, .rg = 0.50f, .bg = 0.65f, .radius = 0.1f},
};

typedef struct {
    esp_ipa_config_t cfg;
    esp_ipa_wl_config_t wl;
    esp_ipa_awb_config_t awb;
    esp_ipa_pipeline_handle_t handle;
    esp_ipa_metadata_t metadata;
    esp_ipa_stats_t stats;
    float ambient;                  /* Ambient part of E, the light part follows the applied brightness */
} wl_test_t;

static void wl_test_setup(wl_test_t *t)
{
    const esp_ipa_config_t *base = esp_ipa_pipeline_get_config(IPA_TARGET_NAME);

    TEST_ASSERT_NOT_NULL(base);
    TEST_ASSERT_NOT_NULL(base->awb);
    memset(t, 0, sizeof(*t));
    memcpy(&t->cfg, base, sizeof(t->cfg));
    t->cfg.names = s_wl_test_names;
    t->cfg.nums = sizeof(s_wl_test_names) / sizeof(s_wl_test_names[0]);
    t->cfg.ian = &s_wl_test_ian;
    t->cfg.ir = NULL;

    t->wl = (esp_ipa_wl_config_t) {
        .enable = true,
        .enter_luma = 4.0f,
        .exit_luma = 16.0f,
        .verify_ratio = 1.5f,
        .k_tolerance = 0.1f,
        .enter_frames = 3,
        .exit_frames = 3,
        .settle_frames = 2,
        .settle_max_frames = 20,
        .settle_tolerance = 0.02f,
        .probe_period_s = 0,
        .light = {.ct = WL_TEST_LIGHT_CT},
    };
    t->cfg.wl = &t->wl;

    memcpy(&t->awb, base->awb, sizeof(t->awb));
    t->awb.model = ESP_IPA_AWB_MODEL_2;
    t->awb.enable_sub_win = false;
    t->awb.startup_zone_enabled = false;
    t->awb.startup_hold_frames = 0;
    t->awb.red_gain_scale = 1.0f;
    t->awb.blue_gain_scale = 1.0f;
    t->awb.export_ct = true;
    t->awb.ref_points = s_wl_test_ref_points;
    t->awb.ref_points_count = sizeof(s_wl_test_ref_points) / sizeof(s_wl_test_ref_points[0]);
    t->cfg.awb = &t->awb;

    /* Only AE statistics: AWB model 2 does not estimate, so the gains come from the lock only */
    t->stats.flags = IPA_STATS_FLAGS_AE;
}

static void wl_test_start(wl_test_t *t)
{
    TEST_ESP_OK(esp_ipa_pipeline_create(&t->cfg, &t->handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(t->handle, &s_esp_ipa_sensor, &t->metadata));
}

static int32_t wl_test_state(wl_test_t *t)
{
    return esp_ipa_get_int32(t->handle->ipa_array[0], "wl.state");
}

/* One frame: E is measured with the brightness applied by the previous frame, as on the device */
static void wl_test_frame(wl_test_t *t)
{
    float e = t->ambient + WL_TEST_K * t->metadata.wl.brightness / 100.0f;

    esp_ipa_set_float(t->handle->ipa_array[0], "env.luma.avg", e);
    t->metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(t->handle, &t->stats, &s_esp_ipa_sensor, &t->metadata));
}

/* Run until WL reaches state with brightness, return the frames it took */
static int wl_test_run_until(wl_test_t *t, esp_ipa_wl_state_t state, uint8_t brightness)
{
    for (int i = 1; i <= WL_TEST_MAX_FRAMES; i++) {
        wl_test_frame(t);
        if (wl_test_state(t) == (int32_t)state && t->metadata.wl.brightness == brightness) {
            return i;
        }
    }
    TEST_FAIL_MESSAGE("WL did not reach the expected state");
    return -1;
}

static void wl_test_enter_night(wl_test_t *t)
{
    t->ambient = 1.0f;
    TEST_ASSERT_EQUAL(3, wl_test_run_until(t, ESP_IPA_WL_STATE_NIGHT_ENTER, 50));
    TEST_ASSERT_NOT_EQUAL_HEX32(0, t->metadata.flags & IPA_METADATA_FLAGS_WL);
    wl_test_run_until(t, ESP_IPA_WL_STATE_NIGHT_ENTER, 100);
    /* K from off -> on and K from 50% -> on agree for a static scene, so no probe is needed */
    for (int i = 0; i < WL_TEST_MAX_FRAMES && wl_test_state(t) == ESP_IPA_WL_STATE_NIGHT_ENTER; i++) {
        wl_test_frame(t);
    }
    TEST_ASSERT_EQUAL_INT32(ESP_IPA_WL_STATE_NIGHT, wl_test_state(t));
    TEST_ASSERT_EQUAL_UINT8(100, t->metadata.wl.brightness);
    TEST_ASSERT_FLOAT_WITHIN(0.01f, WL_TEST_K, esp_ipa_get_float(t->handle->ipa_array[0], "wl.k"));
    TEST_ASSERT_FLOAT_WITHIN(0.01f, t->ambient, esp_ipa_get_float(t->handle->ipa_array[0], "wl.ambient"));
}

/* AWB publishes awb.fixed = 1 while ESP_IPA_AWB_S_CT holds a CT */
static int32_t wl_test_awb_fixed(wl_test_t *t)
{
    esp_ipa_t *ipa = t->handle->ipa_array[0];

    return esp_ipa_has_int32_var(ipa, "awb.fixed") ? esp_ipa_get_int32(ipa, "awb.fixed") : 0;
}

TEST_CASE("WL enter and exit night", "[IPA][WL]")
{
    static wl_test_t t;

    wl_test_setup(&t);
    wl_test_start(&t);

    /* Init turns the light off, it may be left on by the modules rebuilt at night */
    TEST_ASSERT_NOT_EQUAL_HEX32(0, t.metadata.flags & IPA_METADATA_FLAGS_WL);
    TEST_ASSERT_EQUAL_UINT8(0, t.metadata.wl.brightness);
    TEST_ASSERT_EQUAL_INT32(ESP_IPA_WL_STATE_DAY, wl_test_state(&t));
    TEST_ASSERT_EQUAL_INT32(0, wl_test_awb_fixed(&t));

    /* Bright enough: stay in day */
    t.ambient = 10.0f;
    for (int i = 0; i < 10; i++) {
        wl_test_frame(&t);
    }
    TEST_ASSERT_EQUAL_INT32(ESP_IPA_WL_STATE_DAY, wl_test_state(&t));
    TEST_ASSERT_EQUAL_UINT8(0, t.metadata.wl.brightness);

    /* Dark: off -> 50% -> 100%, K measured from the steps */
    wl_test_enter_night(&t);

    /* Ambient rises above exit_luma + k_tolerance * K: probe 50%, then off, and back to day */
    t.ambient = 30.0f;
    wl_test_run_until(&t, ESP_IPA_WL_STATE_PROBE, 50);
    wl_test_run_until(&t, ESP_IPA_WL_STATE_PROBE, 0);
    wl_test_run_until(&t, ESP_IPA_WL_STATE_DAY, 0);
    TEST_ASSERT_EQUAL_INT32(0, wl_test_awb_fixed(&t));

    /* Dark again, then the ambient drops while the light is off in the probe: enter night again */
    wl_test_enter_night(&t);
    t.ambient = 30.0f;
    wl_test_run_until(&t, ESP_IPA_WL_STATE_PROBE, 0);
    t.ambient = 2.0f;
    wl_test_run_until(&t, ESP_IPA_WL_STATE_NIGHT_ENTER, 50);
    wl_test_run_until(&t, ESP_IPA_WL_STATE_NIGHT, 100);
    TEST_ASSERT_FLOAT_WITHIN(0.01f, WL_TEST_K, esp_ipa_get_float(t.handle->ipa_array[0], "wl.k"));

    TEST_ESP_OK(esp_ipa_pipeline_destroy(t.handle));
}

TEST_CASE("WL K mismatch probes before night", "[IPA][WL]")
{
    static wl_test_t t;

    wl_test_setup(&t);
    wl_test_start(&t);

    /*
     * The ambient rises from 1 to 11 between the 50% and the 100% steps: E_0 = 1, E_p = 21, E_n = 51, so K from
     * off -> on is 50 but K from 50% -> on is 60. They differ by more than max(enter_luma, k_tolerance * K), so the
     * probe measures K again at 50%: (51 - 31) / 0.5 = 40, A = 11 is still dark, and night goes on with K = 40.
     */
    t.ambient = 1.0f;
    wl_test_run_until(&t, ESP_IPA_WL_STATE_NIGHT_ENTER, 100);
    t.ambient = 11.0f;
    wl_test_run_until(&t, ESP_IPA_WL_STATE_PROBE, 50);
    wl_test_run_until(&t, ESP_IPA_WL_STATE_NIGHT, 100);
    TEST_ASSERT_FLOAT_WITHIN(0.01f, WL_TEST_K, esp_ipa_get_float(t.handle->ipa_array[0], "wl.k"));
    TEST_ASSERT_FLOAT_WITHIN(0.01f, t.ambient, esp_ipa_get_float(t.handle->ipa_array[0], "wl.ambient"));

    TEST_ESP_OK(esp_ipa_pipeline_destroy(t.handle));
}

TEST_CASE("WL locks AWB model 2 to the light CT", "[IPA][WL][AWB]")
{
    static wl_test_t t;

    wl_test_setup(&t);
    wl_test_start(&t);
    esp_ipa_set_int32(t.handle->ipa_array[0], "ct", 1234);

    /* NIGHT_ENTER sends ESP_IPA_AWB_S_CT, AWB sets the gains interpolated from ref_points in the same frame */
    t.ambient = 1.0f;
    wl_test_run_until(&t, ESP_IPA_WL_STATE_NIGHT_ENTER, 50);
    TEST_ASSERT_EQUAL_INT32(1, wl_test_awb_fixed(&t));
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_RG | IPA_METADATA_FLAGS_BG,
                            t.metadata.flags & (IPA_METADATA_FLAGS_RG | IPA_METADATA_FLAGS_BG));
    TEST_ASSERT_FLOAT_WITHIN(1e-4f, 1.0f / 0.58f, t.metadata.red_gain);
    TEST_ASSERT_FLOAT_WITHIN(1e-4f, 1.0f / 0.57f, t.metadata.blue_gain);
    TEST_ASSERT_EQUAL_INT32(WL_TEST_LIGHT_CT, esp_ipa_get_int32(t.handle->ipa_array[0], "ct"));

    /* The gains are published once and kept in night */
    wl_test_run_until(&t, ESP_IPA_WL_STATE_NIGHT, 100);
    wl_test_frame(&t);
    TEST_ASSERT_EQUAL_HEX32(0, t.metadata.flags & (IPA_METADATA_FLAGS_RG | IPA_METADATA_FLAGS_BG));
    TEST_ASSERT_FLOAT_WITHIN(1e-4f, 1.0f / 0.58f, t.metadata.red_gain);
    TEST_ASSERT_EQUAL_INT32(1, wl_test_awb_fixed(&t));

    /* Back to day: ESP_IPA_AWB_S_RESET releases AWB, which stops publishing the light CT */
    t.ambient = 30.0f;
    wl_test_run_until(&t, ESP_IPA_WL_STATE_DAY, 0);
    TEST_ASSERT_EQUAL_INT32(0, wl_test_awb_fixed(&t));
    esp_ipa_set_int32(t.handle->ipa_array[0], "ct", 1234);
    wl_test_frame(&t);
    TEST_ASSERT_EQUAL_INT32(1234, esp_ipa_get_int32(t.handle->ipa_array[0], "ct"));

    TEST_ESP_OK(esp_ipa_pipeline_destroy(t.handle));

    /* Model 0 rejects ESP_IPA_AWB_S_CT, WL goes on without the lock */
    wl_test_setup(&t);
    t.awb.model = ESP_IPA_AWB_MODEL_0;
    wl_test_start(&t);
    wl_test_enter_night(&t);
    TEST_ASSERT_EQUAL_INT32(0, wl_test_awb_fixed(&t));
    t.ambient = 30.0f;
    wl_test_run_until(&t, ESP_IPA_WL_STATE_DAY, 0);
    TEST_ESP_OK(esp_ipa_pipeline_destroy(t.handle));
}

TEST_CASE("WL disabled and exclusive with IR", "[IPA][WL]")
{
    static wl_test_t t;

    /* Disabled: the light is turned off at init and never changed, nothing is published */
    wl_test_setup(&t);
    t.wl.enable = false;
    wl_test_start(&t);
    TEST_ASSERT_NOT_EQUAL_HEX32(0, t.metadata.flags & IPA_METADATA_FLAGS_WL);
    TEST_ASSERT_EQUAL_UINT8(0, t.metadata.wl.brightness);
    t.ambient = 1.0f;
    for (int i = 0; i < 50; i++) {
        wl_test_frame(&t);
        TEST_ASSERT_EQUAL_HEX32(0, t.metadata.flags & IPA_METADATA_FLAGS_WL);
    }
    TEST_ASSERT_EQUAL_UINT8(0, t.metadata.wl.brightness);
    TEST_ASSERT_FALSE(esp_ipa_has_int32_var(t.handle->ipa_array[0], "wl.state"));
    TEST_ASSERT_EQUAL_INT32(0, wl_test_awb_fixed(&t));
    TEST_ESP_OK(esp_ipa_pipeline_destroy(t.handle));

#if CONFIG_ESP_IPA_IR_ALGORITHM
    /* Both switch day and night, so the pipeline is not created */
    {
        const esp_ipa_config_t *base = esp_ipa_pipeline_get_config(IPA_TARGET_NAME);
        esp_ipa_pipeline_handle_t handle = NULL;

        TEST_ASSERT_NOT_NULL(base->ir);
        wl_test_setup(&t);
        t.cfg.ir = base->ir;
        TEST_ASSERT_NOT_EQUAL(ESP_OK, esp_ipa_pipeline_create(&t.cfg, &handle));
        TEST_ASSERT_NULL(handle);
    }
#endif
}
#endif /* CONFIG_ESP_IPA_WL_ALGORITHM */

TEST_CASE("Extended configuration test", "[IPA]")
{
    esp_ipa_pipeline_handle_t handle = NULL;
    esp_ipa_metadata_t metadata = {0};
    const esp_ipa_config_t *ipa_config = esp_ipa_pipeline_get_config(IPA_TARGET_NAME);

    TEST_ESP_OK(esp_ipa_pipeline_create(ipa_config, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &s_esp_ipa_sensor, &metadata));

    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_HUE, metadata.flags & IPA_METADATA_FLAGS_HUE);
    TEST_ASSERT_EQUAL_INT32(1, metadata.hue);

    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_BR, metadata.flags & IPA_METADATA_FLAGS_BR);
    TEST_ASSERT_EQUAL_INT32(2, metadata.brightness);

    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_SR, metadata.flags & IPA_METADATA_FLAGS_SR);
    TEST_ASSERT_EQUAL_INT32(3, metadata.stats_region.left);
    TEST_ASSERT_EQUAL_INT32(4, metadata.stats_region.top);
    TEST_ASSERT_EQUAL_INT32(5, metadata.stats_region.width);
    TEST_ASSERT_EQUAL_INT32(6, metadata.stats_region.height);

    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
}

TEST_CASE("Set/Get IPAs global variable", "[IPA]")
{
    const esp_ipa_config_t *ipa_config = esp_ipa_pipeline_get_config(IPA_TARGET_NAME);
    esp_ipa_pipeline_handle_t handle = NULL;
    esp_ipa_metadata_t metadata = {0};
    const char *test_ptr1 = "test_ptr1";
    const char *test_ptr2 = "test_ptr2";
    esp_ipa_t *ipa0;
    esp_ipa_t *ipa1;

    TEST_ESP_OK(esp_ipa_pipeline_create(ipa_config, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &s_esp_ipa_sensor, &metadata));

    ipa0 = handle->ipa_array[0];
    ipa1 = handle->ipa_array[1];

    /* Typed maps are independent: same name can exist in int32/float/ptr */

    TEST_ASSERT_FALSE(esp_ipa_has_var(ipa0, "ct"));
    TEST_ASSERT_FALSE(esp_ipa_has_int32_var(ipa0, "ct"));
    TEST_ASSERT_FALSE(esp_ipa_has_float_var(ipa0, "ct"));
    TEST_ASSERT_FALSE(esp_ipa_has_ptr_var(ipa0, "ct"));

    esp_ipa_set_int32(ipa0, "ct", 1000);
    TEST_ASSERT_EQUAL_INT32(esp_ipa_get_int32(ipa0, "ct"), 1000);
    TEST_ASSERT_TRUE(esp_ipa_has_int32_var(ipa0, "ct"));
    TEST_ASSERT_FALSE(esp_ipa_has_float_var(ipa0, "ct"));
    TEST_ASSERT_FALSE(esp_ipa_has_ptr_var(ipa0, "ct"));
    TEST_ASSERT_TRUE(esp_ipa_has_var(ipa0, "ct"));

    esp_ipa_set_int32(ipa0, "ct1", 2000);
    TEST_ASSERT_EQUAL_INT32(esp_ipa_get_int32(ipa0, "ct1"), 2000);
    TEST_ASSERT_TRUE(esp_ipa_has_int32_var(ipa0, "ct1"));
    TEST_ASSERT_FALSE(esp_ipa_has_int32_var(ipa0, "ct2"));

    esp_ipa_set_int32(ipa0, "ct", 3000);
    TEST_ASSERT_EQUAL_INT32(esp_ipa_get_int32(ipa0, "ct"), 3000);

    esp_ipa_set_float(ipa0, "ct", 1.001f);
    TEST_ASSERT_EQUAL_FLOAT(esp_ipa_get_float(ipa0, "ct"), 1.001f);
    TEST_ASSERT_TRUE(esp_ipa_has_float_var(ipa0, "ct"));
    TEST_ASSERT_TRUE(esp_ipa_has_int32_var(ipa0, "ct"));
    TEST_ASSERT_EQUAL_INT32(esp_ipa_get_int32(ipa0, "ct"), 3000);

    esp_ipa_set_float(ipa0, "ct1", 1.201f);
    TEST_ASSERT_EQUAL_FLOAT(esp_ipa_get_float(ipa0, "ct1"), 1.201f);
    TEST_ASSERT_TRUE(esp_ipa_has_float_var(ipa0, "ct1"));

    esp_ipa_set_float(ipa0, "ct", 1.302f);
    TEST_ASSERT_EQUAL_FLOAT(esp_ipa_get_float(ipa0, "ct"), 1.302f);

    esp_ipa_set_ptr(ipa0, "ct", test_ptr1);
    TEST_ASSERT_EQUAL_PTR(esp_ipa_get_ptr(ipa0, "ct"), test_ptr1);
    TEST_ASSERT_TRUE(esp_ipa_has_ptr_var(ipa0, "ct"));
    TEST_ASSERT_FALSE(esp_ipa_has_ptr_var(ipa0, "ct2"));
    TEST_ASSERT_TRUE(esp_ipa_has_var(ipa0, "ct"));
    TEST_ASSERT_TRUE(esp_ipa_has_var(ipa0, "ct1"));
    TEST_ASSERT_FALSE(esp_ipa_has_var(ipa0, "ct2"));

    /* Variables are shared across IPAs in one pipeline */

    esp_ipa_set_int32(ipa0, "ct", 1000);
    TEST_ASSERT_EQUAL_INT32(esp_ipa_get_int32(ipa1, "ct"), 1000);
    TEST_ASSERT_TRUE(esp_ipa_has_int32_var(ipa1, "ct"));

    esp_ipa_set_int32(ipa1, "ct1", 2000);
    TEST_ASSERT_EQUAL_INT32(esp_ipa_get_int32(ipa0, "ct1"), 2000);

    esp_ipa_set_int32(ipa1, "ct", 3000);
    TEST_ASSERT_EQUAL_INT32(esp_ipa_get_int32(ipa0, "ct"), 3000);

    esp_ipa_set_float(ipa1, "ct", 1.001f);
    TEST_ASSERT_EQUAL_FLOAT(esp_ipa_get_float(ipa0, "ct"), 1.001f);
    TEST_ASSERT_TRUE(esp_ipa_has_float_var(ipa0, "ct"));

    esp_ipa_set_float(ipa0, "ct1", 1.201f);
    TEST_ASSERT_EQUAL_FLOAT(esp_ipa_get_float(ipa1, "ct1"), 1.201f);

    esp_ipa_set_float(ipa0, "ct", 1.302f);
    TEST_ASSERT_EQUAL_FLOAT(esp_ipa_get_float(ipa1, "ct"), 1.302f);

    TEST_ASSERT_TRUE(esp_ipa_has_var(ipa0, "ct"));
    TEST_ASSERT_TRUE(esp_ipa_has_var(ipa0, "ct1"));
    TEST_ASSERT_FALSE(esp_ipa_has_var(ipa0, "ct2"));

    TEST_ASSERT_TRUE(esp_ipa_has_var(ipa1, "ct"));
    TEST_ASSERT_TRUE(esp_ipa_has_var(ipa1, "ct1"));
    TEST_ASSERT_FALSE(esp_ipa_has_var(ipa1, "ct2"));

    esp_ipa_set_ptr(ipa0, test_ptr1, test_ptr1);
    esp_ipa_set_ptr(ipa1, test_ptr2, test_ptr2);
    TEST_ASSERT_EQUAL_PTR(esp_ipa_get_ptr(ipa1, test_ptr1), test_ptr1);
    TEST_ASSERT_EQUAL_PTR(esp_ipa_get_ptr(ipa0, test_ptr2), test_ptr2);
    TEST_ASSERT_TRUE(esp_ipa_has_ptr_var(ipa0, test_ptr1));
    TEST_ASSERT_TRUE(esp_ipa_has_ptr_var(ipa1, test_ptr2));

    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
}

TEST_CASE("Customized IPA Process", "[IPA]")
{
    const int counted = 1000;
    const esp_ipa_config_t *ipa_config = esp_ipa_pipeline_get_config(IPA_TARGET_NAME);
    esp_ipa_pipeline_handle_t handle = NULL;
    esp_ipa_stats_t stats = {0};
    esp_ipa_metadata_t metadata = {0};
    int32_t int_val = 0;
    float float_val = 0.01;

    TEST_ESP_OK(esp_ipa_pipeline_create(ipa_config, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &s_esp_ipa_sensor, &metadata));

    TEST_ASSERT_EQUAL_INT32(esp_ipa_get_int32(handle->ipa_array[0], "esp_ipa_customized_0_val"), int_val);
    TEST_ASSERT_EQUAL_FLOAT(esp_ipa_get_float(handle->ipa_array[0], "esp_ipa_customized_1_val"), float_val);

    for (int i = 0; i < counted; i++) {
        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));

        int_val += 1;
        float_val += 0.01;
        TEST_ASSERT_EQUAL_INT32(esp_ipa_get_int32(handle->ipa_array[0], "esp_ipa_customized_0_val"), int_val);
        TEST_ASSERT_EQUAL_FLOAT(esp_ipa_get_float(handle->ipa_array[0], "esp_ipa_customized_1_val"), float_val);
    }

    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
}

TEST_CASE("Auto focus test", "[IPA]")
{
    esp_ipa_pipeline_handle_t handle = NULL;
    esp_ipa_metadata_t metadata = {0};
    const esp_ipa_config_t *ipa_config;

    ipa_config = esp_ipa_pipeline_get_config(IPA_TARGET_NAME);
    TEST_ESP_OK(esp_ipa_pipeline_create(ipa_config, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &s_esp_ipa_sensor, &metadata));

    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_AF, metadata.flags & IPA_METADATA_FLAGS_AF);
    TEST_ASSERT_EQUAL_INT32(11,  metadata.af.edge_thresh);
    TEST_ASSERT_EQUAL_INT32(11,  ipa_config->af->l1_scan_points_num);
    TEST_ASSERT_EQUAL_INT32(12,  ipa_config->af->l2_scan_points_num);
    TEST_ASSERT_EQUAL_FLOAT(1.6,  ipa_config->af->definition_high_threshold_ratio);
    TEST_ASSERT_EQUAL_FLOAT(0.6,  ipa_config->af->definition_low_threshold_ratio);
    TEST_ASSERT_EQUAL_FLOAT(1.6,  ipa_config->af->luminance_high_threshold_ratio);
    TEST_ASSERT_EQUAL_FLOAT(0.6,  ipa_config->af->luminance_low_threshold_ratio);
    TEST_ASSERT_EQUAL_INT32(500,  ipa_config->af->max_change_time);
    TEST_ASSERT_EQUAL_INT32(500,  ipa_config->af->max_pos);
    TEST_ASSERT_EQUAL_INT32(50,  metadata.af.windows[0].top_left.x);
    TEST_ASSERT_EQUAL_INT32(100, metadata.af.windows[0].top_left.y);
    TEST_ASSERT_EQUAL_INT32(149, metadata.af.windows[0].btm_right.x);
    TEST_ASSERT_EQUAL_INT32(199, metadata.af.windows[0].btm_right.y);
    TEST_ASSERT_EQUAL_INT32(150, metadata.af.windows[1].top_left.x);
    TEST_ASSERT_EQUAL_INT32(200, metadata.af.windows[1].top_left.y);
    TEST_ASSERT_EQUAL_INT32(249, metadata.af.windows[1].btm_right.x);
    TEST_ASSERT_EQUAL_INT32(299, metadata.af.windows[1].btm_right.y);
    TEST_ASSERT_EQUAL_INT32(250, metadata.af.windows[2].top_left.x);
    TEST_ASSERT_EQUAL_INT32(300, metadata.af.windows[2].top_left.y);
    TEST_ASSERT_EQUAL_INT32(349, metadata.af.windows[2].btm_right.x);
    TEST_ASSERT_EQUAL_INT32(399, metadata.af.windows[2].btm_right.y);
    TEST_ASSERT_EQUAL_INT32(1, ipa_config->af->weight_table[0]);
    TEST_ASSERT_EQUAL_INT32(10, ipa_config->af->weight_table[1]);
    TEST_ASSERT_EQUAL_INT32(100, ipa_config->af->weight_table[2]);

    {
        const uint32_t frame = 1000;
        const uint32_t spot = frame / 5;
        const uint32_t left = 200 - spot / 2;
        const uint32_t top = 250 - spot / 2;
        esp_ipa_af_windows_t custom = {0};
        esp_ipa_af_windows_t got;
        esp_ipa_stats_t stats = {0};

        for (int i = 0; i < ISP_AF_WINDOW_NUM; i++) {
            custom.windows[i].top_left.x = left;
            custom.windows[i].top_left.y = top;
            custom.windows[i].btm_right.x = left + spot - 1;
            custom.windows[i].btm_right.y = top + spot - 1;
        }
        TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AF_S_WINDOWS, &custom));
        TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AF_G_WINDOWS, &got));
        for (int i = 0; i < ISP_AF_WINDOW_NUM; i++) {
            TEST_ASSERT_EQUAL_UINT32(left, got.windows[i].top_left.x);
            TEST_ASSERT_EQUAL_UINT32(top, got.windows[i].top_left.y);
            TEST_ASSERT_EQUAL_UINT32(left + spot - 1, got.windows[i].btm_right.x);
            TEST_ASSERT_EQUAL_UINT32(top + spot - 1, got.windows[i].btm_right.y);
        }

        stats.flags = IPA_STATS_FLAGS_AF;
        metadata.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
        /* First AF stats after S_WINDOWS are dropped while ISP windows settle. */
        TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_AF, metadata.flags & IPA_METADATA_FLAGS_AF);
        TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_FP);
        TEST_ASSERT_EQUAL_UINT32(left, metadata.af.windows[0].top_left.x);
        TEST_ASSERT_EQUAL_UINT32(top, metadata.af.windows[0].top_left.y);

        metadata.flags = 0;
        TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
        TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_FP, metadata.flags & IPA_METADATA_FLAGS_FP);

        TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AF_S_RESET, NULL));
        TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AF_G_WINDOWS, &got));
        TEST_ASSERT_EQUAL_INT32(50, got.windows[0].top_left.x);
        TEST_ASSERT_EQUAL_INT32(100, got.windows[0].top_left.y);
        TEST_ASSERT_EQUAL_INT32(150, got.windows[1].top_left.x);
        TEST_ASSERT_EQUAL_INT32(250, got.windows[2].top_left.x);

        esp_ipa_af_window_weight_t wt;
        TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AF_G_WINDOW_WEIGHT, &wt));
        TEST_ASSERT_EQUAL_UINT8(1, wt.weight[0]);
        TEST_ASSERT_EQUAL_UINT8(10, wt.weight[1]);
        TEST_ASSERT_EQUAL_UINT8(100, wt.weight[2]);
        wt.weight[0] = 5;
        wt.weight[1] = 6;
        wt.weight[2] = 7;
        TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AF_S_WINDOW_WEIGHT, &wt));
        memset(&wt, 0, sizeof(wt));
        TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AF_G_WINDOW_WEIGHT, &wt));
        TEST_ASSERT_EQUAL_UINT8(5, wt.weight[0]);
        TEST_ASSERT_EQUAL_UINT8(6, wt.weight[1]);
        TEST_ASSERT_EQUAL_UINT8(7, wt.weight[2]);

        custom.windows[0].top_left.x = 10;
        custom.windows[0].top_left.y = 20;
        custom.windows[0].btm_right.x = 30;
        custom.windows[0].btm_right.y = 40;
        custom.windows[1] = custom.windows[0];
        custom.windows[2] = custom.windows[0];
        TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AF_S_WINDOWS, &custom));
        TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AF_G_WINDOWS, &got));
        TEST_ASSERT_EQUAL_UINT32(10, got.windows[0].top_left.x);
        TEST_ASSERT_EQUAL_UINT32(40, got.windows[0].btm_right.y);

        for (int i = 0; i < ISP_AF_WINDOW_NUM; i++) {
            custom.windows[i].top_left.x = 40;
            custom.windows[i].top_left.y = 50;
            custom.windows[i].btm_right.x = 119;
            custom.windows[i].btm_right.y = 109;
        }
        TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AF_S_WINDOWS, &custom));
        TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AF_G_WINDOWS, &got));
        for (int i = 0; i < ISP_AF_WINDOW_NUM; i++) {
            TEST_ASSERT_EQUAL_UINT32(40, got.windows[i].top_left.x);
            TEST_ASSERT_EQUAL_UINT32(50, got.windows[i].top_left.y);
            TEST_ASSERT_EQUAL_UINT32(119, got.windows[i].btm_right.x);
            TEST_ASSERT_EQUAL_UINT32(109, got.windows[i].btm_right.y);
        }

        custom.windows[0].top_left.x = 40;
        custom.windows[0].btm_right.x = 30;
        TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, esp_ipa_pipeline_ioctl(handle, ESP_IPA_AF_S_WINDOWS, &custom));

        custom.windows[0].top_left.x = 40;
        custom.windows[0].top_left.y = 50;
        custom.windows[0].btm_right.x = 4095;
        custom.windows[0].btm_right.y = 109;
        custom.windows[1] = custom.windows[0];
        custom.windows[2] = custom.windows[0];
        TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, esp_ipa_pipeline_ioctl(handle, ESP_IPA_AF_S_WINDOWS, &custom));

        TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AF_S_RESET, NULL));
        TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AF_G_WINDOWS, &got));
        TEST_ASSERT_EQUAL_INT32(50, got.windows[0].top_left.x);
        TEST_ASSERT_EQUAL_INT32(150, got.windows[1].top_left.x);
        TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AF_G_WINDOW_WEIGHT, &wt));
        TEST_ASSERT_EQUAL_UINT8(1, wt.weight[0]);
        TEST_ASSERT_EQUAL_UINT8(10, wt.weight[1]);
        TEST_ASSERT_EQUAL_UINT8(100, wt.weight[2]);
    }

    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));

    ipa_config = esp_ipa_pipeline_get_config(IPA_TARGET_NAME_2);
    TEST_ESP_OK(esp_ipa_pipeline_create(ipa_config, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &s_esp_ipa_sensor, &metadata));

    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_AF, metadata.flags & IPA_METADATA_FLAGS_AF);
    TEST_ASSERT_EQUAL_INT32(12,  metadata.af.edge_thresh);
    TEST_ASSERT_EQUAL_INT32(11,  ipa_config->af->l1_scan_points_num);
    TEST_ASSERT_EQUAL_INT32(12,  ipa_config->af->l2_scan_points_num);
    TEST_ASSERT_EQUAL_FLOAT(1.6,  ipa_config->af->definition_high_threshold_ratio);
    TEST_ASSERT_EQUAL_FLOAT(0.6,  ipa_config->af->definition_low_threshold_ratio);
    TEST_ASSERT_EQUAL_FLOAT(1.6,  ipa_config->af->luminance_high_threshold_ratio);
    TEST_ASSERT_EQUAL_FLOAT(0.6,  ipa_config->af->luminance_low_threshold_ratio);
    TEST_ASSERT_EQUAL_INT32(500,  ipa_config->af->max_change_time);
    TEST_ASSERT_EQUAL_INT32(500,  ipa_config->af->max_pos);
    TEST_ASSERT_EQUAL_INT32(50,  metadata.af.windows[0].top_left.x);
    TEST_ASSERT_EQUAL_INT32(100, metadata.af.windows[0].top_left.y);
    TEST_ASSERT_EQUAL_INT32(149, metadata.af.windows[0].btm_right.x);
    TEST_ASSERT_EQUAL_INT32(199, metadata.af.windows[0].btm_right.y);
    TEST_ASSERT_EQUAL_INT32(2, metadata.af.windows[1].top_left.x);
    TEST_ASSERT_EQUAL_INT32(2, metadata.af.windows[1].top_left.y);
    TEST_ASSERT_EQUAL_INT32(5, metadata.af.windows[1].btm_right.x);
    TEST_ASSERT_EQUAL_INT32(5, metadata.af.windows[1].btm_right.y);
    TEST_ASSERT_EQUAL_INT32(2, metadata.af.windows[2].top_left.x);
    TEST_ASSERT_EQUAL_INT32(2, metadata.af.windows[2].top_left.y);
    TEST_ASSERT_EQUAL_INT32(5, metadata.af.windows[2].btm_right.x);
    TEST_ASSERT_EQUAL_INT32(5, metadata.af.windows[2].btm_right.y);
    TEST_ASSERT_EQUAL_INT32(1, ipa_config->af->weight_table[0]);
    TEST_ASSERT_EQUAL_INT32(0, ipa_config->af->weight_table[1]);
    TEST_ASSERT_EQUAL_INT32(0, ipa_config->af->weight_table[2]);

    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
}

TEST_CASE("IOCTL set/get test", "[IPA]")
{
    esp_ipa_pipeline_handle_t handle = NULL;
    esp_ipa_metadata_t metadata = {0};
    const esp_ipa_config_t *ipa_config = esp_ipa_pipeline_get_config(IPA_TARGET_NAME);

    TEST_ESP_OK(esp_ipa_pipeline_create(ipa_config, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &s_esp_ipa_sensor, &metadata));

    /**
     * Test AGC status get and set, the initial status is 1, so the get status should be 1.
     * After set status to 0, the get status should be 0.
     */
    int status = 0;
    TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AGC_G_STATUS, &status));
    TEST_ASSERT_EQUAL_INT32(1, status);

    status = 0;
    TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AGC_S_STATUS, &status));
    TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_AGC_G_STATUS, &status));
    TEST_ASSERT_EQUAL_INT32(0, status);

    /**
     * Saturation runs by default.
     * ESP_IPA_ACC_S_SAT_STATUS 0 stops later saturation updates.
     */
    esp_ipa_stats_t stats = {0};
    int sat_status = 0;
    uint32_t kept_saturation;

    TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_ACC_G_SAT_STATUS, &sat_status));
    TEST_ASSERT_EQUAL_INT32(1, sat_status);

    esp_ipa_set_int32(handle->ipa_array[0], "ct", 1510);
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_ST, metadata.flags & IPA_METADATA_FLAGS_ST);
    TEST_ASSERT_EQUAL_HEX32(2, metadata.saturation);

    sat_status = 0;
    TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_ACC_S_SAT_STATUS, &sat_status));
    TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_ACC_G_SAT_STATUS, &sat_status));
    TEST_ASSERT_EQUAL_INT32(0, sat_status);

    kept_saturation = metadata.saturation;
    esp_ipa_set_int32(handle->ipa_array[0], "ct", 4510);
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(0, metadata.flags & IPA_METADATA_FLAGS_ST);
    TEST_ASSERT_EQUAL_HEX32(kept_saturation, metadata.saturation);

    sat_status = 1;
    TEST_ESP_OK(esp_ipa_pipeline_ioctl(handle, ESP_IPA_ACC_S_SAT_STATUS, &sat_status));
    metadata.flags = 0;
    TEST_ESP_OK(esp_ipa_pipeline_process(handle, &stats, &s_esp_ipa_sensor, &metadata));
    TEST_ASSERT_EQUAL_HEX32(IPA_METADATA_FLAGS_ST, metadata.flags & IPA_METADATA_FLAGS_ST);
    TEST_ASSERT_EQUAL_HEX32(5, metadata.saturation);

    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
}

typedef struct {
    esp_ipa_pipeline_handle_t handle;
    const esp_ipa_stats_t *stats;
    esp_ipa_metadata_t *metadata;
    int64_t duration_us;
    int64_t start_us;
} ipa_mt_thread_ctx_t;

static void *ipa_mt_process_thread(void *arg)
{
    ipa_mt_thread_ctx_t *ctx = arg;

    while (esp_timer_get_time() - ctx->start_us < ctx->duration_us) {
        assert(esp_ipa_pipeline_process(ctx->handle, ctx->stats, &s_esp_ipa_sensor, ctx->metadata) == ESP_OK);
    }

    return NULL;
}

static void *ipa_mt_ioctl_read_thread(void *arg)
{
    ipa_mt_thread_ctx_t *ctx = arg;
    int status = 0;

    while (esp_timer_get_time() - ctx->start_us < ctx->duration_us) {
        assert(esp_ipa_pipeline_ioctl(ctx->handle, ESP_IPA_AGC_G_STATUS, &status) == ESP_OK);
    }

    return NULL;
}

static void *ipa_mt_ioctl_write_thread(void *arg)
{
    ipa_mt_thread_ctx_t *ctx = arg;
    int status = 0;

    while (esp_timer_get_time() - ctx->start_us < ctx->duration_us) {
        assert(esp_ipa_pipeline_ioctl(ctx->handle, ESP_IPA_AGC_S_STATUS, &status) == ESP_OK);
        status ^= 1;
    }

    return NULL;
}

TEST_CASE("IOCTL multiple threads test", "[IPA]")
{
    esp_ipa_pipeline_handle_t handle = NULL;
    esp_ipa_metadata_t metadata = {0};
    esp_ipa_stats_t stats = {0};
    const esp_ipa_config_t *ipa_config = esp_ipa_pipeline_get_config(IPA_TARGET_NAME);

    TEST_ESP_OK(esp_ipa_pipeline_create(ipa_config, &handle));
    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &s_esp_ipa_sensor, &metadata));

    /* case1: t0 process 2s, t1 ioctl read 2s, t2 ioctl write 2s */
    pthread_t t0;
    pthread_t t1;
    pthread_t t2;
    int64_t start_us = esp_timer_get_time();
    ipa_mt_thread_ctx_t ctx0 = {
        .handle = handle,
        .stats = &stats,
        .metadata = &metadata,
        .duration_us = 2 * 1000000LL,
        .start_us = start_us,
    };
    ipa_mt_thread_ctx_t ctx1 = {
        .handle = handle,
        .duration_us = 2 * 1000000LL,
        .start_us = start_us,
    };
    ipa_mt_thread_ctx_t ctx2 = {
        .handle = handle,
        .duration_us = 2 * 1000000LL,
        .start_us = start_us,
    };

    TEST_ASSERT_EQUAL(0, pthread_create(&t0, NULL, ipa_mt_process_thread, &ctx0));
    TEST_ASSERT_EQUAL(0, pthread_create(&t1, NULL, ipa_mt_ioctl_read_thread, &ctx1));
    TEST_ASSERT_EQUAL(0, pthread_create(&t2, NULL, ipa_mt_ioctl_write_thread, &ctx2));

    TEST_ASSERT_EQUAL(0, pthread_join(t0, NULL));
    TEST_ASSERT_EQUAL(0, pthread_join(t1, NULL));
    TEST_ASSERT_EQUAL(0, pthread_join(t2, NULL));

    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
}

TEST_CASE("pipeline state get and set", "[IPA][STATE]")
{
    esp_ipa_metadata_t metadata = {0};
    esp_ipa_metadata_t restored = {0};
    esp_ipa_pipeline_handle_t handle = NULL;
    const esp_ipa_config_t *ipa_config = esp_ipa_pipeline_get_config(IPA_TARGET_NAME);
    esp_ipa_sensor_t bad_sensor = s_esp_ipa_sensor;
    esp_ipa_state_t *state;
    esp_ipa_state_t *again;
    uint32_t modules;
    uint32_t width;

    state = calloc(1, sizeof(*state));
    again = calloc(1, sizeof(*again));
    TEST_ASSERT_NOT_NULL(state);
    TEST_ASSERT_NOT_NULL(again);

    TEST_ESP_OK(esp_ipa_pipeline_create(ipa_config, &handle));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, esp_ipa_pipeline_get_state(NULL, &s_esp_ipa_sensor, state));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, esp_ipa_pipeline_get_state(handle, NULL, state));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, esp_ipa_pipeline_get_state(handle, &s_esp_ipa_sensor, NULL));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, esp_ipa_pipeline_set_state(NULL, state, &s_esp_ipa_sensor, &metadata));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, esp_ipa_pipeline_set_state(handle, NULL, &s_esp_ipa_sensor, &metadata));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, esp_ipa_pipeline_set_state(handle, state, NULL, &metadata));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, esp_ipa_pipeline_set_state(handle, state, &s_esp_ipa_sensor, NULL));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, esp_ipa_pipeline_get_state(handle, &s_esp_ipa_sensor, state));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, esp_ipa_pipeline_set_state(handle, state, &s_esp_ipa_sensor, &metadata));

    TEST_ESP_OK(esp_ipa_pipeline_init(handle, &s_esp_ipa_sensor, &metadata));
    TEST_ESP_OK(esp_ipa_pipeline_get_state(handle, &s_esp_ipa_sensor, state));
    TEST_ASSERT_EQUAL_UINT32(ESP_IPA_STATE_VERSION, state->version);
    TEST_ASSERT_EQUAL_UINT32(ipa_config->version, state->config_version);
    TEST_ASSERT_EQUAL_UINT32(s_esp_ipa_sensor.width, state->width);
    TEST_ASSERT_EQUAL_UINT32(s_esp_ipa_sensor.height, state->height);
    modules = ESP_IPA_STATE_MOD_AGC | ESP_IPA_STATE_MOD_ATC | ESP_IPA_STATE_MOD_ADN |
              ESP_IPA_STATE_MOD_DPC | ESP_IPA_STATE_MOD_IR | ESP_IPA_STATE_MOD_AEN |
              ESP_IPA_STATE_MOD_ACC | ESP_IPA_STATE_MOD_AF | ESP_IPA_STATE_MOD_IAN |
              ESP_IPA_STATE_MOD_AWB;
    TEST_ASSERT_EQUAL_UINT32(modules, state->modules);

    restored.exposure = 123;
    width = state->width;
    state->width = width + 1;
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_CRC,
                      esp_ipa_pipeline_set_state(handle, state, &s_esp_ipa_sensor, &restored));
    TEST_ASSERT_EQUAL_UINT32(123, restored.exposure);
    state->width = width;

    state->version = 1;
    restored.flags = 0;
    restored.lsc.enable = false;
    restored.lsc.gain_r = NULL;
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_VERSION,
                      esp_ipa_pipeline_set_state(handle, state, &s_esp_ipa_sensor, &restored));
    TEST_ASSERT_EQUAL_HEX32(0, restored.flags & IPA_METADATA_FLAGS_LSC);
    TEST_ASSERT_FALSE(restored.lsc.enable);
    TEST_ASSERT_NULL(restored.lsc.gain_r);
    TEST_ASSERT_EQUAL_UINT32(123, restored.exposure);

    /* Pre-slow-shutter AGC layout (no full_max_exposure) used version 3. */
    state->version = 3;
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_VERSION,
                      esp_ipa_pipeline_set_state(handle, state, &s_esp_ipa_sensor, &restored));
    TEST_ASSERT_EQUAL_UINT32(123, restored.exposure);

    state->version = ESP_IPA_STATE_VERSION;
    bad_sensor.width += 1;
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE,
                      esp_ipa_pipeline_set_state(handle, state, &bad_sensor, &restored));
    TEST_ASSERT_EQUAL_UINT32(123, restored.exposure);

    memset(&restored, 0, sizeof(restored));
    TEST_ESP_OK(esp_ipa_pipeline_set_state(handle, state, &s_esp_ipa_sensor, &restored));
    metadata = restored;
    memset(&restored, 0, sizeof(restored));
    TEST_ESP_OK(esp_ipa_pipeline_set_state(handle, state, &s_esp_ipa_sensor, &restored));
    TEST_ASSERT_EQUAL_UINT32(metadata.flags, restored.flags);
    TEST_ASSERT_EQUAL_UINT32(metadata.exposure, restored.exposure);
    TEST_ASSERT_EQUAL_FLOAT(metadata.gain, restored.gain);
    TEST_ASSERT_EQUAL_FLOAT(metadata.red_gain, restored.red_gain);
    TEST_ASSERT_EQUAL_FLOAT(metadata.blue_gain, restored.blue_gain);
    TEST_ASSERT_TRUE(restored.flags & IPA_METADATA_FLAGS_ET);

    TEST_ESP_OK(esp_ipa_pipeline_get_state(handle, &s_esp_ipa_sensor, again));
    TEST_ASSERT_EQUAL_MEMORY(state, again, sizeof(*state));

    free(again);
    free(state);
    TEST_ESP_OK(esp_ipa_pipeline_destroy(handle));
}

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
