#pragma once
#include "drivelink/update/index.hpp"
#include <filesystem>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <vector>

// Firmware packages and single images, from the cache or from a file of the user.
namespace drivelink::update {
using FileBytes = std::vector<uint8_t>;

// A firmware package, with every file of its record checked against its size and SHA-256.
struct FirmwarePackage
{
    PackageRecord record;
    std::map<std::string, FileBytes, std::less<>> files; // the record's files, by name
    const FileBytes *file(std::string_view role) const;  // the first with this role, or nullptr
};
inline constexpr size_t kMaxPackageBytes = size_t{64} * 1024 * 1024; // the zip, and all its files unpacked

// Reads the zip of a package. With `expected`, the index's record, the one in the zip must be the same.
// Throws UpdateError: Package for a damaged or wrong zip, Record or Newer for its record.
FirmwarePackage openPackage(std::span<const uint8_t> zip, const PackageRecord *expected = nullptr);

// A single image, which has an app descriptor but no record. `record` holds what is known of it. Its core version
// stays empty when nothing tells it (distribution/D-48).
struct FirmwareImage
{
    FileBytes bytes;
    PackageRecord record;
    bool bootloader = false; // of an F411 aux, which only a recovery takes
};
// What can tell the protocol versions of an image: the indexes at hand, and this app's own build.
struct KnownBuilds
{
    std::vector<const Index *> indexes;
    std::string own_version; // the full version of this app
    Speaks own;              // ownSpeaks()
};
Speaks ownSpeaks(); // the protocol versions of this build

// Throws UpdateError(Image) for a file without exactly one app descriptor, for a board that this DriveLink
// doesn't know, and for an S3 image that is cut or damaged.
FirmwareImage openImage(FileBytes bytes, const KnownBuilds &known);

// A file of the user: a package's zip, or a single image as a package with that one file. Throws UpdateError.
FirmwarePackage openFile(const std::filesystem::path &path, const KnownBuilds &known);
} // namespace drivelink::update
