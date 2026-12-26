# STM32 SPI (H7 IP) DMA master (multi_controller/D-164). The divider math builds everywhere;
# the driver needs CMSIS, the GPIO helper, the MCU line's unit table (the
# target names it in DRIVELINK_STM32_SPI_UNITS, for the H723
# src/spi_units_h72x.cpp) and, in DRIVELINK_STM32_SPI_RTOS, a library that
# brings core_os::nowUs(), FreeRTOS and tick_util.hpp (drivelink_rtos_util).
include(${CMAKE_CURRENT_LIST_DIR}/../../../../cmake/DriveLinkWarnings.cmake)

add_library(drivelink_stm32_spi_math STATIC src/spi_math.cpp)
target_include_directories(drivelink_stm32_spi_math PUBLIC include)
target_compile_features(drivelink_stm32_spi_math PUBLIC cxx_std_20)
set_target_properties(drivelink_stm32_spi_math PROPERTIES CXX_EXTENSIONS OFF)
drivelink_warnings(drivelink_stm32_spi_math)

if(DRIVELINK_STM32_SPI_UNITS)
    add_library(drivelink_stm32_spi STATIC src/master.cpp src/os_stm32.cpp "${DRIVELINK_STM32_SPI_UNITS}")
    target_include_directories(drivelink_stm32_spi PUBLIC include PRIVATE priv_include)
    set_target_properties(drivelink_stm32_spi PROPERTIES CXX_EXTENSIONS OFF)
    drivelink_warnings(drivelink_stm32_spi)
    target_link_libraries(drivelink_stm32_spi PUBLIC drivelink_stm32_spi_math
        PRIVATE drivelink_stm32_cmsis drivelink_stm32_gpio ${DRIVELINK_STM32_SPI_RTOS})
endif()
