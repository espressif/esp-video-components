/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include "fp5510_types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PROT_OFF (0xeca3)
#define PROT_ON  (0xdc51)

/* Two Step Control (TSC) - Equivalent to DLC Mode */
#define TSC_MC   (0x2)
#define TSC_ST   (0x17)

/* Linear Slope Control (LSC) */
#define LSC_ML   (0x1)
#define LSC_MS32 (0x3)
#define LSC_MS32_CODES_PER_STEP (0x04)
#define LSC_ST   (0x3)

#define LSC_SET_CODE(pos) ((pos << 4) | (LSC_MS32 << 2) | LSC_ML)

/* LSC Mode: ESC=0, TSC=0, MC[1:0]=0x01, ST[4:0]=0x03 (152 us step period) */
static const fp5510_data_type_t lsc_mode_mc01_st03_init_list[] = {
    {.val = PROT_OFF},
    {.val = 0xA104 | LSC_ML},
    {.val = 0xF200 | (LSC_ST << 3)},
    {.val = PROT_ON},
};

/* DLC (Two Step Control) Mode: ESC=0, TSC=1, MC[1:0]=0x02, ST[4:0]=0x17 (4.06 ms step period) */
static const fp5510_data_type_t dlc_mode_mc02_st17_init_list[] = {
    {.val = PROT_OFF},
    {.val = 0xA10C | TSC_MC},
    {.val = 0xF200 | (TSC_ST << 3)},
    {.val = PROT_ON},
};

#ifdef __cplusplus
}
#endif
