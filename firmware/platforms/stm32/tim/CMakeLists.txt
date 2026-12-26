# STM32 TIM driver (multi_controller/D-6). The pure math builds everywhere; the driver needs
# CMSIS and the MCU line's unit table, which the target names in
# DRIVELINK_STM32_TIM_UNITS (for the H723: src/tim_units_h72x.cpp).
include(${CMAKE_CURRENT_LIST_DIR}/../../../../cmake/DriveLinkWarnings.cmake)

add_library(drivelink_stm32_tim_math STATIC src/tim_math.cpp)
target_include_directories(drivelink_stm32_tim_math PUBLIC include)
target_compile_features(drivelink_stm32_tim_math PUBLIC cxx_std_20)
set_target_properties(drivelink_stm32_tim_math PROPERTIES CXX_EXTENSIONS OFF)
drivelink_warnings(drivelink_stm32_tim_math)

if(DRIVELINK_STM32_TIM_UNITS)
    add_library(drivelink_stm32_tim STATIC src/timer.cpp "${DRIVELINK_STM32_TIM_UNITS}")
    target_include_directories(drivelink_stm32_tim PUBLIC include PRIVATE priv_include)
    set_target_properties(drivelink_stm32_tim PROPERTIES CXX_EXTENSIONS OFF)
    drivelink_warnings(drivelink_stm32_tim)
    target_link_libraries(drivelink_stm32_tim PUBLIC drivelink_stm32_tim_math
        PRIVATE drivelink_stm32_gpio drivelink_stm32_cmsis)
endif()
