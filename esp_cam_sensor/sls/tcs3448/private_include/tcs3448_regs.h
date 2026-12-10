/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

#define TCS3448_I2C_ADDR                    0x59
#define TCS3448_CHIP_ID                     0x81

/* Register bank 1 (REG_BANK = 1) */
#define TCS3448_REG_AUXID                   0x58
#define TCS3448_REG_REVID                   0x59
#define TCS3448_REG_ID                      0x5A
#define TCS3448_REG_CFG10                   0x65
#define TCS3448_REG_CFG12                   0x66
#define TCS3448_REG_GPIO                    0x6B

/* Register bank 0 (REG_BANK = 0) */
#define TCS3448_REG_ENABLE                  0x80
#define TCS3448_REG_ATIME                   0x81
#define TCS3448_REG_WTIME                   0x83
#define TCS3448_REG_STATUS                  0x93
#define TCS3448_REG_ASTATUS                 0x94
#define TCS3448_REG_ADATA0_L                0x95
#define TCS3448_REG_STATUS2                 0x90
#define TCS3448_REG_STATUS3                 0x91
#define TCS3448_REG_STATUS5                 0xBB
#define TCS3448_REG_STATUS4                 0xBC
#define TCS3448_REG_CFG0                    0xBF
#define TCS3448_REG_CFG1                    0xC6
#define TCS3448_REG_CFG3                    0xC7
#define TCS3448_REG_CFG6                    0xF5
#define TCS3448_REG_CFG8                    0xC9
#define TCS3448_REG_CFG9                    0xCA
#define TCS3448_REG_ASTEP_L                 0xD4
#define TCS3448_REG_ASTEP_H                 0xD5
#define TCS3448_REG_CFG20                   0xD6
#define TCS3448_REG_LED                     0xCD
#define TCS3448_REG_FD_CFG0                 0xDF
#define TCS3448_REG_FD_TIME1                0xE0
#define TCS3448_REG_FD_TIME2                0xE2
#define TCS3448_REG_FD_STATUS               0xE3
#define TCS3448_REG_INTENAB                 0xF9
#define TCS3448_REG_CONTROL                 0xFA
#define TCS3448_REG_FIFO_MAP                0xFC
#define TCS3448_REG_FIFO_LVL                0xFD
#define TCS3448_REG_FDATA_L                 0xFE
#define TCS3448_REG_FDATA_H                 0xFF

/* ENABLE bits */
#define TCS3448_ENABLE_PON                  (1 << 0)
#define TCS3448_ENABLE_ALS_EN               (1 << 1)
#define TCS3448_ENABLE_WEN                  (1 << 3)
#define TCS3448_ENABLE_SMUXEN               (1 << 4)
#define TCS3448_ENABLE_FDEN                 (1 << 6)

/* CFG0 bits */
#define TCS3448_CFG0_REG_BANK               (1 << 4)

/* STATUS2 bits */
#define TCS3448_STATUS2_AVALID              (1 << 6)

/* ASTATUS bits */
#define TCS3448_ASTATUS_ASAT                (1 << 7)

/* FD_STATUS bits */
#define TCS3448_FD_STATUS_100HZ             (1 << 0)
#define TCS3448_FD_STATUS_120HZ             (1 << 1)
#define TCS3448_FD_STATUS_100HZ_VALID       (1 << 2)
#define TCS3448_FD_STATUS_120HZ_VALID       (1 << 3)
#define TCS3448_FD_STATUS_SAT               (1 << 4)
#define TCS3448_FD_STATUS_VALID             (1 << 5)

/* CONTROL bits */
#define TCS3448_CONTROL_SOFT_RESET          (1 << 3)

/* CFG20 auto_smux */
#define TCS3448_AUTO_SMUX_6CH               0
#define TCS3448_AUTO_SMUX_12CH              2
#define TCS3448_AUTO_SMUX_18CH              3

/* AGAIN encoding (CFG1) */
#define TCS3448_AGAIN_0_5X                  0
#define TCS3448_AGAIN_1X                    1
#define TCS3448_AGAIN_2X                    2
#define TCS3448_AGAIN_4X                    3
#define TCS3448_AGAIN_8X                    4
#define TCS3448_AGAIN_16X                   5
#define TCS3448_AGAIN_32X                   6
#define TCS3448_AGAIN_64X                   7
#define TCS3448_AGAIN_128X                  8
#define TCS3448_AGAIN_256X                  9
#define TCS3448_AGAIN_512X                  10
#define TCS3448_AGAIN_1024X                 11
#define TCS3448_AGAIN_2048X                 12

#ifdef __cplusplus
}
#endif
