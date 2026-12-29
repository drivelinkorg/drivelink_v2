#include "doctest.h"

#include <initializer_list>

#include "drivelink/fixture/pin_policy.hpp"

using namespace drivelink::fixture;

TEST_CASE("fixture firmware pin safety policy classification")
{
    // Capture inputs (S3 GP6..8, H723 GP4/5/11/27, self-qual RX on GP2..3, and
    // H723 LED sense on GP26) are ReadOnly.
    for (uint8_t pin : std::initializer_list<uint8_t>{2U, 3U, 4U, 5U, 6U, 7U, 8U, 11U, 26U, 27U}) {
        CHECK(pinPolicy(pin) == PinPolicy::ReadOnly);
    }
    // Open-drain reset lines, including the H723 NRST on GP22 (v3), are ResetOnly.
    for (uint8_t pin : std::initializer_list<uint8_t>{18U, 19U, 20U, 21U, 22U}) {
        CHECK(pinPolicy(pin) == PinPolicy::ResetOnly);
    }
    // Quadrature outputs (S3 GP9/10, H723 GP14/15) and self-qual TX (GP0/1) are ReadWrite.
    for (uint8_t pin : std::initializer_list<uint8_t>{0U, 1U, 9U, 10U, 14U, 15U}) {
        CHECK(pinPolicy(pin) == PinPolicy::ReadWrite);
    }
    // D2/D3 bus pins, onboard LED GP25, GP28 for the F411 NRST, and nonexistent/invalid pins are Reserved.
    for (uint8_t pin : std::initializer_list<uint8_t>{12U, 13U, 16U, 17U, 23U, 24U, 25U, 28U, 29U, 40U}) {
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
    // The line to the F411 NRST (GP28) takes no command at all, in any mode.
    for (uint8_t mode = 0; mode <= static_cast<uint8_t>(GpioMode::Output); ++mode) {
        CHECK(guard.checkGpioConfig(28, static_cast<GpioMode>(mode)) == Status::ErrBadArg);
    }
    CHECK(guard.checkGpioReadMask(1U << 28U) == Status::ErrBadArg);
    CHECK(guard.checkGpioReadMask((1U << 28U) | (1U << 9U)) == Status::ErrBadArg);
    CHECK(guard.checkGpioWrite(28) == Status::ErrBadArg);
    // The H723 NRST (GP22) is never a GPIO; the H723 LED sense (GP26) is read-only.
    CHECK(guard.checkGpioConfig(22, GpioMode::InputHiZ) == Status::ErrBadArg);
    CHECK(guard.checkGpioReadMask(1U << 22U) == Status::ErrBadArg);
    CHECK(guard.checkGpioConfig(26, GpioMode::Output) == Status::ErrBadArg);
    CHECK(guard.checkGpioConfig(26, GpioMode::InputHiZ) == Status::Ok);
    CHECK(guard.checkGpioReadMask(1U << 26U) == Status::Ok);
    CHECK(guard.checkGpioWrite(26) == Status::ErrBadArg);

    // H723 capture pins (GP4, GP5, GP11, GP27) reject GPIO output config/write.
    for (uint8_t pin : std::initializer_list<uint8_t>{4U, 5U, 11U, 27U}) {
        CHECK(guard.checkGpioConfig(pin, GpioMode::Output) == Status::ErrBadArg);
        CHECK(guard.checkGpioConfig(pin, GpioMode::InputHiZ) == Status::Ok);
        CHECK(guard.checkGpioWrite(pin) == Status::ErrBadArg);
    }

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

    // Quadrature start rejects invalid targets (AuxS3=1, 3+) and refuses busy GPIO output.
    CHECK(guard.checkQuadStart(static_cast<uint8_t>(TargetId::AuxS3)) == Status::ErrBadArg);
    CHECK(guard.checkQuadStart(3U) == Status::ErrBadArg);
    CHECK(guard.checkQuadStart(static_cast<uint8_t>(TargetId::MainS3)) == Status::ErrBusy);
    CHECK(guard.checkQuadStart(static_cast<uint8_t>(TargetId::H723)) == Status::Ok);

    guard.applyGpioConfig(9, GpioMode::InputHiZ);
    CHECK(guard.checkQuadStart(static_cast<uint8_t>(TargetId::MainS3)) == Status::Ok);
    guard.setQuadActive(true, static_cast<uint8_t>(TargetId::MainS3));
    CHECK(guard.checkGpioConfig(9, GpioMode::Output) == Status::ErrBusy);
    CHECK(guard.checkGpioConfig(10, GpioMode::InputHiZ) == Status::ErrBusy);
    CHECK(guard.checkGpioConfig(14, GpioMode::Output) == Status::Ok);
    CHECK(guard.checkSelfQualStart() == Status::ErrBusy);
    guard.setQuadActive(false);

    // H723 quadrature start (target_id = 2 -> GP14/15).
    CHECK(guard.checkGpioConfig(14, GpioMode::Output) == Status::Ok);
    guard.applyGpioConfig(14, GpioMode::Output);
    CHECK(guard.checkQuadStart(static_cast<uint8_t>(TargetId::H723)) == Status::ErrBusy);
    guard.applyGpioConfig(14, GpioMode::InputHiZ);
    CHECK(guard.checkQuadStart(static_cast<uint8_t>(TargetId::H723)) == Status::Ok);
    guard.setQuadActive(true, static_cast<uint8_t>(TargetId::H723));
    CHECK(guard.checkGpioConfig(14, GpioMode::InputHiZ) == Status::ErrBusy);
    CHECK(guard.checkGpioConfig(15, GpioMode::Output) == Status::ErrBusy);
    CHECK(guard.checkGpioConfig(9, GpioMode::Output) == Status::Ok);
    guard.setQuadActive(false);

    // Capture ownership blocks GPIO config on active capture pin, rejects mixed banks, and blocks SelfQual.
    CHECK(guard.checkCaptureStart(0x00U) == Status::ErrBadArg);
    CHECK(guard.checkCaptureStart(0x11U) == Status::ErrBadArg);
    CHECK(guard.checkCaptureStart(0x01U) == Status::Ok);
    guard.setCaptureMask(0x01U);
    CHECK(guard.checkGpioConfig(6, GpioMode::InputHiZ) == Status::ErrBusy);
    CHECK(guard.checkSelfQualStart() == Status::ErrBusy);
    guard.setCaptureMask(0U);
    CHECK(guard.checkCaptureStart(0xF0U) == Status::Ok);
    guard.setCaptureMask(0xF0U);
    CHECK(guard.checkGpioConfig(4, GpioMode::InputHiZ) == Status::ErrBusy);
    CHECK(guard.checkGpioConfig(27, GpioMode::InputHiZ) == Status::ErrBusy);
    CHECK(guard.checkGpioConfig(6, GpioMode::InputHiZ) == Status::Ok);
    guard.setCaptureMask(0U);
    CHECK(guard.checkSelfQualStart() == Status::Ok);
}
