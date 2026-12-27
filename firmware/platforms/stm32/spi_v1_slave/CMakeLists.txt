# STM32 SPI slave on the v1 SPI IP with F2/F4/F7 DMA streams (README.md).
# The buffer ownership is the shared slave_buffers/ library (pure); the driver
# needs CMSIS, the GPIO helper and the MCU line's unit table, which the target
# names in DRIVELINK_STM32_SPI_SLAVE_UNITS (the F411: src/units_f411.cpp).
include(${CMAKE_CURRENT_LIST_DIR}/../../../../cmake/DriveLinkWarnings.cmake)

if(NOT TARGET drivelink_stm32_slave_buffers)
    add_subdirectory(${CMAKE_CURRENT_LIST_DIR}/../slave_buffers ${CMAKE_CURRENT_BINARY_DIR}/../stm32_slave_buffers)
endif()

if(DRIVELINK_STM32_SPI_SLAVE_UNITS)
    add_library(drivelink_stm32_spi_slave STATIC src/slave.cpp "${DRIVELINK_STM32_SPI_SLAVE_UNITS}")
    target_include_directories(drivelink_stm32_spi_slave PUBLIC include)
    set_target_properties(drivelink_stm32_spi_slave PROPERTIES CXX_EXTENSIONS OFF)
    drivelink_warnings(drivelink_stm32_spi_slave)
    target_link_libraries(drivelink_stm32_spi_slave PUBLIC drivelink_stm32_slave_buffers drivelink_stm32_gpio
        PRIVATE drivelink_stm32_cmsis)
endif()
