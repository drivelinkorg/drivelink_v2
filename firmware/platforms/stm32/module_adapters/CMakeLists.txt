# STM32 backends of the mod_motor, mod_servo and mod_aux_link hardware seams. The target
# links them after the module sources that call them, with drivelink_core_os
# (core_os/types.hpp) and the STM32 TIM and GPIO libraries already defined.
include(${CMAKE_CURRENT_LIST_DIR}/../../../../cmake/DriveLinkWarnings.cmake)

set(_stm32_adapters_components "${CMAKE_CURRENT_LIST_DIR}/../../../components")
add_library(drivelink_stm32_module_adapters STATIC
    src/pins.cpp
    src/motor_hw_stm32.cpp
    src/servo_hw_stm32.cpp
    src/reset_line_stm32.cpp
    src/pin_drive_stm32.cpp
)
target_include_directories(drivelink_stm32_module_adapters
    PUBLIC include
    PRIVATE
        "${_stm32_adapters_components}/mod_motor/include"
        "${_stm32_adapters_components}/mod_servo/include"
        "${_stm32_adapters_components}/mod_aux_link/include"
        "${_stm32_adapters_components}/pin_drive/include"
)
target_compile_features(drivelink_stm32_module_adapters PUBLIC cxx_std_20)
set_target_properties(drivelink_stm32_module_adapters PROPERTIES CXX_EXTENSIONS OFF)
drivelink_warnings(drivelink_stm32_module_adapters)
target_link_libraries(drivelink_stm32_module_adapters
    PUBLIC drivelink::hwcaps
    PRIVATE drivelink_core_os drivelink_stm32_tim drivelink_stm32_gpio)
