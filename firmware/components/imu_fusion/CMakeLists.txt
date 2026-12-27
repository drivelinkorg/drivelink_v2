# x-io Fusion's AHRS filter behind an SI interface (imu_i2c/D-53). Pure: no
# IDF, RTOS or first-party dependency.
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/DriveLinkWarnings.cmake)

get_filename_component(_xio_fusion "${CMAKE_CURRENT_LIST_DIR}/../../../vendor/xio_fusion/Fusion" ABSOLUTE)
set(imu_fusion_sources "src/orientation_filter.cpp" "${_xio_fusion}/FusionAhrs.c")

if(ESP_PLATFORM)
    idf_component_register(SRCS ${imu_fusion_sources} INCLUDE_DIRS "include")
    set(_imu_fusion ${COMPONENT_LIB})
else()
    add_library(drivelink_imu_fusion STATIC ${imu_fusion_sources})
    set(_imu_fusion drivelink_imu_fusion)
    target_include_directories(${_imu_fusion} PUBLIC "include")
    target_compile_features(${_imu_fusion} PUBLIC cxx_std_20)
    # The vendored C file; ESP-IDF sets its own flags for it.
    target_compile_options(${_imu_fusion} PRIVATE "$<$<COMPILE_LANGUAGE:C>:-Wall;-Wextra;-Werror>")
endif()
drivelink_warnings(${_imu_fusion})
# Third-party headers: no warnings from them. Exact square roots instead of
# the fast approximation; the library's headers use the option too.
target_include_directories(${_imu_fusion} SYSTEM PUBLIC "${_xio_fusion}")
target_compile_definitions(${_imu_fusion} PUBLIC FUSION_USE_NORMAL_SQRT)
