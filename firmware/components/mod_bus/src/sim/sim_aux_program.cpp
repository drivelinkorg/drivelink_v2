#include "sim_aux_program.hpp"

#include <algorithm>
#include <numeric>

#include "drivelink/aux_bootloader/record.hpp"

namespace mod_bus::sim {

namespace boot = drivelink::aux_bootloader;
namespace link = drivelink::protocol::aux_link;
namespace p = drivelink::protocol;

namespace {

constexpr int kErasePolls = 3;
constexpr uint32_t kDescriptorOffset = 512;
constexpr uint32_t kFactoryImageBytes = 1024;

std::vector<uint8_t> factoryImage(const p::AppDescriptorFields &fields)
{
    std::vector<uint8_t> image(kFactoryImageBytes, 0x5A);
    auto descriptor = p::appDescriptorPlaceholder(fields);
    // What the build stamps in: the ELF's SHA-256, and its start as the build ID.
    const auto elf = p::sha256(std::span(image).first(64));
    std::copy(elf.begin(), elf.end(), descriptor.begin() + 56);
    std::copy_n(elf.begin(), 8, descriptor.begin() + 48);
    std::copy(descriptor.begin(), descriptor.end(), image.begin() + kDescriptorOffset);
    return image;
}

} // namespace

RamFlash::RamFlash(std::vector<uint32_t> sectors)
    : m_sectors(std::move(sectors)), m_bytes(std::accumulate(m_sectors.begin(), m_sectors.end(), size_t{0}), 0xFF)
{
}

uint32_t RamFlash::sectorStart(uint32_t index) const
{
    return std::accumulate(m_sectors.begin(), m_sectors.begin() + index, uint32_t{0});
}

bool RamFlash::read(uint32_t offset, std::span<uint8_t> out)
{
    if (offset > m_bytes.size() || out.size() > m_bytes.size() - offset) {
        return false;
    }
    std::copy_n(m_bytes.begin() + offset, out.size(), out.begin());
    return true;
}

bool RamFlash::program(uint32_t offset, std::span<const uint8_t> data)
{
    if (m_erase_polls > 0 || offset % programUnit() != 0U || data.size() % programUnit() != 0U ||
        offset > m_bytes.size() || data.size() > m_bytes.size() - offset) {
        return false;
    }
    std::transform(data.begin(), data.end(), m_bytes.begin() + offset, m_bytes.begin() + offset,
                   [](uint8_t bits, uint8_t cell) { return static_cast<uint8_t>(bits & cell); });
    return true;
}

bool RamFlash::startErase(uint32_t index)
{
    if (m_erase_polls > 0 || index >= m_sectors.size()) {
        return false;
    }
    m_erasing = index;
    m_erase_polls = kErasePolls;
    return true;
}

RamFlash::EraseState RamFlash::pollErase()
{
    if (m_erase_polls == 0) {
        return EraseState::Idle;
    }
    if (--m_erase_polls > 0) {
        return EraseState::Busy;
    }
    std::fill_n(m_bytes.begin() + sectorStart(m_erasing), m_sectors[m_erasing], uint8_t{0xFF});
    return EraseState::Done;
}

// The F411's first app sectors, and its record sector.
SimAuxProgram::SimAuxProgram(uint8_t mcu_kind, uint16_t board_id, std::string_view image, std::string_view version)
    : m_config{mcu_kind, board_id}, m_boot({kSimRomChip.bytes / 2U, kSimRomChip.bytes / 2U}),
      m_rom(m_boot, kSimRomChip.flash_base, kSimRomChip.product_id), m_app({16384, 65536, 131072}),
      m_records({16384}), m_app_handler(*this)
{
    (void)m_boot.program(0, std::array<uint8_t, 8>{}); // any vectors: nothing executes them
    const auto factory = factoryImage({mcu_kind, board_id, 0, version, image});
    (void)m_app.program(0, factory);
    boot::RecordLog log(m_records);
    boot::ImageRecord newest;
    (void)log.load(newest);
    (void)log.append({kFactoryImageBytes, p::sha256(factory)});
}

void SimAuxProgram::bootRom(bool spi)
{
    m_boot.powerCut();
    m_app.powerCut();
    m_records.powerCut();
    m_updater.reset();
    m_enter = m_reset = false;
    m_rom.reset(spi);
}

bool SimAuxProgram::hasBootloader()
{
    std::array<uint8_t, 8> vectors{};
    return m_boot.read(0, vectors) &&
           std::any_of(vectors.begin(), vectors.end(), [](uint8_t b) { return b != 0xFFU; });
}

void SimAuxProgram::boot(bool power, TimeUs now)
{
    const bool enter = m_enter && !power;
    if (power) {
        m_boot.powerCut();
        m_app.powerCut();
        m_records.powerCut();
    }
    m_enter = m_reset = false;
    m_updater.emplace(m_app, m_records, m_config, *this);
    link::HoldReason reason = m_updater->checkImage();
    if (reason == link::HoldReason::None && enter) {
        reason = link::HoldReason::Requested;
    }
    if (reason != link::HoldReason::None) {
        m_updater->hold(reason, now);
        return;
    }
    m_updater.reset();
    std::array<uint8_t, p::kAppDescriptorBytes> bytes{};
    p::AppDescriptorScanner scanner;
    for (uint32_t at = 0; at < p::kAppDescriptorScanBytes && m_app.read(at, bytes); at += static_cast<uint32_t>(bytes.size())) {
        scanner.update(bytes);
    }
    (void)scanner.finish(m_app_descriptor);
}

drivelink::aux_common::ProgramHandler &SimAuxProgram::handler()
{
    if (m_updater) {
        return *m_updater;
    }
    return m_app_handler;
}

} // namespace mod_bus::sim
