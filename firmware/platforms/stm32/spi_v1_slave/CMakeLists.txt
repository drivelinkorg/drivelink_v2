# STM32 SPI slave on the v1 SPI IP with F2/F4/F7 DMA streams (README.md).
# The buffer ownership builds everywhere (pure); the driver needs CMSIS,
# the GPIO helper and the MCU line's unit table, which the target names in
# DRIVELINK_STM32_SPI_SLAVE_UNITS (the F411: src/units_f411.cpp).
add_library(drivelink_stm32_spi_slave_buffers STATIC src/slave_buffers.cpp)
target_include_directories(drivelink_stm32_spi_slave_buffers PUBLIC include)
target_compile_features(drivelink_stm32_spi_slave_buffers PUBLIC cxx_std_20)
set_target_properties(drivelink_stm32_spi_slave_buffers PROPERTIES CXX_EXTENSIONS OFF)
target_compile_options(drivelink_stm32_spi_slave_buffers PRIVATE -Wall -Wextra -Werror)

if(DRIVELINK_STM32_SPI_SLAVE_UNITS)
    add_library(drivelink_stm32_spi_slave STATIC src/slave.cpp "${DRIVELINK_STM32_SPI_SLAVE_UNITS}")
    target_include_directories(drivelink_stm32_spi_slave PUBLIC include)
    set_target_properties(drivelink_stm32_spi_slave PROPERTIES CXX_EXTENSIONS OFF)
    target_compile_options(drivelink_stm32_spi_slave PRIVATE -Wall -Wextra -Werror)
    target_link_libraries(drivelink_stm32_spi_slave PUBLIC drivelink_stm32_spi_slave_buffers drivelink_stm32_gpio
        PRIVATE drivelink_stm32_cmsis)
endif()
