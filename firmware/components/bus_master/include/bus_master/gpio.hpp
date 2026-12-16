#pragma once

#include "core_os/types.hpp"

namespace bus_master {

bool validInputPin(uint8_t pin);
bool validOutputPin(uint8_t pin);
core_os::Err invalidPinError();
core_os::Err unavailablePortError();

/// Block the calling task for at least `ms` (rounded up to whole ticks, plus
/// one); 0 returns at once. For a non-real-time module's start, tick or
/// paused action only (the BNO055 adapter's settling waits).
void sleepMs(uint32_t ms);

class Boot0 {
public:
    Boot0() = default;
    ~Boot0();
    Boot0(const Boot0 &) = delete;
    Boot0 &operator=(const Boot0 &) = delete;

    core_os::Err holdLow(uint8_t pin);
    void reset();

private:
    int m_pin = -1;
};

} // namespace bus_master
