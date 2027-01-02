# Changelog

## Unreleased

- Added `ESP_CAM_SENSOR_FRAME_TIME_US` (get) and `ESP_CAM_SENSOR_FULL_MAX_EXPOSURE_VAL` (get) on SC2336/SC2337P so ISP stream-off drain and slow-shutter full-rate exposure ceiling can be read directly from the sensor driver
- Updated SC2336/SC2337P `ESP_CAM_SENSOR_FPS` (`set_fps` / `get_fps` / `query_para_desc`) to compute the sustainable minimum FPS from `VTS_MAX`, prefer `tline_ns` with 64-bit timing math, serialize VTS/exposure operations under `exposure_mutex`, safely resync or clamp exposure across partial/failed VTS or shutter writes, and return `ESP_ERR_INVALID_STATE` when timing or format is unknown
- Fixed SC2336/SC2337P `ESP_CAM_SENSOR_GROUP_EXP_GAIN` not to write gain or bitwise-OR `esp_err_t` after `set_exp_val` failure
- Updated the default SC2336 IPA configuration for ESP32-P4 ECO5 (`sc2336_default_p4_eco5.json`) to enable `slow_shutter`
- Fixed the bright-light gamma curve in the default SC2336 IPA configuration for ESP32-P4 ECO5 (`sc2336_default_p4_eco5.json`), whose x-coordinate steps were not all powers of two and were rejected by the ISP gamma driver
- Added optional `CONFIG_CAMERA_SC2336_TEST_HOOKS` (default `n`) to inject mixed/unknown VTS, shutter readback, and SCCB timing faults in unit tests
- Fixed OV5647 ISP timing (`hts`/`vts`) to match the sensor register tables (`0x380c`–`0x380f`) for each MIPI format
- Added MAT130A 1280x960@30fps DVP YUV422 (UYVY) Flash firmware profile as a mutually exclusive choice with 1280x720@25fps (default), so enum/set_format only expose the selected module profile.
- Fixed TCJ60 LED driver to deconfigure the LEDC channel on ESP-IDF >= 6.0 (clearing `occupied_pin_mask` and GPIO reservation), detach the PWM GPIO from the LEDC channel, and hold the off level (matching `CONFIG_CAM_LED_TCJ60_OUTPUT_INVERT`) on delete and post-channel-config initialization failures
- Added a menuconfig brightness mode choice (`CAM_LED_TCJ60_BRIGHTNESS_MODE`) to the TCJ60 LED driver to select between 3-level control (0 to 2) and full duty range PWM control (0 to 100%). `esp_cam_led_dev_info_t` reports `brightness_range_step` 1 for TCJ60 and IR2835
- Updated SC2337P IR IPA JSON (`sc2337p_ir.json`): 1920x1080 night LSC (`disable_gain` 20, `scale` 0.5), night Bayer filter, demosaic, sharpen, gamma 0.4545 and contrast 160; `day_keep_time_us` is 0 and `night_luma_threshold` is 4.0; wider night AWB red/blue ranges; rescaled day LSC tables; ACC saturation uses a luma table that sets saturation to 0 at low luma
- Added SC2337P `set_fps()` and aligned SC2336/SC2337P FPS/VTS handling: ceil VTS so actual FPS stays within the request, keep a stable nominal `cur_fps` for get→set, clamp exposure before shortening VTS (update `exposure_max` only after commit / hardware resync), and make `ESP_CAM_SENSOR_EXPOSURE_US` follow the dynamic VTS.
- Fixed SC2337P V4L2_CID_EXPOSURE_ABSOLUTE readback to return exposure in 100-us V4L2 units
- Fixed SC2336 V4L2_CID_EXPOSURE_ABSOLUTE readback to return exposure in 100-us V4L2 units
- Removed the duplicate ADN module from the SC202CS default IPA JSON
- Added color format conversion support to the ESP32-S3 DVP driver
- Added support for MAT130A DVP YUV sensor driver.
- Added SLS (Spectral Light Sensor) framework with AS7341 and TCS3448 drivers for spectral and on-chip 50/60 Hz flicker sampling, plus gain and integration-time control.
- Added FP5510 VCM Motor driver. `detect()` applies the Kconfig format once, stores a device-owned copy, writes the builtin default position before publishing, and serializes that write, focus reads/writes, and standby with a per-device mutex. A failed detect-time write restores write protection (or marks state unknown), and a new detect writes the builtin default position (0) after waiting 12 ms even when no PS GPIO is configured.
- Fixed DW9714 VCM Motor driver. `detect()` applies the Kconfig format once, stores a device-owned copy, writes the builtin default position before publishing, and serializes that write, focus reads/writes, and standby with a per-device mutex. A failed detect-time write restores write protection (or marks state unknown). The driver waits a full 12 ms after releasing the power pin or after VDD power-on when no shutdown GPIO is configured, preserves LSC slope bits in soft standby, and uses `memcpy` for packed V4L2 focus values.
- Rejected runtime VCM format changes for FP5510 and DW9714. Format is selected in menuconfig and applied once in `detect()`. With a valid device handle, `esp_cam_motor_set_format()` returns `ESP_ERR_NOT_SUPPORTED` whether or not a capture stream is running, including write-back of the format just read and `NULL` to reload the Kconfig default. Legacy DW9714 apps that used only a fixed mode must pick that format in menuconfig, rebuild, delete those set calls from init, and use `esp_cam_motor_get_format()` when the current format must be confirmed
- Fixed the 'af' parameter error in `os04c10_default.json`
- Added a default AF profile for SC2337P with a 400×400 statistics window.
- Added RAW12 format support in the SC035HGS driver. 

## 2.7.0

- Updated JX-H63P default IPA JSON: AWB model 2, adjusted AGC, LSC, and CCM, and an AF window of 320x240 at (160,120) that fits both 640x480 and 1280x720
- Updated SC2336 default IPA JSON for ESP32-P4 ECO5 (`sc2336_default_p4_eco5.json`).
- Added AP1511B IR-CUT driver.
- Added PT1411 ALS(Ambient Light Sensor) driver.
- Added IR2835 LED driver.
- Added TCJ60 white fill light driver dimmed by LEDC PWM, the brightness has 3 levels: off, half and full. The LEDC timer, channel, frequency and polarity are set in menuconfig.
- Added SC2337P IR control JSON file for esp_ipa.
  - The control logic relies on IR-CUT hardware currently supported by this component.
- Fixed the OV5647 camera sensor driver to use non-continuous clock and no-line-sync mode.
- Updated the minimum exposure values ​​for the SC2336 and SC2337P camera sensors.
- Updated the SC132GS default IPA JSON and added DPC configuration.
- Updated the MIT245 default IPA configuration by removing LSC and retuning AWB, AGC, CCM, denoising, gamma and sharpening parameters.
- Added `set_fps()` function to set the frame rate in the SC2336 sensor driver.
- Added JX-H63P MIPI RAW sensor driver.
- Fixed the mirror and flip settings in the OV5645 camera sensor driver.

## 2.6.0

- Added a Kconfig option to control the SC101 SCCB access delay after power-on.
- Removed the unused Reset pin in the SC101 driver.
- Added a column for notes to the list of supported camera sensors.
- Added GC4053 MIPI RAW sensor driver.
- Added MIT245 MIPI RAW sensor driver.
- Added 1280x960 format support in the driver of SC121AT.
- Added GC032A DVP YUV sensor driver.

## 2.5.0

- Added SC2337P MIPI RAW sensor driver.
- Added BF3031 DVP YUV sensor driver.
- Added SC132GS MIPI RAW sensor driver.
- Reordered camera sensors in Kconfig and README.md.
- Added 720p binning mode support to the OS04C10 driver.
- Added GC2053 MIPI RAW sensor driver.
- Added TC358743 HDMI-to-MIPI-CSI bridge driver.
- Added a Kconfig option to control the OV5640 SCCB access delay after power-on.

## 2.4.0
- Added SC2331 MIPI RAW sensor driver.
- Added OV3640 DVP JPEG sensor driver.
- Added support for SC101 yuv422 uyvy format with 640x480、480x640 resolution
- Added GC2607 MIPI RAW sensor driver.

## 2.3.0

- Added information about the document system to README.md.
- Added more output size formats to the OV3660 driver and fixed the configuration method for JPEG compression factor.
- Added SC121AT MIPI YUV sensor driver.
- Added SC1346 MIPI camera sensor driver.
- Added static store mode for camera sensor and motor detection.

- Adjust AWB configuration in sc2336_default_p4_eco5.json for better white balance stability

- Fixed the macro definition representing automatic detection in the OV9281 driver.
- Fixed the description of the interface in the readme document for SC030IOT.

## 2.2.0

- Improve camera sensor json configuration files.
  - Decreased the color temperature speed, step, and AWB gain adjustment step to solve the problem of image flicker caused by sudden changes in color temperature.
  - Re-tuned CCM matrices, AWB CT/RG-BG calibration tables, and AGC luma targets in the default IPA JSON configurations for the sensors(imx500 sc2336 os04c10).
- Added Arducam IMX500 MIPI driver.
  - The Arducam IMX500 MIPI driver is only compatible with the Arducam IMX500 camera module.
- The SPI interface now supports high-active level and LSB data modes for SPI camera sensors.

- Fixed the spelling error in the camera driver header file.
- Fixed os02n10 & ov2640 incorrect format name in Kconfig.
- Removed sc101iot incorrect warning logs in the power on function
- Added a startup delay to the OV3660 driver to ensure that SCCB access is performed when XCLK is stable.

- Moved the Arducam Pivariety driver to the "sensors/pivariety" directory.

## 2.1.0

- Added Mira220 MIPI driver.
- Added SP0A39 DVP & SPI camera driver.
- Added OS04C10 MIPI camera sensor driver.
- Added STI2250 MIPI driver.
- Added BF3045 DVP camera sensor driver.
- Added Pivariety MIPI driver.
- Added HDMI to MIPI-CSI bridge LT6911 driver.
- Added detection for all sensors to the `test_apps\detect` test code.
- Added IPA configuration parameters for the OS02N10 RAW8 1080p format. 
- Added support for 4-bit data mode in the SPI camera sensor driver.
  - Added configuration for active signal level.
  - Added configuration for MSB/LSB selection.
- Added the maximum output size notes in README.md.
- Added SUPPORT_POLICY.md.
- Added PCLK information to the option name in BF3901 camera driver.

- Disabled manual exposure control in the ov5647_mipi_2lane_24Minput_800x1280_raw8_50fps.h.

- Fixed OV5645 YUV422 format output sequence for ESP32-P4 V3.0+.
  - Due to 16-bit swap functionality enabled on P4 V3 and later versions, the default YUV422 output order
  causes incorrect color representation. This fix adjusts the FORMAT_CTRL0 register to match the expected
  byte order, ensuring correct color display on P4 V3+. Earlier P4 versions (V1 and V2) are not affected.
- Fixed the gain control not working in the OS02N10 driver.

## 2.0.1

- Fixed compilation issues with the DVP driver when using ESP-IDF release/v6.0 and later.
- Fixed compilation issues with the SPI slave driver when using ESP-IDF release/v6.0 and later.
  - For ESP-IDF release/v6.0 and later, the built-in SPI slave driver is excluded, and the SPI slave driver provided by ESP-IDF is used instead.

## 2.0.0

- Fixed spi slave build error caused by spicommon_xxx private api change.
- Fixed JPEG quality parameter overflow in OV2640 dvp driver.
- Added configuration options for supported formats. Once a supported format is enabled, it can be found in the configuration menu or enumeration command `VIDIOC_ENUM_FMT`.
- Added YUV422 and RGB565 image data formats with byte order.
  - YUV422 supports two byte orders: YUYV and UYVY, represented by `ESP_CAM_SENSOR_PIXFORMAT_YUV422_YUYV` and `ESP_CAM_SENSOR_PIXFORMAT_YUV422_UYVY` respectively; RGB565 supports two byte orders: RGB565_LE and RGB565_BE, represented by `ESP_CAM_SENSOR_PIXFORMAT_RGB565_LE` and `ESP_CAM_SENSOR_PIXFORMAT_RGB565_BE` respectively.
- Added the 2-bit data I/O mode for the parallel I/O interface of the SPI camera interface driver.
  - The parallel I/O interface is supported in ESP-IDF version 5.5.2 and later.
- Added OV9281 MIPI camera sensor driver.
- Added the "pclk" parameter to "spi_info" to allow the application to verify if the SPI driver supports the specified data clock frequency.
  - Apply this feature in the BF3901 driver.
- Added SPI 2-bit + 24MHz output data clock frequency configuration for the BF3901 driver.
- Added LCD_CAM DVP driver for ESP32-S3.
- Added support for OV2640 qvga yuv422 yuyv and uyvy.

### Breaking change

- The sensor format configuration has been redesigned; users should update and re-select the desired formats in menuconfig.
- RGB565 is now split into little-endian and big-endian formats; users must select the appropriate formats in menuconfig.
- YUV422 is now divided into YUYV and UYVY byte orders; users must select the appropriate formats in menuconfig.

## 1.7.0

- Fixed OV5640 DVP yuv422 seq.
- Added the const descriptor to MT9D111 reglist.
- Added IPA configuration parameters for the SC202CS RAW8 720p format.
- Added env luma parameters to the SC2336 JSON file.
- Added option to enable or disable SPI camera interface driver.

## 1.6.0

- Moved the sensor ID to the public attribute header file.
- Added new json configuration file of SC2336 for ESP32-P4 ECO5.
- Added the parallel I/O implementation for SPI camera interface driver.
- Added QVGA YUV422 support in GC2145 DVP driver.
- Added bf20a6 DVP driver.
- Added MT9D111 DVP camera driver.

## 1.5.2

- Revised the default exposure value for SC2336.
- Fixed compilation issues when using ESP-IDF v6.0.

## 1.5.1

- Added byte swap option and RGB565 format support for OV5640.

## 1.5.0

- Added option to return byte swap flags for GC0308
- Added luma para in ov2710 driver.
- Added OV3660 DVP camera sensor driver.

## 1.4.0

- Update driver dependency, not rely on old `driver` component anymore
- Added line exposure time info in camera drivers.
- Added OS02N10 MIPI camera sensor driver.
- Added exposure value to "esp_cam_sensor_gh_exp_gain_t" to let the application set the exposure value instead of the exposure time
- Added detect delay in DVP camera sensors driver.
- Changed `ledc_timer_t` to `ledc_channel_t` in `xclk_generator_ledc_t`.

## 1.3.0
- Changed YUV422 sequence for SC030IOT, SC101IOT, GC0308, and BF3A03 sensors to depend on CONFIG_CAMERA_SENSOR_SWAP_PIXEL_BYTE_ORDER
- Changed YUV422 sequence for SC030IOT, SC101IOT, GC0308, and BF3A03 sensors to depend on CONFIG_CAMERA_SENSOR_SWAP_PIXEL_BYTE_ORDER.
- Fixed OV2640 JPEG compression quality calculation issue.
- Fixed incorrect format selection in OV2640 Kconfig.
- Removed the GROUP Hold function in the SC2336 driver.
- Modified GPIO pin type from int8_t to gpio_num_t

## 1.2.1
- Deprecated ledc intr type config

## 1.2.0

- Added support for BF3901 SPI camera sensor driver.
- Added camera SPI interface driver.
- Added ESP32-S3/C3/C5/C6/C61 platforms.
- Enhanced the clarity and readability of prompt and help descriptions in Kconfig files.
- Fixed `sensor_set_reg_bits` error in camera drivers.

### Enhancements

- ESP32-C3/C5/C6/C61 only support SPI interface camera sensor.

## 1.1.0

- Added AF motor dw9714 driver.
- Added delay for normal initialization of GC2145 MIPI driver.
- Added RAW8 support for SC035HGS MIPI driver.
- Added AF control parameters to OV5647 default JSON configuration file.
- Added support for OV5640 MIPI & DVP driver.
- Added the definition of auto exposure parameters for SC035HGS.
- Added IPA cfg for SC035HGS.
- Added AF support in OV5647 driver.
- Changed default CCM paras for OV2710 camera sensor.
- Changed AEC adjustment speed filter coefficient for SC2336 camera sensor.
- Changed the byte order of OV2640 according to the chip model.
- Changed the Kconfig file to select supported sensors based on the IDF_TARGET.
- Changed default AE sample point to AFTER_DEMOSAIC.
- Changed IPA cfg for SC2336 according to the default AE sample point.
- Changed the Kconfig file to select supported sensors based on the SOC_MIPI_CSI_SUPPORTED.

## 1.0.0

- Changed test pattern regs for GC2145 camera sensor.
- Changed the GC2145 driver to output RGB565 format by default.
- Changed the OV2710 driver for anti-flicker.
- Added support for BF3A03 DVP camera sensor driver.
- Added support for SC031IOT MIPI camera sensor driver.
- Added WB algorithm parameters based on color temperature prediction algorithm to the SC2336 camera.

## 0.9.0

- Added APIs to generate XCLK needed by camera sensor.

## 0.8.1

- Added group hold feature in the SC2336 camera driver.
- Added brief guide on how to add new camera drivers.

## 0.8.0

- Added the dependency of esp-ipa component in esp_cam_sensor
- Fixed the minimum exposure time for SC2336 and SC202CS.
- Added default IPA JSON configuration files for OV2710, OV5647 and SC2336.

## 0.7.1

- Fixed the bayer type error in the OV5647 driver

## 0.7.0

- Added support for GC2145 MIPI & DVP camera sensor driver 
- Added support for BF3925 DVP camera sensor driver
- Added support for SC035HGS MIPI camera sensor driver 

## 0.6.1

- Added support for OV2640 RAW8 format with 800x800, 1024x600 resolution

## 0.6.0

- Added support for OV5647 RAW10 format with 1920x1080、1280x960 resolution
- Added support for OV2710 mipi driver

## 0.5.5

- Added support for querying flip and mirror parameters 

## 0.5.4

- Added support for SC202CS gain control
- Added gain map select for SC202CS and SC2336
- Changed ov5645 output sequence to YVYU in YUV422 format

## 0.5.3

- Added the configuration item for maximum absolute gain for SC2336

## 0.5.2

- Added format description in camera sensor driver's Kconfig

## 0.5.1

- Added support for SC2336 exposure and gain control
- Enabled byte swap when SC030IOT outputs data in YUV422 format
- Fix calloc arguments order warning
- Changed member `fn` in structure `esp_cam_sensor_detect_fn_t` to `detect`

## 0.5.0

- Added support for GC0308 DVP camera sensor driver
- Added support for SC101IOT DVP camera sensor driver
- Added support for SC030IOT DVP camera sensor driver
- Enabled byte swap when OV2640 outputs data in RGB565 or YUV422 format

## 0.4.0

- Added support for SC202CS MIPI camera sensor driver
- Added support for SC2336 RAW8 format with 800x800、1280x720、1920x1080 resolution
- Changed the test/apps/detect demo to use the formal esp_sccb_intr component
- Changed the SC2336 to use RAW8 format by default

## 0.3.2

- Added support for OV5645 RGB565 and YUV420 on 960p resolution
- Removed the override_path of esp_sccb_intf in component dependencies

## 0.3.1

- Added support for OV5645 640x480、1920x1080、2592x1944 resolution
- Fix OV2640 compile issue

## 0.3.0

- Added support for OV2640 dvp camera sensor driver

## 0.2.2

- Fixed wrong initialization sequence for OV5647

## 0.2.1

- Add line_sync_en parameter to mipi_info struct
- Use default format as the current format in sensor_detect

## 0.2.0

- Add support for OV5645 camera sensor driver
- Add support for OV5647 camera sensor MIPI driver
- Add sensor_port parameter in SC2336 DETECT_FN definition
- Fix SC2336 format_array for 1080p+30fps support

## 0.1.0

- Initial version for esp_cam_sensor component
- Add support for SC2336 camera sensor driver
