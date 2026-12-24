#pragma once

// The program side of a bus.sim aux: the app's and the bootloader's handlers
// of the real aux firmware (aux_common, aux_controller/bootloader) over a
// flash in RAM. The flash outlives the aux's resets, as on a real board. It
// starts with a small app image of this build's version, and with a
// bootloader that is only bytes: erased, the aux doesn't start until a
// recovery through the simulated ROM bootloader writes one again.

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "drivelink/aux_bootloader/updater.hpp"
#include "drivelink/aux_common/program_handler.hpp"
#include "drivelink/hwcaps/board.hpp"
#include "drivelink/protocol/app_descriptor.hpp"
#include "fw_update/flash.hpp"
#include "mod_bus/rom_access.hpp"
#include "sim_stm32_rom.hpp"

namespace mod_bus::sim {

/// NOR flash rules in RAM: an erase takes a few polls, programming clears bits.
class RamFlash final : public fw_update::SectoredFlash {
public:
    explicit RamFlash(std::vector<uint32_t> sectors);

    uint32_t capacity() const override { return static_cast<uint32_t>(m_bytes.size()); }
    uint32_t programUnit() const override { return 4; }
    uint32_t sectorCount() const override { return static_cast<uint32_t>(m_sectors.size()); }
    uint32_t sectorStart(uint32_t index) const override;
    uint32_t sectorBytes(uint32_t index) const override { return m_sectors[index]; }
    bool read(uint32_t offset, std::span<uint8_t> out) override;
    bool program(uint32_t offset, std::span<const uint8_t> data) override;
    bool startErase(uint32_t index) override;
    EraseState pollErase() override;
    uint32_t errorFlags() const override { return 0; }

    /// The aux lost power: a sector being erased stays as it was.
    void powerCut() { m_erase_polls = 0; }

private:
    std::vector<uint32_t> m_sectors;
    std::vector<uint8_t> m_bytes;
    uint32_t m_erasing = 0;
    int m_erase_polls = 0;
};

/// The chip bus.sim's auxes recover as: the F411, with a bootloader small
/// enough for vdev's slow ticks. Its images name the simulated board's MCU.
inline constexpr RomChip kSimRomChip{.mcu_kind = static_cast<uint8_t>(drivelink::hwcaps::McuKind::Esp32s3), .product_id = 0x431, .flash_base = 0x0800'0000, .sectors = 2, .bytes = 4096};

/// Which program the simulated aux runs, and when it resets into the other.
class SimAuxProgram final : public drivelink::aux_common::BootloaderEntry, public drivelink::aux_bootloader::BootActions {
public:
    using TimeUs = drivelink::aux_common::TimeUs;

    /// `mcu_kind` and `board_id` are the simulated board's; `image` the name
    /// its images carry.
    SimAuxProgram(uint8_t mcu_kind, uint16_t board_id, std::string_view image, std::string_view version);

    /// NRST was released with BOOT0 high: the ROM bootloader runs.
    void bootRom(bool spi);
    SimStm32Rom &rom() { return m_rom; }
    /// The bootloader's first words are there: the chip starts it.
    bool hasBootloader();

    /// The aux came out of a reset (`power`: its power was cut): the
    /// bootloader checks the image, then starts it or holds.
    void boot(bool power, TimeUs now);
    /// The handler of the program boot() chose, for LinkSlave.
    drivelink::aux_common::ProgramHandler &handler();
    /// The running app's version, from its image.
    const drivelink::protocol::AppDescriptor &app() const { return m_app_descriptor; }
    /// The program asked for a reset: call boot() with a new LinkSlave.
    bool resetRequested() const { return m_reset; }
    /// Flash work is under way: LinkSlave::poll() advances it a slice.
    bool busy() const { return m_updater && m_updater->busy(); }

private:
    void enterBootloader() override { m_enter = m_reset = true; }
    void restart() override { m_reset = true; }
    void launch() override { m_reset = true; }
    bool vectorValid(uint32_t, uint32_t) const override { return true; } // nothing executes it

    drivelink::aux_bootloader::UpdaterConfig m_config;
    RamFlash m_boot;
    SimStm32Rom m_rom;
    RamFlash m_app;
    RamFlash m_records;
    drivelink::aux_common::AppProgramHandler m_app_handler;
    std::optional<drivelink::aux_bootloader::Updater> m_updater; ///< empty while the app runs
    drivelink::protocol::AppDescriptor m_app_descriptor;
    bool m_enter = false;
    bool m_reset = false;
};

} // namespace mod_bus::sim
