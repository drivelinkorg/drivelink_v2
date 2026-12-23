// The aux update driver (mod_aux_link/update_driver.hpp) in its engine,
// against the real aux side: LinkSlave with the app's handler, and the
// bootloader's Updater over RAM flash, across the resets between them.

#include <algorithm>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "aux_link_rig.hpp"
#include "bootloader_fakes.hpp"
#include "core/aux_update.hpp"
#include "drivelink/aux_bootloader/updater.hpp"

using namespace aux_link_test;
namespace boot = drivelink::aux_bootloader;
using core::AuxUpdateJob;
using State = AuxUpdateJob::State;
using Error = AuxUpdateJob::Error;

namespace {

struct Entry final : ac::BootloaderEntry {
    bool requested = false;
    void enterBootloader() override { requested = true; }
};

/// A Rig whose aux has a bootloader, and a host that feeds one update.
struct UpdateRig : private hw::ResetLine {
    explicit UpdateRig(link::Transport transport = link::Transport::Spi, uint32_t period_us = kPeriodUs)
        : rig(boardFor(transport), channelsFor(transport), 0xFF, period_us),
          updater_config{static_cast<uint8_t>(rig.board.hardware->mcu->kind),
                         static_cast<uint16_t>(rig.board.hardware->id)}
    {
        // An aux that shipped with an app.
        old_image = image(3000, 7);
        std::copy(old_image.begin(), old_image.end(), app.bytes.begin());
        boot::RecordLog log(records);
        boot::ImageRecord newest;
        (void)log.load(newest);
        REQUIRE(log.append({static_cast<uint32_t>(old_image.size()), drivelink::protocol::sha256(old_image)}));
        bootApp();
    }

    std::vector<uint8_t> image(uint32_t size, uint8_t seed) const
    {
        return aux_test::makeImage(size, seed, updater_config.mcu_kind, updater_config.board_id);
    }

    // ---- The aux ----

    void bootApp()
    {
        updater.reset();
        entry.requested = false;
        rig.bootAux(identity(++session, app_minor), &app_handler);
        ++app_boots;
    }

    void bootBootloader(link::HoldReason requested, bool window)
    {
        actions = std::make_unique<aux_test::FakeActions>();
        updater.reset();
        updater.emplace(app, records, updater_config, *actions);
        link::HoldReason reason = updater->checkImage();
        if (reason == link::HoldReason::None) {
            reason = window ? link::HoldReason::Window : requested;
        }
        if (reason == link::HoldReason::None) {
            bootApp();
            return;
        }
        updater->hold(reason, static_cast<ac::TimeUs>(rig.now()));
        rig.bootAux(identity(++session, app_minor + 1U), &*updater);
        ++boot_boots;
    }

    /// Off and on again.
    void powerCycle()
    {
        app.powerCut();
        records.powerCut();
        app.words_left = records.words_left = nullptr;
        bootBootloader(link::HoldReason::None, false);
    }

    core_os::Err hold(bool in_reset) override
    {
        if (in_reset) {
            ++pulses;
            held_since = rig.now();
        } else {
            held_us = rig.now() - held_since;
            if (pulses >= pulses_needed) {
                pin_reset = true;
            }
        }
        return core_os::kOk;
    }

    void hang()
    {
        rig.removeAux();
        hung = true;
    }

    // ---- The host ----

    void begin(const std::vector<uint8_t> &bytes, bool with_reset = false)
    {
        host_image = bytes;
        AuxUpdateJob::Begin b;
        b.size = static_cast<uint32_t>(bytes.size());
        b.sha256 = drivelink::protocol::sha256(bytes);
        b.target.mcu_kind = updater_config.mcu_kind;
        b.target.board_id = updater_config.board_id;
        begin(b, with_reset);
    }
    void begin(const AuxUpdateJob::Begin &b, bool with_reset)
    {
        job.reset(b);
        rig.engine.startUpdate(job, with_reset ? this : nullptr, rig.now());
    }

    void feed()
    {
        if (!host_present || job.state() != State::Receiving) {
            return;
        }
        const uint32_t at = job.accepted();
        const auto n = std::min({static_cast<uint32_t>(host_image.size()) - at, uint32_t{512}, job.freeBytes()});
        if (n == 512U || at + n == host_image.size()) {
            job.append(std::span(host_image).subspan(at, n));
        }
        if (job.accepted() == host_image.size()) {
            job.requestFinish();
        }
    }

    void tick()
    {
        feed();
        rig.tick();
        rig.bus.advance(0);
        if (pin_reset) {
            pin_reset = hung = false;
            bootBootloader(link::HoldReason::None, true);
        } else if (!hung && entry.requested) {
            entry.requested = false;
            bootBootloader(link::HoldReason::Requested, false);
        } else if (updater && actions->restarts > 0) {
            if (broken_app) {
                hang();
                updater.reset();
            } else {
                bootBootloader(link::HoldReason::None, false);
            }
        } else if (updater && actions->launches > 0) {
            bootApp();
        }
        states[static_cast<size_t>(job.state())] = true;
    }

    bool tickUntil(const std::function<bool()> &done, int max_ticks = 20000)
    {
        for (int i = 0; i < max_ticks && !done(); ++i) {
            tick();
        }
        return done();
    }
    bool end(int max_ticks = 20000)
    {
        return tickUntil([&] { return !job.active(); }, max_ticks);
    }
    bool reach(State s)
    {
        return tickUntil([&] { return job.state() == s; });
    }
    bool cyclic()
    {
        return tickUntil([&] { return rig.engine.state() == LinkState::Cyclic && !rig.engine.updating() && rig.slave &&
                                      rig.slave->activeEpoch() != 0U; });
    }
    bool holdsImage(const std::vector<uint8_t> &bytes) const
    {
        return std::equal(bytes.begin(), bytes.end(), app.bytes.begin());
    }

    aux_test::FakeSectoredFlash app{{1024, 4096, 8192}};
    aux_test::FakeSectoredFlash records{{16384}};
    std::unique_ptr<aux_test::FakeActions> actions;
    std::optional<boot::Updater> updater;
    Entry entry;
    ac::AppProgramHandler app_handler{entry};
    Rig rig;
    boot::UpdaterConfig updater_config;
    AuxUpdateJob job;
    std::vector<uint8_t> old_image, host_image;
    std::array<bool, 8> states{};
    uint16_t session = 0x3000;
    uint16_t app_minor = kMinor;
    int app_boots = 0, boot_boots = 0;
    int pulses = 0, pulses_needed = 1;
    int64_t held_since = 0, held_us = 0;
    bool pin_reset = false, hung = false, broken_app = false, host_present = true;
};

void checkUpdated(UpdateRig &u, const std::vector<uint8_t> &image)
{
    const AuxUpdateJob::Status s = u.job.status();
    CAPTURE(static_cast<int>(s.state));
    CAPTURE(static_cast<int>(s.error));
    CAPTURE(s.error_detail);
    REQUIRE(s.state == State::Done);
    CHECK(s.programmed == image.size());
    CHECK(u.holdsImage(image));
    CHECK(u.app.overwrites == 0);
    CHECK(u.cyclic());
    CHECK_FALSE(u.rig.engine.auxInBootloader());
}

} // namespace

TEST_CASE("aux update: a running app is updated and cyclic again, over SPI and I2C")
{
    for (const link::Transport transport : {link::Transport::Spi, link::Transport::I2c}) {
        for (const uint32_t period_us : {1000U, 10000U}) {
            CAPTURE(static_cast<int>(transport));
            CAPTURE(period_us);
            UpdateRig u(transport, period_us);
            REQUIRE(u.cyclic());
            const auto image = u.image(9001, 1); // the last word is padded
            u.begin(image);
            u.tick();
            CHECK(u.rig.engine.state() == LinkState::Updating);
            REQUIRE(u.end());
            for (const State s : {State::Entering, State::Erasing, State::Receiving, State::Verifying,
                                  State::Starting}) {
                CAPTURE(static_cast<int>(s));
                CHECK(u.states[static_cast<size_t>(s)]);
            }
            CHECK(u.job.status().erase_done == u.job.status().erase_total);
            checkUpdated(u, image);
            uint16_t was = 0, is = 0;
            CHECK_FALSE(u.rig.engine.takeAuxReset(was, is)); // restarted on purpose
            CHECK_FALSE(u.rig.engine.takeLinkLost());
        }
    }
}

TEST_CASE("aux update: an app of another version and an aux held in its bootloader")
{
    SUBCASE("another version")
    {
        UpdateRig u;
        u.app_minor = kMinor + 1U;
        u.bootApp();
        REQUIRE(u.tickUntil([&] { return u.rig.engine.versionMismatch(); }));
        const auto image = u.image(5000, 2);
        u.begin(image);
        REQUIRE(u.tickUntil([&] { return u.updater.has_value(); }));
        u.app_minor = kMinor;
        REQUIRE(u.end());
        checkUpdated(u, image);
        CHECK_FALSE(u.rig.engine.versionMismatch());
    }
    SUBCASE("no app")
    {
        UpdateRig u;
        std::fill(u.records.bytes.begin(), u.records.bytes.end(), uint8_t{0xFF});
        u.powerCycle();
        REQUIRE(u.tickUntil([&] { return u.rig.engine.auxInBootloader(); }));
        const auto image = u.image(5000, 2);
        u.begin(image);
        REQUIRE(u.reach(State::Receiving));
        CHECK(u.job.status().hold_reason == static_cast<uint8_t>(link::HoldReason::NoRecord));
        REQUIRE(u.end());
        checkUpdated(u, image);
    }
}

TEST_CASE("aux update: a hung app is reached by NRST, on fast and slow loops")
{
    for (const uint32_t period_us : {1000U, 10000U}) {
        for (const int needed : {1, 3}) {
            CAPTURE(period_us);
            CAPTURE(needed);
            UpdateRig u(period_us == 1000U ? link::Transport::Spi : link::Transport::I2c, period_us);
            REQUIRE(u.cyclic());
            u.hang();
            u.pulses_needed = needed;
            const auto image = u.image(4000, 3);
            u.begin(image, true);
            bool held = false;
            REQUIRE(u.tickUntil([&] {
                held = held || u.rig.engine.state() == LinkState::HeldInReset;
                return !u.job.active();
            }));
            CHECK(held);
            CHECK(u.pulses == needed);
            CHECK(u.held_us >= UpdateDriver::kPulseUs);
            checkUpdated(u, image);
        }
    }
}

TEST_CASE("aux update: an aux that never answers is Unreachable")
{
    UpdateRig u;
    REQUIRE(u.cyclic());
    u.hang();
    SUBCASE("without NRST")
    {
        u.begin(u.image(4000, 3));
        const int64_t start = u.rig.now();
        REQUIRE(u.end());
        CHECK(u.rig.now() - start < 1'500'000);
        CHECK(u.pulses == 0);
    }
    SUBCASE("after three pulses")
    {
        u.pulses_needed = 100;
        u.begin(u.image(4000, 3), true);
        REQUIRE(u.end());
        CHECK(u.pulses == 3);
        CHECK(u.rig.engine.state() != LinkState::HeldInReset);
    }
    CHECK(u.job.status().error == Error::Unreachable);
    CHECK(u.holdsImage(u.old_image));
}

TEST_CASE("aux update: another board or MCU ends it before anything changes")
{
    UpdateRig u;
    REQUIRE(u.cyclic());
    AuxUpdateJob::Begin b;
    b.size = 4000;
    b.target.mcu_kind = u.updater_config.mcu_kind;
    b.target.board_id = u.updater_config.board_id;
    SUBCASE("board") { b.target.board_id ^= 1U; }
    SUBCASE("mcu") { b.target.mcu_kind = 99; }
    u.begin(b, true);
    REQUIRE(u.end());
    CHECK(u.job.status().error == Error::Board);
    CHECK(u.job.status().error_detail == u.updater_config.board_id);
    CHECK(u.app_boots == 1);
    CHECK(u.boot_boots == 0);
    CHECK(u.holdsImage(u.old_image));
    CHECK(u.cyclic());
}

TEST_CASE("aux update: an aux without a bootloader is Unsupported")
{
    UpdateRig u(link::Transport::I2c);
    u.rig.bootAux(identity(0x4001)); // no handler: the S3 aux
    REQUIRE(u.cyclic());
    u.begin(u.image(4000, 3), true);
    REQUIRE(u.end());
    CHECK(u.job.status().error == Error::Unsupported);
    CHECK(u.pulses == 0);
    CHECK(u.cyclic());
}

TEST_CASE("aux update: a wrong hash and an image for another board stay out")
{
    UpdateRig u;
    REQUIRE(u.cyclic());
    const auto good = u.image(5000, 4);
    SUBCASE("hash")
    {
        u.begin(good);
        u.host_image[2000] ^= 1U; // corrupted on the way
        REQUIRE(u.end());
        CHECK(u.job.status().error == Error::Hash);
    }
    SUBCASE("descriptor")
    {
        u.begin(aux_test::makeImage(5000, 4, u.updater_config.mcu_kind, 0x0BAD));
        REQUIRE(u.end());
        CHECK(u.job.status().error == Error::Image);
    }
    SUBCASE("flash")
    {
        u.begin(good);
        REQUIRE(u.reach(State::Receiving));
        u.app.fail_program = true;
        REQUIRE(u.end());
        CHECK(u.job.status().error == Error::Flash);
        CHECK(u.job.status().error_detail == u.app.error_bits);
        u.app.fail_program = false;
    }
    REQUIRE(u.tickUntil([&] { return u.rig.engine.auxInBootloader(); }));
    // A new update recovers it.
    u.begin(good);
    REQUIRE(u.end());
    checkUpdated(u, good);
}

TEST_CASE("aux update: lost and corrupted frames only cost time")
{
    for (const link::Transport transport : {link::Transport::Spi, link::Transport::I2c}) {
        for (const unsigned every : {3U, 7U, 50U}) {
            CAPTURE(static_cast<int>(transport));
            CAPTURE(every);
            UpdateRig u(transport);
            REQUIRE(u.cyclic());
            const auto image = u.image(9000, 5);
            unsigned n = 0;
            u.rig.adapter.rewrite_reply = [&](std::vector<uint8_t> &rx) {
                if (++n % every == 0U && !rx.empty()) {
                    rx[rx.size() / 2U] ^= 0x40U;
                    rx[0] ^= 0x01U;
                }
            };
            u.begin(image);
            REQUIRE(u.end());
            u.rig.adapter.rewrite_reply = nullptr;
            checkUpdated(u, image);
        }
    }
}

TEST_CASE("aux update: a new session while the image streams gets the link pins' levels again")
{
    UpdateRig u;
    REQUIRE(u.cyclic());
    constexpr auto kHigh = drivelink::hwcaps::DriveLevel::High;
    const auto image = u.image(9000, 8);
    u.rig.engine.setLinkDrive(link::LinkRole::Miso, kHigh);
    u.begin(image);
    REQUIRE(u.tickUntil([&] { return u.job.status().programmed != 0U; }));
    const auto &miso = u.rig.hal.drives[drivelink::hwcaps::linkPin(*u.rig.board.hardware, drivelink::hwcaps::PinFunction::SpiMiso)];
    REQUIRE(miso == kHigh);
    const int boots = u.boot_boots;
    u.rig.adapter.rewrite_reply = [](std::vector<uint8_t> &rx) { std::fill(rx.begin(), rx.end(), uint8_t{0xFF}); };
    REQUIRE(u.tickUntil([&] { return miso != kHigh; }, 1000)); // a new session's default
    u.rig.adapter.rewrite_reply = nullptr;
    REQUIRE(u.tickUntil([&] { return miso == kHigh; }, 1000));
    CHECK(u.job.active());
    CHECK(u.boot_boots == boots);
    REQUIRE(u.end());
    checkUpdated(u, image);
}

TEST_CASE("aux update: the aux loses power in every state; a new update recovers it")
{
    for (const State when : {State::Entering, State::Erasing, State::Receiving, State::Verifying, State::Starting}) {
        for (const int more_ticks : {0, 2, 9}) {
            CAPTURE(static_cast<int>(when));
            CAPTURE(more_ticks);
            UpdateRig u;
            REQUIRE(u.cyclic());
            const auto image = u.image(9000, 6);
            u.begin(image);
            REQUIRE(u.reach(when));
            for (int i = 0; i < more_ticks && u.job.active(); ++i) {
                u.tick();
            }
            // Until the aux took image bytes, the same update starts over.
            // After that it lost bytes the main no longer has, unless the
            // new app starts anyway.
            const State at = u.job.state();
            const bool lost = (at == State::Receiving && u.job.status().programmed != 0U) || at == State::Verifying;
            u.powerCycle();
            REQUIRE(u.end());
            CAPTURE(static_cast<int>(u.job.status().error));
            REQUIRE(u.job.state() == (lost ? State::Error : State::Done));
            if (lost) {
                CHECK(u.job.status().error == Error::LinkLost);
                u.begin(image);
                REQUIRE(u.end());
            }
            // An erase that was cut short leaves bits that aren't erased; the
            // new update erased them first.
            checkUpdated(u, image);
        }
    }
}

TEST_CASE("aux update: the same image goes on where the last update stopped")
{
    UpdateRig u;
    REQUIRE(u.cyclic());
    const auto image = u.image(9000, 8);
    u.begin(image);
    REQUIRE(u.tickUntil([&] { return u.job.status().programmed >= 4000U; }));
    const int erases = u.app.erases;
    const uint32_t before = u.job.status().programmed;
    // The main restarts: a new job, and the aux kept its place.
    u.job.requestAbort();
    REQUIRE(u.end());
    CHECK(u.job.state() == State::Idle);
    u.begin(image);
    REQUIRE(u.reach(State::Receiving));
    CHECK(u.job.accepted() >= before);
    REQUIRE(u.end());
    CHECK(u.app.erases == erases);
    checkUpdated(u, image);

    // Another image starts over.
    const auto other = u.image(8000, 9);
    u.begin(other);
    REQUIRE(u.reach(State::Receiving));
    CHECK(u.job.accepted() == 0U);
    REQUIRE(u.end());
    checkUpdated(u, other);
}

TEST_CASE("aux update: a silent host keeps the aux waiting; a silent aux ends the update")
{
    UpdateRig u;
    REQUIRE(u.cyclic());
    const auto image = u.image(9000, 10);
    u.begin(image);
    REQUIRE(u.tickUntil([&] { return u.job.status().programmed >= 2000U; }));
    u.host_present = false;
    for (int i = 0; i < 10'000; ++i) {
        u.tick();
    }
    CHECK(u.job.state() == State::Receiving);
    SUBCASE("the host comes back")
    {
        u.host_present = true;
        REQUIRE(u.end());
        checkUpdated(u, image);
    }
    SUBCASE("the aux goes")
    {
        u.hang();
        REQUIRE(u.end());
        CHECK(u.job.status().error == Error::LinkLost);
    }
}

TEST_CASE("aux update: an abort before the erase starts the old app, one after it leaves the bootloader")
{
    UpdateRig u;
    REQUIRE(u.cyclic());
    const auto image = u.image(9000, 11);
    SUBCASE("at any tick before the erase")
    {
        for (int at = 0; at < 200; ++at) {
            CAPTURE(at);
            u.begin(image);
            for (int i = 0; i < at && u.job.state() == State::Entering; ++i) {
                u.tick();
            }
            const bool early = u.app.erases == 0 && u.job.state() == State::Entering;
            u.job.requestAbort();
            REQUIRE(u.end());
            CHECK(u.job.state() == State::Idle);
            for (int i = 0; i < 20; ++i) {
                u.tick(); // an UPDATE_BEGIN that got through erases now
            }
            if (!early || u.app.erases != 0) {
                break;
            }
            {
                REQUIRE(u.cyclic());
                CHECK_FALSE(u.updater.has_value());
                CHECK(u.holdsImage(u.old_image));
            }
        }
        return;
    }
    SUBCASE("after it")
    {
        u.begin(image);
        REQUIRE(u.tickUntil([&] { return u.job.status().programmed >= 2000U; }));
        u.job.requestAbort();
        REQUIRE(u.end());
        CHECK(u.job.state() == State::Idle);
        CHECK(u.tickUntil([&] { return u.rig.engine.auxInBootloader(); }));
        u.begin(image);
        REQUIRE(u.end());
        checkUpdated(u, image);
    }
    SUBCASE("of an aux that is silent")
    {
        u.hang();
        u.begin(image, true);
        REQUIRE(u.tickUntil([&] { return u.rig.engine.state() == LinkState::HeldInReset; }));
        u.job.requestAbort();
        REQUIRE(u.end());
        CHECK(u.cyclic());
    }
}

TEST_CASE("aux update: an NRST pulse during the erase only starts the update over")
{
    UpdateRig u;
    REQUIRE(u.cyclic());
    const auto resets = [&](const std::vector<uint8_t> &image, bool pulse) {
        const uint32_t before = u.rig.engine.resetCount();
        u.begin(image);
        REQUIRE(u.reach(State::Erasing));
        if (pulse) {
            u.app.powerCut();
            u.pin_reset = true;
        }
        REQUIRE(u.end());
        checkUpdated(u, image);
        return u.rig.engine.resetCount() - before;
    };
    // The bench tells by the count that NRST was pressed.
    const uint32_t undisturbed = resets(u.image(9000, 13), false);
    CHECK(resets(u.image(9000, 14), true) == undisturbed + 1U);
}

TEST_CASE("aux update: an image too large for the aux is refused and its app runs again")
{
    UpdateRig u;
    REQUIRE(u.cyclic());
    const auto too_large = u.image(20'000, 14);
    SUBCASE("refused") {}
    SUBCASE("with lost frames")
    {
        u.rig.adapter.rewrite_reply = [n = 0U](std::vector<uint8_t> &rx) mutable {
            if (++n % 3U == 0U && !rx.empty()) {
                rx[0] ^= 0x01U;
            }
        };
    }
    u.begin(too_large);
    REQUIRE(u.end());
    CHECK(u.job.state() == State::Error);
    CHECK(u.job.status().error == Error::Refused);
    CHECK(u.job.status().error_detail == ((uint32_t{link::msg::kUpdateBeginRequest} << 8U) |
                                          static_cast<uint32_t>(link::UpdateStatus::Image)));
    CHECK(u.holdsImage(u.old_image));
    CHECK(u.app.erases == 0);
    u.rig.adapter.rewrite_reply = nullptr;
    CHECK(u.cyclic());
    CHECK_FALSE(u.rig.engine.auxInBootloader());
}

TEST_CASE("aux update: an outage at any tick of the start doesn't fail an installed image")
{
    // An outage longer than the link timeout makes both sides start over; the
    // aux may not have seen that its answer to BOOT_APP arrived.
    int starting = 0;
    for (int at = 0; at < 60; ++at) {
        CAPTURE(at);
        UpdateRig u;
        REQUIRE(u.cyclic());
        const auto image = u.image(3000, 15);
        u.begin(image);
        REQUIRE(u.reach(State::Verifying));
        for (int i = 0; i < at && u.job.active(); ++i) {
            u.tick();
        }
        starting += u.job.state() == State::Starting ? 1 : 0;
        u.rig.adapter.route_to = 7; // nobody there: neither direction arrives
        for (int i = 0; i < 40; ++i) {
            u.tick();
        }
        u.rig.adapter.route_to = -1;
        REQUIRE(u.end());
        checkUpdated(u, image);
    }
    CHECK(starting > 0);
}

TEST_CASE("aux update: a new app that doesn't answer is StartFailed")
{
    UpdateRig u;
    REQUIRE(u.cyclic());
    u.broken_app = true;
    u.begin(u.image(4000, 12), true);
    REQUIRE(u.end());
    CHECK(u.job.status().error == Error::StartFailed);
    CHECK(u.pulses == 0);
}
