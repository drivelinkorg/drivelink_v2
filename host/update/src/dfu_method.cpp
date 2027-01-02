#include "dfu_method.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <thread>

#include "drivelink/protocol/app_descriptor.hpp"
#include "method_common.hpp"

namespace drivelink::update {
namespace {
using hwcaps::McuKind;
using Bytes = std::span<const uint8_t>;

constexpr size_t kHeadBytes = 1024;
constexpr char kEnterH723[] = "Hold the button K1 for two seconds, or hold BOOT0 while you press and release NRST";
constexpr char kEnterF411[] = "Hold BOOT0 while you press and release NRST";

// Where the files of a package lie, in the order of the flash.
struct Slot
{
    const char *role;
    uint32_t begin, end;
};
constexpr std::array kH723Slots{Slot{"loader", 0x08000000, 0x08020000}, Slot{"app", 0x08020000, 0x08100000}};
constexpr std::array kF411Slots{Slot{"bootloader", 0x08000000, 0x08008000}, Slot{"record", 0x08008000, 0x0800C000},
                                Slot{"app", 0x0800C000, 0x08080000}};

struct Part
{
    uint32_t address = 0;
    Bytes bytes;
};
// The order keeps a cut write from looking bootable: `seal`, without which nothing starts, is erased first and written last.
struct Parts
{
    Part boot, body, seal;
    std::string build;
    // An H723's loader takes all data in the app's place for the app when it records one that came over DFU. So nothing old may
    // stay behind it (distribution/D-DU7a-12).
    bool whole_place = false;
    protocol::Sha256Digest elf{};
};

std::string at(uint32_t address)
{
    std::array<char, 11> text{};
    (void)std::snprintf(text.data(), text.size(), "0x%08X", static_cast<unsigned>(address));
    return text.data();
}

const DfuChip &chipOf(const Job &job)
{
    try {
        return dfuChip(static_cast<McuKind>(job.item.firmware.record.target.mcu.id));
    } catch (const std::invalid_argument &error) {
        throw UpdateError(Code::Refused, job.item.firmware.record.name + ": " + error.what());
    }
}

Part partOf(const Job &job, const Slot &slot)
{
    const Part part{slot.begin, fileOf(job, slot.role)};
    const auto &files = job.firmware.record.files;
    const auto file = std::ranges::find(files, slot.role, &RecordFile::role);
    if (part.bytes.empty() || part.bytes.size() > slot.end - slot.begin || (file->address && *file->address != slot.begin)) {
        throw UpdateError(Code::Package, std::string("the package's ") + slot.role + " doesn't fit its place in the flash");
    }
    return part;
}

// The build as the running app names it. An H723 takes it from the app descriptor. An F411's console line has the linker's GNU build ID,
// which its app.ld puts behind the descriptor, in the first 4 KB.
std::string buildOf(Bytes app, const protocol::AppDescriptor &about, const DfuChip &chip)
{
    if (chip.mcu == McuKind::Stm32h723) {
        return hex(about.build_id);
    }
    constexpr std::array<uint8_t, 16> kNote{4, 0, 0, 0, 20, 0, 0, 0, 3, 0, 0, 0, 'G', 'N', 'U', 0};
    const auto head = app.first(std::min<size_t>(app.size(), 4096));
    const auto note = std::ranges::search(head, kNote);
    const auto id = head.subspan(static_cast<size_t>(note.end() - head.begin()));
    if (note.empty() || id.size() < 8) {
        throw UpdateError(Code::Image, "the package's app doesn't name its build");
    }
    return hex(id.first(8));
}

Parts partsOf(const Job &job, const DfuChip &chip)
{
    const bool h723 = chip.mcu == McuKind::Stm32h723;
    const auto app = h723 ? partOf(job, kH723Slots[1]) : partOf(job, kF411Slots[2]);
    protocol::AppDescriptor about;
    const auto &target = job.firmware.record.target;
    if (!protocol::findAppDescriptor(app.bytes, about) || about.mcu_kind != static_cast<uint8_t>(chip.mcu) ||
        std::ranges::find(target.boards, about.board_id, &NamedId::id) == target.boards.end()) {
        throw UpdateError(Code::Image, "the package's app isn't built for the board that the package names");
    }
    Parts parts;
    parts.build = buildOf(app.bytes, about, chip);
    if (h723) {
        const size_t first = std::min<size_t>(app.bytes.size(), chip.sectors[1].size);
        parts.boot = partOf(job, kH723Slots[0]);
        parts.seal = {app.address, app.bytes.first(first)};
        parts.body = {app.address + static_cast<uint32_t>(first), app.bytes.subspan(first)};
        parts.whole_place = true;
        parts.elf = about.elf_sha256;
    } else {
        parts.boot = partOf(job, kF411Slots[0]);
        parts.seal = partOf(job, kF411Slots[1]);
        parts.body = app;
    }
    return parts;
}

// One opened board.
class Writer
{
  public:
    Writer(DfuClient &client, const DfuChip &chip, const Job &job, uint64_t size) : m_client(client), m_chip(chip), m_job(job), m_report(job), m_size(size) {}

    void all(const Parts &parts)
    {
        cancelPoint();
        // No cancel while this is written: without it only the ROM loader starts.
        if (!holds(parts.boot)) {
            write(parts.boot, false);
        }
        m_done = parts.boot.bytes.size();
        cancelPoint();
        // The loader has this build on record with what is behind it, so that stays.
        const bool again = parts.whole_place && hasBuild(parts.seal.address, parts.elf);
        erase(parts.seal);
        if (parts.whole_place && !again) {
            clearFrom(parts.body.address + static_cast<uint32_t>(parts.body.bytes.size()));
        }
        write(parts.body, true);
        seal(parts.seal);
        m_report("write", m_size, m_size);
    }

  private:
    void cancelPoint() const
    {
        if (stopped(m_job.cancelled)) {
            throw UpdateError(Code::Cancelled, "the installation was cancelled. The board is still in its USB loader");
        }
    }
    bool holds(const Part &part)
    {
        std::vector<uint8_t> there(part.bytes.size());
        m_client.read(part.address, there);
        return std::ranges::equal(there, part.bytes);
    }
    bool hasBuild(uint32_t app, const protocol::Sha256Digest &elf)
    {
        std::vector<uint8_t> head(protocol::kAppDescriptorScanBytes);
        m_client.read(app, head);
        protocol::AppDescriptor about;
        return protocol::findAppDescriptor(head, about) && about.elf_sha256 == elf;
    }
    // The sectors behind `end`, if there is something in them.
    void clearFrom(uint32_t end)
    {
        for (const auto &sector : m_chip.sectors) {
            const std::vector<uint8_t> blank(sector.address >= end ? sector.size : 0, 0xFF);
            if (blank.empty() || holds({sector.address, blank})) {
                continue;
            }
            cancelPoint();
            erase({sector.address, blank});
        }
    }
    template <typename Each> void sectors(const Part &part, const Each &each) const
    {
        for (const auto &sector : m_chip.sectors) {
            if (sector.address >= part.address && sector.address < part.address + part.bytes.size()) {
                const size_t from = sector.address - part.address;
                each(Part{sector.address, part.bytes.subspan(from, std::min<size_t>(sector.size, part.bytes.size() - from))});
            }
        }
    }
    void erase(const Part &part)
    {
        sectors(part, [this](const Part &piece) {
            m_client.erase(piece.address);
            if (const std::vector<uint8_t> blank(piece.bytes.size(), 0xFF); !holds({piece.address, blank})) {
                unwritten(piece.address);
            }
        });
    }
    // The loader reports no error for a protected sector, so only reading back tells (AN3156, 5.1 and 5.3).
    void write(const Part &part, bool cancellable)
    {
        sectors(part, [&](const Part &piece) {
            if (cancellable) {
                cancelPoint();
            }
            m_report("write", m_done, m_size);
            m_client.erase(piece.address);
            m_client.write(piece.address, piece.bytes);
            if (!holds(piece)) {
                unwritten(piece.address);
            }
            m_done += piece.bytes.size();
        });
    }
    // Its first bytes, with an app's vector table, are the very last that are written: half an app never looks whole.
    void seal(const Part &part)
    {
        cancelPoint();
        m_report("write", m_done, m_size);
        const size_t head = std::min<size_t>(part.bytes.size(), kHeadBytes);
        if (head < part.bytes.size()) {
            m_client.write(part.address + static_cast<uint32_t>(head), part.bytes.subspan(head));
            if (!holds({part.address + static_cast<uint32_t>(head), part.bytes.subspan(head)})) {
                unwritten(part.address);
            }
        }
        m_client.write(part.address, part.bytes.first(head));
        if (!holds(part)) {
            unwritten(part.address);
        }
    }
    [[noreturn]] static void unwritten(uint32_t address)
    {
        throw Error(ErrorKind::Rejected, "the flash at " + at(address) + " doesn't hold what was written. It may be protected against "
                                         "writing, which DriveLink doesn't change, or it is worn out");
    }

    DfuClient &m_client;
    const DfuChip &m_chip;
    const Job &m_job;
    Reporter m_report;
    uint64_t m_size, m_done = 0;
};

class Dfu final : public UpdateMethod
{
  public:
    Dfu(const DfuBus &bus, const RunningBoards &boards, DfuWaits waits) : m_bus(bus), m_boards(boards), m_waits(waits) {}
    Method id() const override { return Method::Dfu; }

    std::vector<FoundBoard> find() const override
    {
        std::vector<DfuBoard> boards;
        try {
            boards = m_bus.list();
        } catch (const Error &) {
            return {}; // a system without USB
        }
        std::vector<FoundBoard> found;
        for (const auto &board : boards) {
            std::string text = "An STM32 in its USB loader";
            for (const auto mcu : {McuKind::Stm32h723, McuKind::Stm32f411}) {
                if (sectorsOf(board.memory) == dfuChip(mcu).sectors) {
                    text = std::string("A chip with the flash of an ") + dfuChip(mcu).name + " in its USB loader";
                }
            }
            found.push_back({Method::Dfu, board.serial.empty() ? "" : std::string(kDfuScheme) + board.serial,
                             board.problem.empty() ? text : text + ", but " + board.problem});
        }
        return found;
    }

    Step plan(const Item &item) const override
    {
        return {.text = "Install " + item.firmware.record.version + " on " + nameOf(item) + " over its USB cable, through the loader in its chip.",
                .erases = "The firmware of " + nameOf(item) + (item.aux ? "." : ", but not its settings.") +
                          " If this stops, the board starts nothing until it is installed again."};
    }

    std::string run(const Job &job) const override
    {
        const auto &chip = chipOf(job);
        const auto parts = partsOf(job, chip);
        const std::string_view endpoint = job.link.endpoint;
        const bool h723 = chip.mcu == McuKind::Stm32h723;
        if (!h723 && !endpoint.starts_with(kDfuScheme)) {
            throw UpdateError(Code::NeedsFirst, std::string("the board has to be in its USB loader. ") + kEnterF411);
        }
        const auto serial = endpoint.starts_with(kDfuScheme) ? std::string(endpoint.substr(kDfuScheme.size())) : m_boards.enterLoader({}, job.link);

        write(job, chip, parts, serial);
        auto runs = answer(job, chip, serial);
        if (h723 && runs && *runs != parts.build) {
            // The board's loader ended an update that was cut, over what was just written. That settled its journal, so the
            // second time stays (distribution/D-DU7a-3).
            try {
                (void)m_boards.enterLoader(serial, job.link);
            } catch (const Error &error) {
                throw UpdateError(Code::Unverified, "the board went on with an older update, and now runs the build " + *runs +
                                                        ". It can't be sent back to its USB loader: " + error.what() + ". " + again(h723));
            }
            write(job, chip, parts, serial);
            runs = answer(job, chip, serial);
        }
        if (!runs) {
            throw UpdateError(Code::Unverified, "the firmware was written and read back, but the board doesn't answer. " + again(h723) +
                                                    (h723 ? " If that ends the same way, install another version first." : ""));
        }
        if (*runs != parts.build) {
            throw UpdateError(Code::Unverified, "the firmware was written and read back, but the board runs the build " + *runs + " and not " +
                                                    parts.build + ". " + again(h723));
        }
        if (h723) {
            keep(job, serial);
        }
        const auto name = nameOf(job.item);
        return static_cast<char>(name.front() - 'a' + 'A') + name.substr(1) + " runs " + job.item.firmware.record.version + " (build " + *runs + ").";
    }

    std::string afterFailure(const Item &item) const override
    {
        return "If nothing was written yet, a reset starts the firmware that the board has. Otherwise it may start nothing now, but the loader in its "
               "chip always works. " +
               again(item.firmware.record.target.mcu.id == static_cast<uint16_t>(McuKind::Stm32h723));
    }

  private:
    static std::string nameOf(const Item &item) { return item.aux ? "aux " + item.label : "the main controller"; }
    static std::string again(bool h723)
    {
        return std::string("Put it into its USB loader and install again. ") + (h723 ? kEnterH723 : kEnterF411) + ".";
    }

    // When the update that was cut is of the same build, the board's loader installed that one, and it runs on trial.
    void keep(const Job &job, const std::string &serial) const
    {
        const auto until = std::chrono::steady_clock::now() + m_waits.answer;
        for (;;) {
            try {
                m_boards.confirm(serial, job.link);
                return;
            } catch (const Error &error) {
                // Each try asks first whether it still waits for a confirmation.
                const bool gone = error.kind == ErrorKind::Connection || error.kind == ErrorKind::Timeout;
                if (!gone || std::chrono::steady_clock::now() > until) {
                    throw UpdateError(Code::Unverified, std::string("the new firmware runs, but it isn't confirmed: ") + error.what() +
                                                            ". Confirm it, or the board may go back to an older one when it restarts");
                }
            }
            std::this_thread::sleep_for(m_waits.pause);
        }
    }

    void write(const Job &job, const DfuChip &chip, const Parts &parts, const std::string &serial) const
    {
        Reporter{job}("loader", 0, 0);
        const auto board = inLoader(job, serial);
        const auto port = m_bus.open(serial);
        DfuClient client(*port, chip, board.block);
        if (const auto problem = chipProblem(board, chip, client); !problem.empty()) {
            throw UpdateError(Code::Refused, problem + ". Nothing was written");
        }
        Writer(client, chip, job, parts.boot.bytes.size() + parts.body.bytes.size() + parts.seal.bytes.size()).all(parts);
        client.start();
    }

    // Asks until there is something or the time is over.
    template <typename Ask> auto wait(const Job &job, std::chrono::milliseconds limit, const Ask &ask) const -> decltype(ask())
    {
        const auto until = std::chrono::steady_clock::now() + limit;
        for (;;) {
            if (auto found = ask()) {
                return found;
            }
            if (stopped(job.cancelled)) {
                throw UpdateError(Code::Cancelled, "the installation was cancelled while it waited for the board");
            }
            if (std::chrono::steady_clock::now() > until) {
                return std::nullopt;
            }
            std::this_thread::sleep_for(m_waits.pause);
        }
    }

    DfuBoard inLoader(const Job &job, const std::string &serial) const
    {
        std::string problem;
        const auto found = wait(job, m_waits.loader, [&]() -> std::optional<DfuBoard> {
            problem.clear();
            for (auto &board : m_bus.list()) {
                if (board.problem.empty() && board.serial == serial) {
                    return std::move(board);
                }
                problem = board.problem.empty() ? problem : ". There is a board, but " + board.problem;
            }
            return std::nullopt;
        });
        if (!found) {
            throw Error(ErrorKind::Connection, "no board with the serial " + serial + " is in its USB loader" + problem);
        }
        return *found;
    }

    std::optional<std::string> answer(const Job &job, const DfuChip &chip, const std::string &serial) const
    {
        Reporter{job}("restart", 0, 0);
        const auto more = chip.mcu == McuKind::Stm32h723 ? m_waits.journal : std::chrono::milliseconds(0);
        return wait(job, m_waits.answer + more, [&] { return m_boards.build(chip, serial, job.link); });
    }

    const DfuBus &m_bus;
    const RunningBoards &m_boards;
    DfuWaits m_waits;
};
} // namespace

std::string chipProblem(const DfuBoard &board, const DfuChip &chip, DfuClient &client)
{
    const auto id = client.romId();
    const bool text = sectorsOf(board.memory) == chip.sectors;
    const std::string wanted = std::string("the board isn't an ") + chip.name;
    if (!id) {
        return text ? std::string("the board doesn't say for sure that it is an ") + chip.name : wanted;
    }
    if (chip.mcu == McuKind::Stm32f411) {
        // The F401 has the same flash and the ID 0xD1.
        return text && *id == 0xD0 ? "" : wanted;
    }
    // The H743 shares these IDs, so only the text tells them apart. That of the H723's first loader, V9.1, is wrong
    // (AN2606, table 144): those chips are refused (distribution/D-DU7a-11).
    return (*id & 0xF0U) == 0x90 && text ? "" : wanted;
}

std::unique_ptr<const UpdateMethod> dfuMethod(const DfuBus &bus, const RunningBoards &boards, DfuWaits waits)
{
    return std::make_unique<Dfu>(bus, boards, waits);
}
} // namespace drivelink::update
