cmake_minimum_required(VERSION 3.20)

add_library(drivelink_stm32_usb STATIC
    src/usb_lifecycle.cpp
)

target_include_directories(drivelink_stm32_usb PUBLIC
    ${CMAKE_CURRENT_LIST_DIR}/include
)

target_compile_features(drivelink_stm32_usb PUBLIC cxx_std_20)
set_target_properties(drivelink_stm32_usb PROPERTIES
    CXX_EXTENSIONS OFF
)
target_compile_options(drivelink_stm32_usb PRIVATE -Wall -Wextra -Werror)
