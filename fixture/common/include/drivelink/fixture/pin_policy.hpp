#pragma once

#include "drivelink/fixture/protocol.hpp"

#include <cstdint>

namespace drivelink::fixture {

enum class PinPolicy : uint8_t {
    Reserved = 0,
    ResetOnly = 1,
    ReadOnly = 2,
    ReadWrite = 3,
};

/// Firmware-enforced safety policy for every RP2350 GPIO (0..29).
PinPolicy pinPolicy(uint8_t gpio);

/// Map capture channel index (0..7) to RP2350 GPIO, or 0xFF if invalid.
uint8_t captureChannelGpio(uint8_t chan);

/// Bitmask of the RP2350 quadrature GPIO pair for TargetId::MainS3 (0) or TargetId::H723 (2), or 0 if invalid.
uint32_t quadTargetPinMask(uint8_t target_id);

/// Track active peripheral ownership of fixture GPIOs to reject conflicting commands with ERR_BUSY
/// and unsafe pin writes with ERR_BAD_ARG inside the fixture firmware itself.
class PinGuard {
public:
    void reset();

    Status checkGpioConfig(uint8_t gpio, GpioMode mode) const;
    void applyGpioConfig(uint8_t gpio, GpioMode mode);

    Status checkGpioReadMask(uint32_t pin_mask) const;
    Status checkGpioWrite(uint8_t gpio) const;

    Status checkCaptureStart(uint8_t chan_mask) const;
    void setCaptureMask(uint8_t chan_mask);

    Status checkQuadStart(uint8_t target_id = 0) const;
    void setQuadActive(bool active, uint8_t target_id = 0);

    Status checkSelfQualStart() const;
    void setSelfQualActive(bool active);

    uint32_t gpioOutputMask() const { return m_gpio_out_mask; }
    uint8_t captureMask() const { return m_capture_mask; }
    bool quadActive() const { return m_quad_active; }
    uint8_t quadTarget() const { return m_quad_target; }
    bool selfQualActive() const { return m_self_qual_active; }
    void releaseAllGpioOutputs() { m_gpio_out_mask = 0; }

private:
    bool isPinBusyByNonGpio(uint8_t gpio) const;

    uint32_t m_gpio_out_mask = 0;
    uint8_t m_capture_mask = 0;
    bool m_quad_active = false;
    uint8_t m_quad_target = 0;
    bool m_self_qual_active = false;
};

} // namespace drivelink::fixture
