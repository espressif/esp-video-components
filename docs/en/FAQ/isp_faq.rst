***********
ISP FAQ
***********

:link_to_translation:`zh_CN:[中文]`

This document lists ISP-related FAQs.

This document groups image-quality issues into brightness, sharpness and noise,
colour, and contrast/transparency. For parameter types, valid ranges, and complete
definitions, see section 3 of ``esp_ipa/README.md``.

Every adjustment step in this FAQ is a suggested starting step. Before writing a
new value, validate it and all coupled values against the current value and the
range for the actual target in section 3 of ``esp_ipa/README.md``. If the
suggested step would exceed a bound, shrink the step; if the current value is
already at the bound in that direction, keep it and follow another FAQ entry or
recalibrate instead of continuing to change it.

Brightness
==========

Apply a brightness entry only when the loaded JSON already contains the object
it edits. Adjust ``target`` for overall brightness only when ``agc.luma_adjust``
exists. If that object is absent and brightness is controlled by ``atc``, do not
apply this entry and do not add ``agc``. Adjust environment-luma mapping only
when ``agc.luma_pwl`` exists and ``enable`` is true. If that object is absent,
keep using the base ``target`` and do not create ``luma_pwl``.

#. The whole image is too dark or too bright: adjusting the AE target

   **[Symptom]** The whole image is too dark or too bright, affecting both bright
   and dark areas. The problem usually remains under the same lighting instead of
   appearing only in shadows, faces, or one region.

   **[Analysis]** This is usually an AE target issue. Check
   ``agc.luma_adjust.target`` only when the loaded JSON contains
   ``agc.luma_adjust``. If that object is absent and brightness is controlled by
   ``atc``, do not apply this entry and do not add ``agc``. If the application
   changes the Meter Target Offset at runtime, or if ``agc.luma_pwl`` is enabled,
   the effective target can also be changed by a runtime offset or
   environment-luma mapping. Confirm the active sensor and JSON file before
   editing.

   **[Solution]** Adjust ``agc.luma_adjust.target`` in small steps: increase it
   when the image is too dark and decrease it when the image is too bright. A first
   step of 5 to 10 is recommended. Move ``target_low`` and ``target_high`` by the
   same delta and keep ``target_low < target < target_high``. Wait for AE to settle
   in the same scene and check that highlights are not clipped.

#. The image is dark only in low light: adjusting environment-luma mapping

   **[Symptom]** Bright daylight is normal, but the image becomes noticeably dark
   at night, indoors, or in another particular environment.

   **[Analysis]** This entry applies only when the loaded JSON already has
   ``agc.luma_pwl``. If that object is absent, keep using the base ``target`` and
   do not create ``luma_pwl``. When ``agc.luma_pwl.enable`` is ``true``, the
   effective AE target is the base ``agc.luma_adjust.target`` plus the interpolated
   ``luma_shift`` from
   ``agc.luma_pwl.table`` and ``env.luma.avg``. Raising the base target changes all
   environments and may overexpose daylight.

   **[Solution]** Find the ``agc.luma_pwl.table`` row corresponding to the affected
   environment and slightly increase its ``luma_shift``; decrease it to make that
   environment darker. Keep the table sorted by ``env_luma`` and verify several
   environments. If the application sets a runtime target offset, check it first
   because it can override the JSON behaviour.

#. A backlit face is dark or shadows are hard to see: improving shadow detail

   **[Symptom]** Windows, sky, or other highlights are already normal or close to
   clipping, but a face or shadow area is still too dark. Increasing overall
   exposure makes the highlights worse.

   **[Analysis]** This is not a typical low AE target. First identify the gamma
   table that is actually active. In IR night, ``ir.model0_param.night_gamma``
   supplies the curve when present, and that path does not read
   ``aen.gamma.use_gamma_param``: when ``night_gamma.gamma_param`` is present, it
   regenerates Y from that value; only when ``gamma_param`` is omitted does it
   use the explicit ``y``, and ``x`` must be the 16 nodes required by README
   section 3.2.9 (``16, 32, ..., 240, 255``). Otherwise, when
   ``aen.gamma.backlight`` is configured and backlight detection has triggered,
   the ``aen.gamma.backlight.table`` row selected by the backlight degree is
   used. In all other cases the regular ``aen.gamma.table`` row selected by
   ``aen.gamma.luma_env`` is used. Regular AEN and backlight tables then branch
   on their own active ``use_gamma_param``: with it true, the curve is generated
   from ``gamma_param`` and the row's ``y`` has no effect; with it false, only
   the explicit ``x`` / ``y`` (or per-channel ``red`` / ``green`` / ``blue``
   ``x`` / ``y``) is used and the row's ``gamma_param`` has no effect. Escalate
   when the active backlight or night override cannot be confirmed.

   **[Solution]** In IR night, when ``night_gamma.gamma_param`` is configured,
   slightly decrease that value, normally by about 0.05, to lift mid and low
   brightness. If ``gamma_param`` is omitted and an explicit ``y`` is used, hand
   the calibrated curve to calibration instead of changing points by eye, and do
   not apply AEN's ``use_gamma_param``. For a regular or backlight table, decrease
   the selected row's ``gamma_param`` only when that table's ``use_gamma_param``
   is true. Select a regular-table row by the current ``luma_env`` value and a
   backlight-table row by the current backlight degree. If the table is an
   explicit curve, do not edit the inactive ``gamma_param``; its ``y`` points are
   a calibrated curve, so hand it to calibration. Do not keep increasing
   ``agc.luma_adjust.target`` when highlights are already clipped. Check both
   shadow detail and highlights after the change and revert it if the image
   becomes hazy or excessively bright.

#. The image flickers or has horizontal bands: configuring anti-flicker

   **[Symptom]** Brightness changes periodically, or scrolling horizontal bands
   appear under indoor lighting but are less visible in natural light.

   **[Analysis]** This is usually a mismatch between exposure timing and the local
   AC frequency, not an AE target problem. Check whether
   ``agc.anti_flicker.mode`` enables anti-flicker and whether
   ``agc.anti_flicker.ac_freq`` matches the local mains frequency.

   **[Solution]** Set ``agc.anti_flicker.ac_freq`` to the local frequency, usually
   50 or 60 Hz, and choose ``full``, ``part``, or ``none`` according to the
   application. Verify under the actual indoor light source. Do not use a higher AE
   target to remove flicker.

Sharpness and Noise
===================

#. There is heavy noise in low light: reducing high-gain noise

   **[Symptom]** Luma or colour noise becomes obvious when the scene is dark or
   the sensor gain is high, while sharpness is acceptable in bright scenes.

   **[Analysis]** ``adn.bf`` selects Bayer denoising parameters by sensor gain.
   Low-light noise should first be addressed at the high-gain nodes'
   ``param.level``. Increasing low-gain nodes would also blur daytime images.
   Stronger denoising trades texture detail for cleaner output. If the symptom is
   seen in IR night and ``ir.model0_param.night_bf`` is present, that override
   supplies night denoising and stops ADN Bayer updates, so edit
   ``night_bf.level``. If ``night_bf`` is omitted, keep editing ``adn.bf``. When
   the IR lamp turns off, ``ir_enable`` is cleared first, but until
   ``night_switch_day_time_us`` ends and day starts, the night Bayer filter and
   related blocks keep the last night values. Do not treat lamp-off or a cleared
   ``ir_enable`` as proof that the regular table is active. Escalate when it is
   unclear whether the night override is active.

   **[Solution]** Edit the denoising field that is actually applied: in IR night,
   including the ``night_switch_day_time_us`` wait after lamp-off, edit
   ``night_bf.level`` when that key is present; otherwise find the
   ``adn.bf[].param.level`` node used at the actual high gain. Increase it by 1
   to 2 per trial. If texture is visibly smeared, reduce it again. First rule out
   lens, focus, and insufficient exposure before increasing denoising. Escalate
   when the active field cannot be confirmed.

#. Fine details are smeared: reducing denoising blur

   **[Symptom]** Noise is acceptable, but fabric, hair, or small textures are
   missing and the image looks painted over, especially in dark or high-gain scenes.

   **[Analysis]** The denoising level for the active field is probably too strong.
   Check that field first. Sharpening can enhance edges but cannot restore texture
   already removed by denoising. Use the same branch as the low-light-noise entry:
   in IR night, including the ``night_switch_day_time_us`` wait after lamp-off,
   edit ``night_bf.level`` when ``ir.model0_param.night_bf`` is present; otherwise
   keep editing regular ``adn.bf``. Do not treat lamp-off or a cleared
   ``ir_enable`` as proof that the regular table is active. Escalate when it is
   unclear whether the override is active.

   **[Solution]** Follow the same active-field branch as the low-light-noise
   entry, but decrease the value: in IR night, including the
   ``night_switch_day_time_us`` wait after lamp-off, reduce ``night_bf.level``
   when that key is present; otherwise slightly reduce ``adn.bf[].param.level``
   at the active gain, normally by 1 to 2 per trial, and compare texture and noise
   under the same lighting and gain. If noise becomes unacceptable, balance
   denoising and detail instead of compensating with a large sharpening increase.
   Escalate when the active field cannot be confirmed.

#. The image is not sharp enough: adjusting sharpening

   **[Symptom]** Focus is correct and noise is acceptable, but object edges still
   look soft.

   **[Analysis]** ``aen.sharpen`` selects sharpening parameters by sensor gain.
   Modify the node near the actual operating gain and first check
   ``param.h_coeff`` and ``param.m_coeff``. If high-gain denoising has removed
   texture, increasing sharpening will mainly amplify noise. Use the same night-
   override condition as the low-light-noise entry: in IR night, including the
   ``night_switch_day_time_us`` wait after lamp-off, when
   ``ir.model0_param.night_sharpen`` is present that override supplies night
   sharpening and stops AEN sharpen updates, so edit ``night_sharpen``; if it is
   omitted, keep editing ``aen.sharpen``. Do not treat lamp-off or a cleared
   ``ir_enable`` as proof that the regular table is active. Escalate when it is
   unclear whether the override is active.

   **[Solution]** Edit the sharpening field that is actually applied: in IR
   night, including the ``night_switch_day_time_us`` wait after lamp-off, slightly
   increase ``h_coeff`` or ``m_coeff`` under ``night_sharpen`` when that key is
   present; otherwise increase the active regular-table node, normally by 0.2 to
   0.3 per trial. Check flat areas for noise and edges for halos. If noise is also
   present, first reassess the active denoising field using the same branch as the
   low-light-noise entry. Escalate when the active field cannot be confirmed.

#. Edges have halos or ringing: reducing excessive sharpening

   **[Symptom]** Bright or dark outlines, repeated contours, or unnatural edges
   appear around high-contrast objects and text.

   **[Analysis]** This is a typical sign of excessive sharpening. Check the
   sharpening parameters at the current gain. Increasing sharpening further will
   make the artefacts more visible. Use the same night-override condition as the
   low-light-noise entry: in IR night, including the ``night_switch_day_time_us``
   wait after lamp-off, when ``ir.model0_param.night_sharpen`` is present, edit
   ``night_sharpen`` ``h_coeff`` / ``m_coeff``; if that key is omitted, keep
   editing ``aen.sharpen``. Do not treat lamp-off or a cleared ``ir_enable`` as
   proof that the regular table is active. Escalate when it is unclear whether the
   override is active.

   **[Solution]** Edit the sharpening field that is actually applied: in IR
   night, including the ``night_switch_day_time_us`` wait after lamp-off, slightly
   reduce ``h_coeff`` and ``m_coeff`` under ``night_sharpen`` when that key is
   present; otherwise reduce the corresponding regular-table node, normally by
   0.2 to 0.3 per trial, and verify with high-contrast edges. If the image remains
   soft after reducing halos, inspect the lens, focus, and the denoising path
   confirmed by the low-light-noise branch instead of changing CCM or LSC
   calibration data. Escalate when the active field cannot be confirmed.

Colour
======

#. The image has a yellow, blue, or other global colour cast: adjusting white balance

   **[Symptom]** Grey or white objects have a mild, consistent colour cast across
   several scenes, such as yellow, warm, blue, or cool.

   **[Analysis]** If the cast is mild and independent of the light source, check
   ``red_gain_scale`` and ``blue_gain_scale`` in the AWB configuration. If it
   appears only under one lamp or colour-temperature range, the problem may be in
   ``awb.zones``, ``awb.ref_points``, or other calibration data; a global gain scale
   should not hide it.

   **[Solution]** For an AWB profile that supports and configures these scale
   parameters, adjust ``awb.red_gain_scale`` or ``awb.blue_gain_scale`` by about
   0.05 per trial and verify with a grey card or white object. Revert the change and
   recalibrate AWB if other colour temperatures become worse.

#. Colours are too dull or too vivid: adjusting saturation

   **[Symptom]** Colours lack impact or are too weak, or they are excessively
   vivid and unnatural while brightness and white balance are acceptable.

   **[Analysis]** First identify which saturation table is active.
   When ``acc.saturation`` is an array, the colour-temperature field is
   ``acc.saturation[].value``. When it is an object, the colour-temperature field
   is ``acc.saturation.table[].value`` and the luma-table field is
   ``acc.saturation.luma_table[].saturation``. If ``luma_table`` is present, branch
   on ``luma_env``: when that variable exists and is at or below the last row's
   ``luma``, the nearest luma row's ``saturation`` is used. When ``luma_env`` is
   missing or above the last row, the colour-temperature ``value`` is used. Do not
   add ``value`` to a luma row, and do not edit only the colour-temperature table
   while the luma table is active. Do not correct saturation by changing AWB gains.

   **[Solution]** For dull colours, increase the row that is actually used; for
   colours that are too vivid, decrease it, normally by 16 per trial, and keep it
   inside the valid range. Edit ``value`` on a colour-temperature row and
   ``saturation`` on a luma row. To keep one table consistent, adjust the related
   rows of that same table rather than copying the other table's field. Verify skin
   tones, grey objects, and highly saturated objects.

#. Colour is wrong only under a particular light: deciding whether to recalibrate

   **[Symptom]** Colours are normal in daylight but become clearly yellow, green,
   or blue under a particular LED, fluorescent lamp, or other light source.

   **[Analysis]** This is usually not a global AWB scale issue. The AWB colour
   temperature reference points, zones, or CCM calibration may not match the actual
   light source. Changing a global ``red_gain_scale`` or ``blue_gain_scale`` may
   improve one lamp while damaging other illuminants.

   **[Solution]** Do not change the global scales first. Record the light source,
   colour temperature, and AWB statistics, then review ``awb.zones``,
   ``awb.ref_points``, and ``acc.ccm.table`` through the calibration process.
   Recalibrate the relevant data when stable support for that light source is
   required, and verify across multiple colour temperatures.

#. The image has vignetting or abnormal corner colour: handling lens shading

   **[Symptom]** The centre has normal brightness and colour, but the corners are
   darker or have a colour cast, which may vary with the lens, aperture, or
   resolution.

   **[Analysis]** This is an LSC or optical-system calibration issue. Check the
   image size, gain nodes, and calibration arrays under ``acc.lsc``. LSC arrays are
   measured for a specific sensor, lens, resolution, and colour temperature and
   should not be changed by visual guesswork.

   **[Solution]** Confirm that the active resolution matches ``acc.lsc.img_w``,
   ``img_h``, and ``lsc_tbl_size``. If vignetting or corner colour remains, repeat
   LSC calibration. Do not copy ``calibrations_*_tbl`` values from another sensor.

Contrast and Transparency
=========================

#. The image looks grey and lacks transparency: increasing contrast

   **[Symptom]** Average brightness and colour are acceptable, but the image looks
   grey, flat, and lacking in tonal separation.

   **[Analysis]** This differs from overall brightness. Check
   ``aen.contrast[].value`` at the sensor-gain node currently in use. If only the
   shadows lack detail while highlights are normal, also distinguish a gamma issue.
   Do not raise the AE target just to improve transparency. If the symptom is seen
   in IR night and ``ir.model0_param.night_contrast`` is present, that value
   supplies night contrast and stops AEN contrast updates, so edit
   ``night_contrast``. If it is omitted, keep editing ``aen.contrast``. When the
   IR lamp turns off, ``ir_enable`` is cleared first, but until
   ``night_switch_day_time_us`` ends and day starts, night contrast keeps the last
   night value. Do not treat lamp-off or a cleared ``ir_enable`` as proof that the
   regular table is active. Escalate when it is unclear whether the override is
   active.

   **[Solution]** Edit the contrast field that is actually applied: in IR night,
   including the ``night_switch_day_time_us`` wait after lamp-off, edit
   ``night_contrast`` when that key is present; otherwise slightly increase
   ``aen.contrast[].value`` at the active gain node, normally by 10 per trial, and
   check highlights and shadows. If the image becomes harsh or highlights clip,
   reduce the value or revert the change. Escalate when the active field cannot be
   confirmed.

#. Tonal separation is weak: distinguishing contrast from brightness

   **[Symptom]** The user feels that the image has no depth but cannot tell whether
   it is too dark, too bright, or simply has too little contrast.

   **[Analysis]** If the whole image has the wrong brightness, first follow the
   applicability rules of the overall-brightness entry: check
   ``agc.luma_adjust.target`` only when the loaded JSON contains
   ``agc.luma_adjust``. If that object is absent and brightness is controlled by
   ``atc``, do not apply the AGC target and do not add ``agc``; consult the ATC
   parameters in section 3.2.7 of ``esp_ipa/README.md``, or escalate. If average
   brightness is correct but the difference between dark and bright areas is
   small, check ``aen.contrast[].value``. If highlights are normal but shadows
   lack detail, check the gamma table that is actually active (a night override,
   a triggered ``aen.gamma.backlight.table``, or the regular table selected by
   ``luma_env``) and the generation rule for that path: ``night_gamma`` follows
   whether ``gamma_param`` is present, while regular AEN and backlight tables
   follow their own ``use_gamma_param``. These parameters have different roles
   and should not be changed together. In IR night, edit ``night_contrast`` or
   ``night_gamma`` when that key is present and active; a missing key still uses
   the regular table. Escalate when the active override cannot be confirmed.

   **[Solution]** Fix the scene and lighting, then decide whether brightness is
   globally shifted. For a global shift with ``agc.luma_adjust`` present, change
   only the AE target using the overall-brightness entry. For a global shift on
   an ``atc`` path, consult README section 3.2.7 or escalate, and do not write
   ``agc.luma_adjust.target``. Change contrast when average brightness is
   correct, or gamma when only shadows are affected. Change one direction at a
   time and verify before continuing.

#. Blacks are crushed or contrast is too strong: reducing excessive contrast

   **[Symptom]** Dark areas lose detail and become pure black, or the overall
   contrast looks harsh and unnatural.

   **[Analysis]** First check ``aen.contrast[].value`` at the current gain, and
   the gamma table that is actually active (a night override, a triggered
   ``aen.gamma.backlight.table``, or the regular table selected by ``luma_env``)
   together with its generation rule: ``night_gamma`` follows whether
   ``gamma_param`` is present, while regular AEN and backlight tables follow
   their own ``use_gamma_param``. Do not directly change ``acc.blc.blc_table``
   for a contrast problem; BLC is sensor black-level calibration, and an
   incorrect value can shift black level and colour. In IR night, edit
   ``night_contrast`` or ``night_gamma`` when that key is present and active; a
   missing key still uses the regular table. Escalate when the active override
   cannot be confirmed.

   **[Solution]** Slightly reduce contrast first. If gamma still needs adjusting:
   in IR night, decrease ``night_gamma.gamma_param`` when that field is
   configured; hand an explicit IR ``y`` that omits ``gamma_param``, and an
   explicit regular or backlight ``y``, to calibration. For a regular AEN or
   backlight table, decrease the selected row's ``gamma_param`` only when that
   table's ``use_gamma_param`` is true, and do not edit an inactive
   ``gamma_param``. Change one parameter at a time and keep the original value
   for rollback. If black level differs between Bayer channels or changes
   abnormally with gain, stop visual tuning and review BLC calibration.

#. Blacks are grey or Bayer-channel black levels disagree: checking black level

   **[Symptom]** Blacks remain grey after reducing contrast, or the image has a
   colour cast and different black levels between Bayer channels.

   **[Analysis]** This may be a black-level correction (BLC), sensor pedestal, or
   RAW data-path issue rather than a normal transparency adjustment. The values in
   ``acc.blc.blc_table`` must match the sensor output bit depth and measured black
   level.

   **[Solution]** Confirm the RAW bit depth, BLC configuration, and exposure/gain
   nodes, then collect data with a uniform dark or covered scene for calibration.
   Do not change ``blc_top_left``, ``blc_top_right``, ``blc_bottom_left``, or
   ``blc_bottom_right`` based only on subjective results from ordinary scenes.

#. How to choose a gamma curve for different lighting

   **[Symptom]** One gamma curve looks good in one scene, but another lighting
   condition makes the image grey, crushes the shadows, or clips the highlights.

   **[Analysis]** Scene brightness and dynamic range differ, so one global curve
   cannot fit all of them. Edit the table that is actually active. In IR night,
   when ``night_gamma`` is present, use that override and do not read
   ``aen.gamma.use_gamma_param``: if ``night_gamma.gamma_param`` is configured,
   adjust that value; an explicit IR curve must omit ``gamma_param``, use the 16
   ``x`` nodes required by README section 3.2.9 (``16, 32, ..., 240, 255``), and
   hand a calibrated curve to a person. When backlight detection has triggered,
   use the ``aen.gamma.backlight.table`` row for the current backlight degree;
   otherwise use the regular row selected by ``aen.gamma.luma_env``. Regular AEN
   and backlight tables then branch on their own active ``use_gamma_param``: when
   true, change that row's ``gamma_param``; when false, edit the explicit curve:
   use the row-level ``x`` / ``y`` when those are the only fields; if
   ``red`` / ``green`` / ``blue`` already exist, edit those channels' ``x`` / ``y``
   because row-level fields alone do not take effect. Check the ``x`` grid against
   the active table's own model: the regular table uses ``aen.gamma.model``, the
   backlight table uses ``aen.gamma.backlight.model``, and the two are independent
   (for example the regular table can be 0 while the backlight table is 1). When
   that table's model is 1, keep adjacent rows on the same ``x`` grid; otherwise
   that interval falls back to the left curve and stops Y interpolation. When the
   backlight table's model is 1, also confirm adjacent backlight-degree nodes
   still interpolate. Do not edit a row that is not selected, and do not use an
   S-curve that stretches both extremes for backlight.

   **[Solution]** Choose the direction for the active row and change one scene at
   a time, keeping the original curve. Use a higher-contrast curve for bright
   outdoors and low light: lower the dark output to reduce greyness and noise, and
   stretch the midtones. Use a lower-contrast curve indoors: raise the dark slope
   so blacks and shadows keep detail. For backlight, use a steep-then-flat
   low-contrast curve: raise the dark slope for the foreground and reduce the
   highlight slope so sky or lamps are not clipped. If a higher-contrast curve
   makes colours too vivid, follow the saturation entry and edit the saturation
   field that is actually used.

   .. figure:: ../../_static/faq/Gamma_for_different_scenarios.png
      :align: center
      :alt: Gamma curve selection for different lighting scenarios
      :figclass: align-center

      Gamma curve selection for different lighting scenarios

#. How to set a high-contrast or low-contrast gamma curve

   **[Symptom]** An explicit gamma curve is needed for bright outdoor or low-light
   contrast, or for keeping shadow detail in backlight.

   **[Analysis]** The two 16-point curves below are shape examples for a regular
   AEN or backlight table whose own ``use_gamma_param`` is false. IR-night
   ``night_gamma`` does not read that switch: when ``night_gamma.gamma_param`` is
   configured, adjust that value; an explicit IR curve must omit ``gamma_param``,
   keep ``x`` as the README section 3.2.9 grid ``16, 32, ..., 240, 255``, hand a
   calibrated ``y`` to a person, and must not copy the example ``x`` grids below
   into ``night_gamma``. For regular AEN or backlight tables in
   parameter-generation mode these ``y`` values do not change the output; change
   ``gamma_param`` instead. Before writing, identify whether the active row uses
   row-level ``x`` / ``y`` or per-channel ``red`` / ``green`` / ``blue`` explicit
   curves. If the channel objects already exist, write those channels; editing
   only the row-level ``x`` / ``y`` does not enter the generated result. Check the
   ``x`` grid against the active table's own model: the regular table uses
   ``aen.gamma.model``, the backlight table uses ``aen.gamma.backlight.model``,
   and the two are independent (for example the regular table can be 0 while the
   backlight table is 1). When that table's model is 1, adjacent table rows must
   share the same ``x`` nodes for Y interpolation; changing ``x`` on only one row
   makes that interval fall back to the left curve. When the backlight table's
   model is 1, also confirm adjacent backlight-degree nodes still interpolate.
   Prefer adjusting ``y`` on the existing ``x`` grid in the direction of the
   example, keep ``y`` monotonically non-decreasing and inside the README range,
   and keep the calibrated-curve protection constraints. These are starting
   references, not a wholesale replacement of a per-sensor calibrated curve.

   **[Solution]** The higher-contrast example is for bright outdoor light or low
   light. It lowers dark ``y`` and increases the midtone slope:

   .. code-block:: text

      x:  4,  8, 12, 16, 24, 32, 40,  48, 64,  80,  96, 128, 160, 192, 224, 255
      y: 13, 25, 36, 47, 66, 83, 99, 112, 136, 155, 172, 198, 218, 233, 246, 255

   The lower-contrast example is for backlight or shadow detail. It raises dark
   ``y`` and flattens the highlight slope:

   .. code-block:: text

      x:  4,  8, 12,  16,  24,  32,  40,  48,  64,  80,  96, 128, 160, 192, 224, 255
      y: 38, 66, 88, 106, 133, 153, 169, 182, 201, 215, 226, 240, 248, 252, 254, 255

   If the active row is per-channel, write the fields that actually take effect
   under ``red`` / ``green`` / ``blue`` (usually all three together, unless only
   one channel needs correction). When the active table's own model is 1 (regular
   table: ``aen.gamma.model``; backlight table: ``aen.gamma.backlight.model``),
   do not replace ``x`` with a grid that differs from the neighbouring rows; keep
   the existing or shared neighbour ``x`` and change ``y`` in the example
   direction. Change neighbouring rows' ``x`` together only when the whole table
   needs a new grid, and for a backlight table confirm adjacent degree nodes still
   interpolate. Compare shadows, midtones, and highlights in the original scene. A
   higher-contrast curve can make colour look stronger; if skin or saturated
   objects clip, reduce the active saturation field using the saturation entry.
   Restore the original curve if the change overshoots, and do not change contrast
   or the AE target at the same time.
