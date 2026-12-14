# Sets DRIVELINK_VDEV_NO_SYNC=1 on every test in the calling directory, so test
# vdevs skip disk flushes however ctest runs (a preset, --test-dir, an IDE).
# A flush per blob made SAVE outlast the 1.5 s request deadline on Windows
# runners; see host/vdev/README.md#persistence-and-crashes. Call it after the
# directory's last add_test.
function(drivelink_tests_skip_vdev_flushes)
  get_property(tests DIRECTORY PROPERTY TESTS)
  if(tests)
    set_property(TEST ${tests} APPEND PROPERTY ENVIRONMENT_MODIFICATION "DRIVELINK_VDEV_NO_SYNC=set:1")
  endif()
endfunction()
