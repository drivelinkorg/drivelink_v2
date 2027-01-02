#include "drivelink/update/cache.hpp"

#ifdef _WIN32
#include <windows.h>

#include <shlobj.h>
#endif

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <thread>

#include "drivelink/client.hpp"
#include "drivelink/update/error.hpp"
#include "files.hpp"

namespace drivelink::update {
namespace fs = std::filesystem;
namespace {

constexpr auto kInUse = std::chrono::hours(1);
constexpr uint64_t kMegabyte = uint64_t{1024} * 1024;
constexpr uint64_t kSpareBytes = 16 * kMegabyte; // left free on the disk

#ifndef _WIN32
// An XDG folder: the variable if it is an absolute path, as the specification wants, or one below $HOME.
fs::path xdgFolder(const char *variable, const char *below_home)
{
    const char *const given = std::getenv(variable);
    if (given && fs::path(given).is_absolute()) {
        return given;
    }
    const char *const home = std::getenv("HOME");
    if (!home || !fs::path(home).is_absolute()) {
        throw UpdateError(Code::Storage, std::string("there is no home folder: set HOME or ") + variable);
    }
    return fs::path(home) / below_home;
}
#endif

void touch(const fs::path &path)
{
    std::error_code ignored; // only the order in which files are removed depends on it
    fs::last_write_time(path, fs::file_time_type::clock::now(), ignored);
}

uint64_t sizeOf(const fs::path &path)
{
    std::error_code error;
    const auto size = fs::file_size(path, error);
    return error ? 0 : size;
}

void pause(std::chrono::milliseconds time, const CancelCheck &cancelled)
{
    const auto end = std::chrono::steady_clock::now() + time;
    while (std::chrono::steady_clock::now() < end) {
        if (cancelled && cancelled()) {
            throw UpdateError(Code::Cancelled, "cancelled");
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
}

// Worth another try: the connection, or a server that is busy.
bool mayPass(const UpdateError &error)
{
    return error.code == Code::Network || (error.code == Code::Server && (error.http_status >= 500 || error.http_status == 429));
}

} // namespace

Folders userFolders()
{
#ifdef _WIN32
    wchar_t *found = nullptr;
    const auto result = SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &found);
    const fs::path local = result == S_OK ? fs::path(found) : fs::path();
    CoTaskMemFree(found);
    if (local.empty()) {
        throw UpdateError(Code::Storage, "Windows names no folder for local application data");
    }
    const auto folder = local / "DriveLink";
    return {folder / "update" / "cache", folder / "update" / "state", folder / "backups"};
#else
    return {xdgFolder("XDG_CACHE_HOME", ".cache") / "drivelink" / "update",
            xdgFolder("XDG_STATE_HOME", ".local/state") / "drivelink" / "update",
            xdgFolder("XDG_DATA_HOME", ".local/share") / "drivelink" / "backups"};
#endif
}

Cache::Cache(fs::path folder, CacheOptions options) : m_folder(std::move(folder)), m_options(std::move(options))
{
    if (!m_options.free_space) {
        m_options.free_space = [](const fs::path &path) {
            std::error_code error;
            const auto space = fs::space(path, error);
            return error ? UINT64_MAX : uint64_t{space.available};
        };
    }
}

// Files are found by their hash, whatever they are called. A setup keeps its .exe: without it, Inno Setup can't start it
// again as administrator.
fs::path Cache::pathOf(const Download &download) const
{
    return m_folder / (hex(download.sha256) + (download.name.ends_with(".exe") ? ".exe" : ""));
}

// One of 256 lock files, so that they don't pile up. Two files that share one wait for each other.
fs::path Cache::lockOf(const std::string &name) const
{
    const auto folder = m_folder / "locks";
    makeFolder(folder);
    return folder / name.substr(0, 2);
}

std::optional<fs::path> Cache::find(const Download &download, const CancelCheck &cancelled) const
{
    auto path = pathOf(download);
    std::error_code error;
    if (!fs::exists(path, error)) {
        return std::nullopt;
    }
    if (!isFile(path, download.size, download.sha256, cancelled)) {
        fs::remove(path, error);
        return std::nullopt;
    }
    touch(path);
    return path;
}

void Cache::needSpace(uint64_t bytes) const
{
    if (m_options.free_space(m_folder) < bytes + kSpareBytes) {
        throw UpdateError(Code::Storage, "the disk of " + shown(m_folder) + " is full: the download needs " +
                                             std::to_string((bytes + kSpareBytes) / kMegabyte) + " MB");
    }
}

// Brings `part` to the download's size, from where it stands.
void Cache::load(const Download &download, const fs::path &part, const DownloadProgress &progress,
                 const CancelCheck &cancelled) const
{
    std::error_code ignored;
    auto wait = m_options.pause;
    for (int attempt = 1;;) {
        const auto before = sizeOf(part);
        if (before == download.size) {
            return;
        }
        if (before > download.size) {
            fs::resize_file(part, 0, ignored);
            if (ignored) {
                throw UpdateError(Code::Storage, "can't write " + shown(part));
            }
            continue;
        }
        needSpace(download.size - before);
        std::ofstream file;
        uint64_t done = before;
        const HttpSink sink{[&](uint64_t offset) {
                                file.open(part, std::ios::binary | (offset == 0 ? std::ios::trunc : std::ios::app));
                                done = offset;
                            },
                            [&](std::span<const uint8_t> bytes) {
                                file.write(reinterpret_cast<const char *>(bytes.data()),
                                           static_cast<std::streamsize>(bytes.size()));
                                if (!file) {
                                    throw UpdateError(Code::Storage, "can't write " + shown(part) + ": is the disk full?");
                                }
                                done += bytes.size();
                                if (progress) {
                                    progress(done, download.size);
                                }
                            }};
        try {
            httpGet({download.url, before, download.size}, sink, m_options.http, cancelled);
            file.close();
            if (!file || sizeOf(part) != done) {
                throw UpdateError(Code::Storage, "can't write " + shown(part) + ": is the disk full?");
            }
            if (done != download.size) {
                fs::remove(part, ignored);
                throw UpdateError(Code::WrongFile, download.name + " has " + std::to_string(done) +
                                                       " bytes on the server, and the index says " +
                                                       std::to_string(download.size));
            }
            return;
        } catch (const UpdateError &error) {
            file.close();
            if (!mayPass(error)) {
                throw;
            }
            if (sizeOf(part) > before) {
                attempt = 1; // it got further, so the connection isn't dead
                wait = m_options.pause;
            } else if (++attempt > m_options.attempts) {
                throw;
            }
        }
        pause(wait, cancelled);
        wait *= 2;
    }
}

fs::path Cache::fetch(const Download &download, const DownloadProgress &progress, const CancelCheck &cancelled) const
{
    makeFolder(m_folder);
    const auto path = pathOf(download);
    {
        // Another program may be loading the same file: then this waits, and finds it.
        const FileLock lock(lockOf(hex(download.sha256)), cancelled);
        if (auto found = find(download, cancelled)) {
            return *found;
        }
        auto part = path;
        part += ".part";
        const bool resumed = sizeOf(part) != 0;
        load(download, part, progress, cancelled);
        if (!isFile(part, download.size, download.sha256, cancelled)) {
            std::error_code ignored;
            fs::remove(part, ignored);
            if (resumed) {
                load(download, part, progress, cancelled); // what was there from before may be the wrong half
            }
            if (!resumed || !isFile(part, download.size, download.sha256, cancelled)) {
                fs::remove(part, ignored);
                throw UpdateError(Code::WrongFile, download.name + " isn't the file that the index names");
            }
        }
        replaceFile(part, path);
        touch(path);
    }
    trim();
    return path;
}

std::vector<uint8_t> Cache::read(const Download &download) const
{
    const auto path = pathOf(download);
    auto text = readText(path, download.size);
    std::vector<uint8_t> bytes;
    if (text) {
        bytes.assign(text->begin(), text->end());
    }
    if (bytes.size() != download.size || protocol::sha256(bytes) != download.sha256) {
        throw UpdateError(Code::WrongFile, download.name + " isn't in the cache: download it again");
    }
    touch(path);
    return bytes;
}

void Cache::trim() const
{
    struct File
    {
        fs::path path;
        uint64_t size;
        fs::file_time_type used;
    };
    std::vector<File> files;
    uint64_t total = 0;
    std::error_code error;
    for (const auto &entry : fs::directory_iterator(m_folder, error)) {
        std::error_code gone; // another program may be removing files too
        if (!entry.is_regular_file(gone)) {
            continue;
        }
        File file{entry.path(), entry.file_size(gone), entry.last_write_time(gone)};
        if (!gone) {
            total += file.size;
            files.push_back(std::move(file));
        }
    }
    std::ranges::sort(files, {}, &File::used);
    const auto now = fs::file_time_type::clock::now();
    for (const auto &file : files) {
        if (total <= m_options.limit || now - file.used < kInUse) {
            return;
        }
        if (fs::remove(file.path, error)) {
            total -= file.size;
        }
    }
}
} // namespace drivelink::update
