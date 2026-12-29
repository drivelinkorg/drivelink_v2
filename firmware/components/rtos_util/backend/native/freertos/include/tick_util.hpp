#pragma once

// The device's tick conversion. Its own folder stays off the include path here, because it also holds
// the device's rtos_backend.hpp. That one brings FreeRTOS's task calls into every file that uses a
// StoppableTask, and device code counts on it.
#include "../../../freertos/include/tick_util.hpp"
#include "freertos/task.h"
