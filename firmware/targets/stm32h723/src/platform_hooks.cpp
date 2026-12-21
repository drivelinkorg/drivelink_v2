// The H723's hooks for the shared CoreLink and diag backends (multi_controller/D-118), and its
// reboot paths through the loader.

#include "platform_hooks.hpp"

#include <atomic>
#include <cstring>

#include "FreeRTOS.h"
#include "task.h"

#include "core/cpu_load.hpp"
#include "core_link_platform.hpp"
#include "core_os/clock.hpp"
#include "diag_platform.hpp"
#include "stm32_boot/boot_policy.hpp"
#include "stm32_boot/handoff.hpp"
#include "stm32_cm7/sram_retention.hpp"
#include "stm32_core_os/core_os_stm32.hpp"
#include "stm32_nor/error_code.hpp"
#include "stm32h7xx.h"
#include "target/memory_map.hpp"

namespace target_stm32h723 {
namespace {

std::atomic<bool> s_to_loader{false};

[[noreturn]] void resetWith(void (*prepare)(stm32_boot::HandoffBlock &))
{
    namespace mem = target_stm32h723::mem;
    __disable_irq();
    stm32_boot::HandoffBlock block{};
    if (!stm32_cm7::readHandoffBlock(*mem::handoffBlock(), block, mem::eccFlushWord())) {
        stm32_boot::initEmptyHandoff(block, 0u);
    }
    prepare(block);
    stm32_cm7::writeHandoffBlock(*mem::handoffBlock(), block, mem::eccFlushWord());
    NVIC_SystemReset();
    for (;;) {
    }
}

} // namespace

void rebootThroughLoader()
{
    if (s_to_loader.load()) {
        resetWith(&stm32_boot::prepareDfuRequest);
    }
    resetWith([](stm32_boot::HandoffBlock &block) { stm32_boot::prepareIntentionalReboot(block); });
}

void rebootToLoaderNext() { s_to_loader.store(true); }

void requestDfuAndReset() { resetWith(&stm32_boot::prepareDfuRequest); }

core_os::FirmwareVersion parseFirmwareVersion(const char *text)
{
    uint16_t parts[3]{};
    for (auto &part : parts) {
        uint32_t value = 0;
        bool digits = false;
        while (*text >= '0' && *text <= '9') {
            value = value * 10u + static_cast<uint32_t>(*text++ - '0');
            digits = true;
            if (value > 0xFFFFu) {
                return {};
            }
        }
        part = digits ? static_cast<uint16_t>(value) : 0;
        if (*text != '.') {
            break;
        }
        ++text;
    }
    return {parts[0], parts[1], parts[2]};
}

} // namespace target_stm32h723

namespace core::platform {

void benchCrash()
{
    // A HardFault from this PC: the fault handler records it with the crash
    // ELF SHA, as for a real fault (multi_controller/D-116).
    __asm volatile("udf #0");
    for (;;) {
    }
}

void prepareRebootToLoader() { target_stm32h723::rebootToLoaderNext(); }

std::array<uint8_t, 2> sampleCpuLoad(int64_t now_us)
{
    static CpuLoadSampler sampler; // core_cfg task only
    // One core: core 1 reads 255 (unavailable).
    const auto load = sampler.sample(static_cast<uint32_t>(now_us),
                                     {static_cast<uint32_t>(ulTaskGetIdleRunTimeCounter()), 0});
    return {load[0], 255};
}

} // namespace core::platform

namespace diag::platform {

uint64_t nowUs() { return static_cast<uint64_t>(core_os::nowUs()); }

uint8_t resetReason() { return static_cast<uint8_t>(stm32_core_os::bootReport().reason); }

std::string_view firmwareVersion() { return DRIVELINK_H723_VERSION; }

drivelink::protocol::defs::ErrorCategory errorCategory(int32_t raw)
{
    // The H723's errors are errno-like: littlefs codes (storage), the TIM
    // driver's -16 and -22 (stm32_tim), or -1 (everything else). A failed NOR
    // operation in the KV store is -100 or below (stm32_nor::errorCode()).
    using Category = drivelink::protocol::defs::ErrorCategory;
    if (stm32_nor::isErrorCode(raw)) {
        return Category::Io;
    }
    switch (raw) {
        case 0: return Category::Ok;
        case -2: return Category::NotFound;      // LFS_ERR_NOENT
        case -5: return Category::Io;            // LFS_ERR_IO
        case -84: return Category::Io;           // LFS_ERR_CORRUPT
        case -12: return Category::NoMem;        // LFS_ERR_NOMEM
        case -16: return Category::Busy;         // stm32_tim::kErrBusy (EBUSY)
        case -22: return Category::InvalidArg;   // LFS_ERR_INVAL, stm32_tim::kErrInvalidArg
        case -28: return Category::NoMem;        // LFS_ERR_NOSPC
        default: return Category::Fail;
    }
}

} // namespace diag::platform
