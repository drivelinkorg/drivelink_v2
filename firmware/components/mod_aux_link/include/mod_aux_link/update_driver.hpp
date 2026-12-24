#pragma once

/// DriveLink's side of an aux firmware update (docs/protocol/aux-link.md
/// "Updates", docs/protocol/aux-update.md): which request to send next, and
/// what each answer means. Pure C++ over `core::AuxUpdateJob`.
///
/// `AuxLinkEngine` runs it: the engine keeps the session, sends one request
/// at a time and repeats a stalled one; the driver takes the place of HELLO,
/// CONFIGURE and START while a job is active. Every aux link v4 request is
/// answered at once, so the driver never waits on the bus: it asks
/// UPDATE_STATUS while the aux erases or verifies (aux_controller/D-37).
///
/// The course of an update:
///   1. HELLO. Another MCU or board ends the job before anything changes. An
///      app gets ENTER_BOOTLOADER and resets into its bootloader.
///   2. PIN_DRIVE, once per session: the engine fills in the link pins' levels,
///      and goes on without them when the aux doesn't take it.
///      UPDATE_STATUS (the hold reason, and whether this job's update still
///      stands), then UPDATE_BEGIN, which resumes the same image.
///   3. UPDATE_WRITE from the job's ring, up to 1020 bytes each.
///   4. Once the host asked to finish and every byte is acknowledged:
///      UPDATE_FINISH, UPDATE_STATUS until installed, BOOT_APP, and the new
///      app's HELLO.
///
/// - **A silent aux** (aux_controller/D-39): no answer for `kSilentUs` pulses
///   NRST when the node has the line, up to `kMaxPulses` times. The first
///   request after a pulse is ENTER_BOOTLOADER, which holds the bootloader's
///   200 ms window. Without the line, or after the last pulse: Unreachable.
/// - **A lost session** starts over at HELLO. The aux keeps its place unless
///   it reset; if it lost bytes the host no longer has, the job ends in
///   LinkLost and the host begins again.
/// - **An abort** before UPDATE_BEGIN starts the aux's app again. After it
///   the aux stays in its bootloader, with nothing to start.
/// - **A refused UPDATE_BEGIN** (an image that doesn't fit) erased nothing:
///   the aux's app starts again before the job ends.
///
/// Threads: the node's loop only. No allocation, blocking or unbounded work.

#include <cstdint>
#include <span>

#include "core/aux_update.hpp"
#include "drivelink/protocol/aux_link/session.hpp"
#include "drivelink/protocol/aux_link/update.hpp"
#include "mod_aux_link/reset_line.hpp"

namespace mod_aux_link {

class UpdateDriver {
public:
    /// An aux that answers nothing for this long is hung or absent.
    static constexpr int64_t kSilentUs = 1'000'000;
    /// The same while the aux restarts: the F411's bootloader reads back a
    /// whole image (464 KB, about 0.9 s) before it serves the link.
    static constexpr int64_t kRestartUs = 3'000'000;
    /// Slow loops get at least this many ticks instead: a session and a
    /// request take several.
    static constexpr int64_t kSilentTicks = 64;
    /// How long NRST is held low (at least one tick).
    static constexpr int64_t kPulseUs = 10'000;
    static constexpr unsigned kMaxPulses = 3;
    /// How often UPDATE_STATUS is asked while the aux works.
    static constexpr int64_t kPollUs = 10'000;
    /// While it waits for the host's bytes, this often: it notices a silent
    /// aux, and one that restarted.
    static constexpr int64_t kIdlePollUs = 250'000;
    /// An app that refuses ENTER_BOOTLOADER, or an aux whose update keeps
    /// starting over, is asked this often in all.
    static constexpr unsigned kMaxTries = 5;
    /// BOOT_APP is sent this often in all: an aux that didn't see its answer
    /// arrive never restarted.
    static constexpr unsigned kMaxBoots = 3;

    /// The next request; id 0 for none now. PIN_DRIVE comes without its body,
    /// which the engine makes. Another `body` stays valid until the request is answered.
    struct Request {
        uint8_t id = 0;
        std::span<const uint8_t> body;
    };

    /// Take `job`, which is active. `reset` may be null.
    void start(core::AuxUpdateJob &job, hw::ResetLine *reset, int64_t now_us);
    /// Take a recovery's `job` once its bootloader is written and the aux
    /// restarts: any program's HELLO ends it.
    void startRecovered(core::AuxUpdateJob &job, int64_t now_us);
    bool active() const { return m_job != nullptr; }
    /// The board the job is for, which the aux's HELLO matched (while active).
    uint16_t boardId() const { return m_job->begin().target.board_id; }
    /// NRST is held low.
    bool holdingReset() const { return m_pulse == Pulse::Held; }

    /// Once a tick, before next(): timeouts, NRST and an abort.
    void tick(int64_t now_us, uint32_t period_us);
    /// The engine has a new session: what was under way is lost.
    void sessionStarted();
    /// No request is under way: the next one.
    Request next(int64_t now_us);
    /// The aux answered `request`.
    void answered(uint8_t request, std::span<const uint8_t> body, int64_t now_us);
    /// The aux answered REJECTED (`reason`) or UNSUPPORTED.
    void refused(uint8_t request, bool unsupported, uint8_t reason, int64_t now_us);

private:
    using State = core::AuxUpdateJob::State;
    using Error = core::AuxUpdateJob::Error;

    enum class Step : uint8_t {
        Hello,      ///< who answers
        Enter,      ///< ENTER_BOOTLOADER
        AwaitReset, ///< the aux restarts: wait for its new session
        Drives,     ///< PIN_DRIVE
        Survey,     ///< UPDATE_STATUS: does this job's update stand
        Begin,      ///< UPDATE_BEGIN
        Work,       ///< UPDATE_STATUS until erased, or after a refused write
        Stream,     ///< UPDATE_WRITE, then UPDATE_FINISH
        Verify,     ///< UPDATE_STATUS until installed
        BootApp,    ///< BOOT_APP
        Leave,      ///< BOOT_APP after an abort or a refused UPDATE_BEGIN
    };
    enum class Pulse : uint8_t { None, Held, Released };

    void onHello(std::span<const uint8_t> body);
    void onReport(std::span<const uint8_t> body, int64_t now_us);
    /// False when the answer can't be read, which ends the update.
    bool readAck(uint8_t request, std::span<const uint8_t> body, drivelink::protocol::aux_link::UpdateAck &ack);
    void onBegin(std::span<const uint8_t> body, int64_t now_us);
    void onWrite(std::span<const uint8_t> body, int64_t now_us);
    void onResult(uint8_t request, std::span<const uint8_t> body, int64_t now_us);
    /// The aux takes bytes from `offset`.
    void receive(uint32_t offset);
    void auxFailed(const drivelink::protocol::aux_link::UpdateReport &report);
    void poll(Step step, int64_t now_us);
    Request nextWrite();
    void awaitRestart(int64_t now_us);
    void silent(int64_t now_us);
    /// End the job: Idle after an abort, Done, or an error.
    void end(State state);
    void fail(Error error, uint32_t detail = 0);
    void refusedBy(uint8_t request, uint8_t answer);
    static uint32_t refusal(uint8_t request, uint8_t answer) { return (static_cast<uint32_t>(request) << 8U) | answer; }
    /// The end after Leave: Idle, or the refusal it began with.
    void left();

    core::AuxUpdateJob *m_job = nullptr;
    hw::ResetLine *m_reset = nullptr;
    Step m_step = Step::Hello;
    Pulse m_pulse = Pulse::None;
    unsigned m_pulses = 0;
    unsigned m_tries = 0;
    unsigned m_drive_tries = 0; ///< PIN_DRIVEs since the last UPDATE_STATUS answer
    unsigned m_boots = 0;    ///< BOOT_APPs accepted
    uint32_t m_refusal = 0;  ///< a refused UPDATE_BEGIN's error detail
    bool m_drives_done = false; ///< PIN_DRIVE is answered in this session
    bool m_entered = false;  ///< ENTER_BOOTLOADER went out: the app may have left
    bool m_begun = false;    ///< UPDATE_BEGIN went out: the old image may be gone
    bool m_acked = false;    ///< the aux answered it: its report is about this job
    bool m_leaving = false;  ///< Leave's BOOT_APP is accepted: the next session ends the job
    bool m_received = false; ///< the job reached Receiving
    bool m_booting = false;  ///< BOOT_APP accepted: the next app HELLO ends the job
    bool m_recovered = false; ///< so does the bootloader's: it was just written
    int64_t m_heard_us = 0;  ///< the last answer, or the start of a wait
    int64_t m_limit_us = kSilentUs;
    int64_t m_release_us = 0;
    int64_t m_not_before_us = 0;
    uint32_t m_write_len = 0;
};

} // namespace mod_aux_link
