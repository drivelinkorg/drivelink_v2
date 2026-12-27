#include "doctest.h"

#include "drivelink/protocol/app_descriptor.hpp"
#include "drivelink/protocol/wire_codec.hpp"
#include "fw_update/app_update.hpp"
#include "fw_update/crc32.hpp"
#include "fw_update/engine.hpp"
#include "fw_update/journal.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <functional>
#include <set>
#include <vector>

namespace {

using namespace fw_update;
namespace p = drivelink::protocol;

constexpr uint32_t kSector = 8192;
constexpr uint32_t kSectors = 7;
constexpr uint32_t kUnit = 32;
constexpr uint32_t kAppBase = 0x08020000u;
constexpr uint8_t kMcu = 3;
constexpr uint16_t kBoard = 5;
constexpr StoreLayout kLayout{.staging = 0x0, .previous = 0x10000, .slot_size = 0x10000, .journal = 0x20000};
constexpr uint32_t kStoreSize = 0x22000;

// A power cut after `countdown` more mutating operations: that operation
// leaves a partial effect and every later one fails until the next "boot".
struct Power {
    int countdown = -1;
    bool dead = false;
    int ops = 0;
    bool cutNow() {
        ++ops;
        if (dead) {
            return true;
        }
        if (countdown > 0 && --countdown == 0) {
            dead = true;
            return true;
        }
        return false;
    }
    void reboot() {
        countdown = -1;
        dead = false;
    }
};

class FakeApp final : public AppFlash {
public:
    explicit FakeApp(Power& power) : m_power(power), bytes(kSector * kSectors, 0xFF), poisoned(kSector * kSectors / kUnit) {}
    uint32_t capacity() const override { return kSector * kSectors; }
    uint32_t sectorSize() const override { return kSector; }
    uint32_t programUnit() const override { return unit; }
    bool read(uint32_t offset, std::span<uint8_t> out) override {
        if (offset > bytes.size() || out.size() > bytes.size() - offset) { return false; }
        for (uint32_t u = offset / kUnit; out.size() && u <= (offset + out.size() - 1) / kUnit; ++u) {
            if (poisoned[u]) { return false; }
        }
        std::copy_n(bytes.begin() + offset, out.size(), out.begin());
        ++reads;
        return true;
    }
    bool eraseSector(uint32_t index) override {
        if (index >= kSectors) { return false; }
        const uint32_t start = index * kSector;
        if (m_power.dead) { return false; }
        if (m_power.cutNow()) {
            std::fill_n(bytes.begin() + start, kSector / 2, 0xFF);
            std::fill_n(poisoned.begin() + start / kUnit + kSector / kUnit / 2, kSector / kUnit / 2, true);
            return false;
        }
        std::fill_n(bytes.begin() + start, kSector, 0xFF);
        std::fill_n(poisoned.begin() + start / kUnit, kSector / kUnit, false);
        ++erases;
        return true;
    }
    bool program(uint32_t offset, std::span<const uint8_t> data) override {
        REQUIRE(offset % kUnit == 0);
        REQUIRE(data.size() % kUnit == 0);
        if (offset + data.size() > bytes.size()) { return false; }
        for (size_t i = 0; i < data.size(); i += kUnit) {
            // H7 flash words are written once per erase.
            REQUIRE(std::all_of(bytes.begin() + offset + i, bytes.begin() + offset + i + kUnit,
                                [](uint8_t b) { return b == 0xFF; }));
        }
        if (m_power.dead) { return false; }
        if (m_power.cutNow()) {
            const size_t half = data.size() / kUnit / 2 * kUnit;
            std::copy_n(data.begin(), half, bytes.begin() + offset);
            poisoned[(offset + half) / kUnit] = true;
            return false;
        }
        std::copy(data.begin(), data.end(), bytes.begin() + offset);
        return true;
    }
    Power& m_power;
    std::vector<uint8_t> bytes;
    std::vector<bool> poisoned;
    int reads = 0;
    int erases = 0;
    uint32_t unit = kUnit;
};

class FakeStore final : public Store {
public:
    explicit FakeStore(Power& power) : m_power(power), bytes(kStoreSize, 0xFF) {}
    bool read(uint32_t address, std::span<uint8_t> out) override {
        if (fail_reads || address > bytes.size() || out.size() > bytes.size() - address) { return false; }
        if (address < bad_end && address + out.size() > bad_begin) { return false; }
        std::copy_n(bytes.begin() + address, out.size(), out.begin());
        return true;
    }
    bool program(uint32_t address, std::span<const uint8_t> data) override {
        REQUIRE(address / kPageSize == (address + data.size() - 1) / kPageSize);
        if (address + data.size() > bytes.size()) { return false; }
        if (m_power.dead) { return false; }
        if (address >= kLayout.journal) {
            if (journal_writes_pass > 0) {
                --journal_writes_pass;
            } else if (journal_writes_fail > 0) {
                --journal_writes_fail;
                return false;
            }
        }
        size_t n = data.size();
        const bool cut = m_power.cutNow();
        if (cut) { n /= 2; }
        for (size_t i = 0; i < n; ++i) { bytes[address + i] &= data[i]; }
        return !cut;
    }
    bool eraseSector(uint32_t address) override {
        REQUIRE(address % kSectorSize == 0);
        if (address >= bytes.size() || m_power.dead) { return false; }
        if (m_power.cutNow()) {
            std::fill_n(bytes.begin() + address, kSectorSize / 2, 0xFF);
            std::fill_n(bytes.begin() + address + kSectorSize / 2, kSectorSize / 2, 0x5A);
            return false;
        }
        std::fill_n(bytes.begin() + address, kSectorSize, 0xFF);
        return true;
    }
    Power& m_power;
    std::vector<uint8_t> bytes;
    bool fail_reads = false;
    // Reads touching [bad_begin, bad_end) fail, as a NOR that stops answering.
    uint32_t bad_begin = 0;
    uint32_t bad_end = 0;
    // After journal_writes_pass more journal programs, the next
    // journal_writes_fail fail without writing anything.
    int journal_writes_pass = 0;
    int journal_writes_fail = 0;
};

class TestPlatform final : public Platform {
public:
    bool vectorValid(uint32_t sp, uint32_t pc) const override {
        return sp >= 0x20000000u && sp <= 0x24100000u && (pc & 1u) != 0u && pc >= kAppBase &&
               pc < kAppBase + kSector * kSectors;
    }
    void kick() override { ++kicks; }
    // The step that was running when the power went.
    void progress(Phase phase, uint8_t sector) override {
        if (on_progress) {
            on_progress(phase, sector);
        }
        if (power == nullptr || !power->dead) {
            last_phase = phase;
            last_sector = sector;
        }
    }
    const Power* power = nullptr;
    std::function<void(Phase, uint8_t)> on_progress;
    int kicks = 0;
    Phase last_phase = Phase::Idle;
    uint8_t last_sector = 0;
};

struct Image {
    std::vector<uint8_t> bytes;
    Sha256Digest elf{};
    ImageInfo staged() const {
        return ImageInfo{.valid = true, .size = static_cast<uint32_t>(bytes.size()), .crc32 = 0,
                         .sha256 = p::sha256(bytes), .elf_sha256 = elf};
    }
};

Image makeImage(uint8_t seed, uint32_t size, uint16_t board = kBoard, uint8_t mcu = kMcu) {
    Image img;
    img.bytes.resize(size);
    uint32_t x = 0x9E3779B9u * (seed + 1u);
    for (auto& b : img.bytes) {
        x = x * 1664525u + 1013904223u;
        b = static_cast<uint8_t>(x >> 24);
    }
    p::wire::Writer vec(img.bytes.data(), 8);
    vec.appendU32Le(0x24001000u);
    vec.appendU32Le(kAppBase + 0x301u);
    for (size_t i = 0; i < img.elf.size(); ++i) { img.elf[i] = static_cast<uint8_t>(seed * 7 + i + 1); }
    p::wire::Writer d(img.bytes.data() + 0x200, p::kAppDescriptorBytes);
    d.appendBytes(p::kAppMagic.data(), p::kAppMagic.size());
    d.appendU8(p::kAppDescriptorVersion);
    d.appendU8(mcu);
    d.appendU16Le(board);
    d.appendU32Le(0x1234u);
    std::array<char, 32> version{};
    std::snprintf(version.data(), version.size(), "0.%u.0", seed);
    d.appendBytes(reinterpret_cast<const uint8_t*>(version.data()), 32);
    d.appendBytes(img.elf.data(), 8);
    d.appendBytes(img.elf.data(), 32);
    std::array<uint8_t, p::kAppImageNameBytes> image{};
    REQUIRE(p::writeImageNameField(image, "stm32h723"));
    d.appendBytes(image.data(), image.size());
    return img;
}

struct Bench {
    Power power;
    FakeApp app{power};
    FakeStore store{power};
    TestPlatform platform;
    EngineConfig config{.mcu_kind = kMcu, .board_id = kBoard, .layout = kLayout};
    std::array<uint8_t, 1024> scratch{};

    Bench() { platform.power = &power; }
    BootDecision boot() { return runBoot(app, store, config, platform, scratch); }

    void dfuFlash(const Image& img) {
        std::fill(app.bytes.begin(), app.bytes.end(), 0xFF);
        std::copy(img.bytes.begin(), img.bytes.end(), app.bytes.begin());
    }

    BootState journalState() {
        Journal j(store, kLayout.journal);
        REQUIRE(j.load() != Journal::Load::IoError);
        return j.state();
    }

    // What the app's OTA backend does: fill staging, then request the install.
    void stage(const Image& img, bool request = true) {
        std::fill_n(store.bytes.begin() + kLayout.staging, kLayout.slot_size, 0xFF);
        std::copy(img.bytes.begin(), img.bytes.end(), store.bytes.begin() + kLayout.staging);
        if (!request) { return; }
        Journal j(store, kLayout.journal);
        REQUIRE(j.load() != Journal::Load::IoError);
        BootState next = j.state();
        next.phase = Phase::InstallRequested;
        next.staged = img.staged();
        next.result = Result::None;
        REQUIRE(j.append(next));
    }

    void confirm() {
        Journal j(store, kLayout.journal);
        REQUIRE(j.load() == Journal::Load::Found);
        BootState next = j.state();
        REQUIRE(next.phase == Phase::Trial);
        next.phase = Phase::Idle;
        next.trial_boots = 0;
        next.result = Result::Confirmed;
        REQUIRE(j.append(next));
    }

    bool appHolds(const Image& img) const {
        return std::equal(img.bytes.begin(), img.bytes.end(), app.bytes.begin());
    }
};

// `b` runs `old`, then boots with `neu` staged and the power cut at write or
// erase `cut`: of the install or, with `rollback`, of the next boot, which
// rolls the unconfirmed image back. Returns the cut boot's decision.
// b.power.dead stays false when that boot finished before the cut.
BootDecision cutBoot(Bench& b, const Image& old, const Image& neu, int cut, bool rollback = false) {
    b.dfuFlash(old);
    REQUIRE(b.boot().launch);
    b.stage(neu);
    if (rollback) {
        const BootDecision installed = b.boot();
        REQUIRE(installed.state.phase == Phase::Trial);
        CHECK(installed.resumed_phase == Phase::Idle);  // Nothing was cut.
    }
    b.power.countdown = cut;
    return b.boot();
}

// Boots until the engine launches or holds without a power cut.
BootDecision settle(Bench& b) {
    b.power.reboot();
    BootDecision d = b.boot();
    for (int i = 0; i < 3 && d.state.phase != Phase::Idle && d.state.phase != Phase::Trial; ++i) {
        d = b.boot();
    }
    return d;
}

}  // namespace

TEST_CASE("fw_update: CRC-32 matches zlib") {
    const char* text = "123456789";
    CHECK(crc32(std::span(reinterpret_cast<const uint8_t*>(text), 9)) == 0xCBF43926u);
    CHECK(crc32({}) == 0u);
}

TEST_CASE("fw_update: records round-trip and reject damage") {
    BootState s;
    s.phase = Phase::Rollback;
    s.progress = 3;
    s.generation = 1;
    s.trial_boots = 1;
    s.result = Result::ProgramFailed;
    s.installed = makeImage(1, 5000).staged();
    s.installed.crc32 = 0xDEADBEEFu;
    s.previous = makeImage(2, 7000).staged();
    s.staged.size = 9;
    std::array<uint8_t, kRecordBytes> rec{};
    encodeRecord(s, 0x12345678u, rec);
    BootState out;
    uint32_t seq = 0;
    REQUIRE(decodeRecord(rec, out, seq));
    CHECK(out == s);
    CHECK(seq == 0x12345678u);
    for (size_t i : {size_t{0}, size_t{5}, size_t{100}, kRecordBytes - 1}) {
        auto bad = rec;
        bad[i] ^= 0x01u;
        CHECK_FALSE(decodeRecord(bad, out, seq));
    }
}

TEST_CASE("fw_update: the journal keeps the newest record across sector switches") {
    Power power;
    FakeStore store(power);
    Journal j(store, kLayout.journal);
    CHECK(j.load() == Journal::Load::Empty);
    BootState s;
    for (uint8_t i = 0; i < 40; ++i) {
        s.progress = i;
        REQUIRE(j.append(s));
        Journal again(store, kLayout.journal);
        REQUIRE(again.load() == Journal::Load::Found);
        CHECK(again.state().progress == i);
        CHECK(again.sequence() == i + 1u);
    }
    // A torn record in the next slot is skipped, and the next append lands after it.
    Journal j2(store, kLayout.journal);
    REQUIRE(j2.load() == Journal::Load::Found);
    const uint32_t seq = j2.sequence();
    power.countdown = 1;
    s.progress = 99;
    CHECK_FALSE(j2.append(s));
    power.reboot();
    Journal j3(store, kLayout.journal);
    REQUIRE(j3.load() == Journal::Load::Found);
    CHECK(j3.state().progress == 39);
    CHECK(j3.sequence() == seq);
    s.progress = 41;
    REQUIRE(j3.append(s));
    Journal j4(store, kLayout.journal);
    REQUIRE(j4.load() == Journal::Load::Found);
    CHECK(j4.state().progress == 41);
}

TEST_CASE("fw_update: a power cut during any journal append keeps a valid record") {
    for (int cut = 1; cut < 80; ++cut) {
        Power power;
        FakeStore store(power);
        BootState s;
        {
            Journal j(store, kLayout.journal);
            j.load();
            for (uint8_t i = 0; i < 20; ++i) {
                s.progress = i;
                REQUIRE(j.append(s));
            }
        }
        power.countdown = cut;
        Journal j(store, kLayout.journal);
        j.load();
        uint8_t last = 19;
        for (uint8_t i = 20; i < 40 && !power.dead; ++i) {
            s.progress = i;
            if (j.append(s)) { last = i; }
        }
        power.reboot();
        Journal after(store, kLayout.journal);
        REQUIRE(after.load() == Journal::Load::Found);
        CHECK(after.state().progress == last);
    }
}

TEST_CASE("fw_update: a format-2 DFU app supersedes an install recorded under format 1") {
    Bench b;
    auto old = makeImage(1, 20000);
    constexpr size_t descriptor_offset = 0x200;
    constexpr size_t format_1_bytes = 88;
    old.bytes[descriptor_offset + p::kAppMagic.size()] = 1;
    std::fill_n(old.bytes.begin() + descriptor_offset + format_1_bytes, p::kAppImageNameBytes, 0x5Au);
    b.dfuFlash(old);
    {
        // The previous loader recorded the installed image using the same
        // journal format, before the app descriptor grew the image name.
        Journal journal(b.store, kLayout.journal);
        REQUIRE(journal.load() == Journal::Load::Empty);
        BootState installed;
        installed.installed = old.staged();
        installed.installed.crc32 = crc32(old.bytes);
        installed.result = Result::Confirmed;
        REQUIRE(journal.append(installed));
    }
    const auto held = b.boot();
    CHECK_FALSE(held.launch);
    CHECK(held.hold == Hold::CorruptImage);

    const auto replacement = makeImage(2, 22016);
    b.dfuFlash(replacement);
    const auto adopted = b.boot();
    REQUIRE(adopted.launch);
    const auto journal = b.journalState();
    CHECK(journal.phase == Phase::Idle);
    CHECK(journal.result == Result::Adopted);
    CHECK(journal.installed.valid);
    CHECK(journal.installed.elf_sha256 == replacement.elf);
    CHECK(journal.installed.size == replacement.bytes.size());
    CHECK(journal.installed.crc32 == crc32(replacement.bytes));
    CHECK(b.boot().launch);
}

TEST_CASE("fw_update: a DFU-flashed app is adopted and then CRC-checked") {
    Bench b;
    const Image old = makeImage(1, 20000);
    b.dfuFlash(old);
    auto d = b.boot();
    CHECK(d.launch);
    CHECK(d.state.result == Result::Adopted);
    CHECK(d.state.installed.valid);
    CHECK(d.state.installed.elf_sha256 == old.elf);
    CHECK(d.state.installed.size == 20000u);
    d = b.boot();
    CHECK(d.launch);
    CHECK(b.journalState().result == Result::Adopted);

    SUBCASE("a damaged byte holds as corrupt") {
        b.app.bytes[15000] ^= 0x40u;
        d = b.boot();
        CHECK_FALSE(d.launch);
        CHECK(d.hold == Hold::CorruptImage);
    }
    SUBCASE("an ECC error holds as corrupt") {
        b.app.poisoned[12000 / kUnit] = true;
        d = b.boot();
        CHECK(d.hold == Hold::CorruptImage);
    }
    SUBCASE("an erased app holds for DFU") {
        std::fill(b.app.bytes.begin(), b.app.bytes.end(), 0xFF);
        d = b.boot();
        CHECK(d.hold == Hold::NoApp);
    }
    SUBCASE("a NOR that does not answer still launches a valid app") {
        b.store.fail_reads = true;
        d = b.boot();
        CHECK(d.launch);
        CHECK(d.journal_unavailable);
    }
}

TEST_CASE("fw_update: install, trial, confirm and rollback") {
    Bench b;
    const Image old = makeImage(1, 20000);
    const Image neu = makeImage(2, 30000);
    b.dfuFlash(old);
    REQUIRE(b.boot().launch);
    b.stage(neu);
    auto d = b.boot();
    CHECK(d.launch);
    CHECK(d.image_changed);
    CHECK(b.appHolds(neu));
    CHECK(d.state.phase == Phase::Trial);
    CHECK(d.state.generation == 1);
    CHECK(d.state.result == Result::Installed);
    CHECK(d.state.previous.valid);
    CHECK(d.state.previous.elf_sha256 == old.elf);
    CHECK(d.state.installed.elf_sha256 == neu.elf);
    CHECK_FALSE(d.state.staged.valid);
    CHECK(b.platform.kicks > 0);

    SUBCASE("confirmed: it stays") {
        b.confirm();
        d = b.boot();
        CHECK(d.launch);
        CHECK_FALSE(d.image_changed);
        CHECK(b.appHolds(neu));
        CHECK(d.state.generation == 1);
        CHECK(d.state.result == Result::Confirmed);
    }
    SUBCASE("a reset without CONFIRM rolls back once") {
        d = b.boot();
        CHECK(d.launch);
        CHECK(d.image_changed);
        CHECK(b.appHolds(old));
        CHECK(d.state.phase == Phase::Idle);
        CHECK(d.state.result == Result::RolledBack);
        CHECK(d.state.generation == 0);
        CHECK(d.state.installed.elf_sha256 == old.elf);
        d = b.boot();
        CHECK(d.launch);
        CHECK_FALSE(d.image_changed);
        CHECK(b.appHolds(old));
    }
    SUBCASE("a DFU reflash during the trial is adopted, not rolled back") {
        const Image other = makeImage(3, 10000);
        b.dfuFlash(other);
        d = b.boot();
        CHECK(d.launch);
        CHECK(b.appHolds(other));
        CHECK(d.state.result == Result::Adopted);
        CHECK(d.state.phase == Phase::Idle);
    }
}

TEST_CASE("fw_update: a bad staged image is rejected without touching the app") {
    Bench b;
    const Image old = makeImage(1, 20000);
    b.dfuFlash(old);
    REQUIRE(b.boot().launch);
    const int erases = b.app.erases;
    Image bad = makeImage(2, 30000);
    SUBCASE("wrong hash") {
        b.stage(bad);
        b.store.bytes[kLayout.staging + 25000] ^= 1u;
    }
    SUBCASE("wrong board") {
        bad = makeImage(2, 30000, kBoard + 1);
        b.stage(bad);
    }
    SUBCASE("wrong MCU") {
        bad = makeImage(2, 30000, kBoard, 1);
        b.stage(bad);
    }
    SUBCASE("too big") {
        bad = makeImage(2, kSector * kSectors + kUnit);
        b.stage(bad);
    }
    auto d = b.boot();
    CHECK(d.launch);
    CHECK(d.state.result == Result::Rejected);
    CHECK(d.state.generation == 0);
    CHECK(b.app.erases == erases);
    CHECK(b.appHolds(old));
}

TEST_CASE("fw_update: an install on an empty board keeps the new image when it cannot roll back") {
    Bench b;
    const Image neu = makeImage(2, 30000);
    b.stage(neu);
    auto d = b.boot();
    CHECK(d.launch);
    CHECK(b.appHolds(neu));
    CHECK_FALSE(d.state.previous.valid);
    d = b.boot();
    CHECK(d.launch);
    CHECK(d.state.result == Result::RollbackUnavailable);
    CHECK(b.appHolds(neu));
}

TEST_CASE("fw_update: a power cut at every write and erase of an install ends on the new image") {
    const Image old = makeImage(1, 20000);
    const Image neu = makeImage(2, 30000);
    int completed = 0;
    for (int cut = 1; cut < 400; ++cut) {
        CAPTURE(cut);
        Bench b;
        const BootDecision first = cutBoot(b, old, neu, cut);
        if (!b.power.dead) {
            // The whole install ran before the cut point: every point was covered.
            completed = cut;
            CHECK(first.launch);
            break;
        }
        const BootDecision d = settle(b);
        CHECK(d.launch);
        CHECK(b.appHolds(neu));
        CHECK(d.state.phase == Phase::Trial);
        CHECK(d.state.generation == 1);
        CHECK(d.state.previous.valid);
        // Every later boot agrees: the unconfirmed image rolls back to the old one.
        const BootDecision r = b.boot();
        CHECK(r.launch);
        CHECK(b.appHolds(old));
        CHECK(r.state.generation == 0);
    }
    CHECK(completed > 20);
}

TEST_CASE("fw_update: a power cut at every write and erase of a rollback ends on the old image") {
    const Image old = makeImage(1, 20000);
    const Image neu = makeImage(2, 30000);
    int completed = 0;
    for (int cut = 1; cut < 400; ++cut) {
        CAPTURE(cut);
        Bench b;
        cutBoot(b, old, neu, cut, true);
        if (!b.power.dead) {
            completed = cut;
            break;
        }
        const BootDecision d = settle(b);
        CHECK(d.launch);
        CHECK(b.appHolds(old));
        CHECK(d.state.phase == Phase::Idle);
        CHECK(d.state.result == Result::RolledBack);
        CHECK(d.state.generation == 0);
        const BootDecision again = b.boot();
        CHECK(again.launch);
        CHECK_FALSE(again.image_changed);
    }
    CHECK(completed > 10);
}

TEST_CASE("fw_update: the boot after a cut install or rollback names the step it resumed (multi_controller/D-154)") {
    const Image old = makeImage(1, 20000);
    const Image neu = makeImage(2, 30000);  // Four test sectors, so a cut can land mid-copy.
    std::set<std::pair<int, int>> seen;
    for (const bool rollback : {false, true}) {
        for (int cut = 1; cut < 600; ++cut) {
            CAPTURE(rollback);
            CAPTURE(cut);
            Bench b;
            cutBoot(b, old, neu, cut, rollback);
            if (!b.power.dead) {
                break;
            }
            b.power.reboot();
            const BootState cut_at = b.journalState();
            const BootDecision d = b.boot();
            CHECK(d.launch);
            const bool copying = cut_at.phase == Phase::Backup || cut_at.phase == Phase::Program ||
                                 cut_at.phase == Phase::Rollback;
            if (copying) {
                CHECK(d.resumed_phase == cut_at.phase);
                CHECK(d.resumed_sector == cut_at.progress);
                seen.insert({static_cast<int>(cut_at.phase), cut_at.progress});
            } else {
                CHECK(d.resumed_phase == Phase::Idle);
                CHECK(d.resumed_sector == 0);
            }
            CHECK(b.appHolds(rollback ? old : neu));
            // The boot after that resumed nothing.
            CHECK(b.boot().resumed_phase == Phase::Idle);
        }
    }
    // The cuts covered every copy phase and later sectors, not only the first.
    CHECK(seen.count({static_cast<int>(Phase::Backup), 0}) == 1);
    CHECK(seen.count({static_cast<int>(Phase::Program), 2}) == 1);
    CHECK(seen.count({static_cast<int>(Phase::Rollback), 1}) == 1);
}

TEST_CASE("fw_update: usedAppSize finds the last written program unit") {
    Power power;
    FakeApp app(power);
    uint32_t size = 1;
    REQUIRE(usedAppSize(app, size));
    CHECK(size == 0u);
    app.bytes[100] = 0;
    REQUIRE(usedAppSize(app, size));
    CHECK(size == 128u);
    app.bytes[kSector * kSectors - 1] = 0;
    REQUIRE(usedAppSize(app, size));
    CHECK(size == kSector * kSectors);
}

TEST_CASE("fw_update: an interrupted first sector never looks bootable without the journal") {
    const Image old = makeImage(1, 20000);
    const Image neu = makeImage(2, 30000);
    int checked = 0;
    for (int cut = 1; cut < 400; ++cut) {
        CAPTURE(cut);
        Bench b;
        cutBoot(b, old, neu, cut);
        if (!b.power.dead) {
            break;
        }
        // Only cuts that leave the first sector of the new image incomplete.
        if (b.platform.last_phase != Phase::Program || b.platform.last_sector != 0 ||
            std::equal(neu.bytes.begin(), neu.bytes.begin() + kSector, b.app.bytes.begin())) {
            continue;
        }
        b.power.reboot();
        b.store.fail_reads = true;
        const BootDecision d = b.boot();
        CHECK_FALSE(d.launch);
        CHECK(d.hold == Hold::NoApp);
        ++checked;
    }
    CHECK(checked > 3);
}

namespace {

constexpr uint32_t kAppCapacity = kSector * kSectors;

UpdateStatus upload(AppUpdate& up, const std::vector<uint8_t>& bytes, size_t chunk = 700) {
    if (const auto st = up.begin(static_cast<uint32_t>(bytes.size())); st != UpdateStatus::Ok) { return st; }
    for (size_t off = 0; off < bytes.size(); off += chunk) {
        const size_t n = std::min(chunk, bytes.size() - off);
        if (const auto st = up.write(std::span(bytes).subspan(off, n)); st != UpdateStatus::Ok) { return st; }
    }
    return up.finish();
}

SlotInfo slots(AppUpdate& up) {
    SlotInfo s;
    REQUIRE(up.info(s) == UpdateStatus::Ok);
    return s;
}

}  // namespace

TEST_CASE("fw_update: the app stages, selects and confirms through AppUpdate") {
    Bench b;
    const Image old = makeImage(1, 20000);
    const Image neu = makeImage(2, 30001);  // Not a whole number of pages or words.
    b.dfuFlash(old);
    REQUIRE(b.boot().launch);
    // Leftovers in staging must not survive into the new upload.
    std::fill_n(b.store.bytes.begin() + kLayout.staging, kLayout.slot_size, 0x00);

    AppUpdate up(b.store, kLayout, kAppCapacity);
    auto s = slots(up);
    CHECK(s.running == 0);
    CHECK(s.selected == 0);
    CHECK_FALSE(s.pending);
    CHECK(s.capacity == kAppCapacity);

    REQUIRE(upload(up, neu.bytes) == UpdateStatus::Ok);
    std::array<uint8_t, 64> back{};
    REQUIRE(up.read(0x200, back) == UpdateStatus::Ok);
    CHECK(std::equal(back.begin(), back.end(), neu.bytes.begin() + 0x200));
    CHECK(slots(up).selected == 0);
    REQUIRE(up.select() == UpdateStatus::Ok);
    CHECK(up.select() == UpdateStatus::Ok);  // A retried select is harmless.
    s = slots(up);
    CHECK(s.running == 0);
    CHECK(s.selected == 1);
    CHECK(up.abort() == UpdateStatus::InvalidState);
    CHECK(up.begin(100) == UpdateStatus::InvalidState);

    auto d = b.boot();
    REQUIRE(d.launch);
    CHECK(d.image_changed);
    CHECK(b.appHolds(neu));
    AppUpdate after(b.store, kLayout, kAppCapacity);
    s = slots(after);
    CHECK(s.running == 1);
    CHECK(s.selected == 1);
    CHECK(s.pending);
    bool unconfirmed = false;
    REQUIRE(AppUpdate::unconfirmed(b.store, kLayout, unconfirmed) == UpdateStatus::Ok);
    CHECK(unconfirmed);
    CHECK(after.begin(100) == UpdateStatus::InvalidState);  // No new upload during a trial.

    SUBCASE("confirmed") {
        REQUIRE(after.confirm() == UpdateStatus::Ok);
        CHECK_FALSE(slots(after).pending);
        CHECK(after.confirm() == UpdateStatus::Ok);
        d = b.boot();
        CHECK_FALSE(d.image_changed);
        CHECK(b.appHolds(neu));
        CHECK(slots(after).running == 1);
        REQUIRE(AppUpdate::unconfirmed(b.store, kLayout, unconfirmed) == UpdateStatus::Ok);
        CHECK_FALSE(unconfirmed);
    }
    SUBCASE("not confirmed: the next boot rolls back and the slot flips back") {
        d = b.boot();
        CHECK(d.image_changed);
        CHECK(b.appHolds(old));
        s = slots(after);
        CHECK(s.running == 0);
        CHECK(s.selected == 0);
        CHECK_FALSE(s.pending);
    }
}

TEST_CASE("fw_update: AppUpdate refuses out-of-order and bad uploads") {
    Bench b;
    const Image old = makeImage(1, 20000);
    b.dfuFlash(old);
    REQUIRE(b.boot().launch);
    AppUpdate up(b.store, kLayout, kAppCapacity);
    const std::array<uint8_t, 4> four{1, 2, 3, 4};

    CHECK(up.begin(0) == UpdateStatus::InvalidSize);
    CHECK(up.begin(kAppCapacity + 1) == UpdateStatus::InvalidSize);
    CHECK(up.write(four) == UpdateStatus::InvalidState);
    CHECK(up.finish() == UpdateStatus::InvalidState);
    CHECK(up.select() == UpdateStatus::InvalidState);

    REQUIRE(up.begin(6) == UpdateStatus::Ok);
    CHECK(up.begin(6) == UpdateStatus::InvalidState);
    REQUIRE(up.write(four) == UpdateStatus::Ok);
    CHECK(up.write(four) == UpdateStatus::InvalidSize);  // Past the announced size.
    CHECK(up.finish() == UpdateStatus::InvalidState);    // Not all written.
    std::array<uint8_t, 8> big{};
    CHECK(up.read(0, big) == UpdateStatus::InvalidSize); // Beyond what was written.
    REQUIRE(up.abort() == UpdateStatus::Ok);

    SUBCASE("no app descriptor") {
        std::vector<uint8_t> blob(5000, 0x42);
        CHECK(upload(up, blob) == UpdateStatus::BadImage);
        CHECK(up.select() == UpdateStatus::InvalidState);
    }
    SUBCASE("the Store loses a bit after the write") {
        const Image neu = makeImage(2, 9000);
        REQUIRE(up.begin(static_cast<uint32_t>(neu.bytes.size())) == UpdateStatus::Ok);
        REQUIRE(up.write(neu.bytes) == UpdateStatus::Ok);
        b.store.bytes[kLayout.staging + 4000] ^= 0x10;
        CHECK(up.finish() == UpdateStatus::BadImage);
        CHECK(up.select() == UpdateStatus::InvalidState);
    }
    SUBCASE("an unreadable journal") {
        b.store.fail_reads = true;
        SlotInfo s;
        CHECK(up.info(s) == UpdateStatus::Io);
        bool unconfirmed = false;
        CHECK(AppUpdate::unconfirmed(b.store, kLayout, unconfirmed) == UpdateStatus::Io);
        CHECK(up.begin(100) == UpdateStatus::Io);
    }
    SUBCASE("a staged image the loader rejects leaves the slots as they were") {
        const Image other_board = makeImage(4, 9000, static_cast<uint16_t>(kBoard + 1));
        REQUIRE(upload(up, other_board.bytes) == UpdateStatus::Ok);  // The service checks the board.
        REQUIRE(up.select() == UpdateStatus::Ok);
        const auto d = b.boot();
        CHECK(d.launch);
        CHECK_FALSE(d.image_changed);
        CHECK(d.state.result == Result::Rejected);
        const auto s = slots(up);
        CHECK(s.running == 0);
        CHECK(s.selected == 0);
    }
}

TEST_CASE("fw_update: an image cut short by a power cut never launches without the journal") {
    // Program and Rollback write the vector table after every other sector,
    // so a loader that cannot read the NOR never launches a mix of images.
    const Image old = makeImage(1, 20000);
    const Image neu = makeImage(2, 30000);
    int completed = 0;
    for (int cut = 1; cut < 400; ++cut) {
        CAPTURE(cut);
        Bench b;
        cutBoot(b, old, neu, cut);
        if (!b.power.dead) {
            completed = cut;
            break;
        }
        b.power.reboot();
        b.store.fail_reads = true;
        const BootDecision blind = b.boot();
        CHECK(blind.journal_unavailable);
        if (blind.launch) {
            CHECK((b.appHolds(old) || b.appHolds(neu)));
        }
        b.store.fail_reads = false;
        const BootDecision d = settle(b);
        CHECK(d.launch);
        CHECK(b.appHolds(neu));
    }
    CHECK(completed > 20);
}

TEST_CASE("fw_update: a rollback that cannot read the backup leaves no bootable mix") {
    const Image old = makeImage(1, 20000);
    const Image neu = makeImage(2, 30000);
    Bench b;
    b.dfuFlash(old);
    REQUIRE(b.boot().launch);
    b.stage(neu);
    REQUIRE(b.boot().state.phase == Phase::Trial);
    // The NOR stops answering in the middle of the backup's second sector.
    b.store.bad_begin = kLayout.previous + kSector + 100;
    b.store.bad_end = b.store.bad_begin + 1;
    const BootDecision failed = b.boot();
    CHECK_FALSE(failed.launch);
    CHECK(failed.hold == Hold::CorruptImage);
    CHECK(failed.state.result == Result::RollbackFailed);
    CHECK_FALSE(failed.state.installed.valid);
    // The next boot finds no vector table, so it holds rather than adopting
    // the old first sector with the new sectors after it.
    const BootDecision next = b.boot();
    CHECK_FALSE(next.launch);
    CHECK(next.hold == Hold::NoApp);
    // ROM DFU recovers: the reflashed image is adopted.
    b.store.bad_begin = b.store.bad_end = 0;
    b.dfuFlash(old);
    const BootDecision recovered = b.boot();
    CHECK(recovered.launch);
    CHECK(recovered.state.result == Result::Adopted);
}

TEST_CASE("fw_update: a failed install without a backup leaves no bootable mix") {
    const Image neu = makeImage(2, 30000);
    Bench b;
    b.stage(neu);  // An empty board: nothing to back up.
    // Staging stops answering once the copy reaches its second sector.
    b.platform.on_progress = [&](Phase phase, uint8_t sector) {
        if (phase == Phase::Program && sector == 1u) {
            b.store.bad_begin = kLayout.staging + kSector + 100;
            b.store.bad_end = b.store.bad_begin + 1;
        }
    };
    const BootDecision failed = b.boot();
    b.platform.on_progress = nullptr;
    CHECK_FALSE(failed.launch);
    CHECK(failed.state.result == Result::ProgramFailed);
    CHECK(b.boot().hold == Hold::NoApp);
}

TEST_CASE("fw_update: a program unit the copy can't use is refused before the sector is erased") {
    const Image neu = makeImage(2, 30000);
    Bench b;
    b.stage(neu);  // An empty board: nothing to back up.
    SUBCASE("zero") { b.app.unit = 0; }
    SUBCASE("larger than the loader's buffers for one") { b.app.unit = 128; }
    const BootDecision failed = b.boot();
    CHECK_FALSE(failed.launch);
    CHECK(failed.hold == Hold::CorruptImage);
    CHECK(failed.state.result == Result::ProgramFailed);
    CHECK(b.app.erases == 1);  // Only the first sector, which makes sure that nothing boots.
}

TEST_CASE("fw_update: an installed image without a readable descriptor holds") {
    const Image old = makeImage(1, 20000);
    Bench b;
    b.dfuFlash(old);
    REQUIRE(b.boot().state.installed.valid);
    SUBCASE("a flipped byte in the magic") { b.app.bytes[0x200] ^= 0x01; }
    SUBCASE("an uncorrectable ECC error") { b.app.poisoned[0x200 / kUnit] = true; }
    const BootDecision d = b.boot();
    CHECK_FALSE(d.launch);
    CHECK(d.hold == Hold::CorruptImage);
}

TEST_CASE("fw_update: a lost trial record is reported as unconfirmed and written next boot") {
    const Image old = makeImage(1, 20000);
    const Image neu = makeImage(2, 30000);
    const uint8_t last = static_cast<uint8_t>((neu.bytes.size() + kSector - 1) / kSector - 1);
    // One append tries two slots, then the freshly erased other sector: three
    // failed programs fail it. 3 fails the first try, 6 fails both.
    for (const int failures : {3, 6}) {
        CAPTURE(failures);
        Bench b;
        b.dfuFlash(old);
        REQUIRE(b.boot().launch);
        b.stage(neu);
        // After the last sector's progress record, fail the Trial record.
        b.platform.on_progress = [&](Phase phase, uint8_t sector) {
            if (phase == Phase::Program && sector == last) {
                b.store.journal_writes_pass = 1;
                b.store.journal_writes_fail = failures;
            }
        };
        const BootDecision d = b.boot();
        b.platform.on_progress = nullptr;
        CHECK(d.launch);
        CHECK(b.appHolds(neu));
        AppUpdate update(b.store, kLayout, kSector * kSectors);
        SlotInfo info{};
        REQUIRE(update.info(info) == UpdateStatus::Ok);
        CHECK(info.running == 1u);
        CHECK(info.selected == 1u);
        CHECK(info.pending);
        bool unconfirmed = false;
        REQUIRE(AppUpdate::unconfirmed(b.store, kLayout, unconfirmed) == UpdateStatus::Ok);
        CHECK(unconfirmed);
        if (failures == 3) {
            CHECK(b.journalState().phase == Phase::Trial);  // the retry wrote it
            continue;
        }
        CHECK(b.journalState().phase == Phase::Program);
        CHECK(update.confirm() == UpdateStatus::InvalidState);
        // The next boot copies nothing and records the trial.
        const int erases = b.app.erases;
        const BootDecision again = b.boot();
        CHECK(again.launch);
        CHECK(b.app.erases == erases);
        CHECK(again.state.phase == Phase::Trial);
        CHECK(again.state.generation == 1u);
        CHECK(b.appHolds(neu));
    }
}

TEST_CASE("fw_update: a journal write that fails its read-back never reuses its sequence") {
    Power power;
    FakeStore store(power);
    Journal j(store, kLayout.journal);
    REQUIRE(j.load() == Journal::Load::Empty);
    BootState a{};
    a.phase = Phase::Idle;
    REQUIRE(j.append(a));
    const uint32_t first = j.sequence();
    // One program that reports failure: its record may still be on the NOR.
    store.journal_writes_fail = 1;
    BootState b2 = a;
    b2.result = Result::Confirmed;
    REQUIRE(j.append(b2));  // the retry in the next slot
    CHECK(j.sequence() == first + 2u);
    Journal again(store, kLayout.journal);
    REQUIRE(again.load() == Journal::Load::Found);
    CHECK(again.state().result == Result::Confirmed);
}

TEST_CASE("fw_update: the shared descriptor target check (H723 engine and aux bootloader)") {
    struct VectorReader final : ImageReader {
        const std::vector<uint8_t>& bytes;
        bool fail = false;
        explicit VectorReader(const std::vector<uint8_t>& b) : bytes(b) {}
        bool read(uint32_t offset, std::span<uint8_t> out) override {
            if (fail || offset + out.size() > bytes.size()) { return false; }
            std::copy_n(bytes.begin() + offset, out.size(), out.begin());
            return true;
        }
    };
    std::array<uint8_t, 96> scratch{};  // smaller than the descriptor: it spans chunks
    p::AppDescriptor desc;
    const Image good = makeImage(1, 6000);
    VectorReader reader(good.bytes);
    CHECK(checkTarget(reader, 6000, scratch, kMcu, kBoard, desc) == TargetCheck::Ok);
    CHECK(desc.elf_sha256 == good.elf);
    CHECK(scanDescriptor(reader, 6000, scratch, desc));
    CHECK(checkTarget(reader, 6000, scratch, kMcu + 1, kBoard, desc) == TargetCheck::WrongMcu);
    CHECK(checkTarget(reader, 6000, scratch, kMcu, kBoard + 1, desc) == TargetCheck::WrongBoard);
    // Only the image's own bytes count: a size that ends before the descriptor finds none.
    CHECK(checkTarget(reader, 64, scratch, kMcu, kBoard, desc) == TargetCheck::NoDescriptor);
    reader.fail = true;
    CHECK(checkTarget(reader, 6000, scratch, kMcu, kBoard, desc) == TargetCheck::NoDescriptor);
    CHECK_FALSE(scanDescriptor(reader, 6000, std::span<uint8_t>{}, desc));

    const Image other = makeImage(2, 6000, kBoard, kMcu + 2);
    VectorReader other_reader(other.bytes);
    CHECK(checkTarget(other_reader, 6000, scratch, kMcu, kBoard, desc) == TargetCheck::WrongMcu);
}
