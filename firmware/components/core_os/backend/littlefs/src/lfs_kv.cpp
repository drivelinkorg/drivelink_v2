#include "lfs_kv.hpp"

#include <algorithm>
#include <cstring>

namespace core_os::littlefs {
namespace {

constexpr char kTemporary[] = "/pending";
constexpr char kHex[] = "0123456789abcdef";
using Encoded = std::array<char, 2 * kNameMax + 1>;
using Path = std::array<char, 4 * kNameMax + 3>;
static_assert(LFS_NAME_MAX == 2 * kNameMax);

/// A device address, which always fits: the store is 1 MiB.
constexpr uint32_t addressOf(lfs_block_t block, lfs_off_t off = 0)
{
    return static_cast<uint32_t>(block * kBlockSize + off);
}

bool encode(const char* name, Encoded& out)
{
    if (!name || !*name) {
        return false;
    }
    for (size_t i = 0; i <= kNameMax; ++i) {
        const auto b = static_cast<uint8_t>(name[i]);
        if (b == 0u) {
            out[2 * i] = 0;
            return true;
        }
        if (i == kNameMax) {
            return false;
        }
        out[2 * i] = kHex[b >> 4];
        out[2 * i + 1] = kHex[b & 15u];
    }
    return false;
}

bool decode(const char* name, Name& out)
{
    const size_t size = std::strlen(name);
    if (size == 0 || size > 2 * kNameMax || size % 2u != 0) {
        return false;
    }
    for (size_t i = 0; i < size / 2u; ++i) {
        const auto* hi = std::strchr(kHex, name[i * 2]);
        const auto* lo = std::strchr(kHex, name[i * 2 + 1]);
        if (!hi || !lo || (hi == kHex && lo == kHex)) {
            return false;
        }
        out[i] = static_cast<char>(16 * (hi - kHex) + (lo - kHex));
    }
    out[size / 2u] = 0;
    return true;
}

bool pathFor(const char* ns, const char* key, Encoded& dir, Path& path)
{
    Encoded filename{};
    if (!encode(ns, dir) || !encode(key, filename)) {
        return false;
    }
    auto* end = std::copy_n(dir.data(), std::strlen(dir.data()), path.data());
    *end++ = '/';
    std::copy_n(filename.data(), std::strlen(filename.data()) + 1, end);
    return true;
}

int closeDir(lfs_t& fs, lfs_dir_t& dir, int result)
{
    const auto closed = lfs_dir_close(&fs, &dir);
    return result < 0 ? result : closed;
}

bool isDotEntry(const lfs_info& info)
{
    return std::strcmp(info.name, ".") == 0 || std::strcmp(info.name, "..") == 0;
}

int statEntry(lfs_t& fs, const char* path, lfs_info& info, uint8_t type)
{
    const auto result = lfs_stat(&fs, path, &info);
    return result == 0 && info.type != type ? LFS_ERR_CORRUPT : result;
}

bool isKey(const lfs_info& info)
{
    Name key{};
    return info.type == LFS_TYPE_REG && decode(info.name, key);
}

// Pass each entry of the root directory to `visit(info)`, which returns 0 to
// go on, an error to stop with it, or 1 to stop with 1. The directory is
// closed; a close error wins over 0 and 1.
template <class Visit>
int visitRoot(lfs_t& fs, Visit&& visit)
{
    lfs_dir_t root{};
    int result = lfs_dir_open(&fs, &root, "/");
    if (result < 0) {
        return result;
    }
    lfs_info info{};
    while ((result = lfs_dir_read(&fs, &root, &info)) > 0) {
        result = visit(static_cast<const lfs_info&>(info));
        if (result != 0) {
            break;
        }
    }
    const auto closed = lfs_dir_close(&fs, &root);
    return result < 0 ? result : (closed < 0 ? closed : result);
}

// Returns 1 for a nonempty namespace, 0 for an empty one, or an error.
int scanNamespace(lfs_t& fs, const char* path)
{
    lfs_dir_t dir{};
    auto result = lfs_dir_open(&fs, &dir, path);
    if (result < 0) {
        return result;
    }
    lfs_info info{};
    bool has_keys = false;
    while ((result = lfs_dir_read(&fs, &dir, &info)) > 0) {
        if (!isDotEntry(info)) {
            if (!isKey(info)) {
                result = LFS_ERR_CORRUPT;
                break;
            }
            has_keys = true;
        }
    }
    const int closed = closeDir(fs, dir, result);
    return closed < 0 ? closed : static_cast<int>(has_keys);
}

}  // namespace

LfsKv::LfsKv(BlockDevice device) : m_device(device)
{
    m_config.context = this;
    m_config.read = read;
    m_config.prog = program;
    m_config.erase = erase;
    m_config.sync = [](const lfs_config*) { return 0; };
    m_config.read_size = 16;
    m_config.prog_size = 16;
    m_config.block_size = kBlockSize;
    m_config.block_count = kBlockCount;
    m_config.block_cycles = 500;
    m_config.cache_size = static_cast<lfs_size_t>(m_file.size());
    m_config.lookahead_size = static_cast<lfs_size_t>(m_lookahead.size());
    m_config.read_buffer = m_read.data();
    m_config.prog_buffer = m_program.data();
    m_config.lookahead_buffer = m_lookahead.data();
    m_config.name_max = 2 * kNameMax;
}

LfsKv::~LfsKv()
{
    if (m_mounted) {
        (void)lfs_unmount(&m_fs);
    }
}

int LfsKv::read(const lfs_config* c, lfs_block_t block, lfs_off_t off, void* data, lfs_size_t len)
{
    auto& self = *static_cast<LfsKv*>(c->context);
    if (self.m_io_failed) {
        return LFS_ERR_IO;
    }
    const int result = self.m_device.read(self.m_device.context, addressOf(block, off),
                                          {static_cast<uint8_t*>(data), len}, false);
    self.m_io_failed |= result < 0;
    return result;
}

int LfsKv::program(const lfs_config* c, lfs_block_t block, lfs_off_t off, const void* data, lfs_size_t len)
{
    auto& self = *static_cast<LfsKv*>(c->context);
    if (self.m_io_failed) {
        return LFS_ERR_IO;
    }
    auto& dev = self.m_device;
    const auto result = dev.program(dev.context, addressOf(block, off), {static_cast<const uint8_t*>(data), len});
    self.m_io_failed |= result < 0;
    return result;
}

int LfsKv::erase(const lfs_config* c, lfs_block_t block)
{
    auto& self = *static_cast<LfsKv*>(c->context);
    if (self.m_io_failed) {
        return LFS_ERR_IO;
    }
    const auto result = self.m_device.erase(self.m_device.context, addressOf(block));
    self.m_io_failed |= result < 0;
    return result;
}

int LfsKv::checkBlank()
{
    for (uint32_t offset = 0; offset < kBlockCount * kBlockSize; offset += static_cast<uint32_t>(m_read.size())) {
        if (m_device.read(m_device.context, offset, m_read, true) < 0 ||
            m_device.read(m_device.context, offset, m_program, false) < 0 ||
            m_read != m_program) {
            return LFS_ERR_IO;
        }
        if (!std::all_of(m_read.begin(), m_read.end(), [](uint8_t byte) { return byte == 0xff; })) {
            return LFS_ERR_CORRUPT;
        }
    }
    return m_device.verify_blank_device ? m_device.verify_blank_device(m_device.context) : 0;
}

int LfsKv::findEmptyNamespace(Name& empty)
{
    return visitRoot(m_fs, [&](const lfs_info& info) {
        Name decoded{};
        if (info.type != LFS_TYPE_DIR || !decode(info.name, decoded)) {
            return 0;
        }
        lfs_dir_t dir{};
        auto result = lfs_dir_open(&m_fs, &dir, info.name);
        if (result < 0) {
            return result;
        }
        // The names "." and ".." are synthetic. Any other entry keeps it alive.
        lfs_info member{};
        do {
            result = lfs_dir_read(&m_fs, &dir, &member);
        } while (result > 0 && isDotEntry(member));
        const auto close = closeDir(m_fs, dir, result);
        if (close < 0) {
            return close;
        }
        if (result == 0) {
            empty = decoded;
            return 1;
        }
        return 0;
    });
}

int LfsKv::prepareMutation()
{
    if (!m_cleanup_pending) {
        return 0;
    }
    // Run littlefs recovery and remove staging data only on an explicit
    // mutation. A read-only mount of existing media must not change it.
    lfs_info staging{};
    const auto found_staging = statEntry(m_fs, kTemporary, staging, LFS_TYPE_REG);
    if (found_staging < 0 && found_staging != LFS_ERR_NOENT) {
        return found_staging;
    }
    const auto removed = lfs_remove(&m_fs, kTemporary);
    if (removed < 0 && removed != LFS_ERR_NOENT) {
        return removed;
    }
    for (size_t i = 0; i < kBlockCount; ++i) {
        Name empty{};
        const auto found = findEmptyNamespace(empty);
        if (found <= 0) {
            m_cleanup_pending = found < 0;
            return found;
        }
        Encoded path{};
        if (!encode(empty.data(), path)) {
            return LFS_ERR_CORRUPT;
        }
        const auto result = lfs_remove(&m_fs, path.data());
        if (result < 0) {
            return result;
        }
    }
    return LFS_ERR_CORRUPT;
}

InitResult LfsKv::init(bool allow_format)
{
    if (usable()) {
        return {};
    }
    if (m_mounted) {
        const auto result = remount();
        return {result, result, false};
    }
    m_io_failed = false;
    m_cleanup_pending = true;
    const int first = lfs_mount(&m_fs, &m_config);
    m_mounted = first == 0;
    if (m_io_failed) {
        return {LFS_ERR_IO, first, false};
    }
    if (first != LFS_ERR_CORRUPT || !allow_format) {
        return {first, first, false};
    }
    const int blank = checkBlank();
    if (blank < 0) {
        return {blank, first, false};
    }
    const int formatted = lfs_format(&m_fs, &m_config);
    if (formatted < 0 || m_io_failed) {
        return {m_io_failed ? LFS_ERR_IO : formatted, first, false};
    }
    const int mounted = lfs_mount(&m_fs, &m_config);
    m_mounted = mounted == 0;
    const int error = m_io_failed ? LFS_ERR_IO : mounted;
    return {error, first, error == 0};
}

int LfsKv::remount()
{
    if (m_mounted) {
        const auto unmounted = lfs_unmount(&m_fs);
        m_mounted = false;
        if (unmounted < 0) {
            return unmounted;
        }
    }
    return init(false).error;
}

int LfsKv::get(const char* ns, const char* key, void* buf, size_t& len)
{
    if (!usable()) {
        return LFS_ERR_IO;
    }
    Encoded dir{};
    Path path{};
    if (!pathFor(ns, key, dir, path)) {
        return LFS_ERR_INVAL;
    }
    lfs_info info{};
    const auto found = statEntry(m_fs, path.data(), info, LFS_TYPE_REG);
    if (found < 0) {
        return found;
    }
    if (!buf) {
        len = info.size;
        return 0;
    }
    if (len < info.size) {
        return LFS_ERR_INVAL;
    }
    lfs_file_t file{};
    lfs_file_config cfg{};
    cfg.buffer = m_file.data();
    const int opened = lfs_file_opencfg(&m_fs, &file, path.data(), LFS_O_RDONLY, &cfg);
    if (opened < 0) {
        return opened;
    }
    const auto got = lfs_file_read(&m_fs, &file, buf, info.size);
    const auto closed = lfs_file_close(&m_fs, &file);
    if (got < 0 || closed < 0 || static_cast<uint32_t>(got) != info.size) {
        return got < 0 ? got : (closed < 0 ? closed : LFS_ERR_IO);
    }
    len = info.size;
    return 0;
}

int LfsKv::set(const char* ns, const char* key, const void* data, size_t len)
{
    if (!usable()) {
        return LFS_ERR_IO;
    }
    Encoded dir{};
    Path path{};
    if (!pathFor(ns, key, dir, path) || (len > 0 && !data) || len > LFS_FILE_MAX) {
        return LFS_ERR_INVAL;
    }
    lfs_info info{};
    const auto existing = statEntry(m_fs, path.data(), info, LFS_TYPE_REG);
    if (existing < 0 && existing != LFS_ERR_NOENT) {
        return existing;
    }
    if (const auto prepared = prepareMutation(); prepared < 0) {
        return prepared;
    }
    // If this transaction fails, the next mutation reclaims its staging
    // file and any empty namespace directory.
    m_cleanup_pending = true;
    const auto created = lfs_mkdir(&m_fs, dir.data());
    if (created < 0 && created != LFS_ERR_EXIST) {
        return created;
    }
    lfs_file_t file{};
    lfs_file_config cfg{};
    cfg.buffer = m_file.data();
    const auto opened = lfs_file_opencfg(&m_fs, &file, kTemporary, LFS_O_WRONLY | LFS_O_CREAT | LFS_O_TRUNC, &cfg);
    if (opened < 0) {
        return opened;
    }
    const auto written = len == 0 ? 0 : lfs_file_write(&m_fs, &file, data, static_cast<lfs_size_t>(len));
    const auto closed = lfs_file_close(&m_fs, &file);
    if (written < 0 || closed < 0 || static_cast<size_t>(written) != len) {
        return written < 0 ? written : (closed < 0 ? closed : LFS_ERR_IO);
    }
    const auto renamed = lfs_rename(&m_fs, kTemporary, path.data());
    m_cleanup_pending = renamed < 0;
    return renamed;
}

int LfsKv::eraseNamespace(const char* ns)
{
    if (!usable()) {
        return LFS_ERR_IO;
    }
    Encoded dir{};
    if (!encode(ns, dir)) {
        return LFS_ERR_INVAL;
    }
    // Validate the whole namespace before changing anything. A foreign entry
    // late in the directory must not leave earlier keys deleted.
    auto status = scanNamespace(m_fs, dir.data());
    if (status == LFS_ERR_NOENT) {
        return 0;
    }
    if (status < 0) {
        return status;
    }
    if (const auto prepared = prepareMutation(); prepared < 0) {
        return prepared;
    }
    m_cleanup_pending = true;
    for (;;) {
        lfs_dir_t handle{};
        status = lfs_dir_open(&m_fs, &handle, dir.data());
        if (status == LFS_ERR_NOENT) {
            m_cleanup_pending = false;
            return 0;
        }
        if (status < 0) {
            return status;
        }
        lfs_info info{};
        do {
            status = lfs_dir_read(&m_fs, &handle, &info);
        } while (status > 0 && isDotEntry(info));
        if (status > 0 && !isKey(info)) {
            status = LFS_ERR_CORRUPT;
        }
        const auto closed = closeDir(m_fs, handle, status);
        if (closed < 0) {
            return closed;
        }
        if (status == 0) {
            const auto removed = lfs_remove(&m_fs, dir.data());
            m_cleanup_pending = removed < 0;
            return removed;
        }
        Path path{};
        const auto length = std::strlen(info.name);
        auto* end = std::copy_n(dir.data(), std::strlen(dir.data()), path.data());
        *end++ = '/';
        std::copy_n(info.name, length + 1, end);
        status = lfs_remove(&m_fs, path.data());
        if (status < 0) {
            return status;
        }
    }
}

int LfsKv::snapshot(Names& names)
{
    names.count = 0;
    if (!usable()) {
        return LFS_ERR_IO;
    }
    return visitRoot(m_fs, [&](const lfs_info& info) {
        Name name{};
        if (!decode(info.name, name)) {
            return 0;
        }
        if (info.type != LFS_TYPE_DIR) {
            return static_cast<int>(LFS_ERR_CORRUPT);
        }
        const int scanned = scanNamespace(m_fs, info.name);
        if (scanned <= 0) {
            return scanned; // an error, or an empty namespace
        }
        if (names.count == names.entries.size()) {
            return static_cast<int>(LFS_ERR_NOSPC);
        }
        names.entries[names.count++] = name;
        return 0;
    });
}

}  // namespace core_os::littlefs
