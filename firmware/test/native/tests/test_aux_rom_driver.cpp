// The ROM recovery driver (mod_aux_link/rom_driver.hpp) against the simulated
// STM32F411 ROM bootloader (mod_bus/src/sim/sim_stm32_rom.hpp), over both
// framings.

#include "doctest.h"

#include <algorithm>
#include <array>
#include <vector>

#include "bootloader_fakes.hpp"
#include "core/aux_update.hpp"
#include "drivelink/hwcaps/board.hpp"
#include "mod_aux_link/rom_driver.hpp"
#include "sim_stm32_rom.hpp"

using core::AuxUpdateJob;
using mod_aux_link::RomDriver;
using mod_bus::ExchangeStatus;
using mod_bus::sim::SimStm32Rom;
using State = AuxUpdateJob::State;
using Error = AuxUpdateJob::Error;
using RomStep = drivelink::protocol::defs::AuxRomStep;
using Outcome = RomDriver::Outcome;

namespace {

constexpr uint8_t kNode = 3;
constexpr uint8_t kOther = 4;
constexpr mod_bus::RomChip kChip{
    .mcu_kind = 2, .product_id = 0x431, .flash_base = 0x0800'0000, .sectors = 2, .bytes = 32768};
/// The same with short sectors, for the sweeps over every moment of a recovery.
constexpr mod_bus::RomChip kSmallChip{.mcu_kind = 2, .product_id = 0x431, .flash_base = 0x0800'0000, .sectors = 2, .bytes = 1024};

/// A bus with the ROM behind it, the target's NRST and BOOT0, and a host that
/// feeds one image.
struct RomRig final : mod_bus::RomAccess, private mod_aux_link::hw::ResetLine {
    explicit RomRig(bool spi_bus, uint32_t period = 1000, size_t block_bytes = 256,
                    uint16_t product_id = kChip.product_id, const mod_bus::RomChip &target = kChip)
        : spi(spi_bus), period_us(period), block(block_bytes), chip(target),
          flash({chip.bytes / 2U, chip.bytes / 2U, 16384}), rom(flash, chip.flash_base, product_id)
    {
        std::fill(flash.bytes.begin(), flash.bytes.end(), uint8_t{0x11}); // a broken bootloader, and an app after it
        join(kNode, true);
        join(kOther, true);
    }

    // ---- RomAccess ----

    bool boot0Wired() const override { return true; }
    size_t romBlockBytes() const override { return block; }
    core_os::Err setBoot0(bool high) override
    {
        boot0 = high;
        boot0_changed_running |= !nrst_low && rom_running;
        return core_os::kOk;
    }

    bool startRom(std::span<const uint8_t> tx, size_t rx_len) override
    {
        misused |= !claimed() || pending || tx.size() > mod_bus::kMaxExchangeBytes || (spi && rx_len != tx.size()) ||
                   (!spi && tx.empty() == (rx_len == 0U));
        ++transfers;
        if (refuse_starts > 0U) {
            --refuse_starts;
            return false;
        }
        rx.assign(spi ? tx.size() : rx_len, 0);
        bool ok = true;
        if (spi) {
            for (size_t i = 0; i < tx.size(); ++i) {
                rx[i] = rom_running ? rom.clock(tx[i]) : uint8_t{0};
            }
        } else {
            ok = rom_running && (rx_len == 0U ? rom.write(tx) : rom.read(rx));
        }
        result = ok ? ExchangeStatus::Done : ExchangeStatus::Failed;
        pending = spi; // DMA: done at a later poll
        return true;
    }

    mod_bus::Exchange pollRom() override
    {
        if (pending) {
            pending = false;
            if (slow_transfers > 0U) {
                --slow_transfers;
                pending = true;
                return {.status = ExchangeStatus::Pending, .rx = {}};
            }
        }
        return {result, result == ExchangeStatus::Done ? std::span<const uint8_t>(rx) : std::span<const uint8_t>{}};
    }

    // ---- NRST ----

    core_os::Err hold(bool in_reset) override
    {
        if (fail_reset) {
            return -1;
        }
        if (in_reset && !nrst_low) {
            ++resets;
            flash.powerCut();
            held_at = now_us;
        }
        if (!in_reset && nrst_low) {
            CHECK(now_us - held_at >= RomDriver::kPulseUs);
            released_at = now_us;
        }
        nrst_low = in_reset;
        rom_running = !in_reset && boot0;
        if (rom_running) {
            ++entries;
            rom.reset(spi);
            const bool dead = entries <= dead_entries;
            rom.silent = dead;
        }
        return core_os::kOk;
    }

    // ---- Faults from outside ----

    /// The aux loses its power for a moment, and starts as BOOT0 says.
    void cutPower()
    {
        flash.powerCut();
        rom.reset(spi);
        rom_running = boot0 && !nrst_low;
    }
    /// The main forgets the recovery; its lines fall back to their pulls.
    void rebootMain()
    {
        driver = RomDriver{};
        release();
        pending = false;
        nrst_low = false;
        boot0_changed_running = false; // the ROM went on running
    }

    // ---- The run ----

    void begin(std::vector<uint8_t> bytes)
    {
        image = std::move(bytes);
        AuxUpdateJob::Begin b;
        b.size = static_cast<uint32_t>(image.size());
        b.sha256 = drivelink::protocol::sha256(image);
        begin(b);
    }
    void begin(const AuxUpdateJob::Begin &b)
    {
        job.reset(b);
        driver.start(job, *this, spi, chip, *this, kNode, now_us);
    }

    Outcome step()
    {
        now_us += period_us;
        if (claimedByOther(kOther) && other_holds) {
            held(kOther);
        }
        if (job.state() == State::Receiving) {
            const uint32_t at = job.accepted();
            const auto n = std::min({static_cast<uint32_t>(image.size()) - at, uint32_t{512}, job.freeBytes()});
            if (feed && (n == 512U || at + n == image.size())) {
                job.append(std::span(image).subspan(at, n));
            }
            if (job.accepted() == image.size()) {
                job.requestFinish();
            }
        }
        if (on_step) {
            on_step(*this);
        }
        return driver.service(now_us, period_us);
    }

    Outcome run(int64_t limit_us = 60'000'000)
    {
        const int64_t end = now_us + limit_us;
        Outcome out = Outcome::Running;
        while (out == Outcome::Running && now_us < end) {
            out = step();
        }
        return out;
    }

    /// Whatever happened, the bus and the target are as they were.
    void checkLeft()
    {
        CHECK_FALSE(boot0);
        CHECK_FALSE(boot0_changed_running);
        CHECK_FALSE(nrst_low);
        CHECK_FALSE(claimed());
        CHECK_FALSE(pending);
        CHECK_FALSE(driver.active());
        CHECK_FALSE(misused);
        // The app and the image record are never touched.
        CHECK(std::all_of(flash.bytes.begin() + chip.bytes, flash.bytes.end(), [](uint8_t b) { return b == 0x11; }));
    }
    void checkError(Error error, uint32_t detail)
    {
        CHECK(job.status().state == State::Error);
        CHECK(job.status().error == error);
        CHECK(job.status().error_detail == detail);
    }
    /// Every attempt ends the same way, and leaves nothing behind.
    void checkNeverWorks(const std::vector<uint8_t> &wanted, Error error, uint32_t detail)
    {
        begin(wanted);
        CHECK(run() == Outcome::Ended);
        checkError(error, detail);
        CHECK(entries == RomDriver::kMaxAttempts);
        checkLeft();
    }
    bool written() const { return std::equal(image.begin(), image.end(), flash.bytes.begin()); }
    bool firstBlockErased() const
    {
        return std::all_of(flash.bytes.begin(), flash.bytes.begin() + static_cast<std::ptrdiff_t>(block),
                           [](uint8_t b) { return b == 0xFF; });
    }

    bool spi;
    uint32_t period_us;
    size_t block;
    mod_bus::RomChip chip;
    aux_test::FakeSectoredFlash flash;
    SimStm32Rom rom;
    AuxUpdateJob job;
    RomDriver driver;
    std::vector<uint8_t> image;
    std::vector<uint8_t> rx;
    ExchangeStatus result = ExchangeStatus::Idle;
    bool pending = false;
    bool misused = false;
    bool boot0 = false;
    bool boot0_changed_running = false;
    bool nrst_low = false;
    bool rom_running = false;
    bool other_holds = true;
    bool feed = true;
    bool fail_reset = false;
    unsigned dead_entries = 0;
    unsigned refuse_starts = 0;
    unsigned slow_transfers = 0;
    unsigned resets = 0;
    unsigned entries = 0;
    unsigned transfers = 0;
    int64_t now_us = 1'000;
    int64_t held_at = 0;
    int64_t released_at = 0;
    void (*on_step)(RomRig &) = nullptr;
};

std::vector<uint8_t> pattern(size_t size)
{
    std::vector<uint8_t> out(size);
    uint32_t x = 0x1234'5678U;
    for (auto &b : out) {
        x = x * 1664525U + 1013904223U;
        b = static_cast<uint8_t>(x >> 24U);
    }
    return out;
}

} // namespace

TEST_CASE("romChip: the F411's bootloader sectors, and no other chip")
{
    const auto chip = mod_aux_link::romChip(static_cast<uint8_t>(drivelink::hwcaps::McuKind::Stm32f411));
    REQUIRE(chip);
    CHECK(chip->product_id == 0x431);
    CHECK(chip->flash_base == 0x0800'0000);
    CHECK(chip->sectors == 2);
    CHECK(chip->bytes == 32768);
    CHECK_FALSE(mod_aux_link::romChip(static_cast<uint8_t>(drivelink::hwcaps::McuKind::Esp32s3)));
    CHECK_FALSE(mod_aux_link::romChip(0xFF));
}

TEST_CASE("ROM recovery writes, reads back and restarts an aux")
{
    for (const bool spi : {true, false}) {
        CAPTURE(spi);
        for (const size_t size : {size_t{32768}, size_t{30'071}, size_t{256}, size_t{101}, size_t{1}, size_t{513}}) {
            CAPTURE(size);
            RomRig rig(spi, 1000, spi || size % 2U == 0U ? 256 : 64);
            rig.rom.busy_polls = 2;
            rig.begin(pattern(size));
            CHECK(rig.run() == Outcome::Restarted);
            CHECK(rig.job.state() == State::Starting); // the engine waits for its HELLO
            CHECK(rig.written());
            CHECK(rig.job.status().programmed == size);
            CHECK(rig.job.status().erase_done == 2);
            CHECK(rig.job.status().erase_total == 2);
            CHECK(rig.rom.protocol_errors == 0);
            CHECK(rig.entries == 1);
            CHECK(rig.resets == 2); // in and out of the ROM
            CHECK(rig.flash.erases == 2);
            CHECK(rig.flash.overwrites == 0);
            rig.checkLeft();
        }
    }
}

TEST_CASE("ROM recovery works on a slow loop")
{
    for (const bool spi : {true, false}) {
        CAPTURE(spi);
        RomRig rig(spi, 100'000);
        rig.slow_transfers = 5;
        rig.begin(pattern(1000));
        CHECK(rig.run(600'000'000) == Outcome::Restarted);
        CHECK(rig.written());
        CHECK(rig.entries == 1);
        rig.checkLeft();
    }
}

TEST_CASE("ROM recovery raises BOOT0 only once every other aux is held")
{
    RomRig rig(true);
    rig.other_holds = false;
    rig.begin(pattern(600));
    for (int i = 0; i < 100; ++i) {
        CHECK(rig.step() == Outcome::Running);
    }
    CHECK(rig.resets == 0);
    CHECK_FALSE(rig.boot0);
    SUBCASE("it goes on when they are")
    {
        rig.other_holds = true;
        CHECK(rig.run() == Outcome::Restarted);
    }
    SUBCASE("it gives up when they never are")
    {
        CHECK(rig.run() == Outcome::Ended);
        rig.checkError(Error::Rom, static_cast<uint32_t>(RomStep::Enter));
        CHECK(rig.resets == 0); // its own aux kept running
    }
    SUBCASE("an abort ends the wait")
    {
        rig.job.requestAbort();
        CHECK(rig.run() == Outcome::Ended);
        CHECK(rig.job.state() == State::Idle);
        CHECK(rig.resets == 0);
    }
    rig.checkLeft();
}

TEST_CASE("ROM recovery waits for a bus another recovery has")
{
    RomRig rig(true);
    REQUIRE(rig.claim(kOther));
    rig.begin(pattern(600));
    for (int i = 0; i < 50; ++i) {
        CHECK(rig.step() == Outcome::Running);
    }
    rig.release();
    CHECK(rig.run() == Outcome::Restarted);
    rig.checkLeft();
}

TEST_CASE("ROM recovery enters again when the ROM doesn't answer")
{
    for (const bool spi : {true, false}) {
        CAPTURE(spi);
        RomRig rig(spi);
        SUBCASE("twice, then it does")
        {
            rig.dead_entries = 2;
            rig.begin(pattern(600));
            CHECK(rig.run() == Outcome::Restarted);
            CHECK(rig.entries == 3);
            CHECK(rig.written());
        }
        SUBCASE("never")
        {
            rig.dead_entries = 99;
            rig.begin(pattern(600));
            CHECK(rig.run() == Outcome::Ended);
            rig.checkError(Error::Rom, static_cast<uint32_t>(RomStep::Enter));
            CHECK(rig.entries == RomDriver::kMaxAttempts);
            CHECK(rig.flash.erases == 0);
        }
        SUBCASE("NRST can't be driven")
        {
            rig.fail_reset = true;
            rig.begin(pattern(600));
            CHECK(rig.run() == Outcome::Ended);
            rig.checkError(Error::Rom, static_cast<uint32_t>(RomStep::Enter));
        }
        rig.checkLeft();
    }
}

TEST_CASE("ROM recovery refuses another chip before it erases anything")
{
    for (const bool spi : {true, false}) {
        CAPTURE(spi);
        RomRig rig(spi, 1000, 256, 0x413);
        rig.begin(pattern(600));
        CHECK(rig.run() == Outcome::Ended);
        rig.checkError(Error::Chip, 0x413);
        CHECK(rig.flash.erases == 0);
        CHECK(rig.flash.programs == 0);
        rig.checkLeft();
    }
}

TEST_CASE("ROM recovery reports a readout-protected chip")
{
    for (const bool spi : {true, false}) {
        CAPTURE(spi);
        RomRig rig(spi);
        rig.rom.readout_protected = true;
        rig.checkNeverWorks(pattern(600), Error::Rom, static_cast<uint32_t>(RomStep::Erase));
    }
}

TEST_CASE("ROM recovery repeats what a lost or refused frame interrupted")
{
    for (const bool spi : {true, false}) {
        CAPTURE(spi);
        // At every point of a short recovery.
        RomRig clean(spi, 1000, 256, 0x431, kSmallChip);
        clean.begin(pattern(700));
        REQUIRE(clean.run() == Outcome::Restarted);
        const unsigned total = clean.transfers;
        REQUIRE(total > 30);
        for (unsigned at = 1; at < total; ++at) {
            CAPTURE(at);
            for (int fault = 0; fault < 4; ++fault) {
                CAPTURE(fault);
                RomRig rig(spi, 1000, 256, 0x431, kSmallChip);
                rig.begin(pattern(700));
                Outcome out = Outcome::Running;
                bool injected = false;
                while (out == Outcome::Running && rig.now_us < 120'000'000) {
                    if (!injected && rig.transfers == at) {
                        injected = true;
                        if (fault == 0) {
                            rig.rom.skip_bytes = rig.rom.skip_frames = 1;
                        } else if (fault == 1) {
                            rig.rom.nacks = 1;
                        } else if (fault == 2) {
                            rig.rom.corrupt_reads = 1;
                        } else {
                            rig.refuse_starts = 1;
                        }
                    }
                    out = rig.step();
                }
                CHECK(out == Outcome::Restarted);
                CHECK(rig.written());
                CHECK(rig.entries <= 2);
                rig.checkLeft();
            }
        }
    }
}

TEST_CASE("ROM recovery outlasts an older ROM that repeats its ACK while it works")
{
    RomRig rig(true);
    rig.rom.stale_acks = true;
    rig.flash.erase_polls = 1;
    rig.begin(pattern(3000));
    CHECK(rig.run() == Outcome::Restarted);
    CHECK(rig.written());
    rig.checkLeft();
}

TEST_CASE("ROM recovery finds a sector that doesn't erase before it writes")
{
    for (const bool spi : {true, false}) {
        CAPTURE(spi);
        RomRig rig(spi);
        rig.flash.stuck_erase = true; // the sector's last byte stays
        rig.checkNeverWorks(pattern(1000), Error::Flash, 16384 - 256);
        CHECK(rig.flash.programs == 0);
    }
}

TEST_CASE("ROM recovery reports flash that doesn't take the image")
{
    for (const bool spi : {true, false}) {
        CAPTURE(spi);
        RomRig rig(spi);
        rig.flash.fail_program = true;
        rig.checkNeverWorks(pattern(1000), Error::Flash, 256); // the first block comes last
    }
}

TEST_CASE("ROM recovery leaves the first block erased unless the whole image is right")
{
    for (const bool spi : {true, false}) {
        CAPTURE(spi);
        RomRig rig(spi);
        SUBCASE("another hash")
        {
            rig.image = pattern(2000);
            AuxUpdateJob::Begin b;
            b.size = 2000;
            b.sha256 = drivelink::protocol::sha256(pattern(1999));
            rig.begin(b);
            CHECK(rig.run() == Outcome::Ended);
            rig.checkError(Error::Hash, 0);
        }
        SUBCASE("an abort in the middle")
        {
            rig.on_step = [](RomRig &r) {
                if (r.job.consumed() >= 1024U) {
                    r.job.requestAbort();
                }
            };
            rig.begin(pattern(20'000));
            CHECK(rig.run() == Outcome::Ended);
            CHECK(rig.job.state() == State::Idle);
        }
        SUBCASE("a host that stops")
        {
            rig.feed = false;
            rig.begin(pattern(2000));
            CHECK(rig.run(20'000'000) == Outcome::Running);
            CHECK(rig.job.state() == State::Receiving);
            CHECK(rig.entries == 1);
            rig.job.requestAbort();
            CHECK(rig.run() == Outcome::Ended);
            CHECK(rig.job.state() == State::Idle);
        }
        CHECK(rig.firstBlockErased());
        rig.checkLeft();
    }
}

TEST_CASE("ROM recovery can be aborted at any point")
{
    for (const bool spi : {true, false}) {
        CAPTURE(spi);
        for (int64_t at = 0; at < 4'000'000; at += 7'001) {
            CAPTURE(at);
            RomRig rig(spi, 1000, 256, 0x431, kSmallChip);
            rig.begin(pattern(700));
            if (rig.run(at) != Outcome::Running) {
                break;
            }
            const bool writing_first = rig.job.state() == State::Verifying;
            const bool erasing = rig.flash.erasing(); // cut off, it leaves the sector scrambled
            rig.job.requestAbort();
            const Outcome out = rig.run(100'000);
            // Too late once the image is complete.
            CHECK((out == Outcome::Ended || out == Outcome::Restarted));
            if (out == Outcome::Ended) {
                CHECK(rig.job.state() == State::Idle);
                // Past the first erase the vectors are gone until the very last write.
                CHECK((writing_first || erasing || rig.flash.erases == 0 || rig.firstBlockErased()));
            }
            rig.checkLeft();
        }
    }
}

TEST_CASE("ROM recovery survives a power cut of the aux, and a reboot of the main, at any point")
{
    for (const bool spi : {true, false}) {
        CAPTURE(spi);
        for (const bool main_reboots : {false, true}) {
            CAPTURE(main_reboots);
            for (int64_t at = 0; at < 4'000'000; at += 7'001) {
                CAPTURE(at);
                RomRig rig(spi, 1000, 256, 0x431, kSmallChip);
                const auto image = pattern(700);
                rig.begin(image);
                if (rig.run(at) != Outcome::Running) {
                    break;
                }
                if (main_reboots) {
                    rig.rebootMain();
                    rig.begin(image);
                } else {
                    rig.cutPower();
                }
                CHECK(rig.run() == Outcome::Restarted);
                CHECK(rig.written());
                rig.checkLeft();
            }
        }
    }
}
