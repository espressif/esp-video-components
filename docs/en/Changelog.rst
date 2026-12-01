Changelog
=========

:link_to_translation:`zh_CN:[中文]`

This document records the description of each document update.

Version 0.1.0 (2026-04-16)
^^^^^^^^^^^^^^^^^^^^^^^^^^

- First interim version released.

Version 0.2.0 (2026-07-10)
^^^^^^^^^^^^^^^^^^^^^^^^^^

- Added and expanded English documentation, with synchronized updates to the Chinese documentation.
- Unified camera interface descriptions and fixed in-page cross-references, image paths, and some API names and file paths.

Version 0.3.0 (2026-08-31)
^^^^^^^^^^^^^^^^^^^^^^^^^^

- Documented ESP32-S31 (DVP/SPI/USB and JPEG hardware codec) and the JPEG hardware decoder video device (``/dev/video12``).
- Split JPEG encoder/decoder and H.264 encoder in the SoC and device-node tables; noted that H.264 hardware decode is not provided.
- Added an English entry for the ESP Video application development guide. The English text is not available yet; the page points to the Chinese documentation.
- Updated ``ESP_Video/commands.rst``: MIPI-CSI events, ``VIDIOC_RESTART``, motor formats, ``VIDIOC_SET_OWNER``, M2M buffer types, and the control ID overview.

Version 0.4.0 (2026-10-15)
^^^^^^^^^^^^^^^^^^^^^^^^^^

- Updated and aligned the English and Chinese ESP Video documentation, including the application development guide, command reference, API reference, and technology selection guide.

Version 0.4.1 (2026-11-03)
^^^^^^^^^^^^^^^^^^^^^^^^^^

- Get Started and Camera Sensor Tuning state that the PC tuning and analysis tool is requested from the Espressif business team (https://www.espressif.com/en/contact-us/sales-questions or sales@espressif.com). Both pages link to ``SUPPORT_POLICY`` and state that this repository does not publish an installable package.

Version 0.4.2 (2026-12-09)
^^^^^^^^^^^^^^^^^^^^^^^^^^

- Added camera control bus API descriptions.

Version 0.4.3 (2026-12-11)
^^^^^^^^^^^^^^^^^^^^^^^^^^

- Added the :doc:`ESP Video FAQ <FAQ/index>` section, summarizing common problems and answers during ESP Video development.
- Fixed some API parameter descriptions in the esp_sccb_intf component.

Version 0.4.4 (2026-12-11)
^^^^^^^^^^^^^^^^^^^^^^^^^^

- Fixed the error in setting the motor format mode in the ISP pipeline of ESP Video.
- Documented that VCM motor format is selected in Kconfig and applied once in ``detect()``; ``VIDIOC_S_MOTOR_FMT`` is not supported.