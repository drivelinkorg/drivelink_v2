#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace drivelink::fixture {

inline constexpr uint16_t kProtocolVersion = 4;
inline constexpr size_t kFrameHeaderLen = 4; // msg_type(1) + seq(2) + flags(1)
inline constexpr size_t kFrameCrcLen = 2;
inline constexpr size_t kMaxPayload = 512;
inline constexpr size_t kMaxFrameBytes = kFrameHeaderLen + kMaxPayload + kFrameCrcLen; // 518
inline constexpr size_t kMaxCobsFrameBytes = kMaxFrameBytes + (kMaxFrameBytes / 254U) + 1U; // 521
inline constexpr size_t kMaxWirePacketBytes = kMaxCobsFrameBytes + 1U; // 522 (+ trailing 0x00)

inline constexpr uint32_t kCaptureCyclesPerTick = 5U; // 30.0 MHz @ 150 MHz sys_clk (33.33 ns/tick)
inline constexpr size_t kMaxCaptureChannels = 8;
inline constexpr size_t kMaxActiveCaptureChannels = 4;
inline constexpr size_t kMaxBulkEdgeWords = 120; // 16 + 120*4 = 496 B <= 512 B

inline constexpr size_t kBoardIdLen = 8;
inline constexpr size_t kMaxFwVersionLen = 64;
inline constexpr size_t kMaxChannels = 32;
inline constexpr size_t kMaxPwmQualChecks = 4;
inline constexpr size_t kMaxQuadQualChecks = 4;

inline constexpr uint32_t kRebootToBootselMagic = 0xB0075E11U;
inline constexpr uint16_t kMaxResetPulseMs = 5000U;
inline constexpr uint16_t kMaxBootHoldMs = 5000U;
inline constexpr uint32_t kMinQuadEdgeHz = 1U;
inline constexpr uint32_t kMaxQuadEdgeHz = 1000000U;
inline constexpr uint32_t kMinGlitchWidthNs = 20U;
inline constexpr uint32_t kMaxGlitchWidthNs = 50000U;
inline constexpr uint32_t kMinGlitchGapNs = 100U;
inline constexpr uint32_t kMaxGlitchGapNs = 10000000U;
inline constexpr uint16_t kMaxGlitchCount = 10000U;

enum class MsgType : uint8_t {
    HelloReq = 0x01,
    ResetTargetReq = 0x02,
    SelfQualReq = 0x03,
    RebootToBootselReq = 0x04,
    GetClockReq = 0x05,
    GpioConfigReq = 0x06,
    GpioReadReq = 0x07,
    GpioWriteReq = 0x08,
    QuadStartReq = 0x09,
    QuadStopReq = 0x0A,
    QuadStatusReq = 0x0B,
    QuadGlitchReq = 0x0C,
    CaptureStartReq = 0x0D,
    CaptureStopReq = 0x0E,
    CaptureReadReq = 0x0F,

    HelloRsp = 0x41,
    ResetTargetRsp = 0x42,
    SelfQualRsp = 0x43,
    RebootToBootselRsp = 0x44,
    GetClockRsp = 0x45,
    GpioConfigRsp = 0x46,
    GpioReadRsp = 0x47,
    GpioWriteRsp = 0x48,
    QuadStartRsp = 0x49,
    QuadStopRsp = 0x4A,
    QuadStatusRsp = 0x4B,
    QuadGlitchRsp = 0x4C,
    CaptureStartRsp = 0x4D,
    CaptureStopRsp = 0x4E,
    CaptureReadRsp = 0x4F,

    BulkEdgeStream = 0x81,
    BulkBusTap = 0x82,
};

constexpr bool isControlRequest(uint8_t type) { return type >= 0x01 && type <= 0x3F; }
constexpr bool isControlResponse(uint8_t type) { return type >= 0x40 && type <= 0x7F; }
constexpr bool isBulkStream(uint8_t type) { return type >= 0x80 && type <= 0xBF; }
constexpr uint8_t responseType(uint8_t request_type) { return static_cast<uint8_t>(request_type | 0x40U); }

enum class [[nodiscard]] Status : uint8_t {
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
    CapCapture = 1U << 3,
    CapGpio = 1U << 4,
    CapQuadrature = 1U << 5,
    CapClock = 1U << 6,
    CapH723Reset = 1U << 7,
    CapH723Signals = 1U << 8,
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
    H723 = 2,
    TargetCount = 3,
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
    H723Nrst = 18,
    H723Led = 19,
    H723PwmCap = 20,
    H723DirCap = 21,
    H723ServoCap = 22,
    H723PwmBCap = 23,
    H723QuadA = 24,
    H723QuadB = 25,
};

enum class ChannelKind : uint8_t {
    SelfQualTx = 1,
    SelfQualRx = 2,
    ResetOd = 3,
    CaptureIn = 4,
    QuadOut = 5,
    I2cTarget = 6,
    Uart = 7,
    SenseIn = 8,
};

enum class GpioMode : uint8_t {
    InputHiZ = 0,
    InputPullUp = 1,
    InputPullDown = 2,
    Output = 3,
};

enum CaptureFlag : uint8_t {
    CaptureFlagStreamBulk = 1U << 0,
};

enum BulkEdgeFlag : uint8_t {
    BulkEdgeFinalFlush = 1U << 0,
};

// Payload structs. The members are in wire order, and payload.hpp sends them in that order:
// moving one changes the protocol (test_codec.cpp pins the bytes).

/// The payload of a request that carries none.
struct EmptyRequest {};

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
    uint32_t capture_tick_hz = 0;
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
    uint8_t handoff_ok = 0;
    uint32_t clk_window_us = 0;
    uint32_t clk_measured_ticks = 0;
    uint32_t clk_expected_ticks = 0;
    uint8_t clk_pass = 0;
    uint32_t quad_tx_underruns = 0;
    uint8_t pwm_count = 0;
    std::array<PwmQualResult, kMaxPwmQualChecks> pwm{};
    uint8_t quad_count = 0;
    std::array<QuadQualResult, kMaxQuadQualChecks> quad{};
};

struct RebootToBootselRequest {
    uint32_t magic = 0;
};

struct GetClockResponse {
    Status status = Status::Ok;
    uint64_t uptime_us = 0;
    uint32_t sys_clk_hz = 0;
};

struct GpioConfigRequest {
    uint8_t pin = 0;
    GpioMode mode = GpioMode::InputHiZ;
    uint8_t initial_level = 0;
};

struct GpioConfigResponse {
    Status status = Status::Ok;
    uint8_t pin = 0;
    GpioMode mode = GpioMode::InputHiZ;
    uint8_t level = 0;
};

struct GpioReadRequest {
    uint32_t pin_mask = 0;
};

struct GpioReadResponse {
    Status status = Status::Ok;
    uint32_t levels_mask = 0;
    uint64_t uptime_us = 0;
};

struct GpioWriteRequest {
    uint8_t pin = 0;
    uint8_t level = 0;
};

struct GpioWriteResponse {
    Status status = Status::Ok;
    uint8_t pin = 0;
    uint8_t level = 0;
    uint64_t uptime_us = 0;
};

struct QuadStartRequest {
    uint32_t edge_hz = 0;
    int8_t dir = 1;
    uint32_t edge_count = 0;
    uint32_t glitch_width_ns = 0;
    uint32_t glitch_every_n = 0;
    uint8_t glitch_chan_mask = 0;
    uint8_t target_id = 0;
};

struct QuadStartResponse {
    Status status = Status::Ok;
    uint32_t actual_edge_hz = 0;
    uint32_t actual_glitch_ns = 0;
    uint64_t start_uptime_us = 0;
};

struct QuadStopResponse {
    Status status = Status::Ok;
    uint64_t edges_emitted = 0;
    uint32_t glitches_emitted = 0;
    uint32_t tx_underrun_count = 0;
};

struct QuadStatusResponse {
    Status status = Status::Ok;
    uint8_t active = 0;
    uint64_t edges_emitted = 0;
    uint32_t glitches_emitted = 0;
    uint32_t tx_underrun_count = 0;
};

struct QuadGlitchRequest {
    uint8_t chan_mask = 0;
    uint32_t width_ns = 0;
    uint32_t gap_ns = 0;
    uint16_t count = 0;
    uint8_t target_id = 0;
};

struct QuadGlitchResponse {
    Status status = Status::Ok;
    uint32_t actual_width_ns = 0;
    uint16_t emitted = 0;
    uint32_t tx_underrun_count = 0;
};

struct CaptureStartRequest {
    uint8_t chan_mask = 0;
    uint8_t flags = 0;
};

struct CaptureStartResponse {
    Status status = Status::Ok;
    uint8_t active_mask = 0;
    uint64_t start_uptime_us = 0;
    uint8_t initial_levels = 0;
};

struct ChannelSummary {
    uint8_t chan = 0;
    uint8_t initial_level = 0;
    uint8_t final_level = 0;
    uint32_t overflow_count = 0;
    uint32_t edges = 0;
    uint32_t cycles = 0;
    uint32_t min_period_ticks = 0;
    uint32_t max_period_ticks = 0;
    uint64_t period_sum_ticks = 0;
    uint32_t min_high_ticks = 0;
    uint32_t max_high_ticks = 0;
    uint64_t high_sum_ticks = 0;
};

struct CaptureStopResponse {
    Status status = Status::Ok;
    uint64_t stop_uptime_us = 0;
    uint8_t count = 0;
    std::array<ChannelSummary, kMaxActiveCaptureChannels> channels{};
};

struct CaptureReadRequest {
    uint8_t chan_mask = 0;
    uint8_t reset_summary = 0;
};

struct CaptureReadResponse {
    Status status = Status::Ok;
    uint64_t uptime_us = 0;
    uint8_t count = 0;
    std::array<ChannelSummary, kMaxActiveCaptureChannels> channels{};
};

struct BulkEdgeStreamPacket {
    uint8_t chan = 0;
    uint8_t flags = 0;
    uint32_t dropped = 0;
    uint16_t count = 0;
    uint64_t base_tick = 0;
    std::array<uint32_t, kMaxBulkEdgeWords> raw_words{};
};

} // namespace drivelink::fixture
