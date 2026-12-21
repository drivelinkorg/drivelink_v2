#pragma once

#include <cstdint>
#include <span>

namespace fw_update {

/// The internal flash region that holds the running app. Offsets are relative
/// to the region's start. The engine erases whole sectors and programs whole
/// program units.
class AppFlash {
public:
    virtual ~AppFlash() = default;
    /// Bytes in the region (a whole number of sectors).
    virtual uint32_t capacity() const = 0;
    virtual uint32_t sectorSize() const = 0;
    /// The flash word: program offsets and lengths are multiples of it.
    virtual uint32_t programUnit() const = 0;
    /// False on a range error or an uncorrectable read error (ECC), which
    /// the engine treats as an invalid image.
    virtual bool read(uint32_t offset, std::span<uint8_t> out) = 0;
    virtual bool eraseSector(uint32_t index) = 0;
    virtual bool program(uint32_t offset, std::span<const uint8_t> data) = 0;
    /// CRC-32 (zlib) of [0, size). The default reads in chunks; a target
    /// may use its CRC unit, which must give the same value.
    virtual bool crc32(uint32_t size, uint32_t& out);
};

/// External NOR flash: 256-byte pages, 4 KiB erase sectors. Absolute
/// addresses; the engine uses the regions in StoreLayout.
class Store {
public:
    static constexpr uint32_t kPageSize = 256u;
    static constexpr uint32_t kSectorSize = 4096u;

    virtual ~Store() = default;
    virtual bool read(uint32_t address, std::span<uint8_t> out) = 0;
    /// Programs within one page.
    virtual bool program(uint32_t address, std::span<const uint8_t> data) = 0;
    virtual bool eraseSector(uint32_t address) = 0;
};

/// Where the update regions sit in the Store (the H723 values are in
/// `memory_map.json`, multi_controller/D-108). All three are sector-aligned.
struct StoreLayout {
    uint32_t staging = 0;     ///< The uploaded image.
    uint32_t previous = 0;    ///< The image that ran before the last install.
    uint32_t slot_size = 0;   ///< Size of each of the two image slots.
    uint32_t journal = 0;     ///< Two sectors of boot-state records.
};

}  // namespace fw_update
