#pragma once

#include <cstddef>
#include <cstdint>
#include <array>

namespace stm32_boot {

inline constexpr uint32_t kHandoffMagic = 0x444C4837u;  // "DLH7"
inline constexpr uint32_t kHandoffCurrentVersion = 1u;
inline constexpr uint32_t kHandoffStartupVersion = 2u;
inline constexpr uint32_t kHandoffBootPolicyVersion = 3u;
inline constexpr uint32_t kHandoffNamedWatchdogVersion = 4u;
// v5 (multi_controller/D-116) adds the running image's ELF SHA-256, which the app publishes at
// startup, and the crashed image's, which recordCrash() copies from it.
inline constexpr uint32_t kHandoffCrashIdentityVersion = 5u;
// The legacy ECC flush word immediately follows the primary record. A
// different value there indicates a flushed backup at a fixed offset.
inline constexpr uint32_t kHandoffBackupMarker = 0x424B4837u;
inline constexpr uint32_t kHandoffBackupOffset = 32u;  // relative to ECC flush word
inline constexpr uint32_t kDfuRequestMagic = 0x524F4D44u;  // "ROMD"

enum class ResetIntent : uint32_t {
    None = 0u,
    RomGoNormalize = 1u,
    IntentionalRebootClearGuard = 2u,
    IntentionalRebootPreserveGuard = 3u,
    DfuRequest = 4u,
    FaultReset = 5u,
    SupervisorWatchdog = 6u,
};

inline constexpr uint32_t kBootFlagCurrentBootCrashed = 1u << 0;
inline constexpr uint32_t kBootFlagNamedWatchdog = 1u << 1;
// M9a: the loader's update engine was running when this record was written,
// and how many boots in a row it was cut short by a fault or watchdog reset
// (bits 8 to 11). The loader owns both; the app never writes them.
inline constexpr uint32_t kBootFlagLoaderEngine = 1u << 2;
inline constexpr uint32_t kBootFlagEngineFaultShift = 8u;
inline constexpr uint32_t kBootFlagEngineFaultMask = 0xFu << kBootFlagEngineFaultShift;
// M9c (multi_controller/D-150): the loader entered a recovery hold, and the 0.5 s window after
// a pin reset out of that hold in which a second pin reset requests ROM DFU.
// The loader owns both; power-on, software and watchdog resets clear them.
inline constexpr uint32_t kBootFlagLoaderHold = 1u << 3;
inline constexpr uint32_t kBootFlagDfuWindow = 1u << 4;
// M9c (multi_controller/D-154): this boot's update engine resumed an install or rollback that a
// reset cut short. Bits 16 to 18 hold the fw_update::Phase it resumed
// (Backup 2, Program 3, Rollback 5) and bits 20 to 27 the 128 KB sector. The
// loader writes them every boot the engine runs; the app reports them once.
inline constexpr uint32_t kBootFlagResumePhaseShift = 16u;
inline constexpr uint32_t kBootFlagResumePhaseMask = 0x7u << kBootFlagResumePhaseShift;
inline constexpr uint32_t kBootFlagResumeSectorShift = 20u;
inline constexpr uint32_t kBootFlagResumeSectorMask = 0xFFu << kBootFlagResumeSectorShift;
using WatchdogName = std::array<char, 16>;
using ElfDigest = std::array<uint8_t, 32>;

enum class CrashReason : uint32_t {
    None = 0u,
    HardFault = 1u,
    MemManage = 2u,
    BusFault = 3u,
    UsageFault = 4u,
    Watchdog = 5u,
    ClockInitFail = 6u,
    Assert = 7u,
    UnexpectedException = 8u,
};

struct CrashInfo {
    CrashReason reason = CrashReason::None;
    uint32_t pc = 0u;
    uint32_t lr = 0u;
    uint32_t psr = 0u;
    uint32_t cfsr = 0u;
    uint32_t hfsr = 0u;
    uint32_t mmfar = 0u;
    uint32_t bfar = 0u;
    uint32_t sp = 0u;
    uint32_t extra = 0u;
};

// Versioned loader-app handoff block in SRAM4 (first 4 KB, NOLOAD).
// All fields are 32-bit words so both sides write whole words before __DSB() + ECC flush.
struct alignas(4) HandoffBlock {
    uint32_t magic;
    uint32_t version;
    uint32_t size;
    uint32_t crc32;

    // v1 fixed payload (14 words = 56 bytes; v1 total = 18 words = 72 bytes).
    uint32_t dfu_request;
    uint32_t reset_flags;
    uint32_t crash_valid;
    uint32_t crash_reason;
    uint32_t crash_pc;
    uint32_t crash_lr;
    uint32_t crash_psr;
    uint32_t crash_cfsr;
    uint32_t crash_hfsr;
    uint32_t crash_mmfar;
    uint32_t crash_bfar;
    uint32_t crash_sp;
    uint32_t crash_extra;
    uint32_t flags;

    // Reserved for M7/M9 additions (boot count, starved-task name, etc.).
    uint32_t early_pending;
    uint32_t early_failures;
    uint32_t boot_seq;
    uint32_t crash_boot_seq;
    uint32_t reset_intent;
    uint32_t boot_flags;
    uint32_t crash_task[4];
    uint32_t bench_starve;
    uint32_t app_elf[8];   // v5: the launched image's ELF SHA-256, 0 until it publishes it
    uint32_t crash_elf[8]; // v5: app_elf when the crash was recorded
    uint32_t reserved[19];
};

static_assert(sizeof(HandoffBlock) == 256u);
static_assert((sizeof(HandoffBlock) % 4u) == 0u);
static_assert(offsetof(HandoffBlock, dfu_request) == 16u);
static_assert(offsetof(HandoffBlock, reset_flags) == 20u);
static_assert(offsetof(HandoffBlock, crash_valid) == 24u);
static_assert(offsetof(HandoffBlock, early_pending) == 72u);
static_assert(offsetof(HandoffBlock, boot_seq) == 80u);

inline constexpr uint32_t kHandoffV1Size = static_cast<uint32_t>(offsetof(HandoffBlock, early_pending));
inline constexpr uint32_t kHandoffStartupSize = static_cast<uint32_t>(offsetof(HandoffBlock, boot_seq));
inline constexpr uint32_t kHandoffBootPolicySize = static_cast<uint32_t>(offsetof(HandoffBlock, crash_task));
inline constexpr uint32_t kHandoffNamedWatchdogSize = static_cast<uint32_t>(offsetof(HandoffBlock, app_elf));
inline constexpr uint32_t kHandoffCrashIdentitySize = static_cast<uint32_t>(offsetof(HandoffBlock, reserved));
inline constexpr uint32_t kHandoffMaxSize = static_cast<uint32_t>(sizeof(HandoffBlock));

uint32_t computeHandoffCrc32(const HandoffBlock& block, uint32_t size_bytes);
void refreshHandoffCrc(HandoffBlock& block);

void initEmptyHandoff(HandoffBlock& block, uint32_t reset_flags);
void upgradeHandoffToBootPolicy(HandoffBlock& block);
void upgradeHandoffToNamedWatchdog(HandoffBlock& block);
void upgradeHandoffToCrashIdentity(HandoffBlock& block);
bool validateHandoff(const HandoffBlock& block);

// Compute the pre-exception stack pointer from the stacked frame address, EXC_RETURN
// (bit 4 == 0 signals the 26-word extended FPU frame), and stacked xPSR (bit 9 signals
// hardware 8-byte stack alignment padding).
constexpr uint32_t computeUnstackedSp(uint32_t frame_addr, uint32_t exc_return, uint32_t stacked_psr) {
    const uint32_t frame_bytes = ((exc_return & 0x10u) == 0u) ? 104u : 32u;
    const uint32_t align_pad = ((stacked_psr & (1u << 9)) != 0u) ? 4u : 0u;
    return frame_addr + frame_bytes + align_pad;
}

// Validates and copies a v1 or newer block while preserving its version, size,
// and any trailing fields beyond v1 (zeroing bytes after raw.size); returns false if invalid.
bool decodeHandoff(const HandoffBlock& raw, HandoffBlock& out);

bool isDfuRequested(const HandoffBlock& block);
void setDfuRequest(HandoffBlock& block);
void clearDfuRequest(HandoffBlock& block);

inline constexpr uint32_t kEarlyFailureLimit = 3;
bool countStartupFailure(HandoffBlock& block, bool crash_reset);
void markStartupPending(HandoffBlock& block);
void markStartupHealthy(HandoffBlock& block);

void setResetFlags(HandoffBlock& block, uint32_t reset_flags);

void recordCrash(HandoffBlock& block, const CrashInfo& info);
bool readCrash(const HandoffBlock& block, CrashInfo& out);
WatchdogName readWatchdogName(const HandoffBlock& block);
// The running image publishes its ELF SHA-256 (v5); the loader clears it at
// each launch, so a crash before publication records zero (unknown).
void setAppElf(HandoffBlock& block, const ElfDigest& elf);
void clearAppElf(HandoffBlock& block);
// The crashed image's ELF SHA-256; zero for a v4 record or an unknown image.
ElfDigest readCrashElf(const HandoffBlock& block);
void clearCrash(HandoffBlock& block);

// Whole-word copy helper to/from volatile SRAM4 handoff storage.
void copyHandoffFromVolatile(const volatile HandoffBlock& src, HandoffBlock& dst);

// The caller supplies ordered, durable whole-word writes. A valid primary
// always wins. Only publish a backup marker after its payload is durable.
template <typename WriteWords>
void publishHandoff(volatile HandoffBlock& primary, volatile HandoffBlock& backup,
                    volatile uint32_t* marker, const HandoffBlock& next, WriteWords write)
{
    HandoffBlock previous{};
    copyHandoffFromVolatile(primary, previous);
    constexpr size_t words = sizeof(HandoffBlock) / sizeof(uint32_t);
    if (validateHandoff(previous)) {
        write(reinterpret_cast<volatile uint32_t*>(&backup),
              reinterpret_cast<const uint32_t*>(&previous), words);
        write(marker, &kHandoffBackupMarker, 1);
    }
    auto* dest = reinterpret_cast<volatile uint32_t*>(&primary);
    const auto* source = reinterpret_cast<const uint32_t*>(&next);
    constexpr uint32_t invalid = 0;
    write(dest, &invalid, 1);
    // codeql[cpp/suspicious-pointer-scaling] the block is copied word by word
    write(dest + 1, source + 1, words - 1);
    write(dest, source, 1);
}

bool recoverHandoff(const volatile HandoffBlock& primary, const volatile HandoffBlock& backup,
                    const volatile uint32_t& marker, HandoffBlock& out);

}  // namespace stm32_boot
