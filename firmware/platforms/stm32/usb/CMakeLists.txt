cmake_minimum_required(VERSION 3.20)
include(${CMAKE_CURRENT_LIST_DIR}/../../../../cmake/DriveLinkWarnings.cmake)

add_library(drivelink_stm32_usb STATIC
    src/usb_lifecycle.cpp
)

target_include_directories(drivelink_stm32_usb PUBLIC
    ${CMAKE_CURRENT_LIST_DIR}/include
    ${CMAKE_CURRENT_LIST_DIR}/../../../components/core_os/include # core_os/atomics.hpp
)

target_compile_features(drivelink_stm32_usb PUBLIC cxx_std_20)
set_target_properties(drivelink_stm32_usb PROPERTIES
    CXX_EXTENSIONS OFF
)
drivelink_warnings(drivelink_stm32_usb)

# UsbCdc (multi_controller/D-36, M7c): the USB CDC device transport over UsbLifecycle, built
# only for a target. The target sets DRIVELINK_STM32_FAMILY (the per-family
# file in src/family/<family>/) and names its tinyusb library in
# DRIVELINK_STM32_USB_TINYUSB; it links -Wl,--wrap=dcd_event_handler and
# provides core_os::deviceIdentity(), config/usb_identity.h (VID, PID,
# product string) and tusb_config.h; the descriptors are shared.
if(DRIVELINK_STM32_USB_TINYUSB)
    if(NOT DRIVELINK_STM32_FAMILY MATCHES "^(h7|f4)$")
        message(FATAL_ERROR "drivelink_stm32_usb_cdc needs DRIVELINK_STM32_FAMILY (h7 or f4)")
    endif()
    add_library(drivelink_stm32_usb_cdc STATIC src/usb_cdc.cpp)
    # The descriptor callbacks build into the executable that links this:
    # tinyusb calls them, and from an archive they would not be linked in.
    target_sources(drivelink_stm32_usb_cdc INTERFACE "${CMAKE_CURRENT_LIST_DIR}/src/usb_descriptors.cpp")
    target_include_directories(drivelink_stm32_usb_cdc PRIVATE
        "${CMAKE_CURRENT_LIST_DIR}/src/family/${DRIVELINK_STM32_FAMILY}")
    set_target_properties(drivelink_stm32_usb_cdc PROPERTIES CXX_EXTENSIONS OFF)
    drivelink_warnings(drivelink_stm32_usb_cdc)
    target_link_libraries(drivelink_stm32_usb_cdc
        PUBLIC drivelink_stm32_usb drivelink_link
        PRIVATE drivelink_stm32_cmsis drivelink_core_os drivelink_os_base drivelink_rtos_util ${DRIVELINK_STM32_USB_TINYUSB})
endif()
