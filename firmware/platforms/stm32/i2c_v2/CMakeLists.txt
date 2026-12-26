# STM32 I2C v2 interrupt-driven master (multi_controller/D-164). The timing math builds
# everywhere; the driver needs CMSIS, the GPIO library's driver helpers, the
# MCU line's unit table (the target names it in DRIVELINK_STM32_I2C_UNITS, for
# the H723 src/i2c_units_h72x.cpp) and FreeRTOS for the wait: the target names, in
# DRIVELINK_STM32_I2C_RTOS, a library that brings the kernel and the
# freertos/*.h and tick_util.hpp headers (drivelink_rtos_util).
include(${CMAKE_CURRENT_LIST_DIR}/../../../../cmake/DriveLinkWarnings.cmake)

add_library(drivelink_stm32_i2c_timing STATIC src/timing.cpp)
target_include_directories(drivelink_stm32_i2c_timing PUBLIC include)
target_compile_features(drivelink_stm32_i2c_timing PUBLIC cxx_std_20)
set_target_properties(drivelink_stm32_i2c_timing PROPERTIES CXX_EXTENSIONS OFF)
drivelink_warnings(drivelink_stm32_i2c_timing)

if(DRIVELINK_STM32_I2C_UNITS)
    add_library(drivelink_stm32_i2c STATIC src/master.cpp src/notify_freertos.cpp "${DRIVELINK_STM32_I2C_UNITS}")
    target_include_directories(drivelink_stm32_i2c PUBLIC include PRIVATE priv_include)
    set_target_properties(drivelink_stm32_i2c PROPERTIES CXX_EXTENSIONS OFF)
    drivelink_warnings(drivelink_stm32_i2c)
    target_link_libraries(drivelink_stm32_i2c PUBLIC drivelink_stm32_i2c_timing
        PRIVATE drivelink_stm32_cmsis drivelink_stm32_gpio ${DRIVELINK_STM32_I2C_RTOS})
endif()
