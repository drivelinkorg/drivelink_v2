#pragma once

// ESP-IDF's hal/i2c_ll.h as a system header. Its inline functions don't pass the shared
// warnings (cmake/DriveLinkWarnings.cmake), and ESP-IDF's include directories aren't
// system ones. Our own code is still checked. Include it in place of hal/i2c_ll.h.
#pragma GCC system_header

#include "hal/i2c_ll.h"
