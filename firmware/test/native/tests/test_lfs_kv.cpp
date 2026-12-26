#include "doctest.h"
#include "lfs_kv.hpp"

#include <algorithm>
#include <array>
#include <string>
#include <vector>

namespace {

using namespace core_os::littlefs;

struct RamNor {
    std::vector<uint8_t> bytes = std::vector<uint8_t>(kBlockSize * kBlockCount, 0xffu);
    size_t mutations = 0;
    size_t erases = 0;
    size_t cut = 0;
    bool partial = false;
    bool offline = false;
    bool broken_quad = false;
    bool fail_read_once = false;
    bool fail_blank_verify = false;

    size_t apply(size_t bytes_to_write) {
        ++mutations;
        if (cut == mutations) {
            offline = true;
            return partial ? bytes_to_write / 2 : bytes_to_write;
        }
        return bytes_to_write;
    }

    BlockDevice device() {
        return {
            this,
            [](void* ctx, uint32_t offset, std::span<uint8_t> dst, bool single) -> int {
                auto& nor = *static_cast<RamNor*>(ctx);
                if (nor.offline) {
                    return LFS_ERR_IO;
                }
                if (nor.fail_read_once) {
                    nor.fail_read_once = false;
                    std::copy_n(nor.bytes.begin() + offset, dst.size() / 2, dst.begin());
                    return LFS_ERR_IO;
                }
                std::copy_n(nor.bytes.begin() + offset, dst.size(), dst.begin());
                if (nor.broken_quad && !single) {
                    dst[0] ^= 0x80u;
                }
                return 0;
            },
            [](void* ctx, uint32_t offset, std::span<const uint8_t> src) -> int {
                auto& nor = *static_cast<RamNor*>(ctx);
                while (!src.empty() && !nor.offline) {
                    const size_t count = std::min(src.size(), size_t{256} - offset % 256);
                    const auto target = nor.bytes.begin() + offset;
                    const auto chunk = src.first(count);
                    if (!std::equal(chunk.begin(), chunk.end(), target)) {
                        if (!std::all_of(target, target + count, [](uint8_t b) { return b == 0xff; })) {
                            return LFS_ERR_IO;
                        }
                        const size_t applied = nor.apply(count);
                        std::copy_n(src.begin(), applied, target);
                    }
                    offset += static_cast<uint32_t>(count);
                    src = src.subspan(count);
                }
                return nor.offline ? LFS_ERR_IO : 0;
            },
            [](void* ctx, uint32_t offset) -> int {
                auto& nor = *static_cast<RamNor*>(ctx);
                if (nor.offline) {
                    return LFS_ERR_IO;
                }
                ++nor.erases;
                std::fill_n(nor.bytes.begin() + offset, nor.apply(kBlockSize), 0xffu);
                return nor.offline ? LFS_ERR_IO : 0;
            },
            [](void* ctx) -> int {
                return static_cast<RamNor*>(ctx)->fail_blank_verify ? LFS_ERR_IO : 0;
            },
        };
    }
};

}  // namespace

TEST_CASE("littlefs KV formats only independently verified blank media")
{
    RamNor nor;
    nor.offline = true;
    { LfsKv kv(nor.device()); CHECK(kv.init().error == LFS_ERR_IO); }
    nor.offline = false;
    nor.broken_quad = true;
    { LfsKv kv(nor.device()); CHECK(kv.init().error == LFS_ERR_IO); }
    nor.broken_quad = false;
    nor.bytes.back() = 0;
    { LfsKv kv(nor.device()); CHECK(kv.init().error == LFS_ERR_CORRUPT); }
    CHECK(nor.mutations == 0);
    nor.bytes.back() = 0xff;
    nor.fail_blank_verify = true;
    { LfsKv kv(nor.device()); CHECK(kv.init().error == LFS_ERR_IO); }
    CHECK(nor.mutations == 0);
    nor.fail_blank_verify = false;
    {
        LfsKv kv(nor.device());
        const auto init = kv.init();
        CHECK(init.error == 0);
        CHECK(init.first_error == LFS_ERR_CORRUPT);
        CHECK(init.erased);
    }
    { LfsKv kv(nor.device()); CHECK_FALSE(kv.init().erased); }
}

TEST_CASE("littlefs KV reports a failed format and preserves a full filesystem")
{
    RamNor nor;
    nor.cut = 1;
    nor.partial = true;
    {
        LfsKv kv(nor.device());
        const auto failed = kv.init();
        CHECK(failed.error == LFS_ERR_IO);
        CHECK(failed.first_error == LFS_ERR_CORRUPT);
        CHECK_FALSE(failed.erased);
    }
    nor = {};
    LfsKv kv(nor.device());
    REQUIRE(kv.init().error == 0);
    const uint8_t sentinel = 0x51;
    REQUIRE(kv.set("keep", "fixed", &sentinel, 1) == 0);
    const std::vector<uint8_t> huge(kBlockSize * kBlockCount, 0x59);
    CHECK(kv.set("too_big", "file", huge.data(), huge.size()) == LFS_ERR_NOSPC);
    uint8_t actual = 0;
    size_t size = 1;
    CHECK(kv.get("keep", "fixed", &actual, size) == 0);
    CHECK(actual == sentinel);
}

TEST_CASE("littlefs KV stores blobs and encodes names without path aliases")
{
    RamNor nor;
    LfsKv kv(nor.device());
    REQUIRE(kv.init().error == 0);
    std::vector<uint8_t> blob(8192, 0x69);
    CHECK(kv.set("", "k", blob.data(), blob.size()) == LFS_ERR_INVAL);
    CHECK(kv.set("1234567890123456", "k", blob.data(), blob.size()) == LFS_ERR_INVAL);
    REQUIRE(kv.set("../a/b", ".", blob.data(), blob.size()) == 0);
    REQUIRE(kv.set("pending", "zero", nullptr, 0) == 0);
    size_t size = 0;
    REQUIRE(kv.get("../a/b", ".", nullptr, size) == 0);
    CHECK(size == blob.size());
    uint8_t untouched = 42;
    size = 1;
    CHECK(kv.get("../a/b", ".", &untouched, size) == LFS_ERR_INVAL);
    CHECK(untouched == 42);
    std::vector<uint8_t> actual(blob.size());
    size = actual.size();
    REQUIRE(kv.get("../a/b", ".", actual.data(), size) == 0);
    CHECK(actual == blob);
    Names names;
    REQUIRE(kv.snapshot(names) == 0);
    REQUIRE(names.count == 2);
    for (size_t i = 0; i < names.count; ++i) {
        CHECK(kv.eraseNamespace(names.entries[i].data()) == 0);
    }
    REQUIRE(kv.snapshot(names) == 0);
    CHECK(names.count == 0);
}

TEST_CASE("littlefs KV rejects malformed entry types before mutating the filesystem")
{
    bool bad_staging = false;
    SUBCASE("A directory at a key path") {}
    SUBCASE("A directory at the staging path") { bad_staging = true; }

    RamNor nor;
    const uint8_t value = 0x69;
    {
        LfsKv kv(nor.device());
        REQUIRE(kv.init().error == 0);
        REQUIRE(kv.set("ns", "a", &value, 1) == 0);
        REQUIRE(kv.set("ns", "zero", nullptr, 0) == 0);
    }
    {
        // Create checksummed littlefs metadata outside the adapter so mount
        // succeeds but the directory layout violates the KV schema.
        std::array<uint8_t, 256> read{};
        std::array<uint8_t, 256> program{};
        std::array<uint8_t, 32> lookahead{};
        auto device = nor.device();
        lfs_config config{};
        config.context = &device;
        config.read = [](const lfs_config* c, lfs_block_t block, lfs_off_t off, void* dst, lfs_size_t len) {
            auto& dev = *static_cast<BlockDevice*>(c->context);
            return dev.read(dev.context, static_cast<uint32_t>(block * kBlockSize + off), {static_cast<uint8_t*>(dst), len}, false);
        };
        config.prog = [](const lfs_config* c, lfs_block_t block, lfs_off_t off, const void* src, lfs_size_t len) {
            auto& dev = *static_cast<BlockDevice*>(c->context);
            return dev.program(dev.context, static_cast<uint32_t>(block * kBlockSize + off), {static_cast<const uint8_t*>(src), len});
        };
        config.erase = [](const lfs_config* c, lfs_block_t block) {
            auto& dev = *static_cast<BlockDevice*>(c->context);
            return dev.erase(dev.context, block * kBlockSize);
        };
        config.sync = [](const lfs_config*) { return 0; };
        config.read_size = 16;
        config.prog_size = 16;
        config.block_size = kBlockSize;
        config.block_count = kBlockCount;
        config.block_cycles = 500;
        config.cache_size = read.size();
        config.lookahead_size = lookahead.size();
        config.read_buffer = read.data();
        config.prog_buffer = program.data();
        config.lookahead_buffer = lookahead.data();
        config.name_max = 2 * kNameMax;
        lfs_t fs{};
        REQUIRE(lfs_mount(&fs, &config) == 0);
        // The encoded ns/z sorts after both valid keys.
        REQUIRE(lfs_mkdir(&fs, bad_staging ? "/pending" : "/6e73/7a") == 0);
        REQUIRE(lfs_unmount(&fs) == 0);
    }
    const auto mutations = nor.mutations;
    LfsKv kv(nor.device());
    REQUIRE(kv.init().error == 0);
    size_t len = 42;
    if (bad_staging) {
        CHECK(kv.set("ns", "b", &value, 1) == LFS_ERR_CORRUPT);
    } else {
        CHECK(kv.get("ns", "z", nullptr, len) == LFS_ERR_CORRUPT);
        CHECK(len == 42);
        CHECK(kv.set("ns", "z", &value, 1) == LFS_ERR_CORRUPT);
        Names names;
        CHECK(kv.snapshot(names) == LFS_ERR_CORRUPT);
    }
    CHECK(kv.get("ns", "zero", nullptr, len) == 0);
    CHECK(len == 0);
    CHECK(kv.eraseNamespace("ns") == LFS_ERR_CORRUPT);
    uint8_t readback = 0;
    len = 1;
    CHECK(kv.get("ns", "a", &readback, len) == 0);
    CHECK(readback == value);
    CHECK(nor.mutations == mutations);
}

TEST_CASE("littlefs KV power loss leaves each published key old or new")
{
    RamNor baseline;
    const std::array<uint8_t, 300> old_value{};
    std::array<uint8_t, 600> new_value;
    new_value.fill(0x5a);
    {
        LfsKv kv(baseline.device());
        REQUIRE(kv.init().error == 0);
        REQUIRE(kv.set("keep", "fixed", old_value.data(), old_value.size()) == 0);
        REQUIRE(kv.set("update", "existing", old_value.data(), old_value.size()) == 0);
    }
    const auto replace = [&](LfsKv& kv) {
        return kv.set("update", "existing", new_value.data(), new_value.size());
    };
    const auto create = [&](LfsKv& kv) {
        return kv.set("new", "first", new_value.data(), new_value.size());
    };
    for (const bool churn : {false, true}) {
        auto media = baseline;
        if (churn) {
            LfsKv kv(media.device());
            REQUIRE(kv.init().error == 0);
            for (unsigned i = 0; i < 100; ++i) {
                const uint8_t value = static_cast<uint8_t>(i);
                REQUIRE(kv.set("update", "churn", &value, 1) == 0);
            }
        }
        for (int operation = 0; operation < 3; ++operation) {
            CAPTURE(operation);
            const auto mutate = [&](LfsKv& kv) {
                switch (operation) {
                case 0: return replace(kv);
                case 1: return create(kv);
                default: return kv.eraseNamespace("update");
                }
            };
            auto intact = media;
            intact.mutations = 0;
            {
                LfsKv kv(intact.device());
                REQUIRE(kv.init().error == 0);
                REQUIRE(mutate(kv) == 0);
            }
            REQUIRE(intact.mutations > 0);
            for (const bool partial : {false, true}) {
                for (size_t cut = 1; cut <= intact.mutations; ++cut) {
                    CAPTURE(cut);
                    auto nor = media;
                    nor.mutations = 0;
                    nor.cut = cut;
                    nor.partial = partial;
                    {
                        LfsKv kv(nor.device());
                        REQUIRE(kv.init().error == 0);
                        (void)mutate(kv);
                    }
                    nor.offline = false;
                    nor.cut = 0;
                    LfsKv kv(nor.device());
                    const auto before = nor.mutations;
                    const auto mounted = kv.init();
                    REQUIRE(mounted.error == 0);
                    REQUIRE_FALSE(mounted.erased);
                    CHECK(nor.mutations == before);
                    std::array<uint8_t, 600> data{};
                    size_t size = data.size();
                    REQUIRE(kv.get("keep", "fixed", data.data(), size) == 0);
                    CHECK(size == old_value.size());
                    CHECK(std::equal(old_value.begin(), old_value.end(), data.begin()));

                    size = data.size();
                    const int current = kv.get("update", "existing", data.data(), size);
                    if (current == 0) {
                        const bool old = size == old_value.size() &&
                                         std::equal(old_value.begin(), old_value.end(), data.begin());
                        const bool updated = size == new_value.size() && data == new_value;
                        CHECK((old || (operation == 0 && updated)));
                    } else {
                        CHECK(operation == 2);
                        CHECK(current == LFS_ERR_NOENT);
                    }
                    size = data.size();
                    const int first = kv.get("new", "first", data.data(), size);
                    if (first == 0) {
                        CHECK(operation == 1);
                        CHECK(size == new_value.size());
                        CHECK(data == new_value);
                    } else {
                        CHECK(first == LFS_ERR_NOENT);
                    }
                    REQUIRE(mutate(kv) == 0);
                    Names names{};
                    REQUIRE(kv.snapshot(names) == 0);
                    CHECK(names.count == (operation == 0 ? 2 : operation == 1 ? 3 : 1));
                }
            }
        }
    }
}

TEST_CASE("A short physical read invalidates the filesystem session until remount")
{
    RamNor nor;
    const std::vector<uint8_t> value(2048, 0x42);
    LfsKv kv(nor.device());
    REQUIRE(kv.init().error == 0);
    REQUIRE(kv.set("keep", "value", value.data(), value.size()) == 0);
    REQUIRE(kv.remount() == 0);
    std::vector<uint8_t> actual(value.size(), 0);
    size_t size = actual.size();
    nor.fail_read_once = true;
    CHECK(kv.get("keep", "value", actual.data(), size) == LFS_ERR_IO);
    REQUIRE_FALSE(kv.usable());
    const auto before = nor.mutations;
    CHECK(kv.set("keep", "value", value.data(), value.size()) == LFS_ERR_IO);
    CHECK(nor.mutations == before);
    REQUIRE(kv.remount() == 0);
    REQUIRE(kv.get("keep", "value", actual.data(), size) == 0);
    CHECK(actual == value);
}

TEST_CASE("Interrupted namespaces and staging files are reclaimed by the next mutation")
{
    RamNor nor;
    LfsKv kv(nor.device());
    REQUIRE(kv.init().error == 0);
    const std::vector<uint8_t> too_large(kBlockSize * kBlockCount, 0x33);
    // Each failed first write creates a metadata pair. Over 128 attempts
    // would consume the entire filesystem if they were never reclaimed.
    for (unsigned i = 0; i < 132; ++i) {
        const auto ns = std::to_string(i);
        REQUIRE(kv.set(ns.c_str(), "key", too_large.data(), too_large.size()) == LFS_ERR_NOSPC);
        if (i % 32 == 0) {
            const auto before = nor.mutations;
            REQUIRE(kv.remount() == 0);
            CHECK(nor.mutations == before);
        }
    }
    const uint8_t value = 3;
    REQUIRE(kv.set("keep", "key", &value, sizeof(value)) == 0);
    Names names{};
    REQUIRE(kv.snapshot(names) == 0);
    CHECK(names.count == 1);
}

TEST_CASE("A cut during inline KV compaction preserves both the old value and unrelated keys")
{
    RamNor media;
    const uint8_t untouched = 0x57;
    {
        LfsKv kv(media.device());
        REQUIRE(kv.init().error == 0);
        REQUIRE(kv.set("same", "keep", &untouched, 1) == 0);
        const uint8_t initial = 0;
        REQUIRE(kv.set("same", "change", &initial, 1) == 0);
    }
    uint8_t next = 1;
    size_t mutation_count = 0;
    for (unsigned attempt = 0; attempt < 256; ++attempt) {
        auto trial = media;
        trial.mutations = 0;
        trial.erases = 0;
        {
            LfsKv kv(trial.device());
            REQUIRE(kv.init().error == 0);
            REQUIRE(kv.set("same", "change", &next, 1) == 0);
        }
        if (trial.erases != 0) {
            // Both files are inline and their namespace exists. An erase
            // here means littlefs compacted a metadata pair.
            mutation_count = trial.mutations;
            break;
        }
        media = std::move(trial);
        ++next;
    }
    REQUIRE(mutation_count > 0);
    const auto verify = [&](LfsKv& kv) {
        uint8_t value = 0;
        size_t size = 1;
        REQUIRE(kv.get("same", "keep", &value, size) == 0);
        CHECK(value == untouched);
        size = 1;
        REQUIRE(kv.get("same", "change", &value, size) == 0);
        CHECK((value == next || value == static_cast<uint8_t>(next - 1)));
    };
    for (size_t cut = 1; cut <= mutation_count; ++cut) {
        auto interrupted = media;
        interrupted.mutations = 0;
        interrupted.cut = cut;
        interrupted.partial = true;
        {
            LfsKv kv(interrupted.device());
            REQUIRE(kv.init().error == 0);
            (void)kv.set("same", "change", &next, 1);
        }
        interrupted.offline = false;
        interrupted.cut = 0;
        LfsKv kv(interrupted.device());
        REQUIRE(kv.init().error == 0);
        verify(kv);
        // Recovery cleanup and a retry can complete from the recovered state.
        REQUIRE(kv.set("same", "change", &next, 1) == 0);
        verify(kv);
    }
}
