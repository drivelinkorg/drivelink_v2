# Arm only: the geometry headers are header-only and also tested natively.
# The family picks the driver: the H7's InternalFlash (the H723 loader) or
# the F4's F4Flash (the aux F411 bootloader, aux_controller/D-30).
include(${CMAKE_CURRENT_LIST_DIR}/../../../../cmake/DriveLinkWarnings.cmake)

if(DRIVELINK_STM32_FAMILY STREQUAL "f4")
    add_library(drivelink_stm32_flash STATIC src/f4_flash.cpp)
else()
    add_library(drivelink_stm32_flash STATIC src/internal_flash.cpp)
endif()
target_include_directories(drivelink_stm32_flash PUBLIC include)
target_compile_features(drivelink_stm32_flash PUBLIC cxx_std_20)
set_target_properties(drivelink_stm32_flash PROPERTIES CXX_EXTENSIONS OFF)
drivelink_warnings(drivelink_stm32_flash)
target_link_libraries(drivelink_stm32_flash PUBLIC drivelink_fw_update PRIVATE drivelink_stm32_cmsis drivelink_stm32_gpio)
