.. _camera_control_interface:

Camera Control Interface (CCI)
==============================

:link_to_translation:`zh_CN:[中文]`

Overview and Design Goals
-------------------------

In an embedded camera system, the SoC and the image sensor usually communicate over two independent links: one carries image data, such as MIPI CSI-2 or DVP; the other carries control traffic and configures exposure, gain, frame rate, and similar parameters by reading and writing sensor registers.

In the MIPI Alliance specifications, that low-speed control link is the **Camera Control Interface (CCI)**. To hide differences between physical buses and keep sensor drivers portable, the stack abstracts this link as a camera control bus layer implemented by the ``esp_sccb_intf`` component. The main design goals are:

* **Bus independence**: Keep sensor register sequences separate from the underlying I2C or I3C controller.
* **Drop-in bus migration**: When the board moves from classic I2C to I3C, upper-layer sensor drivers do not need code changes.
* **Multiple instances**: The host can attach and control several camera modules on different buses at the same time, for example in a dual-camera design.

.. note::

   **Why the APIs use the** ``esp_sccb_*()`` **prefix**

   Public APIs in this layer use the ``esp_sccb_*()`` prefix. The name comes from early camera modules, especially OmniVision parts, that used the proprietary **SCCB (Serial Camera Control Bus)** protocol. Early ESP32-CAM software followed the same naming. Modern sensors use standard I2C or I3C, and the interface is functionally equivalent to **CCI**. The ``esp_sccb_*()`` prefix is kept for compatibility and for a clear camera-control meaning in the ESP camera stack.

Layered Architecture
--------------------

The camera control interface uses an abstract API with interchangeable backends. From top to bottom, the layers are the sensor driver, the control abstraction, and the physical bus driver:

.. code-block:: text

   +-------------------------------------------------------+
   |      Upper-Layer Camera Sensor Drivers (OV/SC/IMX)    |
   +-------------------------------------------------------+
                              |  Unified Calls: esp_sccb_* API
                              v
   +-------------------------------------------------------+
   |  esp_sccb_intf (Camera Control HAL / Equivalent to CCI)|
   +---------------------------+---------------------------+
                               |  Polymorphic Implementations
               +---------------+---------------+
               v                               v
   +-----------------------+       +-----------------------+
   |       sccb_i2c        |       |       sccb_i3c        |
   | (Wraps esp-driver-i2c)|       | (Wraps esp-driver-i3c)|
   +-----------------------+       +-----------------------+
               |                               |
               v                               v
      [ Legacy I2C Bus ]              [ High-Speed I3C Bus ]

Layer Responsibilities
^^^^^^^^^^^^^^^^^^^^^^

1. **Sensor drivers**

   * Own model-specific logic for sensors such as OV5647, SC2336, or IMX219, including register init tables and imaging-parameter setup.
   * Use only the abstract handle ``esp_sccb_io_handle_t`` and APIs such as ``esp_sccb_transmit_reg_a8v8()`` and ``esp_sccb_transmit_reg_a16v8()``. They do not depend on the physical bus type.

2. **Camera control abstraction (** ``esp_sccb_intf`` **/ CCI equivalent)**

   * Defines a shared operation table for the common camera cases: **8-bit / 16-bit register addressing** and **byte-stream read/write timing**.
   * Acts as the software CCI surface and dispatches transfers to the selected backend.

3. **Bus backends (** ``sccb_i2c`` **and** ``sccb_i3c`` **)**

   * **I2C backend (** ``sccb_i2c`` **)**: Wraps ``esp-driver-i2c`` and uses a standard I2C master controller. Suitable for most sensors at 100 kHz or 400 kHz.
   * **I3C backend (** ``sccb_i3c`` **)**: Wraps ``esp-driver-i3c``, attaches the device as a legacy I2C target on an I3C master bus, and reuses the same upper APIs. Suitable when the SoC uses an I3C controller for camera control.

Application Workflow
--------------------

Integration follows three steps: **create the physical bus -> create the control handle -> bind the sensor driver**.

1. **Create the physical bus**: From the board schematic, create an I2C master bus with ``i2c_new_master_bus()`` or a synchronous I3C master bus with ``i3c_new_master_bus()``.
2. **Create the camera control handle**: Call ``sccb_new_i2c_io()`` or ``sccb_new_i3c_io()`` with the bus handle, the sensor device address, and the bus speed to obtain an ``esp_sccb_io_handle_t``.
3. **Bind the sensor driver**: Store the handle in ``esp_cam_sensor_config_t`` and pass it to the sensor probe function, such as ``sc2336_detect()``. After a successful probe, register access for that sensor goes through this control bus.

Feature Overview
----------------

The ``esp_sccb_intf`` component provides the following features:

- :ref:`Create and delete IO handles <sccb-io-lifecycle>` — create an SCCB IO handle on an I2C or I3C master bus, then release it when finished.
- :ref:`Register read and write <sccb-reg-ops>` — register APIs for different address and value widths.
- :ref:`Integration with camera sensor drivers <sccb-sensor-integration>` — pass the SCCB IO handle to a sensor driver for probe and cleanup.
- :ref:`Kconfig options <sccb-kconfig-options>` — configuration options provided by ``esp_sccb_intf``.

.. _sccb-io-lifecycle:

Create and Delete IO Handles
^^^^^^^^^^^^^^^^^^^^^^^^^^^^

Before using ``esp_sccb_intf``, the application creates the physical bus, then creates an ``esp_sccb_io_handle_t`` with the matching backend factory.

SCL, SDA, and the bus clock come from the application schematic. The samples below use ``scl_gpio``, ``sda_gpio``, and ``scl_speed_hz``. You can hard-code them or define them in the project's ``Kconfig.projbuild`` and pass ``CONFIG_*`` symbols. Neither ``esp_sccb_intf`` nor the sensor components provide these symbols.

Create on an I2C Bus
~~~~~~~~~~~~~~~~~~~~

1. Include ``esp_sccb_intf.h`` and ``esp_sccb_i2c.h``.
2. Create an I2C master bus with ``i2c_new_master_bus()``.
3. Fill ``sccb_i2c_config_t`` and call ``sccb_new_i2c_io()`` to create the SCCB IO handle.
4. When finished, call ``esp_sccb_del_i2c_io()`` first, then ``i2c_del_master_bus()``.

.. code-block:: c

    #include "esp_sccb_intf.h"
    #include "esp_sccb_i2c.h"

    const int scl_gpio = 8;
    const int sda_gpio = 7;
    const uint32_t scl_speed_hz = 400000;

    i2c_master_bus_config_t i2c_bus_config = {
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .i2c_port = I2C_NUM_0,
        .scl_io_num = scl_gpio,
        .sda_io_num = sda_gpio,
        .glitch_ignore_cnt = 7,
    };
    i2c_master_bus_handle_t bus_handle = NULL;
    ESP_ERROR_CHECK(i2c_new_master_bus(&i2c_bus_config, &bus_handle));

    sccb_i2c_config_t sccb_config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = 0x36,       // 7-bit device address, without the read/write bit
        .scl_speed_hz = scl_speed_hz,
    };
    esp_sccb_io_handle_t sccb_io = NULL;
    ESP_ERROR_CHECK(sccb_new_i2c_io(bus_handle, &sccb_config, &sccb_io));

    /* ... read or write registers, or pass the handle to a sensor driver ... */

    // Release resources: delete the SCCB IO handle, then the I2C bus
    ESP_ERROR_CHECK(esp_sccb_del_i2c_io(sccb_io));
    ESP_ERROR_CHECK(i2c_del_master_bus(bus_handle));

Create on an I3C Bus
~~~~~~~~~~~~~~~~~~~~

1. The component defines ``ESP_SCCB_I3C_SUPPORTED`` when ``CONFIG_SOC_I3C_MASTER_SUPPORTED`` is set and ESP-IDF is 6.1.0 or later. Use that macro to check whether the I3C backend is available.
2. Include ``esp_sccb_intf.h`` and ``esp_sccb_i3c.h``.
3. Create a synchronous I3C master bus with ``i3c_new_master_bus()``.
4. Fill ``sccb_i3c_config_t`` and call ``sccb_new_i3c_io()`` to create the SCCB IO handle.
5. When finished, call ``esp_sccb_del_i3c_io()``, then delete the I3C bus.

.. code-block:: c

    #include "esp_sccb_intf.h"
    #if ESP_SCCB_I3C_SUPPORTED
    #include "esp_sccb_i3c.h"
    #endif

    #if ESP_SCCB_I3C_SUPPORTED
    const int scl_gpio = 8;
    const int sda_gpio = 7;
    const uint32_t scl_speed_hz = 400000;

    i3c_master_bus_config_t i3c_bus_config = {
        .sda_io_num = sda_gpio,
        .scl_io_num = scl_gpio,
        .clock_source = I3C_MASTER_CLK_SRC_DEFAULT,
        .i3c_scl_freq_hz_od = 1000000,
        .i3c_scl_freq_hz_pp = 12500000,
        .i3c_scl_pp_duty_cycle = 0.5,
        .i3c_scl_od_duty_cycle = 0.5,
        .i3c_sda_od_hold_time_ns = 25,
        // i3c_sda_pp_hold_time_ns stays zero-initialized
        .entdaa_device_num = 1,
        .internal_pullup_resistor_val = I3C_MASTER_INTERNAL_PULLUP_RESISTOR_DISABLED,
    };
    i3c_master_bus_handle_t i3c_bus_handle = NULL;
    ESP_ERROR_CHECK(i3c_new_master_bus(&i3c_bus_config, &i3c_bus_handle));

    sccb_i3c_config_t i3c_config = {
        .device_address = 0x36,       // 7-bit device address, without the read/write bit
        .scl_speed_hz = scl_speed_hz,
    };
    esp_sccb_io_handle_t i3c_io = NULL;
    ESP_ERROR_CHECK(sccb_new_i3c_io(i3c_bus_handle, &i3c_config, &i3c_io));

    /* ... read or write registers, or pass the handle to a sensor driver ... */

    // Release resources: delete the SCCB IO handle, then the I3C bus
    ESP_ERROR_CHECK(esp_sccb_del_i3c_io(i3c_io));
    ESP_ERROR_CHECK(i3c_del_master_bus(i3c_bus_handle));
    #endif

.. attention::

   Keep the following limits and thread-safety rules in mind for the I3C backend (``sccb_i3c``):

   - **Synchronous I3C master only**: Do not set ``flags.enable_async_trans`` when creating the I3C bus. Otherwise ``sccb_new_i3c_io()`` returns ``ESP_ERR_NOT_SUPPORTED``.
   - **Legacy I2C device limits**: The device is attached as a legacy I2C device on the I3C bus. Only a 7-bit address is supported, and the slave must not stretch the clock.
   - **Concurrent access and delete**: The I3C backend lock serializes only a **single low-level bus transfer**. ``esp_sccb_transmit_receive_reg_a8v8()`` runs in two phases (write the register address, then read the data), and each phase takes and releases the lock. Concurrent threads on the same device can interleave address and data phases, so callers must hold a shared external lock around all related reads and writes on that device. In addition, ``esp_sccb_del_i3c_io()`` must not run concurrently with any IO on the same handle. Before delete returns, every other thread must have finished using the handle, and the handle must not be used afterward.

.. _sccb-reg-ops:

Register Read and Write
^^^^^^^^^^^^^^^^^^^^^^^

After you have an ``esp_sccb_io_handle_t``, use the APIs in ``esp_sccb_intf.h`` to access device registers. In the API names, ``a`` is the register address width and ``v`` is the value width:

.. list-table:: Common register read/write APIs
   :header-rows: 1
   :widths: 35 35 30

   * - Write API
     - Read API
     - Description
   * - ``esp_sccb_transmit_reg_a8v8()``
     - ``esp_sccb_transmit_receive_reg_a8v8()``
     - 8-bit register address, 8-bit value
   * - ``esp_sccb_transmit_reg_a16v8()``
     - ``esp_sccb_transmit_receive_reg_a16v8()``
     - 16-bit register address, 8-bit value
   * - ``esp_sccb_transmit_reg_a8v16()``
     - ``esp_sccb_transmit_receive_reg_a8v16()``
     - 8-bit register address, 16-bit value
   * - ``esp_sccb_transmit_reg_a16v16()``
     - ``esp_sccb_transmit_receive_reg_a16v16()``
     - 16-bit register address, 16-bit value
   * - ``esp_sccb_transmit_reg_a16v32()``
     - ``esp_sccb_transmit_receive_reg_a16v32()``
     - 16-bit register address, 32-bit value
   * - ``esp_sccb_transmit_reg_a16()``
     - ``esp_sccb_transmit_receive_reg_a16()``
     - 16-bit register address, variable-length byte buffer
   * - ``esp_sccb_transmit_v16()``
     - ``esp_sccb_receive_v16()``
     - No register address; transfer a 16-bit value directly

The following example shows a common 16-bit address / 8-bit value read and write:

.. code-block:: c

    uint8_t chip_id_h = 0;
    ESP_ERROR_CHECK(esp_sccb_transmit_receive_reg_a16v8(sccb_io, 0x300A, &chip_id_h));

    // Write a configuration value to the register
    ESP_ERROR_CHECK(esp_sccb_transmit_reg_a16v8(sccb_io, 0x0100, 0x01));

.. _sccb-sensor-integration:

Integration with Camera Sensor Drivers
^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^^

In a typical application, store the ``esp_sccb_io_handle_t`` in the sensor config and pass it to an ``esp_cam_sensor`` probe function such as ``ov5647_detect()``. Free resources in reverse order of creation: **delete the sensor device -> delete the SCCB IO handle -> delete the physical bus**.

The sample below uses OV5647. That sensor uses MIPI CSI and is available only on targets with ``SOC_MIPI_CSI_SUPPORTED``. ``CONFIG_CAMERA_OV5647`` is disabled by default; enable it in menuconfig so the build includes ``ov5647.h`` and the driver. Other sensors likewise require the matching ``CONFIG_CAMERA_<SENSOR>`` option. Pins and clock frequency still come from the application.

.. code-block:: c

    #include "esp_sccb_intf.h"
    #include "esp_sccb_i2c.h"
    #include "esp_cam_sensor.h"
    #include "ov5647.h"

    const int scl_gpio = 8;
    const int sda_gpio = 7;
    const uint32_t scl_speed_hz = 100000;

    i2c_master_bus_config_t i2c_bus_config = {
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .i2c_port = I2C_NUM_0,
        .scl_io_num = scl_gpio,
        .sda_io_num = sda_gpio,
        .glitch_ignore_cnt = 7,
    };
    i2c_master_bus_handle_t bus_handle = NULL;
    esp_sccb_io_handle_t sccb_io = NULL;

    ESP_ERROR_CHECK(i2c_new_master_bus(&i2c_bus_config, &bus_handle));

    sccb_i2c_config_t sccb_config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = OV5647_SCCB_ADDR,
        .scl_speed_hz = scl_speed_hz,
    };
    ESP_ERROR_CHECK(sccb_new_i2c_io(bus_handle, &sccb_config, &sccb_io));

    esp_cam_sensor_config_t cam_config = {
        .sccb_handle = sccb_io,
        .reset_pin = -1,
        .pwdn_pin = -1,
        .xclk_pin = -1,
        .sensor_port = ESP_CAM_SENSOR_MIPI_CSI,
    };
    esp_cam_sensor_device_t *cam = ov5647_detect(&cam_config);
    if (cam != NULL) {
        /* Use the sensor device ... */
        ESP_ERROR_CHECK(esp_cam_sensor_del_dev(cam));
    }

    ESP_ERROR_CHECK(esp_sccb_del_i2c_io(sccb_io));
    ESP_ERROR_CHECK(i2c_del_master_bus(bus_handle));

.. _sccb-kconfig-options:

Kconfig Options
^^^^^^^^^^^^^^^

- ``CONFIG_ESP_SCCB_TRANS_TIMEOUT_DEFAULT``: Default wait timeout for one SCCB transfer, in milliseconds. The range is ``-1`` to ``2000``, and the default is ``500``. Set ``-1`` to wait forever.

API Reference
-------------

.. include-build-file:: inc/esp_sccb_intf.inc
