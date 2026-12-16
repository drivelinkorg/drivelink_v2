#include "doctest.h"

#include "drivelink/fixture/codec.hpp"
#include "drivelink/fixture/crc16.hpp"

#include <array>
#include <cstring>

using namespace drivelink::fixture;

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

    SUBCASE("GET_CLOCK_RSP")
    {
        GetClockResponse rsp{Status::Ok, 0x0123456789ABCDEFULL, 150000000U};
        const size_t plen = encodeGetClockResponsePayload(rsp, buf.data(), buf.size());
        REQUIRE(plen == 13);
        GetClockResponse out{};
        REQUIRE(decodeGetClockResponsePayload(buf.data(), plen, out));
        CHECK(out.status == Status::Ok);
        CHECK(out.uptime_us == rsp.uptime_us);
        CHECK(out.sys_clk_hz == 150000000U);
    }

    SUBCASE("GPIO_CONFIG / READ / WRITE round-trips")
    {
        GpioConfigRequest creq{9, GpioMode::Output, 1};
        REQUIRE(encodeGpioConfigPayload(creq, buf.data(), buf.size()) == 3);
        GpioConfigRequest cout{};
        REQUIRE(decodeGpioConfigPayload(buf.data(), 3, cout));
        CHECK(cout.pin == 9);
        CHECK(cout.mode == GpioMode::Output);
        CHECK(cout.initial_level == 1);

        GpioConfigResponse crsp{Status::Ok, 9, GpioMode::Output, 1};
        REQUIRE(encodeGpioConfigResponsePayload(crsp, buf.data(), buf.size()) == 4);
        GpioConfigResponse crspout{};
        REQUIRE(decodeGpioConfigResponsePayload(buf.data(), 4, crspout));
        CHECK(crspout.level == 1);

        GpioReadRequest rreq{0x000001C0U};
        REQUIRE(encodeGpioReadPayload(rreq, buf.data(), buf.size()) == 4);
        GpioReadRequest rout{};
        REQUIRE(decodeGpioReadPayload(buf.data(), 4, rout));
        CHECK(rout.pin_mask == 0x000001C0U);

        GpioReadResponse rrsp{Status::Ok, 0x00000040U, 987654ULL};
        REQUIRE(encodeGpioReadResponsePayload(rrsp, buf.data(), buf.size()) == 13);
        GpioReadResponse rrspout{};
        REQUIRE(decodeGpioReadResponsePayload(buf.data(), 13, rrspout));
        CHECK(rrspout.levels_mask == 0x00000040U);
        CHECK(rrspout.uptime_us == 987654ULL);

        GpioWriteRequest wreq{9, 0};
        REQUIRE(encodeGpioWritePayload(wreq, buf.data(), buf.size()) == 2);
        GpioWriteRequest wout{};
        REQUIRE(decodeGpioWritePayload(buf.data(), 2, wout));
        CHECK(wout.pin == 9);
        CHECK(wout.level == 0);

        GpioWriteResponse wrsp{Status::Ok, 9, 0, 123456ULL};
        REQUIRE(encodeGpioWriteResponsePayload(wrsp, buf.data(), buf.size()) == 11);
        GpioWriteResponse wrspout{};
        REQUIRE(decodeGpioWriteResponsePayload(buf.data(), 11, wrspout));
        CHECK(wrspout.uptime_us == 123456ULL);
    }

    SUBCASE("QUAD_START / STOP / STATUS / GLITCH round-trips")
    {
        QuadStartRequest qreq{800000U, -1, 70000U, 400U, 1000U, 0x01U, static_cast<uint8_t>(TargetId::H723)};
        REQUIRE(encodeQuadStartPayload(qreq, buf.data(), buf.size()) == 19);
        QuadStartRequest qout{};
        REQUIRE(decodeQuadStartPayload(buf.data(), 19, qout));
        CHECK(qout.edge_hz == 800000U);
        CHECK(qout.dir == -1);
        CHECK(qout.edge_count == 70000U);
        CHECK(qout.glitch_width_ns == 400U);
        CHECK(qout.glitch_every_n == 1000U);
        CHECK(qout.glitch_chan_mask == 0x01U);
        CHECK(qout.target_id == static_cast<uint8_t>(TargetId::H723));
        CHECK_FALSE(decodeQuadStartPayload(buf.data(), 18, qout));

        QuadStartResponse qsrsp{Status::Ok, 100000U, 400U, 555555ULL};
        REQUIRE(encodeQuadStartResponsePayload(qsrsp, buf.data(), buf.size()) == 17);
        QuadStartResponse qsout{};
        REQUIRE(decodeQuadStartResponsePayload(buf.data(), 17, qsout));
        CHECK(qsout.actual_edge_hz == 100000U);

        QuadStopResponse stoprsp{Status::Ok, 70000ULL, 70U, 0U};
        REQUIRE(encodeQuadStopResponsePayload(stoprsp, buf.data(), buf.size()) == 17);
        QuadStopResponse stopout{};
        REQUIRE(decodeQuadStopResponsePayload(buf.data(), 17, stopout));
        CHECK(stopout.edges_emitted == 70000ULL);
        CHECK(stopout.glitches_emitted == 70U);
        CHECK(stopout.tx_underrun_count == 0U);

        QuadStatusResponse strsp{Status::Ok, 1, 12345ULL, 3U, 0U};
        REQUIRE(encodeQuadStatusResponsePayload(strsp, buf.data(), buf.size()) == 18);
        QuadStatusResponse stout{};
        REQUIRE(decodeQuadStatusResponsePayload(buf.data(), 18, stout));
        CHECK(stout.active == 1);
        CHECK(stout.edges_emitted == 12345ULL);

        QuadGlitchRequest greq{0x03U, 500U, 5000U, 20U, static_cast<uint8_t>(TargetId::H723)};
        REQUIRE(encodeQuadGlitchPayload(greq, buf.data(), buf.size()) == 12);
        QuadGlitchRequest gout{};
        REQUIRE(decodeQuadGlitchPayload(buf.data(), 12, gout));
        CHECK(gout.count == 20U);
        CHECK(gout.target_id == static_cast<uint8_t>(TargetId::H723));
        CHECK_FALSE(decodeQuadGlitchPayload(buf.data(), 11, gout));

        QuadGlitchResponse grsp{Status::Ok, 500U, 20U, 0U};
        REQUIRE(encodeQuadGlitchResponsePayload(grsp, buf.data(), buf.size()) == 11);
        QuadGlitchResponse grout{};
        REQUIRE(decodeQuadGlitchResponsePayload(buf.data(), 11, grout));
        CHECK(grout.emitted == 20U);
    }

    SUBCASE("CAPTURE_START / STOP / READ and BULK_EDGE_STREAM round-trips")
    {
        CaptureStartResponse csrsp{Status::Ok, 0x07U, 777777ULL, 0x02U};
        REQUIRE(encodeCaptureStartResponsePayload(csrsp, buf.data(), buf.size()) == 11);
        CaptureStartResponse csout{};
        REQUIRE(decodeCaptureStartResponsePayload(buf.data(), 11, csout));
        CHECK(csout.active_mask == 0x07U);
        CHECK(csout.initial_levels == 0x02U);

        CaptureStopResponse stoprsp{};
        stoprsp.status = Status::Ok;
        stoprsp.stop_uptime_us = 888888ULL;
        stoprsp.count = 2;
        stoprsp.channels[0] = {0, 0, 0, 0, 200, 100, 1199, 1201, 120000ULL, 599, 601, 60000ULL};
        stoprsp.channels[1] = {1, 1, 0, 0, 1, 0, 0, 0, 0ULL, 0, 0, 0ULL};
        const size_t slen = encodeCaptureStopResponsePayload(stoprsp, buf.data(), buf.size());
        REQUIRE(slen == 10U + 2U * 47U);
        CaptureStopResponse stopout{};
        REQUIRE(decodeCaptureStopResponsePayload(buf.data(), slen, stopout));
        REQUIRE(stopout.count == 2);
        CHECK(stopout.channels[0].period_sum_ticks == 120000ULL);
        CHECK(stopout.channels[1].initial_level == 1);

        CaptureReadRequest crreq{0x01U, 1U};
        REQUIRE(encodeCaptureReadPayload(crreq, buf.data(), buf.size()) == 2);
        CaptureReadRequest crout{};
        REQUIRE(decodeCaptureReadPayload(buf.data(), 2, crout));
        CHECK(crout.reset_summary == 1U);

        CaptureReadResponse crrsp{Status::Ok, 999999ULL, 1, {stoprsp.channels[0]}};
        const size_t rlen = encodeCaptureReadResponsePayload(crrsp, buf.data(), buf.size());
        REQUIRE(rlen == 10U + 47U);
        CaptureReadResponse crspout{};
        REQUIRE(decodeCaptureReadResponsePayload(buf.data(), rlen, crspout));
        CHECK(crspout.channels[0].high_sum_ticks == 60000ULL);

        BulkEdgeStreamPacket bpkt{};
        bpkt.chan = 6;
        bpkt.flags = BulkEdgeFinalFlush;
        bpkt.dropped = 0;
        bpkt.count = 3;
        bpkt.base_tick = 0x0000000100000000ULL;
        bpkt.raw_words[0] = 0x80000064U;
        bpkt.raw_words[1] = 0x000003E8U;
        bpkt.raw_words[2] = 0x800007D0U;
        const size_t blen = encodeBulkEdgeStreamPayload(bpkt, buf.data(), buf.size());
        REQUIRE(blen == 16U + 12U);
        BulkEdgeStreamPacket bout{};
        REQUIRE(decodeBulkEdgeStreamPayload(buf.data(), blen, bout));
        CHECK(bout.flags == BulkEdgeFinalFlush);
        CHECK(bout.base_tick == 0x0000000100000000ULL);
        REQUIRE(bout.count == 3);
        CHECK(bout.raw_words[1] == 0x000003E8U);
    }
}
