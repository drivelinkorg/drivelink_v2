#include "doctest.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>

#include "drivelink/protocol/aux_link/frame.hpp"
#include "drivelink/protocol/aux_link/mailbox.hpp"
#include "drivelink/protocol/aux_link/session.hpp"
#include "drivelink/protocol/aux_link/update.hpp"

namespace al = drivelink::protocol::aux_link;

namespace {

al::UpdateBegin sampleBegin()
{
    al::UpdateBegin b;
    b.size = 0x00012345;
    for (uint8_t i = 0; i < 32; ++i) {
        b.sha256[i] = static_cast<uint8_t>(0x10 + i);
    }
    return b;
}

} // namespace

TEST_CASE("Aux update: message ids")
{
    CHECK(al::msg::kEnterBootloaderRequest == 0x07);
    CHECK(al::msg::kUpdateBeginRequest == 0x08);
    CHECK(al::msg::kUpdateWriteRequest == 0x09);
    CHECK(al::msg::kUpdateFinishRequest == 0x0A);
    CHECK(al::msg::kUpdateStatusRequest == 0x0B);
    CHECK(al::msg::kBootAppRequest == 0x0C);
    CHECK(al::msg::kBootAppResponse == 0x8C);
    for (uint8_t id = 0x07; id <= 0x0C; ++id) {
        CHECK(al::msg::isProgramRequest(id));
        CHECK(al::msg::isRequest(id));
    }
    CHECK_FALSE(al::msg::isProgramRequest(0x06));
    CHECK_FALSE(al::msg::isProgramRequest(0x0D));
    CHECK(al::kVersion == 4);
}

TEST_CASE("Aux update: UPDATE_BEGIN round trip, exact length and malformed input")
{
    const al::UpdateBegin b = sampleBegin();
    std::array<uint8_t, 64> buf{};
    REQUIRE(al::encodeUpdateBegin(b, buf.data(), buf.size()) == al::kUpdateBeginBytes);
    CHECK(al::encodeUpdateBegin(b, buf.data(), al::kUpdateBeginBytes - 1) == 0);
    // docs/protocol/aux-link.md, "Golden frames": size 0x12345 and SHA-256 bytes 0x10..0x2F.
    const std::array<uint8_t, 4> head{0x45, 0x23, 0x01, 0x00};
    CHECK(std::equal(head.begin(), head.end(), buf.begin()));
    CHECK(buf[4] == 0x10);
    CHECK(buf[35] == 0x2F);

    al::UpdateBegin got;
    REQUIRE(al::decodeUpdateBegin(buf.data(), al::kUpdateBeginBytes, got));
    CHECK(got == b);
    CHECK_FALSE(al::decodeUpdateBegin(buf.data(), al::kUpdateBeginBytes - 1, got));
    CHECK_FALSE(al::decodeUpdateBegin(buf.data(), al::kUpdateBeginBytes + 1, got));

    al::UpdateBegin zero = b;
    zero.size = 0;
    CHECK(al::encodeUpdateBegin(zero, buf.data(), buf.size()) == 0);
    buf.fill(0);
    CHECK_FALSE(al::decodeUpdateBegin(buf.data(), al::kUpdateBeginBytes, got));
    CHECK(got == b); // unchanged on failure
}

TEST_CASE("Aux update: UPDATE_WRITE round trip and limits")
{
    const std::array<uint8_t, 4> data{0xDE, 0xAD, 0xBE, 0xEF};
    std::array<uint8_t, al::kMaxMessageBytes> buf{};
    REQUIRE(al::encodeUpdateWrite(0x400, data.data(), data.size(), buf.data(), buf.size()) == 8);
    const std::array<uint8_t, 8> golden{0x00, 0x04, 0x00, 0x00, 0xDE, 0xAD, 0xBE, 0xEF};
    CHECK(std::equal(golden.begin(), golden.end(), buf.begin()));

    al::UpdateWrite w;
    REQUIRE(al::decodeUpdateWrite(buf.data(), 8, w));
    CHECK(w.offset == 0x400);
    CHECK(w.len == 4);
    CHECK(w.bytes == buf.data() + 4);

    // A whole message: 1020 bytes after the offset.
    std::vector<uint8_t> big(al::kMaxUpdateWriteBytes, 0x5A);
    CHECK(al::encodeUpdateWrite(0, big.data(), big.size(), buf.data(), buf.size()) == al::kMaxMessageBytes);
    REQUIRE(al::decodeUpdateWrite(buf.data(), al::kMaxMessageBytes, w));
    CHECK(w.len == al::kMaxUpdateWriteBytes);
    big.push_back(0);
    CHECK(al::encodeUpdateWrite(0, big.data(), big.size(), buf.data(), buf.size()) == 0);
    CHECK(al::encodeUpdateWrite(0, data.data(), 0, buf.data(), buf.size()) == 0);
    CHECK(al::encodeUpdateWrite(0, data.data(), data.size(), buf.data(), 7) == 0);

    CHECK_FALSE(al::decodeUpdateWrite(buf.data(), 4, w)); // an offset and no bytes
    CHECK_FALSE(al::decodeUpdateWrite(buf.data(), al::kMaxMessageBytes + 1, w));
    CHECK_FALSE(al::decodeUpdateWrite(nullptr, 8, w));
}

TEST_CASE("Aux update: answers round trip and malformed input")
{
    std::array<uint8_t, 32> buf{};
    const al::UpdateAck ack{al::UpdateStatus::Offset, 0x400};
    REQUIRE(al::encodeUpdateAck(ack, buf.data(), buf.size()) == al::kUpdateAckBytes);
    const std::array<uint8_t, 5> golden{0x02, 0x00, 0x04, 0x00, 0x00};
    CHECK(std::equal(golden.begin(), golden.end(), buf.begin()));
    al::UpdateAck got;
    REQUIRE(al::decodeUpdateAck(buf.data(), al::kUpdateAckBytes, got));
    CHECK(got == ack);
    CHECK_FALSE(al::decodeUpdateAck(buf.data(), 4, got));
    CHECK_FALSE(al::decodeUpdateAck(buf.data(), 6, got));
    buf[0] = 7;
    CHECK_FALSE(al::decodeUpdateAck(buf.data(), al::kUpdateAckBytes, got));
    CHECK(al::encodeUpdateAck({static_cast<al::UpdateStatus>(7), 0}, buf.data(), buf.size()) == 0);

    al::UpdateStatus status = al::UpdateStatus::Accepted;
    REQUIRE(al::encodeUpdateResult(al::UpdateStatus::Busy, buf.data(), buf.size()) == 1);
    CHECK(buf[0] == 1);
    REQUIRE(al::decodeUpdateResult(buf.data(), 1, status));
    CHECK(status == al::UpdateStatus::Busy);
    CHECK_FALSE(al::decodeUpdateResult(buf.data(), 2, status));
    buf[0] = 9;
    CHECK_FALSE(al::decodeUpdateResult(buf.data(), 1, status));
    CHECK(al::encodeUpdateResult(al::UpdateStatus::Flash, buf.data(), 0) == 0);
}

TEST_CASE("Aux update: UPDATE_STATUS report round trip, golden bytes and malformed input")
{
    al::UpdateReport r;
    r.state = al::UpdateState::Receiving;
    r.hold_reason = al::HoldReason::NoRecord;
    r.size = 0x12345;
    r.next_offset = 0x400;
    r.erase_done = 5;
    r.erase_total = 5;
    std::array<uint8_t, 32> buf{};
    REQUIRE(al::encodeUpdateReport(r, buf.data(), buf.size()) == al::kUpdateReportBytes);
    CHECK(al::encodeUpdateReport(r, buf.data(), al::kUpdateReportBytes - 1) == 0);
    // docs/protocol/aux-link.md, "Golden frames".
    const std::array<uint8_t, 18> golden{0x00, 0x02, 0x03, 0x45, 0x23, 0x01, 0x00, 0x00, 0x04,
                                         0x00, 0x00, 0x05, 0x05, 0x00, 0x00, 0x00, 0x00, 0x00};
    CHECK(std::equal(golden.begin(), golden.end(), buf.begin()));

    al::UpdateReport got;
    REQUIRE(al::decodeUpdateReport(buf.data(), al::kUpdateReportBytes, got));
    CHECK(got == r);
    CHECK_FALSE(al::decodeUpdateReport(buf.data(), al::kUpdateReportBytes - 1, got));
    CHECK_FALSE(al::decodeUpdateReport(buf.data(), al::kUpdateReportBytes + 1, got));

    for (const size_t field : {size_t{0}, size_t{1}, size_t{2}, size_t{13}}) {
        auto bad = golden;
        bad[field] = 0x7F;
        CHECK_FALSE(al::decodeUpdateReport(bad.data(), bad.size(), got));
    }
    al::UpdateReport invalid = r;
    invalid.hold_reason = static_cast<al::HoldReason>(6);
    CHECK(al::encodeUpdateReport(invalid, buf.data(), buf.size()) == 0);
}

TEST_CASE("Aux update: golden UPDATE_STATUS request frame")
{
    // docs/protocol/aux-link.md, "Golden frames": node 0, mailbox SEQ 1, the
    // empty request as FSEQ 1's one (last) fragment.
    al::Fragment f;
    f.fseq = 1;
    f.msg_id = al::msg::kUpdateStatusRequest;
    f.index = 0;
    f.last = true;
    f.len = 0;
    std::array<uint8_t, al::kMailboxFrameBytes> wire{};
    REQUIRE(al::encodeMailbox(wire.data(), wire.size(), {al::Kind::MailboxRequest, 0, 1}, f) == 32);
    std::array<uint8_t, 32> golden{0x04, 0x02, 0x00, 0x01, 0x01, 0x00, 0x0B, 0x80, 0x00};
    golden[30] = 0x7E;
    golden[31] = 0x24;
    CHECK(wire == golden);
}
