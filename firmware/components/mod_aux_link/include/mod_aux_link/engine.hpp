#pragma once

/// The aux link node's protocol engine (docs/protocol/aux-link.md,
/// README.md): DriveLink's side of one aux link,
/// pure C++ over the bus API. It knows nothing of the core: the `link.aux`
/// instance (`module.cpp`) binds its params and signals, turns its state and
/// events into diag codes and calls it from the loop.
///
/// Each tick of the node's loop:
///   1. `poll(now)` at tick start: the reply of the exchange started last
///      tick. A reply that did not finish, fails a check or does not echo the
///      previous request's SEQ is a **lost cycle**. An exchange the bus still
///      has pending is polled again each tick, and no new one starts until it
///      ends; its late reply is discarded.
///   2. the module ticks (aux types read `reading()` and write their slots);
///   3. `startExchange(now)` at the end of the tick: the next cyclic exchange
///      with this tick's commands, and the mailbox frame after it in the same
///      transfer when the previous command announced one.
///
/// The session: commands carry the new-session flag until a reply echoes
/// one; then HELLO, PIN_DRIVE (the drive levels of the aux's pins), CONFIGURE
/// (a new epoch each time) and START over the mailbox, one request at a time, each sent again after
/// `kRequestStallExchanges` mailbox exchanges without progress and given up
/// after `kRequestAttempts` sends. After START Ok one more command goes out
/// in the old layout without the mailbox flag, then the switch transfer in
/// the new layout, whose reply is ignored. A node without channels skips
/// CONFIGURE and START: it runs cyclic on the empty image once a reply shows
/// that the link works at the new levels.
///
/// An aux that doesn't take PIN_DRIVE runs at its default levels
/// (`driveNotApplied()`, pin_drive/D-29).
///
/// An aux whose HELLO reports its bootloader (program 1, aux link v4, aux_controller/D-28)
/// gets no CONFIGURE: the node sends PIN_DRIVE for the link pins once per
/// session, asks UPDATE_STATUS for the hold reason, keeps
/// the empty image, and asks HELLO again every `kBootloaderRetryUs` until
/// the app answers. A hold other than the reset window (which starts the app
/// by itself) is `auxInBootloader()`, which only the app's HELLO clears.
///
/// During a firmware update (`startUpdate()`) the session carries the
/// `UpdateDriver`'s requests in place of HELLO, CONFIGURE and START, with the
/// same retries, on the empty image. The link is not cyclic until the update
/// has ended and a new session is up.
///
/// Running, it restarts the session on a new aux session id, on an empty or
/// unconfigured reply after a good reply in the new epoch, and after no good
/// reply for the effective timeout. REJECTED, a refused channel or START, a
/// malformed or mismatched HELLO hold the link down for `kRetryHoldUs`, then
/// restart it. Armed, the timeout, an aux reset and the reply flags
/// (watchdog tripped, unconfigured, another epoch) also report a lost link.
///
/// Armed implies cyclic (aux-link.md "DriveLink's side"): armed while the link is not
/// cyclic reports a lost link at every poll, and CONFIGURE and START go out
/// only while disarmed. A HELLO answered while armed waits for the disarm; a
/// CONFIGURE or START answered, or a START switch due, while armed holds the
/// link down (the empty image drops what the aux holds) and starts over.
///
/// Threads: everything runs in the node's loop, except the command slots
/// (`setDuty`, `setServo`, `setForced`), which are atomic and may be written
/// from any context (the monitor's emergency stop). No allocation, no
/// blocking, bounded work: real-time safe. The decoded HELLO, the
/// CONFIGURE request and the mailbox endpoint live in the object, never
/// on the loop's stack.

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>

#include "drivelink/hwcaps/checker.hpp"
#include "drivelink/protocol/aux_link/channels.hpp"
#include "drivelink/protocol/aux_link/cyclic.hpp"
#include "drivelink/protocol/aux_link/frame.hpp"
#include "drivelink/protocol/aux_link/mailbox.hpp"
#include "drivelink/protocol/aux_link/session.hpp"
#include "drivelink/protocol/aux_link/transfer.hpp"
#include "drivelink/protocol/aux_link/update.hpp"
#include "mod_aux_link/rom_driver.hpp"
#include "mod_aux_link/update_driver.hpp"
#include "mod_bus/bus.hpp"

namespace mod_aux_link {

namespace link = drivelink::protocol::aux_link;

/// The `state` signal's values (protocol/defs/link.aux.yaml).
enum class LinkState : uint8_t {
    Down = 0,        ///< no session: no aux, waiting to retry, or refused
    Hello = 1,       ///< HELLO under way
    Configuring = 2, ///< CONFIGURE, START or the layout switch
    Cyclic = 3,      ///< running: the only state that allows ARM
    HeldInReset = 4, ///< NRST held low: to reach a hung aux for an update, or for a ROM recovery on its bus
    Updating = 5,    ///< firmware update (`startUpdate()`)
};

/// The kinds of a refusal (`last_refusal` high byte, `ConfigRejectReason`
/// arg1). Part of the diag contract: never renumber.
namespace refusal {
inline constexpr uint8_t kRejected = 1;    ///< REJECTED: reason is a link::RejectReason
inline constexpr uint8_t kChannel = 2;     ///< a CONFIGURE channel result (link::ConfigResult)
inline constexpr uint8_t kStart = 3;       ///< a START result (link::StartResult)
inline constexpr uint8_t kUnsupported = 4; ///< UNSUPPORTED: reason is the request id
} // namespace refusal

/// The owner of a refusal that concerns the whole request, not a channel.
inline constexpr uint16_t kWholeRequest = 0xFFFF;

/// How long the link stays down after a refusal or a mismatched HELLO before
/// it starts a new session.
inline constexpr int64_t kRetryHoldUs = 1'000'000;
/// How often an aux held in its bootloader is asked HELLO again.
inline constexpr int64_t kBootloaderRetryUs = 1'000'000;

/// The automatic timeout's margin over three loop periods (as DriveLink's
/// stall detection), and its cap (README.md "Timeout").
inline constexpr uint32_t kTimeoutMarginUs = 5000;
inline constexpr uint16_t kMaxTimeoutMs = 1000;

struct EngineConfig {
    uint8_t node_id = 0;
    /// DriveLink's own release version: HELLO must report the same.
    uint16_t fw_major = 0;
    uint16_t fw_minor = 0;
    uint16_t fw_patch = 0;
};

/// Running counts since construction. The instance forwards their changes
/// to diag counters.
struct EngineCounters {
    uint32_t good_cycles = 0;
    uint32_t lost_cycles = 0;
    uint32_t reply_late = 0;      ///< not finished at the next poll
    uint32_t crc_errors = 0;      ///< cyclic or mailbox reply CRC
    uint32_t header_errors = 0;   ///< short, version, kind or malformed
    uint32_t node_id_errors = 0;  ///< a reply from another node id
    uint32_t seq_errors = 0;      ///< a cyclic reply not echoing the previous request
    uint32_t bus_errors = 0;      ///< the bus failed or refused an exchange
    uint32_t request_retries = 0; ///< a session request sent again
};

/// A channel's latest state from the aux.
struct ChannelReading {
    int32_t count = 0;     ///< encoder count
    int64_t sample_us = 0; ///< when the aux sampled it, on DriveLink's clock
    bool fresh = false;    ///< this tick's poll brought a new good reply
    bool fault = false;    ///< the aux reports a hardware fault on the channel
    link::ClosedLoopState closed_loop;
};

/// A refusal the aux answered.
struct Refusal {
    uint8_t kind = 0;
    uint8_t reason = 0;
    uint16_t owner = kWholeRequest; ///< the channel's owner, or kWholeRequest
};

class AuxLinkEngine {
public:
    AuxLinkEngine(mod_bus::Bus &bus, const EngineConfig &config);

    AuxLinkEngine(const AuxLinkEngine &) = delete;
    AuxLinkEngine &operator=(const AuxLinkEngine &) = delete;

    // ---- Channels (aux instances, at their start) --------------------------

    /// Add a channel with its CONFIGURE record. `owner` names the instance
    /// (type << 8 | instance) in refusal records. Only before the first
    /// exchange (start time). @return Its index, or -1 when full or too late.
    int addChannel(const link::ChannelConfig &config, uint16_t owner);
    size_t channelCount() const { return m_configure.count; }

    /// The command slots. Any context; the next exchange carries them.
    /// Every motor starts forced. A force bit on a channel that is not a
    /// motor is ignored.
    void setDuty(size_t channel, int16_t duty);
    void setServo(size_t channel, uint16_t output_us, uint16_t fallback_us);
    /// One half of a servo slot, leaving the other: the output (0 = stop
    /// pulses) and the watchdog fallback (mod_servo README "Fallback pulse"). Each is atomic
    /// against the other, so a monitor stop and a loop fallback update never
    /// undo each other.
    void setServoOutput(size_t channel, uint16_t output_us) { setServoHalf(channel, output_us, false); }
    void setServoFallback(size_t channel, uint16_t fallback_us) { setServoHalf(channel, fallback_us, true); }
    void setForced(size_t channel, bool forced);

    /// Closed-loop commands and mailbox operations belong to the node's loop.
    /// The caller advances the counter only for a receipt after its latest
    /// arm/mode transition. The engine serializes that boundary on the wire.
    /// Only setForced is cross-context.
    void setClosedLoopCommand(size_t channel, const link::ClosedLoopCommand &command);
    /// Change the aux rate and cyclic layout while disarmed. The engine
    /// negotiates a new session and stages the saved gain snapshots again.
    bool setClosedLoopConfig(size_t channel, uint16_t rate, link::Telemetry telemetry);
    /// The engine assigns the address and coalesces identical snapshots.
    bool setClosedLoopParams(size_t channel, const link::ClosedLoopParams &params);
    bool closedLoopParamsPending(size_t channel) const;
    /// False while the link is down or a reset for this channel is pending.
    /// An accepted reset waits for an acknowledgement or session loss.
    bool requestResetIntegrators(size_t channel);
    bool resetIntegratorsPending(size_t channel) const;

    /// The channel's state from the latest good reply (the loop only). Its
    /// fault bit clears when the session restarts or holds.
    const ChannelReading &reading(size_t channel) const { return m_readings[channel]; }
    /// The channel's fault bit from the latest good reply, from any context
    /// (the monitor's emergency stop writes the servo slot and checks it).
    /// Clear while the link is down: a fault belongs to its session.
    bool channelFault(size_t channel) const
    {
        return channel < link::kMaxChannels && (m_fault_mask.load(std::memory_order_relaxed) & (1U << channel)) != 0U;
    }
    /// The channel's answer to the last CONFIGURE (Ok before one).
    link::ConfigResult channelResult(size_t channel) const { return m_results[channel]; }

    // ---- Drive levels (start and the loop) ---------------------------------

    /// The setting of one of the aux's link pins. A change starts a new
    /// session at the next poll(), while armed only after the disarm
    /// (pin_drive/D-30): the aux takes levels only at the start of one.
    void setLinkDrive(link::LinkRole role, drivelink::hwcaps::DriveLevel setting);
    /// The same for a channel's output pin: 0 PWM, 1 DIR.
    void setPinDrive(size_t channel, size_t output, drivelink::hwcaps::DriveLevel setting);
    /// The aux did not take every setting: it lacks PIN_DRIVE, refused the
    /// list, or lacks a link pin's level. The pins left out run at their defaults.
    /// Kept from the last session that sent its levels: one that ends before
    /// that (`boardMismatch()`, a bootloader of an unknown board) says nothing new.
    bool driveNotApplied() const { return m_drive_not_applied; }

    // ---- Timing and arming (the loop) --------------------------------------

    /// The loop period and the `timeout_ms` param (0 = automatic). Recomputes
    /// the effective timeout; a change while running reaches the aux by a new
    /// CONFIGURE while disarmed.
    void setTiming(uint32_t period_us, uint16_t timeout_param_ms);
    uint16_t effectiveTimeoutMs() const { return m_effective_ms; }
    /// An explicit timeout below the floor, or a floor above the cap.
    bool timeoutTooShort() const { return m_too_short; }

    /// Arm transitions: arming steps the arm generation the commands carry.
    void setArmed(bool armed);

    // ---- Firmware update (the loop) ------------------------------------------

    /// Run `job` (active) in place of the link's own session, from the next
    /// poll() on, while disarmed. When it ends, the link starts a new session.
    /// `reset` is the aux's NRST, or null.
    void startUpdate(core::AuxUpdateJob &job, hw::ResetLine *reset, int64_t now_us);
    bool updating() const { return m_updating; }
    /// The same for a recovery `job`: it writes the aux's bootloader through
    /// the ROM bootloader of `chip`, then waits for the aux's HELLO.
    void startRecovery(core::AuxUpdateJob &job, mod_bus::RomAccess &rom, const mod_bus::RomChip &chip,
                       hw::ResetLine &reset, int64_t now_us);

    /// The node holds its aux in reset while another node of the bus runs a
    /// recovery: no exchanges, and a new session afterwards.
    void setHeld(bool held);
    /// No exchange is under way on the bus.
    bool quiet() const { return !m_cur.valid || m_cur.polled; }

    // ---- The tick ---------------------------------------------------------

    void poll(int64_t now_us);
    void startExchange(int64_t now_us);

    // ---- State and events --------------------------------------------------

    LinkState state() const;
    /// The last HELLO reported another link version or firmware VERSION.
    /// Clears when a HELLO matches.
    bool versionMismatch() const { return m_version_mismatch; }
    bool boardMismatch() const { return m_board_mismatch; }
    /// The aux holds in its bootloader for a reason other than the reset
    /// window. Clears when its app answers HELLO.
    bool auxInBootloader() const { return m_in_bootloader; }
    /// The hold reason UPDATE_STATUS last reported (None before one).
    link::HoldReason bootloaderHold() const { return m_hold_reason; }

    /// Events from the last poll(); each take clears its own.
    bool takeLinkLost();                                   ///< only raised while armed
    bool takeAuxReset(uint16_t &old_session, uint16_t &new_session);
    bool takeRefusal(Refusal &refusal);

    /// HELLO as last decoded (valid once `helloValid()`).
    bool helloValid() const { return m_hello_valid; }
    const link::Hello &hello() const { return m_hello; }
    /// The link version HELLO carried, valid or not (0 before one).
    uint8_t linkVersion() const { return m_link_version; }
    uint32_t resetCount() const { return m_reset_count; }
    /// `kind << 8 | reason` of the last refusal, 0 for none.
    uint16_t lastRefusal() const { return m_last_refusal; }
    /// Microseconds since the last good cyclic reply, saturating; the
    /// maximum before any.
    uint32_t replyAgeUs(int64_t now_us) const;
    const EngineCounters &counters() const { return m_counters; }
    uint16_t armGeneration() const { return m_arm_gen; }
    /// The epoch the commands carry now (0 on the empty image).
    uint16_t epoch() const { return m_wire_epoch; }

private:
    enum class Phase : uint8_t {
        Diagnostics, ///< valid v3 session with an unverified board, empty image only
        NewSession, ///< commands carry the new-session flag until a reply echoes one
        Hello,      ///< HELLO request under way
        Drives,     ///< PIN_DRIVE request under way
        Refused,    ///< a channel is refused: Hold once the aux has its link levels
        AwaitDisarm, ///< HELLO done while armed: CONFIGURE waits for the disarm
        Configure,  ///< CONFIGURE request under way
        StageParams, ///< initial closed-loop snapshots for the new epoch
        Start,      ///< START request under way
        SwitchOld,  ///< START Ok: one more command in the old layout, no mailbox flag
        SwitchNew,  ///< the switch transfer: the first in the new layout
        Running,    ///< cyclic in the new layout
        Hold,       ///< refused or mismatched: down until m_hold_until_us
        Bootloader, ///< HELLO reported the bootloader: UPDATE_STATUS, then HELLO every kBootloaderRetryUs
        Updating,   ///< an update's session: the UpdateDriver picks the requests
    };

    /// One cyclic exchange as it was sent.
    struct Request {
        bool valid = false;  ///< started on the bus
        bool polled = false; ///< its result was taken
        bool late = false;   ///< polled while the bus still had it pending
        uint8_t seq = 0;
        uint8_t flags = 0;
        uint16_t arm_gen = 0;
        uint16_t epoch = 0;
        bool packed = false;       ///< carried a mailbox frame
        bool after_drives = false; ///< sent in Phase::Running or Refused
        bool ignore_reply = false; ///< the switch transfer: its reply is in the old layout
        uint32_t session = 0;      ///< m_session when sent
        uint32_t control_boundary_revision = 0;
        uint16_t control_boundary_mask = 0;
        link::Layout layout;
        int64_t start_us = 0;
        bool have_start = false;
    };

    void setServoHalf(size_t channel, uint16_t value, bool fallback);
    void processReply(const mod_bus::Exchange &result, int64_t now_us);
    void handleMailboxFrame(const uint8_t *data, size_t len);
    bool auxRestarted(const link::CyclicState &state, link::Image image, int64_t now_us);
    void handleState(const link::CyclicState &state, link::Image image, int64_t now_us);
    void serviceSession(int64_t now_us);
    uint32_t requestStallBudget() const;
    void handleMessage(int64_t now_us);
    void handleHello(const uint8_t *body, size_t len, int64_t now_us);
    const drivelink::hwcaps::Board *findAuxBoard(uint16_t board_id) const;
    void storeDrive(drivelink::hwcaps::DriveLevel &slot, drivelink::hwcaps::DriveLevel setting);
    /// Send PIN_DRIVE for the link pins of `board`, and with `channels` for
    /// the accepted channels' output pins. False with nothing to send.
    bool sendDrives(const drivelink::hwcaps::Board &board, bool channels);
    void handleDrives(std::span<const uint8_t> body, int64_t now_us);
    /// PIN_DRIVE is answered: the levels hold, or the aux keeps its defaults.
    void drivesAnswered(bool applied, int64_t now_us);
    /// The aux took the acknowledgement of its PIN_DRIVE answer, which made
    /// it change its pins, and still answers.
    bool drivesProven() const { return m_prev.after_drives && m_prev.session == m_session && !m_peer_pending; }
    /// The session goes on after PIN_DRIVE, or without it.
    void afterDrives(int64_t now_us);
    void handleConfigure(const uint8_t *body, size_t len, int64_t now_us);
    void handleStart(const uint8_t *body, size_t len, int64_t now_us);
    void report(const Refusal &refusal);
    void refused(const Refusal &refusal, int64_t now_us);
    void sendRequest(uint8_t id, size_t len) { sendRequest(id, std::span(m_request_buf).first(len)); }
    /// `body` must stay valid until the request is answered or given up.
    void sendRequest(uint8_t id, std::span<const uint8_t> body);
    void serviceUpdate(int64_t now_us);
    /// UPDATE_STATUS answered while the aux holds in its bootloader.
    void handleUpdateStatus(std::span<const uint8_t> report, int64_t now_us);
    void sendConfigure();
    void sendStart();
    void serviceControlRequests(int64_t now_us);
    void handleControlResponse(uint8_t id, const link::ClosedLoopAddress &address);
    bool isClosedLoop(size_t channel) const;
    void beginControlBoundary(size_t channel, link::ControlMode mode, uint32_t counter);
    void acknowledgeControlBoundaries();
    void enterRunning(int64_t now_us);
    void restartSession();
    void hold(int64_t now_us);
    void clearFaults();
    void lostWhileArmed() { m_link_lost |= m_armed; }
    void countFrameError(link::FrameError error);
    void lostCycle() { ++m_counters.lost_cycles; }
    uint16_t nextEpoch();
    void recomputeTimeout();

    mod_bus::Bus &m_bus;
    EngineConfig m_config;
    link::Transport m_transport;

    Phase m_phase = Phase::NewSession;
    uint32_t m_session = 0; ///< DriveLink's session generation, +1 per restart
    bool m_armed = false;
    uint16_t m_arm_gen = 0;
    int64_t m_hold_until_us = 0;

    // Timing.
    uint32_t m_period_us = 0;
    uint16_t m_timeout_param_ms = 0;
    uint16_t m_effective_ms = kMaxTimeoutMs;
    bool m_too_short = false;
    bool m_timing_set = false;

    // The wire: the layout and epoch the commands use now, and the target.
    link::Layout m_wire_layout;
    uint16_t m_wire_epoch = 0;
    link::Layout m_target_layout; ///< the channels' layout
    uint16_t m_pending_epoch = 0; ///< the epoch the CONFIGURE under way gives
    uint16_t m_epoch_counter = 0;
    bool m_good_since_switch = false;
    int64_t m_last_good_us = 0;
    bool m_have_good = false;

    // Exchanges.
    Request m_cur;  ///< in flight (started last tick)
    Request m_prev; ///< the one before: the reply of m_cur echoes it
    uint8_t m_cyc_seq = 0;
    uint8_t m_mbx_seq = 0;
    bool m_next_packed = false; ///< the last command announced a mailbox exchange
    bool m_peer_pending = false; ///< the last good reply had "mailbox pending"
    bool m_exchanges_started = false;
    std::array<uint8_t, link::kMaxCommandFrameBytes> m_cyc_buf{};
    std::array<uint8_t, link::kMailboxFrameBytes> m_mbx_buf{};
    std::array<uint8_t, link::kMaxTransferBytes> m_tx_buf{};
    link::CyclicState m_reply_state; ///< scratch owned by the node's loop

    // The aux.
    uint16_t m_aux_session = 0;
    bool m_have_aux_session = false;
    uint32_t m_reset_count = 0;

    // Mailbox and requests.
    link::MailboxEndpoint m_mailbox;
    uint8_t m_awaiting = 0; ///< the request id under way, 0 for none
    uint32_t m_attempts = 0;
    uint32_t m_stall = 0;   ///< mailbox exchanges without progress
    bool m_progress = false;
    uint8_t m_last_peer_ack = 0;
    std::array<uint8_t, link::kMaxConfigureBytes> m_request_buf{};
    std::span<const uint8_t> m_request; ///< the request's body, kept for a resend

    // A firmware update.
    UpdateDriver m_update;
    RomDriver m_rom;
    bool m_updating = false; ///< a driver runs, or ended since the last poll()
    bool m_held = false;     ///< setHeld()

    // Session data, kept off the loop's stack.
    link::Hello m_hello;
    bool m_hello_valid = false;
    uint8_t m_link_version = 0;
    bool m_version_mismatch = false;
    bool m_board_mismatch = false;
    bool m_in_bootloader = false;
    link::HoldReason m_hold_reason = link::HoldReason::None;
    int64_t m_bootloader_hello_us = 0; ///< when an aux in its bootloader is asked HELLO again
    drivelink::hwcaps::LayoutChecker m_checker;
    link::ConfigureRequest m_configure;
    std::array<uint16_t, link::kMaxChannels> m_owners{};
    std::array<link::ConfigResult, link::kMaxChannels> m_results{};

    // Drive levels.
    std::array<drivelink::hwcaps::DriveLevel, 3> m_link_drives{}; ///< by LinkRole - 1
    std::array<std::array<drivelink::hwcaps::DriveLevel, 2>, link::kMaxChannels> m_pin_drives{};
    bool m_drives_changed = false;    ///< since the session began
    bool m_drives_sent = false;       ///< PIN_DRIVE is done for this session
    bool m_drive_left_out = false;    ///< a link pin lacks its level: not in the list
    bool m_drive_not_applied = false; ///< driveNotApplied()

    // Channels.
    std::array<std::atomic<uint32_t>, link::kMaxChannels> m_commands{}; ///< duty, or output | fallback << 16
    std::atomic<uint16_t> m_forced{0xFFFF}; ///< every motor forced until its owner releases it
    uint16_t m_motor_mask = 0;
    uint16_t m_closed_mask = 0;
    struct ClosedCommand {
        link::ClosedLoopCommand latest;
        link::ClosedLoopCommand boundary;
        uint32_t mode_base = 0; ///< latest counter before changing to latest.mode
    };
    std::array<ClosedCommand, link::kMaxChannels> m_closed_commands{};
    uint32_t m_control_boundary_revision = 0;
    uint16_t m_control_boundary_mask = 0;
    uint16_t m_closed_arm_sync_mask = 0;
    std::array<link::ClosedLoopParams, link::kMaxChannels> m_params{};
    uint16_t m_have_params = 0;
    uint16_t m_param_pending = 0;
    uint16_t m_reset_pending = 0;
    uint8_t m_next_control_channel = 0;
    uint32_t m_next_control_token = 0;
    link::ClosedLoopAddress m_control_address;
    std::array<ChannelReading, link::kMaxChannels> m_readings{};
    std::atomic<uint16_t> m_fault_mask{0}; ///< the readings' fault bits, for any context

    // Events and status.
    bool m_link_lost = false;
    bool m_aux_reset = false;
    uint16_t m_reset_old = 0;
    uint16_t m_reset_new = 0;
    bool m_refusal_pending = false;
    Refusal m_refusal;
    uint16_t m_last_refusal = 0;
    EngineCounters m_counters;
};

} // namespace mod_aux_link
