# The library's consumer for update_integration.py and app_update_smoke.py. The superbuild defines it without the
# other tests too, for the release build that the Windows installer is made from.
add_executable(update_probe ${CMAKE_CURRENT_LIST_DIR}/update_probe.cpp)
drivelink_warnings(update_probe)
target_link_libraries(update_probe PRIVATE drivelink_update nlohmann_json::nlohmann_json)
