# The following lines of boilerplate have to be in your project's CMakeLists
# in this exact order for cmake to work correctly
cmake_minimum_required(VERSION 3.16)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

project(sls_test)

# SLS DUT Kconfig and FreeRTOS software timers need IDF >= 5.5.5 (see main/idf_component.yml).
if(NOT "${IDF_VERSION_MAJOR}.${IDF_VERSION_MINOR}.${IDF_VERSION_PATCH}" VERSION_GREATER_EQUAL "5.5.5")
    message(FATAL_ERROR "sls_test requires ESP-IDF >= 5.5.5 "
                        "(current ${IDF_VERSION_MAJOR}.${IDF_VERSION_MINOR}.${IDF_VERSION_PATCH})")
endif()
