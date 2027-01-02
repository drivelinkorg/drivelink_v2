# The library's consumer for update_integration.py and app_update_smoke.py. The superbuild defines it without the
# other tests too, for app_release_smoke.py.
add_executable(update_probe ${CMAKE_CURRENT_LIST_DIR}/update_probe.cpp)
drivelink_warnings(update_probe)
target_link_libraries(update_probe PRIVATE drivelink_update nlohmann_json::nlohmann_json)
if(MINGW)
  # The app that it starts inherits its PATH, which must not need the compiler's folder.
  target_link_options(update_probe PRIVATE -static)
endif()
