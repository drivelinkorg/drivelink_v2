# Sets the vdev test environment however CTest runs (a preset, --test-dir, an IDE).
# A flush per blob made SAVE outlast the 1.5 s request deadline on Windows
# runners; see host/vdev/README.md#persistence-and-crashes. Call it after the
# directory's last add_test.
function(drivelink_tests_configure_vdev)
  get_property(tests DIRECTORY PROPERTY TESTS)
  if(tests)
    set_property(TEST ${tests} APPEND PROPERTY ENVIRONMENT_MODIFICATION
      "DRIVELINK_VDEV_NO_SYNC=set:1" "DRIVELINK_VDEV_TEST_TRACE=set:1")
    if(WIN32)
      set_property(TEST ${tests} APPEND PROPERTY ENVIRONMENT_MODIFICATION
        "DRIVELINK_VDEV_TEST_PRIORITY=set:1")
    endif()
  endif()
  # The programs of a sanitizer build are two to three times as slow (cmake/DriveLinkSanitize.cmake).
  if(DRIVELINK_SANITIZE)
    foreach(test IN LISTS tests)
      get_property(limit TEST ${test} PROPERTY TIMEOUT)
      if(limit)
        math(EXPR limit "3 * ${limit}")
        set_property(TEST ${test} PROPERTY TIMEOUT ${limit})
      endif()
    endforeach()
  endif()
endfunction()
