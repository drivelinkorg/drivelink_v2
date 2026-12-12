#include "core_os/kv_store.hpp"

#include <memory>

#include "FreeRTOS.h"
#include "task.h"

#include "core_os/clock.hpp"
#include "core_os/mutex.hpp"
#include "lfs_kv.hpp"
#include "stm32_core_os/storage.hpp"
#include "stm32_nor/partition.hpp"
#include "stm32_octospi/indirect.hpp"
#include "target/memory_map.hpp"
#include "target_config.hpp"

namespace {

namespace mem = target_stm32h723::mem::nor;
using stm32_nor::NorFlash;
using stm32_nor::Partition;
using stm32_nor::Result;
using core_os::littlefs::LfsKv;

static_assert(mem::kSectorSize == core_os::littlefs::kBlockSize);
static_assert(mem::kKv.size == core_os::littlefs::kBlockSize * core_os::littlefs::kBlockCount);

// WeAct port 1 pins, with AFs from the vendored STM32H72 GPIO modes table.
constexpr std::array<stm32_octospi::Pin, 6> kNorPins{{
    {1, 2, 9}, {1, 6, 10}, {3, 11, 9}, {3, 12, 9}, {4, 2, 9}, {3, 13, 9},
}};

uint64_t clockUs()
{
    return static_cast<uint64_t>(core_os::nowUs());
}

void delayUs(uint32_t minimum)
{
    const auto start = clockUs();
    if (minimum > 1) {
        vTaskDelay(1);
    }
    while (clockUs() - start < minimum) {}
}

int lfsResult(Result result)
{
    if (result == Result::Ok) {
        return 0;
    }
    return result == Result::InvalidRange ? LFS_ERR_INVAL : LFS_ERR_IO;
}

struct Storage {
    core_os::Mutex lock;
    stm32_octospi::Indirect bus{clockUs, delayUs};
    stm32_nor::W25q64 flash{bus};
    Partition kv{flash, mem::kKv.offset, mem::kKv.size};
    Partition scratch{flash, mem::kBenchScratch.offset, mem::kBenchScratch.size};
    LfsKv fs{{
        &kv,
        [](void* ctx, uint32_t off, std::span<uint8_t> buf, bool single) {
            auto& dev = *static_cast<Partition*>(ctx);
            return lfsResult(single ? dev.readSingle(off, buf) : dev.read(off, buf));
        },
        [](void* ctx, uint32_t off, std::span<const uint8_t> buf) {
            return lfsResult(static_cast<Partition*>(ctx)->program(off, buf));
        },
        [](void* ctx, uint32_t off) {
            return lfsResult(static_cast<Partition*>(ctx)->eraseSector(off));
        },
    }};
    bool started = false;
};

Storage& storage()
{
    static Storage device;
    return device;
}

}  // namespace

NorFlash& stm32_core_os::benchScratch()
{
    return storage().scratch;
}

int stm32_core_os::benchRemountKv()
{
    auto& dev = storage();
    core_os::LockGuard lock(dev.lock);
    return dev.fs.remount();
}

namespace core_os {

KvInitResult kvInit()
{
    auto& dev = storage();
    LockGuard lock(dev.lock);
    if (!dev.started) {
        dev.started = dev.bus.start(kNorPins, target_stm32h723::kNorPrescaler);
    }
    if (!dev.started) {
        return {LFS_ERR_IO, LFS_ERR_IO, false};
    }
    const auto probe = dev.flash.probe();
    if (probe != Result::Ok) {
        const auto error = -100 - static_cast<Err>(probe);
        return {error, error, false};
    }
    const auto result = dev.fs.init();
    return {result.error, result.first_error, result.erased};
}

KvStore::KvStore() = default;
KvStore::~KvStore() = default;

Err KvStore::get(const char* ns, const char* key, void* buf, size_t& len)
{
    auto& dev = storage();
    LockGuard lock(dev.lock);
    return dev.fs.get(ns, key, buf, len);
}

Err KvStore::set(const char* ns, const char* key, const void* data, size_t len)
{
    auto& dev = storage();
    LockGuard lock(dev.lock);
    return dev.fs.set(ns, key, data, len);
}

Err KvStore::eraseNamespace(const char* ns)
{
    auto& dev = storage();
    LockGuard lock(dev.lock);
    return dev.fs.eraseNamespace(ns);
}

Err KvStore::listNamespaces(NamespaceFn fn, void* ctx)
{
    if (!fn) {
        return LFS_ERR_INVAL;
    }
    auto names = std::make_unique<littlefs::Names>();
    auto& dev = storage();
    {
        LockGuard lock(dev.lock);
        const auto error = dev.fs.snapshot(*names);
        if (error != kOk) {
            return error;
        }
    }
    for (size_t i = 0; i < names->count; ++i) {
        fn(ctx, names->entries[i].data());
    }
    return kOk;
}

}  // namespace core_os
