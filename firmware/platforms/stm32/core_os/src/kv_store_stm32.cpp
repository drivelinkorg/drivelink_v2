#include "core_os/kv_store.hpp"

#include <memory>

#include "FreeRTOS.h"
#include "task.h"

#include "core_os/clock.hpp"
#include "core_os/mutex.hpp"
#include "lfs_kv.hpp"
#include "nor_bus.hpp"
#include "stm32_core_os/storage.hpp"
#include "stm32_nor/error_code.hpp"
#include "stm32_nor/partition.hpp"
#include "target/memory_map.hpp"

namespace {

namespace mem = target_stm32h723::mem::nor;
using stm32_nor::NorFlash;
using stm32_nor::Operation;
using stm32_nor::Partition;
using stm32_nor::Result;
using core_os::littlefs::LfsKv;

static_assert(mem::kSectorSize == core_os::littlefs::kBlockSize);
static_assert(mem::kKv.size == core_os::littlefs::kBlockSize * core_os::littlefs::kBlockCount);

uint64_t clockUs()
{
    return static_cast<uint64_t>(core_os::nowUs());
}

void delayUs(uint32_t minimum)
{
    const auto start = clockUs();
    if (minimum >= 1'000) {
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

struct Storage;

// The update regions as a fw_update::Store: absolute NOR addresses, limited
// to the staging slot and the boot-state journal.
class UpdateStore final : public fw_update::Store {
public:
    UpdateStore(stm32_nor::W25q64& flash, Storage& device) : m_flash(flash), m_device(device) {}

    bool read(uint32_t address, std::span<uint8_t> out) override;
    bool program(uint32_t address, std::span<const uint8_t> data) override;
    bool eraseSector(uint32_t address) override;

private:
    template <typename Op>
    bool retry(Op op);

    static bool within(const target_stm32h723::mem::nor::Region& region, uint32_t address, std::size_t size) {
        return address >= region.offset && address - region.offset <= region.size &&
               size <= region.size - (address - region.offset);
    }
    static bool allowed(uint32_t address, std::size_t size) {
        return within(mem::kStaging, address, size) || within(mem::kBootState, address, size);
    }

    stm32_nor::W25q64& m_flash;
    Storage& m_device;
};

struct Storage {
    core_os::Mutex lock;
    stm32_octospi::Indirect bus{clockUs, delayUs};
    stm32_nor::W25q64 flash{bus};
    Partition kv{flash, mem::kKv.offset, mem::kKv.size};
    UpdateStore update{flash, *this};
#if defined(DRIVELINK_H723_BENCH_SELFTEST)
    Partition scratch{flash, mem::kBenchScratch.offset, mem::kBenchScratch.size};
#endif
    LfsKv fs{{
        this,
        [](void* ctx, uint32_t off, std::span<uint8_t> buf, bool single) {
            auto& dev = *static_cast<Storage*>(ctx);
            if (!dev.withinInitBudget()) {
                return int{LFS_ERR_IO};
            }
            return dev.note(Operation::Read, single ? dev.kv.readSingle(off, buf) : dev.kv.read(off, buf));
        },
        [](void* ctx, uint32_t off, std::span<const uint8_t> buf) {
            auto& dev = *static_cast<Storage*>(ctx);
            return dev.withinInitBudget() ? dev.note(Operation::Program, dev.kv.program(off, buf)) : int{LFS_ERR_IO};
        },
        [](void* ctx, uint32_t off) {
            auto& dev = *static_cast<Storage*>(ctx);
            return dev.withinInitBudget() ? dev.note(Operation::Erase, dev.kv.eraseSector(off)) : int{LFS_ERR_IO};
        },
        [](void* ctx) {
            auto& dev = *static_cast<Storage*>(ctx);
            return dev.withinInitBudget() ? dev.note(Operation::Verify, dev.flash.verifyIdentity()) : int{LFS_ERR_IO};
        },
    }};
    bool init_attempted = false;
    uint64_t init_deadline = 0;
    // The first NOR failure of the current KV call, as stm32_nor::errorCode().
    int32_t nor_error = 0;

    int note(Operation operation, Result result) {
        if (result != Result::Ok && nor_error == 0) {
            nor_error = stm32_nor::errorCode(operation, result);
        }
        return lfsResult(result);
    }

    // A KV call that failed after a NOR failure reports that failure, so
    // NvsWriteFailed and NvsInitFailed name the operation and its result in
    // place of littlefs's LFS_ERR_IO. A later call refused by the latched
    // store (no NOR access) still reports LFS_ERR_IO.
    core_os::Err finish(core_os::Err err) {
        const auto nor = nor_error;
        nor_error = 0;
        return err < 0 && nor != 0 ? nor : err;
    }

    bool withinInitBudget() const {
        return init_deadline == 0 || clockUs() < init_deadline;
    }

    Result probe() {
        if (!bus.running() && !bus.start(target_stm32h723::kNorPins, target_stm32h723::kNorPrescaler)) {
            return Result::Io;
        }
        return flash.probe();
    }
};

// A transport timeout or a failed verify leaves the flash unprobed (see the
// NOR README): probe again and try the operation once more, as the loader's
// NorStore does. A repeated program is safe, because a page that already
// matches is skipped and a page that is not erased is refused.
template <typename Op>
bool UpdateStore::retry(Op op)
{
    if (op() == Result::Ok) {
        return true;
    }
    return m_device.probe() == Result::Ok && op() == Result::Ok;
}

bool UpdateStore::read(uint32_t address, std::span<uint8_t> out)
{
    return allowed(address, out.size()) && retry([&] { return m_flash.read(address, out); });
}

bool UpdateStore::program(uint32_t address, std::span<const uint8_t> data)
{
    return allowed(address, data.size()) && retry([&] { return m_flash.program(address, data); });
}

bool UpdateStore::eraseSector(uint32_t address)
{
    return allowed(address, mem::kSectorSize) && retry([&] { return m_flash.eraseSector(address); });
}

Storage& storage()
{
    static Storage device;
    return device;
}

// One KV call under the storage lock, reporting its first NOR failure (see
// Storage::finish).
template <typename Call>
core_os::Err kvCall(Call call)
{
    auto& dev = storage();
    core_os::LockGuard lock(dev.lock);
    dev.nor_error = 0;
    return dev.finish(call(dev));
}

}  // namespace

fw_update::StoreLayout stm32_core_os::updateLayout()
{
    static_assert(mem::kStaging.size == mem::kPrevious.size);
    static_assert(mem::kBootState.size >= 2 * fw_update::Store::kSectorSize);
    return {.staging = mem::kStaging.offset,
            .previous = mem::kPrevious.offset,
            .slot_size = mem::kStaging.size,
            .journal = mem::kBootState.offset};
}

bool stm32_core_os::withUpdateStore(bool (*fn)(fw_update::Store&, void*), void* context)
{
    auto& dev = storage();
    core_os::LockGuard lock(dev.lock);
    if (!dev.flash.ready() && dev.probe() != Result::Ok) {
        return false;
    }
    return fn(dev.update, context);
}

#if defined(DRIVELINK_H723_BENCH_SELFTEST)
bool stm32_core_os::withBenchScratch(bool (*fn)(NorFlash&, void*), void* context)
{
    auto& dev = storage();
    core_os::LockGuard lock(dev.lock);
    return fn(dev.scratch, context);
}

std::array<uint8_t, 3> stm32_core_os::benchJedecId()
{
    auto& dev = storage();
    core_os::LockGuard lock(dev.lock);
    return dev.flash.jedecId();
}

int stm32_core_os::benchRemountKv()
{
    auto& dev = storage();
    core_os::LockGuard lock(dev.lock);
    return dev.fs.remount();
}
#endif

namespace core_os {

KvInitResult kvInit()
{
    auto& dev = storage();
    LockGuard lock(dev.lock);
    if (dev.fs.usable() && dev.flash.ready()) {
        return {};
    }
    const bool allow_format = !dev.init_attempted;
    dev.init_attempted = true;
    const auto probe = dev.probe();
    if (probe != Result::Ok) {
        const auto error = stm32_nor::errorCode(Operation::Probe, probe);
        return {error, error, false};
    }
    dev.nor_error = 0;
    if (!allow_format) {
        const auto error = dev.finish(dev.fs.remount());
        return {error, error, false};
    }
    // Account for the probe separately (a sector erase still in progress can
    // take half a second). Give mount, blank scan and format a shared budget.
    dev.init_deadline = clockUs() + 3'500'000;
    const auto result = dev.fs.init();
    dev.init_deadline = 0;
    const auto error = dev.finish(result.error);
    return {error, result.first_error, result.erased};
}

KvStore::KvStore() = default;
KvStore::~KvStore() = default;

Err KvStore::get(const char* ns, const char* key, void* buf, size_t& len)
{
    return kvCall([&](Storage& dev) { return dev.fs.get(ns, key, buf, len); });
}

Err KvStore::set(const char* ns, const char* key, const void* data, size_t len)
{
    return kvCall([&](Storage& dev) { return dev.fs.set(ns, key, data, len); });
}

Err KvStore::eraseNamespace(const char* ns)
{
    return kvCall([&](Storage& dev) { return dev.fs.eraseNamespace(ns); });
}

Err KvStore::listNamespaces(NamespaceFn fn, void* ctx)
{
    if (!fn) {
        return LFS_ERR_INVAL;
    }
    auto names = std::make_unique<littlefs::Names>();
    const auto error = kvCall([&](Storage& dev) { return dev.fs.snapshot(*names); });
    if (error != kOk) {
        return error;
    }
    for (size_t i = 0; i < names->count; ++i) {
        fn(ctx, names->entries[i].data());
    }
    return kOk;
}

}  // namespace core_os
