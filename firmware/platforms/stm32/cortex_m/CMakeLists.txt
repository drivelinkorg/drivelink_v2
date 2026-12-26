cmake_minimum_required(VERSION 3.20)
include(${CMAKE_CURRENT_LIST_DIR}/../../../../cmake/DriveLinkWarnings.cmake)

# The core-neutral Cortex-M parts the STM32 targets share (aux_controller/D-30): the jump to
# a vector table and the fault trampolines. Cortex-M4 (F411) and M7 (H723)
# alike; cortex_m7/ adds the M7's caches, MPU and SRAM retention.
if(NOT TARGET drivelink_stm32_cm)
    add_library(drivelink_stm32_cm STATIC
        src/fault_trampolines.cpp
        src/vector_jump.cpp
    )
    target_include_directories(drivelink_stm32_cm PUBLIC ${CMAKE_CURRENT_LIST_DIR}/include)
    target_link_libraries(drivelink_stm32_cm PUBLIC drivelink_stm32_cmsis)
    target_compile_features(drivelink_stm32_cm PUBLIC cxx_std_20)
    set_target_properties(drivelink_stm32_cm PROPERTIES CXX_EXTENSIONS OFF)
    drivelink_warnings(drivelink_stm32_cm)
endif()
