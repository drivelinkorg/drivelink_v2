# drivelink-agent (H3a): Linux only; owns device ports and shares them over TCP.
# Built by the superbuild on Linux. Not a colcon package (COLCON_IGNORE).
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/DriveLinkWarnings.cmake)

if(WIN32)
  message(FATAL_ERROR "drivelink-agent is Linux-only")
endif()
if(NOT DRIVELINK_VERSION_FULL)
  include(${CMAKE_CURRENT_SOURCE_DIR}/../../cmake/DriveLinkVersion.cmake)
endif()
file(CONFIGURE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/generated/agent_version.cpp
  CONTENT "#include \"version.hpp\"\nnamespace drivelink::agent {\nconst char *buildVersion() noexcept { return \"@DRIVELINK_VERSION_FULL@\"; }\n}\n"
  @ONLY)
add_library(drivelink_agent_core STATIC src/config.cpp src/groups.cpp src/lease.cpp src/lookup.cpp src/history.cpp src/agent.cpp src/mdns.cpp src/ports.cpp ${CMAKE_CURRENT_BINARY_DIR}/generated/agent_version.cpp)
target_include_directories(drivelink_agent_core PUBLIC src)
drivelink_warnings(drivelink_agent_core)
target_link_libraries(drivelink_agent_core PUBLIC drivelink PRIVATE drivelink_asio drivelink_mdns nlohmann_json::nlohmann_json Threads::Threads)
add_executable(drivelink-agent src/main.cpp)
drivelink_warnings(drivelink-agent)
target_link_libraries(drivelink-agent PRIVATE drivelink_agent_core)
install(TARGETS drivelink-agent RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})

if(BUILD_TESTING)
  add_executable(agent_tests test/test_main.cpp test/test_config.cpp test/test_groups.cpp test/test_lease.cpp test/test_lookup.cpp test/test_mdns.cpp test/test_pacer.cpp test/test_ports.cpp)
  drivelink_warnings(agent_tests)
  target_include_directories(agent_tests SYSTEM PRIVATE ../../firmware/test/native/third_party/doctest)
  target_link_libraries(agent_tests PRIVATE drivelink_agent_core)
  add_test(NAME agent-unit COMMAND agent_tests)
  set_tests_properties(agent-unit PROPERTIES TIMEOUT 30 LABELS agent
    ENVIRONMENT "DRIVELINK_EXPECTED_VERSION_FULL=${DRIVELINK_VERSION_FULL}")
  find_package(Python3 REQUIRED COMPONENTS Interpreter)
  add_test(NAME agent-integration COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test/agent_integration.py
    --agent $<TARGET_FILE:drivelink-agent> --cli $<TARGET_FILE:drivelink-cli> --vdev $<TARGET_FILE:drivelink-vdev>)
  set_tests_properties(agent-integration PROPERTIES TIMEOUT 240 LABELS agent)
  drivelink_tests_configure_vdev()
endif()
