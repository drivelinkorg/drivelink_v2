#pragma once

#include "drivelink/fixture/protocol.hpp"

#include <array>
#include <cstdint>

namespace drivelink::fixture::pins {

// Self-qualification loop pairs (GP0 -> 330R -> GP2, GP1 -> 330R -> GP3).
inline constexpr uint8_t kLoopTx0 = 0;
inline constexpr uint8_t kLoopTx1 = 1;
inline constexpr uint8_t kLoopRx0 = 2;
inline constexpr uint8_t kLoopRx1 = 3;

// Harness v1 signal channels (wired in Phase C2b / D).
inline constexpr uint8_t kPwmCap = 6;
inline constexpr uint8_t kDirCap = 7;
inline constexpr uint8_t kServoCap = 8;
inline constexpr uint8_t kQuadA = 9;
inline constexpr uint8_t kQuadB = 10;
inline constexpr uint8_t kI2cSda = 12;
inline constexpr uint8_t kI2cScl = 13;
inline constexpr uint8_t kUartTx = 16;
inline constexpr uint8_t kUartRx = 17;

// Open-drain reset and boot lines (target 0 wired in C1; target 1 in E / optional C2).
inline constexpr uint8_t kMainEn = 18;
inline constexpr uint8_t kMainBoot = 19;
inline constexpr uint8_t kAuxEn = 20;
inline constexpr uint8_t kAuxBoot = 21;

// WeAct MiniSTM32H723 (M9c, multi_controller/D-149): NRST open-drain (RESET_TARGET target 2, no boot line)
// and the loader/app LED on PE3, read through 330R. The bench adds a 4.7-10k NRST pull-up
// to the WeAct 3V3 (multi_controller/D-151).
inline constexpr uint8_t kH723Nrst = 22;
inline constexpr uint8_t kH723Led = 26;

// WeAct MiniSTM32H723 measured signal harness (M10b, multi_controller/D-160; 330R series resistors).
inline constexpr uint8_t kH723PwmCap = 4;
inline constexpr uint8_t kH723DirCap = 5;
inline constexpr uint8_t kH723ServoCap = 11;
inline constexpr uint8_t kH723PwmBCap = 27;
inline constexpr uint8_t kH723QuadA = 14;
inline constexpr uint8_t kH723QuadB = 15;

// The F411 aux's NRST: wired for hw_tests T11, which makes it a reset target. Reserved until then (hw_tests/D-89).
inline constexpr uint8_t kF411Nrst = 28;

inline constexpr uint8_t kLedPin = 25;

inline constexpr uint32_t kCapabilities =
    CapResetLines | CapSelfQual | CapRebootBootsel |
    CapCapture | CapGpio | CapQuadrature | CapClock |
    CapH723Reset | CapH723Signals;

constexpr ChannelEntry channel(ChannelRole role, ChannelKind kind, uint8_t pin_a, uint8_t pin_b = 0xFF)
{
    return {static_cast<uint8_t>(role), static_cast<uint8_t>(kind), pin_a, pin_b};
}

inline constexpr auto kChannelMap = [] {
    using enum ChannelRole;
    using enum ChannelKind;
    return std::array<ChannelEntry, 23>{{
        channel(LoopTx0, SelfQualTx, kLoopTx0),
        channel(LoopTx1, SelfQualTx, kLoopTx1),
        channel(LoopRx0, SelfQualRx, kLoopRx0),
        channel(LoopRx1, SelfQualRx, kLoopRx1),
        channel(MainEn, ResetOd, kMainEn),
        channel(MainBoot, ResetOd, kMainBoot),
        channel(AuxEn, ResetOd, kAuxEn),
        channel(AuxBoot, ResetOd, kAuxBoot),
        channel(PwmCap, CaptureIn, kPwmCap),
        channel(DirCap, CaptureIn, kDirCap),
        channel(ServoCap, CaptureIn, kServoCap),
        channel(QuadA, QuadOut, kQuadA, kQuadB),
        channel(ImuSda, I2cTarget, kI2cSda, kI2cScl),
        channel(UartTx, Uart, kUartTx, kUartRx),
        channel(UartRx, Uart, kUartRx, kUartTx),
        channel(H723Nrst, ResetOd, kH723Nrst),
        channel(H723Led, SenseIn, kH723Led),
        channel(H723PwmCap, CaptureIn, kH723PwmCap),
        channel(H723DirCap, CaptureIn, kH723DirCap),
        channel(H723ServoCap, CaptureIn, kH723ServoCap),
        channel(H723PwmBCap, CaptureIn, kH723PwmBCap),
        channel(H723QuadA, QuadOut, kH723QuadA, kH723QuadB),
        channel(H723QuadB, QuadOut, kH723QuadB, kH723QuadA),
    }};
}();

} // namespace drivelink::fixture::pins
