# A FetchContent folder that several build trees share (DRIVELINK_DEPS_CACHE,
# passed as FETCHCONTENT_BASE_DIR: every worktree on a PC, WSL included) must
# not be populated by two configures at once. Hold its lock for the rest of
# this configure; the first include takes it, later ones in the same run skip.
get_property(_drivelink_deps_locked GLOBAL PROPERTY DRIVELINK_SHARED_DEPS_LOCKED)
if(NOT _drivelink_deps_locked AND FETCHCONTENT_BASE_DIR
   AND NOT FETCHCONTENT_BASE_DIR STREQUAL "${CMAKE_BINARY_DIR}/_deps")
  file(MAKE_DIRECTORY "${FETCHCONTENT_BASE_DIR}")
  file(LOCK "${FETCHCONTENT_BASE_DIR}.lock" GUARD PROCESS TIMEOUT 1800 RESULT_VARIABLE _drivelink_deps_lock)
  if(NOT _drivelink_deps_lock STREQUAL "0")
    message(FATAL_ERROR "Could not lock the shared dependency folder ${FETCHCONTENT_BASE_DIR}: ${_drivelink_deps_lock}")
  endif()
  set_property(GLOBAL PROPERTY DRIVELINK_SHARED_DEPS_LOCKED TRUE)
endif()
