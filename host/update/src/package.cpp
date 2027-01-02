#include "drivelink/update/package.hpp"

#include <algorithm>
#include <memory>
#include <set>

#include "drivelink/agent.hpp"
#include "drivelink/hwcaps/registry.hpp"
#include "drivelink/protocol/aux_link/frame.hpp"
#include "drivelink/protocol/aux_update_codec.hpp"
#include "drivelink/protocol/core_codec.hpp"
#include "drivelink/protocol/diag_codec.hpp"
#include "drivelink/protocol/ota_image.hpp"
#include "drivelink/update/error.hpp"
#include "files.hpp"
#include "miniz.h"

namespace drivelink::update {
namespace {

constexpr char kRecordName[] = "package.json";
constexpr size_t kMaxRecordBytes = size_t{256} * 1024;
constexpr unsigned kMaxEntries = 64;

[[noreturn]] void damaged(const std::string &why) { throw UpdateError(Code::Package, "the package is damaged: " + why); }

// The files of a zip in memory.
class Zip
{
  public:
    explicit Zip(std::span<const uint8_t> bytes)
    {
        if (mz_zip_reader_init_mem(&m_zip, bytes.data(), bytes.size(), 0) == MZ_FALSE) {
            damaged("it isn't a zip file");
        }
        try {
            list();
        } catch (...) {
            mz_zip_reader_end(&m_zip);
            throw;
        }
    }
    ~Zip() { mz_zip_reader_end(&m_zip); }
    Zip(const Zip &) = delete;
    Zip &operator=(const Zip &) = delete;

    // The unpacked size, or nothing when the file isn't there.
    std::optional<uint64_t> size(const std::string &name) const
    {
        const auto found = m_entries.find(name);
        return found == m_entries.end() ? std::nullopt : std::optional(found->second.size);
    }
    // The caller has checked the size. miniz checks the CRC-32 and never writes past it.
    FileBytes read(const std::string &name)
    {
        const auto &entry = m_entries.at(name);
        FileBytes bytes(static_cast<size_t>(entry.size));
        if (mz_zip_reader_extract_to_mem(&m_zip, entry.index, bytes.data(), bytes.size(), 0) == MZ_FALSE) {
            damaged(name + " can't be unpacked");
        }
        return bytes;
    }

  private:
    struct Entry
    {
        unsigned index;
        uint64_t size;
    };

    void list()
    {
        const auto count = mz_zip_reader_get_num_files(&m_zip);
        if (count > kMaxEntries) {
            damaged("it has too many files");
        }
        for (unsigned i = 0; i < count; ++i) {
            mz_zip_archive_file_stat stat;
            if (mz_zip_reader_file_stat(&m_zip, i, &stat) == MZ_FALSE) {
                damaged("its list of files can't be read");
            }
            if (!m_entries.try_emplace(stat.m_filename, Entry{i, stat.m_uncomp_size}).second) {
                damaged(std::string("it has ") + stat.m_filename + " twice");
            }
        }
    }

    mz_zip_archive m_zip{};
    std::map<std::string, Entry> m_entries;
};

PackageRecord readPackageRecord(Zip &zip, const PackageRecord *expected)
{
    const auto size = zip.size(kRecordName);
    if (!size || *size > kMaxRecordBytes) {
        damaged("it has no package record");
    }
    const auto json = zip.read(kRecordName);
    auto record = parseRecord({reinterpret_cast<const char *>(json.data()), json.size()});
    if (record.kind != Kind::Firmware) {
        throw UpdateError(Code::Package, "the package holds no firmware");
    }
    if (expected && record != *expected) {
        throw UpdateError(Code::Package, "the package's record isn't the one of the index");
    }
    return record;
}

// The record that knows this very file, or this version of the image.
const PackageRecord *recordOf(const KnownBuilds &known, const protocol::Sha256Digest &sha256, std::string_view image,
                              std::string_view version)
{
    const PackageRecord *same_version = nullptr;
    for (const auto *index : known.indexes) {
        for (const auto &entry : index->versions) {
            for (const auto &package : entry.packages) {
                if (!package.record || package.record->kind != Kind::Firmware) {
                    continue;
                }
                if (std::ranges::find(package.record->files, sha256, &RecordFile::sha256) != package.record->files.end()) {
                    return &*package.record;
                }
                if (package.name == image && entry.version == version) {
                    same_version = &*package.record;
                }
            }
        }
    }
    return same_version;
}

const hwcaps::Board &boardOf(const protocol::AppDescriptor &descriptor)
{
    const auto *board = hwcaps::findBoard(static_cast<hwcaps::BoardId>(descriptor.board_id));
    if (!board || static_cast<uint8_t>(board->mcu->kind) != descriptor.mcu_kind) {
        throw UpdateError(Code::Image, "the image is for a board that this DriveLink doesn't know");
    }
    return *board;
}

} // namespace

const FileBytes *FirmwarePackage::file(std::string_view role) const
{
    const auto *const entry = record.file(role);
    return entry ? &files.at(entry->name) : nullptr;
}

FirmwarePackage openPackage(std::span<const uint8_t> bytes, const PackageRecord *expected)
{
    if (bytes.size() > kMaxPackageBytes) {
        damaged("it is too large");
    }
    Zip zip(bytes);
    FirmwarePackage package{readPackageRecord(zip, expected), {}};
    uint64_t total = 0;
    for (const auto &file : package.record.files) {
        total += file.size;
        if (total > kMaxPackageBytes) {
            damaged("its files are too large");
        }
        if (zip.size(file.name) != uint64_t{file.size}) {
            damaged(file.name + " is missing or has another size than the record says");
        }
        auto content = zip.read(file.name);
        if (protocol::sha256(content) != file.sha256) {
            damaged(file.name + " has another SHA-256 than the record says");
        }
        package.files.emplace(file.name, std::move(content));
    }
    return package;
}

Speaks ownSpeaks()
{
    return {protocol::core_wire::kVersion, agent::kVersion, protocol::aux_link::kVersion, protocol::diag_wire::kVersion,
            protocol::kAppDescriptorVersion};
}

FirmwareImage openImage(FileBytes bytes, const KnownBuilds &known)
{
    protocol::AppDescriptor descriptor;
    if (bytes.size() > kMaxPackageBytes || !protocol::findAppDescriptor(bytes, descriptor)) {
        throw UpdateError(Code::Image, "this isn't a DriveLink firmware image");
    }
    const auto &board = boardOf(descriptor);
    const bool i2c = board.link_transport == hwcaps::LinkTransport::I2cSlave;
    const bool aux = i2c || board.link_transport == hwcaps::LinkTransport::SpiSlave;
    if (!protocol::otaImageDescriptor(bytes, descriptor)) {
        throw UpdateError(Code::Image, "the image is cut or damaged");
    }

    FirmwareImage image;
    auto &record = image.record;
    record.name = record.target.image = descriptor.imageName();
    record.version = descriptor.version.data();
    record.channel = channelOf(record.version);
    record.not_public_reason = "a single image";
    record.target.aux = aux;
    record.target.mcu = {descriptor.mcu_kind, board.mcu->part, {}};
    record.target.boards = {{descriptor.board_id, {}, board.name}};
    record.files = {{"image.bin", "app", {}, static_cast<uint32_t>(bytes.size()), protocol::sha256(bytes)}};
    record.speaks.app_descriptor = protocol::kAppDescriptorVersion;
    if (aux) {
        const auto link = protocol::aux_update::imageLink(descriptor.imageName());
        record.target.bus = AuxBus{i2c, link ? link->clock_hz : 0};
        image.bootloader = link && link->bootloader;
    }
    if (const auto *const same = recordOf(known, record.files[0].sha256, record.name, record.version)) {
        record.speaks = same->speaks;
        record.needs = same->needs;
        record.stores = same->stores;
    } else if (!known.own_version.empty() && record.version == known.own_version) {
        record.speaks = known.own;
    }
    // How a single image can get onto its board. Writing one over the cable needs the other parts of a package.
    constexpr auto kF411 = static_cast<uint8_t>(hwcaps::McuKind::Stm32f411);
    if (!aux) {
        record.methods = {Method::Ota};
    } else if (descriptor.mcu_kind == kF411) {
        record.methods = {image.bootloader ? Method::AuxRecover : Method::AuxUpdate};
    }
    image.bytes = std::move(bytes);
    return image;
}

FirmwarePackage openFile(const std::filesystem::path &path, const KnownBuilds &known)
{
    const auto text = readText(path, kMaxPackageBytes);
    if (!text) {
        throw UpdateError(Code::Package, shown(path) + " isn't there, or is too large for firmware");
    }
    const std::span bytes(reinterpret_cast<const uint8_t *>(text->data()), text->size());
    if (text->starts_with("PK")) {
        return openPackage(bytes);
    }
    auto image = openImage({bytes.begin(), bytes.end()}, known);
    FirmwarePackage package{std::move(image.record), {}};
    package.files.emplace(package.record.files.at(0).name, std::move(image.bytes));
    return package;
}
} // namespace drivelink::update
