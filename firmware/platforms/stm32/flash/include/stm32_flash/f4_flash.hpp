#pragma once

#include "fw_update/flash.hpp"
#include "stm32_flash/f4_geometry.hpp"

namespace stm32_flash::f4 {

/// True when the option bytes start the IWDG in hardware at reset (WDG_SW
/// clear, RM0383 FLASH_OPTCR), so long flash work must reload it.
bool hardwareIwdg();

/// STM32F411 internal flash as a fw_update::SectoredFlash: one range of
/// sectors (the aux bootloader's app region, or its record sector). Not
/// thread-safe.
///
/// - Erase starts without waiting (startErase) and the caller polls it
///   (pollErase), so code running from SRAM keeps working through the 0.25
///   to 2 s a sector takes. A flash read or fetch while it runs stalls the
///   bus (RM0383 §3.5): only SRAM code, with its vector table in SRAM, keeps
///   running. Once an erase ends the ART caches are flushed, so the erased
///   bytes read back as 0xFF.
/// - program() writes whole words with x32 parallelism, each one first read
///   back as erased, then checked; the wait and program loops are `.ramfunc`.
/// - With `kick_iwdg` the waits reload the IWDG.
class F4Flash final : public fw_update::SectoredFlash {
public:
    F4Flash(Range range, bool kick_iwdg) : m_range(range), m_kick(kick_iwdg) {}

    uint32_t capacity() const override;
    uint32_t programUnit() const override { return kF411.program_unit; }
    bool read(uint32_t offset, std::span<uint8_t> out) override;
    bool program(uint32_t offset, std::span<const uint8_t> data) override;

    uint32_t sectorCount() const override { return validRange(kF411, m_range) ? m_range.count : 0u; }
    uint32_t sectorStart(uint32_t index) const override { return f4::sectorStart(kF411, m_range, index); }
    uint32_t sectorBytes(uint32_t index) const override { return f4::sectorBytes(kF411, m_range, index); }
    bool startErase(uint32_t index) override;
    EraseState pollErase() override;
    uint32_t errorFlags() const override { return m_errors; }

private:
    Range m_range;
    bool m_kick;
    bool m_erasing = false;
    uint32_t m_errors = 0u;
};

}  // namespace stm32_flash::f4
