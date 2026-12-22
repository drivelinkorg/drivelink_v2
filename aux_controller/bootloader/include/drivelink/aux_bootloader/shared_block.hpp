#pragma once

/// The block of SRAM the F411's bootloader and app share (aux_controller/D-25, aux_controller/D-26): kept
/// across pin, software and watchdog resets because neither image's startup
/// clears it (`.noinit`, a fixed address outside both images' RAM; the
/// target's memory_map.json places it). After power-up it holds garbage, so
/// every field is checked before it is trusted.
///
/// - **The request word**: the app sets Enter (after its ENTER_BOOTLOADER
///   answer was acked) and resets; the bootloader sets Launch after it
///   checked the app and resets, so the app starts from a clean reset with
///   no peripheral the bootloader touched.
/// - **The handoff**: what the bootloader saw at the boot that decided to
///   start the app, for the app's boot line.
/// - **The session words** (aux_controller/D-13): the app's last session id.

#include <cstdint>

namespace drivelink::aux_bootloader {

/// What the next boot of the bootloader is asked to do.
enum class Request : uint32_t {
    None = 0,
    Enter = 0x52544E45U,  ///< "ENTR": hold in the bootloader (ENTER_BOOTLOADER)
    Launch = 0x4E55414CU, ///< "LAUN": start the app at once, it checked out just before the reset
};

inline constexpr uint32_t kHandoffMagic = 0x484C4244U; // "DBLH"

/// Handoff flags.
namespace handoff_flag {
inline constexpr uint32_t kWindow = 1U << 0;    ///< a pin reset opened the reset window
inline constexpr uint32_t kRequested = 1U << 1; ///< the app's ENTER_BOOTLOADER led here (BOOT_APP left)
inline constexpr uint32_t kInstalled = 1U << 2; ///< the bootloader installed an image before this launch
} // namespace handoff_flag

/// What the bootloader saw at the boot that decided to start the app.
struct Handoff {
    uint32_t magic = 0;
    uint32_t rcc_csr = 0;     ///< RCC_CSR as that boot read it (before it cleared the flags)
    uint32_t flags = 0;       ///< handoff_flag bits
    uint32_t sha_us = 0;      ///< how long the app's SHA-256 check took
    uint32_t image_size = 0;  ///< the bytes it checked
    uint32_t version = 0;     ///< the bootloader's VERSION: major << 16 | minor << 8 | patch
    uint32_t crc = 0;         ///< CRC-32 of the words above
};

struct SharedBlock {
    uint32_t request = 0;       ///< a Request
    uint32_t request_check = 0; ///< ~request: a request counts only with its check
    Handoff handoff;
    uint32_t session_magic = 0; ///< aux_controller/D-13: the app's session words
    uint32_t last_session = 0;
    uint32_t reserved[5] = {};
};

static_assert(sizeof(Handoff) == 28U);
static_assert(sizeof(SharedBlock) == 64U);

inline constexpr uint32_t packVersion(uint16_t major, uint16_t minor, uint16_t patch)
{
    return (static_cast<uint32_t>(major & 0xFFU) << 16) | (static_cast<uint32_t>(minor & 0xFFU) << 8) |
           (patch & 0xFFU);
}

/// Set the request the next boot reads.
void setRequest(SharedBlock &block, Request request);
/// The request in the block (None unless it is one with its check), cleared.
Request takeRequest(SharedBlock &block);

/// Write `handoff` with its magic and CRC.
void writeHandoff(SharedBlock &block, const Handoff &handoff);
/// The handoff, if its magic and CRC check out.
bool readHandoff(const SharedBlock &block, Handoff &out);
/// Forget the handoff (the bootloader does at every boot that does not launch).
void clearHandoff(SharedBlock &block);

} // namespace drivelink::aux_bootloader
