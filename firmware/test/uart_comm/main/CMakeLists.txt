include(${CMAKE_CURRENT_LIST_DIR}/../../../../cmake/DriveLinkWarnings.cmake)

idf_component_register(
    SRCS "test_uart_comm_main.cpp"
    INCLUDE_DIRS "."
    REQUIRES uart_comm
    PRIV_REQUIRES log
)
drivelink_warnings(${COMPONENT_LIB})
