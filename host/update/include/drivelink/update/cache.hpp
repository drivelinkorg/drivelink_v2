#pragma once
#include "drivelink/update/http.hpp"
#include "drivelink/update/index.hpp"
#include <filesystem>
#include <functional>
#include <optional>
#include <vector>

// The downloaded files of a user, named by their SHA-256. Several programs can use one folder at once.
namespace drivelink::update {
struct Folders
{
    std::filesystem::path cache; // can be deleted at any time
    std::filesystem::path state; // what a reader remembers: without it an old index could pass as new
    std::filesystem::path backups; // configurations of devices; nothing removes them
};
// Windows: below %LOCALAPPDATA%\DriveLink. Linux: below drivelink in $XDG_CACHE_HOME, $XDG_STATE_HOME and
// $XDG_DATA_HOME, or in ~/.cache, ~/.local/state and ~/.local/share. Throws UpdateError(Storage) when the user has no such folder.
Folders userFolders();

struct CacheOptions
{
    uint64_t limit = uint64_t{1} << 30U; // bytes; the files used longest ago go first
    int attempts = 4;                    // for a download that is cut without getting further
    std::chrono::milliseconds pause{500}; // before the second attempt, then twice as long each time
    HttpOptions http;
    // Free bytes on the folder's disk; replaced by tests.
    std::function<uint64_t(const std::filesystem::path &)> free_space;
};
using DownloadProgress = std::function<void(uint64_t done, uint64_t size)>;

class Cache
{
  public:
    explicit Cache(std::filesystem::path folder, CacheOptions options = {});

    // The file, if it is here and its hash is right. A wrong one is removed.
    std::optional<std::filesystem::path> find(const Download &download, const CancelCheck &cancelled = {}) const;
    // The file, downloaded if needed. A cut download goes on where it stopped, also in a later call or
    // another program. The file appears under its name only when its size and hash are right.
    // Throws UpdateError: Address, Network, Server, TooLarge, WrongFile, Storage or Cancelled.
    std::filesystem::path fetch(const Download &download, const DownloadProgress &progress = {},
                                const CancelCheck &cancelled = {}) const;
    // The bytes of a fetched file, hashed as they are read: nobody can change them afterwards.
    std::vector<uint8_t> read(const Download &download) const;
    // Removes the files used longest ago until the folder is below the limit. fetch() does it too. A file used
    // within the last hour stays.
    void trim() const;

  private:
    std::filesystem::path pathOf(const Download &download) const;
    std::filesystem::path lockOf(const std::string &name) const;
    void load(const Download &download, const std::filesystem::path &part, const DownloadProgress &progress,
              const CancelCheck &cancelled) const;
    void needSpace(uint64_t bytes) const;

    std::filesystem::path m_folder;
    CacheOptions m_options;
};
} // namespace drivelink::update
