# The output drive interface, header-only. Each platform's module adapters implement it.
if(ESP_PLATFORM)
    idf_component_register(INCLUDE_DIRS "include" REQUIRES core_os hwcaps)
else()
    add_library(drivelink_pin_drive INTERFACE)
    target_include_directories(drivelink_pin_drive INTERFACE "include" "../core_os/include")
    target_link_libraries(drivelink_pin_drive INTERFACE drivelink::hwcaps)
endif()
