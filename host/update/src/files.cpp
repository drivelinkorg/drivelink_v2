#include "files.hpp"

#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

#include <array>
#include <fstream>
#include <thread>

#include "drivelink/update/error.hpp"

namespace drivelink::update {
namespace fs = std::filesystem;
namespace {
constexpr auto kLockPoll = std::chrono::milliseconds(50);
constexpr int kTries = 20;

// Whether the file's content has reached the disk.
bool flushFile(const fs::path &path)
{
#ifdef _WIN32
    void *const file = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                   FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return false;
    }
    const bool good = FlushFileBuffers(file) != FALSE;
    CloseHandle(file);
#else
    const int file = ::open(path.c_str(), O_WRONLY | O_CLOEXEC);
    if (file < 0) {
        return false;
    }
    const bool good = ::fsync(file) == 0;
    ::close(file);
#endif
    return good;
}
} // namespace

#ifdef _WIN32
FileLock::FileLock(const fs::path &path, const CancelCheck &cancelled)
    : m_file(CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                         OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr))
{
    const bool opened = m_file != INVALID_HANDLE_VALUE;
#else
FileLock::FileLock(const fs::path &path, const CancelCheck &cancelled)
    : m_file(::open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600)) // whoever can open it can hold it
{
    const bool opened = m_file >= 0;
#endif
    if (!opened) {
        throw UpdateError(Code::Storage, "can't open " + shown(path));
    }
    try {
        while (!tryLock()) {
            if (cancelled && cancelled()) {
                throw UpdateError(Code::Cancelled, "cancelled");
            }
            std::this_thread::sleep_for(kLockPoll);
        }
    } catch (...) {
        release();
        throw;
    }
}

FileLock::~FileLock() { release(); }

void FileLock::release()
{
#ifdef _WIN32
    CloseHandle(m_file);
#else
    ::close(m_file);
#endif
}

bool FileLock::tryLock()
{
#ifdef _WIN32
    OVERLAPPED at{};
    return LockFileEx(m_file, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &at) != FALSE;
#else
    return ::flock(m_file, LOCK_EX | LOCK_NB) == 0;
#endif
}

std::string shown(const fs::path &path)
{
    const auto text = path.u8string();
    return {text.begin(), text.end()};
}

void makeFolder(const fs::path &folder)
{
    std::error_code error;
    fs::create_directories(folder, error);
    if (error || !fs::is_directory(folder, error)) {
        throw UpdateError(Code::Storage, "can't make the folder " + shown(folder));
    }
}

void replaceFile(const fs::path &from, const fs::path &to)
{
    std::error_code error;
    for (int i = 0; i < kTries; ++i) {
        fs::rename(from, to, error);
        if (!error) {
            return;
        }
        std::this_thread::sleep_for(kLockPoll);
    }
    throw UpdateError(Code::Storage, "can't write " + shown(to) + ": " + error.message());
}

std::optional<std::string> readText(const fs::path &path, size_t max_bytes)
{
    for (int i = 0; i < kTries; ++i) {
        std::error_code error;
        const auto status = fs::status(path, error);
        if (status.type() == fs::file_type::not_found) {
            return std::nullopt;
        }
        std::ifstream file(path, std::ios::binary | std::ios::ate);
        const auto size = file && fs::is_regular_file(status) ? static_cast<std::streamoff>(file.tellg()) : -1;
        if (size > static_cast<std::streamoff>(max_bytes)) {
            return std::nullopt;
        }
        if (size >= 0) {
            std::string text(static_cast<size_t>(size), '\0');
            file.seekg(0);
            if (file.read(text.data(), size)) {
                return text;
            }
        }
        std::this_thread::sleep_for(kLockPoll);
    }
    throw UpdateError(Code::Storage, "can't read " + shown(path));
}

void writeText(const fs::path &path, std::string_view text)
{
    auto next = path;
    next += ".new";
    std::ofstream file(next, std::ios::binary | std::ios::trunc);
    file.write(text.data(), static_cast<std::streamsize>(text.size()));
    file.close();
    if (!file || !flushFile(next)) {
        throw UpdateError(Code::Storage, "can't write " + shown(next));
    }
    replaceFile(next, path);
}

bool isFile(const fs::path &path, uint64_t size, const protocol::Sha256Digest &sha256, const CancelCheck &cancelled)
{
    std::error_code error;
    if (fs::file_size(path, error) != size || error) {
        return false;
    }
    std::ifstream file(path, std::ios::binary);
    protocol::Sha256 hash;
    std::array<char, 65536> buffer{};
    uint64_t done = 0;
    while (file.read(buffer.data(), buffer.size()), file.gcount() > 0) {
        const auto count = static_cast<size_t>(file.gcount());
        hash.update({reinterpret_cast<const uint8_t *>(buffer.data()), count});
        done += count;
        if (cancelled && cancelled()) {
            throw UpdateError(Code::Cancelled, "cancelled");
        }
    }
    return done == size && hash.final() == sha256;
}
} // namespace drivelink::update
