#include "dfu_client.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <stdexcept>
#include <thread>

#include "drivelink/error.hpp"
#include "text.hpp"

namespace drivelink::update {
namespace {
// DFU 1.1, 6.1.2
enum State : uint8_t
{
    Idle = 2,
    DownloadBusy = 4,
    DownloadIdle = 5,
    Manifest = 7,
    Failed = 10,
};
constexpr uint8_t kBadTarget = 1, kVendorError = 11;
constexpr uint16_t kFirstBlock = 2; // 0 is a command, 1 isn't used
constexpr size_t kWriteUnit = 32;   // of the H723; the F411's is smaller
constexpr auto kLongest = std::chrono::seconds(30); // an erase of 128 KB takes up to 4 s on both chips

std::vector<DfuSector> sectors(std::initializer_list<std::pair<unsigned, uint32_t>> groups)
{
    std::vector<DfuSector> list;
    uint32_t address = 0x08000000;
    for (const auto &[count, size] : groups) {
        for (unsigned i = 0; i < count; ++i) {
            list.push_back({address, size});
            address += size;
        }
    }
    return list;
}

[[noreturn]] void refuse(const DfuStatus &status, const char *what)
{
    std::string why = "error " + std::to_string(status.status) + " in state " + std::to_string(status.state);
    if (status.status == kVendorError) {
        why = "the chip is protected against reading. DriveLink doesn't remove that protection, because it erases the chip";
    } else if (status.status == kBadTarget) {
        why = "it has no flash at that address";
    }
    throw Error(ErrorKind::Rejected, std::string("the board's loader refused to ") + what + ": " + why, status.status, status.state);
}

size_t units(size_t size) { return (size + kWriteUnit - 1) / kWriteUnit * kWriteUnit; }

// The number at the start of `text`, which it takes away.
std::optional<uint32_t> number(std::string_view &text, int base)
{
    uint32_t value = 0;
    const auto result = std::from_chars(text.data(), text.data() + text.size(), value, base);
    if (result.ec != std::errc{}) {
        return std::nullopt;
    }
    text.remove_prefix(static_cast<size_t>(result.ptr - text.data()));
    return value;
}
} // namespace

const DfuChip &dfuChip(hwcaps::McuKind mcu)
{
    static const DfuChip h723{hwcaps::McuKind::Stm32h723, "STM32H723", sectors({{8, 0x20000}}), 0x1FF1E7FE, 0x1FF1E880};
    static const DfuChip f411{hwcaps::McuKind::Stm32f411, "STM32F411", sectors({{4, 0x4000}, {1, 0x10000}, {3, 0x20000}}), 0x1FFF76DE, 0x1FFF7A22};
    switch (mcu) {
    case hwcaps::McuKind::Stm32h723: return h723;
    case hwcaps::McuKind::Stm32f411: return f411;
    default: throw std::invalid_argument("this chip has no USB loader that DriveLink uses");
    }
}

// "@Internal Flash  /0x08000000/04*016Kg,01*064Kg,03*128Kg"
std::vector<DfuSector> sectorsOf(const std::string &memory)
{
    std::string_view text(memory);
    const auto start = text.find("/0x");
    if (!text.starts_with("@Internal Flash") || start == std::string_view::npos) {
        return {};
    }
    text.remove_prefix(start + 3);
    auto address = number(text, 16);
    if (!address || !take(text, "/")) {
        return {};
    }
    std::vector<DfuSector> list;
    do {
        const auto count = number(text, 10);
        if (!count || *count > 1024 || !take(text, "*")) {
            return {};
        }
        const auto size = number(text, 10);
        if (!size || *size == 0 || *size > 1024 || !take(text, "K") || text.empty()) {
            return {};
        }
        text.remove_prefix(1); // what may be done with it, as a letter
        for (uint32_t i = 0; i < *count; ++i) {
            list.push_back({*address, *size * 1024});
            *address += *size * 1024;
        }
    } while (take(text, ","));
    return list;
}

std::string dfuSerial(std::span<const uint8_t> id)
{
    if (id.size() != 12) {
        return {};
    }
    const auto word = [&id](size_t at) {
        return static_cast<uint32_t>(id[at]) | static_cast<uint32_t>(id[at + 1]) << 8U | static_cast<uint32_t>(id[at + 2]) << 16U |
               static_cast<uint32_t>(id[at + 3]) << 24U;
    };
    const uint64_t value = static_cast<uint64_t>(word(0) + word(8)) << 16U | word(4) >> 16U;
    std::string text(12, '0');
    for (size_t i = 0; i < text.size(); ++i) {
        text[i] = "0123456789ABCDEF"[value >> (44 - 4 * i) & 0xFU];
    }
    return text;
}

DfuClient::DfuClient(DfuPort &port, const DfuChip &chip, uint16_t block) : m_port(port), m_chip(chip), m_block(block)
{
    if (block < kWriteUnit || block % kWriteUnit != 0 || block > 2048) {
        throw Error(ErrorKind::Protocol, "the board's loader takes blocks of " + std::to_string(block) + " bytes, which DriveLink doesn't know");
    }
    idle();
}

void DfuClient::idle()
{
    for (int attempt = 0; attempt < 4; ++attempt) {
        const auto now = m_port.status();
        if (now.state == Idle) {
            return;
        }
        if (now.state == Failed) {
            m_port.clearStatus();
        } else {
            m_port.abort();
        }
    }
    throw Error(ErrorKind::Protocol, "the board's loader doesn't become ready. Reset the board into its loader again");
}

void DfuClient::require(bool allowed, const char *what) const
{
    if (!allowed) {
        throw std::logic_error(std::string("outside the internal flash of the ") + m_chip.name + ": " + what);
    }
}
bool DfuClient::inFlash(uint64_t address, uint64_t size) const
{
    return address >= m_chip.begin() && address + size <= m_chip.end();
}

// The only place that sends data to the board. What it refuses can't happen, whatever a package says.
void DfuClient::send(uint16_t block, std::span<const uint8_t> data)
{
    if (data.empty()) {
        require(m_pointer == m_chip.begin(), "start");
    } else if (block == 0) {
        require(data.size() == 5, "a command without an address");
        const uint32_t address = static_cast<uint32_t>(data[1]) | static_cast<uint32_t>(data[2]) << 8U |
                                 static_cast<uint32_t>(data[3]) << 16U | static_cast<uint32_t>(data[4]) << 24U;
        const auto code = static_cast<Command>(data[0]);
        if (code == Command::Erase) {
            require(std::ranges::find(m_chip.sectors, address, &DfuSector::address) != m_chip.sectors.end(), "erase");
        } else {
            // The two addresses of the ROM are only read: the next branch refuses a write there.
            require(code == Command::SetAddress &&
                        (inFlash(address, 1) || address == m_chip.id_address || address == m_chip.size_address),
                    "an address");
        }
    } else {
        // The loader multiplies with the length of this block and not with the largest one (AN3156, 5.1).
        require(block >= kFirstBlock &&
                    inFlash(uint64_t{m_pointer} + static_cast<uint64_t>(block - kFirstBlock) * uint64_t{data.size()}, data.size()),
                "write");
    }
    m_port.download(block, data);
}

// The first status runs the command, the next ones give its result.
void DfuClient::finish(const char *what)
{
    const auto until = std::chrono::steady_clock::now() + kLongest;
    auto now = m_port.status();
    while (now.state == DownloadBusy) {
        if (std::chrono::steady_clock::now() > until) {
            throw Error(ErrorKind::Timeout, std::string("the board's loader doesn't finish to ") + what);
        }
        std::this_thread::sleep_for(std::min<std::chrono::milliseconds>(std::chrono::milliseconds(now.wait_ms), kLongest));
        now = m_port.status();
    }
    if (now.status != 0 || now.state != DownloadIdle) {
        refuse(now, what);
    }
}

void DfuClient::command(Command command, uint32_t address)
{
    const std::array data{static_cast<uint8_t>(command), static_cast<uint8_t>(address), static_cast<uint8_t>(address >> 8U),
                          static_cast<uint8_t>(address >> 16U), static_cast<uint8_t>(address >> 24U)};
    send(0, data);
    finish(command == Command::Erase ? "erase" : "take an address");
    if (command == Command::SetAddress) {
        m_pointer = address;
    }
}

// In whole blocks, and a shorter last one with an address of its own.
void DfuClient::transfer(uint32_t address, size_t size, const std::function<void(uint16_t block, size_t at, size_t size)> &each)
{
    const size_t whole = size / m_block;
    for (size_t i = 0; i < whole; ++i) {
        each(static_cast<uint16_t>(kFirstBlock + i), i * m_block, m_block);
    }
    if (const size_t rest = size % m_block; rest != 0) {
        idle();
        command(Command::SetAddress, address + static_cast<uint32_t>(whole * m_block));
        each(kFirstBlock, whole * m_block, rest);
    }
}

void DfuClient::erase(uint32_t address)
{
    command(Command::Erase, address);
}

void DfuClient::write(uint32_t address, std::span<const uint8_t> data)
{
    require(!data.empty() && address % kWriteUnit == 0 && inFlash(address, data.size()), "write");
    std::vector<uint8_t> bytes(data.begin(), data.end());
    bytes.resize(units(bytes.size()), 0xFF);
    command(Command::SetAddress, address);
    transfer(address, bytes.size(), [&](uint16_t block, size_t at, size_t size) {
        send(block, std::span(bytes).subspan(at, size));
        finish("write");
    });
}

void DfuClient::read(uint32_t address, std::span<uint8_t> into)
{
    require(!into.empty() && address % kWriteUnit == 0 && inFlash(address, into.size()), "read");
    // Whole units: a read has at least two bytes (AN3156, 4.1). The flash ends with a unit, so this stays inside.
    std::vector<uint8_t> bytes(units(into.size()));
    command(Command::SetAddress, address);
    transfer(address, bytes.size(), [&](uint16_t block, size_t at, size_t size) {
        if (block == kFirstBlock) {
            idle(); // out of the state that setting the address left
        }
        m_port.upload(block, std::span(bytes).subspan(at, size));
    });
    idle();
    std::copy_n(bytes.begin(), into.size(), into.begin());
}

std::optional<std::vector<uint8_t>> DfuClient::system(uint32_t address, size_t size)
{
    std::vector<uint8_t> bytes(size);
    try {
        command(Command::SetAddress, address);
        idle();
        m_port.upload(kFirstBlock, bytes);
    } catch (const Error &error) {
        if (error.kind == ErrorKind::Connection || error.result == kVendorError) {
            throw;
        }
        idle();
        return std::nullopt;
    }
    idle();
    return bytes;
}
std::optional<uint8_t> DfuClient::romId()
{
    const auto bytes = system(m_chip.id_address, 2); // the least that it reads
    return bytes ? std::optional(bytes->front()) : std::nullopt;
}
std::optional<uint16_t> DfuClient::flashKilobytes()
{
    const auto bytes = system(m_chip.size_address, 2);
    return bytes ? std::optional(static_cast<uint16_t>(bytes->at(0) | bytes->at(1) << 8U)) : std::nullopt;
}

void DfuClient::start()
{
    command(Command::SetAddress, m_chip.begin());
    send(0, {});
    try {
        const auto now = m_port.status();
        if (now.state != Manifest) {
            refuse(now, "start the firmware");
        }
    } catch (const Error &error) {
        // It may be gone before it answers.
        if (error.kind != ErrorKind::Connection && error.kind != ErrorKind::Timeout) {
            throw;
        }
    }
}
} // namespace drivelink::update
