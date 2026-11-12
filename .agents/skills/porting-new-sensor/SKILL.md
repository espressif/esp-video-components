---
name: porting-new-sensor
description: Step-by-step checklist and template guide when porting or adding a new camera sensor driver (e.g., OV5647, SC2336, IMX219) to esp_cam_sensor.
---

# Workflow: Porting a New Camera Sensor

When the user asks to add or port a new image sensor, follow this checklist:

1. **Directory & Files**: Create `esp_cam_sensor/sensors/<sensor_name>/` with `<sensor_name>.c`, `include/<sensor_name>.h`, `include/<sensor_name>_types.h`, and `private_include/<sensor_name>_regs.h`.
2. **Kconfig & CMake**:
   - Add `CONFIG_CAMERA_<SENSOR_NAME>` and default format/resolution options (typically via `sensors/<sensor>/Kconfig.<sensor>` sourced from `esp_cam_sensor/Kconfig`).
   - Add interface-specific auto-detect options (e.g., `CONFIG_CAMERA_<SENSOR>_AUTO_DETECT_MIPI_INTERFACE_SENSOR` / `_DVP_` / `_SPI_`), following an existing sensor such as OV5647.
   - Register the source files and include paths in `esp_cam_sensor/CMakeLists.txt`.
3. **Auto-Detection Registration** (both detect methods — `ESP_CAM_SENSOR_DETECT_FN` alone is not enough):
   - In the driver `.c`, under the matching `CONFIG_CAMERA_<SENSOR>_AUTO_DETECT_*` guard, use `ESP_CAM_SENSOR_DETECT_FN(<sensor>_detect, <port>, <sccb_addr>)` and call the public `<sensor>_detect()` from that body (see `ov5647.c`).
   - **Dynamic link** (`CONFIG_CAMERA_SENSOR_MOTOR_DETECT_METHOD_DYNAMIC_LINK`, default): in `esp_cam_sensor/CMakeLists.txt`, under that method's `if` block, add `target_link_libraries(${COMPONENT_LIB} INTERFACE "-u <sensor>_detect")` gated by the AUTO_DETECT Kconfig(s), so the linker keeps the driver object (same pattern as OV5647 around the existing `-u ov5647_detect`).
   - **Static store** (`CONFIG_CAMERA_SENSOR_MOTOR_DETECT_METHOD_STATIC_STORE`): in that mode `ESP_CAM_SENSOR_DETECT_FN` only declares the detect function; also update `esp_cam_sensor/src/esp_cam_sensor_detect.c`:
     - `#include` the sensor header under `CONFIG_CAMERA_<SENSOR>`
     - `ESP_CAM_SENSOR_DETECT_DECLARE(<sensor>_detect, <port>)` under the AUTO_DETECT Kconfig
     - `ESP_CAM_SENSOR_DETECT_ENTRY(<sensor>_detect, <port>, <sccb_addr>)` in `__esp_cam_sensor_detect_fn_array_start[]`
   - Skipping the dynamic `-u` or the static DECLARE/ENTRY pair can still compile, but `esp_video_init` will not see the sensor in the detect table.
4. **ISP / IPA Tuning**: If the sensor outputs RAW Bayer format (e.g., RAW8/RAW10) on ESP32-P4 and needs IPA:
   - Place the default profile at `esp_cam_sensor/sensors/<sensor>/cfg/<sensor>_default.json` (add eco/variant files as peers when needed). Do **not** put production profiles only under `esp_ipa/`.
   - Add Kconfig choice/options for default vs customized IPA JSON (mirror `CAMERA_OV5647_IPA_JSON_CONFIGURATION_FILE` in `Kconfig.ov5647`).
   - Register the selected path in `esp_cam_sensor/project_include.cmake` via `idf_build_set_property(ESP_IPA_JSON_CONFIG_FILE_PATH "..." APPEND)` under the matching `CONFIG_CAMERA_<SENSOR>_*_IPA_JSON_*` guards — `esp_ipa` only reads that property.
5. **Verification**: Remind the user to verify MIPI-CSI lane count, data rate (Mbps), MCLK frequency, and I2C slave address.
