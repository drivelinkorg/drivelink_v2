#pragma once
#include "drivelink/protocol/sha256.hpp"
#include "drivelink/update/http.hpp"
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace drivelink::update {
// A lock that other threads and other programs (the app, the CLI, the agent) respect. The system
// releases it when its holder ends, in whatever way.
class FileLock
{
  public:
    // Makes the file if needed and waits for the lock. Throws UpdateError(Cancelled or Storage).
    FileLock(const std::filesystem::path &path, const CancelCheck &cancelled);
    ~FileLock();
    FileLock(const FileLock &) = delete;
    FileLock &operator=(const FileLock &) = delete;

  private:
    bool tryLock();
    void release();
#ifdef _WIN32
    void *m_file = nullptr;
#else
    int m_file = -1;
#endif
};

// Throws UpdateError(Storage).
void makeFolder(const std::filesystem::path &folder);
// Moves a file over another. Windows refuses while a virus scanner holds it, so this tries for a moment.
void replaceFile(const std::filesystem::path &from, const std::filesystem::path &to);
// The whole file, or nothing when there is none or it has more than `max_bytes`. Throws UpdateError(Storage) for one
// that is there but can't be read, also after trying for a moment: another program may hold it.
std::optional<std::string> readText(const std::filesystem::path &path, size_t max_bytes);
// Writes another file, flushes it to the disk and moves it over `path`: a reader sees the old or the new text, never a
// part, also after a power cut.
void writeText(const std::filesystem::path &path, std::string_view text);
// Its size and SHA-256 are right. False for a missing or unreadable file.
bool isFile(const std::filesystem::path &path, uint64_t size, const protocol::Sha256Digest &sha256,
            const CancelCheck &cancelled = {});
std::string shown(const std::filesystem::path &path); // as UTF-8, for a message
} // namespace drivelink::update
