---
name: tuning-image-quality
description: Route end-user image-quality symptoms to the structured ISP FAQ and safely guide edits to the active sensor IPA JSON profile. Use when the user says 想调亮/调暗、太暗/太亮、过曝、逆光脸黑、阴影看不清、发灰、偏黄/偏蓝/偏红/偏绿、颜色淡/太艳、噪点多、画面糊/锐化过头有白边、画面闪烁/横纹、暗角, or asks which agc/awb/acc/adn/aen/ian/atc/ir/wl parameter to change.
---

## FAQ-first routing

The symptom knowledge is maintained in the structured FAQ:

- Chinese: ``docs/zh_CN/FAQ/isp_faq.rst``
- English: ``docs/en/FAQ/isp_faq.rst``
- Parameter schema and legal ranges: ``esp_ipa/README.md`` section 3

Search the FAQ first and use its matching entry as the primary answer. The FAQ is
organized into four dimensions:

1. Brightness: overall brightness, environment-dependent darkness, backlight
   shadows, flicker and horizontal bands.
2. Sharpness and noise: low-light noise, denoising blur, insufficient sharpness,
   halos and ringing.
3. Colour: global colour cast, saturation, light-source-specific cast, vignetting
   and corner colour.
4. Contrast and transparency: grey/flat images, weak tonal separation, crushed
   blacks, and black-level mismatch.

Each entry has exactly three parts: ``[现象]`` / ``[分析]`` / ``[解决]``
(English: ``[Symptom]`` / ``[Analysis]`` / ``[Solution]``). Use halfwidth
brackets; esp-docs rejects the fullwidth brackets ``【】``.
Do not invent another parameter path when a matching entry exists.

## Mandatory customer-response rules

These rules are mandatory and take precedence over all other guidance in this
Skill.

1. **Read the FAQ before answering.** For every image-quality question, first
   read ``docs/zh_CN/FAQ/isp_faq.rst`` and locate the matching one of its four
   dimensions and numbered entries. Read the complete matching entry, including
   ``[现象]``, ``[分析]``, and ``[解决]``. For an English conversation,
   use ``docs/en/FAQ/isp_faq.rst``; the local Chinese FAQ remains the primary
   index when both are available. Do not answer from memory or jump directly to
   a JSON parameter.
2. **Ask before prescribing when information is insufficient.** If the user only
   says something broad such as “画面偏色” or “很糊”, first ask no more than one
   or two polite, high-value questions from the matching FAQ entry. Distinguish
   the scene, lighting, affected region, and whether the user has an original
   image or screenshot. If an image is provided, inspect the visible symptom
   first and do not ask for information that the image already establishes.
   Never claim that an image proves RAW statistics, sensor gain, registers, or
   calibration data.
3. **Use a strict knowledge-base fallback.** If the FAQ has no matching symptom
   after checking synonyms and all four dimensions, say clearly:
   “当前知识库暂无此特定现象的标准方案。” Do not invent a register, JSON path,
   value, or modification direction. Ask the customer for the scene description,
   original image or screenshot, chip and sensor model, and then recommend
   escalation to human technical support.

## Required workflow

1. **Resolve the FAQ source in this order.** Do not answer until one source has
   been successfully read:
   - First read the local ``docs/zh_CN/FAQ/isp_faq.rst`` or
     ``docs/en/FAQ/isp_faq.rst``.
   - If the customer project only has ``managed_components``, check for an
     installed FAQ or component documentation there.
   - If neither local source exists, retrieve the published FAQ for the
     conversation language:
     ``https://docs.espressif.com/projects/esp-video-components/zh_CN/latest/esp32p4/FAQ/isp_faq.html``
     or
     ``https://docs.espressif.com/projects/esp-video-components/en/latest/esp32p4/FAQ/isp_faq.html``.
     Use an available documentation search, web fetch, or browser tool; the
     published project index alone is not the FAQ.
   - If the published page cannot be retrieved, state that the knowledge base
     is unavailable and apply the strict fallback in rule 3. Do not answer from
     memory or imply that the online FAQ was checked.
2. Locate the JSON that is actually loaded, then read its current value.
   Start from the files passed in ``ESP_IPA_JSON_CONFIG_FILE_PATH``.
   ``esp_cam_sensor/project_include.cmake`` appends either a component default
   under ``sensors/<sensor>/cfg/`` or
   ``CONFIG_CAMERA_<SENSOR>_CUSTOMIZED_IPA_JSON_CONFIGURATION_FILE_PATH``.
   ``esp_ipa/CMakeLists.txt`` resolves each entry with the customer project
   root as ``BASE_DIR``, so the file may be a component default, a file inside
   ``managed_components``, or a project-relative custom profile. Do not choose
   a file only because it matches ``esp_cam_sensor/sensors/<sensor>/cfg/*.json``.
   When more than one profile is compiled in, match the sensor object and
   ``description`` of the configuration the application has loaded, including a
   later ``esp_video_isp_pipeline_set_ipa_config()`` switch. Editing any other
   compiled profile has no effect on the current picture. If the loaded sensor
   or ``description`` cannot be identified, ask before editing.
   Selecting the IR file is not enough when the symptom is seen in IR night. Read
   ``esp_ipa/README.md`` section 3.2.9 and the active profile's
   ``ir.model0_param``. While night ISP blocks are held—including while
   ``ir_enable`` is set, and during ``night_switch_day_time_us`` after the IR
   lamp turns off and ``ir_enable`` is cleared—a present night key stops that
   ADN/AEN block and supplies the value that is actually applied:
   ``night_bf`` replaces ``adn.bf``, ``night_demosaic`` replaces
   ``adn.demosaic``, ``night_sharpen`` replaces ``aen.sharpen``,
   ``night_gamma`` replaces ``aen.gamma``, and ``night_contrast`` replaces
   ``aen.contrast``. These keys are independent. An omitted key keeps the
   regular table updating, so edit that table. Do not treat lamp-off or a
   cleared ``ir_enable`` alone as proof that the regular table is active; the
   night Bayer filter, demosaic, sharpen, gamma and contrast remain until day
   starts. If the matching night key is present and that night hold is active,
   edit that night field when it is the same kind of scalar or coefficient the
   FAQ names; if the night block is calibrated data or its current effect
   cannot be confirmed, keep both tables unchanged and escalate to human
   support. Daytime output still follows the regular table even when night keys
   exist. Do not treat ``night_lsc`` as a customer tuning knob. Follow the FAQ
   ``[解决]`` / ``[Solution]`` text for the field that is actually applied;
   do not edit a stopped regular table while the night hold still applies.
3. Read the current value from the active JSON file and report the exact path and
   old value. Do not assume an example value in the FAQ is current.
4. Ask only the questions needed to distinguish whole-frame brightness from
   shadow-only darkness, noise from blur, colour cast from saturation, and
   contrast from brightness.
5. Apply a brightness entry only when the loaded JSON already contains the
   object it edits. Use ``agc.luma_adjust.target`` only when ``agc.luma_adjust``
   exists. If that object is absent and brightness is controlled by ``atc``, do
   not add ``agc`` and do not apply that entry. Use ``agc.luma_pwl`` only when
   that object exists and is enabled; if it is absent, stay on the base
   ``target`` and do not create ``luma_pwl``. Then change one parameter group
   per iteration, treating every FAQ step as a **suggested starting step only**,
   never as a guaranteed-safe increment.
   Before writing, read the parameter's range in `esp_ipa/README.md` section 3
   for the actual target/SoC (some ranges are target-specific, e.g. ESP32-P4)
   and compute the candidate value from the current value. Validate the
   candidate **and every coupled value as one atomic group** before writing:
   preserve constraints such as ``target_low < target < target_high`` (and
   their own bounds), sorted ``luma_pwl`` breakpoints, monotonic gamma data,
   and fixed array lengths. If the full suggested step would cross a range or
   coupled bound, shrink the step to the largest in-range step that respects
   the value's granularity. If the current value is already at the bound in
   the requested direction, or no smaller valid step exists, **do not edit**:
   keep the original value, tell the user this parameter is at its limit, and
   re-classify the symptom (another FAQ entry or escalation) instead of
   forcing the change. ``python3 -m json.tool`` checks JSON syntax only — it
   does not validate parameter ranges.
6. Do not hand-tune calibrated data such as ``acc.ccm``, ``acc.lsc``,
   ``acc.blc``, ``awb.zones``, ``awb.ref_points``, metering weights, or
   sensor-specific calibration tables. Never copy values between sensors or
   between day and IR profiles.
7. Validate with ``python3 -m json.tool <file>`` before building, show
   ``file + JSON path + old → new``, ask before ``idf.py build``, and never flash
   or monitor automatically.
8. Verify in a fixed scene after AE and AWB settle. If the change overshoots,
   halve the step; if two iterations do not converge, revert and re-classify
   instead of stacking another parameter.

