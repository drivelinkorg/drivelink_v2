include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/DriveLinkWarnings.cmake)

set(bus_sources "src/bus_spi.cpp" "src/bus_i2c.cpp" "src/i2c_register_client.cpp")

if(ESP_PLATFORM)
    idf_component_register(SRCS ${bus_sources}
        INCLUDE_DIRS "include" PRIV_INCLUDE_DIRS "priv_include"
        REQUIRES core protocol PRIV_REQUIRES core_os bus_master)
    drivelink_warnings(${COMPONENT_LIB})
else()
    add_library(drivelink_mod_bus STATIC ${bus_sources})
    target_include_directories(drivelink_mod_bus PUBLIC "include" PRIVATE "priv_include")
    target_link_libraries(drivelink_mod_bus PUBLIC drivelink_core PRIVATE drivelink_bus_master)
    drivelink_warnings(drivelink_mod_bus)
    if(TARGET drivelink_aux_common)
        add_library(drivelink_bus_sim STATIC "src/sim/bus_sim.cpp" "src/sim/sim_aux.cpp" "src/sim/sim_aux_program.cpp"
            "src/sim/sim_stm32_rom.cpp")
        target_include_directories(drivelink_bus_sim PUBLIC "src/sim")
        # The caller adds aux_controller/bootloader and fw_update too.
        target_link_libraries(drivelink_bus_sim PUBLIC drivelink_mod_bus drivelink_aux_common
            drivelink_aux_bootloader)
        drivelink_warnings(drivelink_bus_sim)
    endif()
endif()
