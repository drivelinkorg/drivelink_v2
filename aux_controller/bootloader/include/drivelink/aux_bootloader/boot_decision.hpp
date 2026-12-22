#pragma once

/// The bootloader's boot decision (aux_controller/D-25, aux_controller/D-26), pure: from the reset flags,
/// the request word and the installed-image record to one of
///
/// - **launch** the app at once (a Launch request: the app checked out just
///   before that reset);
/// - **hold** with a reason (an Enter request, no record, an interrupted
///   update, a bad image);
/// - **check the image** (its SHA-256 against the record), then either hold
///   or, after a pin reset alone, open the 200 ms **window** before starting
///   it, or start it.

#include <cstdint>

#include "drivelink/aux_bootloader/shared_block.hpp"
#include "drivelink/protocol/aux_link/update.hpp"

namespace drivelink::aux_bootloader {

namespace link = drivelink::protocol::aux_link;

/// The STM32F411's RCC_CSR reset flags (RM0383 Rev 4 §6.3.18).
namespace rcc_csr {
inline constexpr uint32_t kBorRstf = 1U << 25;
inline constexpr uint32_t kPinRstf = 1U << 26;
inline constexpr uint32_t kPorRstf = 1U << 27;
inline constexpr uint32_t kSftRstf = 1U << 28;
inline constexpr uint32_t kIwdgRstf = 1U << 29;
inline constexpr uint32_t kWwdgRstf = 1U << 30;
inline constexpr uint32_t kLpwrRstf = 1U << 31;
/// Every flag but PINRSTF.
inline constexpr uint32_t kOtherResets = kBorRstf | kPorRstf | kSftRstf | kIwdgRstf | kWwdgRstf | kLpwrRstf;
} // namespace rcc_csr

/// Only an external NRST pulse: PINRSTF with no power, software, watchdog or
/// low-power flag (aux_controller/D-26). An internal reset also drives NRST (RM0383 §6.1.2),
/// so PINRSTF alone is not enough.
constexpr bool pinResetOnly(uint32_t csr)
{
    return (csr & rcc_csr::kPinRstf) != 0U && (csr & rcc_csr::kOtherResets) == 0U;
}

/// The window an NRST pulse opens: the bootloader answers as program 1 with
/// hold reason Window and stays on any request but UPDATE_STATUS (aux_controller/D-26,
/// aux_controller/D-31).
inline constexpr uint32_t kWindowUs = 200'000U;

enum class Entry : uint8_t {
    Launch,     ///< start the app now (a Launch request)
    Hold,       ///< hold with `reason`
    CheckImage, ///< check the record and the image, then imageDecision()
};

struct EntryDecision {
    Entry entry = Entry::CheckImage;
    link::HoldReason reason = link::HoldReason::None;
    bool window = false; ///< a pin reset alone: open the window if the image checks out
};

EntryDecision entryDecision(uint32_t csr, Request request);

/// The MCU's reset flags.
class ResetFlags {
public:
    ResetFlags() = default;
    ResetFlags(const ResetFlags &) = delete;
    ResetFlags &operator=(const ResetFlags &) = delete;

    /// Read RCC_CSR, then clear its reset flags (RMVF).
    virtual uint32_t take() = 0;

protected:
    ~ResetFlags() = default;
};

struct BootStart {
    uint32_t csr = 0; ///< RCC_CSR as this boot read it
    EntryDecision decision;
};

/// The first step of every boot: take the request and the reset flags, then
/// decide. The flags pile up until RMVF or a power reset clears them, so the
/// Launch boot takes them too: the software reset that led to it would
/// otherwise hide the next NRST pulse from pinResetOnly() (aux_controller/D-31).
BootStart startBoot(SharedBlock &shared, ResetFlags &flags);

/// What the record log holds (record.hpp).
enum class RecordState : uint8_t {
    None,        ///< no record (never installed, or erased)
    Valid,       ///< an installed image's record
    Invalidated, ///< the newest record marks an update that began
};

/// Why to hold after the image check, or None to start (or window) the app.
/// `image_ok`: the image matches its record and its vector table can be started.
link::HoldReason imageDecision(RecordState record, bool image_ok);

} // namespace drivelink::aux_bootloader
