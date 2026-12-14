#include "fw_update/journal.hpp"

#include "fw_update/crc32.hpp"

#include <algorithm>
#include <array>

namespace fw_update {
namespace {

constexpr size_t kCrcOffset = kRecordBytes - 4;
constexpr uint8_t kInstalledValid = 1u << 0;
constexpr uint8_t kStagedValid = 1u << 1;
constexpr uint8_t kPreviousValid = 1u << 2;
constexpr size_t kImageBytes = 4 + 4 + 32 + 32;

void putU32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v);
    p[1] = static_cast<uint8_t>(v >> 8);
    p[2] = static_cast<uint8_t>(v >> 16);
    p[3] = static_cast<uint8_t>(v >> 24);
}

uint32_t getU32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

void putImage(uint8_t* p, const ImageInfo& image) {
    putU32(p, image.size);
    putU32(p + 4, image.crc32);
    std::copy(image.sha256.begin(), image.sha256.end(), p + 8);
    std::copy(image.elf_sha256.begin(), image.elf_sha256.end(), p + 40);
}

ImageInfo getImage(const uint8_t* p, bool valid) {
    ImageInfo image;
    image.valid = valid;
    image.size = getU32(p);
    image.crc32 = getU32(p + 4);
    std::copy_n(p + 8, 32, image.sha256.begin());
    std::copy_n(p + 40, 32, image.elf_sha256.begin());
    return image;
}

bool isErased(std::span<const uint8_t> bytes) {
    return std::ranges::all_of(bytes, [](uint8_t b) { return b == 0xFFu; });
}

// True when sequence a is newer than b (wrap-safe).
bool newer(uint32_t a, uint32_t b) { return static_cast<int32_t>(a - b) > 0; }

}  // namespace

void encodeRecord(const BootState& state, uint32_t sequence, std::span<uint8_t, kRecordBytes> out) {
    std::ranges::fill(out, 0u);
    uint8_t* p = out.data();
    putU32(p, kRecordMagic);
    p[4] = kRecordVersion;
    p[5] = static_cast<uint8_t>(state.phase);
    p[6] = state.progress;
    p[7] = state.generation;
    p[8] = state.trial_boots;
    p[9] = static_cast<uint8_t>(state.result);
    p[10] = static_cast<uint8_t>((state.installed.valid ? kInstalledValid : 0u) |
                                 (state.staged.valid ? kStagedValid : 0u) |
                                 (state.previous.valid ? kPreviousValid : 0u));
    putU32(p + 12, sequence);
    putImage(p + 16, state.installed);
    putImage(p + 16 + kImageBytes, state.staged);
    putImage(p + 16 + 2 * kImageBytes, state.previous);
    putU32(p + kCrcOffset, crc32(out.first(kCrcOffset)));
}

bool decodeRecord(std::span<const uint8_t, kRecordBytes> in, BootState& state, uint32_t& sequence) {
    const uint8_t* p = in.data();
    if (getU32(p) != kRecordMagic || p[4] != kRecordVersion ||
        getU32(p + kCrcOffset) != crc32(in.first(kCrcOffset))) {
        return false;
    }
    if (p[5] > static_cast<uint8_t>(Phase::Rollback) || p[7] > 1u ||
        p[9] > static_cast<uint8_t>(Result::Adopted) || (p[10] & ~0x07u) != 0u) {
        return false;
    }
    BootState s;
    s.phase = static_cast<Phase>(p[5]);
    s.progress = p[6];
    s.generation = p[7];
    s.trial_boots = p[8];
    s.result = static_cast<Result>(p[9]);
    s.installed = getImage(p + 16, (p[10] & kInstalledValid) != 0u);
    s.staged = getImage(p + 16 + kImageBytes, (p[10] & kStagedValid) != 0u);
    s.previous = getImage(p + 16 + 2 * kImageBytes, (p[10] & kPreviousValid) != 0u);
    state = s;
    sequence = getU32(p + 12);
    return true;
}

Journal::Load Journal::load() {
    m_found = false;
    m_state = BootState{};
    m_sequence = 0;
    m_last_written = 0;
    std::array<uint8_t, kRecordBytes> record{};
    for (uint32_t sector = 0; sector < 2u; ++sector) {
        m_erased[sector] = 0;
        for (uint32_t slot = 0; slot < kRecordsPerSector; ++slot) {
            if (!m_store.read(slotAddress(sector, slot), record)) {
                m_found = false;
                m_state = BootState{};
                return Load::IoError;
            }
            if (isErased(record)) {
                m_erased[sector] |= 1u << slot;
                continue;
            }
            BootState state;
            uint32_t sequence = 0;
            if (decodeRecord(record, state, sequence) && (!m_found || newer(sequence, m_sequence))) {
                m_found = true;
                m_state = state;
                m_sequence = sequence;
                m_sector = sector;
                m_slot = slot;
            }
        }
    }
    m_last_written = m_sequence;
    return m_found ? Load::Found : Load::Empty;
}

bool Journal::writeSlot(uint32_t sector, uint32_t slot, const BootState& next) {
    std::array<uint8_t, kRecordBytes> record{};
    uint32_t sequence = (m_found || m_last_written != 0u) ? m_last_written + 1u : 1u;
    if (sequence == 0u) {
        sequence = 1u;  // 0 means "none"; the wrap comparison still orders 1 after 0xFFFFFFFF.
    }
    m_last_written = sequence;
    encodeRecord(next, sequence, record);
    m_erased[sector] &= ~(1u << slot);
    const uint32_t address = slotAddress(sector, slot);
    if (!m_store.program(address, record)) {
        return false;
    }
    std::array<uint8_t, kRecordBytes> back{};
    if (!m_store.read(address, back) || back != record) {
        return false;
    }
    m_found = true;
    m_state = next;
    m_sequence = sequence;
    m_sector = sector;
    m_slot = slot;
    return true;
}

bool Journal::append(const BootState& next) {
    // Up to two tries in the current sector (a slot that fails is skipped),
    // then a freshly erased other sector.
    if (m_found) {
        for (int tries = 0; tries < 2; ++tries) {
            uint32_t slot = m_slot + 1u;
            while (slot < kRecordsPerSector && (m_erased[m_sector] & (1u << slot)) == 0u) {
                ++slot;
            }
            if (slot >= kRecordsPerSector) {
                break;
            }
            if (writeSlot(m_sector, slot, next)) {
                return true;
            }
        }
    }
    const uint32_t other = m_found ? 1u - m_sector : 0u;
    if (!m_store.eraseSector(m_base + other * Store::kSectorSize)) {
        return false;
    }
    m_erased[other] = (kRecordsPerSector >= 32u) ? 0xFFFFFFFFu : ((1u << kRecordsPerSector) - 1u);
    return writeSlot(other, 0u, next);
}

}  // namespace fw_update
