#include <doctest.h>

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "drivelink/aux_bootloader/boot_decision.hpp"
#include "drivelink/aux_bootloader/record.hpp"
#include "drivelink/aux_bootloader/shared_block.hpp"
#include "drivelink/aux_bootloader/updater.hpp"
#include "drivelink/protocol/app_descriptor.hpp"
#include "bootloader_fakes.hpp"

using namespace drivelink::aux_bootloader;
using namespace aux_test;
namespace aux_common = drivelink::aux_common;
namespace link = drivelink::protocol::aux_link;
namespace protocol = drivelink::protocol;

namespace {

/// The F411's app and record regions, scaled down: sectors of 1, 4 and 8 KB.
struct Rig {
    FakeSectoredFlash app{{1024, 4096, 8192, 8192}};
    FakeSectoredFlash records;
    FakeActions actions;
    UpdaterConfig config{kMcu, kBoard};
    Updater updater{app, records, config, actions};
    TimeUs now = 1000;

    explicit Rig(uint32_t record_bytes = 16384) : records({record_bytes}) {}

    aux_common::ProgramAnswer call(uint8_t id, std::span<const uint8_t> body, std::vector<uint8_t> &out)
    {
        out.assign(link::kMaxMessageBytes, 0);
        const auto answer = updater.handle(id, body.data(), body.size(), out, now);
        out.resize(answer.len);
        return answer;
    }

    link::UpdateAck begin(uint32_t size, const protocol::Sha256Digest &sha)
    {
        link::UpdateBegin req{size, sha};
        std::array<uint8_t, link::kUpdateBeginBytes> body{};
        REQUIRE(link::encodeUpdateBegin(req, body.data(), body.size()) == body.size());
        return ackOf(link::msg::kUpdateBeginRequest, body);
    }

    link::UpdateAck write(uint32_t offset, std::span<const uint8_t> bytes)
    {
        std::vector<uint8_t> body(4U + bytes.size());
        REQUIRE(link::encodeUpdateWrite(offset, bytes.data(), bytes.size(), body.data(), body.size()) == body.size());
        return ackOf(link::msg::kUpdateWriteRequest, body);
    }

    link::UpdateStatus result(uint8_t id)
    {
        std::vector<uint8_t> out;
        const auto answer = call(id, {}, out);
        REQUIRE(answer.kind == aux_common::ProgramAnswer::Kind::Response);
        link::UpdateStatus status{};
        REQUIRE(link::decodeUpdateResult(out.data(), out.size(), status));
        return status;
    }

    link::UpdateReport status()
    {
        std::vector<uint8_t> out;
        (void)call(link::msg::kUpdateStatusRequest, {}, out);
        link::UpdateReport report;
        REQUIRE(link::decodeUpdateReport(out.data(), out.size(), report));
        return report;
    }

    /// poll() until the flash work is done (at most `limit` calls).
    int settle(int limit = 100000)
    {
        int polls = 0;
        while (updater.busy() && polls < limit) {
            updater.poll(now);
            now += 100;
            ++polls;
        }
        return polls;
    }

    /// A whole update of `image`, announced with its SHA-256 or `sha`; the final state.
    link::UpdateState install(const std::vector<uint8_t> &image, std::optional<protocol::Sha256Digest> sha = {},
                              size_t chunk = link::kMaxUpdateWriteBytes)
    {
        REQUIRE(begin(static_cast<uint32_t>(image.size()), sha.value_or(protocol::sha256(image))).status ==
                link::UpdateStatus::Accepted);
        settle();
        for (size_t off = 0; off < image.size(); off += chunk) {
            const size_t n = std::min(chunk, image.size() - off);
            REQUIRE(write(static_cast<uint32_t>(off), std::span(image).subspan(off, n)).status ==
                    link::UpdateStatus::Accepted);
            settle();
        }
        REQUIRE(result(link::msg::kUpdateFinishRequest) == link::UpdateStatus::Accepted);
        settle();
        return updater.state();
    }

private:
    link::UpdateAck ackOf(uint8_t id, std::span<const uint8_t> body)
    {
        std::vector<uint8_t> out;
        const auto answer = call(id, body, out);
        REQUIRE(answer.kind == aux_common::ProgramAnswer::Kind::Response);
        link::UpdateAck ack;
        REQUIRE(link::decodeUpdateAck(out.data(), out.size(), ack));
        return ack;
    }
};

bool startsWith(const std::vector<uint8_t> &flash, const std::vector<uint8_t> &image)
{
    return flash.size() >= image.size() && std::equal(image.begin(), image.end(), flash.begin());
}

/// The steps of one update: each request, then each poll.
struct Script {
    Rig &rig;
    const std::vector<uint8_t> &image;
    int budget;
    bool spend()
    {
        if (budget == 0) {
            return false;
        }
        --budget;
        return true;
    }
    /// Run the update until the budget runs out; true if it finished.
    bool run()
    {
        const auto settle = [this] {
            while (rig.updater.busy()) {
                if (!spend()) {
                    return false;
                }
                rig.updater.poll(rig.now);
                rig.now += 100;
            }
            return true;
        };
        if (!spend()) {
            return false;
        }
        rig.begin(static_cast<uint32_t>(image.size()), protocol::sha256(image));
        if (!settle()) {
            return false;
        }
        for (size_t off = 0; off < image.size(); off += 1020) {
            if (!spend()) {
                return false;
            }
            rig.write(static_cast<uint32_t>(off), std::span(image).subspan(off, std::min<size_t>(1020, image.size() - off)));
            if (!settle()) {
                return false;
            }
        }
        if (!spend()) {
            return false;
        }
        (void)rig.result(link::msg::kUpdateFinishRequest); // the next boot shows how it went
        return settle();
    }
};

/// The boot after a power cut in an update from `old_image` to `new_image`:
/// it starts one of them whole, or holds and takes a new update.
enum class AfterCut : uint8_t { Old, New, Hold };

AfterCut bootAfterCut(const FakeSectoredFlash &app, const FakeSectoredFlash &records,
                      const std::vector<uint8_t> &old_image, const std::vector<uint8_t> &new_image)
{
    Rig boot(records.capacity());
    boot.app.bytes = app.bytes;
    boot.records.bytes = records.bytes;
    const link::HoldReason hold = boot.updater.checkImage();
    if (hold == link::HoldReason::None) {
        ImageRecord newest;
        REQUIRE(boot.updater.loadRecord(newest) == RecordState::Valid);
        const bool is_old = startsWith(boot.app.bytes, old_image) && newest.sha256 == protocol::sha256(old_image);
        const bool is_new = startsWith(boot.app.bytes, new_image) && newest.sha256 == protocol::sha256(new_image);
        CHECK((is_old || is_new));
        return is_old ? AfterCut::Old : AfterCut::New;
    }
    // Never BadImage: the record is invalid before the image changes.
    CHECK((hold == link::HoldReason::Interrupted || hold == link::HoldReason::NoRecord));
    boot.updater.hold(hold, boot.now);
    CHECK(boot.install(new_image) == link::UpdateState::Installed);
    CHECK(boot.updater.checkImage() == link::HoldReason::None);
    CHECK(startsWith(boot.app.bytes, new_image));
    return AfterCut::Hold;
}

} // namespace

TEST_CASE("Bootloader shared block: a request counts once and only with its check; the handoff has a CRC")
{
    SharedBlock block;
    CHECK(takeRequest(block) == Request::None);
    setRequest(block, Request::Enter);
    CHECK(takeRequest(block) == Request::Enter);
    CHECK(takeRequest(block) == Request::None); // taken
    setRequest(block, Request::Launch);
    block.request_check ^= 1U; // SRAM garbage after a power-on
    CHECK(takeRequest(block) == Request::None);
    block.request = 0x12345678U;
    block.request_check = ~0x12345678U; // checked, but no request
    CHECK(takeRequest(block) == Request::None);

    Handoff h;
    h.rcc_csr = rcc_csr::kPinRstf;
    h.flags = handoff_flag::kWindow;
    h.sha_us = 9000;
    h.image_size = 70000;
    h.version = packVersion(0, 10, 1);
    writeHandoff(block, h);
    Handoff back;
    REQUIRE(readHandoff(block, back));
    CHECK(back.magic == kHandoffMagic);
    CHECK(back.rcc_csr == h.rcc_csr);
    CHECK(back.flags == h.flags);
    CHECK(back.image_size == 70000U);
    CHECK(back.version == 0x000A01U);
    block.handoff.sha_us ^= 4U;
    CHECK_FALSE(readHandoff(block, back));
    writeHandoff(block, h);
    clearHandoff(block);
    CHECK_FALSE(readHandoff(block, back));
}

TEST_CASE("Bootloader entry decision for every reset flag combination and request")
{
    const std::array<Request, 4> requests{Request::None, Request::Enter, Request::Launch, static_cast<Request>(7)};
    for (uint32_t flags = 0; flags < 128U; ++flags) {
        const uint32_t csr = (flags << 25) | 0x3U; // the LSI bits below are ignored
        const bool pin_only = flags == (rcc_csr::kPinRstf >> 25);
        CHECK(pinResetOnly(csr) == pin_only);
        for (const Request request : requests) {
            CAPTURE(flags);
            CAPTURE(static_cast<uint32_t>(request));
            const EntryDecision d = entryDecision(csr, request);
            switch (request) {
            case Request::Launch:
                CHECK(d.entry == Entry::Launch);
                CHECK_FALSE(d.window);
                break;
            case Request::Enter:
                CHECK(d.entry == Entry::Hold);
                CHECK(d.reason == link::HoldReason::Requested);
                CHECK_FALSE(d.window);
                break;
            default:
                CHECK(d.entry == Entry::CheckImage);
                CHECK(d.window == pin_only);
                break;
            }
        }
    }
}

namespace {

/// RCC_CSR as RM0383 §6.3.18 has it: each reset adds its flags, and only
/// RMVF (or a power reset) clears them.
struct StickyFlags final : ResetFlags {
    uint32_t csr = 0;
    uint32_t take() override
    {
        const uint32_t read = csr;
        csr = 0;
        return read;
    }
};

} // namespace

TEST_CASE("Bootloader start: the reset that launches the app doesn't hide a later NRST pulse")
{
    SharedBlock shared;
    StickyFlags flags;
    // A power-up, the software reset with a Launch request (it drives NRST
    // too), then NRST pulses while the app runs.
    flags.csr = rcc_csr::kPorRstf | rcc_csr::kBorRstf | rcc_csr::kPinRstf;
    BootStart start = startBoot(shared, flags);
    CHECK(start.csr == (rcc_csr::kPorRstf | rcc_csr::kBorRstf | rcc_csr::kPinRstf));
    CHECK(start.decision.entry == Entry::CheckImage);
    CHECK_FALSE(start.decision.window);
    for (int pulse = 0; pulse < 2; ++pulse) {
        CAPTURE(pulse);
        setRequest(shared, Request::Launch);
        flags.csr |= rcc_csr::kSftRstf | rcc_csr::kPinRstf;
        CHECK(startBoot(shared, flags).decision.entry == Entry::Launch);
        CHECK(flags.csr == 0U);

        flags.csr |= rcc_csr::kPinRstf;
        start = startBoot(shared, flags);
        CHECK(start.csr == rcc_csr::kPinRstf);
        CHECK(start.decision.entry == Entry::CheckImage);
        CHECK(start.decision.window);
    }
    // ENTER_BOOTLOADER's reset holds and clears them as well.
    setRequest(shared, Request::Enter);
    flags.csr |= rcc_csr::kSftRstf;
    CHECK(startBoot(shared, flags).decision.entry == Entry::Hold);
    CHECK(flags.csr == 0U);
}

TEST_CASE("Bootloader image decision")
{
    CHECK(imageDecision(RecordState::None, true) == link::HoldReason::NoRecord);
    CHECK(imageDecision(RecordState::None, false) == link::HoldReason::NoRecord);
    CHECK(imageDecision(RecordState::Invalidated, true) == link::HoldReason::Interrupted);
    CHECK(imageDecision(RecordState::Valid, false) == link::HoldReason::BadImage);
    CHECK(imageDecision(RecordState::Valid, true) == link::HoldReason::None);
}

TEST_CASE("Bootloader record: encoding, damaged slots, newest wins, the next slot after the last one in use")
{
    ImageRecord rec{70000, protocol::sha256(makeImage(1024, 1))};
    const auto bytes = encodeRecord(rec);
    CHECK(bytes[0] == 0x44);
    CHECK(bytes[4] == kRecordFormat);
    ImageRecord back;
    REQUIRE(decodeRecord(bytes, back));
    CHECK(back == rec);
    for (size_t i = 0; i < bytes.size(); ++i) {
        auto bad = bytes;
        bad[i] ^= 0x10U;
        CHECK_FALSE(decodeRecord(bad, back));
    }
    std::array<uint8_t, kRecordBytes> free{};
    free.fill(0xFF);
    CHECK_FALSE(decodeRecord(free, back));

    // The same bytes tools/bench_fw.py writes for an app flashed over ROM DFU
    // (test_bench_fw.py's golden record).
    std::vector<uint8_t> app(1024);
    for (size_t i = 0; i < app.size(); ++i) {
        app[i] = static_cast<uint8_t>(i);
    }
    const auto golden = encodeRecord(ImageRecord{1024, protocol::sha256(app)});
    const std::array<uint8_t, kRecordBytes> expected{
        0x44, 0x4c, 0x49, 0x52, 0x01, 0x00, 0x00, 0x00, 0x00, 0x04, 0x00, 0x00, 0x78, 0x5b, 0x07, 0x51,
        0xfc, 0x2c, 0x53, 0xdc, 0x14, 0xa4, 0xce, 0x3d, 0x80, 0x0e, 0x69, 0xef, 0x9c, 0xe1, 0x00, 0x9e,
        0xb3, 0x27, 0xcc, 0xf4, 0x58, 0xaf, 0xe0, 0x9c, 0x24, 0x2c, 0x26, 0xc9, 0x59, 0x73, 0x2d, 0xce};
    CHECK(golden == expected);

    FakeSectoredFlash flash({kRecordBytes * 6U});
    RecordLog log(flash);
    ImageRecord newest;
    CHECK(log.load(newest) == RecordState::None);
    CHECK(log.slots() == 6U);
    REQUIRE(log.append(rec));
    REQUIRE(log.append(ImageRecord{}));
    CHECK(log.load(newest) == RecordState::Invalidated);
    const ImageRecord second{1234, protocol::sha256(makeImage(1024, 2))};
    REQUIRE(log.append(second));
    CHECK(log.load(newest) == RecordState::Valid);
    CHECK(newest == second);

    // A record cut short is skipped; the previous one still counts.
    const auto third = encodeRecord(ImageRecord{});
    std::copy_n(third.begin(), 20, flash.bytes.begin() + 3 * kRecordBytes);
    CHECK(log.load(newest) == RecordState::Valid);
    CHECK(newest == second);
    // A free slot before a damaged one (an erase cut short) is not reused.
    flash.bytes[5 * kRecordBytes] = 0x00;
    CHECK(log.load(newest) == RecordState::Valid);
    CHECK(log.full());
    CHECK_FALSE(log.append(rec));
    CHECK(flash.overwrites == 0);
}

TEST_CASE("Bootloader update: a whole update, the report at each stage, the record and the boot check")
{
    Rig rig;
    CHECK(rig.updater.checkImage() == link::HoldReason::NoRecord);
    rig.updater.hold(link::HoldReason::NoRecord, rig.now);
    CHECK(rig.updater.program() == link::Program::Bootloader);

    const auto image = makeImage(6001, 3); // the last write is not whole words
    const auto sha = protocol::sha256(image);
    auto ack = rig.begin(6001, sha);
    CHECK(ack.status == link::UpdateStatus::Accepted);
    CHECK(ack.next_offset == 0U);
    auto report = rig.status();
    CHECK(report.state == link::UpdateState::Erasing);
    CHECK(report.hold_reason == link::HoldReason::NoRecord);
    CHECK(report.size == 6001U);
    CHECK(report.erase_total == 3U); // 1 + 4 + 8 KB cover 6001 bytes
    CHECK(rig.settle() > 0);
    report = rig.status();
    CHECK(report.state == link::UpdateState::Receiving);
    CHECK(report.erase_done == 3U);
    CHECK(rig.app.erases == 3);

    for (uint32_t off = 0; off < 6001U; off += 1020U) {
        const size_t n = std::min<size_t>(1020U, 6001U - off);
        ack = rig.write(off, std::span(image).subspan(off, n));
        CHECK(ack.status == link::UpdateStatus::Accepted);
        CHECK(ack.next_offset == off + n);
        CHECK(rig.status().state == link::UpdateState::Programming);
        CHECK(rig.settle() == 8); // 1020 bytes in 128-byte slices
    }
    CHECK(rig.status().state == link::UpdateState::Receiving);
    CHECK(rig.status().next_offset == 6001U);
    CHECK(rig.result(link::msg::kUpdateFinishRequest) == link::UpdateStatus::Accepted);
    CHECK(rig.status().state == link::UpdateState::Verifying);
    rig.settle();
    report = rig.status();
    CHECK(report.state == link::UpdateState::Installed);
    CHECK(report.error == link::UpdateError::None);
    CHECK(startsWith(rig.app.bytes, image));
    CHECK(rig.app.overwrites == 0);
    // FINISH again (its answer was lost) still says Accepted.
    CHECK(rig.result(link::msg::kUpdateFinishRequest) == link::UpdateStatus::Accepted);

    ImageRecord newest;
    CHECK(rig.updater.loadRecord(newest) == RecordState::Valid);
    CHECK(newest.size == 6001U);
    CHECK(newest.sha256 == sha);
    CHECK(rig.updater.checkImage() == link::HoldReason::None);
    protocol::Sha256Digest digest{};
    std::array<uint8_t, 100> scratch{};
    REQUIRE(imageSha256(rig.app, 6001, scratch, digest));
    CHECK(digest == sha);
}

TEST_CASE("Bootloader update: write offsets, lengths, resends and malformed bodies")
{
    Rig rig;
    const auto image = makeImage(3000, 4);
    REQUIRE(rig.begin(3000, protocol::sha256(image)).status == link::UpdateStatus::Accepted);
    // Before the erase is done every request but STATUS waits.
    CHECK(rig.write(0, std::span(image).first(16)).status == link::UpdateStatus::Busy);
    CHECK(rig.result(link::msg::kUpdateFinishRequest) == link::UpdateStatus::Busy);
    CHECK(rig.result(link::msg::kBootAppRequest) == link::UpdateStatus::Busy);
    CHECK(rig.begin(3000, protocol::sha256(image)).status == link::UpdateStatus::Busy);
    rig.settle();

    auto ack = rig.write(4, std::span(image).subspan(4, 16)); // skips bytes
    CHECK(ack.status == link::UpdateStatus::Offset);
    CHECK(ack.next_offset == 0U);
    CHECK(rig.write(0, std::span(image).first(6)).status == link::UpdateStatus::Offset); // not words, not the end
    CHECK(rig.write(0, std::span(image).first(1000)).status == link::UpdateStatus::Accepted);
    CHECK(rig.write(1000, std::span(image).subspan(1000, 16)).status == link::UpdateStatus::Busy);
    rig.settle();
    // A resend (its answer was lost) of the same bytes, and of other bytes.
    ack = rig.write(0, std::span(image).first(1000));
    CHECK(ack.status == link::UpdateStatus::Accepted);
    CHECK(ack.next_offset == 1000U);
    auto other = std::vector<uint8_t>(image.begin(), image.begin() + 1000);
    other[500] ^= 1U;
    CHECK(rig.write(0, other).status == link::UpdateStatus::Offset);
    CHECK(rig.write(996, std::span(image).subspan(996, 8)).status == link::UpdateStatus::Offset); // overlaps
    CHECK(rig.result(link::msg::kUpdateFinishRequest) == link::UpdateStatus::Offset); // not all there
    CHECK(rig.write(2000, std::span(image).subspan(2000, 1000)).status == link::UpdateStatus::Offset);
    CHECK(rig.write(1000, std::span(image).subspan(1000, 1000)).status == link::UpdateStatus::Accepted);
    rig.settle();
    std::vector<uint8_t> past(1004, 0);
    CHECK(rig.write(2000, past).status == link::UpdateStatus::Offset); // past the size
    CHECK(rig.app.overwrites == 0);

    std::vector<uint8_t> out;
    const std::array<uint8_t, 3> junk{1, 2, 3};
    CHECK(rig.call(link::msg::kUpdateBeginRequest, junk, out).reason == link::RejectReason::Malformed);
    CHECK(rig.call(link::msg::kUpdateWriteRequest, junk, out).reason == link::RejectReason::Malformed);
    for (const uint8_t id : {link::msg::kEnterBootloaderRequest, link::msg::kUpdateFinishRequest,
                             link::msg::kUpdateStatusRequest, link::msg::kBootAppRequest}) {
        const auto answer = rig.call(id, junk, out);
        CHECK(answer.kind == aux_common::ProgramAnswer::Kind::Rejected);
        CHECK(answer.reason == link::RejectReason::Malformed);
    }
    CHECK(rig.call(link::msg::kHelloRequest, {}, out).reason == link::RejectReason::WrongState);
}

TEST_CASE("Bootloader update: a repeated UPDATE_BEGIN resumes, another image starts over, a too big one is refused")
{
    Rig rig;
    const auto image = makeImage(5000, 5);
    const auto sha = protocol::sha256(image);
    CHECK(rig.begin(40000, sha).status == link::UpdateStatus::Image); // more than the region
    CHECK(rig.updater.state() == link::UpdateState::Idle);
    CHECK(rig.write(0, std::span(image).first(4)).status == link::UpdateStatus::State);
    CHECK(rig.result(link::msg::kUpdateFinishRequest) == link::UpdateStatus::State);

    REQUIRE(rig.begin(5000, sha).status == link::UpdateStatus::Accepted);
    rig.settle();
    REQUIRE(rig.write(0, std::span(image).first(1020)).status == link::UpdateStatus::Accepted);
    rig.settle();
    REQUIRE(rig.write(1020, std::span(image).subspan(1020, 1020)).status == link::UpdateStatus::Accepted);
    rig.settle();
    const int erases = rig.app.erases;
    auto ack = rig.begin(5000, sha);
    CHECK(ack.status == link::UpdateStatus::Accepted);
    CHECK(ack.next_offset == 2040U);
    CHECK(rig.app.erases == erases);
    CHECK_FALSE(rig.updater.busy());

    const auto image2 = makeImage(5000, 6);
    ack = rig.begin(5000, protocol::sha256(image2));
    CHECK(ack.next_offset == 0U);
    CHECK(rig.updater.state() == link::UpdateState::Erasing);
    rig.settle();
    CHECK(rig.app.erases == erases + 2); // 5000 bytes need the 1 and 4 KB sectors
    CHECK(rig.install(image2) == link::UpdateState::Installed);
    CHECK(rig.updater.checkImage() == link::HoldReason::None);
}

TEST_CASE("Bootloader update: a bad hash or an image for another MCU or board ends in Error, the record invalid")
{
    struct Case {
        std::vector<uint8_t> image;
        bool corrupt;
        link::UpdateError error;
    };
    const std::array<Case, 4> cases{{
        {makeImage(4000, 7), true, link::UpdateError::Hash},
        {makeImage(4000, 8, kMcu + 1U), false, link::UpdateError::Image},
        {makeImage(4000, 9, kMcu, kBoard + 1U), false, link::UpdateError::Image},
        {std::vector<uint8_t>(4000, 0x11), false, link::UpdateError::Image}, // no descriptor
    }};
    for (const Case &c : cases) {
        Rig rig;
        REQUIRE(rig.install(makeImage(3000, 1)) == link::UpdateState::Installed);
        auto sent = c.image;
        if (c.corrupt) {
            sent[1234] ^= 0x80U; // a byte changed on the way
        }
        CHECK(rig.install(sent, protocol::sha256(c.image)) == link::UpdateState::Error);
        CHECK(rig.status().error == c.error);
        CHECK(rig.result(link::msg::kUpdateFinishRequest) == link::UpdateStatus::State);
        CHECK(rig.result(link::msg::kBootAppRequest) == link::UpdateStatus::State);
        CHECK(rig.updater.checkImage() == link::HoldReason::Interrupted);
        // A new UPDATE_BEGIN starts over and finishes.
        CHECK(rig.install(makeImage(4000, 10)) == link::UpdateState::Installed);
        CHECK(rig.updater.checkImage() == link::HoldReason::None);
    }
}

TEST_CASE("Bootloader update: an image whose vector table can't be started is refused, and held at boot")
{
    struct Case {
        uint32_t initial_sp;
        uint32_t reset_pc;
    };
    const std::array<Case, 4> cases{{
        {kAppRam.end, 0x08000301U},          // linked at the bootloader's address
        {kAppRam.end, kAppOrigin + 0x300U},  // not a Thumb address
        {kAppRam.end + 8U, kAppOrigin + 0x301U}, // the stack over the shared block
        {0xFFFFFFFFU, 0xFFFFFFFFU},
    }};
    for (const Case &c : cases) {
        CAPTURE(c.initial_sp);
        CAPTURE(c.reset_pc);
        auto image = makeImage(3000, 24);
        setVectors(image, c.initial_sp, c.reset_pc);
        Rig rig;
        CHECK(rig.install(image) == link::UpdateState::Error);
        CHECK(rig.status().error == link::UpdateError::Image);
        CHECK(rig.updater.checkImage() == link::HoldReason::Interrupted);

        // Flashed over ROM DFU with a matching record (tools/bench_fw.py).
        Rig flashed;
        std::copy(image.begin(), image.end(), flashed.app.bytes.begin());
        const auto record = encodeRecord(ImageRecord{3000, protocol::sha256(image)});
        std::copy(record.begin(), record.end(), flashed.records.bytes.begin());
        CHECK(flashed.updater.checkImage() == link::HoldReason::BadImage);
    }
}

TEST_CASE("Bootloader update: a record sector that never reads erased is an error, not an erase loop")
{
    Rig rig(kRecordBytes * 2U);
    REQUIRE(rig.install(makeImage(2048, 25)) == link::UpdateState::Installed); // two records: the sector is full
    rig.records.stuck_erase = true;
    const int erases = rig.records.erases;
    REQUIRE(rig.begin(2048, protocol::sha256(makeImage(2048, 27))).status == link::UpdateStatus::Accepted);
    CHECK(rig.settle(1000) < 1000);
    CHECK(rig.updater.state() == link::UpdateState::Error);
    CHECK(rig.status().error == link::UpdateError::Flash);
    CHECK(rig.records.erases == erases + 1);
    rig.records.stuck_erase = false;
    CHECK(rig.install(makeImage(2048, 27)) == link::UpdateState::Installed);
    CHECK(rig.updater.checkImage() == link::HoldReason::None);
}

TEST_CASE("Bootloader update: flash errors end in Error with the status bits")
{
    SUBCASE("an app erase fails")
    {
        Rig rig;
        rig.app.fail_erase = true;
        rig.app.error_bits = 0xF0;
        REQUIRE(rig.begin(3000, protocol::sha256(makeImage(3000, 1))).status == link::UpdateStatus::Accepted);
        rig.settle();
        const auto report = rig.status();
        CHECK(report.state == link::UpdateState::Error);
        CHECK(report.error == link::UpdateError::Flash);
        CHECK(report.flash_sr == 0xF0U);
    }
    SUBCASE("programming fails")
    {
        Rig rig;
        const auto image = makeImage(3000, 1);
        REQUIRE(rig.begin(3000, protocol::sha256(image)).status == link::UpdateStatus::Accepted);
        rig.settle();
        rig.app.fail_program = true;
        REQUIRE(rig.write(0, std::span(image).first(1020)).status == link::UpdateStatus::Accepted);
        rig.settle();
        CHECK(rig.status().error == link::UpdateError::Flash);
        CHECK(rig.status().flash_sr == 0x80U);
        rig.app.fail_program = false;
        CHECK(rig.install(image) == link::UpdateState::Installed);
    }
    SUBCASE("the record can't be written")
    {
        Rig rig;
        rig.records.fail_program = true;
        REQUIRE(rig.begin(3000, protocol::sha256(makeImage(3000, 1))).status == link::UpdateStatus::Accepted);
        rig.settle();
        CHECK(rig.status().error == link::UpdateError::Flash);
        CHECK(rig.app.erases == 0); // the app is untouched until the record says an update began
    }
}

TEST_CASE("Bootloader BOOT_APP: refused without an installed image, else a restart once its answer is delivered")
{
    Rig rig;
    CHECK(rig.updater.checkImage() == link::HoldReason::NoRecord);
    CHECK(rig.result(link::msg::kBootAppRequest) == link::UpdateStatus::State);
    REQUIRE(rig.install(makeImage(2500, 2)) == link::UpdateState::Installed);
    std::vector<uint8_t> out;
    const auto answer = rig.call(link::msg::kBootAppRequest, {}, out);
    CHECK(answer.notify_delivery);
    CHECK(rig.actions.restarts == 0);
    rig.updater.responseDelivered(link::msg::kUpdateStatusRequest, rig.now);
    CHECK(rig.actions.restarts == 0);
    rig.updater.responseDelivered(link::msg::kBootAppRequest, rig.now);
    CHECK(rig.actions.restarts == 1);
    CHECK(rig.actions.launches == 0);

    // An image already installed (a reset after an update): BOOT_APP is accepted at once.
    Rig after;
    after.app.bytes = rig.app.bytes;
    after.records.bytes = rig.records.bytes;
    CHECK(after.updater.checkImage() == link::HoldReason::None);
    CHECK(after.result(link::msg::kBootAppRequest) == link::UpdateStatus::Accepted);
}

TEST_CASE("Bootloader reset window: the app starts after 200 ms unless DriveLink asks it to stay")
{
    SUBCASE("it runs out")
    {
        Rig rig;
        rig.updater.hold(link::HoldReason::Window, rig.now);
        rig.now += kWindowUs - 1U;
        rig.updater.poll(rig.now);
        CHECK(rig.actions.launches == 0);
        CHECK(rig.status().hold_reason == link::HoldReason::Window); // STATUS keeps the window
        rig.now += 1U;
        rig.updater.poll(rig.now);
        CHECK(rig.actions.launches == 1);
        rig.updater.poll(rig.now + kWindowUs);
        CHECK(rig.actions.launches == 1);
    }
    SUBCASE("ENTER_BOOTLOADER during it holds Requested")
    {
        Rig rig;
        rig.updater.hold(link::HoldReason::Window, rig.now);
        std::vector<uint8_t> out;
        const auto answer = rig.call(link::msg::kEnterBootloaderRequest, {}, out);
        CHECK(answer.kind == aux_common::ProgramAnswer::Kind::Response);
        CHECK(answer.len == 0U);
        CHECK(rig.updater.holdReason() == link::HoldReason::Requested);
        rig.updater.poll(rig.now + 2U * kWindowUs);
        CHECK(rig.actions.launches == 0);
    }
    SUBCASE("an update begun during it holds Requested")
    {
        Rig rig;
        rig.updater.hold(link::HoldReason::Window, rig.now);
        REQUIRE(rig.begin(2000, protocol::sha256(makeImage(2000, 3))).status == link::UpdateStatus::Accepted);
        rig.now += 2U * kWindowUs;
        rig.settle();
        CHECK(rig.actions.launches == 0);
        CHECK(rig.updater.holdReason() == link::HoldReason::Requested);
    }
}

TEST_CASE("Bootloader update: the record sector is erased when full, between polls")
{
    Rig rig(kRecordBytes * 5U);
    for (uint8_t i = 0; i < 6; ++i) {
        CAPTURE(i);
        CHECK(rig.install(makeImage(2048U + 4U * i, i)) == link::UpdateState::Installed);
        CHECK(rig.updater.checkImage() == link::HoldReason::None);
    }
    CHECK(rig.records.erases >= 2);
    CHECK(rig.records.overwrites == 0);
}

TEST_CASE("Bootloader update: power lost at any point never starts a wrong image, and a new UPDATE_BEGIN finishes")
{
    const auto old_image = makeImage(9000, 20);
    const auto new_image = makeImage(7001, 21);

    // The record sector holds 4 records, so some runs erase it too.
    Rig base(kRecordBytes * 4U);
    REQUIRE(base.install(old_image) == link::UpdateState::Installed);
    base.app.erase_polls = 4;
    base.records.erase_polls = 4;

    int steps = 0;
    {
        Rig probe(kRecordBytes * 4U);
        probe.app.bytes = base.app.bytes;
        probe.records.bytes = base.records.bytes;
        probe.app.erase_polls = 4;
        probe.records.erase_polls = 4;
        REQUIRE(probe.updater.checkImage() == link::HoldReason::None);
        Script all{probe, new_image, 1 << 30};
        REQUIRE(all.run());
        steps = (1 << 30) - all.budget;
    }
    REQUIRE(steps > 60);

    std::array<int, 3> outcomes{};
    for (int cut = 0; cut <= steps; ++cut) {
        CAPTURE(cut);
        FakeSectoredFlash app = base.app;
        FakeSectoredFlash records = base.records;
        {
            Rig rig(kRecordBytes * 4U);
            rig.app = app;
            rig.records = records;
            REQUIRE(rig.updater.checkImage() == link::HoldReason::None);
            Script s{rig, new_image, cut};
            (void)s.run();
            rig.app.powerCut();
            rig.records.powerCut();
            app = rig.app;
            records = rig.records;
        }
        ++outcomes[static_cast<size_t>(bootAfterCut(app, records, old_image, new_image))];
    }
    // Cut before the update begins, during it, and after the record.
    for (const int count : outcomes) {
        CHECK(count > 0);
    }
}

TEST_CASE("Bootloader update: power lost after any programmed word, with the record sector filled to any level")
{
    const auto old_image = makeImage(3000, 22);
    const auto new_image = makeImage(2500, 23);
    // Every update takes two records, so the sector fills up before the
    // invalidating record (4 slots) or before the image's (5 slots).
    struct Fill {
        uint32_t slots;
        int installs;
    };
    const std::array<Fill, 6> fills{{{4, 1}, {4, 2}, {5, 1}, {5, 2}, {5, 3}, {5, 4}}};
    std::array<int, 3> outcomes{};
    for (const auto &[slots, installs] : fills) {
        Rig base(kRecordBytes * slots);
        for (int i = 0; i < installs; ++i) {
            REQUIRE(base.install(old_image) == link::UpdateState::Installed);
        }
        bool finished = false;
        for (int words = 0; !finished; ++words) {
            CAPTURE(base.records.bytes.size());
            CAPTURE(base.records.erases);
            CAPTURE(words);
            REQUIRE(words < 1000);
            int left = words;
            Rig rig(kRecordBytes * slots);
            rig.app.bytes = base.app.bytes;
            rig.records.bytes = base.records.bytes;
            rig.app.words_left = &left;
            rig.records.words_left = &left;
            REQUIRE(rig.updater.checkImage() == link::HoldReason::None);
            Script s{rig, new_image, 1 << 30};
            (void)s.run();
            finished = rig.updater.state() == link::UpdateState::Installed;
            CHECK(rig.app.overwrites == 0);
            CHECK(rig.records.overwrites == 0);
            ++outcomes[static_cast<size_t>(bootAfterCut(rig.app, rig.records, old_image, new_image))];
        }
    }
    for (const int count : outcomes) {
        CHECK(count > 0);
    }
}
