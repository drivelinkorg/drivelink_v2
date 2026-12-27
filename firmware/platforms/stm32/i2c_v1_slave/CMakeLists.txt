# STM32 I2C target on the v1 I2C IP (F1/F2/F4/L1), README.md. It needs
# CMSIS (NVIC), the GPIO helper, the shared slave_buffers/ library and the
# MCU line's unit table, which the target names in
# DRIVELINK_STM32_I2C_SLAVE_UNITS (the F411: src/units_f411.cpp).
include(${CMAKE_CURRENT_LIST_DIR}/../../../../cmake/DriveLinkWarnings.cmake)

if(NOT TARGET drivelink_stm32_slave_buffers)
    add_subdirectory(${CMAKE_CURRENT_LIST_DIR}/../slave_buffers ${CMAKE_CURRENT_BINARY_DIR}/../stm32_slave_buffers)
endif()

if(DRIVELINK_STM32_I2C_SLAVE_UNITS)
    add_library(drivelink_stm32_i2c_slave STATIC src/slave.cpp "${DRIVELINK_STM32_I2C_SLAVE_UNITS}")
    target_include_directories(drivelink_stm32_i2c_slave PUBLIC include PRIVATE priv_include regs)
    set_target_properties(drivelink_stm32_i2c_slave PROPERTIES CXX_EXTENSIONS OFF)
    drivelink_warnings(drivelink_stm32_i2c_slave)
    target_link_libraries(drivelink_stm32_i2c_slave PUBLIC drivelink_stm32_slave_buffers drivelink_stm32_gpio
        PRIVATE drivelink_stm32_cmsis)
endif()
