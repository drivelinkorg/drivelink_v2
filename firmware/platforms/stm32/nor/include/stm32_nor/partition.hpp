#pragma once

#include "stm32_nor/w25q64.hpp"

namespace stm32_nor {

/// All addresses are relative to this sector-aligned W25Q64 region.
class Partition final : public NorFlash {
public:
    Partition(NorFlash& flash, uint32_t base, uint32_t size)
        : m_flash(flash), m_base(base), m_size(size) {}

    Result read(uint32_t offset, std::span<uint8_t> data) override {
        return contains(offset, data.size()) ? m_flash.read(m_base + offset, data) : Result::InvalidRange;
    }
    Result readSingle(uint32_t offset, std::span<uint8_t> data) override {
        return contains(offset, data.size()) ? m_flash.readSingle(m_base + offset, data) : Result::InvalidRange;
    }
    Result program(uint32_t offset, std::span<const uint8_t> data) override {
        return contains(offset, data.size()) ? m_flash.program(m_base + offset, data) : Result::InvalidRange;
    }
    Result eraseSector(uint32_t offset) override {
        const bool valid = contains(offset, W25q64::kSectorSize) && offset % W25q64::kSectorSize == 0u;
        return valid ? m_flash.eraseSector(m_base + offset) : Result::InvalidRange;
    }

private:
    bool contains(uint32_t offset, std::size_t size) const {
        return m_base <= W25q64::kCapacity && m_size <= W25q64::kCapacity - m_base &&
               m_base % W25q64::kSectorSize == 0u && m_size % W25q64::kSectorSize == 0u &&
               offset <= m_size && size <= m_size - offset;
    }

    NorFlash& m_flash;
    uint32_t m_base;
    uint32_t m_size;
};

}  // namespace stm32_nor
