#include "m7b_bench.hpp"

#include <algorithm>

#include "core_os/clock.hpp"
#include "lfs.h"
#include "stm32_core_os/storage.hpp"
#include "stm32_core_os/timer_queue.hpp"
#include "stm32_core_os/timer_service.hpp"
#include "stm32_core_os/watchdog.hpp"

namespace target_stm32h723 {
namespace {

constexpr size_t kMaxLedGroups = 64;  // the longest timing readout is 59 groups
constexpr uint32_t kLoopUs = 1000;
constexpr uint32_t kTimerUs = 10'000;
constexpr uint32_t kFastUs = stm32_core_os::kMinPeriodicUs;  // the shortest period, 500 us
constexpr uint32_t kLoopSamples = 10'000;
constexpr uint32_t kTimerSamples = 1000;
constexpr uint32_t kFastSamples = 10'000;
constexpr uint32_t kEqualDelayUs = 20'000;

constexpr int equalDeadlineError(uint32_t armed, bool refused_when_full, uint32_t fired, uint32_t max_late_us)
{
    if (armed && refused_when_full && fired == armed && max_late_us < kFastUs) { return 0; }
    return static_cast<int>(1 + armed * 100 + fired);
}
static_assert(equalDeadlineError(0, true, 0, 0) != 0);
static_assert(equalDeadlineError(29, true, 29, 1) == 0);

// Every free TIM5 slot armed for one absolute deadline: one interrupt, every
// callback once, and the slot after the last refused.
struct EqualDeadlines {
    std::array<stm32_core_os::CallbackTimerId, 32> ids{};
    std::atomic<uint32_t> fired{0};
    uint64_t deadline_us = 0;
    std::atomic<uint32_t> max_late_us{0};
};

void equalDeadlineFired(void* ctx)
{
    auto& test = *static_cast<EqualDeadlines*>(ctx);
    const auto now = static_cast<uint64_t>(core_os::nowUs());
    const auto late = now > test.deadline_us ? static_cast<uint32_t>(now - test.deadline_us) : 0u;
    if (late > test.max_late_us.load(std::memory_order_relaxed)) {
        test.max_late_us.store(late, std::memory_order_relaxed);
    }
    test.fired.fetch_add(1, std::memory_order_release);
}

// Two callbacks at one deadline, each cancelling the other from the dispatch:
// whichever runs first must discard the other's pending call.
struct MutualCancel {
    stm32_core_os::CallbackTimerId a{};
    stm32_core_os::CallbackTimerId b{};
    std::atomic<uint32_t> calls{0};
};

void cancelB(void* ctx)
{
    auto& test = *static_cast<MutualCancel*>(ctx);
    stm32_core_os::cancelCallbackTimer(test.b);
    test.calls.fetch_add(1, std::memory_order_release);
}

void cancelA(void* ctx)
{
    auto& test = *static_cast<MutualCancel*>(ctx);
    stm32_core_os::cancelCallbackTimer(test.a);
    test.calls.fetch_add(1, std::memory_order_release);
}

void appendNumber(uint32_t value, std::array<uint8_t, kMaxLedGroups>& groups, size_t& count)
{
    uint32_t divisor = 1;
    while (value / divisor >= 10) {
        divisor *= 10;
    }
    do {
        const auto digit = value / divisor;
        groups[count++] = digit ? static_cast<uint8_t>(digit) : 10u;
        value %= divisor;
        divisor /= 10;
    } while (divisor);
}

}  // namespace

bool StorageTimingBench::start(core_os::KvInitResult init)
{
    return m_worker.start("selftest", 4096, tskIDLE_PRIORITY + 1, [this, init] { run(init); }) == 0;
}

void StorageTimingBench::Sample::record(uint32_t periods, uint32_t period_us, uint32_t limit)
{
    const auto n = count.load(std::memory_order_relaxed);
    if (n >= limit) {
        return;
    }
    const auto expected = stm32_core_os::currentTimerDeadlineUs();
    const auto now = static_cast<uint64_t>(core_os::nowUs());
    const auto late = now > expected ? now - expected : 0;
    max_late = std::max(max_late, static_cast<uint32_t>(late));
    if (!expected || periods != 1 || late >= period_us ||
        (n && expected != last_deadline_us + period_us)) {
        ++missed;
    }
    last_deadline_us = expected;
    count.store(n + 1, std::memory_order_release);
}

bool StorageTimingBench::storageTest()
{
    std::array<uint8_t, 256> expected{};
    for (size_t i = 0; i < expected.size(); ++i) {
        expected[i] = static_cast<uint8_t>(i ^ 0x5a);
    }
    std::array<uint8_t, 256> quad{};
    std::array<uint8_t, 256> single{};
    struct ScratchCheck {
        StorageTimingBench& bench;
        std::array<uint8_t, 256>& expected;
        std::array<uint8_t, 256>& quad;
        std::array<uint8_t, 256>& single;
    } scratch_check{*this, expected, quad, single};
    if (!stm32_core_os::withBenchScratch(
            [](stm32_nor::NorFlash& scratch, void* context) {
                auto& c = *static_cast<ScratchCheck*>(context);
                return c.bench.check(2, static_cast<int>(scratch.eraseSector(0))) &&
                       c.bench.check(3, static_cast<int>(scratch.program(0, c.expected))) &&
                       c.bench.check(4, static_cast<int>(scratch.read(0, c.quad))) &&
                       c.bench.check(5, static_cast<int>(scratch.readSingle(0, c.single))) &&
                       c.bench.check(6, c.expected == c.quad && c.expected == c.single ? 0 : 1);
            }, &scratch_check)) {
        return false;
    }

    core_os::KvStore store;
    size_t len = sizeof(m_counter);
    const auto read = store.get("m7b_bench", "boots", &m_counter, len);
    if ((read != core_os::kOk && read != LFS_ERR_NOENT) ||
        (read == core_os::kOk && len != sizeof(m_counter))) {
        return check(7, read == core_os::kOk ? 1 : read);
    }
    ++m_counter;
    if (!check(8, store.set("m7b_bench", "boots", &m_counter, sizeof(m_counter))) ||
        !check(9, stm32_core_os::benchRemountKv())) {
        return false;
    }
    uint32_t persisted = 0;
    len = sizeof(persisted);
    return check(10, store.get("m7b_bench", "boots", &persisted, len)) &&
           check(10, len == sizeof(persisted) && m_counter == persisted ? 0 : 1);
}

bool StorageTimingBench::timerServiceTest()
{
    namespace os = stm32_core_os;
    // Stage 11: equal deadlines. Core's loops and timers hold some slots;
    // every one still free is armed, and one more must be refused.
    EqualDeadlines equal;
    equal.deadline_us = static_cast<uint64_t>(core_os::nowUs()) + kEqualDelayUs;
    uint32_t armed = 0;
    for (auto& id : equal.ids) {
        const auto now = static_cast<uint64_t>(core_os::nowUs());
        if (now >= equal.deadline_us ||
            !os::startCallbackTimer(id, static_cast<uint32_t>(equal.deadline_us - now), 0,
                                    &equalDeadlineFired, &equal, false)) {
            break;
        }
        ++armed;
    }
    const bool refused_when_full = armed < equal.ids.size();
    m_worker.sleepFor(rtos_util::ticksForMs(kEqualDelayUs / 1000 + 30));
    const auto fired = equal.fired.load(std::memory_order_acquire);
    for (auto& id : equal.ids) {
        os::cancelCallbackTimer(id);
    }
    if (!check(11, equalDeadlineError(armed, refused_when_full, fired, equal.max_late_us.load()))) {
        return false;
    }

    // Stage 12: a cancel during dispatch discards the other pending call.
    MutualCancel mutual;
    const auto at = static_cast<uint64_t>(core_os::nowUs()) + kEqualDelayUs;
    const bool started =
        os::startCallbackTimer(mutual.a, static_cast<uint32_t>(at - static_cast<uint64_t>(core_os::nowUs())), 0,
                               &cancelB, &mutual, false) &&
        os::startCallbackTimer(mutual.b, static_cast<uint32_t>(at - static_cast<uint64_t>(core_os::nowUs())), 0,
                               &cancelA, &mutual, false);
    m_worker.sleepFor(rtos_util::ticksForMs(kEqualDelayUs / 1000 + 30));
    const auto calls = mutual.calls.load(std::memory_order_acquire);
    os::cancelCallbackTimer(mutual.a);
    os::cancelCallbackTimer(mutual.b);
    return check(12, started && calls == 1 ? 0 : static_cast<int>(10 + calls));
}

bool StorageTimingBench::check(uint8_t stage, int error)
{
    if (error != 0) {
        m_failure_stage = stage;
        m_failure_code = static_cast<uint32_t>(error < 0 ? -error : error);
    }
    return error == 0;
}

void StorageTimingBench::run(core_os::KvInitResult init)
{
    namespace os = stm32_core_os;
    using stm32_boot::LedCode;
    const auto watch = os::watch("selftest", 2'000'000);
    m_formatted = init.erased;
    m_jedec_id = os::benchJedecId();
    if (!check(1, watch ? init.err : 1) || !storageTest() || !timerServiceTest()) {
        m_status.store(LedCode::SelfTestFail, std::memory_order_release);
        os::unwatch(watch);
        return;
    }
    os::beat(watch);
    const auto loop = [](void* ctx, uint32_t periods) {
        static_cast<Sample*>(ctx)->record(periods, kLoopUs, kLoopSamples);
    };
    const auto timer = [](void* ctx) { static_cast<Sample*>(ctx)->record(1, kTimerUs, kTimerSamples); };
    const auto fast = [](void* ctx) { static_cast<Sample*>(ctx)->record(1, kFastUs, kFastSamples); };
    const bool started = m_loop.start("bench_1khz", 3072, tskIDLE_PRIORITY + 4, 0,
                                      kLoopUs, loop, &m_loop_sample) == core_os::kOk &&
                         m_timer.start("bench_100hz", kTimerUs, timer, &m_timer_sample) == core_os::kOk &&
                         m_fast_timer.start("bench_2khz", kFastUs, fast, &m_fast_sample) == core_os::kOk;
    const auto start = core_os::nowUs();
    if (started) {
        while (core_os::nowUs() - start < 10'200'000 &&
               (m_loop_sample.count.load(std::memory_order_acquire) < kLoopSamples ||
                m_timer_sample.count.load(std::memory_order_acquire) < kTimerSamples ||
                m_fast_sample.count.load(std::memory_order_acquire) < kFastSamples)) {
            os::beat(watch);
            m_worker.sleepFor(rtos_util::ticksForMs(20));
        }
    }
    m_fast_timer.stop();
    m_timer.stop();
    m_loop.stop();
    const bool pass = started && m_loop_sample.count.load() == kLoopSamples &&
                      m_timer_sample.count.load() == kTimerSamples &&
                      m_fast_sample.count.load() == kFastSamples && m_loop_sample.missed == 0 &&
                      m_timer_sample.missed == 0 && m_fast_sample.missed == 0;
    m_status.store(pass ? LedCode::SelfTestPass : LedCode::SelfTestTimingFail, std::memory_order_release);
    os::unwatch(watch);
}

bool StorageTimingBench::led(uint32_t elapsed_ms, bool show_timing) const
{
    using stm32_boot::LedCode;
    const auto status = m_status.load(std::memory_order_acquire);
    if (status == LedCode::HealthyHeartbeat) {
        return stm32_boot::ledStateAt(status, elapsed_ms);
    }
    std::array<uint8_t, kMaxLedGroups> groups{};
    size_t count = 0;
    groups[count++] = stm32_boot::blinkCountForCode(status);
    if (status == LedCode::SelfTestFail) {
        groups[count++] = m_failure_stage;
        appendNumber(m_failure_code, groups, count);
        return stm32_boot::ledGroupStateAt(std::span{groups}.first(count), elapsed_ms);
    }
    groups[count++] = m_formatted ? 2 : 1;
    appendNumber(m_counter, groups, count);
    if (show_timing) {
        groups[count++] = 14;
        appendNumber(m_loop_sample.max_late, groups, count);
        groups[count++] = 15;
        appendNumber(m_timer_sample.max_late, groups, count);
        groups[count++] = 18;
        appendNumber(m_fast_sample.max_late, groups, count);
        groups[count++] = 16;
        for (const auto byte : m_jedec_id) {
            groups[count++] = 17;
            appendNumber(byte, groups, count);
        }
    }
    return stm32_boot::ledGroupStateAt(std::span{groups}.first(count), elapsed_ms);
}

}  // namespace target_stm32h723
