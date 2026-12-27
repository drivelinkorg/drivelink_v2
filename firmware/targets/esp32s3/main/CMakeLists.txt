include(${CMAKE_CURRENT_LIST_DIR}/../../../../cmake/DriveLinkWarnings.cmake)

idf_component_register(SRCS "main.cpp" "app_descriptor.cpp"
                    INCLUDE_DIRS "."
                    REQUIRES uart_comm module_catalog diag core core_os rtos_util protocol
                             bus_master_idf module_adapters_idf hwcaps)
drivelink_warnings(${COMPONENT_LIB})
target_link_libraries(${COMPONENT_LIB} INTERFACE "-u drivelink_app_descriptor" "-Wl,--wrap=esp_panic_handler")
