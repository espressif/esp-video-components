**********************
Camera Device FAQ
**********************

:link_to_translation:`zh_CN:[中文]`

This document lists camera-device FAQs.

#. How to troubleshoot abnormal data from a DVP camera sensor?

   **[Symptom]** The camera powers up normally and the host can read sensor data,
   but the image data is abnormal (for example colourful noise, mosaic, or heavy
   noise).

   **[Analysis]** Abnormal sensor output can come from a hardware fault, a logic-
   level mismatch between the sensor and the host, or a timing mismatch between
   them. For example, if the sensor output level is 1.8 V while the host input
   level is 3.3 V, the captured data can be wrong. If the sensor analogue ground
   and digital ground are not separated, the output can also be abnormal.

   **[Solution]** First verify that the camera module power and clock are normal.
   Then use an oscilloscope to capture VSYNC, HREF, PCLK, and DATA, and check
   whether the signals are correct. If a signal is abnormal, check the logic
   levels and timing between the sensor and the host. If the signals are normal,
   check whether the sensor connection cables are loose.
