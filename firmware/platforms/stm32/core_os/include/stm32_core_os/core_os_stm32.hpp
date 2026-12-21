#pragma once

// What the H723's core_os backend needs from its target before Core starts:
// retained storage, the boot report from the loader's handoff, the capture
// ring and the reboot paths. The target calls configure() once, from main,
// before any core_os call below runs.

#include <cstdint>
#include <span>

#include "core_os/boot_info.hpp"
#include "drivelink/protocol/sha256.hpp"
#include "stm32_core_os/crash_report.hpp"

namespace stm32_core_os {

/// Retained words that survive every reset but a power-on (SRAM4), and the
/// word written after them to drain SRAM4's ECC write buffer before a reset.
struct RetainedCrashCounter {
    uint32_t magic;
    uint32_t count;
    uint32_t check;
    uint32_t ecc_flush;
};
static_assert(sizeof(RetainedCrashCounter) == 16);

struct CoreOsConfig {
    volatile RetainedCrashCounter *crash_counter = nullptr;
    BootReport boot{};                     ///< this boot's reset reason and crash record
    core_os::FirmwareVersion version{};    ///< the root VERSION
    std::span<uint8_t> capture_ring{};     ///< dedicated capture memory, outside the heap
    void (*reboot)() = nullptr;            ///< intentional reboot through the loader
};

void configure(const CoreOsConfig &config);

/// This boot's report, as configure() was given it.
const BootReport &bootReport();

/// The running image's identity for OTA STATUS (its app descriptor's ELF
/// SHA-256 and version), before Core starts.
void setRunningImage(const drivelink::protocol::Sha256Digest &elf, const char *version);

/// Look up the fixed tasks' handles once they all exist (multi_controller/D-115): after the
/// Reporter starts. Before it, GetTaskStats looks them up by name.
void cacheFixedTaskHandles();

} // namespace stm32_core_os
