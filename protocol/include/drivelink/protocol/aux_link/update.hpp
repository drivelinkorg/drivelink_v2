#pragma once

/// Bootloader and update messages (aux link v4, docs/protocol/aux-link.md
/// "Bootloader and updates"): ENTER_BOOTLOADER and the five update requests
/// an aux bootloader serves. Every update request is answered at once; flash
/// work runs between exchanges and UPDATE_STATUS reports it. Bodies are
/// little-endian and decoded at their exact length. ENTER_BOOTLOADER,
/// UPDATE_FINISH, UPDATE_STATUS and BOOT_APP requests have empty bodies
/// (decodeEmptyRequest), as has the ENTER_BOOTLOADER response.

#include <array>
#include <cstddef>
#include <cstdint>

#include "drivelink/protocol/aux_link/mailbox.hpp"
#include "drivelink/protocol/aux_link/session.hpp"

namespace drivelink::protocol::aux_link {

/// The six requests of aux link v4 (their responses are `request | 0x80`).
namespace msg {
enum : uint8_t {
    kEnterBootloaderRequest = 0x07,
    kUpdateBeginRequest = 0x08,
    kUpdateWriteRequest = 0x09,
    kUpdateFinishRequest = 0x0A,
    kUpdateStatusRequest = 0x0B,
    kBootAppRequest = 0x0C,
    kEnterBootloaderResponse = kEnterBootloaderRequest | kResponseBit,
    kUpdateBeginResponse = kUpdateBeginRequest | kResponseBit,
    kUpdateWriteResponse = kUpdateWriteRequest | kResponseBit,
    kUpdateFinishResponse = kUpdateFinishRequest | kResponseBit,
    kUpdateStatusResponse = kUpdateStatusRequest | kResponseBit,
    kBootAppResponse = kBootAppRequest | kResponseBit,
};

/// ENTER_BOOTLOADER and the five update requests (0x07..0x0C).
constexpr bool isProgramRequest(uint8_t id) { return id >= kEnterBootloaderRequest && id <= kBootAppRequest; }
} // namespace msg

/// The first byte of every update answer. Wire values; never renumber.
enum class [[nodiscard]] UpdateStatus : uint8_t {
    Accepted = 0, ///< done, or the work started (UPDATE_STATUS reports it)
    Busy = 1,     ///< earlier work still runs: poll UPDATE_STATUS and send it again
    Offset = 2,   ///< not at next_offset, or past the image's size (the answer carries next_offset)
    Hash = 3,     ///< the image does not match its SHA-256
    Image = 4,    ///< a size the aux can't hold, or an image it can't run (target, descriptor)
    State = 5,    ///< not in this state (no update begun, no valid image for BOOT_APP)
    Flash = 6,    ///< the flash reported an error
};

constexpr bool isUpdateStatus(uint8_t value) { return value <= 6U; }

/// Where an update stands (UPDATE_STATUS). Wire values; never renumber.
enum class UpdateState : uint8_t {
    Idle = 0,        ///< no update since the bootloader started
    Erasing = 1,     ///< UPDATE_BEGIN's sectors are being erased
    Receiving = 2,   ///< waiting for UPDATE_WRITE at next_offset, or UPDATE_FINISH
    Programming = 3, ///< an UPDATE_WRITE's bytes are being programmed
    Verifying = 4,   ///< UPDATE_FINISH's read-back and checks run
    Installed = 5,   ///< the image checked out and its record is written
    Error = 6,       ///< the update stopped (error); a new UPDATE_BEGIN starts over
};

constexpr bool isUpdateState(uint8_t value) { return value <= 6U; }

/// Why the bootloader holds instead of starting the app. Wire values; never
/// renumber. Also the argument of DriveLink's BootloaderHold diag record.
enum class HoldReason : uint8_t {
    None = 0,        ///< not holding (an app's answer; never sent by a holding bootloader)
    Requested = 1,   ///< ENTER_BOOTLOADER asked it to stay
    Window = 2,      ///< the reset window after an NRST pulse: it starts the app unless asked to stay
    NoRecord = 3,    ///< no installed-image record
    BadImage = 4,    ///< the recorded image fails its SHA-256 or can't be started
    Interrupted = 5, ///< an update began and did not finish
};

constexpr bool isHoldReason(uint8_t value) { return value <= 5U; }

/// Why an update stopped (UPDATE_STATUS). Wire values; never renumber.
enum class UpdateError : uint8_t {
    None = 0,
    Offset = 1, ///< the image ended short of its size
    Hash = 2,   ///< the read-back does not match the SHA-256 of UPDATE_BEGIN
    Image = 3,  ///< no app descriptor, one for another MCU or board, or a vector table that can't be started
    Flash = 4,  ///< an erase or program failed (flash_sr holds FLASH_SR)
};

constexpr bool isUpdateError(uint8_t value) { return value <= 4U; }

/// The most image bytes one UPDATE_WRITE carries: a whole message less its offset.
inline constexpr size_t kMaxUpdateWriteBytes = kMaxMessageBytes - 4U; // 1020

// ---- UPDATE_BEGIN ------------------------------------------------------------

struct UpdateBegin {
    uint32_t size = 0; ///< image bytes, at least 1 (the aux checks its own limit)
    std::array<uint8_t, 32> sha256{};
    bool operator==(const UpdateBegin &) const = default;
};

inline constexpr size_t kUpdateBeginBytes = 36;

size_t encodeUpdateBegin(const UpdateBegin &begin, uint8_t *out, size_t capacity);
/// False on a wrong length or a size of 0.
bool decodeUpdateBegin(const uint8_t *data, size_t len, UpdateBegin &begin);

// ---- UPDATE_WRITE ------------------------------------------------------------

/// A view of the request body: `bytes` points into the decoded buffer.
struct UpdateWrite {
    uint32_t offset = 0;
    const uint8_t *bytes = nullptr;
    size_t len = 0; ///< 1..kMaxUpdateWriteBytes
};

/// @return 4 + len, or 0 for no bytes, more than kMaxUpdateWriteBytes or a small buffer.
size_t encodeUpdateWrite(uint32_t offset, const uint8_t *bytes, size_t len, uint8_t *out, size_t capacity);
/// False on fewer than 5 or more than kMaxMessageBytes bytes.
bool decodeUpdateWrite(const uint8_t *data, size_t len, UpdateWrite &write);

// ---- Answers -----------------------------------------------------------------

/// The answer to UPDATE_BEGIN and UPDATE_WRITE: the status and the offset the
/// aux expects next (where a resumed or refused update goes on).
struct UpdateAck {
    UpdateStatus status = UpdateStatus::Accepted;
    uint32_t next_offset = 0;
    bool operator==(const UpdateAck &) const = default;
};

inline constexpr size_t kUpdateAckBytes = 5;

size_t encodeUpdateAck(const UpdateAck &ack, uint8_t *out, size_t capacity);
bool decodeUpdateAck(const uint8_t *data, size_t len, UpdateAck &ack);

/// The answer to UPDATE_FINISH and BOOT_APP: the status alone (one byte).
size_t encodeUpdateResult(UpdateStatus status, uint8_t *out, size_t capacity);
bool decodeUpdateResult(const uint8_t *data, size_t len, UpdateStatus &status);

// ---- UPDATE_STATUS -------------------------------------------------------------

struct UpdateReport {
    UpdateStatus status = UpdateStatus::Accepted; ///< always Accepted from a bootloader
    UpdateState state = UpdateState::Idle;
    HoldReason hold_reason = HoldReason::None;
    uint32_t size = 0;        ///< UPDATE_BEGIN's size, 0 before one
    uint32_t next_offset = 0; ///< the bytes programmed and checked so far
    uint8_t erase_done = 0;   ///< sectors erased of erase_total
    uint8_t erase_total = 0;  ///< sectors UPDATE_BEGIN's size needs
    UpdateError error = UpdateError::None;
    uint32_t flash_sr = 0; ///< the flash status register's error bits at the last flash error
    bool operator==(const UpdateReport &) const = default;
};

inline constexpr size_t kUpdateReportBytes = 18;

size_t encodeUpdateReport(const UpdateReport &report, uint8_t *out, size_t capacity);
/// False on a wrong length or an unknown status, state, hold reason or error.
bool decodeUpdateReport(const uint8_t *data, size_t len, UpdateReport &report);

} // namespace drivelink::protocol::aux_link
