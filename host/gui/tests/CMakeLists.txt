# Offscreen Qt Quick tests of the DriveLink style, and a gallery smoke test.
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/DriveLinkWarnings.cmake)

find_package(Qt6 6.10 REQUIRED COMPONENTS QuickTest)
find_package(Qt6 6.10 REQUIRED COMPONENTS Test Network)

# The absolute paths the tests need, in one small generated source (see
# test_paths.hpp): compile definitions holding them would make every test
# source differ between worktrees and miss ccache.
set(_gui_test_agent "")
if(DRIVELINK_BUILD_AGENT)
  set(_gui_test_agent "$<TARGET_FILE:drivelink-agent>")
endif()
file(GENERATE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/test_paths.cpp CONTENT
"#include \"test_paths.hpp\"
namespace drivelink::gui::test::paths {
const char *const vdev = R\"dlpath($<TARGET_FILE:drivelink-vdev>)dlpath\";
const char *const agent = R\"dlpath(${_gui_test_agent})dlpath\";
const char *const repoRoot = R\"dlpath(${CMAKE_CURRENT_SOURCE_DIR}/../../..)dlpath\";
const char *const quickTests = R\"dlpath(${CMAKE_CURRENT_SOURCE_DIR})dlpath\";
} // namespace drivelink::gui::test::paths
")
add_library(drivelink_gui_test_paths STATIC ${CMAKE_CURRENT_BINARY_DIR}/test_paths.cpp test_paths.hpp)
drivelink_warnings(drivelink_gui_test_paths)
target_include_directories(drivelink_gui_test_paths PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
qt_add_executable(gui_backend_tests test_backend.cpp test_support.hpp)
drivelink_warnings(gui_backend_tests)
set_target_properties(gui_backend_tests PROPERTIES WIN32_EXECUTABLE FALSE)
target_link_libraries(gui_backend_tests PRIVATE drivelink_gui_test_paths)
target_link_libraries(gui_backend_tests PRIVATE drivelink_gui_backend drivelink_gui_shell Qt6::Test Qt6::Network)
add_dependencies(gui_backend_tests drivelink-vdev)
# One translation unit of many lambdas: past the default COFF section count.
if(MINGW)
  target_compile_options(gui_backend_tests PRIVATE -Wa,-mbig-obj)
endif()

# Monitor (H2d): pure rules, the view, groups on vdev, the page and the plot item.
qt_add_executable(gui_monitor_tests test_monitor.cpp test_support.hpp)
drivelink_warnings(gui_monitor_tests)
set_target_properties(gui_monitor_tests PROPERTIES WIN32_EXECUTABLE FALSE)
target_link_libraries(gui_monitor_tests PRIVATE drivelink_gui_test_paths)
target_link_libraries(gui_monitor_tests PRIVATE drivelink_gui_backend drivelink_gui_shell Qt6::Test)
add_dependencies(gui_monitor_tests drivelink-vdev)

# Tune (H2e): pure rules, the view, runs on vdev and the page in the shell.
qt_add_executable(gui_tune_tests test_tune.cpp test_support.hpp)
drivelink_warnings(gui_tune_tests)
set_target_properties(gui_tune_tests PROPERTIES WIN32_EXECUTABLE FALSE)
target_link_libraries(gui_tune_tests PRIVATE drivelink_gui_test_paths)
target_link_libraries(gui_tune_tests PRIVATE drivelink_gui_backend drivelink_gui_shell Qt6::Test)
add_dependencies(gui_tune_tests drivelink-vdev)
# Past the default COFF section count too, with the Shell helpers of test_support.hpp.
if(MINGW)
  target_compile_options(gui_tune_tests PRIVATE -Wa,-mbig-obj)
endif()

# Custom panels (H2f): the generic panel surface and the IMU calibration
# panel in the shell on vdev's simulated BNO055; benchCalibration for a device.
qt_add_executable(gui_panel_tests test_panels.cpp test_support.hpp)
drivelink_warnings(gui_panel_tests)
set_target_properties(gui_panel_tests PROPERTIES WIN32_EXECUTABLE FALSE)
target_link_libraries(gui_panel_tests PRIVATE drivelink_gui_test_paths)
target_link_libraries(gui_panel_tests PRIVATE drivelink_gui_backend drivelink_gui_shell Qt6::Test)
add_dependencies(gui_panel_tests drivelink-vdev)

# Aux controller updates: the pure views, vdev's simulated aux, and the page
# and dialog in the shell.
qt_add_executable(gui_aux_update_tests test_aux_update.cpp aux_fixture.hpp test_support.hpp)
drivelink_warnings(gui_aux_update_tests)
# The Aux page: the status model, its node on vdev, and the page in the shell.
qt_add_executable(gui_aux_page_tests test_aux_page.cpp aux_fixture.hpp test_support.hpp)
drivelink_warnings(gui_aux_page_tests)
# Drive settings: the pure view on snapshots, and rows on vdev.
qt_add_executable(gui_drive_tests test_drive.cpp aux_fixture.hpp test_support.hpp)
drivelink_warnings(gui_drive_tests)
foreach(target IN ITEMS gui_aux_update_tests gui_aux_page_tests gui_drive_tests)
  set_target_properties(${target} PROPERTIES WIN32_EXECUTABLE FALSE)
  target_link_libraries(${target} PRIVATE drivelink_gui_test_paths)
  target_link_libraries(${target} PRIVATE drivelink_gui_backend drivelink_gui_shell Qt6::Test)
  add_dependencies(${target} drivelink-vdev)
endforeach()

# Settings and About (H2g): AppSettings and the Settings page in the shell.
qt_add_executable(gui_settings_tests test_settings.cpp test_support.hpp)
drivelink_warnings(gui_settings_tests)
set_target_properties(gui_settings_tests PROPERTIES WIN32_EXECUTABLE FALSE)
target_link_libraries(gui_settings_tests PRIVATE drivelink_gui_test_paths)
target_link_libraries(gui_settings_tests PRIVATE drivelink_gui_backend drivelink_gui_shell Qt6::Test)
add_dependencies(gui_settings_tests drivelink-vdev)

# Updates of DriveLink itself (test_app_update.cpp has what they cover).
qt_add_executable(gui_app_update_tests test_app_update.cpp test_support.hpp)
drivelink_warnings(gui_app_update_tests)
set_target_properties(gui_app_update_tests PROPERTIES WIN32_EXECUTABLE FALSE)
target_link_libraries(gui_app_update_tests PRIVATE drivelink_gui_test_paths drivelink_gui_backend drivelink_gui_shell Qt6::Test)
add_dependencies(gui_app_update_tests drivelink-vdev)

# The Firmware page (test_firmware_page.cpp has what they cover).
qt_add_executable(gui_firmware_tests test_firmware_page.cpp firmware_fixture.hpp aux_fixture.hpp test_support.hpp)
drivelink_warnings(gui_firmware_tests)
set_target_properties(gui_firmware_tests PROPERTIES WIN32_EXECUTABLE FALSE)
target_link_libraries(gui_firmware_tests PRIVATE drivelink_gui_test_paths drivelink_gui_backend drivelink_gui_shell Qt6::Test)
add_dependencies(gui_firmware_tests drivelink-vdev)

# Restoring a configuration backup (test_restore.cpp has what they cover).
qt_add_executable(gui_restore_tests test_restore.cpp firmware_fixture.hpp aux_fixture.hpp test_support.hpp)
drivelink_warnings(gui_restore_tests)
set_target_properties(gui_restore_tests PROPERTIES WIN32_EXECUTABLE FALSE)
target_link_libraries(gui_restore_tests PRIVATE drivelink_gui_test_paths drivelink_gui_backend drivelink_gui_shell Qt6::Test)
add_dependencies(gui_restore_tests drivelink-vdev)

qt_add_executable(gui_file_picker_tests test_file_picker.cpp test_support.hpp)
set_target_properties(gui_file_picker_tests PROPERTIES WIN32_EXECUTABLE FALSE QT_SKIP_DEFAULT_TESTCASE_DIRS ON)
drivelink_warnings(gui_file_picker_tests)
target_link_libraries(gui_file_picker_tests PRIVATE drivelink_gui_test_paths drivelink_gui_shell Qt6::Test)
add_dependencies(gui_file_picker_tests drivelink-vdev)

# Remote mode (H3b-1): the pure rules on both OSes; through drivelink-agent
# and vdev where the agent builds (Linux).
qt_add_executable(gui_remote_tests test_remote.cpp test_support.hpp)
drivelink_warnings(gui_remote_tests)
set_target_properties(gui_remote_tests PROPERTIES WIN32_EXECUTABLE FALSE)
target_link_libraries(gui_remote_tests PRIVATE drivelink_gui_test_paths)
target_link_libraries(gui_remote_tests PRIVATE drivelink_gui_backend drivelink_gui_shell Qt6::Test)
add_dependencies(gui_remote_tests drivelink-vdev)
if(DRIVELINK_BUILD_AGENT)
  target_compile_definitions(gui_remote_tests PRIVATE DRIVELINK_GUI_TEST_AGENT)
  add_dependencies(gui_remote_tests drivelink-agent)
endif()

qt_add_executable(gui_quick_tests tst_main.cpp)
drivelink_warnings(gui_quick_tests)
set_target_properties(gui_quick_tests PROPERTIES WIN32_EXECUTABLE FALSE)
target_compile_definitions(gui_quick_tests PRIVATE QUICK_TEST_SOURCE_DIR=drivelink::gui::test::paths::quickTests)
target_link_libraries(gui_quick_tests PRIVATE drivelink_gui_style drivelink_gui_test_paths Qt6::QuickTest Qt6::Qml Qt6::Quick)

# Offscreen and software rendering on both OSes. Windows also needs the DLL directories.
set(gui_test_env
  "QT_FORCE_STDERR_LOGGING=set:1"
  "QT_QPA_PLATFORM=set:offscreen"
  "QT_QUICK_BACKEND=set:software")
if(WIN32)
  list(APPEND gui_test_env
    "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>"
    "PATH=path_list_prepend:$<TARGET_FILE_DIR:drivelink_libusb>")
endif()

add_test(NAME gui-quick COMMAND gui_quick_tests)
set_tests_properties(gui-quick PROPERTIES TIMEOUT 120 ENVIRONMENT_MODIFICATION "${gui_test_env}")

add_test(NAME gui-gallery
  COMMAND drivelink-style-gallery --out ${CMAKE_CURRENT_BINARY_DIR}/gallery)
set_tests_properties(gui-gallery PROPERTIES TIMEOUT 60 ENVIRONMENT_MODIFICATION "${gui_test_env}"
  PASS_REGULAR_EXPRESSION "gallery-light\\.png [0-9]+x[0-9]+")
add_test(NAME gui-picker-gallery
  COMMAND drivelink-style-gallery --picker --out ${CMAKE_CURRENT_BINARY_DIR}/gallery)
set_tests_properties(gui-picker-gallery PROPERTIES TIMEOUT 60 ENVIRONMENT_MODIFICATION "${gui_test_env}"
  PASS_REGULAR_EXPRESSION "picker-light\\.png [0-9]+x[0-9]+")
add_test(NAME gui-backend COMMAND gui_backend_tests)
set_tests_properties(gui-backend PROPERTIES TIMEOUT 300
  ENVIRONMENT_MODIFICATION "${gui_test_env};QTEST_FUNCTION_TIMEOUT=set:60000")
add_test(NAME gui-monitor COMMAND gui_monitor_tests)
set_tests_properties(gui-monitor PROPERTIES TIMEOUT 300
  ENVIRONMENT_MODIFICATION "${gui_test_env};QTEST_FUNCTION_TIMEOUT=set:60000")
add_test(NAME gui-panels COMMAND gui_panel_tests)
set_tests_properties(gui-panels PROPERTIES TIMEOUT 300
  ENVIRONMENT_MODIFICATION "${gui_test_env};QTEST_FUNCTION_TIMEOUT=set:90000")
add_test(NAME gui-remote COMMAND gui_remote_tests)
set_tests_properties(gui-remote PROPERTIES TIMEOUT 240
  ENVIRONMENT_MODIFICATION "${gui_test_env};QTEST_FUNCTION_TIMEOUT=set:90000")
add_test(NAME gui-settings COMMAND gui_settings_tests)
set_tests_properties(gui-settings PROPERTIES TIMEOUT 120
  ENVIRONMENT_MODIFICATION "${gui_test_env};QTEST_FUNCTION_TIMEOUT=set:60000")
add_test(NAME gui-app-update COMMAND gui_app_update_tests)
set_tests_properties(gui-app-update PROPERTIES TIMEOUT 120
  ENVIRONMENT_MODIFICATION "${gui_test_env};QTEST_FUNCTION_TIMEOUT=set:60000")
add_test(NAME gui-firmware COMMAND gui_firmware_tests)
set_tests_properties(gui-firmware PROPERTIES TIMEOUT 300
  ENVIRONMENT_MODIFICATION "${gui_test_env};QTEST_FUNCTION_TIMEOUT=set:90000")
add_test(NAME gui-restore COMMAND gui_restore_tests)
set_tests_properties(gui-restore PROPERTIES TIMEOUT 120
  ENVIRONMENT_MODIFICATION "${gui_test_env};QTEST_FUNCTION_TIMEOUT=set:60000")
add_test(NAME gui-file-picker COMMAND gui_file_picker_tests)
set_tests_properties(gui-file-picker PROPERTIES TIMEOUT 120
  ENVIRONMENT_MODIFICATION "${gui_test_env};QTEST_FUNCTION_TIMEOUT=set:60000")
add_test(NAME gui-aux-update COMMAND gui_aux_update_tests)
set_tests_properties(gui-aux-update PROPERTIES TIMEOUT 300
  ENVIRONMENT_MODIFICATION "${gui_test_env};QTEST_FUNCTION_TIMEOUT=set:120000")
add_test(NAME gui-aux-page COMMAND gui_aux_page_tests)
set_tests_properties(gui-aux-page PROPERTIES TIMEOUT 300
  ENVIRONMENT_MODIFICATION "${gui_test_env};QTEST_FUNCTION_TIMEOUT=set:90000")
add_test(NAME gui-drive COMMAND gui_drive_tests)
set_tests_properties(gui-drive PROPERTIES TIMEOUT 300
  ENVIRONMENT_MODIFICATION "${gui_test_env};QTEST_FUNCTION_TIMEOUT=set:90000")
add_test(NAME gui-tune COMMAND gui_tune_tests)
set_tests_properties(gui-tune PROPERTIES TIMEOUT 300
  ENVIRONMENT_MODIFICATION "${gui_test_env};QTEST_FUNCTION_TIMEOUT=set:90000")
find_package(Python3 REQUIRED COMPONENTS Interpreter)
add_test(NAME gui-screenshots COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scenarios.py
  --gui $<TARGET_FILE:drivelink-gui> --vdev $<TARGET_FILE:drivelink-vdev>
  --out ${CMAKE_CURRENT_BINARY_DIR}/screenshots --smoke)
set_tests_properties(gui-screenshots PROPERTIES TIMEOUT 120 ENVIRONMENT_MODIFICATION "${gui_test_env}")
add_test(NAME gui-options COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/options.py --gui $<TARGET_FILE:drivelink-gui>)
set_tests_properties(gui-options PROPERTIES TIMEOUT 120 ENVIRONMENT_MODIFICATION "${gui_test_env}")
drivelink_tests_configure_vdev()
# Start the longest tests first in a new build folder (seconds measured on
# Windows, 2026-12); later runs use CTest's own timings.
set_tests_properties(gui-backend PROPERTIES COST 120)
set_tests_properties(gui-tune PROPERTIES COST 80)
set_tests_properties(gui-monitor PROPERTIES COST 15)
if(WIN32)
  # Give the vdev status and command threads room on the four-worker CI runner.
  set_tests_properties(gui-backend PROPERTIES PROCESSORS 3)
endif()

foreach(target IN ITEMS gui_backend_tests gui_monitor_tests gui_tune_tests gui_panel_tests gui_drive_tests)
  target_compile_definitions(${target} PRIVATE DRIVELINK_GUI_BENCH_TESTS)
endforeach()
# Qt Test's default QT_TESTCASE_BUILDDIR and QT_TESTCASE_SOURCEDIR are absolute
# paths too, and only QFINDTESTDATA reads them; no test here does.
set_target_properties(gui_backend_tests gui_monitor_tests gui_tune_tests gui_panel_tests gui_settings_tests gui_app_update_tests gui_firmware_tests gui_restore_tests
  gui_aux_update_tests gui_aux_page_tests gui_drive_tests gui_remote_tests gui_quick_tests PROPERTIES QT_SKIP_DEFAULT_TESTCASE_DIRS ON)
