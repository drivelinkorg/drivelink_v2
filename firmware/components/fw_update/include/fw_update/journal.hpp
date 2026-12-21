#pragma once

#include "drivelink/protocol/sha256.hpp"
#include "fw_update/flash.hpp"

#include <cstddef>
#include <cstdint>
#include <span>

namespace fw_update {

using drivelink::protocol::Sha256Digest;

/// Where an update stands. Every phase but Idle is resumed by the loader at
/// the next boot.
enum class Phase : uint8_t {
    Idle = 0,              ///< Nothing in progress; `installed` runs.
    InstallRequested = 1,  ///< The app staged an image and asked for it.
    Backup = 2,            ///< Copying the running image to `previous`.
    Program = 3,           ///< Writing the staged image into internal flash.
    Trial = 4,             ///< The new image booted once, unconfirmed.
    Rollback = 5,          ///< Restoring `previous` into internal flash.
};

/// The outcome of the last finished step, for the app and the bench.
/// Values are stored in the journal; never renumber.
enum class Result : uint8_t {
    None = 0,
    Installed = 1,           ///< A staged image was installed; trial boot.
    Confirmed = 2,           ///< The app confirmed the trial image.
    RolledBack = 3,          ///< An unconfirmed image was replaced by `previous`.
    Rejected = 4,            ///< The staged image failed its checks; nothing changed.
    BackupFailed = 5,        ///< `previous` could not be written; nothing changed.
    ProgramFailed = 6,       ///< Internal flash could not be written.
    RollbackUnavailable = 7, ///< No `previous` image; the new image was kept.
    RollbackFailed = 8,      ///< `previous` could not be restored.
    Adopted = 9,             ///< An image flashed by DFU was recorded.
};

struct ImageInfo {
    bool valid = false;
    uint32_t size = 0;
    uint32_t crc32 = 0;        ///< CRC-32 of the bytes in internal flash.
    Sha256Digest sha256{};     ///< SHA-256 of the image file (zero if unknown).
    Sha256Digest elf_sha256{}; ///< From the app descriptor.

    bool operator==(const ImageInfo&) const = default;
};

struct BootState {
    Phase phase = Phase::Idle;
    uint8_t progress = 0;    ///< Next 128 KB sector in Backup, Program or Rollback.
    uint8_t generation = 0;  ///< Logical slot (multi_controller/D-140): flips on install and rollback.
    uint8_t trial_boots = 0;
    Result result = Result::None;
    ImageInfo installed;     ///< The image in internal flash.
    ImageInfo staged;        ///< The image in the staging slot.
    ImageInfo previous;      ///< The image in the previous slot.

    bool operator==(const BootState&) const = default;
};

inline constexpr uint32_t kRecordMagic = 0x4A424C44u;  // "DLBJ"
inline constexpr uint8_t kRecordVersion = 1;
inline constexpr size_t kRecordBytes = 256;
inline constexpr uint32_t kRecordsPerSector = Store::kSectorSize / kRecordBytes;

/// Fixed little-endian layout with a CRC-32 over the first 252 bytes.
void encodeRecord(const BootState& state, uint32_t sequence, std::span<uint8_t, kRecordBytes> out);
bool decodeRecord(std::span<const uint8_t, kRecordBytes> in, BootState& state, uint32_t& sequence);

/// The append-only boot-state journal (multi_controller/D-145): records in two Store sectors
/// used in turn. The newest valid record wins; a torn record fails its CRC
/// and is skipped. Not thread-safe; the app serialises access with the NOR
/// lock.
class Journal {
public:
    enum class Load : uint8_t { Found, Empty, IoError };

    Journal(Store& store, uint32_t base) : m_store(store), m_base(base) {}

    Load load();
    bool found() const { return m_found; }
    const BootState& state() const { return m_state; }
    uint32_t sequence() const { return m_sequence; }
    /// Writes the next record and reads it back. On success state() is
    /// `next`. On failure state() is unchanged.
    bool append(const BootState& next);

private:
    uint32_t slotAddress(uint32_t sector, uint32_t slot) const {
        return m_base + sector * Store::kSectorSize + slot * static_cast<uint32_t>(kRecordBytes);
    }
    bool writeSlot(uint32_t sector, uint32_t slot, const BootState& next);

    Store& m_store;
    uint32_t m_base;
    BootState m_state{};
    bool m_found = false;
    uint32_t m_sequence = 0;
    /// The last sequence number programmed, even by a write that failed its
    /// read-back (it may still be on the NOR), so no number is used twice.
    uint32_t m_last_written = 0;
    uint32_t m_sector = 0;
    uint32_t m_slot = 0;
    uint32_t m_erased[2] = {0, 0};  ///< Bit per slot: reads as all 0xFF.
};

}  // namespace fw_update
