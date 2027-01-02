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
constexpr int kReplaceTries = 20;
} // namespace

#ifdef _WIN32
FileLock::FileLock(const fs::path &path, const CancelCheck &cancelled)
    : m_file(CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                         OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr))
{
    const bool opened = m_file != INVALID_HANDLE_VALUE;
#else
FileLock::FileLock(const fs::path &path, const CancelCheck &cancelled)
    : m_file(::open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0644))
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
    for (int i = 0; i < kReplaceTries; ++i) {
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
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    const auto size = file ? static_cast<std::streamoff>(file.tellg()) : -1;
    if (size < 0 || size > static_cast<std::streamoff>(max_bytes)) {
        return std::nullopt;
    }
    std::string text(static_cast<size_t>(size), '\0');
    file.seekg(0);
    return file.read(text.data(), size) ? std::optional(std::move(text)) : std::nullopt;
}

void writeText(const fs::path &path, std::string_view text)
{
    auto next = path;
    next += ".new";
    std::ofstream file(next, std::ios::binary | std::ios::trunc);
    file.write(text.data(), static_cast<std::streamsize>(text.size()));
    file.close();
    if (!file) {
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
