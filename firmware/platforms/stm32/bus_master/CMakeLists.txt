# bus_master on STM32 (M11, multi_controller/D-163 and multi_controller/D-164): I2cMaster on the I2C v2 driver,
# SpiMaster on the H7 SPI DMA driver and Boot0 on a GPIO. The target links it
# after the module sources that call it, with drivelink_os_base,
# drivelink_rtos_util, the bus drivers and the module adapters (the pin table
# set by setMcu) already defined.
include(${CMAKE_CURRENT_LIST_DIR}/../../../../cmake/DriveLinkWarnings.cmake)

set(_stm32_bus_components "${CMAKE_CURRENT_LIST_DIR}/../../../components")
if(NOT TARGET drivelink_bus_master)
    add_subdirectory("${_stm32_bus_components}/bus_master" "${CMAKE_CURRENT_BINARY_DIR}/bus_master_api")
endif()
add_library(drivelink_stm32_bus_master STATIC
    src/gpio.cpp
    src/i2c.cpp
    src/spi.cpp
    "${_stm32_bus_components}/bus_master/backend/freertos/src/sleep_freertos.cpp"
)
target_include_directories(drivelink_stm32_bus_master PRIVATE src)
target_compile_features(drivelink_stm32_bus_master PUBLIC cxx_std_20)
set_target_properties(drivelink_stm32_bus_master PROPERTIES CXX_EXTENSIONS OFF)
drivelink_warnings(drivelink_stm32_bus_master)
target_link_libraries(drivelink_stm32_bus_master
    PUBLIC drivelink_bus_master
    PRIVATE
        drivelink_os_base
        drivelink_rtos_util
        drivelink_stm32_i2c
        drivelink_stm32_spi
        drivelink_stm32_gpio
        drivelink_stm32_cm7
        drivelink_stm32_module_adapters
        drivelink::hwcaps
        drivelink::protocol
)
