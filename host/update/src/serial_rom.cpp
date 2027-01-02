#include "serial_rom.hpp"

#include <algorithm>
#include <thread>

#include "drivelink/hwcaps/registry.hpp"
#include "drivelink/ports.hpp"
#include "drivelink/protocol/app_descriptor.hpp"
#include "drivelink/update/error.hpp"
#include "rom_loader.hpp"

namespace drivelink::update {
namespace {
using namespace std::chrono_literals;
constexpr uint32_t kTable = 0x8000; // where ESP-IDF's bootloader expects the partition table
constexpr uint32_t kTableBytes = 512;
constexpr size_t kEntry = 32;
constexpr uint32_t kMegabyte = 1U << 20U;
constexpr int kWrites = 2; // of one part (distribution/D-DU6-1)
constexpr auto kAnswerTime = 30s; // after a restart that the program made
constexpr uint16_t kEspressif = 0x303A, kUsbSerialJtag = 0x1001; // the S3's own USB port

uint32_t word(std::span<const uint8_t> bytes, size_t at)
{
    return static_cast<uint32_t>(bytes[at]) | static_cast<uint32_t>(bytes[at + 1]) << 8U | static_cast<uint32_t>(bytes[at + 2]) << 16U |
           static_cast<uint32_t>(bytes[at + 3]) << 24U;
}

// The counter of a sector of `ota_data`, as ESP-IDF's bootloader accepts it. 0 for one that it passes over: blank, damaged, or of
// an app that was given up.
uint32_t counterOf(std::span<const uint8_t> sector)
{
    constexpr uint32_t kBlank = 0xFFFFFFFF, kInvalid = 3, kAborted = 4; // esp_ota_select_entry_t and esp_ota_img_states_t
    constexpr size_t kState = 24, kCrc = 28;
    uint32_t crc = 0;
    for (const auto byte : sector.first(4)) {
        crc ^= byte;
        for (int i = 0; i < 8; ++i) {
            crc = crc >> 1U ^ ((crc & 1U) != 0 ? 0xEDB88320U : 0U);
        }
    }
    const auto counter = word(sector, 0);
    const auto state = word(sector, kState);
    return counter == kBlank || state == kInvalid || state == kAborted || word(sector, kCrc) != ~crc ? 0 : counter;
}

// The app partitions, the one that starts first.
std::vector<uint32_t> appPartitions(const std::function<std::vector<uint8_t>(uint32_t, uint32_t)> &read)
{
    constexpr uint8_t kApp = 0, kData = 1, kOtaData = 0, kFirstSlot = 0x10;
    const auto table = read(kTable, kTableBytes);
    std::vector<std::pair<uint8_t, uint32_t>> slots; // subtype, address
    std::optional<uint32_t> selection;
    for (size_t at = 0; at + kEntry <= table.size() && table[at] == 0xAA && table[at + 1] == 0x50; at += kEntry) {
        const auto type = table[at + 2];
        const auto subtype = table[at + 3];
        if (type == kApp) {
            slots.emplace_back(subtype, word(table, at + 4));
        } else if (type == kData && subtype == kOtaData) {
            selection = word(table, at + 4);
        }
    }
    std::ranges::sort(slots);
    const auto ota = std::ranges::count_if(slots, [](const auto &slot) { return slot.first >= kFirstSlot; });
    if (selection && ota > 0) {
        // Two sectors, each with a counter. The higher one says which slot starts: 1 for the first.
        uint32_t newest = 0;
        for (const uint32_t sector : {0U, 0x1000U}) {
            newest = std::max(newest, counterOf(read(*selection + sector, kEntry)));
        }
        if (newest != 0) {
            const auto starts = static_cast<uint8_t>(kFirstSlot + (newest - 1) % static_cast<uint32_t>(ota));
            std::ranges::stable_partition(slots, [starts](const auto &slot) { return slot.first == starts; });
        }
    }
    std::vector<uint32_t> addresses;
    std::ranges::transform(slots, std::back_inserter(addresses), &std::pair<uint8_t, uint32_t>::second);
    return addresses;
}

const hwcaps::Board *boardOf(uint16_t id) { return hwcaps::findBoard(static_cast<hwcaps::BoardId>(id)); }
bool isAux(uint16_t id)
{
    const auto *const board = boardOf(id);
    return board && (board->link_transport == hwcaps::LinkTransport::SpiSlave || board->link_transport == hwcaps::LinkTransport::I2cSlave);
}

struct Part
{
    std::string role;
    uint32_t address = 0;
    std::span<const uint8_t> content;
    std::optional<uint32_t> invalidates{}; // a sector that is erased before this is written
};
// The app first and the choice of the slot last (distribution/D-DU6-6).
std::vector<Part> partsOf(const FirmwarePackage &firmware)
{
    std::vector<Part> parts;
    for (const auto &file : firmware.record.files) {
        if (file.address && file.role != "merged") { // `merged` is for a blank board and another tool: it covers the saved settings
            parts.push_back({file.role, *file.address, firmware.files.at(file.name)});
        }
    }
    const auto rank = [](const Part &part) { return part.role == "app" ? 0 : part.role == "ota_data" ? 2 : 1; };
    std::ranges::stable_sort(parts, {}, rank);
    if (parts.empty() || parts.front().role != "app") {
        throw UpdateError(Code::Package, "the package " + firmware.record.name + " has no parts that say where they belong in the flash");
    }
    return parts;
}

// The start of the app is erased first and written last: a board whose app was cut has none, instead of one that looks complete.
std::vector<Part> inWritingOrder(const std::vector<Part> &parts)
{
    constexpr uint32_t kSector = 4096;
    std::vector<Part> order;
    for (const auto &part : parts) {
        if (part.role == "app" && part.content.size() > kSector) {
            order.push_back({part.role, part.address + kSector, part.content.subspan(kSector), part.address});
            order.push_back({part.role, part.address, part.content.first(kSector)});
        } else {
            order.push_back(part);
        }
    }
    return order;
}

class SerialRom final : public UpdateMethod
{
  public:
    explicit SerialRom(const MethodSettings &settings) : m_settings(settings) {}

    Method id() const override { return Method::SerialRom; }
    bool takes(std::string_view endpoint) const override
    {
        return endpoint.starts_with("serial://") || (m_settings.tcp && endpoint.starts_with("tcp://"));
    }

    std::optional<FoundBoard> look(const std::string &port, bool /*give_driver*/, const MethodReport &progress, const CancelCheck &cancelled) const override
    {
        RomLoader loader(port, cancelled);
        connect(loader, port, progress);
        const Restart restart(loader);
        const auto chip = known(loader, port);
        FoundBoard board;
        board.method = id();
        board.port = port;
        board.id = chip.id;
        board.in_loader = !loader.automatic();
        auto &installed = board.installed;
        installed.mcu = static_cast<uint16_t>(hwcaps::McuKind::Esp32s3);
        installed.flash_mb = chip.flash_mb;
        installed.psram = chip.psram;
        const uint64_t flash = uint64_t{chip.flash_mb.value_or(4)} * kMegabyte;
        const auto image = findInstalledImage([&](uint32_t address, uint32_t size) {
            // A damaged partition table can point anywhere.
            return uint64_t{address} + size <= flash ? loader.read(address, size) : std::vector<uint8_t>(size, 0xFF);
        });
        if (image) {
            installed.board = image->board;
            installed.image = image->image;
            installed.version = image->version;
            board.aux = isAux(image->board);
        }
        installed.saved_layout = image && !board.aux;
        board.text = textOf(chip) + (image ? ", with the image " + image->image + " " + image->version : ", without firmware of DriveLink");
        return board;
    }

    Step plan(const Item &item) const override
    {
        const auto &record = item.firmware.record;
        const bool aux = record.target.aux;
        Step step{.text = "Reset the board into its loader, and write " + record.target.image + " " + record.version +
                          " over its serial port: the parts that differ, each of them checked."};
        step.text += aux ? "" : " Then it has to answer with the new firmware.";
        step.erases = item.erase_all ? "Everything on the board, with its saved configuration and its name."
                      : aux          ? "The firmware on the board."
                                     : "The firmware on the board. Its saved configuration stays.";
        step.erases += " If this stops, the board may not start until it is done again.";
        return step;
    }

    std::string run(const Job &job) const override
    {
        const auto &item = job.item;
        const auto parts = partsOf(job.firmware);
        const auto &port = job.link.endpoint;
        bool automatic = false;
        std::string rest;
        {
            RomLoader loader(port, job.cancelled);
            connect(loader, port, job.progress);
            // Also after a failure: an old firmware in the other slot may still start.
            const Restart restart(loader);
            automatic = loader.automatic();
            const auto chip = known(loader, port);
            check(chip, item);
            loader.fast();
            install(loader, chip, parts, job);
            if (job.complete) {
                job.complete(chip.id);
            }
            if (item.erase_all && chip.flash_mb.value_or(0) > RomLoader::kReachMb) {
                rest = " Its flash beyond " + std::to_string(RomLoader::kReachMb) + " MB wasn't erased: the chip's loader can't reach it.";
            }
        }
        const auto &record = item.firmware.record;
        const auto done = record.target.image + " " + record.version + " is on the board, and every part is checked." + rest;
        if (record.target.aux || ownUsb(port)) {
            return done + (automatic ? "" : " Press RESET on the board to start it.") +
                   (record.target.aux ? " Its main controller shows whether it answers." : "");
        }
        return done + " " + answer(job, parts.front().content, automatic);
    }

    std::string afterFailure(const Item &item) const override
    {
        return "The board may not start now. " +
               std::string(item.erase_all ? "Its saved configuration may be gone. " : "Its saved configuration wasn't touched. ") +
               "Check the cable and install again: what is right already is skipped.";
    }

  private:
    // Starts the firmware again at the end, if the board has the circuit for it.
    class Restart
    {
      public:
        explicit Restart(RomLoader &loader) : m_loader(loader) {}
        ~Restart() { m_loader.restart(); }
        Restart(const Restart &) = delete;
        Restart &operator=(const Restart &) = delete;

      private:
        RomLoader &m_loader;
    };

    static bool ownUsb(const std::string &endpoint)
    {
        const auto ports = listSerialPorts();
        const auto port = std::ranges::find(ports, endpoint, &SerialPortInfo::endpoint);
        return port != ports.end() && port->vid == kEspressif && port->pid == kUsbSerialJtag;
    }
    static void report(const MethodReport &progress, const MethodProgress &now)
    {
        if (progress) {
            progress(now);
        }
    }

    void connect(RomLoader &loader, const std::string &port, const MethodReport &progress) const
    {
        report(progress, {"connect", 0, 0});
        loader.connect(!ownUsb(port),
                       [&] {
                           report(progress, {"wait_for_loader", 0, 0,
                                             "The board can't be reset from here. Hold its button BOOT, press RESET, then release BOOT. Waiting up to " +
                                                 std::to_string(m_settings.patience.count()) + " s."});
                       },
                       m_settings.patience);
    }

    static std::string textOf(const RomChip &chip)
    {
        return chip.name + " " + chip.id + (chip.flash_mb ? ", " + std::to_string(*chip.flash_mb) + " MB flash" : "") +
               (!chip.psram ? "" : chip.psram->empty() ? ", no PSRAM" : ", " + *chip.psram + " PSRAM");
    }

    static RomChip known(RomLoader &loader, const std::string &port)
    {
        const auto chip = loader.chip();
        if (!chip.isS3()) {
            throw UpdateError(Code::OtherChip, "the board on " + port + " has " + chip.name + ", not an ESP32-S3");
        }
        if (chip.secured) {
            throw UpdateError(Code::Secured, "the board on " + port + " has secure boot, flash encryption or secure download mode");
        }
        return chip;
    }

    // The plan knew less, or another board may be on the cable by now.
    static void check(const RomChip &chip, const Item &item)
    {
        if (!item.board.empty() && item.board != chip.id) {
            throw UpdateError(Code::OtherDevice, "the board on the cable is " + chip.id + ", and the plan is for " + item.board);
        }
        const auto &needs = item.firmware.record.needs;
        if (needs.flash_mb && chip.flash_mb && *chip.flash_mb < *needs.flash_mb) {
            throw UpdateError(Code::Refused, "the firmware needs " + std::to_string(*needs.flash_mb) + " MB of flash, and the board has " +
                                                 std::to_string(*chip.flash_mb) + " MB");
        }
        if (!needs.psram.empty() && chip.psram && *chip.psram != needs.psram) {
            throw UpdateError(Code::Refused, "the firmware needs " + needs.psram + " PSRAM, which the board doesn't have");
        }
    }

    static void install(RomLoader &loader, const RomChip &chip, std::vector<Part> parts, const Job &job)
    {
        if (!job.item.erase_all) {
            report(job.progress, {"compare", 0, 0});
            std::erase_if(parts, [&loader](const Part &part) { return loader.holds(part.address, part.content); });
            if (parts.empty()) {
                return;
            }
        }
        if (job.changes) {
            job.changes(chip.id);
        }
        if (job.item.erase_all) {
            const uint32_t size = std::min(chip.flash_mb.value_or(4), RomLoader::kReachMb);
            for (uint32_t i = 0; i < size; ++i) {
                report(job.progress, {"erase", i, size});
                loader.erase(i * kMegabyte, kMegabyte);
            }
            report(job.progress, {"erase", size, size});
        }
        parts = inWritingOrder(parts);
        uint64_t size = 0;
        uint64_t before = 0;
        for (const auto &part : parts) {
            size += part.content.size();
        }
        for (const auto &part : parts) {
            const auto progress = [&](uint64_t done) { report(job.progress, {"write", before + done, size}); };
            for (int i = 1;; ++i) {
                try {
                    progress(0);
                    if (part.invalidates) {
                        loader.erase(*part.invalidates, static_cast<uint32_t>(part.address - *part.invalidates));
                    }
                    loader.write(part.address, part.content, progress);
                    break;
                } catch (const UpdateError &error) {
                    if (error.code != Code::Flash) {
                        throw;
                    }
                    if (i == kWrites) {
                        throw UpdateError(Code::Flash, "the part " + part.role + " can't be written: " + error.what());
                    }
                }
            }
            before += part.content.size();
        }
    }

    // Waits until the board answers as the build that was written. Returns that as a sentence.
    std::string answer(const Job &job, std::span<const uint8_t> app, bool automatic) const
    {
        report(job.progress, {"restart", 0, 0, automatic ? "" : "Press RESET on the board to start the new firmware. Waiting up to " +
                                                                    std::to_string(m_settings.patience.count()) + " s."});
        const auto expected = describeOtaImage({app.begin(), app.end()}).buildId();
        auto options = job.link.options;
        options.baud = kBaudAuto; // the saved configuration has a rate of its own
        options.update_mode = true;
        std::string last = "nothing answers";
        const auto end = std::chrono::steady_clock::now() + (automatic ? std::chrono::seconds(kAnswerTime) : m_settings.patience);
        while (std::chrono::steady_clock::now() < end) {
            if (job.cancelled && job.cancelled()) {
                throw UpdateError(Code::Cancelled, "cancelled while the board started. Everything is written");
            }
            try {
                Session session(job.link.endpoint, options);
                Client client(session);
                const auto info = client.info();
                if (info.build_id == expected) {
                    return "The main controller answers with the build " + expected + ".";
                }
                last = "the board answers with the build " + info.build_id + " instead of " + expected;
            } catch (const Error &error) {
                if (error.peer_version != 0 && error.peer_version != job.item.firmware.record.speaks.core) {
                    last = "the board answers with core version " + std::to_string(error.peer_version) + ", which isn't that of the firmware";
                } else if (error.peer_version != 0) {
                    return "The main controller answers. It speaks core version " + std::to_string(error.peer_version) +
                           ", which this DriveLink can't operate.";
                } else {
                    last = error.what();
                }
            }
            std::this_thread::sleep_for(200ms);
        }
        throw UpdateError(Code::Unverified, "everything is written, but the new firmware doesn't answer: " + last);
    }

    MethodSettings m_settings;
};
} // namespace

std::optional<InstalledImage> findInstalledImage(const std::function<std::vector<uint8_t>(uint32_t address, uint32_t size)> &read)
{
    constexpr uint8_t kImageMagic = 0xE9;
    constexpr uint32_t kUsual = 1024; // our builds have the descriptor here, and reading is slow
    for (const auto address : appPartitions(read)) {
        for (const auto size : {kUsual, static_cast<uint32_t>(protocol::kAppDescriptorScanBytes)}) {
            const auto start = read(address, size);
            if (start.at(0) != kImageMagic) {
                break;
            }
            protocol::AppDescriptor descriptor;
            if (protocol::findAppDescriptor(start, descriptor) && boardOf(descriptor.board_id)) {
                return InstalledImage{descriptor.board_id, std::string(descriptor.imageName()), descriptor.version.data()};
            }
        }
    }
    return std::nullopt;
}

std::unique_ptr<const UpdateMethod> makeSerialRom(const MethodSettings &settings) { return std::make_unique<SerialRom>(settings); }
} // namespace drivelink::update
