#include "dfu_method.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <thread>
#include <type_traits>

#include "drivelink/protocol/app_descriptor.hpp"
#include "drivelink/update/kept_plan.hpp"
#include "method_common.hpp"
#include "miniz.h"

namespace drivelink::update {
namespace {
using hwcaps::McuKind;
using Bytes = std::span<const uint8_t>;

constexpr size_t kHeadBytes = 1024;
constexpr uint8_t kProtected = 11; // the status of a chip that is protected against reading (DfuClient's Error::result)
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
// The order keeps a cut write from looking complete: `seal`, without which the app doesn't start, is erased first and written last.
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
    Writer(DfuClient &client, const DfuChip &chip, const Job &job, std::string id, uint64_t size)
        : m_client(client), m_chip(chip), m_job(job), m_id(std::move(id)), m_report(job), m_size(size)
    {
    }

    void all(const Parts &parts)
    {
        cancelPoint();
        // The loader has this build on record with what is behind it, so that stays.
        const bool again = parts.whole_place && hasBuild(parts.seal.address, parts.elf);
        const bool same_boot = holds(parts.boot);
        erase(parts.seal);
        // No cancel while this is written: without it only the ROM loader starts.
        if (!same_boot) {
            write(parts.boot, false);
        }
        m_done = parts.boot.bytes.size();
        cancelPoint();
        if (parts.whole_place && !again) {
            clearFrom(parts.body.address + static_cast<uint32_t>(parts.body.bytes.size()));
        }
        write(parts.body, true);
        seal(parts.seal);
        if (m_job.complete) {
            m_job.complete(m_id);
        }
        m_report("write", m_size, m_size);
    }

  private:
    void cancelPoint() const
    {
        if (stopped(m_job.cancelled)) {
            throw UpdateError(Code::Cancelled, m_begun ? "the installation was cancelled. The board is still in its USB loader" : "the installation was cancelled");
        }
    }
    // Before whatever changes the board.
    void begin()
    {
        if (!m_begun && m_job.changes) {
            m_job.changes(m_id);
        }
        m_begun = true;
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
        begin();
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
        begin();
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
        throw UpdateError(Code::Flash, "the flash at " + at(address) + " doesn't hold what was written. It may be protected against "
                                         "writing, which DriveLink doesn't change, or it is worn out");
    }

    DfuClient &m_client;
    const DfuChip &m_chip;
    const Job &m_job;
    std::string m_id;
    Reporter m_report;
    uint64_t m_size, m_done = 0;
    bool m_begun = false;
};

// What the loader's requests end with, as the codes that every way over a cable has.
template <typename Work> auto withCodes(const Work &work) -> decltype(work())
{
    try {
        return work();
    } catch (const Error &error) {
        const bool gone = error.kind == ErrorKind::Connection || error.kind == ErrorKind::Timeout;
        throw UpdateError(gone ? Code::Port : error.result == kProtected ? Code::Secured : Code::Flash, error.what());
    }
}

// What the board has, from the descriptor of its app. Nothing for a board that is blank, was cut or has something else.
struct Installed
{
    const hwcaps::Board *board = nullptr;
    std::string image, version;
};
std::optional<Installed> installedOn(DfuClient &client, const DfuChip &chip)
{
    const bool h723 = chip.mcu == McuKind::Stm32h723;
    if (!h723) {
        // Without its whole record the app isn't complete: "DLIR", the format, the size and the hash of the app, and the CRC-32 of
        // these 44 bytes (installed_record() of tools/package_f411.py).
        constexpr std::array<uint8_t, 4> kMagic{'D', 'L', 'I', 'R'};
        constexpr size_t kCrcAt = 44;
        std::array<uint8_t, kCrcAt + 4> record{};
        client.read(kF411Slots[1].begin, record);
        const auto crc = static_cast<uint32_t>(mz_crc32(MZ_CRC32_INIT, record.data(), kCrcAt));
        protocol::wire::Reader stored(record.data() + kCrcAt, sizeof crc);
        if (!std::ranges::equal(kMagic, std::span(record).first(kMagic.size())) || crc != stored.readU32Le()) {
            return std::nullopt;
        }
    }
    std::vector<uint8_t> head(protocol::kAppDescriptorScanBytes);
    client.read((h723 ? kH723Slots[1] : kF411Slots[2]).begin, head);
    protocol::AppDescriptor about;
    // The first bytes are written last: without them it is half an app.
    if (std::ranges::all_of(std::span(head).first(8), [](uint8_t byte) { return byte == 0xFF; }) || !protocol::findAppDescriptor(head, about) ||
        about.mcu_kind != static_cast<uint8_t>(chip.mcu)) {
        return std::nullopt;
    }
    const auto *const board = hwcaps::findBoard(static_cast<hwcaps::BoardId>(about.board_id));
    return board ? std::optional(Installed{board, std::string(about.imageName()), about.version.data()}) : std::nullopt;
}

class Dfu final : public UpdateMethod
{
  public:
    Dfu(const DfuBus &bus, const RunningBoards &boards, const DfuDriver &driver, DfuSettings settings)
        : m_bus(bus), m_boards(boards), m_driver(driver), m_waits(settings)
    {
    }
    Method id() const override { return Method::Dfu; }
    bool takes(std::string_view endpoint) const override { return endpoint.starts_with(kDfuScheme); }
    // An H723 goes into its loader by itself, from its own port.
    bool takesDevice(std::string_view endpoint) const override
    {
        return endpoint.starts_with("serial://") || (m_waits.tcp && endpoint.starts_with("tcp://"));
    }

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
            FoundBoard shown;
            shown.method = Method::Dfu;
            shown.port = board.serial.empty() ? "" : std::string(kDfuScheme) + board.serial;
            shown.text = board.problem.empty() ? text : text + ", but " + board.problem;
            shown.id = boardId(board.serial);
            shown.in_loader = true;
            shown.needs_driver = board.no_driver;
            shown.problem = board.problem;
            found.push_back(std::move(shown));
        }
        return found;
    }

    std::optional<FoundBoard> look(const std::string &port, bool give_driver, const MethodReport &progress, const CancelCheck &cancelled) const override
    {
        const auto board = boardAt(port, give_driver, progress, cancelled);
        // A text that fits none of them may still be that of an H723's first loader, so its refusal is the one to show.
        const auto &chip = dfuChip(sectorsOf(board.memory) == dfuChip(McuKind::Stm32f411).sectors ? McuKind::Stm32f411 : McuKind::Stm32h723);
        return withBoard(board, chip, [&](DfuClient &client) {
            FoundBoard found;
            found.method = Method::Dfu;
            found.port = std::string(kDfuScheme) + board.serial;
            found.id = boardId(board.serial);
            found.in_loader = true;
            found.installed.mcu = static_cast<uint16_t>(chip.mcu);
            const auto has = installedOn(client, chip);
            if (has) {
                found.installed.board = static_cast<uint16_t>(has->board->id);
                found.installed.image = has->image;
                found.installed.version = has->version;
                found.aux = chip.mcu == McuKind::Stm32f411;
            }
            found.installed.saved_layout = has && !found.aux;
            found.text = std::string(chip.name) + " " + board.serial + " in its USB loader" +
                         (has ? ", with the image " + has->image + " " + has->version : ", without firmware of DriveLink");
            return found;
        });
    }

    Step plan(const Item &item) const override
    {
        return {.text = "Install " + item.firmware.record.version + " on " + nameOf(item) + " over its USB cable, through the loader in its chip." +
                        (m_driver.mayBeNeeded() ? " If Windows has no driver for that loader yet, it asks for administrator rights first." : ""),
                .erases = "The firmware of " + nameOf(item) + (item.firmware.record.target.aux ? "." : ", but not its settings.") +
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
        const bool there = endpoint.starts_with(kDfuScheme);
        const auto wanted = serialOf(job.item.board);
        if (there && !wanted.empty() && endpoint.substr(kDfuScheme.size()) != wanted) {
            throw UpdateError(Code::OtherDevice, "the plan is for the board " + wanted);
        }
        const auto serial = there ? std::string(endpoint.substr(kDfuScheme.size())) : m_boards.enterLoader(wanted, job.link);

        firstWrite(job, chip, parts, serial, !there);
        auto runs = answer(job, chip, serial);
        if (h723 && runs && *runs != parts.build) {
            // The board's loader ended an update that was cut, over what was just written. That settled its journal, so the
            // second time stays (distribution/D-DU7a-3). Until then the installation isn't done.
            if (job.changes) {
                job.changes(boardId(serial));
            }
            try {
                (void)m_boards.enterLoader(serial, job.link);
            } catch (const Error &error) {
                throw UpdateError(Code::Unverified, "the board went on with an older update, and now runs the build " + *runs +
                                                        ". It can't be sent back to its USB loader: " + error.what());
            }
            write(job, chip, parts, serial);
            runs = answer(job, chip, serial);
        }
        if (!runs) {
            throw UpdateError(Code::Unverified, "the firmware was written and read back, but the board doesn't answer");
        }
        if (*runs != parts.build) {
            throw UpdateError(Code::Unverified, "the firmware was written and read back, but the board runs the build " + *runs + " and not " +
                                                    parts.build);
        }
        if (h723) {
            keep(job, serial);
        }
        const auto name = nameOf(job.item);
        return static_cast<char>(name.front() - 'a' + 'A') + name.substr(1) + " runs " + job.item.firmware.record.version + " (build " + *runs + ").";
    }

    std::string afterFailure(const Item &item) const override
    {
        return "The board may start nothing now, but the loader in its chip always works. " +
               again(item.firmware.record.target.mcu.id == static_cast<uint16_t>(McuKind::Stm32h723));
    }

  private:
    static std::string nameOf(const Item &item)
    {
        return item.aux ? "aux " + item.label : item.firmware.record.target.aux ? "the aux" : "the main controller";
    }
    // Of a FoundBoard::id.
    static std::string serialOf(std::string id)
    {
        std::ranges::transform(id, id.begin(), [](char c) { return c >= 'a' && c <= 'f' ? static_cast<char>(c - 'a' + 'A') : c; });
        return id;
    }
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
                    throw UpdateError(Code::HeldBack, std::string("the new firmware runs, but it isn't confirmed: ") + error.what());
                }
            }
            std::this_thread::sleep_for(m_waits.pause);
        }
    }

    // A board that waits in its loader runs nothing, also when nothing on it was changed.
    void firstWrite(const Job &job, const DfuChip &chip, const Parts &parts, const std::string &serial, bool sent) const
    {
        bool changed = false;
        auto watched = job;
        watched.changes = [&](const std::string &board) {
            changed = true;
            if (job.changes) {
                job.changes(board);
            }
        };
        try {
            write(watched, chip, parts, serial);
        } catch (const UpdateError &error) {
            // One that was there before and is gone waits nowhere.
            if (changed || (!sent && error.code == Code::NoBoard)) {
                throw;
            }
            throw UpdateError(error.code, std::string(error.what()) + ". The board waits in its USB loader. Press NRST to start the firmware that it had");
        }
    }
    // Works with the opened board once it is sure that it has this chip.
    template <typename Work>
    std::invoke_result_t<Work, DfuClient &> withBoard(const DfuBoard &board, const DfuChip &chip, const Work &work) const
    {
        return withCodes([&] {
            const auto port = m_bus.open(board.serial);
            DfuClient client(*port, chip, board.block);
            if (const auto problem = chipProblem(board, chip, client); !problem.empty()) {
                throw UpdateError(Code::OtherChip, problem);
            }
            return work(client);
        });
    }
    void write(const Job &job, const DfuChip &chip, const Parts &parts, const std::string &serial) const
    {
        Reporter{job}("loader", 0, 0);
        const auto board = inLoader(job, serial);
        withBoard(board, chip, [&](DfuClient &client) {
            Writer(client, chip, job, boardId(serial), parts.boot.bytes.size() + parts.body.bytes.size() + parts.seal.bytes.size()).all(parts);
            client.start();
        });
    }

    // Asks until there is something or the time is over.
    template <typename Ask> auto wait(const CancelCheck &cancelled, std::chrono::milliseconds limit, const Ask &ask) const -> decltype(ask())
    {
        const auto until = std::chrono::steady_clock::now() + limit;
        for (;;) {
            if (auto found = ask()) {
                return found;
            }
            if (stopped(cancelled)) {
                throw UpdateError(Code::Cancelled, "cancelled while it waited for the board");
            }
            if (std::chrono::steady_clock::now() > until) {
                return std::nullopt;
            }
            std::this_thread::sleep_for(m_waits.pause);
        }
    }

    // The board that the user named, which may still have to come into its loader by hand.
    DfuBoard boardAt(const std::string &port, bool give_driver, const MethodReport &progress, const CancelCheck &cancelled) const
    {
        const auto serial = serialOf(port.substr(kDfuScheme.size()));
        bool asked = false;
        return ready(serial, m_waits.patience, give_driver, progress, cancelled, [&] {
            if (!asked && progress) {
                progress({"wait_for_loader", 0, 0, std::string("No board is in its USB loader there. ") + kEnterLoader + " Waiting up to " +
                                                       std::to_string(m_waits.patience.count()) + " s."});
            }
            asked = true;
        });
    }
    DfuBoard inLoader(const Job &job, const std::string &serial) const
    {
        return ready(serial, m_waits.loader, true, job.progress, job.cancelled, [] {});
    }

    // Waits until the board with this serial, or the only one, is in its loader and can be opened. `absent` is called while there is none.
    template <typename Absent>
    DfuBoard ready(const std::string &serial, std::chrono::milliseconds limit, bool give_driver, const MethodReport &progress,
                   const CancelCheck &cancelled, const Absent &absent) const
    {
        std::optional<std::chrono::steady_clock::time_point> seen;
        auto board = wait(cancelled, limit + m_waits.settle, [&]() -> std::optional<DfuBoard> {
            auto there = boardWith(serial);
            if (!there) {
                absent();
                seen.reset();
                return std::nullopt;
            }
            const auto now = std::chrono::steady_clock::now();
            seen = seen.value_or(now);
            return there->problem.empty() || now - *seen >= m_waits.settle ? std::move(there) : std::nullopt;
        });
        if (!board) {
            noBoard(serial);
        }
        if (board->no_driver && give_driver) {
            if (progress) {
                progress({"driver", 0, 0, "Windows needs a driver for the board and asks for administrator rights. Accept that to go on."});
            }
            m_driver.give(board->serial, cancelled);
            const auto known = board->serial;
            board = wait(cancelled, m_waits.loader, [&] {
                auto there = boardWith(known);
                return there && there->problem.empty() ? there : std::nullopt;
            });
            if (!board) {
                throw UpdateError(Code::Driver, "the board has its driver, but it can't be opened. Plug it in again, in its USB loader");
            }
        }
        if (!board->problem.empty()) {
            throw UpdateError(board->no_driver ? Code::Driver : Code::Port, "the board in its USB loader can't be opened: " + board->problem);
        }
        return std::move(*board);
    }
    // Linux doesn't tell the serial of a board that the user may not open.
    [[noreturn]] void noBoard(const std::string &serial) const
    {
        for (const auto &board : withCodes([this] { return m_bus.list(); })) {
            if (board.serial.empty() && !board.problem.empty()) {
                throw UpdateError(Code::Port, "there is a board in its USB loader, but " + board.problem);
            }
        }
        throw UpdateError(Code::NoBoard, serial.empty() ? "no board is in its USB loader" : "no board with the serial " + serial + " is in its USB loader");
    }
    std::optional<DfuBoard> boardWith(const std::string &serial) const
    {
        auto boards = withCodes([this] { return m_bus.list(); });
        if (!serial.empty()) {
            std::erase_if(boards, [&serial](const DfuBoard &board) { return board.serial != serial; });
        }
        if (boards.size() > 1) {
            throw UpdateError(Code::OtherDevice, "several boards are in their USB loader: name one by its serial");
        }
        return boards.empty() ? std::nullopt : std::optional(std::move(boards.front()));
    }

    std::optional<std::string> answer(const Job &job, const DfuChip &chip, const std::string &serial) const
    {
        Reporter{job}("restart", 0, 0);
        const auto more = chip.mcu == McuKind::Stm32h723 ? m_waits.journal : std::chrono::milliseconds(0);
        return wait(job.cancelled, m_waits.answer + more, [&] { return m_boards.build(chip, serial, job.link); });
    }

    const DfuBus &m_bus;
    const RunningBoards &m_boards;
    const DfuDriver &m_driver;
    DfuSettings m_waits;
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
    if ((*id & 0xF0U) != 0x90) {
        return wanted;
    }
    return text ? "" : wanted + ", or it is one whose first loader, V9.1, describes its flash wrongly. DriveLink can't tell, so it doesn't write it. "
                                "STM32CubeProgrammer can";
}

std::unique_ptr<const UpdateMethod> dfuMethod(const DfuBus &bus, const RunningBoards &boards, const DfuDriver &driver, DfuSettings settings)
{
    return std::make_unique<Dfu>(bus, boards, driver, settings);
}
} // namespace drivelink::update
