#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace drivelink::fixture {

inline constexpr uint16_t kProtocolVersion = 1;
inline constexpr size_t kFrameHeaderLen = 4; // msg_type(1) + seq(2) + flags(1)
inline constexpr size_t kFrameCrcLen = 2;
inline constexpr size_t kMaxPayload = 512;
inline constexpr size_t kMaxFrameBytes = kFrameHeaderLen + kMaxPayload + kFrameCrcLen; // 518
inline constexpr size_t kMaxCobsFrameBytes = kMaxFrameBytes + (kMaxFrameBytes / 254U) + 1U; // 521
inline constexpr size_t kMaxWirePacketBytes = kMaxCobsFrameBytes + 1U; // 522 (+ trailing 0x00)

inline constexpr size_t kBoardIdLen = 8;
inline constexpr size_t kMaxFwVersionLen = 64;
inline constexpr size_t kMaxChannels = 32;
inline constexpr size_t kMaxPwmQualChecks = 4;
inline constexpr size_t kMaxQuadQualChecks = 4;

inline constexpr uint32_t kRebootToBootselMagic = 0xB0075E11U;
inline constexpr uint16_t kMaxResetPulseMs = 5000U;
inline constexpr uint16_t kMaxBootHoldMs = 5000U;

enum class MsgType : uint8_t {
    HelloReq = 0x01,
    ResetTargetReq = 0x02,
    SelfQualReq = 0x03,
    RebootToBootselReq = 0x04,

    HelloRsp = 0x41,
    ResetTargetRsp = 0x42,
    SelfQualRsp = 0x43,
    RebootToBootselRsp = 0x44,

    BulkEdgeStream = 0x81,
    BulkBusTap = 0x82,
};

constexpr bool isControlRequest(uint8_t type) { return type >= 0x01 && type <= 0x3F; }
constexpr bool isControlResponse(uint8_t type) { return type >= 0x40 && type <= 0x7F; }
constexpr bool isBulkStream(uint8_t type) { return type >= 0x80 && type <= 0xBF; }

enum class Status : uint8_t {
    Ok = 0,
    ErrUnknownOp = 1,
    ErrBadLen = 2,
    ErrBadArg = 3,
    ErrBusy = 4,
    ErrUnsupported = 5,
    ErrQualFailed = 6,
};

enum Capability : uint32_t {
    CapResetLines = 1U << 0,
    CapSelfQual = 1U << 1,
    CapRebootBootsel = 1U << 2,
};

enum class ResetAction : uint8_t {
    Release = 0,
    PulseReset = 1,
    EnterBootloader = 2,
    HoldReset = 3,
};

enum class TargetId : uint8_t {
    MainS3 = 0,
    AuxS3 = 1,
    TargetCount = 2,
};

enum class ChannelRole : uint8_t {
    LoopTx0 = 1,
    LoopTx1 = 2,
    LoopRx0 = 3,
    LoopRx1 = 4,
    MainEn = 5,
    MainBoot = 6,
    AuxEn = 7,
    AuxBoot = 8,
    PwmCap = 9,
    DirCap = 10,
    ServoCap = 11,
    QuadA = 12,
    QuadB = 13,
    ImuSda = 14,
    ImuScl = 15,
    UartTx = 16,
    UartRx = 17,
};

enum class ChannelKind : uint8_t {
    SelfQualTx = 1,
    SelfQualRx = 2,
    ResetOd = 3,
    CaptureIn = 4,
    QuadOut = 5,
    I2cTarget = 6,
    Uart = 7,
};

struct ChannelEntry {
    uint8_t role_id = 0;
    uint8_t kind = 0;
    uint8_t pin_a = 0xFF;
    uint8_t pin_b = 0xFF;
};

struct HelloResponse {
    Status status = Status::Ok;
    uint16_t proto_ver = kProtocolVersion;
    uint32_t sys_clk_hz = 0;
    uint32_t capabilities = 0;
    std::array<uint8_t, kBoardIdLen> board_id{};
    uint8_t fw_ver_len = 0;
    std::array<char, kMaxFwVersionLen> fw_ver{};
    uint8_t channel_count = 0;
    std::array<ChannelEntry, kMaxChannels> channels{};
};

struct ResetTargetRequest {
    uint8_t target_id = 0;
    ResetAction action = ResetAction::Release;
    uint16_t pulse_ms = 50;
    uint16_t boot_hold_ms = 100;
};

struct ResetTargetResponse {
    Status status = Status::Ok;
    uint8_t target_id = 0;
    uint8_t lines_state = 0;
};

struct PwmQualResult {
    uint32_t target_hz = 0;
    uint32_t target_duty_ppm = 0;
    uint32_t measured_period_ticks = 0;
    uint32_t measured_high_ticks = 0;
    uint32_t edges = 0;
    uint8_t pass = 0;
};

struct QuadQualResult {
    uint32_t target_edge_hz = 0;
    uint32_t measured_edges = 0;
    uint32_t period_ticks = 0;
    uint32_t phase_ticks = 0;
    int8_t direction = 0;
    uint8_t pass = 0;
};

struct SelfQualResponse {
    Status status = Status::Ok;
    uint8_t overall_pass = 0;
    uint8_t pwm_count = 0;
    std::array<PwmQualResult, kMaxPwmQualChecks> pwm{};
    uint8_t quad_count = 0;
    std::array<QuadQualResult, kMaxQuadQualChecks> quad{};
};

} // namespace drivelink::fixture
