# STM32 independent watchdog. The pure timing math builds everywhere; the
# driver needs CMSIS/LL and the family's instance, from
# src/family/${DRIVELINK_STM32_FAMILY} (h7 or f4), which the target sets.
include(${CMAKE_CURRENT_LIST_DIR}/../../../../cmake/DriveLinkWarnings.cmake)

add_library(drivelink_stm32_iwdg_math INTERFACE)
target_include_directories(drivelink_stm32_iwdg_math INTERFACE include)
target_compile_features(drivelink_stm32_iwdg_math INTERFACE cxx_std_20)

if(DRIVELINK_STM32_FAMILY)
    if(NOT DRIVELINK_STM32_FAMILY MATCHES "^(h7|f4)$")
        message(FATAL_ERROR "stm32/iwdg: DRIVELINK_STM32_FAMILY must be h7 or f4")
    endif()
    add_library(drivelink_stm32_iwdg STATIC src/iwdg.cpp)
    target_include_directories(drivelink_stm32_iwdg PRIVATE "src/family/${DRIVELINK_STM32_FAMILY}")
    set_target_properties(drivelink_stm32_iwdg PROPERTIES CXX_EXTENSIONS OFF)
    drivelink_warnings(drivelink_stm32_iwdg)
    target_link_libraries(drivelink_stm32_iwdg PUBLIC drivelink_stm32_iwdg_math PRIVATE drivelink_stm32_cmsis)
endif()
