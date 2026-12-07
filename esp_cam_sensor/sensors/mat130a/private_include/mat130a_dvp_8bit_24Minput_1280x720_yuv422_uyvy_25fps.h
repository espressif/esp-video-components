/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/****************************************************
Copyright (C), 2026, MetaSilicon Tech. Co., Ltd.
All rights reserved.
****************************************************/

#pragma once

/*
 * Metadata for the vendor DVP firmware profile already stored in the
 * module Flash (1280x720@25fps YUV422 UYVY). The driver does not load
 * register tables; select this format only when the module firmware matches.
 * PCLK_HZ is documented for bandwidth/selection reference.
 * The supplied MIPI INI is not valid for this DVP profile.
 */
#define MAT130A_DVP_1280X720_25FPS_XCLK_HZ 24000000U
#define MAT130A_DVP_1280X720_25FPS_PCLK_HZ 78000000U
#define MAT130A_DVP_1280X720_25FPS_WIDTH   1280U
#define MAT130A_DVP_1280X720_25FPS_HEIGHT  720U
#define MAT130A_DVP_1280X720_25FPS_FPS     25U
