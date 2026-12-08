.. _camera_control_interface:

相机控制接口
========================

:link_to_translation:`en:[English]`

概述与设计目标
--------------

在嵌入式相机系统中，主控芯片与图像传感器之间通常通过两条相互独立的链路通信：一条用于传输图像数据，例如 MIPI CSI-2 或 DVP；另一条用于控制传感器，通过读写内部寄存器来配置曝光、增益和帧率等参数。

在 MIPI 联盟规范中，这条低速控制链路称为 **相机控制接口（Camera Control Interface，简称 CCI）**。为屏蔽底层物理总线差异并实现传感器驱动的跨平台复用，系统将其抽象为\ **相机控制总线抽象层**\，由 ``esp_sccb_intf`` 组件具体实现。其核心设计目标如下：

* **硬件总线解耦**：将传感器的寄存器配置逻辑与底层的物理通信外设（I2C 或 I3C 控制器）彻底分离。
* **驱动代码零修改迁移**：当硬件平台从传统的 I2C 总线升级至高速 I3C 总线时，上层传感器驱动无需修改任何业务代码。
* **多实例并发管理**：支持主控通过不同的总线接口同时挂载并独立控制多颗摄像头模组（例如双摄应用）。

.. note::

   **关于** ``esp_sccb_*()`` **API 命名的历史沿革**

   在该抽象层中，对应用层提供的编程接口统一采用 ``esp_sccb_*()`` 作为前缀。这一命名源于嵌入式视觉领域的发展历史：早期摄像头模组（尤其是 OmniVision 豪威系列传感器）普遍采用专有的 **SCCB（Serial Camera Control Bus）** 协议进行配置，乐鑫早期的 ESP32-CAM 生态也由此确立了以 ``SCCB`` 命名的传统。随着现代传感器全面向标准 I2C 乃至新一代 I3C 演进，该接口在功能定位上已完全等同于标准的 **CCI（相机控制接口）**。为了保持软件生态的向后兼容并延续清晰的业务语义，组件在接口层保留了 ``esp_sccb_*()`` 的命名规范。

系统分层架构
------------

相机控制接口采用经典的\ **“抽象接口 + 多态后端”**\分层架构。自上而下分为传感器驱动层、控制抽象层与物理总线驱动层：

.. code-block:: text

   +-------------------------------------------------------+
   |      Upper-Layer Camera Sensor Drivers (OV/SC/IMX)    |
   +-------------------------------------------------------+
                              │  Unified Calls: esp_sccb_* API
                              ▼
   +-------------------------------------------------------+
   |  esp_sccb_intf (Camera Control HAL / Equivalent to CCI)|
   +---------------------------+---------------------------+
                               │  Polymorphic Implementations
               ┌───────────────┴───────────────┐
               ▼                               ▼
   +-----------------------+       +-----------------------+
   |       sccb_i2c        |       |       sccb_i3c        |
   | (Wraps esp-driver-i2c)|       | (Wraps esp-driver-i3c)|
   +-----------------------+       +-----------------------+
               │                               │
               ▼                               ▼
      [ Legacy I2C Bus ]              [ High-Speed I3C Bus ]

各层级职责说明
^^^^^^^^^^^^^^

1. **上层传感器驱动（Sensor Drivers）**

   * 专注于特定型号传感器（如 OV5647、SC2336、IMX219 等）的业务逻辑，维护寄存器初始化序列与相机成像参数的配置。
   * 仅依赖抽象句柄（``esp_sccb_io_handle_t``）并调用 ``esp_sccb_transmit_reg_a8v8()``、``esp_sccb_transmit_reg_a16v8()`` 等标准接口，不感知底层总线类型。

2. **相机控制抽象层（** ``esp_sccb_intf`` **/ 逻辑等效 CCI）**

   * 定义统一的操作函数表（Operation Table），标准化了摄像头场景最核心的 **8 位 / 16 位寄存器地址寻址**\与\ **字节流读写时序**。
   * 充当 CCI 规范的软件载体，向下分发具体的传输指令。

3. **底层总线适配与硬件驱动（** ``sccb_i2c`` **&** ``sccb_i3c`` **）**

   * **基于 I2C 的实现（** ``sccb_i2c`` **）**：封装底层 ``esp-driver-i2c`` 驱动，利用标准 I2C 硬件控制器完成信号收发。适用于绝大多数通用传感器及 100 kHz / 400 kHz 速率场景。
   * **基于 I3C 的实现（** ``sccb_i3c`` **）**：封装底层 ``esp-driver-i3c`` 驱动，将设备作为 Legacy I2C 设备挂载至 I3C Master 总线，复用同一套上层接口。适用于芯片采用 I3C 控制器作为相机控制总线的硬件平台。

应用开发工作流
--------------

在实际应用开发中，开发者只需按照\ **“初始化物理总线 → 创建控制句柄 → 绑定传感器驱动”**\的三步走流程即可完成集成：

1. **初始化底层物理总线**：根据硬件原理图配置，调用底层驱动创建 I2C Master 总线（``i2c_new_master_bus()``）或 I3C Master 总线（``i3c_new_master_bus()``）实例。
2. **实例化相机控制接口**：调用对应的工厂函数（``sccb_new_i2c_io()`` 或 ``sccb_new_i3c_io()``），传入总线句柄、传感器设备地址（Device Address）与通信速率等配置，生成统一的 ``esp_sccb_io_handle_t`` 句柄。
3. **绑定到传感器驱动**：将该句柄填入 ``esp_cam_sensor_config_t``，再传给对应传感器的探测函数，例如 ``sc2336_detect()``。探测成功后，该传感器的寄存器读写都通过这条控制总线完成。

功能概览
--------

``esp_sccb_intf`` 组件提供下述功能：

- :ref:`创建与销毁 IO 句柄 <sccb-io-lifecycle>` — 介绍如何基于 I2C 或 I3C Master 总线创建 SCCB IO 句柄，并在使用完毕后释放资源。
- :ref:`寄存器读写操作 <sccb-reg-ops>` — 介绍不同地址位宽与数据位宽的寄存器读写 API。
- :ref:`与相机传感器驱动集成 <sccb-sensor-integration>` — 展示如何将 SCCB IO 句柄传递给相机传感器驱动以完成设备探测与资源回收。
- :ref:`Kconfig 选项 <sccb-kconfig-options>` — 列出 ``esp_sccb_intf`` 支持的配置选项。

.. _sccb-io-lifecycle:

创建与销毁 IO 句柄
^^^^^^^^^^^^^^^^^^

使用 ``esp_sccb_intf`` 前，需先由应用层初始化底层物理总线，再通过对应后端的工厂函数创建 ``esp_sccb_io_handle_t`` 句柄。

SCL、SDA 引脚和总线频率由应用按原理图提供。下面的片段用 ``scl_gpio``、``sda_gpio`` 和 ``scl_speed_hz`` 表示这三项，可直接写成常量，或在工程自己的 ``Kconfig.projbuild`` 中定义后通过 ``CONFIG_*`` 传入。``esp_sccb_intf`` 和传感器组件不提供这些符号。

基于 I2C 总线创建
~~~~~~~~~~~~~~~~~

1. 包含头文件 ``esp_sccb_intf.h`` 和 ``esp_sccb_i2c.h``。
2. 通过 ``i2c_new_master_bus()`` 创建 I2C Master 总线。
3. 配置 ``sccb_i2c_config_t`` 并调用 ``sccb_new_i2c_io()`` 创建 SCCB IO 句柄。
4. 使用完毕后，先调用 ``esp_sccb_del_i2c_io()`` 删除 IO 句柄，再调用 ``i2c_del_master_bus()`` 释放物理总线。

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

基于 I3C 总线创建
~~~~~~~~~~~~~~~~~

1. 组件在 ``CONFIG_SOC_I3C_MASTER_SUPPORTED`` 且 ESP-IDF 不低于 6.1.0 时定义 ``ESP_SCCB_I3C_SUPPORTED``。应用通过该宏判断 I3C 后端是否可用。
2. 包含头文件 ``esp_sccb_intf.h`` 和 ``esp_sccb_i3c.h``。
3. 通过 ``i3c_new_master_bus()`` 创建同步 I3C Master 总线。
4. 配置 ``sccb_i3c_config_t`` 并调用 ``sccb_new_i3c_io()`` 创建 SCCB IO 句柄。
5. 使用完毕后，调用 ``esp_sccb_del_i3c_io()`` 删除 IO 句柄，再释放 I3C 总线。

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

   使用 I3C 后端（``sccb_i3c``）时需注意以下限制与线程安全约定：

   - **仅支持同步 I3C Master 总线**：创建 I3C 总线时不可启用 ``flags.enable_async_trans``，否则 ``sccb_new_i3c_io()`` 将返回 ``ESP_ERR_NOT_SUPPORTED``。
   - **Legacy I2C 设备挂载限制**：设备以 Legacy I2C 设备形式挂载至 I3C 总线，仅支持 7 位设备地址，且从设备不得使用时钟延展（Clock Stretching）。
   - **并发读写与销毁的线程安全**：I3C 后端内部锁仅串行化\ **单次底层总线传输**\ 。``esp_sccb_transmit_receive_reg_a8v8()`` 分两阶段执行（先单独写寄存器地址，再单独读数据，两次传输各自加锁与释放），多线程同时访问同一设备时可能出现地址与数据交错，调用方需在同一设备的所有相关读写外使用共同的外部锁进行保护。此外，``esp_sccb_del_i3c_io()`` **不可**\ 与该句柄上的任何读写操作并发执行；调用删除接口前，必须确保所有其他线程已完成对该句柄的访问，且删除后不得再使用该句柄。

.. _sccb-reg-ops:

寄存器读写操作
^^^^^^^^^^^^^^

获取 ``esp_sccb_io_handle_t`` 句柄后，可直接调用 ``esp_sccb_intf.h`` 中定义的统一接口读写设备寄存器。接口命名中的 ``a`` 表示寄存器地址位宽（Address），``v`` 表示寄存器数据位宽（Value）：

.. list-table:: 常用寄存器读写接口
   :header-rows: 1
   :widths: 35 35 30

   * - 写接口
     - 读接口
     - 说明
   * - ``esp_sccb_transmit_reg_a8v8()``
     - ``esp_sccb_transmit_receive_reg_a8v8()``
     - 8 位寄存器地址，8 位数据
   * - ``esp_sccb_transmit_reg_a16v8()``
     - ``esp_sccb_transmit_receive_reg_a16v8()``
     - 16 位寄存器地址，8 位数据
   * - ``esp_sccb_transmit_reg_a8v16()``
     - ``esp_sccb_transmit_receive_reg_a8v16()``
     - 8 位寄存器地址，16 位数据
   * - ``esp_sccb_transmit_reg_a16v16()``
     - ``esp_sccb_transmit_receive_reg_a16v16()``
     - 16 位寄存器地址，16 位数据
   * - ``esp_sccb_transmit_reg_a16v32()``
     - ``esp_sccb_transmit_receive_reg_a16v32()``
     - 16 位寄存器地址，32 位数据
   * - ``esp_sccb_transmit_reg_a16()``
     - ``esp_sccb_transmit_receive_reg_a16()``
     - 16 位寄存器地址，自定义长度字节流
   * - ``esp_sccb_transmit_v16()``
     - ``esp_sccb_receive_v16()``
     - 无寄存器地址，直接读写 16 位数据

以下示例展示了读取与写入 16 位地址、8 位数据寄存器的常见用法：

.. code-block:: c

    uint8_t chip_id_h = 0;
    ESP_ERROR_CHECK(esp_sccb_transmit_receive_reg_a16v8(sccb_io, 0x300A, &chip_id_h));

    // Write a configuration value to the register
    ESP_ERROR_CHECK(esp_sccb_transmit_reg_a16v8(sccb_io, 0x0100, 0x01));

.. _sccb-sensor-integration:

与相机传感器驱动集成
^^^^^^^^^^^^^^^^^^^^

在典型应用中，将 ``esp_sccb_io_handle_t`` 填入传感器配置并交给 ``esp_cam_sensor`` 的探测函数，例如 ``ov5647_detect()``。释放资源时应遵循\ **“先删传感器设备 → 再删 SCCB IO 句柄 → 最后删物理总线”**\的逆序原则。

下面以 OV5647 为例。该传感器走 MIPI CSI，仅在 ``SOC_MIPI_CSI_SUPPORTED`` 的芯片上可选。``CONFIG_CAMERA_OV5647`` 默认关闭，需在 menuconfig 中打开后，工程才会加入 ``ov5647.h`` 和驱动实现。其他型号同样要先启用对应的 ``CONFIG_CAMERA_<SENSOR>``。引脚和频率仍由应用提供。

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

Kconfig 选项
^^^^^^^^^^^^

- ``CONFIG_ESP_SCCB_TRANS_TIMEOUT_DEFAULT``：SCCB 总线单次传输的默认等待超时时间（单位：毫秒），取值范围为 ``-1`` 至 ``2000``，默认值为 ``500``。将其设置为 ``-1`` 可禁用超时并永久等待。

API 参考
--------

.. include-build-file:: inc/esp_sccb_intf.inc
