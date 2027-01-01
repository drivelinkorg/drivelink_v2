# drivelink_require_assigned_usb_id(<usb_identity.h>): stop a release build of an
# image whose USB ID pid.codes reserves for private testing (1209:0001 to
# 1209:0010), which a distributed device must not use. tools/firmware_package.py
# has the same rule for the package record.
include_guard(GLOBAL)

function(drivelink_require_assigned_usb_id header)
    foreach(_name VID PID)
        file(STRINGS "${header}" _line REGEX "^#define DRIVELINK_USB_${_name} 0x[0-9a-fA-F]+$")
        string(REGEX REPLACE "^.+ " "" _value "${_line}")
        if(_value STREQUAL "")
            message(FATAL_ERROR "${header} defines no DRIVELINK_USB_${_name}")
        endif()
        math(EXPR _${_name} "${_value}")
    endforeach()
    if(_VID EQUAL 4617 AND _PID GREATER_EQUAL 1 AND _PID LESS_EQUAL 16)
        message(FATAL_ERROR "A release build requires an assigned USB PID: ${header} has one that is reserved for testing")
    endif()
endfunction()
