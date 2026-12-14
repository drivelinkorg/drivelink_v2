include(GNUInstallDirs)
include(../cmake/Json.cmake)
add_library(drivelink_config_yaml STATIC src/parse.cpp src/emit.cpp src/schema.cpp src/rapidyaml.cpp src/planning_data.cpp)
target_include_directories(drivelink_config_yaml PUBLIC include)
target_include_directories(drivelink_config_yaml SYSTEM PRIVATE ${rapidyaml_SOURCE_DIR})
target_link_libraries(drivelink_config_yaml PUBLIC drivelink::drivelink PRIVATE nlohmann_json::nlohmann_json)
target_compile_definitions(drivelink_config_yaml PRIVATE
  DRIVELINK_PLANNING_DATADIR="${CMAKE_INSTALL_DATADIR}/drivelink-cli")
