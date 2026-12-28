#pragma once

/// The program hook of LinkSlave (aux link v4, docs/protocol/aux-link.md
/// "Bootloader and updates"): who answers ENTER_BOOTLOADER and the five
/// update requests (0x07..0x0C), and whether HELLO reports the app or the
/// bootloader. A LinkSlave without one answers the six requests UNSUPPORTED
/// (the S3 aux, which has no bootloader).
///
/// - **The app** (AppProgramHandler) answers ENTER_BOOTLOADER and, once the
///   master has acknowledged that answer in full, asks its BootloaderEntry to
///   reset into the bootloader; it refuses the update requests (REJECTED,
///   wrong state). LinkSlave refuses ENTER_BOOTLOADER itself (REJECTED,
///   wrong state) while a started configuration has a motor released, as it
///   refuses CONFIGURE.
/// - **The bootloader** (aux_controller/bootloader/) reports `program = 1`,
///   serves the update requests and runs its flash work in poll(); LinkSlave
///   then refuses CONFIGURE, START and the closed-loop requests (REJECTED,
///   wrong state) and reports no channels in HELLO.
///
/// Pure C++20; the handler is called from the context that calls LinkSlave.

#include <cstddef>
#include <cstdint>
#include <span>

#include "drivelink/aux_common/time.hpp"
#include "drivelink/protocol/aux_link/session.hpp"
#include "drivelink/protocol/aux_link/update.hpp"

namespace drivelink::aux_common {

namespace link = drivelink::protocol::aux_link;

/// A handler's answer to one request.
struct ProgramAnswer {
    enum class Kind : uint8_t {
        Response, ///< `len` body bytes in `out`, sent as the request's response id
        Rejected, ///< REJECTED with `reason`
    };
    Kind kind = Kind::Response;
    size_t len = 0;
    link::RejectReason reason = link::RejectReason::WrongState;
    /// Call responseDelivered() once the master has acknowledged this
    /// response's last fragment.
    bool notify_delivery = false;

    // NOLINTNEXTLINE(bugprone-invalid-enum-default-initialization): a response has no reason, and nobody reads it
    static ProgramAnswer respond(size_t n, bool notify = false) { return {Kind::Response, n, {}, notify}; }
    static ProgramAnswer reject(link::RejectReason why) { return {Kind::Rejected, 0, why, false}; }
};

class ProgramHandler {
public:
    ProgramHandler() = default;
    ProgramHandler(const ProgramHandler &) = delete;
    ProgramHandler &operator=(const ProgramHandler &) = delete;

    /// What HELLO reports.
    virtual link::Program program() const = 0;
    /// Answer one of the requests 0x07..0x0C; the response body goes in `out`.
    virtual ProgramAnswer handle(uint8_t request_id, const uint8_t *body, size_t len, std::span<uint8_t> out,
                                 TimeUs now) = 0;
    /// The master acknowledged the whole response to `request_id` (one that
    /// asked for it). It may reset the MCU.
    virtual void responseDelivered(uint8_t request_id, TimeUs now) = 0;
    /// Bounded work between exchanges, from LinkSlave::poll().
    virtual void poll(TimeUs /*now*/) {}

protected:
    ~ProgramHandler() = default;
};

/// How the app reaches its bootloader: a target sets the request word the
/// bootloader reads and resets the MCU (outputs go to their reset state).
class BootloaderEntry {
public:
    BootloaderEntry() = default;
    BootloaderEntry(const BootloaderEntry &) = delete;
    BootloaderEntry &operator=(const BootloaderEntry &) = delete;

    virtual void enterBootloader() = 0;

protected:
    ~BootloaderEntry() = default;
};

/// The app's handler: ENTER_BOOTLOADER answered, then the entry once acked;
/// the update requests refused with wrong state.
class AppProgramHandler final : public ProgramHandler {
public:
    explicit AppProgramHandler(BootloaderEntry &entry) : m_entry(entry) {}

    link::Program program() const override { return link::Program::App; }
    ProgramAnswer handle(uint8_t request_id, const uint8_t *body, size_t len, std::span<uint8_t> out,
                         TimeUs now) override;
    void responseDelivered(uint8_t request_id, TimeUs now) override;

private:
    BootloaderEntry &m_entry;
};

} // namespace drivelink::aux_common
