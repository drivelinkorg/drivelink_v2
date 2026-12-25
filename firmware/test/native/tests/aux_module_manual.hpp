#pragma once

// What the aux module tests add to module_test's scheduling: a known firmware
// version, which the simulated aux reports as its own.

#include "core_os/native_boot.hpp"
#include "module_test_support.hpp"

struct AuxFirmwareVersion {
    AuxFirmwareVersion() { core_os::native::setFirmwareVersion({0, 7, 1}); }
    ~AuxFirmwareVersion() { core_os::native::setFirmwareVersion({}); }
};

struct Manual : module_test::Manual {
    AuxFirmwareVersion version;
};
