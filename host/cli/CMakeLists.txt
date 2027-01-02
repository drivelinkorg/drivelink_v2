include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/DriveLinkWarnings.cmake)

include(../cmake/Json.cmake)
include(../cmake/Libusb.cmake)
include(GNUInstallDirs)
set(_planning_catalogue "${CMAKE_CURRENT_SOURCE_DIR}/../data/planning.json")
configure_file("${_planning_catalogue}" planning.json COPYONLY)
if(WIN32)
  install(FILES "${_planning_catalogue}" DESTINATION ${CMAKE_INSTALL_BINDIR})
else()
  install(FILES "${_planning_catalogue}" DESTINATION ${CMAKE_INSTALL_DATADIR}/drivelink-cli)
endif()
if(NOT DRIVELINK_VERSION_FULL)
  include(${CMAKE_CURRENT_SOURCE_DIR}/../../cmake/DriveLinkVersion.cmake)
endif()
file(CONFIGURE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/generated/cli_version.cpp
  CONTENT "#include \"version.hpp\"\nnamespace cli {\nconst char *buildVersion() noexcept { return \"@DRIVELINK_VERSION_FULL@\"; }\n}\n"
  @ONLY)
add_library(drivelink_cli_core OBJECT src/main.cpp src/output.cpp src/commands.cpp src/commands_device.cpp
  src/commands_item.cpp src/commands_group.cpp src/commands_testgen.cpp src/commands_capture.cpp
  src/commands_update.cpp src/commands_app.cpp src/config_command.cpp src/config_plan_report.cpp src/firmware_command.cpp src/format.cpp
  ${CMAKE_CURRENT_BINARY_DIR}/generated/cli_version.cpp)
target_include_directories(drivelink_cli_core PRIVATE src)
drivelink_warnings(drivelink_cli_core)
target_link_libraries(drivelink_cli_core PUBLIC drivelink drivelink_update drivelink_config_yaml nlohmann_json::nlohmann_json)
if(WIN32)
  target_link_libraries(drivelink_cli_core PUBLIC shell32)
endif()
# The program that is shipped, and one for the tests alone that takes its index, keys and folders from its environment
# (distribution/D-DU4b-1). Never install or package the second.
add_executable(drivelink-cli src/update_source.cpp)
add_executable(drivelink-cli-test src/update_source_test.cpp ../test/fake_dfu_board.cpp)
target_include_directories(drivelink-cli-test PRIVATE ../test ../update/src)
target_link_libraries(drivelink-cli-test PRIVATE drivelink::fw_update)
foreach(program drivelink-cli drivelink-cli-test)
  drivelink_warnings(${program})
  target_link_libraries(${program} PRIVATE drivelink_cli_core)
  drivelink_beside_libusb(${program})
endforeach()
