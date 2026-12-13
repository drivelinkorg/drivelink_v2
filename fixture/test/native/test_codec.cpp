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

    SUBCASE("corrupted CRC and truncated frames are rejected")
    {
        const size_t n = encodeFrame(
            static_cast<uint8_t>(MsgType::HelloReq), 1, 0, nullptr, 0, wire.data(), wire.size());
        REQUIRE(n == 8);
        wire[n - 2U] ^= 0x01U; // flip CRC bit
        DecodedFrame frame{};
        CHECK_FALSE(decodeFrame(wire.data(), n - 1U, scratch.data(), scratch.size(), frame));

        CHECK_FALSE(decodeFrame(wire.data(), 2, scratch.data(), scratch.size(), frame));
    }
}

TEST_CASE("fixture control payload encode and decode round-trips")
{
    std::array<uint8_t, kMaxPayload> buf{};

    SUBCASE("HELLO_RSP")
    {
        HelloResponse rsp{};
        rsp.status = Status::Ok;
        rsp.proto_ver = kProtocolVersion;
        rsp.sys_clk_hz = 150000000U;
        rsp.capabilities = CapResetLines | CapSelfQual | CapRebootBootsel;
        rsp.board_id = {0x4B, 0xDA, 0x4C, 0x05, 0x1B, 0x11, 0x5D, 0xBB};
        const char *ver = "0.3.2+g1234567";
        rsp.fw_ver_len = static_cast<uint8_t>(std::strlen(ver));
        std::memcpy(rsp.fw_ver.data(), ver, rsp.fw_ver_len);
        rsp.channel_count = 2;
        rsp.channels[0] = {static_cast<uint8_t>(ChannelRole::LoopTx0), static_cast<uint8_t>(ChannelKind::SelfQualTx), 0, 0xFF};
        rsp.channels[1] = {static_cast<uint8_t>(ChannelRole::MainEn), static_cast<uint8_t>(ChannelKind::ResetOd), 18, 19};

        const size_t plen = encodeHelloPayload(rsp, buf.data(), buf.size());
        REQUIRE(plen > 0);
        HelloResponse out{};
        REQUIRE(decodeHelloPayload(buf.data(), plen, out));
        CHECK(out.status == Status::Ok);
        CHECK(out.proto_ver == 1);
        CHECK(out.sys_clk_hz == 150000000U);
        CHECK(out.capabilities == rsp.capabilities);
        CHECK(out.board_id == rsp.board_id);
        CHECK(out.fw_ver_len == rsp.fw_ver_len);
        CHECK(std::memcmp(out.fw_ver.data(), ver, out.fw_ver_len) == 0);
        REQUIRE(out.channel_count == 2);
        CHECK(out.channels[0].pin_a == 0);
        CHECK(out.channels[1].role_id == static_cast<uint8_t>(ChannelRole::MainEn));
        CHECK(out.channels[1].pin_b == 19);

        // Truncated payload is rejected.
        CHECK_FALSE(decodeHelloPayload(buf.data(), plen - 1U, out));
    }

    SUBCASE("RESET_TARGET_RSP")
    {
        ResetTargetResponse rsp{Status::Ok, 1, 0x03};
        const size_t plen = encodeResetTargetResponsePayload(rsp, buf.data(), buf.size());
        REQUIRE(plen == 3);
        ResetTargetResponse out{};
        REQUIRE(decodeResetTargetResponsePayload(buf.data(), plen, out));
        CHECK(out.status == Status::Ok);
        CHECK(out.target_id == 1);
        CHECK(out.lines_state == 0x03);
    }

    SUBCASE("SELF_QUAL_RSP")
    {
        SelfQualResponse rsp{};
        rsp.status = Status::Ok;
        rsp.overall_pass = 1;
        rsp.pwm_count = 3;
        rsp.pwm[0] = {1000, 500000, 150000, 75000, 20, 1};
        rsp.pwm[1] = {20000, 250000, 7500, 1875, 100, 1};
        rsp.pwm[2] = {100000, 750000, 1500, 1125, 200, 1};
        rsp.quad_count = 2;
        rsp.quad[0] = {1000, 24, 600000, 150000, 1, 1};
        rsp.quad[1] = {50000, 200, 12000, 3000, -1, 1};

        const size_t plen = encodeSelfQualPayload(rsp, buf.data(), buf.size());
        REQUIRE(plen == 103);
        SelfQualResponse out{};
        REQUIRE(decodeSelfQualPayload(buf.data(), plen, out));
        CHECK(out.overall_pass == 1);
        REQUIRE(out.pwm_count == 3);
        CHECK(out.pwm[2].target_hz == 100000U);
        CHECK(out.pwm[2].measured_high_ticks == 1125U);
        REQUIRE(out.quad_count == 2);
        CHECK(out.quad[1].direction == -1);
        CHECK(out.quad[1].phase_ticks == 3000U);
    }

    SUBCASE("REBOOT_TO_BOOTSEL_REQ")
    {
        const size_t plen = encodeRebootToBootselPayload(kRebootToBootselMagic, buf.data(), buf.size());
        REQUIRE(plen == 4);
        uint32_t magic = 0;
        REQUIRE(decodeRebootToBootselPayload(buf.data(), plen, magic));
        CHECK(magic == kRebootToBootselMagic);
    }
}
