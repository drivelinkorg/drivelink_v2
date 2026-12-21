#pragma once

/// The installed-image record (aux_controller/D-25): which image the bootloader may start.
/// Records are appended in their own flash sector (the F411's sector 2), the
/// newest valid one wins, and a full sector is erased only when the next
/// record needs the room. An update appends an invalidating record (size 0)
/// before its first erase, so an update cut short leaves no valid record and
/// the bootloader holds (Interrupted). `bench_fw.py f411` writes the first
/// record for an app flashed over ROM DFU.
///
/// One record is 48 bytes, little-endian:
///
///     magic u32 "DLIR" | format u8 (1) | 0 u8[3] | size u32 | sha256[32] | crc32 u32
///
/// The CRC-32 (zlib) covers the first 44 bytes. A slot of all 0xFF is free; a
/// slot that is neither free nor valid is a record cut short, skipped.

#include <array>
#include <cstdint>
#include <span>

#include "drivelink/aux_bootloader/boot_decision.hpp"
#include "drivelink/protocol/sha256.hpp"
#include "fw_update/flash.hpp"

namespace drivelink::aux_bootloader {

inline constexpr uint32_t kRecordMagic = 0x52494C44U; // "DLIR"
inline constexpr uint8_t kRecordFormat = 1;
inline constexpr uint32_t kRecordBytes = 48;

struct ImageRecord {
    uint32_t size = 0; ///< 0: an update began (invalidating)
    protocol::Sha256Digest sha256{};
    bool operator==(const ImageRecord &) const = default;
};

std::array<uint8_t, kRecordBytes> encodeRecord(const ImageRecord &record);
/// False for a free, cut short or damaged slot.
bool decodeRecord(std::span<const uint8_t, kRecordBytes> bytes, ImageRecord &out);

/// The record log in its sector. Not thread-safe; bounded work per call.
class RecordLog {
public:
    explicit RecordLog(fw_update::SectoredFlash &flash) : m_flash(flash) {}

    /// Scan the sector: the newest valid record and the first free slot.
    /// RecordState::None when there is no valid record (or it can't be read).
    RecordState load(ImageRecord &newest);

    /// No free slot: erase the sector before the next append (erase sector 0
    /// of the flash, polled, then load() again).
    bool full() const { return m_next >= capacity(); }
    /// Write `record` at the first free slot (whole words, about 0.2 ms).
    /// False when full or the flash refuses; load() then tells what holds.
    bool append(const ImageRecord &record);

    uint32_t slots() const { return capacity() / kRecordBytes; }

private:
    uint32_t capacity() const { return m_flash.capacity() / kRecordBytes * kRecordBytes; }

    fw_update::SectoredFlash &m_flash;
    uint32_t m_next = 0; ///< offset of the first free slot
};

} // namespace drivelink::aux_bootloader
