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

// WeAct MiniSTM32H723 (M9c, D-149): NRST open-drain (RESET_TARGET target 2, no boot line)
// and the loader/app LED on PE3, read through 330R. The bench adds a 4.7-10k NRST pull-up
// to the WeAct 3V3 (D-151).
inline constexpr uint8_t kH723Nrst = 22;
inline constexpr uint8_t kH723Led = 26;

inline constexpr uint8_t kLedPin = 25;

inline constexpr uint32_t kCapabilities =
    CapResetLines | CapSelfQual | CapRebootBootsel |
    CapCapture | CapGpio | CapQuadrature | CapClock | CapH723Reset;

inline constexpr std::array<ChannelEntry, 17> kChannelMap = {{
    {static_cast<uint8_t>(ChannelRole::LoopTx0), static_cast<uint8_t>(ChannelKind::SelfQualTx), kLoopTx0, 0xFF},
    {static_cast<uint8_t>(ChannelRole::LoopTx1), static_cast<uint8_t>(ChannelKind::SelfQualTx), kLoopTx1, 0xFF},
    {static_cast<uint8_t>(ChannelRole::LoopRx0), static_cast<uint8_t>(ChannelKind::SelfQualRx), kLoopRx0, 0xFF},
    {static_cast<uint8_t>(ChannelRole::LoopRx1), static_cast<uint8_t>(ChannelKind::SelfQualRx), kLoopRx1, 0xFF},
    {static_cast<uint8_t>(ChannelRole::MainEn), static_cast<uint8_t>(ChannelKind::ResetOd), kMainEn, 0xFF},
    {static_cast<uint8_t>(ChannelRole::MainBoot), static_cast<uint8_t>(ChannelKind::ResetOd), kMainBoot, 0xFF},
    {static_cast<uint8_t>(ChannelRole::AuxEn), static_cast<uint8_t>(ChannelKind::ResetOd), kAuxEn, 0xFF},
    {static_cast<uint8_t>(ChannelRole::AuxBoot), static_cast<uint8_t>(ChannelKind::ResetOd), kAuxBoot, 0xFF},
    {static_cast<uint8_t>(ChannelRole::PwmCap), static_cast<uint8_t>(ChannelKind::CaptureIn), kPwmCap, 0xFF},
    {static_cast<uint8_t>(ChannelRole::DirCap), static_cast<uint8_t>(ChannelKind::CaptureIn), kDirCap, 0xFF},
    {static_cast<uint8_t>(ChannelRole::ServoCap), static_cast<uint8_t>(ChannelKind::CaptureIn), kServoCap, 0xFF},
    {static_cast<uint8_t>(ChannelRole::QuadA), static_cast<uint8_t>(ChannelKind::QuadOut), kQuadA, kQuadB},
    {static_cast<uint8_t>(ChannelRole::ImuSda), static_cast<uint8_t>(ChannelKind::I2cTarget), kI2cSda, kI2cScl},
    {static_cast<uint8_t>(ChannelRole::UartTx), static_cast<uint8_t>(ChannelKind::Uart), kUartTx, kUartRx},
    {static_cast<uint8_t>(ChannelRole::UartRx), static_cast<uint8_t>(ChannelKind::Uart), kUartRx, kUartTx},
    {static_cast<uint8_t>(ChannelRole::H723Nrst), static_cast<uint8_t>(ChannelKind::ResetOd), kH723Nrst, 0xFF},
    {static_cast<uint8_t>(ChannelRole::H723Led), static_cast<uint8_t>(ChannelKind::SenseIn), kH723Led, 0xFF},
}};

} // namespace drivelink::fixture::pins
