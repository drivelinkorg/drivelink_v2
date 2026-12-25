#include "doctest.h"

#include "drivelink/fixture/codec.hpp"
#include "drivelink/fixture/crc16.hpp"

#include <array>
#include <cstring>

using namespace drivelink::fixture;

namespace {

/// `msg` encodes to exactly `expected` (packed by hand from fixture/docs/protocol.md) and
/// `expected` decodes to the same fields. Any other length and a smaller buffer are refused.
template <class Msg, size_t N, class Encode, class Decode>
void checkWire(const Msg &msg, const uint8_t (&expected)[N], Encode encode, Decode decode)
{
    std::array<uint8_t, kMaxPayload> buf{};
    REQUIRE(encode(msg, buf.data(), buf.size()) == N);
    CHECK(std::memcmp(buf.data(), expected, N) == 0);
    CHECK(encode(msg, buf.data(), N) == N);
    CHECK(encode(msg, buf.data(), N - 1U) == 0);
    CHECK(encode(msg, nullptr, buf.size()) == 0);

    // The fields all differ, so encoding the decoded message again shows a swapped pair.
    Msg decoded{};
    REQUIRE(decode(expected, N, decoded));
    std::array<uint8_t, kMaxPayload> again{};
    REQUIRE(encode(decoded, again.data(), again.size()) == N);
    CHECK(std::memcmp(again.data(), expected, N) == 0);

    std::array<uint8_t, N + 1U> longer{};
    std::memcpy(longer.data(), expected, N);
    for (size_t len = 0; len <= longer.size(); ++len) {
        CAPTURE(len);
        CHECK(decode(longer.data(), len, decoded) == (len == N));
    }
    CHECK_FALSE(decode(nullptr, N, decoded));
}

/// One summary with a different value in every field, and its 47 bytes.
constexpr ChannelSummary kSummary{5, 1, 2, 0x11121314U, 0x21222324U, 0x31323334U, 0x41424344U, 0x51525354U,
                                  0x6162636465666768ULL, 0x71727374U, 0x81828384U, 0x9192939495969798ULL};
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
    std::array<uint8_t, kMaxWirePacketBytes> wire{};
    std::array<uint8_t, kMaxFrameBytes> scratch{};

    SUBCASE("HELLO_REQ seq=0x1234")
    {
        const size_t n = encodeFrame(
            static_cast<uint8_t>(MsgType::HelloReq), 0x1234U, 0, nullptr, 0, wire.data(), wire.size());
        const uint8_t expected[8] = {0x04, 0x01, 0x34, 0x12, 0x01, 0x02, 0x8E, 0x00};
        REQUIRE(n == sizeof(expected));
        CHECK(std::memcmp(wire.data(), expected, sizeof(expected)) == 0);

        DecodedFrame frame{};
        REQUIRE(decodeFrame(wire.data(), n - 1U, scratch.data(), scratch.size(), frame));
        CHECK(frame.msg_type == static_cast<uint8_t>(MsgType::HelloReq));
        CHECK(frame.seq == 0x1234U);
        CHECK(frame.flags == 0);
        CHECK(frame.payload_len == 0);
    }

    SUBCASE("RESET_TARGET_REQ target=0 PulseReset pulse=50 boot_hold=100 seq=0x0005")
    {
        ResetTargetRequest req{};
        req.target_id = 0;
        req.action = ResetAction::PulseReset;
        req.pulse_ms = 50;
        req.boot_hold_ms = 100;
        std::array<uint8_t, 16> pbuf{};
        const size_t plen = encodeResetTargetPayload(req, pbuf.data(), pbuf.size());
        REQUIRE(plen == 6);

        const size_t n = encodeFrame(
            static_cast<uint8_t>(MsgType::ResetTargetReq), 0x0005U, 0, pbuf.data(), plen, wire.data(), wire.size());
        const uint8_t expected[14] = {
            0x03, 0x02, 0x05, 0x01, 0x01, 0x03, 0x01, 0x32, 0x02, 0x64, 0x03, 0x41, 0xE4, 0x00,
        };
        REQUIRE(n == sizeof(expected));
        CHECK(std::memcmp(wire.data(), expected, sizeof(expected)) == 0);

        DecodedFrame frame{};
        REQUIRE(decodeFrame(wire.data(), n - 1U, scratch.data(), scratch.size(), frame));
        CHECK(frame.msg_type == static_cast<uint8_t>(MsgType::ResetTargetReq));
        CHECK(frame.seq == 0x0005U);
        ResetTargetRequest decoded{};
        REQUIRE(decodeResetTargetPayload(frame.payload, frame.payload_len, decoded));
        CHECK(decoded.target_id == 0);
        CHECK(decoded.action == ResetAction::PulseReset);
        CHECK(decoded.pulse_ms == 50);
        CHECK(decoded.boot_hold_ms == 100);
    }

    SUBCASE("CAPTURE_START_REQ chan_mask=0x07 flags=0x01 seq=0x0009")
    {
        CaptureStartRequest req{0x07U, CaptureFlagStreamBulk};
        std::array<uint8_t, 8> pbuf{};
        const size_t plen = encodeCaptureStartPayload(req, pbuf.data(), pbuf.size());
        REQUIRE(plen == 2);
        const size_t n = encodeFrame(
            static_cast<uint8_t>(MsgType::CaptureStartReq), 0x0009U, 0, pbuf.data(), plen, wire.data(), wire.size());
        // Raw: [0D, 09, 00, 00, 07, 01, crc_lo, crc_hi]
        // Verify CRC and exact frame decode round-trip + print-independent byte vector.
        const uint8_t expected[10] = {0x03, 0x0D, 0x09, 0x01, 0x05, 0x07, 0x01, 0x99, 0x61, 0x00};
        REQUIRE(n == sizeof(expected));
        CHECK(std::memcmp(wire.data(), expected, sizeof(expected)) == 0);

        DecodedFrame frame{};
        REQUIRE(decodeFrame(wire.data(), n - 1U, scratch.data(), scratch.size(), frame));
        CaptureStartRequest decoded{};
        REQUIRE(decodeCaptureStartPayload(frame.payload, frame.payload_len, decoded));
        CHECK(decoded.chan_mask == 0x07U);
        CHECK(decoded.flags == CaptureFlagStreamBulk);
    }

    SUBCASE("corrupted CRC and truncated frames are rejected")
    {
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
        rsp.channels[0] = {static_cast<uint8_t>(ChannelRole::LoopTx0), static_cast<uint8_t>(ChannelKind::SelfQualTx), 0, 0xFF};
        rsp.channels[1] = {static_cast<uint8_t>(ChannelRole::MainEn), static_cast<uint8_t>(ChannelKind::ResetOd), 18, 19};
        rsp.channels[2] = {static_cast<uint8_t>(ChannelRole::H723Led), static_cast<uint8_t>(ChannelKind::SenseIn), 26, 0xFF};
        rsp.channels[3] = {static_cast<uint8_t>(ChannelRole::H723PwmCap), static_cast<uint8_t>(ChannelKind::CaptureIn), 4, 0xFF};

        const size_t plen = encodeHelloPayload(rsp, buf.data(), buf.size());
        REQUIRE(plen > 0);
        HelloResponse out{};
        REQUIRE(decodeHelloPayload(buf.data(), plen, out));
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

        CHECK_FALSE(decodeHelloPayload(buf.data(), plen - 1U, out));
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
        rsp.pwm[0] = {1000, 500000, 30000, 15000, 20, 1};
        rsp.pwm[1] = {20000, 250000, 1500, 375, 48, 1};
        rsp.pwm[2] = {100000, 750000, 300, 225, 96, 1};
        rsp.pwm[3] = {50, 75000, 600000, 45000, 10, 1};
        rsp.quad_count = 2;
        rsp.quad[0] = {1000, 24, 120000, 30000, 1, 1};
        rsp.quad[1] = {50000, 200, 2400, 600, -1, 1};

        const size_t plen = encodeSelfQualPayload(rsp, buf.data(), buf.size());
        REQUIRE(plen == 142);
        SelfQualResponse out{};
        REQUIRE(decodeSelfQualPayload(buf.data(), plen, out));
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
        rsp.channels[0] = {1, 2, 3, 4};
        rsp.channels[1] = {5, 6, 7, 8};
        checkWire(rsp, {0x00, 0x02, 0x01, 0x14, 0x13, 0x12, 0x11, 0x24, 0x23, 0x22, 0x21, 0x34,
                        0x33, 0x32, 0x31, 0x41, 0x42, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x03,
                        0x61, 0x62, 0x63, 0x02, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08},
                  encodeHelloPayload, decodeHelloPayload);
    }
    SUBCASE("RESET_TARGET")
    {
        checkWire(ResetTargetRequest{2, ResetAction::HoldReset, 0x1112U, 0x2122U},
                  {0x02, 0x03, 0x12, 0x11, 0x22, 0x21}, encodeResetTargetPayload, decodeResetTargetPayload);
        checkWire(ResetTargetResponse{busy, 2, 1}, {0x04, 0x02, 0x01},
                  encodeResetTargetResponsePayload, decodeResetTargetResponsePayload);
    }
    SUBCASE("SELF_QUAL response")
    {
        SelfQualResponse rsp{Status::ErrQualFailed, 1, 2, 0x11121314U, 0x21222324U, 0x31323334U, 3, 0x41424344U,
                             1, {}, 1, {}};
        rsp.pwm[0] = {0x51525354U, 0x61626364U, 0x71727374U, 0x81828384U, 0x91929394U, 4};
        rsp.quad[0] = {0xA1A2A3A4U, 0xB1B2B3B4U, 0xC1C2C3C4U, 0xD1D2D3D4U, -1, 5};
        checkWire(rsp, {0x06, 0x01, 0x02, 0x14, 0x13, 0x12, 0x11, 0x24, 0x23, 0x22, 0x21, 0x34, 0x33,
                        0x32, 0x31, 0x03, 0x44, 0x43, 0x42, 0x41, 0x01, 0x54, 0x53, 0x52, 0x51, 0x64,
                        0x63, 0x62, 0x61, 0x74, 0x73, 0x72, 0x71, 0x84, 0x83, 0x82, 0x81, 0x94, 0x93,
                        0x92, 0x91, 0x04, 0x01, 0xA4, 0xA3, 0xA2, 0xA1, 0xB4, 0xB3, 0xB2, 0xB1, 0xC4,
                        0xC3, 0xC2, 0xC1, 0xD4, 0xD3, 0xD2, 0xD1, 0xFF, 0x05},
                  encodeSelfQualPayload, decodeSelfQualPayload);
    }
    SUBCASE("REBOOT_TO_BOOTSEL request")
    {
        checkWire(kRebootToBootselMagic, {0x11, 0x5E, 0x07, 0xB0}, encodeRebootToBootselPayload,
                  decodeRebootToBootselPayload);
    }
    SUBCASE("GET_CLOCK response")
    {
        checkWire(GetClockResponse{busy, 0x1112131415161718ULL, 0x21222324U},
                  {0x04, 0x18, 0x17, 0x16, 0x15, 0x14, 0x13, 0x12, 0x11, 0x24, 0x23, 0x22, 0x21},
                  encodeGetClockResponsePayload, decodeGetClockResponsePayload);
    }
    SUBCASE("GPIO_CONFIG, GPIO_READ and GPIO_WRITE")
    {
        checkWire(GpioConfigRequest{9, GpioMode::Output, 1}, {0x09, 0x03, 0x01},
                  encodeGpioConfigPayload, decodeGpioConfigPayload);
        checkWire(GpioConfigResponse{busy, 9, GpioMode::Output, 1}, {0x04, 0x09, 0x03, 0x01},
                  encodeGpioConfigResponsePayload, decodeGpioConfigResponsePayload);
        checkWire(GpioReadRequest{0x11121314U}, {0x14, 0x13, 0x12, 0x11}, encodeGpioReadPayload,
                  decodeGpioReadPayload);
        checkWire(GpioReadResponse{busy, 0x11121314U, 0x2122232425262728ULL},
                  {0x04, 0x14, 0x13, 0x12, 0x11, 0x28, 0x27, 0x26, 0x25, 0x24, 0x23, 0x22, 0x21},
                  encodeGpioReadResponsePayload, decodeGpioReadResponsePayload);
        checkWire(GpioWriteRequest{9, 1}, {0x09, 0x01}, encodeGpioWritePayload, decodeGpioWritePayload);
        checkWire(GpioWriteResponse{busy, 9, 1, 0x1112131415161718ULL},
                  {0x04, 0x09, 0x01, 0x18, 0x17, 0x16, 0x15, 0x14, 0x13, 0x12, 0x11},
                  encodeGpioWriteResponsePayload, decodeGpioWriteResponsePayload);
    }
    SUBCASE("QUAD_START, QUAD_STOP, QUAD_STATUS and QUAD_GLITCH")
    {
        checkWire(QuadStartRequest{0x11121314U, -1, 0x21222324U, 0x31323334U, 0x41424344U, 3, 2},
                  {0x14, 0x13, 0x12, 0x11, 0xFF, 0x24, 0x23, 0x22, 0x21, 0x34,
                   0x33, 0x32, 0x31, 0x44, 0x43, 0x42, 0x41, 0x03, 0x02},
                  encodeQuadStartPayload, decodeQuadStartPayload);
        checkWire(QuadStartResponse{busy, 0x11121314U, 0x21222324U, 0x3132333435363738ULL},
                  {0x04, 0x14, 0x13, 0x12, 0x11, 0x24, 0x23, 0x22, 0x21,
                   0x38, 0x37, 0x36, 0x35, 0x34, 0x33, 0x32, 0x31},
                  encodeQuadStartResponsePayload, decodeQuadStartResponsePayload);
        checkWire(QuadStopResponse{busy, 0x1112131415161718ULL, 0x21222324U, 0x31323334U},
                  {0x04, 0x18, 0x17, 0x16, 0x15, 0x14, 0x13, 0x12, 0x11,
                   0x24, 0x23, 0x22, 0x21, 0x34, 0x33, 0x32, 0x31},
                  encodeQuadStopResponsePayload, decodeQuadStopResponsePayload);
        checkWire(QuadStatusResponse{busy, 1, 0x1112131415161718ULL, 0x21222324U, 0x31323334U},
                  {0x04, 0x01, 0x18, 0x17, 0x16, 0x15, 0x14, 0x13, 0x12, 0x11,
                   0x24, 0x23, 0x22, 0x21, 0x34, 0x33, 0x32, 0x31},
                  encodeQuadStatusResponsePayload, decodeQuadStatusResponsePayload);
        checkWire(QuadGlitchRequest{3, 0x11121314U, 0x21222324U, 0x3132U, 2},
                  {0x03, 0x14, 0x13, 0x12, 0x11, 0x24, 0x23, 0x22, 0x21, 0x32, 0x31, 0x02},
                  encodeQuadGlitchPayload, decodeQuadGlitchPayload);
        checkWire(QuadGlitchResponse{busy, 0x11121314U, 0x2122U, 0x31323334U},
                  {0x04, 0x14, 0x13, 0x12, 0x11, 0x22, 0x21, 0x34, 0x33, 0x32, 0x31},
                  encodeQuadGlitchResponsePayload, decodeQuadGlitchResponsePayload);
    }
    SUBCASE("CAPTURE_START, CAPTURE_STOP and CAPTURE_READ")
    {
        checkWire(CaptureStartRequest{7, 1}, {0x07, 0x01}, encodeCaptureStartPayload, decodeCaptureStartPayload);
        checkWire(CaptureStartResponse{busy, 7, 0x1112131415161718ULL, 2},
                  {0x04, 0x07, 0x18, 0x17, 0x16, 0x15, 0x14, 0x13, 0x12, 0x11, 0x02},
                  encodeCaptureStartResponsePayload, decodeCaptureStartResponsePayload);
        checkWire(CaptureStopResponse{busy, 0x1112131415161718ULL, 1, {kSummary}},
                  {0x04, 0x18, 0x17, 0x16, 0x15, 0x14, 0x13, 0x12, 0x11, 0x01, SUMMARY_BYTES},
                  encodeCaptureStopResponsePayload, decodeCaptureStopResponsePayload);
        checkWire(CaptureReadRequest{7, 1}, {0x07, 0x01}, encodeCaptureReadPayload, decodeCaptureReadPayload);
        checkWire(CaptureReadResponse{busy, 0x1112131415161718ULL, 2, {kSummary, kSummary}},
                  {0x04, 0x18, 0x17, 0x16, 0x15, 0x14, 0x13, 0x12, 0x11, 0x02, SUMMARY_BYTES, SUMMARY_BYTES},
                  encodeCaptureReadResponsePayload, decodeCaptureReadResponsePayload);
    }
    SUBCASE("BULK_EDGE_STREAM")
    {
        BulkEdgeStreamPacket pkt{6, BulkEdgeFinalFlush, 0x11121314U, 2, 0x2122232480000000ULL, {}};
        pkt.raw_words[0] = 0x80000064U;
        pkt.raw_words[1] = 0x000003E8U;
        checkWire(pkt, {0x06, 0x01, 0x14, 0x13, 0x12, 0x11, 0x02, 0x00, 0x00, 0x00, 0x00, 0x80,
                        0x24, 0x23, 0x22, 0x21, 0x64, 0x00, 0x00, 0x80, 0xE8, 0x03, 0x00, 0x00},
                  encodeBulkEdgeStreamPayload, decodeBulkEdgeStreamPayload);
    }
}

TEST_CASE("fixture payloads refuse counts and values outside their limits")
{
    std::array<uint8_t, kMaxPayload> buf{};

    SUBCASE("HELLO version length and channel count")
    {
        HelloResponse rsp{};
        CHECK(encodeHelloPayload(rsp, buf.data(), buf.size()) == 0); // no version
        rsp.fw_ver_len = kMaxFwVersionLen;
        rsp.channel_count = kMaxChannels;
        const size_t len = encodeHelloPayload(rsp, buf.data(), buf.size());
        REQUIRE(len == 25U + kMaxFwVersionLen + 4U * kMaxChannels);
        HelloResponse out{};
        CHECK(decodeHelloPayload(buf.data(), len, out));

        std::array<uint8_t, kMaxPayload> bad = buf;
        bad[23] = 0; // fw_ver_len
        CHECK_FALSE(decodeHelloPayload(bad.data(), len, out));
        bad[23] = kMaxFwVersionLen + 1U;
        CHECK_FALSE(decodeHelloPayload(bad.data(), bad.size(), out));
        bad = buf;
        bad[24U + kMaxFwVersionLen] = kMaxChannels + 1U;
        CHECK_FALSE(decodeHelloPayload(bad.data(), len + 4U, out));

        rsp.fw_ver_len = kMaxFwVersionLen + 1U;
        CHECK(encodeHelloPayload(rsp, buf.data(), buf.size()) == 0);
        rsp.fw_ver_len = 1;
        rsp.channel_count = kMaxChannels + 1U;
        CHECK(encodeHelloPayload(rsp, buf.data(), buf.size()) == 0);
    }
    SUBCASE("SELF_QUAL check counts")
    {
        SelfQualResponse rsp{};
        rsp.pwm_count = kMaxPwmQualChecks;
        rsp.quad_count = kMaxQuadQualChecks;
        const size_t len = encodeSelfQualPayload(rsp, buf.data(), buf.size());
        REQUIRE(len == 22U + 21U * kMaxPwmQualChecks + 18U * kMaxQuadQualChecks);
        SelfQualResponse out{};
        CHECK(decodeSelfQualPayload(buf.data(), len, out));
        buf[20] = kMaxPwmQualChecks + 1U;
        CHECK_FALSE(decodeSelfQualPayload(buf.data(), len + 21U, out));
        buf[20] = kMaxPwmQualChecks;
        buf[21U + 21U * kMaxPwmQualChecks] = kMaxQuadQualChecks + 1U;
        CHECK_FALSE(decodeSelfQualPayload(buf.data(), len + 18U, out));

        rsp.pwm_count = kMaxPwmQualChecks + 1U;
        CHECK(encodeSelfQualPayload(rsp, buf.data(), buf.size()) == 0);
        rsp.pwm_count = 0;
        rsp.quad_count = kMaxQuadQualChecks + 1U;
        CHECK(encodeSelfQualPayload(rsp, buf.data(), buf.size()) == 0);
    }
    SUBCASE("CAPTURE_STOP and CAPTURE_READ summary count")
    {
        CaptureStopResponse stop{};
        CaptureReadResponse read{};
        stop.count = read.count = kMaxActiveCaptureChannels;
        const size_t len = encodeCaptureStopResponsePayload(stop, buf.data(), buf.size());
        REQUIRE(len == 10U + 47U * kMaxActiveCaptureChannels);
        CHECK(encodeCaptureReadResponsePayload(read, buf.data(), buf.size()) == len);
        buf[9] = kMaxActiveCaptureChannels + 1U;
        CHECK_FALSE(decodeCaptureStopResponsePayload(buf.data(), len + 47U, stop));
        CHECK_FALSE(decodeCaptureReadResponsePayload(buf.data(), len + 47U, read));

        stop.count = read.count = kMaxActiveCaptureChannels + 1U;
        CHECK(encodeCaptureStopResponsePayload(stop, buf.data(), buf.size()) == 0);
        CHECK(encodeCaptureReadResponsePayload(read, buf.data(), buf.size()) == 0);
    }
    SUBCASE("BULK_EDGE_STREAM channel, flags, epoch and word count")
    {
        BulkEdgeStreamPacket good{};
        good.count = kMaxBulkEdgeWords;
        const size_t len = encodeBulkEdgeStreamPayload(good, buf.data(), buf.size());
        REQUIRE(len == 16U + 4U * kMaxBulkEdgeWords);
        BulkEdgeStreamPacket out{};
        CHECK(decodeBulkEdgeStreamPayload(buf.data(), len, out));

        // Offset of the field, the refused value, and the same value in the packet.
        BulkEdgeStreamPacket chan = good, flags = good, epoch = good, count = good;
        chan.chan = kMaxCaptureChannels;
        flags.flags = 0x02U;
        epoch.base_tick = 1U;
        count.count = kMaxBulkEdgeWords + 1U;
        for (const auto &pkt : {chan, flags, epoch, count}) {
            CHECK(encodeBulkEdgeStreamPayload(pkt, buf.data(), buf.size()) == 0);
        }
        const std::array<std::array<uint8_t, 2>, 4> refused = {{
            {0, kMaxCaptureChannels}, {1, 0x02U}, {8, 0x01U}, {6, kMaxBulkEdgeWords + 1U},
        }};
        for (const auto &[offset, value] : refused) {
            CAPTURE(offset);
            REQUIRE(encodeBulkEdgeStreamPayload(good, buf.data(), buf.size()) == len);
            buf[offset] = value;
            CHECK_FALSE(decodeBulkEdgeStreamPayload(buf.data(), offset == 6 ? len + 4U : len, out));
        }
    }
}
