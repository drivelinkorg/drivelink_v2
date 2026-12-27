#pragma once

// The F411 aux's BoardIo for the runtime's SeamHal: the driver enable (PA10,
// high enables), the address straps (PB0/PB1 on the I2C board), the
// channel-pin release (analog, aux_controller/D-11) and the line for an open the seam
// refuses. The channels themselves go through the platform's module
// adapters (firmware/platforms/stm32/module_adapters/) over the TIM driver,
// each on the timer the plan resolved for its pin.

#include <cstdint>

#include "aux_f411/f411_board.hpp"
#include "core_os/types.hpp"
#include "drivelink/aux_runtime/seam_hal.hpp"
#include "drivelink/aux_runtime/stm32_adapters.hpp"

namespace aux_f411 {

class F411BoardIo final : public drivelink::aux_runtime::BoardIo {
public:
    F411BoardIo(const F411Board &board, drivelink::aux_runtime::stm32::CdcLineSink &sink)
        : m_board(board), m_sink(sink)
    {
    }

    /// The driver enable as a push-pull output, low (off); the straps read
    /// once with their pull-downs (an unfitted strap reads 0), then released
    /// to analog. Call first thing at boot, before LinkSlave::init().
    void init();

    [[nodiscard]] core_os::Err setDriverEnable(bool on) override;
    /// The levels init() read.
    uint8_t readStraps() override { return m_straps; }
    /// Analog, no pull: the STM32 reset state (aux_controller/D-11).
    void releasePin(uint8_t pin) override;
    void openRefused(Channel kind, uint8_t channel, const drivelink::protocol::aux_link::ChannelConfig &config,
                     core_os::Err err) override;

private:
    const F411Board &m_board;
    drivelink::aux_runtime::stm32::CdcLineSink &m_sink;
    uint8_t m_straps = 0;
};

} // namespace aux_f411
