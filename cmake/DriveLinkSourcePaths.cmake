# Keeps the folder of the checkout out of an ESP-IDF app image (issue 429). Include it
# after ESP-IDF's project.cmake and before project().
#
# assert() stores __FILE__. ESP-IDF shortens only its own paths and those of the project
# folder, and most components lie outside both. Its reproducible-build setting maps their
# paths in the debug information alone. So the image's size depended on the length of the
# checkout's path. The paths are now relative to the repository. `tools/s3_images.py paths`
# checks a finished image, which the checks of the ESP32-S3 builds run.

get_filename_component(_drivelink_checkout "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
idf_build_set_property(COMPILE_OPTIONS "-fmacro-prefix-map=${_drivelink_checkout}/=" APPEND)
