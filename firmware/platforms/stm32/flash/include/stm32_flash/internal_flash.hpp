#pragma once

#include "fw_update/flash.hpp"
#include "stm32_flash/geometry.hpp"

namespace stm32_flash {

/// True when the option bytes start IWDG1 in hardware at reset, so long
/// flash work must refresh it.
bool hardwareIwdg();

/// STM32H723 internal flash as the update engine's AppFlash: one region of
/// bank 1 (the app sectors). Not thread-safe; meant for the loader, which
/// runs with interrupts that never touch flash.
///
/// Erase and the status polls run from ITCM (`.ramfunc`), so the core does
/// not stall on the bank while a sector erases and can refresh IWDG1 when
/// `kick_iwdg` is set. Reads that hit a double ECC error return false
/// instead of faulting. crc32() uses the CRC unit after a self-check and
/// gives the same value as the software CRC-32.
class InternalFlash final : public fw_update::AppFlash {
public:
    InternalFlash(Region region, bool kick_iwdg) : m_region(region), m_kick(kick_iwdg) {}

    uint32_t capacity() const override;
    uint32_t sectorSize() const override { return kH723.sector_size; }
    uint32_t programUnit() const override { return kH723.flash_word; }
    bool read(uint32_t offset, std::span<uint8_t> out) override;
    bool eraseSector(uint32_t index) override;
    bool program(uint32_t offset, std::span<const uint8_t> data) override;
    bool crc32(uint32_t size, uint32_t& out) override;

private:
    bool hardwareCrcUsable();

    Region m_region;
    bool m_kick;
    int8_t m_hw_crc = -1;  // -1 unknown, 0 failed its self-check, 1 usable.
};

}  // namespace stm32_flash
