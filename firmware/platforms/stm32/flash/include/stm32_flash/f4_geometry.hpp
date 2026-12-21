#pragma once

#include <array>
#include <cstdint>

namespace stm32_flash::f4 {

/// One bank of STM32F4 internal flash, whose sectors differ in size.
struct SectorMap {
    uint32_t base;          ///< Address of sector 0.
    std::array<uint32_t, 8> sizes;
    uint32_t count;         ///< Sectors used in `sizes`.
    uint32_t program_unit;  ///< Bytes per program operation (x32: a word).
};

/// STM32F411xC/E: 4 x 16 KB, 64 KB, 3 x 128 KB (RM0383 Table 4), programmed
/// a word at a time (x32 at 2.7-3.6 V, RM0383 Table 6).
inline constexpr SectorMap kF411 = {0x08000000u,
                                    {16384u, 16384u, 16384u, 16384u, 65536u, 131072u, 131072u, 131072u},
                                    8u,
                                    4u};

/// A run of whole sectors. Offsets in the range start at 0.
struct Range {
    uint32_t first;
    uint32_t count;
};

constexpr bool validRange(const SectorMap& m, const Range& r) {
    return m.count <= m.sizes.size() && r.count != 0u && r.first < m.count && r.count <= m.count - r.first;
}

/// Bytes before sector `index` of the bank.
constexpr uint32_t bankOffset(const SectorMap& m, uint32_t index) {
    uint32_t offset = 0u;
    for (uint32_t i = 0u; i < index && i < m.count; ++i) {
        offset += m.sizes[i];
    }
    return offset;
}

constexpr uint32_t rangeBytes(const SectorMap& m, const Range& r) {
    return bankOffset(m, r.first + r.count) - bankOffset(m, r.first);
}

/// The offset in the range where its sector `index` starts, and its size.
constexpr uint32_t sectorStart(const SectorMap& m, const Range& r, uint32_t index) {
    return bankOffset(m, r.first + index) - bankOffset(m, r.first);
}
constexpr uint32_t sectorBytes(const SectorMap& m, const Range& r, uint32_t index) {
    return index < r.count && r.first + index < m.count ? m.sizes[r.first + index] : 0u;
}

constexpr uint32_t rangeAddress(const SectorMap& m, const Range& r, uint32_t offset) {
    return m.base + bankOffset(m, r.first) + offset;
}

/// The bank's sector number (the SNB field) for a sector of the range.
constexpr uint32_t bankSector(const Range& r, uint32_t index) { return r.first + index; }

/// [offset, offset + size) lies inside the range.
constexpr bool inRange(const SectorMap& m, const Range& r, uint32_t offset, uint32_t size) {
    const uint32_t bytes = rangeBytes(m, r);
    return offset <= bytes && size <= bytes - offset;
}

/// The range holds it and it covers whole program units.
constexpr bool programmable(const SectorMap& m, const Range& r, uint32_t offset, uint32_t size) {
    return m.program_unit != 0u && inRange(m, r, offset, size) && offset % m.program_unit == 0u &&
           size % m.program_unit == 0u;
}

/// The range's sector that holds `offset`, or r.count when none does.
constexpr uint32_t sectorAt(const SectorMap& m, const Range& r, uint32_t offset) {
    for (uint32_t i = 0u; i < r.count; ++i) {
        if (offset < sectorStart(m, r, i) + sectorBytes(m, r, i)) {
            return i;
        }
    }
    return r.count;
}

/// How many of the range's sectors, from its first, the first `size` bytes
/// need (0 for none, r.count + 1 when they don't fit).
constexpr uint32_t sectorsFor(const SectorMap& m, const Range& r, uint32_t size) {
    if (size == 0u) {
        return 0u;
    }
    return size > rangeBytes(m, r) ? r.count + 1u : sectorAt(m, r, size - 1u) + 1u;
}

/// The range that starts at `origin` and spans `size` bytes, if both fall
/// on sector boundaries inside the bank.
constexpr bool rangeFor(const SectorMap& m, uint32_t origin, uint32_t size, Range& out) {
    if (origin < m.base || size == 0u) {
        return false;
    }
    uint32_t first = 0u;
    while (first < m.count && bankOffset(m, first) < origin - m.base) {
        ++first;
    }
    uint32_t last = first;
    while (last < m.count && bankOffset(m, last) - bankOffset(m, first) < size) {
        ++last;
    }
    const Range r{first, last - first};
    if (first == m.count || bankOffset(m, first) != origin - m.base || !validRange(m, r) ||
        rangeBytes(m, r) != size) {
        return false;
    }
    out = r;
    return true;
}

}  // namespace stm32_flash::f4
