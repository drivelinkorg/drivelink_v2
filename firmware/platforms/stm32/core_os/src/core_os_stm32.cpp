// The H723's core_os boot info, capture memory, realtime stubs and system
// diagnostics (multi_controller/D-115, multi_controller/D-120). The diag sink is backend/freertos's.

#include <algorithm>
#include <array>
#include <atomic>

#include "FreeRTOS.h"
#include "stm32h7xx.h"
#include "task.h"

#include "core_os/boot_info.hpp"
#include "core_os/capture_memory.hpp"
#include "core_os/detail/fixed_tasks.hpp"
#include "core_os/realtime.hpp"
#include "core_os/system_diagnostics.hpp"
#include "stm32_core_os/core_os_stm32.hpp"

namespace stm32_core_os {
namespace {

namespace p = drivelink::protocol;

constexpr uint32_t kCrashMagic = 0x43525348U; // "CRSH"

CoreOsConfig s_config{};
std::atomic<bool> s_capture_taken{false};

// The H723's fixed tasks by kind (multi_controller/D-115): the FreeRTOS task names.
constexpr std::array<p::FixedTaskName, 8> kFixedTasks{{
    {p::TaskKind::Main, "h723_main"},
    {p::TaskKind::LinkRx, "link_rx"},
    {p::TaskKind::LinkTx, "link_tx"},
    {p::TaskKind::Diag, "diag"},
    {p::TaskKind::Timer, "timer_service"},
    {p::TaskKind::Config, "core_cfg"},
    {p::TaskKind::UsbService, "usb_cdc"},
    {p::TaskKind::Watchdog, "watchdog"},
}};
core_os::detail::FixedTasks<kFixedTasks> s_fixed_tasks;

} // namespace

void configure(const CoreOsConfig &config) { s_config = config; }

const BootReport &bootReport() { return s_config.boot; }

void cacheFixedTaskHandles()
{
    s_fixed_tasks.cacheHandles();
}

} // namespace stm32_core_os

namespace core_os {

using stm32_core_os::s_config;

// -- Boot info -----------------------------------------------------------------

bool resetWasCrash() { return s_config.boot.crashed; }

uint32_t loadCrashCount()
{
    const volatile auto *counter = s_config.crash_counter;
    if (!counter || counter->magic != stm32_core_os::kCrashMagic || counter->check != ~counter->count) {
        return 0U; // power-on: the memory holds garbage
    }
    return counter->count;
}

void storeCrashCount(uint32_t count)
{
    volatile auto *counter = s_config.crash_counter;
    if (!counter) {
        return;
    }
    counter->count = count;
    counter->check = ~count;
    counter->magic = stm32_core_os::kCrashMagic;
    // A reset may follow at once: drain the ECC write buffer, as the handoff does.
    __DSB();
    counter->ecc_flush = 0x5A5AA5A5U;
    __DSB();
    (void)counter->ecc_flush;
}

void reboot()
{
    if (s_config.reboot) {
        s_config.reboot();
    }
    for (;;) {
    }
}

FirmwareVersion firmwareVersion() { return s_config.version; }

// -- Capture memory ------------------------------------------------------------
// One dedicated ring outside the FreeRTOS heap (multi_controller/D-120), handed out whole.

size_t captureCapacity(size_t limit_bytes) { return std::min(s_config.capture_ring.size(), limit_bytes); }

bool captureUsesInternalRam() { return false; } // its own region: never the heap

void *captureAlloc(size_t bytes)
{
    if (bytes > s_config.capture_ring.size() || stm32_core_os::s_capture_taken.exchange(true)) {
        return nullptr;
    }
    return s_config.capture_ring.data();
}

void captureFree(void *ring)
{
    if (ring && ring == s_config.capture_ring.data()) {
        stm32_core_os::s_capture_taken.store(false);
    }
}

// -- Realtime guard ------------------------------------------------------------
// The guarded real-time checks run natively only, as on the S3.

bool enterRealtime(bool) noexcept { return false; }
void leaveRealtime(bool) noexcept {}
bool realtimeActive() noexcept { return false; }
void recordRealtimeViolation() noexcept {}
uint64_t realtimeViolations() noexcept { return 0; }

// -- System diagnostics --------------------------------------------------------

drivelink::protocol::CrashRecord lastCrashRecord() { return s_config.boot.record; }

drivelink::protocol::HeapStats heapStats()
{
    HeapStats_t stats{};
    vPortGetHeapStats(&stats); // one consistent heap_4 walk
    return {static_cast<uint32_t>(stats.xAvailableHeapSpaceInBytes),
            static_cast<uint32_t>(stats.xMinimumEverFreeBytesRemaining),
            static_cast<uint32_t>(stats.xSizeOfLargestFreeBlockInBytes)};
}

size_t fixedTaskStats(std::span<drivelink::protocol::TaskStats> rows)
{
    return stm32_core_os::s_fixed_tasks.stats(rows);
}

} // namespace core_os
