#include "lfs_kv.hpp"

#include <algorithm>
#include <cstring>

namespace core_os::littlefs {
namespace {

constexpr char kTemporary[] = "/pending";
constexpr char kHex[] = "0123456789abcdef";
using Encoded = std::array<char, 2 * kNameMax + 1>;
using Path = std::array<char, 4 * kNameMax + 3>;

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
    m_config.cache_size = m_file.size();
    m_config.lookahead_size = m_lookahead.size();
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
    const int result = self.m_device.read(self.m_device.context, block * kBlockSize + off,
                                          {static_cast<uint8_t*>(data), len}, false);
    self.m_read_failed |= result < 0;
    return result;
}

int LfsKv::program(const lfs_config* c, lfs_block_t block, lfs_off_t off, const void* data, lfs_size_t len)
{
    auto& dev = static_cast<LfsKv*>(c->context)->m_device;
    return dev.program(dev.context, block * kBlockSize + off, {static_cast<const uint8_t*>(data), len});
}

int LfsKv::erase(const lfs_config* c, lfs_block_t block)
{
    auto& dev = static_cast<LfsKv*>(c->context)->m_device;
    return dev.erase(dev.context, block * kBlockSize);
}

int LfsKv::checkBlank()
{
    for (uint32_t offset = 0; offset < kBlockCount * kBlockSize; offset += m_read.size()) {
        if (m_device.read(m_device.context, offset, m_read, true) < 0 ||
            m_device.read(m_device.context, offset, m_program, false) < 0 ||
            m_read != m_program) {
            return LFS_ERR_IO;
        }
        if (!std::all_of(m_read.begin(), m_read.end(), [](uint8_t byte) { return byte == 0xff; })) {
            return LFS_ERR_CORRUPT;
        }
    }
    return 0;
}

int LfsKv::finishMount()
{
    m_mounted = true;
    const auto cleanup = lfs_remove(&m_fs, kTemporary);
    if (cleanup < 0 && cleanup != LFS_ERR_NOENT) {
        (void)lfs_unmount(&m_fs);
        m_mounted = false;
        return cleanup;
    }
    return 0;
}

InitResult LfsKv::init()
{
    if (m_mounted) {
        return {};
    }
    m_read_failed = false;
    // Separate mount and cleanup so a cleanup error cannot trigger format.
    const int first = lfs_mount(&m_fs, &m_config);
    if (first == 0) {
        const int error = finishMount();
        return {error, error, false};
    }
    if (first != LFS_ERR_CORRUPT || m_read_failed) {
        return {m_read_failed ? LFS_ERR_IO : first, first, false};
    }
    const int blank = checkBlank();
    if (blank < 0) {
        return {blank, first, false};
    }
    const int formatted = lfs_format(&m_fs, &m_config);
    if (formatted < 0) {
        return {formatted, first, false};
    }
    const int mounted = lfs_mount(&m_fs, &m_config);
    const int error = mounted == 0 ? finishMount() : mounted;
    return {error, first, error == 0};
}

int LfsKv::remount()
{
    if (!m_mounted) {
        return LFS_ERR_IO;
    }
    const auto unmounted = lfs_unmount(&m_fs);
    m_mounted = false;
    if (unmounted < 0) {
        return unmounted;
    }
    const auto mounted = lfs_mount(&m_fs, &m_config);
    return mounted == 0 ? finishMount() : mounted;
}

int LfsKv::get(const char* ns, const char* key, void* buf, size_t& len)
{
    if (!m_mounted) {
        return LFS_ERR_IO;
    }
    Encoded dir{};
    Path path{};
    if (!pathFor(ns, key, dir, path)) {
        return LFS_ERR_INVAL;
    }
    lfs_info info{};
    const auto found = lfs_stat(&m_fs, path.data(), &info);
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
    if (!m_mounted) {
        return LFS_ERR_IO;
    }
    Encoded dir{};
    Path path{};
    if (!pathFor(ns, key, dir, path) || (len > 0 && !data) || len > LFS_FILE_MAX) {
        return LFS_ERR_INVAL;
    }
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
    return lfs_rename(&m_fs, kTemporary, path.data());
}

int LfsKv::eraseNamespace(const char* ns)
{
    if (!m_mounted) {
        return LFS_ERR_IO;
    }
    Encoded dir{};
    if (!encode(ns, dir)) {
        return LFS_ERR_INVAL;
    }
    for (;;) {
        lfs_dir_t handle{};
        auto status = lfs_dir_open(&m_fs, &handle, dir.data());
        if (status == LFS_ERR_NOENT) {
            return 0;
        }
        if (status < 0) {
            return status;
        }
        lfs_info info{};
        do {
            status = lfs_dir_read(&m_fs, &handle, &info);
        } while (status > 0 && info.type != LFS_TYPE_REG);
        const auto closed = closeDir(m_fs, handle, status);
        if (closed < 0) {
            return closed;
        }
        if (status == 0) {
            return lfs_remove(&m_fs, dir.data());
        }
        Path path{};
        const auto length = std::strlen(info.name);
        if (length > 2 * kNameMax) {
            return LFS_ERR_CORRUPT;
        }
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
    if (!m_mounted) {
        return LFS_ERR_IO;
    }
    lfs_dir_t root{};
    int result = lfs_dir_open(&m_fs, &root, "/");
    if (result < 0) {
        return result;
    }
    lfs_info info{};
    while ((result = lfs_dir_read(&m_fs, &root, &info)) > 0) {
        Name name{};
        if (info.type != LFS_TYPE_DIR || !decode(info.name, name)) {
            continue;
        }
        lfs_dir_t dir{};
        result = lfs_dir_open(&m_fs, &dir, info.name);
        if (result < 0) {
            break;
        }
        do {
            result = lfs_dir_read(&m_fs, &dir, &info);
        } while (result > 0 && info.type != LFS_TYPE_REG);
        const auto closed = closeDir(m_fs, dir, result);
        if (closed < 0) {
            result = closed;
            break;
        }
        if (result > 0) {
            if (names.count == names.entries.size()) {
                result = LFS_ERR_NOSPC;
                break;
            }
            names.entries[names.count++] = name;
        }
    }
    return closeDir(m_fs, root, result);
}

}  // namespace core_os::littlefs
