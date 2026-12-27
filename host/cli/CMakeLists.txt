include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/DriveLinkWarnings.cmake)

include(../cmake/Json.cmake)
include(GNUInstallDirs)
set(_planning_catalogue "${CMAKE_CURRENT_SOURCE_DIR}/../data/planning.json")
configure_file("${_planning_catalogue}" planning.json COPYONLY)
if(WIN32)
  install(FILES "${_planning_catalogue}" DESTINATION ${CMAKE_INSTALL_BINDIR})
else()
  install(FILES "${_planning_catalogue}" DESTINATION ${CMAKE_INSTALL_DATADIR}/drivelink-cli)
endif()
add_executable(drivelink-cli src/main.cpp src/output.cpp src/commands.cpp src/commands_device.cpp
  src/commands_item.cpp src/commands_group.cpp src/commands_testgen.cpp src/commands_capture.cpp
  src/commands_update.cpp src/config_command.cpp src/config_plan_report.cpp src/format.cpp)
drivelink_warnings(drivelink-cli)
target_link_libraries(drivelink-cli PRIVATE drivelink drivelink_config_yaml nlohmann_json::nlohmann_json)
if(WIN32)
  target_link_libraries(drivelink-cli PRIVATE shell32)
endif()
