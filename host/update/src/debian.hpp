#pragma once
#include "drivelink/update/app_update.hpp"
#include "drivelink/update/index.hpp"
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// What the app and its helper (README.md, "On Ubuntu") both know of DriveLink's Debian packages and its apt source. Only
// text goes in and out, so it is tested on every system.
namespace drivelink::update::debian {
struct Release
{
    const char *version, *codename;
};
// The supported Ubuntu release that an /etc/os-release describes, or nullptr.
const Release *releaseOf(std::string_view os_release);
const Release *releaseNamed(std::string_view version); // "24.04"
// The name of its packages in an index, with this program's architecture.
System systemOf(const Release &release);

// 0.3.3-main.5+g1234567 on 24.04 is 0.3.3~main.5+g1234567~ubuntu24.04, as tools/package_linux.py makes it.
std::string packageVersion(std::string_view version, const Release &release);
// The way back. Empty for a build that no channel has.
std::string appVersion(std::string_view package_version);

// drivelink, drivelink-<word>..., or ros-<distro>-drivelink[-<word>...].
bool isPackage(std::string_view name);
bool isRosPackage(std::string_view name);
struct Package
{
    std::string name, version, arch;
};
// What this command prints, without the packages that aren't installed or aren't ours.
std::vector<std::string> queryCommand();
std::vector<Package> parsePackages(std::string_view output);
// Ours among a Depends field.
std::vector<std::string> ownDepends(std::string_view depends);

// The files of a version for one system, by package name.
struct File
{
    std::string package;
    Download download;
};
std::vector<File> filesOf(const IndexVersion &version, const Release &release);
const File *findFile(const std::vector<File> &files, std::string_view package);

// DriveLink's apt source.
inline constexpr const char *kAptAddress = "https://drivelinkorg.github.io/drivelink_v2";
const char *keyringName(Channel channel);
struct SourceFile
{
    bool ours = false;              // nothing in it but DriveLink's source, so it can be replaced
    std::optional<Channel> channel; // the one that apt uses; none when it is switched off or there are two
};
SourceFile readSource(std::string_view text);
// Whether apt reads DriveLink's packages through another file with this name and text.
bool namesUs(std::string_view file_name, std::string_view text);
std::string sourceText(Channel channel, const Release &release, std::string_view address, std::string_view keyring);
// Keeps apt from one version, and from no other.
std::string blockText(std::string_view package_version);

// What the app sends through the helper's standard input, after the helper's line {"phase": "ready"}:
//   index <size>\n<bytes>   file <sha256> <size>\n<bytes> ...   end\n
struct Frame
{
    enum class Kind { Index, File, End } kind = Kind::End;
    protocol::Sha256Digest sha256{};
    uint64_t size = 0;
};
std::string frameLine(const Frame &frame);
std::optional<Frame> parseFrame(std::string_view line); // without its line end
inline constexpr size_t kMaxFrameLine = 128;
} // namespace drivelink::update::debian
