#pragma once
#include "drivelink/hwcaps/registry.hpp"
#include "drivelink/update/dfu.hpp"
#include <functional>
#include <optional>

// Erases, writes and reads the internal flash of an STM32 through its ROM loader, and nothing else. Every request goes through
// one check, which refuses what isn't inside that flash. There is no way to the option bytes, to a mass erase or to
// "read unprotect", which erases the chip (distribution/design.md, §10).
namespace drivelink::update {
struct DfuSector
{
    uint32_t address = 0, size = 0;
    bool operator==(const DfuSector &) const = default;
};
struct DfuChip
{
    hwcaps::McuKind mcu;
    const char *name;
    std::vector<DfuSector> sectors; // all of its flash, in order
    uint32_t id_address;            // of the ROM loader's ID byte (AN2606, table 3)
    uint32_t size_address;          // of the flash size in KB, 16 bits (reference manual)
    uint32_t begin() const { return sectors.front().address; }
    uint32_t end() const { return sectors.back().address + sectors.back().size; }
};
const DfuChip &dfuChip(hwcaps::McuKind mcu); // the H723VG or the F411xE; throws std::invalid_argument
// The sectors that the loader's text names, or none for a text that isn't understood.
std::vector<DfuSector> sectorsOf(const std::string &memory);

class DfuClient
{
  public:
    // Brings the loader to its idle state, also out of an error.
    DfuClient(DfuPort &port, const DfuChip &chip, uint16_t block);
    // `address` is the start of a sector.
    void erase(uint32_t address);
    // Erased flash only. The end is filled up with 0xFF.
    void write(uint32_t address, std::span<const uint8_t> data);
    void read(uint32_t address, std::span<uint8_t> into);
    // The ROM loader's ID byte and the flash size in KB. Nothing when the loader doesn't let it be read.
    std::optional<uint8_t> romId();
    std::optional<uint16_t> flashKilobytes();
    // Leaves the loader and starts what is at the beginning of the flash.
    void start();

  private:
    enum class Command : uint8_t
    {
        SetAddress = 0x21,
        Erase = 0x41,
    };
    void idle();
    void command(Command command, uint32_t address);
    void send(uint16_t block, std::span<const uint8_t> data);
    void finish(const char *what);
    void transfer(uint32_t address, size_t size, const std::function<void(uint16_t block, size_t at, size_t size)> &each);
    std::optional<std::vector<uint8_t>> system(uint32_t address, size_t size);
    void require(bool allowed, const char *what) const;
    bool inFlash(uint64_t address, uint64_t size) const;

    DfuPort &m_port;
    const DfuChip &m_chip;
    uint16_t m_block;
    uint32_t m_pointer = 0;
};
} // namespace drivelink::update
