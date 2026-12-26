include(${CMAKE_CURRENT_LIST_DIR}/../../../../cmake/DriveLinkWarnings.cmake)

idf_component_register(SRCS "src/gpio.cpp" "src/i2c.cpp" "src/spi.cpp"
                            "../../../components/bus_master/backend/freertos/src/sleep_freertos.cpp"
                       REQUIRES bus_master
                       PRIV_REQUIRES core_os protocol esp_driver_gpio esp_driver_i2c
                                     esp_driver_spi esp_rom esp_timer freertos rtos_util
                       # mod_bus and mod_imu_i2c call these through the bus_master
                       # interface component, which can't name this one. Carry the
                       # definitions into the final link regardless of archive order.
                       WHOLE_ARCHIVE)
drivelink_warnings(${COMPONENT_LIB})
