# The aux F411 bootloader's pure part (aux_controller/D-25 to aux_controller/D-30): the shared block, the
# boot decision, the installed-image record and the update state machine.
# Pure C++20, no platform header; the native tests (aux-native) and the
# F411 bootloader images (targets/stm32f411, boot_spi/boot_i2c) build it.
# Needs drivelink::aux_common and drivelink::fw_update defined first.

add_library(drivelink_aux_bootloader STATIC
    ${CMAKE_CURRENT_LIST_DIR}/src/shared_block.cpp
    ${CMAKE_CURRENT_LIST_DIR}/src/boot_decision.cpp
    ${CMAKE_CURRENT_LIST_DIR}/src/record.cpp
    ${CMAKE_CURRENT_LIST_DIR}/src/updater.cpp
)
add_library(drivelink::aux_bootloader ALIAS drivelink_aux_bootloader)
target_include_directories(drivelink_aux_bootloader PUBLIC ${CMAKE_CURRENT_LIST_DIR}/include)
target_link_libraries(drivelink_aux_bootloader PUBLIC drivelink::aux_common drivelink::fw_update)
target_compile_features(drivelink_aux_bootloader PUBLIC cxx_std_20)
set_target_properties(drivelink_aux_bootloader PROPERTIES CXX_EXTENSIONS OFF)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(drivelink_aux_bootloader PRIVATE -Wall -Wextra -Wconversion -Wshadow)
endif()
