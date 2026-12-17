set(imu_sources "src/state.cpp" "src/driver.cpp" "src/module.cpp" "src/bus.cpp")

if(ESP_PLATFORM)
    # The device adds the shared I2C master adapter and its openBus(); the
    # native tests compile the adapter themselves and link a fake openBus().
    idf_component_register(SRCS ${imu_sources} "src/bus_master_bus.cpp" "src/open_bus.cpp"
        INCLUDE_DIRS "include"
        REQUIRES core core_os protocol hwcaps PRIV_REQUIRES mod_bus bus_master)
else()
    add_library(drivelink_mod_imu_bno055 STATIC ${imu_sources})
    target_include_directories(drivelink_mod_imu_bno055 PUBLIC "include")
    target_link_libraries(drivelink_mod_imu_bno055 PUBLIC drivelink_core drivelink::hwcaps PRIVATE drivelink_mod_bus)
endif()
