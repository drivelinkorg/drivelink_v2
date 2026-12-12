#include "doctest.h"
#include "lfs_kv.hpp"

#include <algorithm>
#include <array>
#include <vector>

namespace {

using namespace core_os::littlefs;

struct RamNor {
    std::vector<uint8_t> bytes = std::vector<uint8_t>(kBlockSize * kBlockCount, 0xffu);
    size_t mutations = 0;
    size_t cut = 0;
    bool partial = false;
    bool offline = false;
    bool broken_quad = false;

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
                    const size_t applied = nor.apply(count);
                    for (size_t i = 0; i < applied; ++i) {
                        if ((nor.bytes[offset + i] & src[i]) != src[i]) {
                            return LFS_ERR_CORRUPT;
                        }
                        nor.bytes[offset + i] &= src[i];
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
                std::fill_n(nor.bytes.begin() + offset, nor.apply(kBlockSize), 0xffu);
                return nor.offline ? LFS_ERR_IO : 0;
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
    const auto sequence = [&](LfsKv& kv) {
        const auto a = kv.set("update", "existing", new_value.data(), new_value.size());
        if (a < 0) {
            return a;
        }
        const auto b = kv.set("new", "first", new_value.data(), new_value.size());
        return b < 0 ? b : kv.eraseNamespace("update");
    };
    auto intact = baseline;
    intact.mutations = 0;
    {
        LfsKv kv(intact.device());
        REQUIRE(kv.init().error == 0);
        REQUIRE(sequence(kv) == 0);
    }
    for (const bool partial : {false, true}) {
        for (size_t cut = 1; cut <= intact.mutations; ++cut) {
            auto nor = baseline;
            nor.mutations = 0;
            nor.cut = cut;
            nor.partial = partial;
            {
                LfsKv kv(nor.device());
                REQUIRE(kv.init().error == 0);
                (void)sequence(kv);
            }
            nor.offline = false;
            nor.cut = 0;
            LfsKv kv(nor.device());
            const auto mounted = kv.init();
            REQUIRE(mounted.error == 0);
            REQUIRE_FALSE(mounted.erased);
            std::array<uint8_t, 600> data{};
            size_t size = data.size();
            REQUIRE(kv.get("keep", "fixed", data.data(), size) == 0);
            CHECK(size == old_value.size());
            CHECK(std::equal(old_value.begin(), old_value.end(), data.begin()));
            size = data.size();
            const int current = kv.get("update", "existing", data.data(), size);
            if (current == 0) {
                const bool old = size == old_value.size() && std::equal(old_value.begin(), old_value.end(), data.begin());
                const bool updated = size == new_value.size() && data == new_value;
                CHECK((old || updated));
            } else {
                CHECK(current == LFS_ERR_NOENT);
            }
            size = data.size();
            const int first = kv.get("new", "first", data.data(), size);
            if (first == 0) {
                CHECK(size == new_value.size());
                CHECK(data == new_value);
            } else {
                CHECK(first == LFS_ERR_NOENT);
            }
            CHECK(sequence(kv) == 0);
        }
    }
}
