# Stands in for an installed `drivelink` when tools/tidy.py configures a package of host/ros, which
# CMAKE_PROJECT_<name>_INCLUDE runs after the package's project(): the three libraries come from the source, and
# find_package() finds an empty file for each. Nothing is compiled, so clang-tidy needs no colcon build.
foreach(package drivelink_protocol drivelink_hwcaps drivelink)
  file(WRITE ${CMAKE_FIND_PACKAGE_REDIRECTS_DIR}/${package}-config.cmake "")
endforeach()
foreach(folder protocol hwcaps host/libdrivelink)
  add_subdirectory(${CMAKE_CURRENT_LIST_DIR}/../${folder} from_source/${folder})
endforeach()
