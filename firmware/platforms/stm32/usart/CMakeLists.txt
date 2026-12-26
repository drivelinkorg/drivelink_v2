# STM32 USART byte driver with FIFOs and interrupts (multi_controller/D-171). The baud math
# and the ring build everywhere (header-only); the driver needs CMSIS, the
# GPIO library's driver helpers and the MCU line's unit table (the target names
# it in DRIVELINK_STM32_USART_UNITS, for the H723 src/usart_units_h72x.cpp).
include(${CMAKE_CURRENT_LIST_DIR}/../../../../cmake/DriveLinkWarnings.cmake)

add_library(drivelink_stm32_usart_math INTERFACE)
target_include_directories(drivelink_stm32_usart_math INTERFACE include)
target_compile_features(drivelink_stm32_usart_math INTERFACE cxx_std_20)

if(DRIVELINK_STM32_USART_UNITS)
    add_library(drivelink_stm32_usart STATIC src/usart.cpp "${DRIVELINK_STM32_USART_UNITS}")
    target_include_directories(drivelink_stm32_usart PUBLIC include PRIVATE priv_include)
    set_target_properties(drivelink_stm32_usart PROPERTIES CXX_EXTENSIONS OFF)
    drivelink_warnings(drivelink_stm32_usart)
    target_link_libraries(drivelink_stm32_usart PUBLIC drivelink_stm32_usart_math
        PRIVATE drivelink_stm32_cmsis drivelink_stm32_gpio)
endif()
