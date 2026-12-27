# STM32 GPIO helper. The register code is common; the port clock register
# and the I/O compensation cell are the family's, from src/family/${DRIVELINK_STM32_FAMILY} (h7 or f4), which
# the target sets.
include(${CMAKE_CURRENT_LIST_DIR}/../../../../cmake/DriveLinkWarnings.cmake)

if(NOT DRIVELINK_STM32_FAMILY MATCHES "^(h7|f4)$")
    message(FATAL_ERROR "stm32/gpio: set DRIVELINK_STM32_FAMILY to h7 or f4")
endif()
add_library(drivelink_stm32_gpio STATIC src/gpio.cpp
    "src/family/${DRIVELINK_STM32_FAMILY}/compensation.cpp")
target_include_directories(drivelink_stm32_gpio PUBLIC include
    PRIVATE "src/family/${DRIVELINK_STM32_FAMILY}")
target_compile_features(drivelink_stm32_gpio PUBLIC cxx_std_20)
set_target_properties(drivelink_stm32_gpio PROPERTIES CXX_EXTENSIONS OFF)
drivelink_warnings(drivelink_stm32_gpio)
target_link_libraries(drivelink_stm32_gpio PRIVATE drivelink_stm32_cmsis)
