cmake_minimum_required(VERSION 3.20)
include(${CMAKE_CURRENT_LIST_DIR}/../../../../cmake/DriveLinkWarnings.cmake)

# The core-neutral parts (vector jump, fault trampolines) are cortex_m/'s.
add_subdirectory(${CMAKE_CURRENT_LIST_DIR}/../cortex_m ${CMAKE_CURRENT_BINARY_DIR}/../stm32_cm)

add_library(drivelink_stm32_cm7 STATIC
    src/fault_handlers.cpp
    src/mpu_cache.cpp
    src/rom_jump.cpp
    src/sram_retention.cpp
)

target_include_directories(drivelink_stm32_cm7 PUBLIC
    ${CMAKE_CURRENT_LIST_DIR}/include
)

target_link_libraries(drivelink_stm32_cm7 PUBLIC
    drivelink_stm32_cm
    drivelink_stm32_boot
    drivelink_stm32_cmsis
)

target_compile_features(drivelink_stm32_cm7 PUBLIC cxx_std_20)
set_target_properties(drivelink_stm32_cm7 PROPERTIES
    CXX_EXTENSIONS OFF
)
drivelink_warnings(drivelink_stm32_cm7)
