#pragma once

#include <cstdint>

namespace stm32_flash {

/// One bank of STM32H7 internal flash.
struct Geometry {
    uint32_t base;          ///< Address of sector 0.
    uint32_t sector_size;   ///< Erase unit in bytes.
    uint32_t sector_count;
    uint32_t flash_word;    ///< Program unit in bytes (with its ECC).
};

/// STM32H723/733: one 1 MiB bank of eight 128 KB sectors, 256-bit flash words.
inline constexpr Geometry kH723 = {0x08000000u, 128u * 1024u, 8u, 32u};

/// A run of whole sectors inside a bank. Offsets in the region start at 0.
struct Region {
    uint32_t first_sector;
    uint32_t sector_count;
};

constexpr bool validRegion(const Geometry& g, const Region& r) {
    return g.sector_size != 0u && g.flash_word != 0u && g.sector_size % g.flash_word == 0u &&
           r.sector_count != 0u && r.first_sector < g.sector_count &&
           r.sector_count <= g.sector_count - r.first_sector;
}

constexpr uint32_t regionBytes(const Geometry& g, const Region& r) {
    return r.sector_count * g.sector_size;
}

/// [offset, offset + size) lies inside the region.
constexpr bool inRegion(const Geometry& g, const Region& r, uint32_t offset, uint32_t size) {
    const uint32_t bytes = regionBytes(g, r);
    return offset <= bytes && size <= bytes - offset;
}

/// The range is inside the region and covers whole flash words.
constexpr bool programmable(const Geometry& g, const Region& r, uint32_t offset, uint32_t size) {
    return inRegion(g, r, offset, size) && offset % g.flash_word == 0u && size % g.flash_word == 0u;
}

constexpr uint32_t regionAddress(const Geometry& g, const Region& r, uint32_t offset) {
    return g.base + r.first_sector * g.sector_size + offset;
}

/// The bank's sector number (the SNB field) for a sector of the region.
constexpr uint32_t bankSector(const Region& r, uint32_t index) { return r.first_sector + index; }

/// The region that starts at `origin` and spans `size` bytes, if both are
/// sector-aligned and inside the bank.
constexpr bool regionFor(const Geometry& g, uint32_t origin, uint32_t size, Region& out) {
    if (g.sector_size == 0u || origin < g.base || (origin - g.base) % g.sector_size != 0u ||
        size == 0u || size % g.sector_size != 0u) {
        return false;
    }
    const Region r{(origin - g.base) / g.sector_size, size / g.sector_size};
    if (!validRegion(g, r)) {
        return false;
    }
    out = r;
    return true;
}

}  // namespace stm32_flash
