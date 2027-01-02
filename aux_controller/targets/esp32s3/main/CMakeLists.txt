include(${CMAKE_CURRENT_LIST_DIR}/../../../../cmake/DriveLinkWarnings.cmake)

idf_component_register(
    SRCS "app_descriptor.cpp"
         "app_main.cpp"
         "i2c_slave.cpp"
         "s3_board_io.cpp"
         "spi_slave.cpp"
    INCLUDE_DIRS "."
    PRIV_INCLUDE_DIRS "../include" ".."
    REQUIRES common protocol runtime module_seams module_adapters_idf rtos_util
             esp_driver_gpio esp_driver_spi esp_timer esp_hw_support esp_rom esp_system
             esp_app_format log
)
drivelink_warnings(${COMPONENT_LIB})
# Nothing refers to the descriptor, so the linker is told to keep it.
target_link_libraries(${COMPONENT_LIB} INTERFACE "-u drivelink_app_descriptor")
