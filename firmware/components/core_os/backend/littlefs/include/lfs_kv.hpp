#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "lfs.h"

namespace core_os::littlefs {

inline constexpr size_t kNameMax = 15;
inline constexpr size_t kBlockSize = 4096;
inline constexpr size_t kBlockCount = 256;
using Name = std::array<char, kNameMax + 1>;
struct Names {
    // Each on-disk directory uses a metadata pair, including the root.
    std::array<Name, kBlockCount / 2> entries{};
    size_t count = 0;
};

struct BlockDevice {
    void* context;
    int (*read)(void*, uint32_t, std::span<uint8_t>, bool single);
    int (*program)(void*, uint32_t, std::span<const uint8_t>);
    int (*erase)(void*, uint32_t);
    int (*verify_blank_device)(void*) = nullptr;
};

struct [[nodiscard]] InitResult {
    int error;
    int first_error;
    bool erased;
};

/// The owner serializes filesystem operations and invokes snapshot callbacks
/// after releasing its lock.
class LfsKv {
public:
    explicit LfsKv(BlockDevice device);
    ~LfsKv();
    LfsKv(const LfsKv&) = delete;
    LfsKv& operator=(const LfsKv&) = delete;

    InitResult init(bool allow_format = true);
    int remount();
    bool usable() const { return m_mounted && !m_io_failed; }
    int get(const char* ns, const char* key, void* buf, size_t& len);
    int set(const char* ns, const char* key, const void* data, size_t len);
    int eraseNamespace(const char* ns);
    int snapshot(Names& names);

private:
    static int read(const lfs_config*, lfs_block_t, lfs_off_t, void*, lfs_size_t);
    static int program(const lfs_config*, lfs_block_t, lfs_off_t, const void*, lfs_size_t);
    static int erase(const lfs_config*, lfs_block_t);
    int checkBlank();
    int findEmptyNamespace(Name& encoded);
    int prepareMutation();

    BlockDevice m_device;
    lfs_t m_fs{};
    lfs_config m_config{};
    std::array<uint8_t, 256> m_read{};
    std::array<uint8_t, 256> m_program{};
    std::array<uint8_t, 256> m_file{};
    std::array<uint8_t, 32> m_lookahead{};
    bool m_mounted = false;
    bool m_io_failed = false;
    bool m_cleanup_pending = true;
};

}  // namespace core_os::littlefs
