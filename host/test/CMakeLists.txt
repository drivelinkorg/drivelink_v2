include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/DriveLinkWarnings.cmake)

set(Python3_FIND_STRATEGY LOCATION)
set(Python3_FIND_REGISTRY LAST)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
add_executable(host_tests test_host.cpp test_time.cpp test_tuning.cpp test_ota.cpp test_older_core.cpp test_model.cpp test_ports.cpp test_link.cpp test_agent_wire.cpp test_discovery.cpp test_aux_update.cpp)
target_sources(host_tests PRIVATE test_config.cpp test_config_yaml.cpp test_planning.cpp test_allocation_solver.cpp)
target_sources(host_tests PRIVATE test_native_wait.cpp)
target_sources(host_tests PRIVATE test_config_plan_report.cpp ../cli/src/config_plan_report.cpp)
target_sources(host_tests PRIVATE ../vdev/src/pin_drive_sim.cpp) # the core's one platform call
target_include_directories(host_tests PRIVATE ../libdrivelink/src)
drivelink_warnings(host_tests)
target_include_directories(host_tests SYSTEM PRIVATE ../../firmware/test/native/third_party/doctest)
target_link_libraries(host_tests PRIVATE drivelink drivelink_asio drivelink_native_core drivelink_diag_recording
  drivelink_config_yaml nlohmann_json::nlohmann_json)
add_test(NAME host-unit COMMAND host_tests)
set_property(TEST host-unit APPEND PROPERTY ENVIRONMENT "DRIVELINK_TEST_PLANNING=$<TARGET_FILE_DIR:drivelink-cli>/planning.json")
set_tests_properties(host-unit PROPERTIES TIMEOUT 90)
# vdev's hardware models. A program of its own: host_tests links stand-ins for the same seams.
add_executable(vdev_model_tests test_vdev_models.cpp test_vdev_spi.cpp)
drivelink_warnings(vdev_model_tests)
target_include_directories(vdev_model_tests SYSTEM PRIVATE ../../firmware/test/native/third_party/doctest)
# The module tests' manually scheduled core (module_test_support.hpp).
target_include_directories(vdev_model_tests PRIVATE ../../firmware/test/native/tests)
target_link_libraries(vdev_model_tests PRIVATE drivelink_vdev_models drivelink_diag_recording)
add_test(NAME host-vdev-models COMMAND vdev_model_tests)
set_tests_properties(host-vdev-models PROPERTIES TIMEOUT 60)
add_test(NAME host-bench-lib COMMAND ${Python3_EXECUTABLE} -m unittest discover -s bench/tests -t .)
set_tests_properties(host-bench-lib PROPERTIES WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR} TIMEOUT 90)
add_test(NAME host-hil-harness-unit
  COMMAND ${Python3_EXECUTABLE} -m pytest
    -c ${CMAKE_CURRENT_SOURCE_DIR}/hil/pytest.ini
    ${CMAKE_CURRENT_SOURCE_DIR}/hil/tests)
set_tests_properties(host-hil-harness-unit PROPERTIES WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR} TIMEOUT 60)
add_test(NAME host-integration COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/integration.py --cli $<TARGET_FILE:drivelink-cli> --vdev $<TARGET_FILE:drivelink-vdev>)
set_tests_properties(host-integration PROPERTIES TIMEOUT 300 COST 110 # CTest starts the longest first in a new build folder
  ENVIRONMENT "DRIVELINK_EXPECTED_VDEV_VERSION=${DRIVELINK_VERSION}-vdev;DRIVELINK_EXPECTED_VDEV_BUILD_ID=${DRIVELINK_VDEV_RESOLVED_BUILD_ID}")

add_test(NAME host-aux-bus-bench-script COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_aux_bus_bench.py)
set_tests_properties(host-aux-bus-bench-script PROPERTIES TIMEOUT 30)
add_test(NAME host-aux-hil-bench-script COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_aux_hil_bench.py)
set_tests_properties(host-aux-hil-bench-script PROPERTIES TIMEOUT 30)
add_test(NAME host-h723-uart-bench-script COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_h723_uart_bench.py)
set_tests_properties(host-h723-uart-bench-script PROPERTIES TIMEOUT 30)
add_test(NAME host-pin-drive-bench-script COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_pin_drive_bench.py)
set_tests_properties(host-pin-drive-bench-script PROPERTIES TIMEOUT 30)
add_test(NAME host-swd-bench-script COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_swd_bench.py)
set_tests_properties(host-swd-bench-script PROPERTIES TIMEOUT 30)
add_test(NAME host-cli-replay COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/cli_replay.py --cli $<TARGET_FILE:drivelink-cli>)
set_tests_properties(host-cli-replay PROPERTIES TIMEOUT 90)
add_test(NAME host-cli-commands COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/cli_commands.py
  --cli $<TARGET_FILE:drivelink-cli> --vdev $<TARGET_FILE:drivelink-vdev>)
set_tests_properties(host-cli-commands PROPERTIES TIMEOUT 120)

add_test(NAME host-older-core COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/older_core_integration.py
  --cli $<TARGET_FILE:drivelink-cli> --vdev $<TARGET_FILE:drivelink-vdev>)
set_tests_properties(host-older-core PROPERTIES TIMEOUT 120)

add_test(NAME host-firmware-cli COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/firmware_cli_integration.py
  --cli $<TARGET_FILE:drivelink-cli> --test-cli $<TARGET_FILE:drivelink-cli-test> --vdev $<TARGET_FILE:drivelink-vdev>
  --probe $<TARGET_FILE:update_probe>)
set_tests_properties(host-firmware-cli PROPERTIES TIMEOUT 120)
add_test(NAME host-firmware-cable COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/cable_cli_integration.py
  --cli $<TARGET_FILE:drivelink-cli> --test-cli $<TARGET_FILE:drivelink-cli-test> --vdev $<TARGET_FILE:drivelink-vdev>)
set_tests_properties(host-firmware-cable PROPERTIES TIMEOUT 120)
add_test(NAME host-firmware-dfu COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/dfu_cli_integration.py
  --cli $<TARGET_FILE:drivelink-cli> --test-cli $<TARGET_FILE:drivelink-cli-test> --vdev $<TARGET_FILE:drivelink-vdev>)
set_tests_properties(host-firmware-dfu PROPERTIES TIMEOUT 120)
add_test(NAME host-no-efuse-writer COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/no_efuse_writer.py
  --nm ${CMAKE_NM} --flasher $<TARGET_FILE:drivelink-cli> $<TARGET_FILE:drivelink-cli-test> $<TARGET_FILE:drivelink-vdev>
  $<$<TARGET_EXISTS:drivelink-agent>:$<TARGET_FILE:drivelink-agent>> $<$<TARGET_EXISTS:drivelink-gui>:$<TARGET_FILE:drivelink-gui>>
  COMMAND_EXPAND_LISTS)
set_tests_properties(host-no-efuse-writer PROPERTIES TIMEOUT 60)

add_executable(model_probe model_probe.cpp)
drivelink_warnings(model_probe)
target_link_libraries(model_probe PRIVATE drivelink)
add_test(NAME host-model COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/model_integration.py --probe $<TARGET_FILE:model_probe> --cli $<TARGET_FILE:drivelink-cli> --vdev $<TARGET_FILE:drivelink-vdev>)
set_tests_properties(host-model PROPERTIES TIMEOUT 120)
add_executable(config_apply_probe config_apply_probe.cpp)
drivelink_warnings(config_apply_probe)
target_link_libraries(config_apply_probe PRIVATE drivelink)
add_test(NAME host-config-apply COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/config_apply_integration.py
  --probe $<TARGET_FILE:config_apply_probe> --cli $<TARGET_FILE:drivelink-cli> --vdev $<TARGET_FILE:drivelink-vdev>)
set_tests_properties(host-config-apply PROPERTIES TIMEOUT 120)
add_test(NAME host-config-cli COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/config_cli_integration.py
  --cli $<TARGET_FILE:drivelink-cli> --vdev $<TARGET_FILE:drivelink-vdev>)
set_tests_properties(host-config-cli PROPERTIES TIMEOUT 120)
add_test(NAME host-config-plan COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/config_plan_integration.py
  --cli $<TARGET_FILE:drivelink-cli> --vdev $<TARGET_FILE:drivelink-vdev>)
set_tests_properties(host-config-plan PROPERTIES TIMEOUT 120)
add_executable(planning_probe planning_probe.cpp)
drivelink_warnings(planning_probe)
target_link_libraries(planning_probe PRIVATE drivelink_config_yaml)
add_test(NAME host-planning COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/planning_integration.py
  --cli $<TARGET_FILE:drivelink-cli> --vdev $<TARGET_FILE:drivelink-vdev> --probe $<TARGET_FILE:planning_probe>)
set_tests_properties(host-planning PROPERTIES TIMEOUT 90)
add_executable(link_probe link_probe.cpp)
drivelink_warnings(link_probe)
target_link_libraries(link_probe PRIVATE drivelink)
add_test(NAME host-link COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/link_integration.py --probe $<TARGET_FILE:link_probe> --cli $<TARGET_FILE:drivelink-cli> --vdev $<TARGET_FILE:drivelink-vdev>)
set_tests_properties(host-link PROPERTIES TIMEOUT 300 COST 100) # 23 s on Windows, which has no PTY part
# host/update, in a program of its own: no other test links its HTTP and signature code.
add_executable(update_tests test_update.cpp test_update_app.cpp test_update_ubuntu.cpp test_update_compatibility.cpp test_update_plan.cpp
  test_update_method.cpp test_update_cable.cpp test_update_dfu.cpp)
drivelink_warnings(update_tests)
target_compile_definitions(update_tests PRIVATE DRIVELINK_CHANNELS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../../packaging/channels")
target_include_directories(update_tests PRIVATE ../update/src)
target_include_directories(update_tests SYSTEM PRIVATE ../../firmware/test/native/third_party/doctest)
target_link_libraries(update_tests PRIVATE drivelink_update drivelink::fw_update drivelink_ed25519 nlohmann_json::nlohmann_json)
include(../cmake/Libusb.cmake)
drivelink_beside_libusb(update_tests)
add_test(NAME host-update-unit COMMAND update_tests)
set_tests_properties(host-update-unit PROPERTIES TIMEOUT 60)
include(update_probe.cmake)
add_test(NAME host-update COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/update_integration.py
  --probe $<TARGET_FILE:update_probe>)
set_tests_properties(host-update PROPERTIES TIMEOUT 120)
if(WIN32)
  # Real installations of small setups, each with an AppId of its own. Needs Inno Setup's compiler.
  add_executable(app_stand_in app_stand_in.cpp)
  drivelink_warnings(app_stand_in)
  target_link_options(app_stand_in PRIVATE -static)
  add_test(NAME host-app-setup COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/app_update_smoke.py
    --probe $<TARGET_FILE:update_probe> --stand-in $<TARGET_FILE:app_stand_in>)
  # It runs four installations at a time. Beside them, a vdev in another test stalled for so long that its watchdog disarmed.
  set_tests_properties(host-app-setup PROPERTIES TIMEOUT 240 COST 60 PROCESSORS 4)
endif()
add_executable(async_probe async_probe.cpp)
drivelink_warnings(async_probe)
target_link_libraries(async_probe PRIVATE drivelink)
add_test(NAME host-async COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/async_integration.py --probe $<TARGET_FILE:async_probe> --vdev $<TARGET_FILE:drivelink-vdev>)
set_tests_properties(host-async PROPERTIES TIMEOUT 45)
# The HIL suite against vdev, in parts that CTest runs beside each other. A file that
# no part names is in host-hil-vdev-core.
set(hil_aux test_aux.py)
set(hil_motor test_motor.py test_imu.py)
set(hil_signals test_servo.py test_capture.py test_testgen.py)
set(hil_core ${CMAKE_CURRENT_SOURCE_DIR}/hil --ignore=${CMAKE_CURRENT_SOURCE_DIR}/hil/tests)
foreach(part aux motor signals)
  list(TRANSFORM hil_${part} PREPEND ${CMAKE_CURRENT_SOURCE_DIR}/hil/)
  foreach(file IN LISTS hil_${part})
    list(APPEND hil_core --ignore=${file})
  endforeach()
endforeach()
# The cases that depend on the board, once more with vdev as an H723 (simulation/D-64): those marked every_vdev.
# In two parts: as one it took over 420 s on a busy PC.
set(hil_h723 ${CMAKE_CURRENT_SOURCE_DIR}/hil --ignore=${CMAKE_CURRENT_SOURCE_DIR}/hil/tests --vdev-board h723)
foreach(file IN LISTS hil_motor)
  list(APPEND hil_h723 --ignore=${file})
endforeach()
set(hil_h723-motor ${hil_motor} --vdev-board h723)
foreach(part aux motor signals core h723 h723-motor)
  add_test(NAME host-hil-vdev-${part}
    COMMAND ${Python3_EXECUTABLE} -m pytest -p no:cacheprovider
      -c ${CMAKE_CURRENT_SOURCE_DIR}/hil/pytest.ini
      ${hil_${part}}
      --target vdev
      --cli $<TARGET_FILE:drivelink-cli>
      --vdev $<TARGET_FILE:drivelink-vdev>
      --probe-async $<TARGET_FILE:async_probe>
      --probe-link $<TARGET_FILE:link_probe>)
  set_tests_properties(host-hil-vdev-${part} PROPERTIES WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    TIMEOUT 420 COST 50)
endforeach()
set_tests_properties(host-hil-vdev-motor PROPERTIES COST 90) # the longest part, so CTest starts it first
if(WIN32)
  # This group runs several active vdev loops and saves a full servo layout.
  set_tests_properties(host-hil-vdev-signals PROPERTIES PROCESSORS 3)
endif()
# Without libdrivelink, whose drivelink/link.hpp has the name of the device's.
add_executable(vdev_tests test_vdev_link.cpp ../vdev/src/frame_faults.cpp ../vdev/src/link_port.cpp ../vdev/src/older_core.cpp)
drivelink_warnings(vdev_tests)
set_source_files_properties(test_vdev_link.cpp PROPERTIES COMPILE_DEFINITIONS DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN)
target_include_directories(vdev_tests PRIVATE ../vdev/src)
target_include_directories(vdev_tests SYSTEM PRIVATE ../../firmware/test/native/third_party/doctest)
target_link_libraries(vdev_tests PRIVATE drivelink_link drivelink_native_core drivelink_diag_recording)
add_test(NAME host-vdev-unit COMMAND vdev_tests)
set_tests_properties(host-vdev-unit PROPERTIES TIMEOUT 60)
add_executable(host_concurrency_tests test_async.cpp)
drivelink_warnings(host_concurrency_tests)
set_source_files_properties(test_async.cpp PROPERTIES COMPILE_DEFINITIONS DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN)
target_include_directories(host_concurrency_tests SYSTEM PRIVATE ../../firmware/test/native/third_party/doctest)
target_link_libraries(host_concurrency_tests PRIVATE drivelink drivelink_asio)
if(MINGW)
  target_sources(host_concurrency_tests PRIVATE test_thread_exit.cpp)
endif()
add_test(NAME host-concurrency COMMAND host_concurrency_tests)
set_tests_properties(host-concurrency PROPERTIES TIMEOUT 60 RUN_SERIAL TRUE)
drivelink_tests_configure_vdev()
