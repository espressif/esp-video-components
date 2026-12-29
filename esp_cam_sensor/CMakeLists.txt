set(srcs "src/esp_cam_sensor.c" "src/esp_cam_sensor_xclk.c" "src/esp_cam_motor.c" "src/esp_cam_sensor_detect.c" "src/esp_cam_motor_detect.c" "src/esp_cam_ircut_detect.c" "src/esp_cam_ircut.c")

if(CONFIG_CAMERA_SENSOR_MOTOR_DETECT_METHOD_DYNAMIC_LINK)
    set(ldfragments "linker.lf")
endif()

if(CONFIG_CAM_CTRL_SPI_ENABLE)
    list(APPEND srcs "src/driver_cam/esp_cam_ctlr_spi_cam.c")

    if(CONFIG_SPIRAM)
        list(APPEND srcs "src/driver_spi/spi_slave.c")
    endif()
endif()

if(CONFIG_CAM_CTRL_DVP_ENABLE)
    list(APPEND srcs "src/driver_dvp/esp_cam_ctlr_dvp_cam.c")
endif()

set(include_dirs "include")
set(requires "esp_sccb_intf" "esp_driver_cam" "esp_driver_gpio" "esp_driver_ledc" "esp_driver_spi" "esp_driver_parlio" "esp_adc")
set(priv_requires "esp_timer")

if(CONFIG_SOC_ISP_SUPPORTED)
    list(APPEND srcs "src/esp_cam_als_detect.c" "src/esp_cam_als.c" "src/esp_cam_led_detect.c" "src/esp_cam_led.c")
endif()

# SLS is SCCB/I2C only; no ISP dependency.
list(APPEND srcs "src/esp_cam_sls_detect.c" "src/esp_cam_sls.c")

if(CONFIG_CAMERA_OV2640)
    list(APPEND srcs "sensors/ov2640/ov2640.c")
    list(APPEND include_dirs "sensors/ov2640/include")
    list(APPEND priv_include_dirs "sensors/ov2640/private_include")
endif()

if(CONFIG_CAMERA_OV5640)
    list(APPEND srcs "sensors/ov5640/ov5640.c")
    list(APPEND include_dirs "sensors/ov5640/include")
    list(APPEND priv_include_dirs "sensors/ov5640/private_include")
endif()

if(CONFIG_CAMERA_OV5645)
    list(APPEND srcs "sensors/ov5645/ov5645.c")
    list(APPEND include_dirs "sensors/ov5645/include")
    list(APPEND priv_include_dirs "sensors/ov5645/private_include")
endif()

if(CONFIG_CAMERA_OV5647)
    list(APPEND srcs "sensors/ov5647/ov5647.c")
    list(APPEND include_dirs "sensors/ov5647/include")
    list(APPEND priv_include_dirs "sensors/ov5647/private_include")
endif()

if(CONFIG_CAMERA_OV9281)
    list(APPEND srcs "sensors/ov9281/ov9281.c")
    list(APPEND include_dirs "sensors/ov9281/include")
    list(APPEND priv_include_dirs "sensors/ov9281/private_include")
endif()

if(CONFIG_CAMERA_SC2336)
    list(APPEND srcs "sensors/sc2336/sc2336.c")
    list(APPEND include_dirs "sensors/sc2336/include")
    list(APPEND priv_include_dirs "sensors/sc2336/private_include")
endif()

if(CONFIG_CAMERA_SC2337P)
    list(APPEND srcs "sensors/sc2337p/sc2337p.c")
    list(APPEND include_dirs "sensors/sc2337p/include")
    list(APPEND priv_include_dirs "sensors/sc2337p/private_include")
endif()

if(CONFIG_CAMERA_SC1346)
    list(APPEND srcs "sensors/sc1346/sc1346.c")
    list(APPEND include_dirs "sensors/sc1346/include")
    list(APPEND priv_include_dirs "sensors/sc1346/private_include")
endif()

if(CONFIG_CAMERA_STI2250)
    list(APPEND srcs "sensors/sti2250/sti2250.c")
    list(APPEND include_dirs "sensors/sti2250/include")
    list(APPEND priv_include_dirs "sensors/sti2250/private_include")
endif()

if(CONFIG_CAMERA_SC202CS)
    list(APPEND srcs "sensors/sc202cs/sc202cs.c")
    list(APPEND include_dirs "sensors/sc202cs/include")
    list(APPEND priv_include_dirs "sensors/sc202cs/private_include")
endif()

if(CONFIG_CAMERA_SC2331)
    list(APPEND srcs "sensors/sc2331/sc2331.c")
    list(APPEND include_dirs "sensors/sc2331/include")
    list(APPEND priv_include_dirs "sensors/sc2331/private_include")
endif()

if(CONFIG_CAMERA_GC0308)
    list(APPEND srcs "sensors/gc0308/gc0308.c")
    list(APPEND include_dirs "sensors/gc0308/include")
    list(APPEND priv_include_dirs "sensors/gc0308/private_include")
endif()

if(CONFIG_CAMERA_GC032A)
    list(APPEND srcs "sensors/gc032a/gc032a.c")
    list(APPEND include_dirs "sensors/gc032a/include")
    list(APPEND priv_include_dirs "sensors/gc032a/private_include")
endif()

if(CONFIG_CAMERA_GC2053)
    list(APPEND srcs "sensors/gc2053/gc2053.c")
    list(APPEND include_dirs "sensors/gc2053/include")
    list(APPEND priv_include_dirs "sensors/gc2053/private_include")
endif()

if(CONFIG_CAMERA_GC2145)
    list(APPEND srcs "sensors/gc2145/gc2145.c")
    list(APPEND include_dirs "sensors/gc2145/include")
    list(APPEND priv_include_dirs "sensors/gc2145/private_include")
endif()

if(CONFIG_CAMERA_GC2607)
    list(APPEND srcs "sensors/gc2607/gc2607.c")
    list(APPEND include_dirs "sensors/gc2607/include")
    list(APPEND priv_include_dirs "sensors/gc2607/private_include")
endif()

if(CONFIG_CAMERA_GC4053)
    list(APPEND srcs "sensors/gc4053/gc4053.c")
    list(APPEND include_dirs "sensors/gc4053/include")
    list(APPEND priv_include_dirs "sensors/gc4053/private_include")
endif()

if(CONFIG_CAMERA_JXH63P)
    list(APPEND srcs "sensors/jxh63p/jxh63p.c")
    list(APPEND include_dirs "sensors/jxh63p/include")
    list(APPEND priv_include_dirs "sensors/jxh63p/private_include")
endif()

if(CONFIG_CAMERA_LT6911)
    list(APPEND srcs "sensors/lt6911/lt6911.c")
    list(APPEND include_dirs "sensors/lt6911/include")
    list(APPEND priv_include_dirs "sensors/lt6911/private_include")
endif()

if(CONFIG_CAMERA_MT9D111)
    list(APPEND srcs "sensors/mt9d111/mt9d111.c")
    list(APPEND include_dirs "sensors/mt9d111/include")
    list(APPEND priv_include_dirs "sensors/mt9d111/private_include")
endif()

if(CONFIG_CAMERA_OV02C10)
    list(APPEND srcs "sensors/ov02c10/ov02c10.c")
    list(APPEND include_dirs "sensors/ov02c10/include")
    list(APPEND priv_include_dirs "sensors/ov02c10/private_include")
endif()

if(CONFIG_CAMERA_OS02N10)
    list(APPEND srcs "sensors/os02n10/os02n10.c")
    list(APPEND include_dirs "sensors/os02n10/include")
    list(APPEND priv_include_dirs "sensors/os02n10/private_include")
endif()

if(CONFIG_CAMERA_OS04C10)
    list(APPEND srcs "sensors/os04c10/os04c10.c")
    list(APPEND include_dirs "sensors/os04c10/include")
    list(APPEND priv_include_dirs "sensors/os04c10/private_include")
endif()

if(CONFIG_CAMERA_SC101IOT)
    list(APPEND srcs "sensors/sc101iot/sc101iot.c")
    list(APPEND include_dirs "sensors/sc101iot/include")
    list(APPEND priv_include_dirs "sensors/sc101iot/private_include")
endif()

if(CONFIG_CAMERA_SC132GS)
    list(APPEND srcs "sensors/sc132gs/sc132gs.c")
    list(APPEND include_dirs "sensors/sc132gs/include")
    list(APPEND priv_include_dirs "sensors/sc132gs/private_include")
endif()

if(CONFIG_CAMERA_SC030IOT)
    list(APPEND srcs "sensors/sc030iot/sc030iot.c")
    list(APPEND include_dirs "sensors/sc030iot/include")
    list(APPEND priv_include_dirs "sensors/sc030iot/private_include")
endif()

if(CONFIG_CAMERA_OV2710)
    list(APPEND srcs "sensors/ov2710/ov2710.c")
    list(APPEND include_dirs "sensors/ov2710/include")
    list(APPEND priv_include_dirs "sensors/ov2710/private_include")
endif()

if(CONFIG_CAMERA_OV3640)
    list(APPEND srcs "sensors/ov3640/ov3640.c")
    list(APPEND include_dirs "sensors/ov3640/include")
    list(APPEND priv_include_dirs "sensors/ov3640/private_include")
endif()

if(CONFIG_CAMERA_OV3660)
    list(APPEND srcs "sensors/ov3660/ov3660.c")
    list(APPEND include_dirs "sensors/ov3660/include")
    list(APPEND priv_include_dirs "sensors/ov3660/private_include")
endif()

if(CONFIG_CAMERA_SC035HGS)
    list(APPEND srcs "sensors/sc035hgs/sc035hgs.c")
    list(APPEND include_dirs "sensors/sc035hgs/include")
    list(APPEND priv_include_dirs "sensors/sc035hgs/private_include")
endif()

if(CONFIG_CAMERA_BF3901)
    list(APPEND srcs "sensors/bf3901/bf3901.c")
    list(APPEND include_dirs "sensors/bf3901/include")
    list(APPEND priv_include_dirs "sensors/bf3901/private_include")
endif()

if(CONFIG_CAMERA_BF3925)
    list(APPEND srcs "sensors/bf3925/bf3925.c")
    list(APPEND include_dirs "sensors/bf3925/include")
    list(APPEND priv_include_dirs "sensors/bf3925/private_include")
endif()

if(CONFIG_CAMERA_MAT130A)
    list(APPEND srcs "sensors/mat130a/mat130a.c")
    list(APPEND include_dirs "sensors/mat130a/include")
    list(APPEND priv_include_dirs "sensors/mat130a/private_include")
endif()

if(CONFIG_CAMERA_MIRA220)
    list(APPEND srcs "sensors/mira220/mira220.c")
    list(APPEND include_dirs "sensors/mira220/include")
    list(APPEND priv_include_dirs "sensors/mira220/private_include")
endif()

if(CONFIG_CAMERA_MIT245)
    list(APPEND srcs "sensors/mit245/mit245.c")
    list(APPEND include_dirs "sensors/mit245/include")
    list(APPEND priv_include_dirs "sensors/mit245/private_include")
endif()

if(CONFIG_CAMERA_BF3A03)
    list(APPEND srcs "sensors/bf3a03/bf3a03.c")
    list(APPEND include_dirs "sensors/bf3a03/include")
    list(APPEND priv_include_dirs "sensors/bf3a03/private_include")
endif()

if(CONFIG_CAMERA_BF20A6)
    list(APPEND srcs "sensors/bf20a6/bf20a6.c")
    list(APPEND include_dirs "sensors/bf20a6/include")
    list(APPEND priv_include_dirs "sensors/bf20a6/private_include")
endif()

if(CONFIG_CAMERA_BF3031)
    list(APPEND srcs "sensors/bf3031/bf3031.c")
    list(APPEND include_dirs "sensors/bf3031/include")
    list(APPEND priv_include_dirs "sensors/bf3031/private_include")
endif()

if(CONFIG_CAMERA_SP0A39)
    list(APPEND srcs "sensors/sp0a39/sp0a39.c")
    list(APPEND include_dirs "sensors/sp0a39/include")
    list(APPEND priv_include_dirs "sensors/sp0a39/private_include")
endif()

if(CONFIG_CAMERA_BF3045)
    list(APPEND srcs "sensors/bf3045/bf3045.c")
    list(APPEND include_dirs "sensors/bf3045/include")
    list(APPEND priv_include_dirs "sensors/bf3045/private_include")
endif()

if(CONFIG_CAMERA_SC121AT)
    list(APPEND srcs "sensors/sc121at/sc121at.c")
    list(APPEND include_dirs "sensors/sc121at/include")
    list(APPEND priv_include_dirs "sensors/sc121at/private_include")
endif()

if(CONFIG_CAM_MOTOR_DW9714)
    list(APPEND srcs "motors/dw9714/dw9714.c")
    list(APPEND include_dirs "motors/dw9714/include")
    list(APPEND priv_include_dirs "motors/dw9714/private_include")
endif()

if(CONFIG_CAM_MOTOR_FP5510)
    list(APPEND srcs "motors/fp5510/fp5510.c")
    list(APPEND include_dirs "motors/fp5510/include")
    list(APPEND priv_include_dirs "motors/fp5510/private_include")
endif()

if(CONFIG_CAM_IRCUT_AP1511B)
    list(APPEND srcs "ircuts/ap1511b/ap1511b.c")
    list(APPEND include_dirs "ircuts/ap1511b/include")
endif()

if(CONFIG_CAM_ALS_PT1411)
    list(APPEND srcs "als/pt1411/pt1411.c")
    list(APPEND include_dirs "als/pt1411/include")
endif()

if(CONFIG_CAM_SLS_TCS3448 OR CONFIG_CAM_SLS_AS7341 OR CONFIG_CAMERA_SLS_DEVICE_USED)
    # SLS uses FreeRTOS software timers + xTimerPendFunctionCall; require IDF >= 5.5.5
    # (FREERTOS_USE_TIMERS is select'd from Kconfig on that baseline and newer).
    if(NOT "${IDF_VERSION_MAJOR}.${IDF_VERSION_MINOR}.${IDF_VERSION_PATCH}" VERSION_GREATER_EQUAL "5.5.5")
        message(FATAL_ERROR "Camera SLS (TCS3448/AS7341) requires ESP-IDF >= 5.5.5 "
                            "(current ${IDF_VERSION_MAJOR}.${IDF_VERSION_MINOR}.${IDF_VERSION_PATCH})")
    endif()
endif()

if(CONFIG_CAM_SLS_TCS3448)
    list(APPEND srcs "sls/tcs3448/tcs3448.c")
    list(APPEND include_dirs "sls/tcs3448/include")
    list(APPEND priv_include_dirs "sls/tcs3448/private_include")
endif()

if(CONFIG_CAM_SLS_AS7341)
    list(APPEND srcs "sls/as7341/as7341.c")
    list(APPEND include_dirs "sls/as7341/include")
    list(APPEND priv_include_dirs "sls/as7341/private_include")
endif()

if(CONFIG_CAM_LED_IR2835)
    list(APPEND srcs "leds/ir2835/ir2835.c")
    list(APPEND include_dirs "leds/ir2835/include")
endif()

if(CONFIG_CAM_LED_TCJ60)
    list(APPEND srcs "leds/tcj60/tcj60.c")
    list(APPEND include_dirs "leds/tcj60/include")
endif()

if(CONFIG_CAMERA_PIVARIETY)
    list(APPEND srcs "sensors/arducam/pivariety/pivariety.c")
    list(APPEND include_dirs "sensors/arducam/pivariety/include")
    list(APPEND priv_include_dirs "sensors/arducam/pivariety/private_include")
endif()

if(CONFIG_CAMERA_ARDUCAM_IMX500)
    list(APPEND srcs "sensors/arducam/imx500/arducam_imx500.c")
    list(APPEND include_dirs "sensors/arducam/imx500/include")
    list(APPEND priv_include_dirs "sensors/arducam/imx500/private_include")
endif()

if(CONFIG_CAMERA_TC358743)
    list(APPEND srcs "sensors/tc358743/tc358743.c")
    list(APPEND include_dirs "sensors/tc358743/include")
    list(APPEND priv_include_dirs "sensors/tc358743/private_include")
endif()

idf_component_register(SRCS ${srcs}
                       INCLUDE_DIRS ${include_dirs}
                       PRIV_INCLUDE_DIRS ${priv_include_dirs}
                       REQUIRES ${requires}
                       PRIV_REQUIRES ${priv_requires}
                       LDFRAGMENTS ${ldfragments})

if(CONFIG_CAMERA_SENSOR_MOTOR_DETECT_METHOD_DYNAMIC_LINK)
    if(CONFIG_CAMERA_OV2640_AUTO_DETECT_DVP_INTERFACE_SENSOR)
        target_link_libraries(${COMPONENT_LIB} INTERFACE "-u ov2640_detect")
    endif()

    if(CONFIG_CAMERA_OV5640_AUTO_DETECT_MIPI_INTERFACE_SENSOR OR CONFIG_CAMERA_OV5640_AUTO_DETECT_DVP_INTERFACE_SENSOR)
        target_link_libraries(${COMPONENT_LIB} INTERFACE "-u ov5640_detect")
    endif()

    if(CONFIG_CAMERA_OV5645_AUTO_DETECT_MIPI_INTERFACE_SENSOR)
        target_link_libraries(${COMPONENT_LIB} INTERFACE "-u ov5645_detect")
    endif()

    if(CONFIG_CAMERA_OV5647_AUTO_DETECT_MIPI_INTERFACE_SENSOR)
        target_link_libraries(${COMPONENT_LIB} INTERFACE "-u ov5647_detect")
    endif()

    if(CONFIG_CAMERA_OV9281_AUTO_DETECT_MIPI_INTERFACE_SENSOR)
        target_link_libraries(${COMPONENT_LIB} INTERFACE "-u ov9281_detect")
    endif()

    if(CONFIG_CAMERA_SC2331_AUTO_DETECT_MIPI_INTERFACE_SENSOR)
        target_link_libraries(${COMPONENT_LIB} INTERFACE "-u sc2331_detect")
    endif()

    if(CONFIG_CAMERA_SC2336_AUTO_DETECT_MIPI_INTERFACE_SENSOR OR CONFIG_CAMERA_SC2336_AUTO_DETECT_DVP_INTERFACE_SENSOR)
        target_link_libraries(${COMPONENT_LIB} INTERFACE "-u sc2336_detect")
    endif()

    if(CONFIG_CAMERA_SC2337P_AUTO_DETECT_MIPI_INTERFACE_SENSOR)
        target_link_libraries(${COMPONENT_LIB} INTERFACE "-u sc2337p_detect")
    endif()

    if(CONFIG_CAMERA_STI2250_AUTO_DETECT)
        target_link_libraries(${COMPONENT_LIB} INTERFACE "-u sti2250_detect")
    endif()

    if(CONFIG_CAMERA_SC202CS_AUTO_DETECT_MIPI_INTERFACE_SENSOR)
        target_link_libraries(${COMPONENT_LIB} INTERFACE "-u sc202cs_detect")
    endif()

    if(CONFIG_CAMERA_GC0308_AUTO_DETECT_DVP_INTERFACE_SENSOR)
        target_link_libraries(${COMPONENT_LIB} INTERFACE "-u gc0308_detect")
    endif()

    if(CONFIG_CAMERA_GC032A_AUTO_DETECT_DVP_INTERFACE_SENSOR)
        target_link_libraries(${COMPONENT_LIB} INTERFACE "-u gc032a_detect")
    endif()

    if(CONFIG_CAMERA_GC2053_AUTO_DETECT_MIPI_INTERFACE_SENSOR)
        target_link_libraries(${COMPONENT_LIB} INTERFACE "-u gc2053_detect")
    endif()

    if(CONFIG_CAMERA_GC2145_AUTO_DETECT_MIPI_INTERFACE_SENSOR OR CONFIG_CAMERA_GC2145_AUTO_DETECT_DVP_INTERFACE_SENSOR)
        target_link_libraries(${COMPONENT_LIB} INTERFACE "-u gc2145_detect")
    endif()

    if(CONFIG_CAMERA_GC2607_AUTO_DETECT_MIPI_INTERFACE_SENSOR)
        target_link_libraries(${COMPONENT_LIB} INTERFACE "-u gc2607_detect")
    endif()

    if(CONFIG_CAMERA_GC4053_AUTO_DETECT_MIPI_INTERFACE_SENSOR)
        target_link_libraries(${COMPONENT_LIB} INTERFACE "-u gc4053_detect")
    endif()

    if(CONFIG_CAMERA_JXH63P_AUTO_DETECT_MIPI_INTERFACE_SENSOR)
        target_link_libraries(${COMPONENT_LIB} INTERFACE "-u jxh63p_detect")
    endif()
    
    if(CONFIG_CAMERA_LT6911_AUTO_DETECT_MIPI_INTERFACE_SENSOR)
        target_link_libraries(${COMPONENT_LIB} INTERFACE "-u lt6911_detect")
    endif()

    if(CONFIG_CAMERA_MT9D111_AUTO_DETECT_DVP_INTERFACE_SENSOR)
        target_link_libraries(${COMPONENT_LIB} INTERFACE "-u mt9d111_detect")
    endif()

    if(CONFIG_CAMERA_OS02N10_AUTO_DETECT_MIPI_INTERFACE_SENSOR)
        target_link_libraries(${COMPONENT_LIB} INTERFACE "-u os02n10_detect")
    endif()

    if(CONFIG_CAMERA_OS04C10_AUTO_DETECT_MIPI_INTERFACE_SENSOR)
        target_link_libraries(${COMPONENT_LIB} INTERFACE "-u os04c10_detect")
    endif()

    if(CONFIG_CAMERA_OV02C10_AUTO_DETECT_MIPI_INTERFACE_SENSOR)
        target_link_libraries(${COMPONENT_LIB} INTERFACE "-u ov02c10_detect")
    endif()

    if(CONFIG_CAMERA_SC101IOT_AUTO_DETECT_DVP_INTERFACE_SENSOR)
        target_link_libraries(${COMPONENT_LIB} INTERFACE "-u sc101iot_detect")
    endif()

    if(CONFIG_CAMERA_SC030IOT_AUTO_DETECT_DVP_INTERFACE_SENSOR OR CONFIG_CAMERA_SC030IOT_AUTO_DETECT_MIPI_INTERFACE_SENSOR)
        target_link_libraries(${COMPONENT_LIB} INTERFACE "-u sc030iot_detect")
    endif()

    if(CONFIG_CAMERA_SC132GS_AUTO_DETECT_MIPI_INTERFACE_SENSOR)
        target_link_libraries(${COMPONENT_LIB} INTERFACE "-u sc132gs_detect")
    endif()

    if(CONFIG_CAMERA_OV2710_AUTO_DETECT_MIPI_INTERFACE_SENSOR)
        target_link_libraries(${COMPONENT_LIB} INTERFACE "-u ov2710_detect")
    endif()

    if(CONFIG_CAMERA_OV3640_AUTO_DETECT_DVP_INTERFACE_SENSOR)
        target_link_libraries(${COMPONENT_LIB} INTERFACE "-u ov3640_detect")
    endif()

    if(CONFIG_CAMERA_OV3660_AUTO_DETECT_DVP_INTERFACE_SENSOR)
        target_link_libraries(${COMPONENT_LIB} INTERFACE "-u ov3660_detect")
    endif()

    if(CONFIG_CAMERA_SC035HGS_AUTO_DETECT_MIPI_INTERFACE_SENSOR)
        target_link_libraries(${COMPONENT_LIB} INTERFACE "-u sc035hgs_detect")
    endif()

    if(CONFIG_CAMERA_BF3901_AUTO_DETECT_SPI_INTERFACE_SENSOR)
        target_link_libraries(${COMPONENT_LIB} INTERFACE "-u bf3901_detect")
    endif()

    if(CONFIG_CAMERA_BF3925_AUTO_DETECT_DVP_INTERFACE_SENSOR)
        target_link_libraries(${COMPONENT_LIB} INTERFACE "-u bf3925_detect")
    endif()

    if(CONFIG_CAMERA_BF3A03_AUTO_DETECT_DVP_INTERFACE_SENSOR)
        target_link_libraries(${COMPONENT_LIB} INTERFACE "-u bf3a03_detect")
    endif()

    if(CONFIG_CAMERA_MAT130A_AUTO_DETECT_DVP_INTERFACE_SENSOR)
        target_link_libraries(${COMPONENT_LIB} INTERFACE "-u mat130a_detect")
    endif()

    if(CONFIG_CAMERA_MIRA220_AUTO_DETECT_MIPI_INTERFACE_SENSOR)
        target_link_libraries(${COMPONENT_LIB} INTERFACE "-u mira220_detect")
    endif()

    if(CONFIG_CAMERA_MIT245_AUTO_DETECT_MIPI_INTERFACE_SENSOR)
        target_link_libraries(${COMPONENT_LIB} INTERFACE "-u mit245_detect")
    endif()

    if(CONFIG_CAMERA_SC121AT_AUTO_DETECT_MIPI_INTERFACE_SENSOR OR CONFIG_CAMERA_SC121AT_AUTO_DETECT_DVP_INTERFACE_SENSOR)
        target_link_libraries(${COMPONENT_LIB} INTERFACE "-u sc121at_detect")
    endif()

    if(CONFIG_CAMERA_BF20A6_AUTO_DETECT_DVP_INTERFACE_SENSOR)
        target_link_libraries(${COMPONENT_LIB} INTERFACE "-u bf20a6_detect")
    endif()

    if(CONFIG_CAMERA_BF3031_AUTO_DETECT_DVP_INTERFACE_SENSOR)
        target_link_libraries(${COMPONENT_LIB} INTERFACE "-u bf3031_detect")
    endif()

    if(CONFIG_CAMERA_SP0A39_AUTO_DETECT_DVP_INTERFACE_SENSOR OR CONFIG_CAMERA_SP0A39_AUTO_DETECT_SPI_INTERFACE_SENSOR)
        target_link_libraries(${COMPONENT_LIB} INTERFACE "-u sp0a39_detect")
    endif()

    if(CONFIG_CAMERA_BF3045_AUTO_DETECT_DVP_INTERFACE_SENSOR)
        target_link_libraries(${COMPONENT_LIB} INTERFACE "-u bf3045_detect")
    endif()

    if(CONFIG_CAMERA_SC1346_AUTO_DETECT_MIPI_INTERFACE_SENSOR)
        target_link_libraries(${COMPONENT_LIB} INTERFACE "-u sc1346_detect")
    endif()

    if(CONFIG_CAM_MOTOR_DW9714_AUTO_DETECT)
        target_link_libraries(${COMPONENT_LIB} INTERFACE "-u dw9714_detect")
    endif()

    if(CONFIG_CAM_MOTOR_FP5510_AUTO_DETECT)
        target_link_libraries(${COMPONENT_LIB} INTERFACE "-u fp5510_detect")
    endif()

    if(CONFIG_CAMERA_PIVARIETY_AUTO_DETECT_MIPI_INTERFACE_SENSOR OR CONFIG_CAMERA_PIVARIETY_AUTO_DETECT_DVP_INTERFACE_SENSOR)
        target_link_libraries(${COMPONENT_LIB} INTERFACE "-u pivariety_detect")
    endif()

    if(CONFIG_CAMERA_ARDUCAM_IMX500_AUTO_DETECT_MIPI_INTERFACE_SENSOR)
        target_link_libraries(${COMPONENT_LIB} INTERFACE "-u arducam_imx500_detect")
    endif()

    if(CONFIG_CAMERA_TC358743_AUTO_DETECT_MIPI_INTERFACE_SENSOR)
        target_link_libraries(${COMPONENT_LIB} INTERFACE "-u tc358743_detect")
    endif()
endif()

include(package_manager)
cu_pkg_define_version(${CMAKE_CURRENT_LIST_DIR})
