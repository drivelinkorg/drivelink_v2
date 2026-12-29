#include "drivelink/fixture/pin_policy.hpp"

#include <array>

namespace drivelink::fixture {
namespace {

constexpr std::array<uint8_t, kMaxCaptureChannels> kCaptureGpios = {{6U, 7U, 8U, 2U, 4U, 5U, 11U, 27U}};

} // namespace

PinPolicy pinPolicy(uint8_t gpio)
{
    // GP28 is for the F411's NRST, wired before a reset target uses it (hw_tests/D-89).
    if (gpio >= 28U || gpio == 23U || gpio == 24U || gpio == 25U ||
        gpio == 12U || gpio == 13U || gpio == 16U || gpio == 17U) {
        return PinPolicy::Reserved;
    }
    if (gpio >= 18U && gpio <= 22U) {
        return PinPolicy::ResetOnly;
    }
    if (gpio == 2U || gpio == 3U || gpio == 4U || gpio == 5U || gpio == 6U ||
        gpio == 7U || gpio == 8U || gpio == 11U || gpio == 26U || gpio == 27U) {
        return PinPolicy::ReadOnly;
    }
    return PinPolicy::ReadWrite;
}

uint8_t captureChannelGpio(uint8_t chan)
{
    if (chan >= kCaptureGpios.size()) {
        return 0xFFU;
    }
    return kCaptureGpios[chan];
}

uint32_t quadTargetPinMask(uint8_t target_id)
{
    if (target_id == static_cast<uint8_t>(TargetId::MainS3)) {
        return (1U << 9U) | (1U << 10U);
    }
    if (target_id == static_cast<uint8_t>(TargetId::H723)) {
        return (1U << 14U) | (1U << 15U);
    }
    return 0U;
}

void PinGuard::reset()
{
    m_gpio_out_mask = 0;
    m_capture_mask = 0;
    m_quad_active = false;
    m_quad_target = 0;
    m_self_qual_active = false;
}

bool PinGuard::isPinBusyByNonGpio(uint8_t gpio) const
{
    if (m_self_qual_active && gpio <= 3U) {
        return true;
    }
    if (m_quad_active && gpio < 32U && (quadTargetPinMask(m_quad_target) & (1U << gpio)) != 0U) {
        return true;
    }
    for (uint8_t ch = 0; ch < kMaxCaptureChannels; ++ch) {
        if ((m_capture_mask & (1U << ch)) != 0U && captureChannelGpio(ch) == gpio) {
            return true;
        }
    }
    return false;
}

Status PinGuard::checkGpioConfig(uint8_t gpio, GpioMode mode) const
{
    const PinPolicy policy = pinPolicy(gpio);
    if (policy == PinPolicy::Reserved || policy == PinPolicy::ResetOnly) {
        return Status::ErrBadArg;
    }
    if (static_cast<uint8_t>(mode) > static_cast<uint8_t>(GpioMode::Output)) {
        return Status::ErrBadArg;
    }
    if (policy == PinPolicy::ReadOnly && mode == GpioMode::Output) {
        return Status::ErrBadArg;
    }
    if (isPinBusyByNonGpio(gpio)) {
        return Status::ErrBusy;
    }
    return Status::Ok;
}

void PinGuard::applyGpioConfig(uint8_t gpio, GpioMode mode)
{
    if (gpio >= 32U) {
        return;
    }
    if (mode == GpioMode::Output) {
        m_gpio_out_mask |= (1U << gpio);
    } else {
        m_gpio_out_mask &= ~(1U << gpio);
    }
}

Status PinGuard::checkGpioReadMask(uint32_t pin_mask) const
{
    if (pin_mask == 0U) {
        return Status::ErrBadArg;
    }
    for (uint8_t gpio = 0; gpio < 32U; ++gpio) {
        if ((pin_mask & (1U << gpio)) != 0U) {
            const PinPolicy policy = pinPolicy(gpio);
            if (policy == PinPolicy::Reserved || policy == PinPolicy::ResetOnly) {
                return Status::ErrBadArg;
            }
        }
    }
    return Status::Ok;
}

Status PinGuard::checkGpioWrite(uint8_t gpio) const
{
    const PinPolicy policy = pinPolicy(gpio);
    if (policy != PinPolicy::ReadWrite) {
        return Status::ErrBadArg;
    }
    if (isPinBusyByNonGpio(gpio)) {
        return Status::ErrBusy;
    }
    if ((m_gpio_out_mask & (1U << gpio)) == 0U) {
        return Status::ErrBadArg;
    }
    return Status::Ok;
}

Status PinGuard::checkCaptureStart(uint8_t chan_mask) const
{
    const uint8_t s3_mask = chan_mask & 0x0FU;
    const uint8_t h723_mask = chan_mask & 0xF0U;
    if (chan_mask == 0U || (s3_mask != 0U && h723_mask != 0U)) {
        return Status::ErrBadArg;
    }
    if (m_self_qual_active || m_capture_mask != 0U) {
        return Status::ErrBusy;
    }
    return Status::Ok;
}

void PinGuard::setCaptureMask(uint8_t chan_mask)
{
    m_capture_mask = chan_mask;
}

Status PinGuard::checkQuadStart(uint8_t target_id) const
{
    const uint32_t pair_mask = quadTargetPinMask(target_id);
    if (pair_mask == 0U) {
        return Status::ErrBadArg;
    }
    if (m_self_qual_active || m_quad_active) {
        return Status::ErrBusy;
    }
    if ((m_gpio_out_mask & pair_mask) != 0U) {
        return Status::ErrBusy;
    }
    return Status::Ok;
}

void PinGuard::setQuadActive(bool active, uint8_t target_id)
{
    m_quad_active = active;
    m_quad_target = active ? target_id : 0U;
}

Status PinGuard::checkSelfQualStart() const
{
    if (m_self_qual_active || m_capture_mask != 0U || m_quad_active) {
        return Status::ErrBusy;
    }
    // Loop pins GP0/GP1 must not be held as manual GPIO outputs.
    if ((m_gpio_out_mask & ((1U << 0U) | (1U << 1U))) != 0U) {
        return Status::ErrBusy;
    }
    return Status::Ok;
}

void PinGuard::setSelfQualActive(bool active)
{
    m_self_qual_active = active;
}

} // namespace drivelink::fixture
