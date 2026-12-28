## Unreleased

- AGC: added optional two-state `slow_shutter` (full FPS ↔ `low_fps`) with JSON codegen validation (`gain_exit > 0`, `debounce_frames` in 1–255, incompatible with `gain_only`), full-rate equivalent gain exit with exposure pullback and compensation gain, FPS confirmation and retry, and low-tier startup whenever `0 < sensor.cur_fps < max_fps`
- AGC: kept effective exposure limits as the intersection of the sensor window and `S_MIN_EXPOSURE` / `S_MAX_EXPOSURE` across FPS changes, aligned `PART`/`FULL`/`NONE` anti-flicker and sensor-line-step exit/clamping using `sensor.tline_ns` (or nearest integer step when 0), and published sub-step clamps when the window shrinks
- AGC: added `ESP_IPA_AGC_S_RESET_SLOW_SHUTTER` to rematch the slow-shutter tier after external `VIDIOC_S_PARM` or format changes while holding the current tier and deferring rematch when `sensor.cur_fps == 0` (unknown VTS timing); restoring a state snapshot clears pending rematch and republishes `IPA_METADATA_FLAGS_FPS` when needed
- Public ABI: added `IPA_METADATA_FLAGS_FPS` / `esp_ipa_metadata_t::fps`, `esp_ipa_agc_slow_shutter_config_t`, and `cur_fps` / `max_fps` / `full_max_exposure` / `tline_ns` on `esp_ipa_sensor_t` (recompilation and regenerated IPA configs required)
- Linking: removed the `__wrap_esp_ipa_detect_get_array` linker wrap. The functions it replaced were removed from the prebuilt `esp_ipa` libraries, so this component links `esp_ipa_detect_get_array` directly
- Package: removed `esp_ipa_detect.c.obj`, `esp_ipa_detect.c.o`, and `esp_video_ipa_config.c.obj` from `libesp_ipa.a`. Projects using the matching released `esp_ipa` component already got these definitions from that component. Bare-archive integration had to provide `esp_ipa_detect_get_array` (with its detect table or linker fragment), and also the generated configuration definitions when calling the config lookup or enumeration APIs
- AF: DLC and TSC moves waited one `period_in_us`. Explicit LSC (`mode` 0x2) waited `ceil(Δpos / codes_per_step) × period_in_us`. Unset `mode` kept the previous per-code wait after rounding up to a step. `esp_ipa_sensor_focus_t.mode` carried the motor mode
- AEN gamma model 1: adjacent curves with different X nodes logged a warning and used the left curve, the same selection as model 0. Curves that shared an X grid still interpolated
- ACC CCM model 1: the first frame after leaving low luma rebuilt the interpolated matrix. A color temperature still within `min_ct_step` of the value stored before the low-luma matrix no longer kept that matrix. Later frames used `min_ct_step` again
- IPA state version is 4. AGC snapshots include `slow_shutter_low` and `full_max_exposure`. A version 1, 2, or 3 snapshot returns `ESP_ERR_INVALID_VERSION` before the CRC is read
- Public ABI: extended `esp_ipa_sensor_t` with `ir_led_brightness`, inserted `ir_brightness` into `esp_ipa_metadata_t` before `wl`, inserted `ba` into `esp_ipa_ir_model0_config_t` before `night_bf`, and inserted `request` into `esp_ipa_ops_t` before the state callbacks. Public headers, the `libesp_ipa.a` archive, and the config generator had to be updated together: callers and custom IPA modules had to be recompiled against the matching headers, and configurations had to be regenerated and recompiled with the matching generator
- IR: optional `brightness_adjust` set the IR LED level when night started. AGC could request a brightness ratio while night. The snapshot stored that level on the lamp-on frame and after a successful ratio request, and restore republished it with `ir_enable`. `brightness_adjust.luma_env` was the environment luma used while adjusting the IR LED. An omitted key was `env.luma.org_avg`. JSON `null` and the string `"NULL"` stayed C `NULL`. The variable had to be real-time data from the current frame. `env.luma.org_avg` was that frame. `env.luma.avg` was the FIR output and had phase delay, so it was not used here. `night_ir_factor` was always applied when brightness control was omitted or disabled. When it was enabled, the factor was applied only while the current IR LED brightness was greater than `factor_threshold`
- AWB model 2: each zone could set `leave_count` and `enter_count`. A switch waited until the new zone's hit count reached the larger of the current zone `leave_count` and the target `enter_count`. Omitting both, or setting both to `0`, kept the previous switch: the new zone replaced the current one once its hit count was greater. The seven zone types each had one pair, at most 14 integers, and the generator rejected a repeated type whose counts differed. A higher enter count kept a large skin-like area from locking a low color temperature, and a lower leave count let the estimate return to the real higher CT after that area left instead of keeping the image blue
- ACC: saturation `luma_table` mapped luma to saturation. While `luma_env` was at or below the last row, the nearest row was used. A higher luma used the color temperature table. The luma table still ran when `ct` was missing. CCM and LSC waited for `ct`. An array saturation block was unchanged
- IR: turning the IR lamp on or off cleared the AGC total-gain anchor once and skipped the next `exposure_frame_delay` frames. The next correction used that later frame instead of filtering down from the gain before the switch
- IR: only AWB model 2 then ran on the JSON global range until white points existed, wrote that gain, and scanned the reference points. Other AWB models stayed stopped until day started
- IR: the day-to-night frame wrote saturation `0`, stopped AWB, color temperature and CCM, wrote the night color, and set the IR flag together. `day_switch_night_time_us` held that night state before night-leave timing started. Entering night did not write the IR flag again. Entering day resumed saturation so the next process wrote the JSON table value for the current color temperature
- IR: `night_bf`, `night_demosaic`, `night_sharpen`, `night_gamma` and `night_contrast` were each optional. A present key stopped and replaced only that block through the night and the wait after the lamp turned off. An omitted key kept updating from ADN or AEN. `night_lsc` published its own gain table when the sensor size matched `img_w` and `img_h`. The table length had to be the LSC grid for that size. A different picture size did not publish it. Optional `scale` was applied when that table was generated: `1 + (gain - 1) * scale`. Omitting it kept the table, and `scale` 0 stored a flat 1.0 table. The night table was turned off at `disable_gain`. Each night frame published that table or the off flag. Leaving night wrote the ACC result: the enabled day table, or `enable` false when ACC had disabled LSC or no day table was stored
- ADN and AEN: `ESP_IPA_ADN_S_STATUS` and `ESP_IPA_AEN_S_STATUS` were stored in the snapshot. Stopping a module and restoring that snapshot on the same pipeline or a new one kept `G_STATUS` at 0. Bayer filter, demosaic, sharpen, gamma and contrast each had their own status, so one night key did not freeze the others
- IR: restoring the lamp-off wait kept AWB model 2's published gain and statistics window, wrote only the night CCM and saturation `0`, and restarted the global window when that gain was not published yet. It also wrote each configured night image block again while `ir_enable` stayed clear, and those blocks stayed stopped. AWB models 0, 1 and 3 stayed stopped and the restore wrote the night statistics window, red gain, blue gain and CCM
- IR: AWB model 2 stored the global-statistics stage in the snapshot. Restoring after day had started still published the gain from that global range before it selected a reference window
- IR: restoring a night snapshot published the night LSC table, or turned LSC off when the snapshot gain was at `disable_gain`. The gain compared with `disable_gain` was the snapshot gain AGC published (`IPA_METADATA_FLAGS_GN`). A process frame used `sensor.cur_gain`, including when `metadata.gain` was an AGC request the sensor step had not taken. Leaving night wrote the ACC result remembered for that sensor: the enabled day table, or `enable` false when ACC had disabled LSC or no day table was stored. Restoring a lamp-off snapshot used the ACC result written on that call, so a pipeline that still held the night table did not turn a cached day table back on. A day snapshot saved at init kept the default LSC table that was already written, while the color-temperature lookup stayed open
- IR: night gamma set the red, green and blue channel flags. The wait after the lamp turned off kept the night image. Entering day started the replaced blocks with the table index at `-1`. The next AEN process published the day gamma on all three channels, including when that curve matched the cache or luma was missing
- IR: night gamma `x` came from JSON. It was `16, 32, ..., 240, 255`. A curve that started at `0` or did not end at `255` was rejected by the ISP
- AGC: after the total-gain anchor was cleared, a correction smaller than `min_gain_step` kept the anchor on the current sensor gain
- AWB model 2: JSON `zone_switch_count_ratio` (default `1.5`) held the current color temperature while another ref box was within that multiple of its count, and recomputed CT after clearing the other boxes so a rejected count could not move the published value
- AWB model 2: kept a ref box when its measured chroma was in the current zone, even if the calibrated point was in a neighbor, so clearing other zones did not drop the only samples and skip the gain and CT update
- AWB model 2: the count-ratio home box was the fullest ref box whose measured mean was in the current zone, so a neighbor calibration could not skip the hold

## 2.5.0

- Added AGC, AF, and AWB runtime ioctl commands in this component's headers and prebuilt libraries: `ESP_IPA_AGC_S/G_METER_LUMA_WEIGHT`, `ESP_IPA_AGC_S_RESET_METER_WEIGHT`, `ESP_IPA_AGC_S/G_METER_TARGET_OFFSET`, `ESP_IPA_AF_S/G_WINDOWS`, `ESP_IPA_AF_S/G_WINDOW_WEIGHT`, `ESP_IPA_AF_S_RESET`, `ESP_IPA_AWB_S_CT`, and `ESP_IPA_AWB_S_RESET`. `esp_video` links this tree through `override_path`
- Changed `esp_ipa_awb_set_fixed_ct` to wrap `ESP_IPA_AWB_S_CT`: exact preset match when present, otherwise mired interpolation between presets (clamped to the table ends). Previously only exact preset match was accepted (`ESP_ERR_INVALID_ARG` between presets)
- Documented AF `S_WINDOWS` contract: statistics-window pixels, each edge in 0..4094, no automatic check against the current sensor frame size
- Added ESP-IDF 6.0+ support for ESP32-P4 revisions below v3.0
- Added optional AWB model 2 `startup_zone` and `startup_hold_frames` to initialize gains and CT from a selected zone and hold startup WBG while AWB calculation continues; normal startup is preserved when omitted
- Updated AWB model 2 reference counters with low white-point counts to reduce stale statistics that delay recovery after lens occlusion
- Added support for the DPC (Defective Pixel Correction) control algorithm
- Added the WL (white light) algorithm to switch the white fill light from environment luma
- WL locks AWB to the fill light CT by `ESP_IPA_AWB_S_CT` out of day, and releases it by `ESP_IPA_AWB_S_RESET` in day
- IR: added day/night IR mode switching from environment luma, with AWB G/R checked only when `esp_ipa_sensor_t::ir_led_on` is true (a G/R of 0 skips that check); hold time and enter/exit delay still apply
- IR: day/night switching uses the `luma_env` variable. Model 0 parameters are `model0_param`
    - A bright night frame starts leaving only when AWB statistics are present and both R and G are non-zero. Missing AWB, R=0, or G=0 stays in night
    - `day_keep_time_us` / `night_keep_time_us` is how long the leave condition must hold. `day_switch_night_time_us` / `night_switch_day_time_us` is the transition after the switch starts
    - The switch to night stops AWB, IAN color-temperature estimation, CCM and saturation, then writes `night_awb`, `night_ccm`, `night_red_gain`, `night_blue_gain` and saturation `0`. Entering day starts those modules again so each one republishes. IR no longer stores the previous saturation
    - Omitted `luma_env` defaults to `env.luma.avg`. JSON `null` and the string `"NULL"` generate C `NULL`, and that frame has no luma
    - `esp_ipa_pipeline_process()` callers must keep uploading real-time ISP statistics every cycle. With the default `env.luma.avg`, a stalled AE feed can advance IR hold timing on stale luma
- Documented that `esp_ipa_pipeline_process()` callers must keep uploading real-time ISP statistics every cycle; IPA may update statistics parameters from configuration, but the statistics stream must not stop (IR default `env.luma.avg` can otherwise advance hold timing on stale luma)
- Added APIs to get and set IPA pipeline running state
    - `esp_ipa_pipeline_get_state` and `esp_ipa_pipeline_set_state` require the same IPA configuration at both calls. Do not call `esp_ipa_pipeline_set_config` to change parameters between them: state does not store the configuration, and a different config makes `set_state` write wrong ISP parameters
- Pipeline global variables: `esp_ipa_map_t` owns typed maps (`int32_map` / `float_map` / `ptr_map`); independent C++ map implementations (no uint32_t type-punning); added `esp_ipa_has_int32_var` / `esp_ipa_has_float_var` / `esp_ipa_has_ptr_var` while keeping `esp_ipa_has_var`
- ACC CCM: publish `IPA_METADATA_FLAGS_CCM` only when the gain-blended matrix differs from the last published CCM
- ACC LSC: init still applies a table, but leaves the gain/CT lookup uncommitted so the first process publishes the table selected by the real CT
- AGC meter: the high luma bound is exclusive (`< high`) for both block luma and environment luma
- AWB model 3: publish red/blue gain on any real change (step `1e-4`) instead of `min_*_gain_step`, and write the active preset CT into the pipeline `ct` variable during process
- IAN: when AWB model 3 is active, `cal_ct` does not overwrite the fixed color temperature
- Added APIs to get and set IPA pipeline running state
    - `esp_ipa_pipeline_get_state` and `esp_ipa_pipeline_set_state` require the same IPA configuration at both calls. Do not call `esp_ipa_pipeline_set_config` to change parameters between them: state does not store the configuration, and a different config makes `set_state` write wrong ISP parameters
- ACC: added `ESP_IPA_ACC_S_SAT_STATUS` / `ESP_IPA_ACC_G_SAT_STATUS` to stop or resume saturation updates (`0` stops, non-zero runs; default is running). Stopping does not clear the last saturation. Resuming sets the saturation index to `-1`, so the next process publishes the table value
- ACC: added `ESP_IPA_ACC_S_CCM_STATUS` / `ESP_IPA_ACC_G_CCM_STATUS` to stop or resume CCM the same way
- AWB: added `ESP_IPA_AWB_S_STATUS` / `ESP_IPA_AWB_G_STATUS`. Resuming clears the applied statistics window and white-balance gain so the next process publishes them again
- IAN: added `ESP_IPA_IAN_S_CT_STATUS` / `ESP_IPA_IAN_G_CT_STATUS` for color-temperature estimation. Luma estimation keeps running. Resuming sets the color-temperature index to `-1`

## 2.4.0

- Added `esp_ipa_pipeline_set_config(handle, config, sensor, metadata)` to rebuild IPA modules from a new `esp_ipa_config_t` (not thread-safe): create a temporary pipeline (IPA + map), run `init` into `metadata`, swap `ipa_array`/`map`/`config` into the caller's handle, then destroy the temporary pipeline (which now owns the old modules); on failure destroy the temporary pipeline and leave the handle unchanged
- Supported multiple JSON configuration files for the same sensor; those files must each set a unique `description` (other sensors may reuse the same value)
- Added AWB model 3 (fixed CT): JSON `fixed_ct { default_ct, presets:[{ct,rg,bg},...] }`; runtime `esp_ipa_awb_set_fixed_ct(handle, K)` (exact preset match, else `ESP_ERR_INVALID_ARG`); process applied active CT preset; published pipeline `ct` for ACC
- Added IAN: JSON `ian.color_temp.disable`; when `true`, kept the `color_temp` block but did not generate IAN CT (`config->ct` stays NULL, so `cal_ct` does not overwrite `ct`)
- Updated AGC: `luma_low`/`luma_high` hold band followed the PWL/meter-shifted target so gain did not hunt inside the band
- Added JSON global `writable`: when `true`, stripped `const` from that file's generated IPA config data so parameters are runtime-writable
- Updated ACC LSC: gain nodes may omit nested `table` and set `scale` (optional `base_gain`) so config generation blended the base LSC arrays toward 1.0 (`out = 1 + (base - 1) * scale`) into static tables for that gain

## 2.3.0

- AEN: add backlight enhancement mode — detect backlight from histogram low/high ratios and env luma thresholds, debounce with `detect_count_threshold` / optional `detect_count_margin` (defaults to `detect_count_threshold`), smooth degree with `hist_ratio_filter`, then select a dedicated GAMMA table by backlight degree
- AGC: optional `gain_only` mode with fixed `exposure.fixed_exposure_time`; process path only adjusts gain
- AGC: skip `luma_low`/`luma_high` dead-band when `luma_pwl` is enabled so the PWL-shifted target can take effect
- ACC LSC: optional JSON `lsc.disable_gain` disables LSC when sensor gain is at or above the threshold (`<=0` keeps LSC always on by gain)
- AWB model_2: clear stale ref-point counters on stable frames so brief glare cannot skew CT
- Added support for setting and retrieving IPA pipeline parameters and status
- Added support for setting and retrieving the AGC maximum and minimum exposure values

## 2.2.0~1

- Fix `Failed to resolve component 'esp_ipa'` at configure time for component-registry consumers (namespaced `espressif__esp_ipa`): route the prebuilt's component-lib dependency through the `${COMPONENT_LIB}` target instead of the component name.

## 2.2.0

- Added information about the document system to README.md.
- Fixed linking issue on the Arduino platform.
    - Added `libesp_ipa_newlib.a` to support builds using the Newlib C library.
- Added a static linking method that prevents unused functions from being included in the final firmware, reducing its size.
- ACC CCM: optional `gain_lut` blends the CT-selected CCM toward identity by sensor gain: `output = (1-s)*I + s*ccm`, where `s` is linearly interpolated from the LUT (`enable` + `table` with `gain` / `strength`)
- AGC: fix exposure and gain not being updated when average luma is zero
- IAN: fix `env.luma.avg` stuck at zero in very dark scenes

## 2.1.0

- AGC: optional JSON `agc.gain.max` maps to `esp_ipa_agc_config_t::max_gain`; when greater than zero, clamps the gain chosen by AGC after applying the sensor `min_gain` / `max_gain` limits; zero keeps previous behaviour (no extra cap)
- AWB **model_2 (zone classifier)**: classify each AWB by chromaticity against a **zone** table; neutral CT bands vote for illuminant selection, while **GREEN** / **SKIN** zones exclude those cells from the vote.
- Fix a compilation issue that occurred when no input configuration file was provided
- Fix issues in Model 1: did not check for the minimum required number of white points, and incorrectly cached previous RG and BG values.

## 2.0.0

- AGC adds environment-luma-driven target luma shift via a PWL (piecewise linear) curve
    - New `luma_pwl` object in AGC JSON config with `enable` flag and `table` array
    - When `enable` is `true`, the AGC reads `env.luma.avg` each frame and linearly interpolates `luma_shift` from the table, shifting `luma_target` accordingly
    - `enable: false` disables the feature with zero overhead; other AGC logic is unaffected
- AWB sub-window: add green-based filter and linear tent weight (dark / mid / bright)
- AWB `update_rg_bg`: refactor to one metadata update path when red or blue step threshold is met.
- AGC supports the sensor without gain control
- Refactor esp_ipa_config Python code
    - Separate algorithm modules into individual files to improve code maintainability
    - Use f-strings to improve code readability
- Add environmental luminance mode to the AGC light metering algorithm
    - **BREAKING CHANGE:** The type of "luma_threshold" in the "esp_ipa_agc_meter_light_threshold" structure has been changed from "uint32_t" to "uint8_t". Valid range is now 0-255. If your code uses values greater than 255, you must update them accordingly.
- Gamma controller now supports configuring each channel individually (R, G, and B)

- Fix issue where color temperature could not recover from excessively low values in certain cases
- Fix issue where RG and BG were calculated directly from statistics instead of using the current configuration's CT module
- Fix IAN hist low_value_radio and high_value_radio: sum all segment counts in [low_index_start..low_index_end] and [high_index_start..high_index_end] instead of using only the last segment (fixes back_light and AGC highlight logic)

## 1.3.1

- Fix ATC Json parameter compatibility
- Fix ISP header file compilation issue when esp-idf version >= 6.0

## 1.3.0

- Add auto BLC(black level correction) algorithm

## 1.2.0

- Add ATC model 0 algorithm
- Package the libesp_ipa.a library that compiled based on esp-idf master(v6.0.0)

## 1.1.0

- Modify the exposure adjustment algorithm of the part-anti-flicker mode
    - If the target gain exceeds the maximum or minimum value, the AGC ignores the anti-flicker and uses all exposure time

## 1.0.1

- Fix the light flicker issue in the part-anti-flicker mode

## 1.0.0

- Add extended configuration to set hue, brightness and statistics window
- Add an autofocus control algorithm to set the sensor focus position by controlling the sensor motor

## 0.3.0~1

- Fix the compiling error with esp-idf v5.4-

## 0.3.0

- Add ATC to configure sensor AE target level by JSON configuration
- AGC different directions of gain and exposure adjustment support different speed parameters
- AGC supports the all exposure range in the part anti-flicker mode
- ACC supports LSC JSON configuration
- ACC adds CCM model 1 to calculate CCM by interpolation algorithm
- ADN JSON configuration supports to generate Gaussian matrix by sigma parameter
- AWB supports to configure statistics parameters
- Pipeline global variables support buffer pointer
- Pipeline supports to add customized IPA node

## 0.2.0

- Added auto color correction algorithm for ISP image color management module
- Added auto denoising algorithm for ISP image denoising module
- Added auto enhancement algorithm for ISP image enhancement module
- Added auto exposure and gain control algorithm for sensor exposure and gain control module
- Added image analysis algorithm to analyze image color temperature and luma
- Added pipeline global variable management functions
- Added script to transform JSON configuration file to C source code for algorithms
- Modified ESP-IDF version from v5.3 to v5.4 to support full ISP modules

## 0.1.0

- Initial version for esp_ipa component

### Enhancements

- Gray world algorithm for auto white balance
- Luma threshold algorithm for auto gain control

