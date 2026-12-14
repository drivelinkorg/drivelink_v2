#include "fw_update/app_update.hpp"

#include "drivelink/protocol/app_descriptor.hpp"
#include "fw_update/crc32.hpp"

#include <algorithm>

namespace fw_update {

using drivelink::protocol::AppDescriptor;
using drivelink::protocol::AppDescriptorScanner;
using drivelink::protocol::Sha256;

namespace {
// The app only runs with the journal at Program when the loader installed
// the staged image and then failed to append its Trial record twice.
bool installedUnrecorded(const BootState& s) { return s.phase == Phase::Program; }
}  // namespace

uint32_t AppUpdate::capacity() const { return std::min(m_app_capacity, m_layout.slot_size); }

UpdateStatus AppUpdate::load(Journal& journal) {
    return journal.load() == Journal::Load::IoError ? UpdateStatus::Io : UpdateStatus::Ok;
}

UpdateStatus AppUpdate::info(SlotInfo& out) {
    Journal journal(m_store, m_layout.journal);
    if (const auto st = load(journal); st != UpdateStatus::Ok) {
        return st;
    }
    const BootState& s = journal.state();
    out.running = s.generation & 1u;
    out.selected = s.phase == Phase::InstallRequested ? out.running ^ 1u : out.running;
    out.pending = s.phase == Phase::Trial;
    if (installedUnrecorded(s)) {
        // The loader installed this image but could not journal the trial:
        // it runs on the other slot, unconfirmed, until the next boot
        // records it (see Engine::program()).
        out.running ^= 1u;
        out.selected = out.running;
        out.pending = true;
    }
    out.capacity = capacity();
    return UpdateStatus::Ok;
}

UpdateStatus AppUpdate::begin(uint32_t size) {
    if (m_open) {
        return UpdateStatus::InvalidState;
    }
    if (size == 0u || size > capacity()) {
        return UpdateStatus::InvalidSize;
    }
    Journal journal(m_store, m_layout.journal);
    if (const auto st = load(journal); st != UpdateStatus::Ok) {
        return st;
    }
    // Staging belongs to the loader from InstallRequested until the trial ends.
    if (journal.state().phase != Phase::Idle) {
        return UpdateStatus::InvalidState;
    }
    m_open = true;
    m_finished = false;
    m_size = size;
    m_written = 0;
    m_erased = 0;
    m_sha = Sha256{};
    m_staged = {};
    return UpdateStatus::Ok;
}

UpdateStatus AppUpdate::write(std::span<const uint8_t> bytes) {
    if (!m_open) {
        return UpdateStatus::InvalidState;
    }
    if (bytes.size() > m_size - m_written) {
        return UpdateStatus::InvalidSize;
    }
    while (!bytes.empty()) {
        const uint32_t address = m_layout.staging + m_written;
        const uint32_t room = Store::kPageSize - address % Store::kPageSize;
        const auto n = static_cast<uint32_t>(std::min<size_t>(room, bytes.size()));
        while (m_erased < m_written + n) {
            if (!m_store.eraseSector(m_layout.staging + m_erased)) {
                return UpdateStatus::Io;
            }
            m_erased += Store::kSectorSize;
        }
        if (!m_store.program(address, bytes.first(n))) {
            return UpdateStatus::Io;
        }
        m_sha.update(bytes.first(n));
        m_written += n;
        bytes = bytes.subspan(n);
    }
    return UpdateStatus::Ok;
}

UpdateStatus AppUpdate::read(uint32_t offset, std::span<uint8_t> out) {
    if ((!m_open && !m_finished) || offset > m_written || out.size() > m_written - offset) {
        return UpdateStatus::InvalidSize;
    }
    return m_store.read(m_layout.staging + offset, out) ? UpdateStatus::Ok : UpdateStatus::Io;
}

UpdateStatus AppUpdate::finish() {
    if (!m_open || m_written != m_size) {
        return UpdateStatus::InvalidState;
    }
    m_open = false;
    const Sha256Digest written = m_sha.final();
    Sha256 sha;
    AppDescriptorScanner scanner;
    scanner.reset();
    uint32_t crc = kCrc32Init;
    for (uint32_t offset = 0; offset < m_size;) {
        const uint32_t n = std::min<uint32_t>(static_cast<uint32_t>(m_page.size()), m_size - offset);
        const auto chunk = std::span(m_page).first(n);
        if (!m_store.read(m_layout.staging + offset, chunk)) {
            return UpdateStatus::Io;
        }
        sha.update(chunk);
        crc = crc32Update(crc, chunk);
        scanner.update(chunk);  // Looks at the first kAppDescriptorScanBytes only.
        offset += n;
    }
    AppDescriptor desc;
    const Sha256Digest digest = sha.final();
    if (digest != written || !scanner.finish(desc)) {
        return UpdateStatus::BadImage;
    }
    m_staged = ImageInfo{.valid = true, .size = m_size, .crc32 = crc32Final(crc), .sha256 = digest,
                         .elf_sha256 = desc.elf_sha256};
    m_finished = true;
    return UpdateStatus::Ok;
}

UpdateStatus AppUpdate::select() {
    if (!m_finished) {
        return UpdateStatus::InvalidState;
    }
    Journal journal(m_store, m_layout.journal);
    if (const auto st = load(journal); st != UpdateStatus::Ok) {
        return st;
    }
    BootState next = journal.state();
    if (next.phase == Phase::InstallRequested && next.staged == m_staged) {
        return UpdateStatus::Ok;  // A retried select after an uncertain one.
    }
    if (next.phase != Phase::Idle) {
        return UpdateStatus::InvalidState;
    }
    next.phase = Phase::InstallRequested;
    next.progress = 0;
    next.trial_boots = 0;
    next.result = Result::None;
    next.staged = m_staged;
    return journal.append(next) ? UpdateStatus::Ok : UpdateStatus::Io;
}

UpdateStatus AppUpdate::abort() {
    Journal journal(m_store, m_layout.journal);
    if (const auto st = load(journal); st != UpdateStatus::Ok) {
        return st;
    }
    // A requested install is the loader's now; it either runs or is rejected.
    if (journal.state().phase == Phase::InstallRequested) {
        return UpdateStatus::InvalidState;
    }
    m_open = false;
    m_finished = false;
    m_written = 0;
    m_size = 0;
    return UpdateStatus::Ok;
}

UpdateStatus AppUpdate::confirm() {
    Journal journal(m_store, m_layout.journal);
    if (const auto st = load(journal); st != UpdateStatus::Ok) {
        return st;
    }
    if (installedUnrecorded(journal.state())) {
        return UpdateStatus::InvalidState;  // Reset first: the loader records the trial.
    }
    if (journal.state().phase != Phase::Trial) {
        return UpdateStatus::Ok;
    }
    BootState next = journal.state();
    next.phase = Phase::Idle;
    next.trial_boots = 0;
    next.result = Result::Confirmed;
    return journal.append(next) ? UpdateStatus::Ok : UpdateStatus::Io;
}

UpdateStatus AppUpdate::unconfirmed(Store& store, const StoreLayout& layout, bool& out) {
    Journal journal(store, layout.journal);
    if (journal.load() == Journal::Load::IoError) {
        return UpdateStatus::Io;
    }
    out = journal.state().phase == Phase::Trial || installedUnrecorded(journal.state());
    return UpdateStatus::Ok;
}

}  // namespace fw_update
