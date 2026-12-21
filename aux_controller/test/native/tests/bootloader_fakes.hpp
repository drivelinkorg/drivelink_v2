#pragma once

/// Fakes for the aux bootloader tests: a SectoredFlash in RAM (NOR rules:
/// programming only clears bits, whole words; an erase that takes a few
/// polls; injected failures; a power cut that leaves a sector being erased
/// half erased), BootActions that count, and app images with a descriptor.

#include <algorithm>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

#include "drivelink/aux_bootloader/updater.hpp"
#include "drivelink/protocol/app_descriptor.hpp"
#include "drivelink/protocol/sha256.hpp"
#include "fw_update/flash.hpp"

namespace aux_test {

class FakeSectoredFlash final : public fw_update::SectoredFlash {
public:
    /// One entry per sector: its size in bytes.
    explicit FakeSectoredFlash(std::vector<uint32_t> sector_bytes) : m_sectors(std::move(sector_bytes))
    {
        uint32_t total = 0;
        for (const uint32_t n : m_sectors) {
            m_starts.push_back(total);
            total += n;
        }
        bytes.assign(total, 0xFF);
    }

    std::vector<uint8_t> bytes;
    int erase_polls = 3;          ///< polls an erase stays Busy
    bool fail_erase = false;      ///< the next erase ends Failed
    bool fail_program = false;    ///< program() refuses
    uint32_t error_bits = 0x80;   ///< errorFlags() after an injected failure
    int programs = 0;             ///< program() calls
    int erases = 0;               ///< erases started
    int overwrites = 0;           ///< words programmed that were not erased

    uint32_t capacity() const override { return static_cast<uint32_t>(bytes.size()); }
    uint32_t programUnit() const override { return 4; }
    uint32_t sectorCount() const override { return static_cast<uint32_t>(m_sectors.size()); }
    uint32_t sectorStart(uint32_t index) const override { return m_starts.at(index); }
    uint32_t sectorBytes(uint32_t index) const override { return m_sectors.at(index); }

    bool read(uint32_t offset, std::span<uint8_t> out) override
    {
        if (uint64_t{offset} + out.size() > bytes.size()) {
            return false;
        }
        std::copy_n(bytes.begin() + offset, out.size(), out.begin());
        return true;
    }

    bool program(uint32_t offset, std::span<const uint8_t> data) override
    {
        ++programs;
        if (fail_program || m_busy || offset % 4U != 0U || data.size() % 4U != 0U ||
            uint64_t{offset} + data.size() > bytes.size()) {
            m_error = error_bits;
            return false;
        }
        for (size_t i = 0; i < data.size(); i += 4) {
            const auto word = std::span(bytes).subspan(offset + i, 4);
            if (std::any_of(word.begin(), word.end(), [](uint8_t b) { return b != 0xFFU; })) {
                ++overwrites;
            }
            for (size_t k = 0; k < 4; ++k) {
                word[k] = static_cast<uint8_t>(word[k] & data[i + k]);
            }
        }
        return true;
    }

    bool startErase(uint32_t index) override
    {
        if (m_busy || index >= m_sectors.size()) {
            return false;
        }
        ++erases;
        m_busy = true;
        m_sector = index;
        m_left = erase_polls;
        return true;
    }

    EraseState pollErase() override
    {
        if (!m_busy) {
            return EraseState::Idle;
        }
        if (--m_left > 0) {
            return EraseState::Busy;
        }
        m_busy = false;
        if (fail_erase) {
            fail_erase = false;
            m_error = error_bits;
            return EraseState::Failed;
        }
        sector(m_sector, [](uint8_t &b) { b = 0xFF; });
        return EraseState::Done;
    }

    uint32_t errorFlags() const override { return m_error; }

    /// Power lost: an erase under way leaves its sector half erased, half
    /// scrambled; nothing else in flight survives.
    void powerCut()
    {
        if (m_busy) {
            uint32_t i = 0;
            sector(m_sector, [&i](uint8_t &b) { b = (i++ % 2U == 0U) ? 0xFFU : static_cast<uint8_t>(b ^ 0x5AU); });
        }
        m_busy = false;
    }

    bool erasing() const { return m_busy; }

private:
    template <typename Fn>
    void sector(uint32_t index, Fn fn)
    {
        const auto span = std::span(bytes).subspan(m_starts[index], m_sectors[index]);
        std::for_each(span.begin(), span.end(), fn);
    }

    std::vector<uint32_t> m_sectors;
    std::vector<uint32_t> m_starts;
    bool m_busy = false;
    uint32_t m_sector = 0;
    int m_left = 0;
    uint32_t m_error = 0;
};

constexpr uint8_t kMcu = 2;        // hwcaps Stm32f411
constexpr uint16_t kBoard = 0x0042;

/// A test image of `size` bytes with its app descriptor at 0x200.
inline std::vector<uint8_t> makeImage(uint32_t size, uint8_t seed, uint8_t mcu = kMcu, uint16_t board = kBoard)
{
    std::vector<uint8_t> image(size);
    uint32_t x = 0x9E3779B9U * (seed + 1U);
    for (auto &b : image) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        b = static_cast<uint8_t>(x);
    }
    auto desc = drivelink::protocol::appDescriptorPlaceholder({mcu, board, 0x1234, "0.10.0", "aux_test"});
    // Stamped as tools/version.py does: the ELF's SHA-256 and its first 8 bytes as the build ID.
    const auto elf = drivelink::protocol::sha256(std::span(image).first(64));
    std::copy(elf.begin(), elf.end(), desc.begin() + 56);
    std::copy_n(elf.begin(), 8, desc.begin() + 48);
    std::copy(desc.begin(), desc.end(), image.begin() + 0x200);
    return image;
}

struct FakeActions final : drivelink::aux_bootloader::BootActions {
    int restarts = 0;
    int launches = 0;
    void restart() override { ++restarts; }
    void launch() override { ++launches; }
};

} // namespace aux_test
