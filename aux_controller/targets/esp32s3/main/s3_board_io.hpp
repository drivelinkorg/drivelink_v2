#pragma once

// The S3 aux's BoardIo for the runtime's SeamHal: the driver enable, the
// address straps and the channel-pin release (GPIO), and the log line for
// an open the seam refuses. The channels themselves go through the module
// seams' IDF backends (module_adapters_idf over motor_hal,
// rotary_encoder_hal and servo_hal). Their pools are the board's pools
// (boards/devkit.hpp): each open takes the unit the plan resolved for its
// pin (`Resource::unit`; for a servo, `freq_slot` is its LEDC timer, multi_controller/D-68),
// so a plan CONFIGURE accepted always fits; an open the hardware refuses
// anyway gives the channel its fault bit.

#include <cstdint>

#include "aux_s3/s3_board.hpp"
#include "core_os/types.hpp"
#include "drivelink/aux_runtime/seam_hal.hpp"
#include "esp_err.h"

namespace aux_s3 {

class S3BoardIo final : public drivelink::aux_runtime::BoardIo {
public:
    explicit S3BoardIo(const S3Board &board) : m_board(board) {}

    /// The driver enable as an output, low (off), and the straps as inputs
    /// with pull-downs (an unfitted strap reads 0). Call once at boot,
    /// before LinkSlave::init().
    [[nodiscard]] esp_err_t init();

    [[nodiscard]] core_os::Err setDriverEnable(bool on) override;
    uint8_t readStraps() override;
    /// Back to the reset state: input, no pull-up, a weak pull-down (as
    /// servo_hal releases its pin), so high-Z reads as off.
    void releasePin(uint8_t pin) override;
    void openRefused(Channel kind, uint8_t channel, const drivelink::protocol::aux_link::ChannelConfig &config,
                     core_os::Err err) override;

private:
    const S3Board &m_board;
};

} // namespace aux_s3
