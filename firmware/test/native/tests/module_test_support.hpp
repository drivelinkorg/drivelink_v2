#pragma once

// Set-up and look-ups the module tests share: manual scheduling, booting a
// core on a layout, a command group, items by id and recorded reports. A
// test's own fixture derives from CoreRig and keeps what is particular to it.
// Test-only code: it allocates freely, and never inside a tick.

#include <array>
#include <atomic>
#include <cstdint>
#include <span>
#include <thread>
#include <vector>

#include "core/core.hpp"
#include "core/persistence.hpp"
#include "core_os/clock.hpp"
#include "core_os/native_boot.hpp"
#include "core_os/native_diag.hpp"
#include "core_os/native_task.hpp"
#include "core_os/realtime.hpp"
#include "doctest.h"
#include "drivelink/hwcaps/registry.hpp"
#include "drivelink/protocol/core_codec.hpp"
#include "drivelink/protocol/gen/registry.hpp"
#include "drivelink/protocol/gen/type_loop.hpp"

namespace module_test {

namespace defs = drivelink::protocol::defs;

/// Manual scheduling for a fixture's lifetime, the core included: the test
/// ticks the loops itself, with fresh diagnostics and boot info.
/// `reset_hardware` resets the fake backend the modules run on.
struct Manual {
    explicit Manual(void (*reset_hardware)() = nullptr)
    {
        core_os::native::setManualScheduling(true);
        core_os::native::resetRecordedDiag();
        core_os::native::resetBootInfo();
        if (reset_hardware != nullptr) {
            reset_hardware();
        }
    }
    ~Manual()
    {
        core_os::native::setManualScheduling(false);
        core_os::native::resetRecordedDiag();
    }
    Manual(const Manual &) = delete;
    Manual &operator=(const Manual &) = delete;
};

/// The layout entry of loop `instance`.
inline core::persist::StoredInstance storedLoop(uint32_t rate_hz, bool realtime, uint8_t instance = 0)
{
    core::persist::StoredInstance s{defs::kLoopTypeId, instance, core::kNoLoop, "loop",
                                    {{defs::loop::kRateHz, rate_hz}, {defs::loop::kRealtime, realtime ? 1U : 0U}}};
    s.label[4] = static_cast<char>('0' + instance);
    return s;
}

/// init() with `types`, then boot() on what `store` holds.
inline void boot(core::Core &c, core_os::KvStore &store, std::span<const core::ModuleType *const> types,
                 const drivelink::hwcaps::Board &board = drivelink::hwcaps::kBoardEsp32s3Devkit)
{
    REQUIRE(c.init(types).ok());
    REQUIRE(c.boot(core::prepareBoot(store, board)).ok());
}

/// Save `layout` as the store's first generation, then boot `c` on it.
inline void boot(core::Core &c, core_os::KvStore &store, std::span<const core::ModuleType *const> types,
                 std::span<const core::persist::StoredInstance> layout)
{
    REQUIRE(core::persist::saveConfig(store, 1, layout, {}).ok());
    boot(c, store, types);
}

/// Configure command group `group` on `loop` with divider 1: it takes `inputs`.
/// Each call raises the group's epoch by one; the first gives epoch 1.
inline void commandGroup(core::Core &c, std::span<const core::Ref> inputs, uint8_t group = 0, uint8_t loop = 0)
{
    REQUIRE(c.groups().stageConfig(core::GroupKind::Command, group, loop, 1, inputs).ok());
    c.loop(loop).runTick(1);
    REQUIRE(c.groups().complete(core::GroupKind::Command, group, 0).ok());
}

/// Receive a command for `group`: `values` in its inputs' order, none for a
/// keepalive. `at` is its receipt, by default just after now.
inline bool sendCommand(core::Core &c, std::span<const float> values, int64_t at = 0, uint8_t group = 0,
                        uint8_t epoch = 1)
{
    std::array<uint8_t, 64> bytes{};
    drivelink::protocol::wire::Writer w(bytes.data(), bytes.size());
    w.appendU8(drivelink::protocol::core_wire::kVersion);
    w.appendU8(epoch);
    w.appendU16Le(0);
    for (const float value : values) {
        w.appendU32Le(defs::f32Bits(value));
    }
    REQUIRE(w.ok());
    return c.groups().receiveCommand(group, {bytes.data(), w.size()}, at != 0 ? at : core_os::nowUs() + 1);
}

/// Item `id` of a running instance: its descriptor and its bound value now.
struct ItemValue {
    defs::ValueType type;
    uint32_t bits;
    /// The value as a float, whatever its type.
    float number() const
    {
        switch (type) {
        case defs::ValueType::F32: return defs::f32FromBits(bits);
        case defs::ValueType::I32: return static_cast<float>(static_cast<int32_t>(bits));
        default: return static_cast<float>(bits);
        }
    }
};
inline ItemValue item(const core::Core &c, uint8_t type, uint16_t id, uint8_t instance = 0)
{
    const auto *r = c.findRecord(type, instance);
    REQUIRE(r != nullptr);
    REQUIRE(r->object != nullptr);
    const auto i = r->itemIndex(id);
    REQUIRE(i != core::detail::kNoItem);
    return {r->desc->items[i].type, core::loadValue(r->desc->items[i].type, r->bindings[i].ptr)};
}

/// Set one param: staged, `tick` applies it, then completed.
template <class Tick>
core::Status setParam(core::Core &c, const core::Ref &param, uint32_t bits, Tick tick)
{
    const core::SetEntry entry{param, bits};
    uint32_t applied = 0;
    core::PendingSet pending;
    const core::Status st = c.params().stage({&entry, 1}, {&applied, 1}, pending);
    if (!st.ok()) {
        return st;
    }
    tick();
    return c.params().complete(pending, 0);
}

/// Set params without threads: staged, one tick of their loop, then completed.
/// Offline and pending params need no tick.
inline core::Status setNow(core::Core &c, const std::vector<core::SetEntry> &entries)
{
    std::vector<uint32_t> applied(entries.size());
    core::PendingSet pending;
    const core::Status st = c.params().stage(entries, applied, pending);
    if (!st.ok() || !pending.active()) {
        return st;
    }
    pending.loop->runTick(1);
    return c.params().complete(pending, 0);
}

/// The status of `op`, repeated while it is Busy/Withdrawn: the loop had not taken the
/// request within the staging timeout, so nothing changed. A loaded desktop can wake the
/// thread that ticks the loop that late. For at most 10 s; any other status returns at once.
template <class Op>
core::Status retryWithdrawn(Op op)
{
    const auto withdrawn = [](const core::Status &st) {
        return st.result == core::Result::Busy && st.detail == core::Detail::Withdrawn;
    };
    const auto deadline = core_os::nowUs() + 10'000'000;
    core::Status st = op();
    unsigned repeats = 0;
    while (withdrawn(st) && core_os::nowUs() < deadline) {
        st = op();
        ++repeats;
    }
    if (repeats != 0) {
        MESSAGE("withdrawn, repeated ", repeats, " times");
    }
    if (!st.ok()) {
        MESSAGE("refused: result ", static_cast<int>(st.result), ", detail ", static_cast<int>(st.detail));
    }
    return st;
}

/// Every report of `code` since the last reset.
inline std::vector<core_os::native::RecordedReport> reports(const defs::diag::Code &code)
{
    std::vector<core_os::native::RecordedReport> out;
    for (const auto &r : core_os::native::recordedReports()) {
        if (r.code.source == code.source && r.code.code == code.code) {
            out.push_back(r);
        }
    }
    return out;
}

/// Runs `loop` 2000 times while another thread, the monitor's stand-in, calls
/// `module`'s emergencyStop() 2000 times. Both are done on return.
template <class Loop>
void whileMonitorStops(core::Instance &module, Loop loop)
{
    std::atomic<bool> go{false};
    std::thread monitor([&] {
        while (!go.load()) {}
        core_os::RealtimeScope rt(true);
        for (int i = 0; i < 2000; ++i) {
            module.emergencyStop();
        }
    });
    go.store(true);
    for (int i = 0; i < 2000; ++i) {
        loop();
    }
    monitor.join();
}

/// A manually scheduled core on its own store. A fixture derives from it,
/// boots a layout and adds its modules' names and checks.
struct CoreRig {
    Manual manual;
    core_os::KvStore store;
    core::Core c;

    explicit CoreRig(void (*reset_hardware)() = nullptr, const core::CoreConfig &config = {})
        : manual(reset_hardware), c(config)
    {
    }

    void tick(unsigned n = 1)
    {
        for (unsigned i = 0; i < n; ++i) {
            step();
        }
    }

    uint32_t bits(uint8_t type, uint16_t id, uint8_t instance = 0) const { return item(c, type, id, instance).bits; }
    float get(uint8_t type, uint16_t id, uint8_t instance = 0) const { return item(c, type, id, instance).number(); }

    core::Status trySet(uint8_t type, uint16_t id, uint32_t value)
    {
        return setParam(c, {type, 0, id}, value, [&] { runLoops(); });
    }
    void set(uint8_t type, uint16_t id, uint32_t value) { REQUIRE(trySet(type, id, value).ok()); }

    core::Status tryArm()
    {
        const core::Status st = c.arm();
        INFO("arm: result ", static_cast<int>(st.result), " detail ", static_cast<int>(st.detail));
        CHECK(st.ok());
        return st;
    }
    void arm()
    {
        REQUIRE(tryArm().ok());
        tick();
    }

    bool running(uint8_t type) const
    {
        const auto *r = c.findRecord(type, 0);
        return r != nullptr && r->state == core::InstanceState::Running;
    }
    core::Instance &instance(uint8_t type) { return *c.findRecord(type, 0)->object; }

protected:
    ~CoreRig() = default;

    /// One tick of every loop the fixture runs.
    virtual void runLoops() { c.loop(0).runTick(1); }
    /// What `tick` repeats: the loops and, in a fixture that has one, its plant.
    virtual void step() { runLoops(); }
};

} // namespace module_test
