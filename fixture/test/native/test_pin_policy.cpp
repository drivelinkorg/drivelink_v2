#include "doctest.h"

#include "drivelink/fixture/pin_policy.hpp"

using namespace drivelink::fixture;

TEST_CASE("fixture firmware pin safety policy classification")
{
    // Capture inputs (including S3 PWM/DIR/SERVO on GP6..8 and self-qual RX on GP2..3) and the
    // H723 LED sense on GP26 (Fixture Protocol v3) are ReadOnly.
    for (uint8_t pin : {2U, 3U, 6U, 7U, 8U, 26U}) {
        CHECK(pinPolicy(pin) == PinPolicy::ReadOnly);
    }
    // Open-drain reset lines, including the H723 NRST on GP22 (v3), are ResetOnly.
    for (uint8_t pin : {18U, 19U, 20U, 21U, 22U}) {
        CHECK(pinPolicy(pin) == PinPolicy::ResetOnly);
    }
    // Quadrature outputs, self-qual TX, and spare pins are ReadWrite.
    for (uint8_t pin : {0U, 1U, 4U, 5U, 9U, 10U, 11U, 14U, 15U, 27U, 28U}) {
        CHECK(pinPolicy(pin) == PinPolicy::ReadWrite);
    }
    // D2/D3 bus pins, onboard LED GP25, and nonexistent/invalid pins are Reserved.
    for (uint8_t pin : {12U, 13U, 16U, 17U, 23U, 24U, 25U, 29U, 40U}) {
        CHECK(pinPolicy(pin) == PinPolicy::Reserved);
    }
}

TEST_CASE("fixture PinGuard enforces ReadOnly, ResetOnly, and busy ownership")
{
    PinGuard guard;
    guard.reset();

    // Never allow output config or write on ReadOnly capture pins (GP6-8) or ResetOnly (GP18-21).
    CHECK(guard.checkGpioConfig(6, GpioMode::Output) == Status::ErrBadArg);
    CHECK(guard.checkGpioConfig(7, GpioMode::Output) == Status::ErrBadArg);
    CHECK(guard.checkGpioConfig(8, GpioMode::Output) == Status::ErrBadArg);
    CHECK(guard.checkGpioConfig(18, GpioMode::InputHiZ) == Status::ErrBadArg);
    CHECK(guard.checkGpioConfig(19, GpioMode::Output) == Status::ErrBadArg);
    CHECK(guard.checkGpioWrite(6) == Status::ErrBadArg);
    CHECK(guard.checkGpioWrite(18) == Status::ErrBadArg);
    CHECK(guard.checkGpioWrite(25) == Status::ErrBadArg);
    // The H723 NRST (GP22) is never a GPIO; the H723 LED sense (GP26) is read-only.
    CHECK(guard.checkGpioConfig(22, GpioMode::InputHiZ) == Status::ErrBadArg);
    CHECK(guard.checkGpioReadMask(1U << 22U) == Status::ErrBadArg);
    CHECK(guard.checkGpioConfig(26, GpioMode::Output) == Status::ErrBadArg);
    CHECK(guard.checkGpioConfig(26, GpioMode::InputHiZ) == Status::Ok);
    CHECK(guard.checkGpioReadMask(1U << 26U) == Status::Ok);
    CHECK(guard.checkGpioWrite(26) == Status::ErrBadArg);

    // Input config and read on GP6-8 is allowed.
    CHECK(guard.checkGpioConfig(6, GpioMode::InputHiZ) == Status::Ok);
    CHECK(guard.checkGpioReadMask((1U << 6U) | (1U << 7U) | (1U << 8U)) == Status::Ok);
    CHECK(guard.checkGpioReadMask(1U << 18U) == Status::ErrBadArg);
    CHECK(guard.checkGpioReadMask(0U) == Status::ErrBadArg);

    // ReadWrite pin must be configured as Output before write succeeds.
    CHECK(guard.checkGpioWrite(9) == Status::ErrBadArg);
    CHECK(guard.checkGpioConfig(9, GpioMode::Output) == Status::Ok);
    guard.applyGpioConfig(9, GpioMode::Output);
    CHECK(guard.checkGpioWrite(9) == Status::Ok);

    // Quadrature start refuses while GP9 is held as GPIO output.
    CHECK(guard.checkQuadStart() == Status::ErrBusy);

    guard.applyGpioConfig(9, GpioMode::InputHiZ);
    CHECK(guard.checkQuadStart() == Status::Ok);
    guard.setQuadActive(true);
    CHECK(guard.checkGpioConfig(9, GpioMode::Output) == Status::ErrBusy);
    CHECK(guard.checkGpioConfig(10, GpioMode::InputHiZ) == Status::ErrBusy);
    CHECK(guard.checkSelfQualStart() == Status::ErrBusy);
    guard.setQuadActive(false);

    // Capture ownership blocks GPIO config on active capture pin and blocks SelfQual.
    CHECK(guard.checkCaptureStart(0x01U) == Status::Ok);
    guard.setCaptureMask(0x01U);
    CHECK(guard.checkGpioConfig(6, GpioMode::InputHiZ) == Status::ErrBusy);
    CHECK(guard.checkSelfQualStart() == Status::ErrBusy);
    guard.setCaptureMask(0U);
    CHECK(guard.checkSelfQualStart() == Status::Ok);
}
