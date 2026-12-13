get_filename_component(_littlefs_vendor "${CMAKE_CURRENT_LIST_DIR}/../../../../../vendor/littlefs" ABSOLUTE)

add_library(drivelink_lfs_kv STATIC src/lfs_kv.cpp "${_littlefs_vendor}/lfs.c" "${_littlefs_vendor}/lfs_util.c")
target_include_directories(drivelink_lfs_kv PUBLIC include)
target_include_directories(drivelink_lfs_kv SYSTEM PUBLIC "${_littlefs_vendor}")
target_compile_features(drivelink_lfs_kv PUBLIC cxx_std_20)
target_compile_definitions(drivelink_lfs_kv PUBLIC LFS_NO_MALLOC LFS_NO_DEBUG LFS_NO_WARN LFS_NO_ERROR LFS_NAME_MAX=30)
target_compile_options(drivelink_lfs_kv PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-Wall;-Wextra;-Werror>)
