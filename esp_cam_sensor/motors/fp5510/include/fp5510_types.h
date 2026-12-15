/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * FP5510 VCM actuator motor command type definition.
 */
typedef union {
    struct {
        uint16_t ml   : 2;  /*!< Step period control (ML[1:0]) */
        uint16_t ms   : 2;  /*!< Codes per step control (MS[1:0]) */
        uint16_t d    : 10; /*!< DAC Code data (D[9:0]) */
        uint16_t busy : 1;  /*!< Busy bit must keep "L" (0) at writing operation */
        uint16_t pd   : 1;  /*!< 0: Normal operation mode, 1: Power down mode */
    };
    struct {
        uint16_t byte2 : 8;
        uint16_t byte1 : 8;
    };
    uint16_t val;
} fp5510_data_type_t;

#ifdef __cplusplus
}
#endif
