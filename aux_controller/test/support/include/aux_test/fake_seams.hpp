#pragma once

/// Fake backends of the module hardware seams (`mod_motor::hw::openPwmDir`,
/// `openQuadrature`, `mod_servo::hw::openServoPwm`), of `pin_drive::set()` and a fake `BoardIo`,
/// for the runtime's SeamHal. Every backend call goes to one ordered log of
/// short strings ("pwm 0 write 0.5", "io release 4"), so tests check the
/// order of forces, writes, destructions and pin releases. A separate
/// library (`drivelink_aux_seam_fakes`) since it defines the seams' free
/// functions.

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "core_os/types.hpp"
#include "drivelink/aux_runtime/seam_hal.hpp"

namespace aux_test {

struct FakeSeams {
    /// The calls since the last take(), then forgets them.
    std::vector<std::string> take();

    std::vector<std::string> log;
    /// The error the next open of that kind returns (nullptr), then 0.
    core_os::Err fail_pwm_open = 0;
    core_os::Err fail_quadrature_open = 0;
    core_os::Err fail_servo_open = 0;
    /// Errors the next opened output's first write / releaseForce returns.
    core_os::Err fail_first_write = 0;
    core_os::Err fail_release = 0;
    /// Every later write, read, stop or writeDuty returns this.
    core_os::Err write_error = 0;
    core_os::Err drive_error = 0; ///< every pin_drive::set()
    core_os::Err read_error = 0;
    /// Counts per counter unit, and the servo backend's resolution.
    std::array<int32_t, 8> counts{};
    uint32_t servo_resolution_bits = 14;
};

/// The one instance the fake backends use; reset() before each test.
FakeSeams &fakeSeams();
void resetFakeSeams();

class FakeBoardIo final : public drivelink::aux_runtime::BoardIo {
public:
    [[nodiscard]] core_os::Err setDriverEnable(bool on) override;
    uint8_t readStraps() override { return straps; }
    void releasePin(uint8_t pin) override;
    void openRefused(Channel kind, uint8_t channel, const drivelink::protocol::aux_link::ChannelConfig &config,
                     core_os::Err err) override;

    uint8_t straps = 0;
    bool enable = false;
    core_os::Err enable_error = 0;
};

} // namespace aux_test
