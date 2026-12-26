#include "doctest.h"

#include "drivelink/fixture/codec.hpp"
#include "drivelink/fixture/crc16.hpp"
#include "drivelink/fixture/payload.hpp"

#include <array>
#include <cstring>

using namespace drivelink::fixture;

namespace {

/// `msg` encodes to exactly `expected` (packed by hand from fixture/docs/protocol.md) and
/// `expected` decodes to the same fields. Any other length and a smaller buffer are refused.
/// Name every member in `msg`: the codec follows the struct, so without names two members of
/// one type could trade places here and on the wire alike. With them that doesn't compile.
template <class Msg, size_t N>
void checkWire(const Msg &msg, const uint8_t (&expected)[N])
{
    std::array<uint8_t, kMaxPayload> buf{};
    REQUIRE(encodePayload(msg, buf.data(), buf.size()) == N);
    CHECK(std::memcmp(buf.data(), expected, N) == 0);
    CHECK(encodePayload(msg, buf.data(), N) == N);
    CHECK(encodePayload(msg, buf.data(), N - 1U) == 0);
    CHECK(encodePayload(msg, nullptr, buf.size()) == 0);

    // The decoded message encodes to the same bytes again.
    Msg decoded{};
    REQUIRE(decodePayload(expected, N, decoded));
    std::array<uint8_t, kMaxPayload> again{};
    REQUIRE(encodePayload(decoded, again.data(), again.size()) == N);
    CHECK(std::memcmp(again.data(), expected, N) == 0);

    std::array<uint8_t, N + 1U> longer{};
    std::memcpy(longer.data(), expected, N);
    for (size_t len = 0; len <= longer.size(); ++len) {
        CAPTURE(len);
        CHECK(decodePayload(longer.data(), len, decoded) == (len == N));
    }
    CHECK_FALSE(decodePayload(nullptr, N, decoded));
}

/// The payload framed as `type` and `seq` is exactly the packet `expected`, and decodes back.
template <size_t N>
void checkFrame(MsgType type, uint16_t seq, const uint8_t *payload, size_t payload_len, const uint8_t (&expected)[N])
{
    std::array<uint8_t, kMaxWirePacketBytes> wire{};
    std::array<uint8_t, kMaxFrameBytes> scratch{};
    REQUIRE(encodeFrame(static_cast<uint8_t>(type), seq, 0, payload, payload_len, wire.data(), wire.size()) == N);
    CHECK(std::memcmp(wire.data(), expected, N) == 0);

    DecodedFrame frame{};
    REQUIRE(decodeFrame(wire.data(), N - 1U, scratch.data(), scratch.size(), frame));
    CHECK(frame.msg_type == static_cast<uint8_t>(type));
    CHECK(frame.seq == seq);
    CHECK(frame.flags == 0);
    REQUIRE(frame.payload_len == payload_len);
    CHECK((payload_len == 0 || std::memcmp(frame.payload, payload, payload_len) == 0));
}

/// One summary with a different value in every field, and its 47 bytes.
constexpr ChannelSummary kSummary{.chan = 5, .initial_level = 1, .final_level = 2, .overflow_count = 0x11121314U,
                                  .edges = 0x21222324U, .cycles = 0x31323334U, .min_period_ticks = 0x41424344U,
                                  .max_period_ticks = 0x51525354U, .period_sum_ticks = 0x6162636465666768ULL,
                                  .min_high_ticks = 0x71727374U, .max_high_ticks = 0x81828384U,
                                  .high_sum_ticks = 0x9192939495969798ULL};
#define SUMMARY_BYTES                                                                                     \
    0x05, 0x01, 0x02, 0x14, 0x13, 0x12, 0x11, 0x24, 0x23, 0x22, 0x21, 0x34, 0x33, 0x32, 0x31, 0x44,       \
        0x43, 0x42, 0x41, 0x54, 0x53, 0x52, 0x51, 0x68, 0x67, 0x66, 0x65, 0x64, 0x63, 0x62, 0x61, 0x74,   \
        0x73, 0x72, 0x71, 0x84, 0x83, 0x82, 0x81, 0x98, 0x97, 0x96, 0x95, 0x94, 0x93, 0x92, 0x91

} // namespace

TEST_CASE("fixture CRC-16/CCITT-FALSE check value")
{
    const char *check = "123456789";
    CHECK(crc16Ccitt(reinterpret_cast<const uint8_t *>(check), 9) == 0x29B1U);
    CHECK(crc16Ccitt(nullptr, 0) == 0xFFFFU);
}

TEST_CASE("fixture framing golden wire vectors match Python codec")
{
    SUBCASE("HELLO_REQ seq=0x1234")
    {
        checkFrame(MsgType::HelloReq, 0x1234U, nullptr, 0, {0x04, 0x01, 0x34, 0x12, 0x01, 0x02, 0x8E, 0x00});
    }

    SUBCASE("RESET_TARGET_REQ target=0 PulseReset pulse=50 boot_hold=100 seq=0x0005")
    {
        std::array<uint8_t, 6> payload{};
        REQUIRE(encodePayload(ResetTargetRequest{.target_id = 0, .action = ResetAction::PulseReset, .pulse_ms = 50,
                                                 .boot_hold_ms = 100},
                              payload.data(), payload.size()) ==
                payload.size());
        checkFrame(MsgType::ResetTargetReq, 0x0005U, payload.data(), payload.size(),
                   {0x03, 0x02, 0x05, 0x01, 0x01, 0x03, 0x01, 0x32, 0x02, 0x64, 0x03, 0x41, 0xE4, 0x00});
    }

    SUBCASE("CAPTURE_START_REQ chan_mask=0x07 flags=0x01 seq=0x0009")
    {
        // Raw: [0D, 09, 00, 00, 07, 01, crc_lo, crc_hi]
        std::array<uint8_t, 2> payload{};
        REQUIRE(encodePayload(CaptureStartRequest{.chan_mask = 0x07U, .flags = CaptureFlagStreamBulk},
                              payload.data(), payload.size()) ==
                payload.size());
        checkFrame(MsgType::CaptureStartReq, 0x0009U, payload.data(), payload.size(),
                   {0x03, 0x0D, 0x09, 0x01, 0x05, 0x07, 0x01, 0x99, 0x61, 0x00});
    }

    SUBCASE("corrupted CRC and truncated frames are rejected")
    {
        std::array<uint8_t, kMaxWirePacketBytes> wire{};
        std::array<uint8_t, kMaxFrameBytes> scratch{};
        const size_t n = encodeFrame(
            static_cast<uint8_t>(MsgType::HelloReq), 1, 0, nullptr, 0, wire.data(), wire.size());
        REQUIRE(n == 8);
        wire[n - 2U] ^= 0x01U;
        DecodedFrame frame{};
        CHECK_FALSE(decodeFrame(wire.data(), n - 1U, scratch.data(), scratch.size(), frame));
        CHECK_FALSE(decodeFrame(wire.data(), 2, scratch.data(), scratch.size(), frame));
    }
}

TEST_CASE("fixture v4 control and bulk payload encode/decode round-trips")
{
    std::array<uint8_t, kMaxPayload> buf{};

    SUBCASE("HELLO_RSP v4")
    {
        HelloResponse rsp{};
        rsp.status = Status::Ok;
        rsp.proto_ver = kProtocolVersion;
        rsp.sys_clk_hz = 150000000U;
        rsp.capture_tick_hz = 30000000U;
        rsp.capabilities = CapResetLines | CapSelfQual | CapRebootBootsel |
                           CapCapture | CapGpio | CapQuadrature | CapClock |
                           CapH723Reset | CapH723Signals;
        rsp.board_id = {0x4B, 0xDA, 0x4C, 0x05, 0x1B, 0x11, 0x5D, 0xBB};
        const char *ver = "0.3.2+g1234567";
        rsp.fw_ver_len = static_cast<uint8_t>(std::strlen(ver));
        std::memcpy(rsp.fw_ver.data(), ver, rsp.fw_ver_len);
        rsp.channel_count = 4;
        rsp.channels[0] = {.role_id = static_cast<uint8_t>(ChannelRole::LoopTx0),
                           .kind = static_cast<uint8_t>(ChannelKind::SelfQualTx), .pin_a = 0, .pin_b = 0xFF};
        rsp.channels[1] = {.role_id = static_cast<uint8_t>(ChannelRole::MainEn),
                           .kind = static_cast<uint8_t>(ChannelKind::ResetOd), .pin_a = 18, .pin_b = 19};
        rsp.channels[2] = {.role_id = static_cast<uint8_t>(ChannelRole::H723Led),
                           .kind = static_cast<uint8_t>(ChannelKind::SenseIn), .pin_a = 26, .pin_b = 0xFF};
        rsp.channels[3] = {.role_id = static_cast<uint8_t>(ChannelRole::H723PwmCap),
                           .kind = static_cast<uint8_t>(ChannelKind::CaptureIn), .pin_a = 4, .pin_b = 0xFF};

        const size_t plen = encodePayload(rsp, buf.data(), buf.size());
        REQUIRE(plen > 0);
        HelloResponse out{};
        REQUIRE(decodePayload(buf.data(), plen, out));
        CHECK(out.status == Status::Ok);
        CHECK(out.proto_ver == 4);
        CHECK((out.capabilities & CapH723Reset) != 0U);
        CHECK((out.capabilities & CapH723Signals) != 0U);
        CHECK(out.sys_clk_hz == 150000000U);
        CHECK(out.capture_tick_hz == 30000000U);
        CHECK(out.capabilities == rsp.capabilities);
        CHECK(out.board_id == rsp.board_id);
        CHECK(out.fw_ver_len == rsp.fw_ver_len);
        CHECK(std::memcmp(out.fw_ver.data(), ver, out.fw_ver_len) == 0);
        REQUIRE(out.channel_count == 4);
        CHECK(out.channels[2].role_id == 19);
        CHECK(out.channels[2].kind == 8);
        CHECK(out.channels[2].pin_a == 26);
        CHECK(out.channels[3].role_id == 20);
        CHECK(out.channels[3].kind == static_cast<uint8_t>(ChannelKind::CaptureIn));
        CHECK(out.channels[3].pin_a == 4);
        CHECK(out.channels[0].pin_a == 0);
        CHECK(out.channels[1].role_id == static_cast<uint8_t>(ChannelRole::MainEn));
        CHECK(out.channels[1].pin_b == 19);

        CHECK_FALSE(decodePayload(buf.data(), plen - 1U, out));
    }

    SUBCASE("SELF_QUAL_RSP v2")
    {
        SelfQualResponse rsp{};
        rsp.status = Status::Ok;
        rsp.overall_pass = 1;
        rsp.handoff_ok = 1;
        rsp.clk_window_us = 10000U;
        rsp.clk_measured_ticks = 300005U;
        rsp.clk_expected_ticks = 300000U;
        rsp.clk_pass = 1;
        rsp.quad_tx_underruns = 0;
        rsp.pwm_count = 4;
        rsp.pwm[0] = {.target_hz = 1000, .target_duty_ppm = 500000, .measured_period_ticks = 30000,
                      .measured_high_ticks = 15000, .edges = 20, .pass = 1};
        rsp.pwm[1] = {.target_hz = 20000, .target_duty_ppm = 250000, .measured_period_ticks = 1500,
                      .measured_high_ticks = 375, .edges = 48, .pass = 1};
        rsp.pwm[2] = {.target_hz = 100000, .target_duty_ppm = 750000, .measured_period_ticks = 300,
                      .measured_high_ticks = 225, .edges = 96, .pass = 1};
        rsp.pwm[3] = {.target_hz = 50, .target_duty_ppm = 75000, .measured_period_ticks = 600000,
                      .measured_high_ticks = 45000, .edges = 10, .pass = 1};
        rsp.quad_count = 2;
        rsp.quad[0] = {.target_edge_hz = 1000, .measured_edges = 24, .period_ticks = 120000, .phase_ticks = 30000,
                       .direction = 1, .pass = 1};
        rsp.quad[1] = {.target_edge_hz = 50000, .measured_edges = 200, .period_ticks = 2400, .phase_ticks = 600,
                       .direction = -1, .pass = 1};

        const size_t plen = encodePayload(rsp, buf.data(), buf.size());
        REQUIRE(plen == 142);
        SelfQualResponse out{};
        REQUIRE(decodePayload(buf.data(), plen, out));
        CHECK(out.overall_pass == 1);
        CHECK(out.handoff_ok == 1);
        CHECK(out.clk_window_us == 10000U);
        CHECK(out.clk_measured_ticks == 300005U);
        CHECK(out.clk_expected_ticks == 300000U);
        CHECK(out.clk_pass == 1);
        CHECK(out.quad_tx_underruns == 0U);
        REQUIRE(out.pwm_count == 4);
        CHECK(out.pwm[3].target_hz == 50U);
        CHECK(out.pwm[3].measured_high_ticks == 45000U);
        REQUIRE(out.quad_count == 2);
        CHECK(out.quad[1].direction == -1);
    }
}

TEST_CASE("fixture payloads match the bytes of the protocol document")
{
    const auto busy = Status::ErrBusy;

    SUBCASE("HELLO response")
    {
        HelloResponse rsp{};
        rsp.proto_ver = 0x0102U;
        rsp.sys_clk_hz = 0x11121314U;
        rsp.capture_tick_hz = 0x21222324U;
        rsp.capabilities = 0x31323334U;
        rsp.board_id = {0x41, 0x42, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48};
        rsp.fw_ver_len = 3;
        rsp.fw_ver = {'a', 'b', 'c'};
        rsp.channel_count = 2;
        rsp.channels[0] = {.role_id = 1, .kind = 2, .pin_a = 3, .pin_b = 4};
        rsp.channels[1] = {.role_id = 5, .kind = 6, .pin_a = 7, .pin_b = 8};
        checkWire(rsp, {0x00, 0x02, 0x01, 0x14, 0x13, 0x12, 0x11, 0x24, 0x23, 0x22, 0x21, 0x34,
                        0x33, 0x32, 0x31, 0x41, 0x42, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x03,
                        0x61, 0x62, 0x63, 0x02, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08});
    }
    SUBCASE("RESET_TARGET")
    {
        checkWire(ResetTargetRequest{.target_id = 2, .action = ResetAction::HoldReset, .pulse_ms = 0x1112U,
                                     .boot_hold_ms = 0x2122U},
                  {0x02, 0x03, 0x12, 0x11, 0x22, 0x21});
        checkWire(ResetTargetResponse{.status = busy, .target_id = 2, .lines_state = 1}, {0x04, 0x02, 0x01});
    }
    SUBCASE("SELF_QUAL response")
    {
        SelfQualResponse rsp{.status = Status::ErrQualFailed, .overall_pass = 7, .handoff_ok = 2,
                             .clk_window_us = 0x11121314U, .clk_measured_ticks = 0x21222324U,
                             .clk_expected_ticks = 0x31323334U, .clk_pass = 3, .quad_tx_underruns = 0x41424344U,
                             .pwm_count = 1, .pwm = {}, .quad_count = 2, .quad = {}};
        rsp.pwm[0] = {.target_hz = 0x51525354U, .target_duty_ppm = 0x61626364U,
                      .measured_period_ticks = 0x71727374U, .measured_high_ticks = 0x81828384U,
                      .edges = 0x91929394U, .pass = 4};
        rsp.quad[0] = {.target_edge_hz = 0xA1A2A3A4U, .measured_edges = 0xB1B2B3B4U, .period_ticks = 0xC1C2C3C4U,
                       .phase_ticks = 0xD1D2D3D4U, .direction = -1, .pass = 5};
        rsp.quad[1] = {.target_edge_hz = 1, .measured_edges = 2, .period_ticks = 3, .phase_ticks = 4,
                       .direction = 1, .pass = 6};
        checkWire(rsp, {0x06, 0x07, 0x02, 0x14, 0x13, 0x12, 0x11, 0x24, 0x23, 0x22, 0x21, 0x34, 0x33,
                        0x32, 0x31, 0x03, 0x44, 0x43, 0x42, 0x41, 0x01, 0x54, 0x53, 0x52, 0x51, 0x64,
                        0x63, 0x62, 0x61, 0x74, 0x73, 0x72, 0x71, 0x84, 0x83, 0x82, 0x81, 0x94, 0x93,
                        0x92, 0x91, 0x04, 0x02, 0xA4, 0xA3, 0xA2, 0xA1, 0xB4, 0xB3, 0xB2, 0xB1, 0xC4,
                        0xC3, 0xC2, 0xC1, 0xD4, 0xD3, 0xD2, 0xD1, 0xFF, 0x05,
                        0x01, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00, 0x04,
                        0x00, 0x00, 0x00, 0x01, 0x06});
    }
    SUBCASE("REBOOT_TO_BOOTSEL request")
    {
        checkWire(RebootToBootselRequest{.magic = kRebootToBootselMagic}, {0x11, 0x5E, 0x07, 0xB0});
    }
    SUBCASE("GET_CLOCK response")
    {
        checkWire(GetClockResponse{.status = busy, .uptime_us = 0x1112131415161718ULL, .sys_clk_hz = 0x21222324U},
                  {0x04, 0x18, 0x17, 0x16, 0x15, 0x14, 0x13, 0x12, 0x11, 0x24, 0x23, 0x22, 0x21});
    }
    SUBCASE("GPIO_CONFIG, GPIO_READ and GPIO_WRITE")
    {
        checkWire(GpioConfigRequest{.pin = 9, .mode = GpioMode::Output, .initial_level = 1}, {0x09, 0x03, 0x01});
        checkWire(GpioConfigResponse{.status = busy, .pin = 9, .mode = GpioMode::Output, .level = 1},
                  {0x04, 0x09, 0x03, 0x01});
        checkWire(GpioReadRequest{.pin_mask = 0x11121314U}, {0x14, 0x13, 0x12, 0x11});
        checkWire(GpioReadResponse{.status = busy, .levels_mask = 0x11121314U, .uptime_us = 0x2122232425262728ULL},
                  {0x04, 0x14, 0x13, 0x12, 0x11, 0x28, 0x27, 0x26, 0x25, 0x24, 0x23, 0x22, 0x21});
        checkWire(GpioWriteRequest{.pin = 9, .level = 1}, {0x09, 0x01});
        checkWire(GpioWriteResponse{.status = busy, .pin = 9, .level = 1, .uptime_us = 0x1112131415161718ULL},
                  {0x04, 0x09, 0x01, 0x18, 0x17, 0x16, 0x15, 0x14, 0x13, 0x12, 0x11});
    }
    SUBCASE("QUAD_START, QUAD_STOP, QUAD_STATUS and QUAD_GLITCH")
    {
        checkWire(QuadStartRequest{.edge_hz = 0x11121314U, .dir = -1, .edge_count = 0x21222324U,
                                   .glitch_width_ns = 0x31323334U, .glitch_every_n = 0x41424344U,
                                   .glitch_chan_mask = 3, .target_id = 2},
                  {0x14, 0x13, 0x12, 0x11, 0xFF, 0x24, 0x23, 0x22, 0x21, 0x34,
                   0x33, 0x32, 0x31, 0x44, 0x43, 0x42, 0x41, 0x03, 0x02});
        checkWire(QuadStartResponse{.status = busy, .actual_edge_hz = 0x11121314U, .actual_glitch_ns = 0x21222324U,
                                    .start_uptime_us = 0x3132333435363738ULL},
                  {0x04, 0x14, 0x13, 0x12, 0x11, 0x24, 0x23, 0x22, 0x21,
                   0x38, 0x37, 0x36, 0x35, 0x34, 0x33, 0x32, 0x31});
        checkWire(QuadStopResponse{.status = busy, .edges_emitted = 0x1112131415161718ULL,
                                   .glitches_emitted = 0x21222324U, .tx_underrun_count = 0x31323334U},
                  {0x04, 0x18, 0x17, 0x16, 0x15, 0x14, 0x13, 0x12, 0x11,
                   0x24, 0x23, 0x22, 0x21, 0x34, 0x33, 0x32, 0x31});
        checkWire(QuadStatusResponse{.status = busy, .active = 1, .edges_emitted = 0x1112131415161718ULL,
                                     .glitches_emitted = 0x21222324U, .tx_underrun_count = 0x31323334U},
                  {0x04, 0x01, 0x18, 0x17, 0x16, 0x15, 0x14, 0x13, 0x12, 0x11,
                   0x24, 0x23, 0x22, 0x21, 0x34, 0x33, 0x32, 0x31});
        checkWire(QuadGlitchRequest{.chan_mask = 3, .width_ns = 0x11121314U, .gap_ns = 0x21222324U,
                                    .count = 0x3132U, .target_id = 2},
                  {0x03, 0x14, 0x13, 0x12, 0x11, 0x24, 0x23, 0x22, 0x21, 0x32, 0x31, 0x02});
        checkWire(QuadGlitchResponse{.status = busy, .actual_width_ns = 0x11121314U, .emitted = 0x2122U,
                                     .tx_underrun_count = 0x31323334U},
                  {0x04, 0x14, 0x13, 0x12, 0x11, 0x22, 0x21, 0x34, 0x33, 0x32, 0x31});
    }
    SUBCASE("CAPTURE_START, CAPTURE_STOP and CAPTURE_READ")
    {
        checkWire(CaptureStartRequest{.chan_mask = 7, .flags = 1}, {0x07, 0x01});
        checkWire(CaptureStartResponse{.status = busy, .active_mask = 7, .start_uptime_us = 0x1112131415161718ULL,
                                       .initial_levels = 2},
                  {0x04, 0x07, 0x18, 0x17, 0x16, 0x15, 0x14, 0x13, 0x12, 0x11, 0x02});
        checkWire(CaptureStopResponse{.status = busy, .stop_uptime_us = 0x1112131415161718ULL, .count = 1,
                                      .channels = {kSummary}},
                  {0x04, 0x18, 0x17, 0x16, 0x15, 0x14, 0x13, 0x12, 0x11, 0x01, SUMMARY_BYTES});
        checkWire(CaptureReadRequest{.chan_mask = 7, .reset_summary = 1}, {0x07, 0x01});
        checkWire(CaptureReadResponse{.status = busy, .uptime_us = 0x1112131415161718ULL, .count = 2,
                                      .channels = {kSummary, kSummary}},
                  {0x04, 0x18, 0x17, 0x16, 0x15, 0x14, 0x13, 0x12, 0x11, 0x02, SUMMARY_BYTES, SUMMARY_BYTES});
    }
    SUBCASE("BULK_EDGE_STREAM")
    {
        BulkEdgeStreamPacket pkt{.chan = 6, .flags = BulkEdgeFinalFlush, .dropped = 0x11121314U, .count = 2,
                                 .base_tick = 0x2122232480000000ULL, .raw_words = {}};
        pkt.raw_words[0] = 0x80000064U;
        pkt.raw_words[1] = 0x000003E8U;
        checkWire(pkt, {0x06, 0x01, 0x14, 0x13, 0x12, 0x11, 0x02, 0x00, 0x00, 0x00, 0x00, 0x80,
                        0x24, 0x23, 0x22, 0x21, 0x64, 0x00, 0x00, 0x80, 0xE8, 0x03, 0x00, 0x00});
    }
}

TEST_CASE("fixture payloads refuse counts and values outside their limits")
{
    std::array<uint8_t, kMaxPayload> buf{};

    SUBCASE("HELLO version length and channel count")
    {
        HelloResponse rsp{};
        CHECK(encodePayload(rsp, buf.data(), buf.size()) == 0); // no version
        rsp.fw_ver_len = kMaxFwVersionLen;
        rsp.channel_count = kMaxChannels;
        const size_t len = encodePayload(rsp, buf.data(), buf.size());
        REQUIRE(len == 25U + kMaxFwVersionLen + 4U * kMaxChannels);
        HelloResponse out{};
        CHECK(decodePayload(buf.data(), len, out));

        std::array<uint8_t, kMaxPayload> bad = buf;
        bad[23] = 0; // fw_ver_len
        CHECK_FALSE(decodePayload(bad.data(), len, out));
        bad[23] = kMaxFwVersionLen + 1U;
        CHECK_FALSE(decodePayload(bad.data(), bad.size(), out));
        bad = buf;
        bad[24U + kMaxFwVersionLen] = kMaxChannels + 1U;
        CHECK_FALSE(decodePayload(bad.data(), len + 4U, out));

        rsp.fw_ver_len = kMaxFwVersionLen + 1U;
        CHECK(encodePayload(rsp, buf.data(), buf.size()) == 0);
        rsp.fw_ver_len = 1;
        rsp.channel_count = kMaxChannels + 1U;
        CHECK(encodePayload(rsp, buf.data(), buf.size()) == 0);
    }
    SUBCASE("SELF_QUAL check counts")
    {
        SelfQualResponse rsp{};
        rsp.pwm_count = kMaxPwmQualChecks;
        rsp.quad_count = kMaxQuadQualChecks;
        const size_t len = encodePayload(rsp, buf.data(), buf.size());
        REQUIRE(len == 22U + 21U * kMaxPwmQualChecks + 18U * kMaxQuadQualChecks);
        SelfQualResponse out{};
        CHECK(decodePayload(buf.data(), len, out));
        buf[20] = kMaxPwmQualChecks + 1U;
        CHECK_FALSE(decodePayload(buf.data(), len + 21U, out));
        buf[20] = kMaxPwmQualChecks;
        buf[21U + 21U * kMaxPwmQualChecks] = kMaxQuadQualChecks + 1U;
        CHECK_FALSE(decodePayload(buf.data(), len + 18U, out));

        rsp.pwm_count = kMaxPwmQualChecks + 1U;
        CHECK(encodePayload(rsp, buf.data(), buf.size()) == 0);
        rsp.pwm_count = 0;
        rsp.quad_count = kMaxQuadQualChecks + 1U;
        CHECK(encodePayload(rsp, buf.data(), buf.size()) == 0);
    }
    SUBCASE("CAPTURE_STOP and CAPTURE_READ summary count")
    {
        CaptureStopResponse stop{};
        CaptureReadResponse read{};
        stop.count = read.count = kMaxActiveCaptureChannels;
        const size_t len = encodePayload(stop, buf.data(), buf.size());
        REQUIRE(len == 10U + 47U * kMaxActiveCaptureChannels);
        CHECK(encodePayload(read, buf.data(), buf.size()) == len);
        buf[9] = kMaxActiveCaptureChannels + 1U;
        CHECK_FALSE(decodePayload(buf.data(), len + 47U, stop));
        CHECK_FALSE(decodePayload(buf.data(), len + 47U, read));

        stop.count = read.count = kMaxActiveCaptureChannels + 1U;
        CHECK(encodePayload(stop, buf.data(), buf.size()) == 0);
        CHECK(encodePayload(read, buf.data(), buf.size()) == 0);
    }
    SUBCASE("BULK_EDGE_STREAM channel, flags, epoch and word count")
    {
        BulkEdgeStreamPacket good{};
        good.count = kMaxBulkEdgeWords;
        const size_t len = encodePayload(good, buf.data(), buf.size());
        REQUIRE(len == 16U + 4U * kMaxBulkEdgeWords);
        BulkEdgeStreamPacket out{};
        CHECK(decodePayload(buf.data(), len, out));

        // Offset of the field, the refused value, and the same value in the packet.
        BulkEdgeStreamPacket chan = good, flags = good, epoch = good, count = good;
        chan.chan = kMaxCaptureChannels;
        flags.flags = 0x02U;
        epoch.base_tick = 1U;
        count.count = kMaxBulkEdgeWords + 1U;
        for (const auto &pkt : {chan, flags, epoch, count}) {
            CHECK(encodePayload(pkt, buf.data(), buf.size()) == 0);
        }
        const std::array<std::array<uint8_t, 2>, 4> refused = {{
            {0, kMaxCaptureChannels}, {1, 0x02U}, {8, 0x01U}, {6, kMaxBulkEdgeWords + 1U},
        }};
        for (const auto &[offset, value] : refused) {
            CAPTURE(offset);
            REQUIRE(encodePayload(good, buf.data(), buf.size()) == len);
            buf[offset] = value;
            CHECK_FALSE(decodePayload(buf.data(), offset == 6 ? len + 4U : len, out));
        }
    }
}

TEST_CASE("fixture requests without a payload refuse any byte")
{
    const uint8_t byte = 0;
    EmptyRequest req{};
    CHECK(decodePayload(&byte, 0, req));
    CHECK_FALSE(decodePayload(&byte, 1, req));
    CHECK(decodePayload(nullptr, 0, req));
    CHECK_FALSE(decodePayload(nullptr, 1, req));
}

TEST_CASE("fixture response types are the request type with bit 6 set")
{
    CHECK(responseType(static_cast<uint8_t>(MsgType::HelloReq)) == static_cast<uint8_t>(MsgType::HelloRsp));
    CHECK(responseType(static_cast<uint8_t>(MsgType::CaptureReadReq)) == static_cast<uint8_t>(MsgType::CaptureReadRsp));
    for (uint8_t type = 0x01; type <= 0x3F; ++type) {
        CHECK(isControlResponse(responseType(type)));
    }
}

TEST_CASE("fixture payload reader and writer stay inside the buffer")
{
    std::array<uint8_t, 8> buf{};
    const uint16_t half = 0x0201U;
    const uint32_t word = 0x06050403U;

    PayloadWriter writer(buf.data(), 7);
    CHECK(writer(half, word));
    CHECK(writer.used() == 6);
    CHECK_FALSE(writer(half)); // one byte left
    CHECK(writer.used() == 6);
    CHECK(buf == std::array<uint8_t, 8>{1, 2, 3, 4, 5, 6, 0, 0});

    uint16_t got_half = 0;
    uint32_t got_word = 0;
    PayloadReader reader(buf.data(), 6);
    CHECK(reader(got_half));
    CHECK_FALSE(reader.atEnd());
    CHECK(reader(got_word));
    CHECK(reader.atEnd());
    CHECK(got_half == half);
    CHECK(got_word == word);
    CHECK_FALSE(reader(got_half));
    CHECK(got_half == half);

    // An array stops at its own size as well as at the buffer's end.
    std::array<uint16_t, 3> items{};
    PayloadReader array_reader(buf.data(), buf.size());
    CHECK_FALSE(array_reader.items(items, 4));
    CHECK(array_reader.used() == 0);
    CHECK(array_reader.items(items, 3));
    CHECK(items == std::array<uint16_t, 3>{0x0201U, 0x0403U, 0x0605U});
    CHECK_FALSE(array_reader.items(items, 2)); // two bytes left

    PayloadWriter none(nullptr, 8);
    CHECK_FALSE(none(half));
}
