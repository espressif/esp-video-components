## Unreleased

- Fixed the SC2336 ISP pipeline app `S_PARM` tests to keep the heap task context, completion semaphore, and camera FD alive until the app task exits. A first 1 s join timeout is recorded for the final assertion, then the test waits again for an in-flight SCCB transfer before releasing those objects
- Added `ESP_VIDEO_FPS_CTRL_MODE` Kconfig choice for camera `VIDIOC_S_PARM` / `VIDIOC_G_PARM` (`ESP_VIDEO_FPS_CTRL_SOFTWARE_SKIP` default, `ESP_VIDEO_FPS_CTRL_HARDWARE`, and `ESP_VIDEO_FPS_CTRL_AUTO` for per-device static binding by `ESP_CAM_SENSOR_FPS` capability with no per-device runtime fallback)
- Added ISP pipeline support for AGC `slow_shutter` (`IPA_METADATA_FLAGS_FPS`): down-shift changes FPS before exposure/gain (converting into the current window on failure), up-shift writes exposure/gain before FPS and re-reads clamped exposure, software-skip devices ignore AGC FPS metadata and pass zeroed FPS limits to IPA while retaining the sensor mode rate, and `sensor.tline_ns` is forwarded to IPA
- Added monotonic per-source hardware FPS notification counters (`esp_video_hw_fps_seq_t`: `ipa`, `app`, `stale`) serialized with `VIDIOC_S_PARM` under `video->mutex` and bound to the ISP's camera device and format generation, with lightweight `refresh_sensor_exposure_and_fps()` readback and pending-notify consumption across AE/IPA control setters, `STARTED`, and failed/mixed/unknown VTS transitions
- Mapped `ESP_CAM_SENSOR_FULL_MAX_EXPOSURE_VAL` and `ESP_CAM_SENSOR_FRAME_TIME_US` to read-only V4L2 controls `V4L2_CID_CAMERA_FULL_MAX_EXPOSURE` and `V4L2_CID_CAMERA_FRAME_TIME_US`, and preserved `full_max_exposure` across low-FPS init, mixed VTS, and mode switches
- Extended `esp_video_isp_pipeline_sensor_ae_t` with `full_max_exposure_us` while keeping `esp_video_isp_pipeline_get_sensor_ae()` on the v2.6.0 24-byte write boundary; added `esp_video_isp_pipeline_get_sensor_ae_sized()` and `esp_video_isp_pipeline_get_sensor_full_max_exposure_us()`
- Updated MIPI-CSI stream-off drain wait to prefer `ESP_CAM_SENSOR_FRAME_TIME_US` (never shorter than the known sensor output period), round milliseconds up to FreeRTOS ticks with phase margin, and confirm elapsed wall time with `esp_timer`
- Added `CONFIG_ESP_VIDEO_TEST_HOOKS` (default `n`) to isolate ISP hardware-FPS concurrency test hooks from production builds
- Fixed RAW12 and RAW10 bypass streaming on ESP-IDF 5.4: the legacy ISP constructor rejects RAW10/RAW12 output, so `start_isp()` now passes RAW8 as a placeholder output, keeps the native RAW input, and rewrites the bypass line width from the native bits-per-pixel. CSI input/output and the `SBGGR12` framebuffer stay on 12 bpp
- Fixed CSI initialization to select RAW12 passthrough (`V4L2_PIX_FMT_SBGGR12`) when the sensor outputs RAW12, including formats that keep `isp_info` for IPA timing and exposure, so opening the CSI device and switching sensor formats succeed on ESP32-P4 configurations without CSI format conversion
- ISP pipeline copies the VCM mode from `VIDIOC_G_MOTOR_FMT` into IPA focus info so AF can time DLC and LSC differently
- Rejected `VIDIOC_S_MOTOR_FMT` whether the capture stream is stopped or started: with a motor controller and valid arguments the ioctl returns `-1` and sets `errno` to `ESRCH`. Affects legacy DW9714 apps that kept a fixed mode and only wrote back the format just read from `VIDIOC_G_MOTOR_FMT` (or relied on set during init). Upgrade: pick the needed format once in menuconfig, rebuild, remove `VIDIOC_S_MOTOR_FMT` (including same-format write-back), and keep `VIDIOC_G_MOTOR_FMT` when the current format must be confirmed
- `examples/simple_video_server` requests YUV422 (UYVY, BT.709) only when the sensor outputs RAW8, RAW10, or RAW12. The ISP converts that RAW to UYVY before JPEG encoding, and the live stream uses the same frame. Sensors that already output YUV, RGB, or JPEG keep the current format
- Moved the MIPI-CSI, DVP and SPI device interface tables and the video buffer bookkeeping into internal RAM. `esp_video_device_common_on_get_new_trans()` and `esp_video_device_common_on_trans_finished()` read those two objects while `CONFIG_CAM_CTLR_*_ISR_CACHE_SAFE` lets the callbacks run during a flash write. Only those two objects are covered. Frame buffers keep their requested memory
- Updated the ISP pipeline to apply the IR brightness published by IPA. It filled `esp_ipa_sensor_t::ir_led_brightness` from `V4L2_CID_IR_LED_BRIGHTNESS` and wrote the LED only after the IR-CUT ioctl succeeded: night used `metadata.ir_brightness`, and day used the minimum brightness. `V4L2_CID_IR_LED_BRIGHTNESS` step comes from `esp_cam_led_dev_info_t::brightness_range_step`, and 0 is reported as 1
- Automatically refreshed sensor configuration parameters in the ISP pipeline controller after MIPI-CSI stream on
- Supported `esp_video_isp_pipeline_deinit()` and `esp_video_isp_pipeline_init()` while the application keeps the camera device open. Capture format and buffers stay valid, so streaming can continue across the restart
- Added `examples/manual_exp_gain` to preview on a MIPI DSI panel through `esp_board_manager` and set exposure/gain from the serial console with AGC off
- Fixed `examples/manual_exp_gain` to use only `V4L2_CID_EXPOSURE_ABSOLUTE` for exposure and to release mmap buffers after the capture task exits
- Enabled ESP32-S3 DVP YUV422 YUYV to RGB565 format conversion when `CAM_CTRL_DVP_ENABLE` is selected (ESP-IDF >= 5.5.2)
- Added `examples/fast_startup/nvs` to keep IPA state in NVS across power off, save the first frame on the next boot to the SD card, and rewrite NVS only when brightness or color temperature has changed beyond a threshold
- Added `examples/software_aov/deep_sleep` and `examples/software_aov/light_sleep` (ESP-IDF >= 5.5.2), a software AOV flow rather than hardware-native AOV. The application captures one frame per cycle and sleeps for a menuconfig interval in milliseconds, so the same schedule can run on MIPI-CSI, DVP, or another camera interface. Successive frames are separated by that sleep and restart gap. The examples cover low-rate capture and sleep only, not recognition or analysis. Deep sleep restores IPA state from RTC memory after timer wakeup; light sleep keeps that state in RAM and reapplies it on the next STREAMON. If light sleep fails while the stream is on, it stops the stream before releasing buffers
- Updated to use esp_sccb_intf 1.1.*
- Added `V4L2_CID_USER_ESP_ISP_DPC_STATIC` to read and write static dead-pixel coordinates. When static DPC is enabled, the control rejects a count above the LUT size, a NULL coordinate array, coordinates outside the input frame when an ISP processor is attached, and coordinates that are not unique in ascending y/x order
- Set the default flash size to 4MB and increased the factory partition size to 1800K for ESP32-P4 in `examples/simple_video_server`
- Update to use esp_h264 v1.5.x. It fixes P-frame corruption from HW encoder buffers that the DMA cannot reach, and a bus hang when the encoder is reset with DMA in flight

## 2.6.0

- Set the focus step to one code when AF is enabled and the camera has no focus motor; skip focus motor ioctls on the stub path so logs are not flooded
- Added ISP pipeline AWB `set_awb_ct` / `set_awb_reset` (model 2 resumes stats; model 3 restores `default_ct`)
- Added ISP pipeline AF `set/get_af_windows`, `set/get_af_window_weight`, and `reset_af` (coordinates are statistics-window pixels; edges 0..4094; caller keeps windows inside the active frame)
- Added ISP pipeline AGC `set/get_agc_meter_luma_weight`, `reset_agc_meter_weight`, and `set/get_agc_meter_target_offset`
- Meter / AF / AWB runtime APIs return `ESP_ERR_INVALID_STATE` when the ISP pipeline controller is not initialized (not when the stream is merely idle)
- Added `ae_meter` serial `win` / `del win` / `winw` / `aew`; demo maps windows to AE weights and AF windows
- Added `ae_meter` serial `scan ct` and `scan ae` sweeps with start, end, signed step, and dwell time in milliseconds
- Added `touch_3a` LCD touch demo for AWB CT buttons, AE+AF tap focus, SUN+ meter boost, and RST
- Added `V4L2_CID_USER_ESP_ISP_DPC_DYNAMIC` and ISP pipeline control to apply IPA DPC metadata to hardware
- Added camera-side encoder controls for the USB UVC H.264 passthrough path, over the UVC
  H.264 payload specification's Extension Unit and the Camera Terminal, exposed as standard
  V4L2 controls
    - Added `ESP_VIDEO_UVC_H264_BITRATE_BPS` and `ESP_VIDEO_UVC_H264_GOP_SIZE`, which set the
      initial value of two of these controls and both default to 0, leaving the camera's own
      settings alone
    - `VIDIOC_QUERY_EXT_CTRL` reports the bitrate range read from the camera once a stream is open
    - Bitrate, rate-control mode and QP limits are changed mid-stream through the payload
      specification's runtime controls (`UVCX_BITRATE_LAYERS`, `UVCX_RATE_CONTROL_MODE`,
      `UVCX_QP_STEPS_LAYERS`) where the camera implements them, so no stream restart is needed
- Updated the USB UVC device to open the stream with the format V4L2 selected instead of the
  camera's first frame descriptor
- Updated to use usb_host_uvc v2.6.x
- Fixed the USB UVC teardown abandoning the stream when `uvc_host_stream_stop()` reports an
  error, which left the framework and the driver disagreeing about whether the stream was running
- Added `V4L2_CID_IRCUT_MODE` and IR-CUT initialization for the MIPI-CSI video device
    - `esp_video_init_ircut_config_t` supplies the IR-CUT chip and GPIO pins on CSI init
    - ISP pipeline applies IPA IR metadata to the camera through `V4L2_CID_IRCUT_MODE`
- Added supplemental LED initialization for the MIPI-CSI video device
    - `esp_video_init_led_config_t` supplies the LED GPIO pins on CSI init
    - `gpio_en` is passed to the LED driver. IR2835 does not drive it; a later driver may
    - `V4L2_CID_IR_LED_BRIGHTNESS` sets the IR LED brightness
    - The ISP pipeline turns the LED on with night IR-CUT mode and off with day IR-CUT mode. IR-CUT is an electromagnetic device and its switching time cannot be controlled, so the LED is switched independently of the IR-CUT
    - `esp_ipa_sensor_t::ir_led_on` follows the brightness read at init and each successful LED ioctl, so IPA checks AWB G/R only while the IR LED is on
    - CSI deinit keeps the LED handle until the driver has driven the control pin low
    - `esp_video_init_led_config_t::type` selects the LED driver, e.g. `ESP_CAM_LED_HW_TYPE_LEDC` for TCJ60; the default is `ESP_CAM_LED_HW_TYPE_GPIO`
    - With the IPA white light algorithm, the ISP pipeline scales the white light brightness (percent) to the LED range and applies it through `V4L2_CID_IR_LED_BRIGHTNESS`
    - MIPI-CSI LED support no longer depends on MIPI-CSI IR-Cut support, so the white light LED can be used without an IR-Cut device
- Added APIs to save and restore IPA pipeline state for fast startup
    - `esp_video_isp_pipeline_get_ipa_state()` reads the computed IPA state while the ISP pipeline is initialized
    - `esp_video_isp_pipeline_set_ipa_state()` writes a saved state to the ISP and camera. Call it after the pipeline is initialized and before `VIDIOC_STREAMON` of the frame that must use the restored parameters
    - The same `esp_ipa_state_t` and the same IPA configuration, width and height are required between the two calls. A version or CRC mismatch returns `ESP_ERR_INVALID_VERSION` or `ESP_ERR_INVALID_CRC`
- Added `examples/fast_startup/deep_sleep` to store IPA state in RTC memory across deep sleep and save the first frame after wakeup to the SD card
- Updated `esp_video_isp_pipeline_get_env_int32()` and `esp_video_isp_pipeline_get_env_float()` to look up typed IPA variables
- Updated the minimum camera exposure value in the `examples/v4l2_cmd/README.md`.
- Added I3C as one of the options for SCCB
- Fixed a rare ISP data type error, hnum/vnum setting error and input FIFO overflow when the sensor is still sending the current frame at stream-off. The capture controller now stops first, and the in-flight frame is drained for `ESP_VIDEO_STREAM_STOP_DRAIN_FRAMES` periods of the current format before the ISP is deleted. The default is 1. Set it to 0 to skip the wait.
- Fixed MIPI-CSI input color on ESP32-P4 revisions below v3.0 with ESP-IDF v5.5.6 or later. These versions expect the CSI input format to match the ISP output, so the capture path no longer reports the sensor format as the CSI input

## 2.5.0

- Added ISP pipeline APIs to enumerate and switch IPA JSON configurations at runtime
    - ``esp_video_isp_pipeline_enum_ipa_configs()`` enumerates configurations of the same sensor
    - ``esp_video_isp_pipeline_set_ipa_config()`` rebuilds the live IPA pipeline from a new configuration
- Added ``VIDIOC_ENUM_SENSOR_FMT`` to enumerate camera sensor output formats
    - Recommended flow: enumerate/set sensor format first, then use standard ``VIDIOC_ENUM_FMT`` / ``VIDIOC_S_FMT`` for device output formats and capture
    - ``VIDIOC_S_SENSOR_FMT`` now fails with ``ESP_ERR_INVALID_STATE`` (``EBUSY``) if video buffers are allocated; free them with ``VIDIOC_REQBUFS`` count=0 first
- Added DVP YUV422 YUYV to RGB565 format conversion via ``VIDIOC_ENUM_FMT`` / ``VIDIOC_S_FMT``
    - Conversion is supported only when the sensor output is YUV422 YUYV, not UYVY
    - Converted RGB565 is big-endian (``V4L2_PIX_FMT_RGB565X``), not little-endian (``V4L2_PIX_FMT_RGB565``)
    - The feature is disabled if the `CAM_CTRL_DVP_ENABLE` option is selected and ESP-IDF version >= 5.5.2
- Added functions to get IPA environment variables as int32_t or float
- Added options to enable or disable MIPI-CSI event handling and configure the behavior for different targets
- Added automatic transformation of YUV sensor data to the target YUV format
- Added an option to use a customized esp_h264 version instead of the version defined in `esp_video/idf_component.yml`

- Updated to use esp_cam_sensor v2.6.x
- Updated to use esp_ipa v2.4.x
- Updated to use esp_h264 v1.4.x

- Disabled MIPI-CSI event handling by default in the example_video_common component
    - Some sensors or video transform modules do not support stopping and restarting the stream, so this feature cannot be enabled by default. Unexpected events may restart these components and prevent some users from receiving images.
    - If you use MIPI-CSI event handling, please enable the related options manually or add them to sdkconfig.defaults

## 2.4.1

- Fixed ISP driver compatibility when `ESP_VIDEO_DISABLE_ISP_ERROR_INTERRUPT` is enabled
- Fixed unclear error codes returned by some functions
- Fixed compilation warning in ISP video device
- Improved compatibility with different versions of the MIPI-CSI driver
    - If the esp-idf version does not support MIPI-CSI error events, the commands VIDIOC_SUBSCRIBE_EVENT, VIDIOC_UNSUBSCRIBE_EVENT, and VIDIOC_DQEVENT are not available.
      Therefore, applications should avoid calling these commands or any related functions.
    - In esp-idf v5.5.6 and certain earlier intermediate versions, the MIPI-CSI driver was refactored to add support for format transformation. As a result, the capability macro `ESP_VIDEO_CSI_DEVICE_CONV_FORMAT` should be enabled in these versions.

## 2.4.0

- H.264 video device now supports setting parameters after streaming has started
- Added a control ID to enable or disable ISP bypass mode when both the input and output formats are RAW8
- Added functions to enable or disable AGC and to retrieve the current AGC status
- Added spiram no encryption used when flash encryption used
- Added support for configuring and retrieving the frames per second (FPS) setting on the H.264 video device
- Added support for the VIDIOC_SUBSCRIBE_EVENT, VIDIOC_UNSUBSCRIBE_EVENT, and VIDIOC_DQEVENT commands.
    - Supports the V4L2_EVENT_ESP_MIPI_CSI_ERROR event type
    - Provided common example functions for event tracing
    - Only MIPI-CSI video device support this command
- Added VIDIOC_RESTART commands to restart video device if some hardware issues trigger
    - Only MIPI-CSI video device support this command
- Added the `ESP_VIDEO_DISABLE_ISP_ERROR_INTERRUPT` option to help prevent unwanted hardware watchdog resets caused by frequent ISP error interrupts
- Added a function to dump ISP statistics data while the IPA task is running
- Added a function to configure the AWB, AE, AF, and Histogram windows
- Added functions to set and retrieve the minimum and maximum exposure values

- Fixed a warning related to the ISP AWB subwindow during initialization
- Update to use esp_cam_sensor v2.4.x

## 2.3.0

- Added information about the document system to README.md.
- Added a common camera interface module to manage MIPI-CSI, DVP, and SPI video devices globally
- Added an M2M example to demonstrate the performance of capture and M2M video devices. This example implements three test cases:
    - Capture a video stream and encode it using either the JPEG or H.264 encoder
    - Capture a JPEG stream and decode it using the JPEG decoder
    - Capture a video stream, decode it using the JPEG decoder, and then encode it using the H.264 encoder
- Added JPEG hardware decode video device

- MIPI-CSI video device now supports swapping the endianness for 32-bit (u32) data
- Use function calls instead of relying on global data
    - Enabling the options `CAMERA_SENSOR_MOTOR_DETECT_METHOD_STATIC_STORE` and `ESP_IPA_DETECT_METHOD_STATIC_STORE` now prevents unused functions from being linked into the firmware

- Fixed a compilation issue with the ioctl macro definitions in certain cases
- Fixed ISP processor clock frequency being hardcoded to 80 MHz regardless of the selected clock source; `clk_hz` is now derived from `clk_src` (XTAL → 40 MHz, PLL160 → 160 MHz, PLL240 → 240 MHz) to prevent FIFO overflow errors
- Fixed an issue where USB UVC video device queue buffers were not handled correctly after streaming was stopped.

## 2.2.0

- The ISP video device now utilizes the sensor's full resolution for statistical analysis
- Added support for the ESP32-S31 Korvo board
- The Data0 pin assignment for the SPI camera sensor varies depending on the selected sensor.

- Fixed AWB subwindow validation failure on ESP32-P4 chip revision >= 3.0 (ECO4)
- Fixed a compatibility issue with the DVP driver for ESP-IDF v6.0 and later versions
- Fixed a compilation issue with the ESP-IDF master branch
- Fixed an issue in esp_video_init where the motor SCCB was not released during de-initialization
- Fixed frame size and frame interval enumeration when callers leave the V4L2 enum type response field unset
- Fixed VIDIOC_REQBUFS count=0 handling to release video buffers

## 2.1.0

- ISP pipeline controller supports the sensor without gain control
- Refactor `esp_video_init` and `esp_video_deinit` functions
- Added `esp_video_init_with_flags` and `esp_video_deinit_with_flags` functions
- Added the `V4L2_CID_USER_ESP_ISP_GAMMA_EXT` command to allow separate configuration of each gamma channel
- The MIPI-CSI video device supports hardware swapping of short-type data in the YUV422 format
    - Supported only on esp-idf v6.1.0 and later
    - Supported only on ESP32-P4 ECO5 and later
    - This feature automatically replaces the `ESP_VIDEO_ENABLE_SWAP_SHORT` software swapping functionality
- Added support for 4-bit data mode in SPI video devices
- Added storage support to the example_video_common component, providing the following features:
    - Mounting and unmounting FATFS on SPI Flash
    - Mounting and unmounting FATFS on SD/MMC cards
    - Mounting and unmounting USB MSC on SPI Flash
    - Mounting and unmounting USB MSC on SD/MMC cards
- Added frame size enumeration functionality for CSI, DVP, and SPI video devices
- Added command query functionality for JPEG and H.264 video devices
- Added descriptive name strings for supported V4L2 commands
- Added an example for V4L2 commands with partial functionality, supporting the following commands:
    - **v4l2-ctl**: Main command for controlling V4L2 video devices (listing devices, querying information, setting controls, capturing frames, and performing format conversion)
    - **v4l2-bf**: Controls the Bayer filter (BF) on ISP devices
    - **v4l2-ccm**: Controls the color correction matrix (CCM) on ISP devices
    - **v4l2-gamma**: Controls gamma correction on ISP devices

  Note:
  - USB MSC support requires `espressif/esp_tinyusb` version 2.1.x
  - SD/MMC configuration has been moved from example-specific Kconfig to
    `example_video_common` component for unified configuration
  - Added `example_storage_handle_t` type for storage operations
  - See `example_video_common/README.md` for usage details

- Fix an issue where the video buffer size was not aligned with the cache size
- Fix an issue where the simple_video_server example used the incorrect configuration macro.

## 2.0.1

- Improve ISP driver compatibility with the new peripheral drivers introduced in ESP-IDF v6.0 and later
    - Resolve compilation issues
    - Use the SPI slave driver provided by ESP-IDF v6.0 and later, replacing the `spi_slave.c` from `esp_cam_sensor`
    - Add support for image pixel format conversion for ESP32-P4 ECO5 and newer

## 2.0.0

- Update to use YUV422 and RGB565 image data formats with byte order
  - YUV422 supports two byte orders: YUYV and UYVY, represented by `V4L2_PIX_FMT_YUYV` and `V4L2_PIX_FMT_UYVY` respectively; RGB565 supports two byte orders: RGB565_LE and RGB565_BE, represented by `V4L2_PIX_FMT_RGB565` and `V4L2_PIX_FMT_RGB565X` respectively.
  - `V4L2_PIX_FMT_YUV422P` format is no longer used in the application; replace it with formats `V4L2_PIX_FMT_YUYV` or `V4L2_PIX_FMT_UYVY`.

- Add configurable UVC device initialization timeout via menuconfig (CONFIG_USB_UVC_INIT_TIMEOUT_MS)
- Add support for 2-bit data I/O mode on SPI video device when using parallel I/O interface
- Add set/get DQBUF timeout value
- Add sensor output data clock frequency checking for SPI video devices when using the parallel I/O port

- Fix USB UVC device initialization timeout issue when devices are already enumerated
- Fix USB UVC device closing issue when some captured frames have not yet been queued into the buffer
- Fix USB UVC device and ISP compatibility issues for ESP32-P4 ECO5
- Fix the WBG stop issue after starting the WBG module twice
- Fix the ISP driver compatibility for the new version ISP driver

### Breaking change

- The RGB565 format is now separated into little-endian and big-endian options. Please ensure you select the correct format for your application:

    - Little-endian: V4L2_PIX_FMT_RGB565
    - Big-endian: V4L2_PIX_FMT_RGB565X

- The `V4L2_PIX_FMT_YUV422P` configuration for YUV422 has been removed. YUV422 is now categorized by byte order, and users should choose the appropriate format:

    - YUYV byte order: V4L2_PIX_FMT_YUYV
    - UYVY byte order: V4L2_PIX_FMT_UYVY

## 1.4.1

- Update to use esp_cam_sensor v1.7.x

## 1.4.0

- Add USB Host peripheral selection map configuration for USB Cameras
- Add the initialization parameter "dont_init_ldo" to disable LDO initialization for the MIPI-CSI video device
- Add WBG(white balance gain) ioctl command to ISP video device
- Add BLC(Black level correction) ioctl command to ISP video device
- Add crop function to MIPI-CSI video device
- JPEG video device supports YUV420 and YUV444 for ESP32-P4 ECO5
- Add the parameter "intf" to select SPI or parallel I/O for the SPI interface camera sensor
- Use "sizeimage" of structure "v4l2_pix_format" to set video frame buffer size
- Fixed USB video device deinitialization error when the USB video device has not initialized

## 1.3.1

- Fix array bounds check failure in destroy_sccb_device() when compile option is PTIMIZATION_SIZE

## 1.3.0

- Add RISC-V software swap byte function for DVP video device
- Add the customized video class to call esp_cam_sensor ioctl commands directly
- Add the second SPI video device
- Add camera sensor exposure parameter to statistics
- Improve AEC controller time precision
- Fix the CSI video device initializes twice when starting up
- Update to use esp_cam_sensor v1.4.x
- Update to use esp_ipa v1.2.x
- Update to use newer version of usb_host_uvc 2.3.x

## 1.2.0

- Add multiple camera web server
- Add multiple camera sensor option in menuconfig
- Add FPS calculation to DVP and SPI video device
- Add support for USB UVC streams
  - The USB camera should be plugged in before the APPs call the function to open the USB UVC video device, and should be unplugged after the APPs call the function to close the UVC video device
- Example encode function supports multiple resolutions
- Example simple_video_server uses a new web interface to display and control camera streams
- Fix compilation error when enabling DVP and MIPI-CSI detection of one sensor
- Fix MIPI-CSI video device RAW Bayer order mapping issue
- Fix sdkconfig.default.esp32s3 for better image bandwidth
- Modify GPIO pin type from int8_t to gpio_num_t
- Compatible with ESP-IDF v5.4.x(x ≥ 3), v5.5.1, and the later versions of the ESP-IDF DVP CAM driver
- Initialize the video device first in the web example to avoid sensor detection failure.

## 1.1.0

- Add SPI video device and board-level configuration
- Add ESP32-S3/C3/C5/C6/C61 platforms
- Fix open function crashes after failing to initialize the video device
- Fix video buffer sequence error
- Fix esp_video_deinit error when using a sensor that has an internal ISP
- Enhance the clarity and readability of prompt and help descriptions in Kconfig file

### Enhancements

- ESP32-C3/C5/C6/C61 only support SPI video device
- ESP32-S3 supports the SPI and LCD_CAM DVP video devices, but only IDF v6.0.0 and later versions support LCD_CAM DVP for ESP32-S3

## 1.0.0

- Add statistics region configuration to ISP pipeline controller
- Add byte swap functionality for DVP video device to swap RGB565 pixel byte sequence
- Add example common component to simplify the esp_video board-level configuration and initialization
- Add camera motor control to ISP pipeline controller to implement auto-focus
- Add V4L2 command VIDIOC_S_PARM and VIDIOC_G_PARM
- Add software frame skipping to MIPI-CSI video device
- Fix the esp_video_deinit function issue when esp_video initialize with application I2C handle
- Fix the esp_video close issue when one video device is open and closed multiple times
- Fix the issue that the V4L2 command VIDIOC_ENUM_FMT can't get the correct value by input index when the sensor output format is RAW10
- Change AE sample point to AFTER_DEMOSAIC
- Update to use esp_cam_sensor v1.1.x

## 0.9.1

- Add a new port for stream url in simple web example
- V4L2 command VIDIOC_S_FMT returns -1 when the APP sets an invalid resolution(width or height is invalid)

## 0.9.0

- Add esp_video_deinit to free esp_video resource
- Add option ISP_PIPELINE_CONTROLLER_TASK_STACK_USE_PSRAM to make ISP controller task use PSRAM as task stack
- Add LSC auto-configuration in the ISP controller
- Add sensor AE target auto-configuration in the ISP controller
- Add autofocus(AF) ioctl command
- Add auto white balance(AWB) statistics ioctl command
- Add video owner to free video buffer when CSI video device is closed by users
- Add I2C initialization in the capture example
- Add image storage examples, including SD card and USB MSC device
- Add short data swapping feature for ESP32-P4 MIPI-CSI video device
- ISP supports output RAW10 and RAW12 stream
- esp_video v0.9.x is fixed to using esp_cam_sensor v1.0.x and esp_ipa v0.3.x

## 0.8.0~1

- esp-video v0.8.x is fixed to using esp_cam_sensor v0.8.x and esp_ipa v0.2.x

## 0.8.0

- Supported enabling multiple camera sensors in menuconfig
- Supported getting sensor statistics by "ioctl"
- Supported setting sensor AE level by "ioctl"
- Supported searching and loading sensors' configuration parameters generated by JSON configuration files automatically
- Supported getting and setting LSC by "ioctl"
- Supported checking and set bayer order into ISP automatically
- Supported using Wi-Fi in web camera example
- Fixed ISP bypass mode issues
- Fixed stream breaking issue in web camera example
- Fixed UVC example reopening issue
- Fixed compiling error by fixing the tinyusb version on 0.15.0~10
- Increased TCP throughput by modifying configuration parameters
- Enabled JPEG hardware video device in UVC example by default
- Modified ESP-IDF version from v5.3 to v5.4 to support full ISP modules

## 0.7.0

- Add ISP pipeline controller
- ISP video device supports capturing statistics of sensor's outputting picture
- Apply image process algorithms(esp_ipa) for ISP
- Fix YUV encode and quantization error

### Enhancements

ISP pipeline controller and esp_ipa integrate and apply the following algorithms:

- Auto white balance
- Auto gain control
- Auto denoising control
- Auto enhancement control
- Color correction matrix

## 0.6.0~1

- Add USB video class(UVC) example
- Add video HTTP web server example
- Add setting customized camera sensor configuration example
- Fix capture stream example device path error

### Enhancements

- UVC supports output JPEG or H.264 format stream
- Video HTTP web server supports output JPEG format stream

## 0.6.0

- Add ISP video device
- Add V4L2 command VIDIOC_QUERYMENU to query the enumeration item
- Add setting/getting RGB2YUV standard
- Fix read/write control ID issues

### Enhancements

- ISP video device supports following features:
    - Red balance(red channel gain)
    - Blue balance(blue channel gain)
    - BF(bayer filter)
    - CCM(color correction matrix)
    - Sharpen
    - GAMMA
    - Demosaic
    - Brightness
    - Contrast
    - Saturation
    - Hue

- RGB2YUV encode items are as follows:
    - V4L2_YCBCR_ENC_601(V4L2_YCBCR_ENC_DEFAULT)
    - V4L2_YCBCR_ENC_709

- RGB2YUV quantization items are as follows
    - V4L2_QUANTIZATION_LIM_RANGE
    - V4L2_QUANTIZATION_FULL_RANGE(V4L2_QUANTIZATION_DEFAULT)

## 0.5.1

- Fix sensor initialization failed when bring up power
- Fix abnormal crash when setting CPU cache line size to be 128 bytes
- Fix other compiling error

## 0.5.0

- Support multiple opening and controlling video device
- DVP video device supports gray format and using external XTAL
- Add more V4L2 control IDs
- Add video buffer flag V4L2_BUF_FLAG_ERROR when the video process has an error
- Add extended command to set or get sensor format
- Bind video device to specific index name, for more details refer to README.md
- Video device drops all buffer after calling the command VIDIOC_STREAMOFF
- Fix V4L2 control value checking error
- Optimize video core API parameters checking

### Enhancements

- Added V4L2 control IDs:
    ```
    V4L2_CID_GAIN
    V4L2_CID_EXPOSURE_ABSOLUTE
    V4L2_CID_EXPOSURE
    V4L2_CID_TEST_PATTERN
    ```
- Added extended commands:
    ```
    VIDIOC_S_SENSOR_FMT
    VIDIOC_G_SENSOR_FMT
    ```

## 0.4.0

- Support H.264 hardware encode video device
- Support JPEG hardware encode video device
- CSI video device supports to receive data directly from sensor, such RGB, YUV and so on
- Add option ESP_VIDEO_DISABLE_MIPI_CSI_DRIVER_BACKUP_BUFFER to disable MIPI-CSI driver backup buffer

## 0.3.0

- Support ESP32-P4 LCD_CAM DVP video device

## 0.2.0

- Support V4L2 `V4L2_MEMORY_USERPTR`
- Fix CSI video device stop issue
- Fix I2C clock frequency can't be used when input I2C handle

## 0.1.2

- Update the API and macro to support ESP-IDF new version

## 0.1.1

- Modify API `esp_video_create` and put camera device management from video core to hardware device driver

## 0.1.0

- Initial version for esp_video component

### Enhancements

- MIPI CSI video device
- Virtual file system to control video device
- Linux V4L2 commands mainly includes(actually not support commands' full features):

```
    VIDIOC_QUERYCAP

    VIDIOC_STREAMON
    VIDIOC_STREAMOFF

    VIDIOC_ENUM_FMT
    VIDIOC_G_FMT
    VIDIOC_S_FMT

    VIDIOC_REQBUFS
    VIDIOC_QUERYBUF
    VIDIOC_QBUF
    VIDIOC_DQBUF

    VIDIOC_G_EXT_CTRLS
    VIDIOC_S_EXT_CTRLS
    VIDIOC_QUERY_EXT_CTRL
```
