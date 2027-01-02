#include "drivelink/update/backup.hpp"

#include <format>

#include "drivelink/config_yaml.hpp"
#include "drivelink/model.hpp"
#include "drivelink/update/error.hpp"
#include "files.hpp"

namespace drivelink::update {
namespace {

[[noreturn]] void refuse(const ConfigIssues &issues)
{
    std::string text = "the configuration of the device can't be saved";
    for (const auto &issue : issues) {
        text += "; " + issue.path + ": " + issue.message;
    }
    throw UpdateError(Code::Backup, text);
}

// What every file system takes.
std::string plain(std::string_view text)
{
    std::string name;
    for (const char c : text) {
        const bool kept = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '.' || c == '+' || c == '-';
        name += kept ? c : '_';
    }
    return name;
}
} // namespace

std::string readConfiguration(Client &client)
{
    const auto snapshot = DeviceModel(client).snapshotShared();
    const auto config = exportConfig(*snapshot, {.pending = true, .include_device_id = true});
    if (!config) {
        refuse(config.error());
    }
    auto yaml = emitConfigYaml(*config);
    if (!yaml) {
        refuse(yaml.error());
    }
    return std::move(*yaml);
}

std::filesystem::path backupPath(const std::filesystem::path &folder, const DeviceInfo &info, std::chrono::sys_seconds time)
{
    const auto id = hex(info.device_id);
    const auto stem = (info.name.empty() ? "" : plain(info.name) + "_") + id + "_" + plain(info.firmware_version) + "_" +
                      std::format("{:%Y%m%dT%H%M%SZ}", time);
    auto path = folder / (stem + ".yaml");
    std::error_code error;
    for (int i = 2; std::filesystem::exists(path, error); ++i) {
        path = folder / (stem + "_" + std::to_string(i) + ".yaml");
    }
    return path;
}

void writeBackup(const std::filesystem::path &path, const std::string &yaml)
{
    try {
        // The second one is the file that writeText() makes first.
        for (const auto &used : {path, std::filesystem::path(path) += ".new"}) {
            if (std::error_code error; std::filesystem::exists(used, error)) {
                throw UpdateError(Code::Backup, shown(used) + " is there already, and a backup never replaces a file");
            }
        }
        if (path.has_parent_path()) {
            makeFolder(path.parent_path());
        }
        writeText(path, yaml);
    } catch (const UpdateError &error) {
        if (error.code == Code::Backup) {
            throw;
        }
        throw UpdateError(Code::Backup, "the configuration can't be saved: " + std::string(error.what()));
    }
}
} // namespace drivelink::update
