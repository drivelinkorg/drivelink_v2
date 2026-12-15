#include "fw_update/engine.hpp"

#include <algorithm>
#include <array>
#include <optional>

namespace fw_update {
namespace {

using drivelink::protocol::AppDescriptor;
using drivelink::protocol::AppDescriptorScanner;
using drivelink::protocol::kAppDescriptorScanBytes;
using drivelink::protocol::Sha256;

constexpr uint32_t kMaxProgramUnit = 64;
constexpr int kMaxSteps = 16;

uint32_t le32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

uint32_t roundUp(uint32_t value, uint32_t unit) { return (value + unit - 1u) / unit * unit; }

class Engine {
public:
    Engine(AppFlash& app, Store& store, const EngineConfig& config, Platform& platform,
           std::span<uint8_t> scratch)
        : m_app(app), m_store(store), m_config(config), m_platform(platform), m_scratch(scratch),
          m_journal(store, config.layout.journal) {}

    BootDecision run();

private:
    // Steps. Each returns a decision when the boot ends there.
    BootDecision idle();
    void installRequested();
    void backup();
    std::optional<BootDecision> program();
    void trial();
    BootDecision rollback();

    bool commit(const BootState& next) {
        const bool ok = m_journal.append(next);
        m_state = next;
        return ok;
    }
    BootDecision launch(bool changed);
    BootDecision hold(Hold why, bool changed);
    BootDecision launchIfVector();

    bool appVectorValid();
    bool storeVectorValid(uint32_t address);
    bool appDescriptor(AppDescriptor& out);
    bool storeDescriptor(uint32_t address, uint32_t size, AppDescriptor& out);
    bool appSha(uint32_t size, Sha256Digest& out);
    bool storeSha(uint32_t address, uint32_t size, Sha256Digest& out);
    bool checkStaged();
    uint32_t sectorsFor(uint32_t size) const {
        return (size + m_app.sectorSize() - 1u) / m_app.sectorSize();
    }
    bool copyAppToStore(uint32_t sector, uint32_t image_size);
    bool copyStoreToApp(uint32_t base, uint32_t sector, uint32_t image_size);
    bool programVector(uint32_t base, uint32_t image_size);
    void makeUnbootable();
    bool imageMatches(const ImageInfo& image, uint32_t& crc);

    AppFlash& m_app;
    Store& m_store;
    const EngineConfig& m_config;
    Platform& m_platform;
    std::span<uint8_t> m_scratch;
    Journal m_journal;
    BootState m_state{};
    Phase m_resumed_phase = Phase::Idle;
    uint8_t m_resumed_sector = 0;
};

BootDecision Engine::launch(bool changed) {
    BootDecision d;
    d.launch = true;
    d.image_changed = changed;
    d.state = m_state;
    d.resumed_phase = m_resumed_phase;
    d.resumed_sector = m_resumed_sector;
    return d;
}

BootDecision Engine::hold(Hold why, bool changed) {
    BootDecision d;
    d.hold = why;
    d.image_changed = changed;
    d.state = m_state;
    d.resumed_phase = m_resumed_phase;
    d.resumed_sector = m_resumed_sector;
    return d;
}

BootDecision Engine::launchIfVector() {
    return appVectorValid() ? launch(false) : hold(Hold::NoApp, false);
}

bool Engine::appVectorValid() {
    std::array<uint8_t, 8> vec{};
    return m_app.read(0, vec) && m_platform.vectorValid(le32(vec.data()), le32(vec.data() + 4));
}

bool Engine::storeVectorValid(uint32_t address) {
    std::array<uint8_t, 8> vec{};
    return m_store.read(address, vec) && m_platform.vectorValid(le32(vec.data()), le32(vec.data() + 4));
}

bool Engine::appDescriptor(AppDescriptor& out) {
    AppDescriptorScanner scanner;
    scanner.reset();
    const uint32_t limit = std::min<uint32_t>(kAppDescriptorScanBytes, m_app.capacity());
    for (uint32_t offset = 0; offset < limit;) {
        const uint32_t n = std::min<uint32_t>(static_cast<uint32_t>(m_scratch.size()), limit - offset);
        if (!m_app.read(offset, m_scratch.first(n))) {
            return false;
        }
        scanner.update(m_scratch.first(n));
        offset += n;
    }
    return scanner.finish(out);
}

bool Engine::storeDescriptor(uint32_t address, uint32_t size, AppDescriptor& out) {
    AppDescriptorScanner scanner;
    scanner.reset();
    const uint32_t limit = std::min<uint32_t>(kAppDescriptorScanBytes, size);
    for (uint32_t offset = 0; offset < limit;) {
        const uint32_t n = std::min<uint32_t>(static_cast<uint32_t>(m_scratch.size()), limit - offset);
        if (!m_store.read(address + offset, m_scratch.first(n))) {
            return false;
        }
        scanner.update(m_scratch.first(n));
        offset += n;
    }
    return scanner.finish(out);
}

bool Engine::appSha(uint32_t size, Sha256Digest& out) {
    if (size > m_app.capacity()) {
        return false;
    }
    Sha256 sha;
    for (uint32_t offset = 0; offset < size;) {
        m_platform.kick();
        const uint32_t n = std::min<uint32_t>(static_cast<uint32_t>(m_scratch.size()), size - offset);
        if (!m_app.read(offset, m_scratch.first(n))) {
            return false;
        }
        sha.update(m_scratch.first(n));
        offset += n;
    }
    out = sha.final();
    return true;
}

bool Engine::storeSha(uint32_t address, uint32_t size, Sha256Digest& out) {
    Sha256 sha;
    for (uint32_t offset = 0; offset < size;) {
        m_platform.kick();
        const uint32_t n = std::min<uint32_t>(static_cast<uint32_t>(m_scratch.size()), size - offset);
        if (!m_store.read(address + offset, m_scratch.first(n))) {
            return false;
        }
        sha.update(m_scratch.first(n));
        offset += n;
    }
    out = sha.final();
    return true;
}

bool Engine::checkStaged() {
    const ImageInfo& staged = m_state.staged;
    const uint32_t base = m_config.layout.staging;
    if (!staged.valid || staged.size < 8u || staged.size > m_app.capacity() ||
        staged.size > m_config.layout.slot_size || !storeVectorValid(base)) {
        return false;
    }
    AppDescriptor desc;
    Sha256Digest digest{};
    return storeDescriptor(base, staged.size, desc) && desc.mcu_kind == m_config.mcu_kind &&
           desc.board_id == m_config.board_id && desc.elf_sha256 == staged.elf_sha256 &&
           storeSha(base, staged.size, digest) && digest == staged.sha256;
}

bool Engine::copyAppToStore(uint32_t sector, uint32_t image_size) {
    const uint32_t start = sector * m_app.sectorSize();
    const uint32_t end = std::min(image_size, start + m_app.sectorSize());
    const uint32_t base = m_config.layout.previous;
    for (uint32_t offset = start; offset < roundUp(end, Store::kSectorSize); offset += Store::kSectorSize) {
        m_platform.kick();
        if (!m_store.eraseSector(base + offset)) {
            return false;
        }
    }
    std::array<uint8_t, Store::kPageSize> page{};
    for (uint32_t offset = start; offset < end; offset += Store::kPageSize) {
        m_platform.kick();
        const uint32_t n = std::min<uint32_t>(Store::kPageSize, end - offset);
        if (!m_app.read(offset, std::span(page).first(n)) ||
            !m_store.program(base + offset, std::span(page).first(n))) {
            return false;
        }
    }
    return true;
}

bool Engine::copyStoreToApp(uint32_t base, uint32_t sector, uint32_t image_size) {
    const uint32_t unit = m_app.programUnit();
    const uint32_t start = sector * m_app.sectorSize();
    const uint32_t end = std::min(image_size, start + m_app.sectorSize());
    const uint32_t chunk = static_cast<uint32_t>(m_scratch.size()) / unit * unit;
    m_platform.kick();
    if (unit == 0u || unit > kMaxProgramUnit || chunk == 0u || !m_app.eraseSector(sector)) {
        return false;
    }
    // The first program unit (the vector table's stack pointer and reset
    // vector) is left erased; programVector() writes it once every sector is
    // in place, so a part-copied image never looks bootable.
    for (uint32_t offset = start; offset < end; offset += chunk) {
        m_platform.kick();
        const uint32_t n = std::min(chunk, end - offset);
        const uint32_t padded = roundUp(n, unit);
        auto buffer = m_scratch.first(padded);
        std::fill(buffer.begin() + n, buffer.end(), 0xFFu);
        if (!m_store.read(base + offset, buffer.first(n))) {
            return false;
        }
        const uint32_t skip = offset == 0u ? unit : 0u;
        if (padded > skip && !m_app.program(offset + skip, buffer.subspan(skip))) {
            return false;
        }
    }
    return true;
}

bool Engine::programVector(uint32_t base, uint32_t image_size) {
    // A resumed copy may find the unit already written (a cut after this
    // step but before the next journal record), or torn by a cut during it.
    // A flash word is written once, so a torn one costs a fresh copy of the
    // first sector.
    const uint32_t unit = m_app.programUnit();
    if (unit == 0u || unit > kMaxProgramUnit) {
        return false;
    }
    std::array<uint8_t, kMaxProgramUnit> want{};
    std::array<uint8_t, kMaxProgramUnit> have{};
    if (!m_store.read(base, std::span(want).first(unit))) {
        return false;
    }
    const bool readable = m_app.read(0, std::span(have).first(unit));
    if (readable && std::equal(want.begin(), want.begin() + unit, have.begin())) {
        return true;
    }
    if (!readable || !std::all_of(have.begin(), have.begin() + unit, [](uint8_t b) { return b == 0xFFu; })) {
        if (!copyStoreToApp(base, 0, image_size)) {
            return false;
        }
    }
    return m_app.program(0, std::span<const uint8_t>(want).first(unit));
}

void Engine::makeUnbootable() {
    // A failed program or rollback leaves a mix of two images. Erasing the
    // first sector removes its vector table, so neither the next boot's
    // adoption nor a loader without the NOR can launch it; ROM DFU recovers.
    m_platform.kick();
    (void)m_app.eraseSector(0);
}

bool Engine::imageMatches(const ImageInfo& image, uint32_t& crc) {
    Sha256Digest digest{};
    return appSha(image.size, digest) && digest == image.sha256 && m_app.crc32(image.size, crc);
}

BootDecision Engine::idle() {
    if (!appVectorValid()) {
        return hold(Hold::NoApp, false);
    }
    AppDescriptor desc;
    const bool has_desc = appDescriptor(desc);
    if (m_state.installed.valid && !has_desc) {
        // The recorded image lost its descriptor (a flipped bit or an ECC
        // error): it can no longer be identified or checked (D-143).
        return hold(Hold::CorruptImage, false);
    }
    if (m_state.installed.valid && desc.elf_sha256 == m_state.installed.elf_sha256) {
        uint32_t crc = 0;
        if (!m_app.crc32(m_state.installed.size, crc) || crc != m_state.installed.crc32) {
            return hold(Hold::CorruptImage, false);
        }
        return launch(false);
    }
    if (has_desc) {
        // Flashed outside the loader (DFU) or never recorded: adopt it.
        uint32_t size = 0;
        uint32_t crc = 0;
        if (!usedAppSize(m_app, size) || size == 0u || !m_app.crc32(size, crc)) {
            return hold(Hold::CorruptImage, false);
        }
        BootState next = m_state;
        next.installed = ImageInfo{.valid = true, .size = size, .crc32 = crc, .sha256 = {},
                                   .elf_sha256 = desc.elf_sha256};
        next.trial_boots = 0;
        next.progress = 0;
        next.result = Result::Adopted;
        commit(next);
    }
    // A valid vector table without a descriptor and with nothing recorded is
    // an image from before the descriptor existed: launch it as before M9a.
    return launch(false);
}

void Engine::installRequested() {
    BootState next = m_state;
    next.progress = 0;
    if (!checkStaged()) {
        next.phase = Phase::Idle;
        next.staged.valid = false;
        next.result = Result::Rejected;
        commit(next);
        return;
    }
    // Describe the running image, which Backup copies to `previous`.
    ImageInfo prev{};
    bool can_backup = false;
    if (appVectorValid()) {
        AppDescriptor desc;
        const bool has_desc = appDescriptor(desc);
        uint32_t size = 0;
        if (has_desc && m_state.installed.valid && desc.elf_sha256 == m_state.installed.elf_sha256) {
            size = m_state.installed.size;
        } else if (!usedAppSize(m_app, size)) {
            size = 0;
        }
        prev.size = size;
        prev.elf_sha256 = has_desc ? desc.elf_sha256 : Sha256Digest{};
        can_backup = size > 0u && size <= m_config.layout.slot_size && appSha(size, prev.sha256) &&
                     m_app.crc32(size, prev.crc32);
    }
    next.previous = prev;
    next.previous.valid = false;
    next.phase = can_backup ? Phase::Backup : Phase::Program;
    if (!m_journal.append(next)) {
        // Without a durable record nothing may change: run the current image.
        m_state.phase = Phase::Idle;
        return;
    }
    m_state = next;
}

void Engine::backup() {
    const uint32_t size = m_state.previous.size;
    const uint32_t sectors = sectorsFor(size);
    bool ok = size > 0u && size <= m_config.layout.slot_size;
    for (uint32_t s = m_state.progress; ok && s < sectors; ++s) {
        m_platform.progress(Phase::Backup, static_cast<uint8_t>(s));
        ok = copyAppToStore(s, size);
        if (ok) {
            BootState next = m_state;
            next.progress = static_cast<uint8_t>(s + 1u);
            commit(next);
        }
    }
    Sha256Digest digest{};
    ok = ok && storeSha(m_config.layout.previous, size, digest) && digest == m_state.previous.sha256;
    BootState next = m_state;
    next.progress = 0;
    if (!ok) {
        next.phase = Phase::Idle;
        next.previous.valid = false;
        next.result = Result::BackupFailed;
        commit(next);
        return;
    }
    next.previous.valid = true;
    next.phase = Phase::Program;
    if (!m_journal.append(next)) {
        m_state.phase = Phase::Idle;  // Never program without the record.
        return;
    }
    m_state = next;
}

std::optional<BootDecision> Engine::program() {
    const ImageInfo& staged = m_state.staged;
    const uint32_t sectors = sectorsFor(staged.size);
    bool ok = staged.valid && staged.size <= m_app.capacity() && staged.size <= m_config.layout.slot_size;
    for (uint32_t s = m_state.progress; ok && s < sectors; ++s) {
        m_platform.progress(Phase::Program, static_cast<uint8_t>(s));
        ok = copyStoreToApp(m_config.layout.staging, s, staged.size);
        if (ok) {
            BootState next = m_state;
            next.progress = static_cast<uint8_t>(s + 1u);
            commit(next);
        }
    }
    uint32_t crc = 0;
    ok = ok && programVector(m_config.layout.staging, staged.size) && imageMatches(staged, crc);
    BootState next = m_state;
    next.progress = 0;
    if (ok) {
        next.installed = staged;
        next.installed.crc32 = crc;
        next.staged.valid = false;
        next.generation ^= 1u;
        next.phase = Phase::Trial;
        next.trial_boots = 1;
        next.result = Result::Installed;
        // Try twice: without this record the app would not know it runs a
        // trial. If both fail the journal still says Program with every
        // sector done; the app reports that as unconfirmed and the next
        // boot writes Trial again without copying anything.
        if (!commit(next)) {
            commit(next);
        }
        return launch(true);
    }
    next.result = Result::ProgramFailed;
    if (next.previous.valid) {
        next.phase = Phase::Rollback;
        commit(next);
        return std::nullopt;
    }
    next.phase = Phase::Idle;
    next.installed.valid = false;
    makeUnbootable();
    commit(next);
    return hold(Hold::CorruptImage, true);
}

void Engine::trial() {
    BootState next = m_state;
    next.progress = 0;
    next.trial_boots = 0;
    AppDescriptor desc;
    if (appVectorValid() && appDescriptor(desc) && desc.elf_sha256 != m_state.installed.elf_sha256) {
        // Reflashed by DFU during the trial: Idle adopts the new image.
        next.phase = Phase::Idle;
        commit(next);
        return;
    }
    if (!m_state.previous.valid) {
        next.phase = Phase::Idle;
        next.result = Result::RollbackUnavailable;
        commit(next);
        return;
    }
    next.phase = Phase::Rollback;
    next.result = Result::Installed;
    if (!m_journal.append(next)) {
        m_state.phase = Phase::Idle;  // Run the trial image again rather than restore blind.
        return;
    }
    m_state = next;
}

BootDecision Engine::rollback() {
    const ImageInfo& prev = m_state.previous;
    const uint32_t sectors = sectorsFor(prev.size);
    bool ok = prev.valid && prev.size <= m_app.capacity() && prev.size <= m_config.layout.slot_size;
    for (uint32_t s = m_state.progress; ok && s < sectors; ++s) {
        m_platform.progress(Phase::Rollback, static_cast<uint8_t>(s));
        ok = copyStoreToApp(m_config.layout.previous, s, prev.size);
        if (ok) {
            BootState next = m_state;
            next.progress = static_cast<uint8_t>(s + 1u);
            commit(next);
        }
    }
    uint32_t crc = 0;
    ok = ok && programVector(m_config.layout.previous, prev.size) && imageMatches(prev, crc);
    BootState next = m_state;
    next.progress = 0;
    next.trial_boots = 0;
    next.phase = Phase::Idle;
    if (!ok) {
        next.installed.valid = false;
        next.result = Result::RollbackFailed;
        makeUnbootable();
        commit(next);
        return hold(Hold::CorruptImage, true);
    }
    // A rollback after a finished install undoes its slot flip; one after a
    // failed install restores the slot that never changed.
    if (m_state.result != Result::ProgramFailed) {
        next.generation ^= 1u;
        next.result = Result::RolledBack;
    }
    next.installed = prev;
    next.installed.crc32 = crc;
    if (!commit(next)) {
        commit(next);  // Without it the next boot redoes the last checks and writes it then.
    }
    return launch(true);
}

BootDecision Engine::run() {
    if (m_scratch.size() < Store::kPageSize || m_scratch.size() % Store::kPageSize != 0u) {
        return launchIfVector();
    }
    if (m_journal.load() == Journal::Load::IoError) {
        BootDecision d = launchIfVector();
        d.journal_unavailable = true;
        return d;
    }
    m_state = m_journal.state();
    if (m_state.phase == Phase::Backup || m_state.phase == Phase::Program || m_state.phase == Phase::Rollback) {
        // A previous boot stopped inside a copy (a reset, a power cut): this boot resumes it.
        m_resumed_phase = m_state.phase;
        m_resumed_sector = m_state.progress;
    }
    bool changed = false;
    for (int step = 0; step < kMaxSteps; ++step) {
        switch (m_state.phase) {
        case Phase::Idle: {
            BootDecision d = idle();
            d.image_changed = d.image_changed || changed;
            return d;
        }
        case Phase::InstallRequested:
            installRequested();
            break;
        case Phase::Backup:
            backup();
            break;
        case Phase::Program:
            if (auto d = program()) {
                return *d;
            }
            changed = true;
            break;
        case Phase::Trial:
            trial();
            break;
        case Phase::Rollback:
            return rollback();
        }
    }
    return launchIfVector();
}

}  // namespace

bool usedAppSize(AppFlash& app, uint32_t& size) {
    const uint32_t unit = app.programUnit();
    if (unit == 0u || unit > kMaxProgramUnit) {
        return false;
    }
    std::array<uint8_t, kMaxProgramUnit> word{};
    for (uint32_t end = app.capacity(); end >= unit; end -= unit) {
        if (!app.read(end - unit, std::span(word).first(unit))) {
            return false;
        }
        if (!std::all_of(word.begin(), word.begin() + unit, [](uint8_t b) { return b == 0xFFu; })) {
            size = end;
            return true;
        }
    }
    size = 0;
    return true;
}

BootDecision runBoot(AppFlash& app, Store& store, const EngineConfig& config, Platform& platform,
                     std::span<uint8_t> scratch) {
    Engine engine(app, store, config, platform, scratch);
    return engine.run();
}

}  // namespace fw_update
