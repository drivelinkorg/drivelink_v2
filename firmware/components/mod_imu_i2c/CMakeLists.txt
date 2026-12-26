include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/DriveLinkWarnings.cmake)

set(imu_sources "src/sample_status.cpp" "src/publisher.cpp" "src/module.cpp"
    "src/bno055/state.cpp" "src/bno055/driver.cpp" "src/bno055/model.cpp"
    "src/mpu6050/config.cpp" "src/mpu6050/driver.cpp" "src/mpu6050/model.cpp")

if(ESP_PLATFORM)
    idf_component_register(SRCS ${imu_sources}
        INCLUDE_DIRS "include"
        REQUIRES core core_os protocol mod_bus imu_fusion)
    drivelink_warnings(${COMPONENT_LIB})
else()
    add_library(drivelink_mod_imu_i2c STATIC ${imu_sources})
    target_include_directories(drivelink_mod_imu_i2c PUBLIC "include")
    target_link_libraries(drivelink_mod_imu_i2c PUBLIC drivelink_core drivelink_mod_bus drivelink_imu_fusion)
    drivelink_warnings(drivelink_mod_imu_i2c)
endif()
