#pragma once
#include "dfu_method.hpp"
#include "drivelink/error.hpp"
#include "drivelink/protocol/app_descriptor.hpp"
#include "fw_update/crc32.hpp"
#include "fw_update/engine.hpp"
#include "update_fixture.hpp"
#include <algorithm>
#include <map>
#include <set>

// An STM32 with its ROM loader, for the tests of the method `dfu`. The loader keeps to AN3156, and after a start the board does what its
// flash says: an H723 runs the real engine of its loader, with its journal.
namespace fake_dfu {
using namespace update_fixture;
using Data = std::vector<uint8_t>;
namespace p = drivelink::protocol;
inline constexpr uint32_t kH723App = 0x08020000, kF411Record = 0x08008000, kF411App = 0x0800C000;
inline constexpr char kH723Text[] = "@Internal Flash   /0x08000000/8*128Kg";
inline constexpr char kF411Text[] = "@Internal Flash  /0x08000000/04*016Kg,01*064Kg,03*128Kg";

inline Data pattern(uint8_t seed, size_t size)
{
    Data bytes(size);
    uint32_t x = 0x9E3779B9U * (seed + 1U);
    for (auto &byte : bytes) {
        x = x * 1664525U + 1013904223U;
        byte = static_cast<uint8_t>(x >> 24U);
    }
    return bytes;
}
inline p::Sha256Digest elfOf(uint8_t seed)
{
    p::Sha256Digest elf;
    elf.fill(seed);
    return elf;
}
// An app that its board would start, with its descriptor.
inline Data makeApp(const Controller &controller, uint8_t seed, size_t size)
{
    auto bytes = pattern(seed, size);
    p::wire::Writer vectors(bytes.data(), 8);
    vectors.appendU32Le(0x24001000U);
    vectors.appendU32Le(kH723App + 0x301U);
    auto about = p::appDescriptorPlaceholder({static_cast<uint8_t>(controller.mcu), static_cast<uint16_t>(controller.board), 1, kNext, controller.image});
    // The F411's console names another ID than its descriptor: the linker's, in a note behind it.
    const auto elf = elfOf(controller.aux ? static_cast<uint8_t>(seed + 50) : seed);
    std::copy_n(elf.begin(), 8, about.begin() + 48);
    std::ranges::copy(elf, about.begin() + 56);
    const auto end = std::ranges::copy(about, bytes.begin() + 0x200).out;
    if (controller.aux) {
        constexpr std::array<uint8_t, 16> kNote{4, 0, 0, 0, 20, 0, 0, 0, 3, 0, 0, 0, 'G', 'N', 'U', 0};
        std::fill_n(std::ranges::copy(kNote, end).out, 20, seed);
    }
    return bytes;
}
inline Data recordOf(const Data &app)
{
    Data bytes{'D', 'L', 'I', 'R', 1, 0, 0, 0};
    for (unsigned i = 0; i < 4; ++i) {
        bytes.push_back(static_cast<uint8_t>(app.size() >> (8U * i)));
    }
    const auto sha = p::sha256(app);
    bytes.insert(bytes.end(), sha.begin(), sha.end());
    const auto crc = fw_update::crc32(bytes);
    for (unsigned i = 0; i < 4; ++i) {
        bytes.push_back(static_cast<uint8_t>(crc >> (8U * i)));
    }
    return bytes;
}

inline bool copyOut(std::span<const uint8_t> from, uint32_t at, std::span<uint8_t> out)
{
    std::ranges::copy(from.subspan(at, out.size()), out.begin());
    return true;
}
inline bool blank(std::span<uint8_t> bytes)
{
    std::ranges::fill(bytes, uint8_t{0xFF});
    return true;
}

struct Request
{
    uint8_t kind = 0; // as in DFU: 1 download, 2 upload
    uint16_t block = 0;
    Data data;
};

class FakeStm32 final : public DfuBus, public RunningBoards
{
  public:
    explicit FakeStm32(const Controller &controller)
        : chip(dfuChip(controller.mcu)), board_id(controller.board), flash(chip.end() - chip.begin(), 0xFF),
          text(h723() ? kH723Text : kF411Text), rom_id(h723() ? 0x93 : 0xD0),
          block(h723() ? 1024 : 2048), nor(0x202000, 0xFF)
    {
        enter();
    }
    bool h723() const { return chip.mcu == McuKind::Stm32h723; }

    // The user puts it into its loader.
    void enter()
    {
        in_loader = true;
        running.reset();
        state = h723() ? 2 : 10; // the F411's starts in an error
        status = h723() ? 0 : 10;
    }
    // A reset without BOOT0.
    void reset()
    {
        in_loader = false;
        running = boot();
    }
    void put(uint32_t address, const Data &bytes) { std::ranges::copy(bytes, flash.begin() + (address - chip.begin())); }
    bool has(uint32_t address, const Data &bytes) const { return std::equal(bytes.begin(), bytes.end(), flash.begin() + (address - chip.begin())); }

    // DfuBus
    std::vector<DfuBoard> list() const override
    {
        std::vector<DfuBoard> found;
        if (in_loader) {
            if (settles > 0 && --settles == 0) {
                const_cast<FakeStm32 *>(this)->problem.clear();
                const_cast<FakeStm32 *>(this)->no_driver = false;
            }
            found.push_back({serial, text, block, problem, no_driver});
        }
        return found;
    }
    std::unique_ptr<DfuPort> open(const std::string &wanted) const override;
    // RunningBoards
    std::optional<std::string> build(const DfuChip &, const std::string &wanted, const Link &) const override
    {
        return wanted == serial && !silent && !in_loader ? running : std::nullopt;
    }
    std::string enterLoader(const std::string &wanted, const Link &) const override
    {
        if (!running || (!wanted.empty() && wanted != serial)) {
            throw drivelink::Error(drivelink::ErrorKind::Connection, "no answer");
        }
        ++entered;
        const_cast<FakeStm32 *>(this)->enter();
        return serial;
    }
    void confirm(const std::string &wanted, const Link &) const override
    {
        if (confirm_fails > 0) {
            --confirm_fails;
            throw drivelink::Error(drivelink::ErrorKind::Connection, "no answer");
        }
        if (wanted != serial) {
            throw drivelink::Error(drivelink::ErrorKind::Rejected, "another board answers there");
        }
        const_cast<FakeStm32 *>(this)->confirmTrial();
    }

    const DfuChip &chip;
    BoardId board_id;
    Data flash;
    std::string serial = "357334493035", text, problem;
    std::optional<uint8_t> rom_id;
    uint16_t block;
    Data nor; // the H723's external flash: two images of 1 MB and the journal
    std::set<uint32_t> write_protected; // sectors
    bool read_protected = false, silent = false, in_loader = false, no_driver = false;
    bool stalls_leaving = false; // what Windows can make of a board that goes
    int lose_after = -1; // requests until its cable is pulled
    std::vector<Request> requests;
    std::set<uint32_t> erased;
    uint32_t last_sector = 0; // that was erased or written
    mutable int entered = 0, confirm_fails = 0;
    mutable int settles = 0; // listed so often, its problem is gone
    int confirmed = 0;
    std::optional<std::string> running;
    uint8_t state = 2, status = 0;

    static constexpr fw_update::StoreLayout kLayout{.staging = 0, .previous = 0x100000, .slot_size = 0x100000, .journal = 0x200000};
    // Leaves an update in the journal, as a cut would.
    void unfinished(fw_update::Phase phase, const Data &staged, const Data &previous, const Data &installed);

  private:
    friend class FakePort;
    class AppFlash;
    class Nor;
    std::optional<std::string> boot();
    void confirmTrial();
};

class FakeStm32::AppFlash final : public fw_update::AppFlash
{
  public:
    explicit AppFlash(FakeStm32 &board) : m_bytes(std::span(board.flash).subspan(0x20000)) {}
    uint32_t capacity() const override { return static_cast<uint32_t>(m_bytes.size()); }
    uint32_t sectorSize() const override { return 0x20000; }
    uint32_t programUnit() const override { return 32; }
    bool read(uint32_t offset, std::span<uint8_t> out) override
    {
        return copyOut(m_bytes, offset, out);
    }
    bool eraseSector(uint32_t index) override
    {
        return blank(m_bytes.subspan(size_t{index} * 0x20000, 0x20000));
    }
    bool program(uint32_t offset, std::span<const uint8_t> data) override
    {
        std::ranges::copy(data, m_bytes.subspan(offset).begin());
        return true;
    }

  private:
    std::span<uint8_t> m_bytes;
};

class FakeStm32::Nor final : public fw_update::Store
{
  public:
    explicit Nor(FakeStm32 &board) : m_bytes(board.nor) {}
    bool read(uint32_t address, std::span<uint8_t> out) override
    {
        return copyOut(m_bytes, address, out);
    }
    bool program(uint32_t address, std::span<const uint8_t> data) override
    {
        for (size_t i = 0; i < data.size(); ++i) {
            m_bytes[address + i] &= data[i];
        }
        return true;
    }
    bool eraseSector(uint32_t address) override
    {
        return blank(m_bytes.subspan(address, kSectorSize));
    }

  private:
    std::span<uint8_t> m_bytes;
};

inline std::optional<std::string> FakeStm32::boot()
{
    if (flash[0] == 0xFF) {
        return std::nullopt; // no loader
    }
    const auto from = std::span<const uint8_t>(flash).subspan((h723() ? kH723App : kF411App) - chip.begin());
    if (h723()) {
        struct Vectors final : fw_update::Platform
        {
            bool vectorValid(uint32_t sp, uint32_t pc) const override { return sp == 0x24001000U && pc == kH723App + 0x301U; }
        } vectors;
        AppFlash app(*this);
        Nor store(*this);
        Data scratch(4096);
        const fw_update::EngineConfig config{static_cast<uint8_t>(chip.mcu), static_cast<uint16_t>(board_id), kLayout};
        if (!fw_update::runBoot(app, store, config, vectors, scratch).launch) {
            return std::nullopt;
        }
    } else {
        const auto record = std::span<const uint8_t>(flash).subspan(kF411Record - chip.begin(), 48);
        const size_t size = record[8] | static_cast<size_t>(record[9]) << 8U | static_cast<size_t>(record[10]) << 16U;
        if (size > from.size() || !std::ranges::equal(record, recordOf(Data(from.begin(), from.begin() + static_cast<std::ptrdiff_t>(size))))) {
            return std::nullopt;
        }
        return drivelink::hex(from.subspan(0x200 + p::kAppDescriptorBytes + 16, 8)); // as its device_identity.cpp does
    }
    p::AppDescriptor about;
    return p::findAppDescriptor(from, about) ? std::optional(drivelink::hex(about.build_id)) : std::nullopt;
}

inline void FakeStm32::unfinished(fw_update::Phase phase, const Data &staged, const Data &previous, const Data &installed)
{
    const auto infoOf = [](const Data &image) {
        p::AppDescriptor about;
        (void)p::findAppDescriptor(image, about);
        return fw_update::ImageInfo{true, static_cast<uint32_t>(image.size()), fw_update::crc32(image), p::sha256(image), about.elf_sha256};
    };
    std::ranges::copy(staged, nor.begin() + kLayout.staging);
    std::ranges::copy(previous, nor.begin() + kLayout.previous);
    Nor store(*this);
    fw_update::Journal journal(store, kLayout.journal);
    (void)journal.load();
    fw_update::BootState left;
    left.phase = phase;
    left.progress = 1;
    left.trial_boots = phase == fw_update::Phase::Trial ? 1 : 0;
    left.staged = infoOf(staged);
    left.previous = infoOf(previous);
    left.installed = infoOf(installed);
    if (!journal.append(left)) {
        throw std::logic_error("the journal of the fake board");
    }
}

inline void FakeStm32::confirmTrial()
{
    Nor store(*this);
    fw_update::Journal journal(store, kLayout.journal);
    (void)journal.load();
    auto now = journal.state();
    if (now.phase != fw_update::Phase::Trial) {
        return;
    }
    ++confirmed;
    now.phase = fw_update::Phase::Idle;
    now.trial_boots = 0;
    now.result = fw_update::Result::Confirmed;
    (void)journal.append(now);
}

// Windows, where a board may need a driver first.
class FakeDriver final : public DfuDriver
{
  public:
    explicit FakeDriver(FakeStm32 *needy = nullptr) : m_needy(needy) {}
    bool mayBeNeeded() const override { return m_needy != nullptr; }
    void give(const std::string &serial, const CancelCheck & /*cancelled*/) const override
    {
        ++given;
        if (!m_needy || serial != m_needy->serial || declined) {
            throw UpdateError(Code::Driver, "declined");
        }
        m_needy->no_driver = false;
        m_needy->problem.clear();
    }
    mutable int given = 0;
    bool declined = false;

  private:
    FakeStm32 *m_needy;
};

// The requests of AN3156, with its states. A wrong one fails as on the chip, and one that must never come throws logic_error.
class FakePort final : public DfuPort
{
  public:
    explicit FakePort(FakeStm32 &board) : m(board) {}
    void download(uint16_t block, std::span<const uint8_t> data) override
    {
        count();
        m.requests.push_back({1, block, Data(data.begin(), data.end())});
        if (m.state != 2 && m.state != 5) {
            stall();
        }
        m_block = block;
        m_data.assign(data.begin(), data.end());
        m.state = data.empty() ? 6 : 3;
    }
    void upload(uint16_t block, std::span<uint8_t> into) override
    {
        count();
        m.requests.push_back({2, block, {}});
        if ((m.state != 2 && m.state != 9) || block < 2 || into.size() < 2 || into.size() > m.block) {
            stall();
        }
        const uint32_t address = m_pointer + (block - 2U) * static_cast<uint32_t>(into.size());
        if (m.read_protected) {
            stall();
        }
        if (inFlash(address, into.size())) {
            std::copy_n(m.flash.begin() + (address - m.chip.begin()), into.size(), into.begin());
        } else if (address == m.chip.id_address && m.rom_id) {
            into[0] = *m.rom_id;
        } else {
            stall();
        }
        m.state = 9;
    }
    DfuStatus status() override
    {
        count();
        if (m.state == 3) {
            m.state = 4;
            execute();
            return {0, 0, 4};
        }
        if (m.state == 4) {
            m.state = m.status != 0 ? 10 : 5;
        }
        if (m.state == 6) {
            m.reset();
            if (m.stalls_leaving) {
                throw drivelink::Error(drivelink::ErrorKind::Protocol, "stalled");
            }
            return {0, 0, 7};
        }
        return {m.status, 0, m.state};
    }
    void clearStatus() override
    {
        count();
        m.state = 2;
        m.status = 0;
    }
    void abort() override
    {
        count();
        if (m.state == 10 || m.state == 3 || m.state == 4) { // not while it is busy
            stall();
        }
        m.state = 2;
    }

  private:
    void count()
    {
        if (m.lose_after == 0) {
            if (m.state == 3) {
                half = true;
                execute();
            }
            m.in_loader = false;
        }
        m.lose_after -= m.lose_after >= 0 ? 1 : 0;
        if (!m.in_loader) {
            throw drivelink::Error(drivelink::ErrorKind::Connection, "the board is gone");
        }
    }
    [[noreturn]] void stall()
    {
        m.state = 10;
        m.status = 15;
        throw drivelink::Error(drivelink::ErrorKind::Protocol, "stalled");
    }
    bool inFlash(uint64_t address, uint64_t size) const { return address >= m.chip.begin() && address + size <= m.chip.end(); }
    void execute()
    {
        if (m.read_protected) {
            m.status = 11;
            return;
        }
        if (m_block != 0) {
            const uint32_t address = m_pointer + (m_block - 2U) * static_cast<uint32_t>(m_data.size());
            if (m_block < 2 || !inFlash(address, m_data.size())) {
                throw std::logic_error("a write outside the flash");
            }
            m.last_sector = sectorAt(address);
            for (size_t i = 0; i < (half ? m_data.size() / 64 * 32 : m_data.size()); ++i) {
                const auto at = address + static_cast<uint32_t>(i);
                if (!m.write_protected.contains(sectorAt(at))) {
                    m.flash[at - m.chip.begin()] &= m_data[i];
                }
            }
            return;
        }
        if (m_data.size() != 5 || (m_data[0] != 0x21 && m_data[0] != 0x41)) {
            throw std::logic_error("a mass erase, read unprotect or an unknown command");
        }
        const uint32_t address = m_data[1] | static_cast<uint32_t>(m_data[2]) << 8U | static_cast<uint32_t>(m_data[3]) << 16U |
                                 static_cast<uint32_t>(m_data[4]) << 24U;
        if (m_data[0] == 0x21) {
            m_pointer = address;
            return;
        }
        const auto sector = std::ranges::find(m.chip.sectors, address, &DfuSector::address);
        if (sector == m.chip.sectors.end()) {
            throw std::logic_error("an erase outside the flash");
        }
        m.erased.insert(address);
        m.last_sector = address;
        if (!m.write_protected.contains(address)) {
            std::fill_n(m.flash.begin() + (address - m.chip.begin()), half ? sector->size / 2 : sector->size, uint8_t{0xFF});
        }
    }
    uint32_t sectorAt(uint32_t address) const
    {
        uint32_t found = 0;
        for (const auto &sector : m.chip.sectors) {
            found = sector.address <= address ? sector.address : found;
        }
        return found;
    }

    FakeStm32 &m;
    bool half = false;
    uint16_t m_block = 0;
    uint32_t m_pointer = 0;
    Data m_data;
};

inline std::unique_ptr<DfuPort> FakeStm32::open(const std::string &wanted) const
{
    if (!in_loader || wanted != serial) {
        throw drivelink::Error(drivelink::ErrorKind::Connection, "no such board");
    }
    return std::make_unique<FakePort>(const_cast<FakeStm32 &>(*this));
}
} // namespace fake_dfu
