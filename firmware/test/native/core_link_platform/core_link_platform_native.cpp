// What the production CoreLink needs natively besides the native Link and
// core_os: its platform hooks (core_link_platform.hpp), the device identity
// it reads at construction, and the two diag calls it makes (this program
// links the recording diagnostics sink, not the device's diag.cpp).

#include <cstdlib>

#include "core_link_platform.hpp"
#include "core_link_rig.hpp"
#include "core_os/device_identity.hpp"
#include "core_os/diag_sink.hpp"
#include "diag.hpp"

namespace core::platform {

void benchCrash() { std::abort(); } // kBenchCrash is false: never called
void prepareRebootToLoader() {}
std::array<uint8_t, 2> sampleCpuLoad(int64_t) { return core_link_test::kCpuLoad; }

} // namespace core::platform

namespace core_os {

const DeviceIdentity& deviceIdentity()
{
    static const DeviceIdentity identity = [] {
        DeviceIdentity d{};
        d.id = {0x4e, 0x41, 0x54, 0x49, 0x56, 0x45};
        d.id_size = 6;
        d.firmware_version = "native";
        return d;
    }();
    return identity;
}

} // namespace core_os

namespace diag {

// Recorded by the native diag sink (core_os::native::counterTotal).
void count(Code code, uint32_t n, uint8_t instance) { core_os::countDiag(code, n, instance); }
uint8_t activeErrorCount() { return core_link_test::g_active_errors.load(); }

} // namespace diag
