/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

#define AS7341_I2C_ADDR                     0x39
/* ID[7:2] = 001001b → 0x24; ignore reserved [1:0] */
#define AS7341_CHIP_ID                      0x24
#define AS7341_CHIP_ID_MASK                 0xFC

#define AS7341_REG_ENABLE                   0x80
#define AS7341_REG_ATIME                    0x81
#define AS7341_REG_WTIME                    0x83
#define AS7341_REG_AUXID                    0x90
#define AS7341_REG_REVID                    0x91
#define AS7341_REG_ID                       0x92
#define AS7341_REG_STATUS                   0x93
#define AS7341_REG_ASTATUS                  0x94
#define AS7341_REG_CH0_DATA_L               0x95
#define AS7341_REG_STATUS2                  0xA3
#define AS7341_REG_STATUS3                  0xA4
#define AS7341_REG_STATUS6                  0xA7
#define AS7341_REG_CFG0                     0xA9
#define AS7341_REG_CFG1                     0xAA
#define AS7341_REG_CFG3                     0xAC
#define AS7341_REG_CFG6                     0xAF
#define AS7341_REG_CFG8                     0xB1
#define AS7341_REG_CFG9                     0xB2
#define AS7341_REG_CFG10                    0xB3
#define AS7341_REG_ASTEP_L                  0xCA
#define AS7341_REG_ASTEP_H                  0xCB
#define AS7341_REG_AGC_GAIN_MAX             0xCF
#define AS7341_REG_AZ_CONFIG                0xD6
#define AS7341_REG_FIFO_CFG0                0xD7
#define AS7341_REG_FD_TIME1                 0xD8
#define AS7341_REG_FD_TIME2                 0xDA
#define AS7341_REG_FD_STATUS                0xDB

/* AGC_GAIN_MAX: [7:4]=FD max (0..10), [3:0]=spectral max */
#define AS7341_AGC_FD_GAIN_MAX_MASK         0xF0
#define AS7341_AGC_FD_GAIN_MAX_512X         (10 << 4)
#define AS7341_REG_INTENAB                  0xF9
#define AS7341_REG_CONTROL                  0xFA
#define AS7341_REG_FIFO_MAP                 0xFC
#define AS7341_REG_FIFO_LVL                 0xFD
#define AS7341_REG_FDATA_L                  0xFE
#define AS7341_REG_FDATA_H                  0xFF

/* ENABLE bits */
#define AS7341_ENABLE_PON                   (1 << 0)
#define AS7341_ENABLE_SP_EN                 (1 << 1)
#define AS7341_ENABLE_WEN                   (1 << 3)
#define AS7341_ENABLE_SMUXEN                (1 << 4)
#define AS7341_ENABLE_FDEN                  (1 << 6)

/* CFG0 bits */
#define AS7341_CFG0_REG_BANK                (1 << 4)

/* CFG6 SMUX_CMD[4:3] */
#define AS7341_CFG6_SMUX_CMD_ROM            (0 << 3)
#define AS7341_CFG6_SMUX_CMD_READ           (1 << 3)
#define AS7341_CFG6_SMUX_CMD_WRITE          (2 << 3)

/* CFG8 bits — disable on-chip AGC; host auto-ACQ handles gain/tint */
#define AS7341_CFG8_SP_AGC                  (1 << 2)
#define AS7341_CFG8_FD_AGC                  (1 << 3)

/* CFG9 bits — SparkFun enables SIEN_SMUX before FD SMUX */
#define AS7341_CFG9_SIEN_SMUX               (1 << 4)
#define AS7341_CFG9_SIEN_FD                 (1 << 6)

/* CFG10 bits */
#define AS7341_CFG10_FD_PERS_MASK           (0x7)

/* INTENAB bits */
#define AS7341_INTENAB_SIEN                 (1 << 0)

/* STATUS2 bits */
#define AS7341_STATUS2_AVALID               (1 << 6)

/* STATUS6 bits — FD_TRIG latches when FDEN timing is illegal */
#define AS7341_STATUS6_FD_TRIG              (1 << 4)

/* ASTATUS bits */
#define AS7341_ASTATUS_ASAT                 (1 << 7)

/* FD_STATUS bits (W1C on VALID / 100/120 VALID / SAT) */
#define AS7341_FD_STATUS_100HZ              (1 << 0)
#define AS7341_FD_STATUS_120HZ              (1 << 1)
#define AS7341_FD_STATUS_100HZ_VALID        (1 << 2)
#define AS7341_FD_STATUS_120HZ_VALID        (1 << 3)
#define AS7341_FD_STATUS_SAT                (1 << 4)
#define AS7341_FD_STATUS_VALID              (1 << 5)

/* AGAIN encoding (CFG1[4:0]), max 512x */
#define AS7341_AGAIN_0_5X                   0
#define AS7341_AGAIN_1X                     1
#define AS7341_AGAIN_2X                     2
#define AS7341_AGAIN_4X                     3
#define AS7341_AGAIN_8X                     4
#define AS7341_AGAIN_16X                    5
#define AS7341_AGAIN_32X                    6
#define AS7341_AGAIN_64X                    7
#define AS7341_AGAIN_128X                   8
#define AS7341_AGAIN_256X                   9
#define AS7341_AGAIN_512X                   10

#ifdef __cplusplus
}
#endif
