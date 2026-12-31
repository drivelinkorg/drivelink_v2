// The link.aux instance: binds the node's params and signals, runs the engine
// in its loop (poll at tick, exchanges at end of tick) and turns the engine's
// state and events into diag codes.

#include <array>
#include <cmath>
#include <memory>
#include <optional>
#include <utility>

#include "core/aux_update.hpp"
#include "core/instance.hpp"
#include "core/pin_drive.hpp"
#include "core_os/boot_info.hpp"
#include "core_os/diag_sink.hpp"
#include "drivelink/protocol/gen/diag_codes.hpp"
#include "drivelink/protocol/gen/type_link_aux.hpp"
#include "mod_aux_link/engine.hpp"
#include "mod_aux_link/module.hpp"
#include "mod_aux_link/reset_line.hpp"
#include "mod_aux_link/rom_driver.hpp"
#include "mod_bus/bus.hpp"
#include "mod_bus/rom_access.hpp"

namespace mod_aux_link {
namespace {

namespace defs = drivelink::protocol::defs;
namespace d = defs::link_aux;
namespace codes = defs::diag::codes::link_aux;

// link_aux.InitFailed arg0 stages (documented in diag_codes.yaml).
constexpr uint32_t kStageBus = 1;
constexpr uint32_t kStageNodeId = 2;
constexpr uint32_t kStageReset = 3;

/// The AuxReset and ConfigRejectReason records: at most one per code per
/// second from the loop; the rest are counted (RecordsDropped).
constexpr int64_t kRecordIntervalUs = 1'000'000;

uint32_t fwVersionWord(const link::Hello &hello)
{
    const auto clamp = [](uint16_t v) { return v > 255U ? 255U : static_cast<uint32_t>(v); };
    return (clamp(hello.fw_major) << 16U) | (clamp(hello.fw_minor) << 8U) | clamp(hello.fw_patch);
}

/// The aux's NRST, whose state a simulated bus wants to know too.
class NodeReset final : public hw::ResetLine {
public:
    NodeReset(std::unique_ptr<hw::ResetLine> pin, mod_bus::Bus &bus, uint8_t node)
        : m_pin(std::move(pin)), m_bus(bus), m_node(node)
    {
    }
    core_os::Err hold(bool in_reset) override
    {
        const core_os::Err err = m_pin->hold(in_reset);
        if (err == core_os::kOk) {
            m_bus.resetLine(m_node, in_reset);
        }
        return err;
    }

private:
    std::unique_ptr<hw::ResetLine> m_pin;
    mod_bus::Bus &m_bus;
    uint8_t m_node;
};

class AuxLinkNode final : public core::Instance, public Node, public core::AuxUpdateNode {
public:
    AuxLinkNode() = default;
    AuxLinkNode(const AuxLinkNode &) = delete;
    AuxLinkNode &operator=(const AuxLinkNode &) = delete;

    ~AuxLinkNode() override
    {
        // Never touches the bus: the core destroys instances in layout order,
        // so the bus may be gone already.
        m_alive->store(false, std::memory_order_seq_cst);
        clearLatched(m_down, codes::kLinkDown);
        clearLatched(m_lost, codes::kLinkLost);
        clearLatched(m_mismatch, codes::kVersionMismatch);
        clearLatched(m_board_mismatch, codes::kBoardMismatch);
        clearLatched(m_too_short, codes::kTimeoutTooShort);
        setLatched(m_in_bootloader, false, codes::kAuxInBootloader);
        clearLatched(m_drive_not_applied, codes::kDriveNotApplied);
    }

    bool start(core::InstanceContext &ctx) override
    {
        m_instance = ctx.instanceId();
        const bool bound = ctx.bindParam(d::kBus, &m_bus_ref) && ctx.bindParam(d::kNodeId, &m_node_id) &&
                           ctx.bindParam(d::kNrst, &m_nrst) && ctx.bindParam(d::kTimeoutMs, &m_timeout_ms) &&
                           ctx.bindSignal(d::kState, &m_state) && ctx.bindSignal(d::kGoodCycles, &m_good) &&
                           ctx.bindSignal(d::kLostCycles, &m_lost_cycles) &&
                           ctx.bindSignal(d::kReplyAgeUs, &m_reply_age) &&
                           ctx.bindSignal(d::kEffectiveTimeoutMs, &m_effective) &&
                           ctx.bindSignal(d::kLinkVersion, &m_link_version) &&
                           ctx.bindSignal(d::kFwVersion, &m_fw_version) && ctx.bindSignal(d::kBuildId, &m_build_id) &&
                           ctx.bindSignal(d::kMcu, &m_mcu) && ctx.bindSignal(d::kTransport, &m_transport) &&
                           ctx.bindSignal(d::kProgram, &m_program) &&
                           ctx.bindSignal(d::kResetCount, &m_reset_count) &&
                           ctx.bindSignal(d::kLastRefusal, &m_last_refusal) &&
                           ctx.bindSignal(d::kBoardId, &m_board_id) && ctx.bindSignal(d::kHwcapsHash, &m_hwcaps_hash);
        const bool drives_bound = m_drives.bind(ctx, &onDriveChanged) &&
                                  ctx.bindParam(d::kMisoDrive, &m_link_drives[0], &onLinkDriveChanged) &&
                                  ctx.bindParam(d::kSdaDrive, &m_link_drives[1], &onLinkDriveChanged) &&
                                  ctx.bindParam(d::kSclDrive, &m_link_drives[2], &onLinkDriveChanged);
        if (!bound || !drives_bound) {
            return false;
        }
        core::Instance *ref = ctx.ref(d::kBus);
        auto *bus = ref != nullptr ? static_cast<mod_bus::Bus *>(ref->queryInterface(mod_bus::kBusInterface)) : nullptr;
        if (bus == nullptr) {
            ctx.fail(kStageBus, -1);
            return false;
        }
        if (!bus->attach(m_node_id)) {
            ctx.fail(kStageNodeId, -1);
            return false;
        }
        m_rom = bus->romAccess();
        if (m_rom != nullptr) {
            m_rom->join(m_node_id, false); // it can't be held in reset yet, nor when its line fails below
        }
        if (m_nrst != defs::kNoGpio) {
            core_os::Err err = core_os::kOk;
            auto pin = hw::openResetLine(m_nrst, err);
            if (pin && (err = m_drives.apply()) != core_os::kOk) {
                pin.reset();
            }
            if (!pin) {
                bus->detach(m_node_id);
                ctx.fail(kStageReset, err != core_os::kOk ? err : -1);
                return false;
            }
            m_reset = std::make_unique<NodeReset>(std::move(pin), *bus, m_node_id);
            if (m_rom != nullptr) {
                m_rom->join(m_node_id, true);
            }
        }
        m_bus_i2c = bus->framing() == mod_bus::Framing::I2c;
        m_bus_clock_hz = bus->clockHz();
        const core_os::FirmwareVersion version = core_os::firmwareVersion();
        m_engine = std::make_unique<AuxLinkEngine>(
            *bus, EngineConfig{m_node_id, version.major, version.minor, version.patch});
        passLinkDrives();
        ctx.wantEndTick();
        // A paused loop stops the frames, and every aux on it trips: refused
        // while armed (README.md "Rules").
        ctx.refusePauseWhileArmed();
        // Down until the link is cyclic.
        setLatched(m_down, true, codes::kLinkDown);
        publish(0);
        return true;
    }

    void tick(const core::TickContext &t) override
    {
        const uint32_t elapsed = t.elapsed != 0U ? t.elapsed : 1U;
        const auto period_us = static_cast<uint32_t>(std::lround(t.dt_s * 1e6F / static_cast<float>(elapsed)));
        m_engine->setTiming(period_us, m_timeout_ms);
        if (!m_engine->updating()) {
            // Taken before the job can end, so the next one is never missed.
            if (core::AuxUpdateJob *job = m_update.exchange(nullptr, std::memory_order_acq_rel)) {
                startJob(*job, t.now_us);
            }
        }
        followRecovery();
        m_engine->poll(t.now_us);
        if (m_held && m_engine->quiet()) {
            m_rom->held(m_node_id);
        }
        report(t.now_us);
        publish(t.now_us);
    }

    void endTick(const core::TickContext &t) override { m_engine->startExchange(t.now_us); }

    void onArmTransition(bool armed) override
    {
        m_armed = armed;
        m_engine->setArmed(armed);
        if (!armed) {
            // LinkLost clears once DriveLink has disarmed (README.md "Diagnostics").
            clearLatched(m_lost, codes::kLinkLost);
        }
    }

    void *queryInterface(uint32_t id) override
    {
        if (id == core::kAuxUpdateInterface) {
            return static_cast<core::AuxUpdateNode *>(this);
        }
        return id == kNodeInterface ? static_cast<Node *>(this) : nullptr;
    }

    // ---- core::AuxUpdateNode (the config caller) ----

    core::AuxUpdateFit auxUpdateFit(core::AuxUpdateJob::Kind kind, const core::AuxUpdateJob::Begin &begin) const override
    {
        using Fit = core::AuxUpdateFit;
        const auto built_for = drivelink::protocol::aux_update::imageLink(begin.target.imageName());
        if (!built_for || !built_for->fits(kind, m_bus_i2c, m_bus_clock_hz)) {
            return Fit::Image;
        }
        if (kind != core::AuxUpdateJob::Kind::Recovery) {
            return Fit::Ok;
        }
        const auto chip = chipFor(begin.target.mcu_kind);
        if (!chip || begin.size > chip->bytes) {
            return Fit::Image;
        }
        return m_rom != nullptr && m_rom->boot0Wired() && m_rom->ready(m_node_id) ? Fit::Ok : Fit::Wiring;
    }

    void startAuxUpdate(core::AuxUpdateJob &job) override { m_update.store(&job, std::memory_order_release); }

    AuxLinkEngine &engine() override { return *m_engine; }
    std::shared_ptr<const std::atomic<bool>> lifetime() override { return m_alive; }

private:
    /// The loop, while disarmed. The line keeps its level. A pin that took its drive at start
    /// can't refuse another.
    static void onDriveChanged(void *self, uint16_t)
    {
        (void)static_cast<AuxLinkNode *>(static_cast<core::Instance *>(self))->m_drives.apply();
    }

    static void onLinkDriveChanged(void *self, uint16_t)
    {
        static_cast<AuxLinkNode *>(static_cast<core::Instance *>(self))->passLinkDrives();
    }

    void passLinkDrives()
    {
        m_engine->setLinkDrive(link::LinkRole::Miso, m_link_drives[0]);
        m_engine->setLinkDrive(link::LinkRole::Sda, m_link_drives[1]);
        m_engine->setLinkDrive(link::LinkRole::Scl, m_link_drives[2]);
    }

    /// The chip a recovery with an image for `mcu_kind` writes.
    std::optional<mod_bus::RomChip> chipFor(uint8_t mcu_kind) const
    {
        const auto *simulated = m_rom != nullptr ? m_rom->simulatedChip() : nullptr;
        if (simulated != nullptr) {
            return mcu_kind == simulated->mcu_kind ? std::optional(*simulated) : std::nullopt;
        }
        return romChip(mcu_kind);
    }

    void startJob(core::AuxUpdateJob &job, int64_t now_us)
    {
        if (job.kind() == core::AuxUpdateJob::Kind::Update) {
            m_engine->startUpdate(job, m_reset.get(), now_us);
            return;
        }
        // auxUpdateFit() found all of these; none changes after the start.
        const auto chip = chipFor(job.begin().target.mcu_kind);
        if (m_rom != nullptr && m_reset && chip) {
            m_engine->startRecovery(job, *m_rom, *chip, *m_reset, now_us);
        } else {
            job.fail(core::AuxUpdateJob::Error::Rom, static_cast<uint32_t>(defs::AuxRomStep::Enter));
        }
    }

    /// Another node of the bus recovers its aux: hold this one in reset. BOOT0
    /// is shared, so an aux that reset meanwhile would start its ROM
    /// bootloader too (aux_controller/D-47).
    void followRecovery()
    {
        if (m_rom == nullptr || !m_reset) {
            return;
        }
        const bool hold = m_rom->claimedByOther(m_node_id);
        if (hold != m_held && m_reset->hold(hold) == core_os::kOk) { // else again next tick
            m_held = hold;
            m_engine->setHeld(hold);
        }
    }

    void setLatched(bool &active, bool want, const core_os::DiagCode &code)
    {
        if (want && !active) {
            core_os::raiseDiag(code, m_instance);
        } else if (!want && active) {
            core_os::clearDiag(code, m_instance);
        }
        active = want;
    }

    void clearLatched(bool &active, const core_os::DiagCode &code) { setLatched(active, false, code); }

    /// A record at most once per second per code; the rest only count.
    void record(const core_os::DiagCode &code, int64_t &last_us, uint32_t arg0, uint32_t arg1, int64_t now_us)
    {
        if (last_us != 0 && now_us - last_us < kRecordIntervalUs) {
            core_os::countDiag(codes::kRecordsDropped, 1U, m_instance);
            return;
        }
        last_us = now_us != 0 ? now_us : 1;
        core_os::reportDiag(code, core_os::kOk, arg0, arg1, m_instance);
    }

    void count(const core_os::DiagCode &code, uint32_t now, uint32_t &last)
    {
        if (now != last) {
            core_os::countDiag(code, now - last, m_instance);
            last = now;
        }
    }

    void report(int64_t now_us)
    {
        AuxLinkEngine &e = *m_engine;
        setLatched(m_down, e.state() != LinkState::Cyclic, codes::kLinkDown);
        setLatched(m_mismatch, e.versionMismatch(), codes::kVersionMismatch);
        setLatched(m_board_mismatch, e.boardMismatch(), codes::kBoardMismatch);
        setLatched(m_drive_not_applied, e.driveNotApplied(), codes::kDriveNotApplied);
        const auto hold = static_cast<uint32_t>(e.bootloaderHold());
        if (e.auxInBootloader() && (!m_in_bootloader || hold != m_reported_hold)) {
            record(codes::kBootloaderHold, m_last_hold_record_us, hold, 0, now_us);
            m_reported_hold = hold;
        }
        setLatched(m_in_bootloader, e.auxInBootloader(), codes::kAuxInBootloader);
        setLatched(m_too_short, e.timeoutTooShort(), codes::kTimeoutTooShort);
        if (e.takeLinkLost() && m_armed) {
            setLatched(m_lost, true, codes::kLinkLost);
        }
        uint16_t old_session = 0;
        uint16_t new_session = 0;
        if (e.takeAuxReset(old_session, new_session)) {
            record(codes::kAuxReset, m_last_reset_record_us, old_session, new_session, now_us);
        }
        Refusal refusal;
        if (e.takeRefusal(refusal)) {
            record(codes::kConfigRejectReason, m_last_refusal_record_us, refusal.owner,
                   (static_cast<uint32_t>(refusal.kind) << 8U) | refusal.reason, now_us);
        }
        const EngineCounters &c = e.counters();
        count(codes::kReplyLate, c.reply_late, m_reported.reply_late);
        count(codes::kReplyCrcError, c.crc_errors, m_reported.crc_errors);
        count(codes::kReplyHeaderError, c.header_errors, m_reported.header_errors);
        count(codes::kReplyNodeIdError, c.node_id_errors, m_reported.node_id_errors);
        count(codes::kReplySeqError, c.seq_errors, m_reported.seq_errors);
        count(codes::kBusError, c.bus_errors, m_reported.bus_errors);
        count(codes::kRequestRetried, c.request_retries, m_reported.request_retries);
    }

    void publish(int64_t now_us)
    {
        const AuxLinkEngine &e = *m_engine;
        m_state = e.state();
        m_good = e.counters().good_cycles;
        m_lost_cycles = e.counters().lost_cycles;
        m_reply_age = e.replyAgeUs(now_us);
        m_effective = e.effectiveTimeoutMs();
        m_link_version = e.linkVersion();
        m_reset_count = e.resetCount();
        m_last_refusal = e.lastRefusal();
        if (e.helloValid()) {
            const link::Hello &hello = e.hello();
            m_fw_version = fwVersionWord(hello);
            m_build_id = hello.build_id;
            m_mcu = hello.mcu;
            m_transport = hello.transport;
            m_program = hello.program;
            m_board_id = hello.board_id;
            m_hwcaps_hash = hello.hwcaps_hash;
        }
    }

    // Params.
    uint32_t m_bus_ref = 0;
    uint8_t m_node_id = 0;
    uint8_t m_nrst = defs::kNoGpio;
    core::PinDrives<1> m_drives; ///< of nrst
    std::array<drivelink::hwcaps::DriveLevel, 3> m_link_drives{}; ///< the aux's MISO, SDA and SCL
    uint16_t m_timeout_ms = 0;

    // Signals.
    LinkState m_state = LinkState::Down;
    uint32_t m_good = 0;
    uint32_t m_lost_cycles = 0;
    uint32_t m_reply_age = 0;
    uint16_t m_effective = 0;
    uint8_t m_link_version = 0;
    uint32_t m_fw_version = 0;
    uint32_t m_build_id = 0;
    uint32_t m_hwcaps_hash = 0;
    uint16_t m_board_id = 0;
    link::McuKind m_mcu = static_cast<link::McuKind>(0);           // unknown
    link::Transport m_transport = static_cast<link::Transport>(0); // unknown
    link::Program m_program = static_cast<link::Program>(255);     // unknown
    uint32_t m_reset_count = 0;
    uint16_t m_last_refusal = 0;

    // State.
    bool m_bus_i2c = false;      ///< set at start, read by the config caller
    uint32_t m_bus_clock_hz = 0; ///< the same
    std::atomic<core::AuxUpdateJob *> m_update{nullptr}; ///< a new update, for the next tick
    uint8_t m_instance = 255;
    std::unique_ptr<hw::ResetLine> m_reset;
    mod_bus::RomAccess *m_rom = nullptr; ///< set at start; null when the bus can't recover an aux
    bool m_held = false;                 ///< its aux is held in reset for another's recovery
    std::unique_ptr<AuxLinkEngine> m_engine;
    /// False once destroyed: the aux backends check it (Node::lifetime()).
    std::shared_ptr<std::atomic<bool>> m_alive = std::make_shared<std::atomic<bool>>(true);
    bool m_armed = false;
    bool m_down = false;
    bool m_lost = false;
    bool m_mismatch = false;
    bool m_board_mismatch = false;
    bool m_drive_not_applied = false;
    bool m_in_bootloader = false;
    uint32_t m_reported_hold = 0;
    int64_t m_last_hold_record_us = 0;
    bool m_too_short = false;
    int64_t m_last_reset_record_us = 0;
    int64_t m_last_refusal_record_us = 0;
    EngineCounters m_reported;
};

core::Instance *make(const core::InstanceConfig &) { return new AuxLinkNode(); }

} // namespace

// Engine, node/lifetime, optional NRST and a per-node I2C transfer/handle. The
// core allocates one update buffer for all the nodes.
constexpr size_t kLinkRamBytes = size_t{11} * 1024U + sizeof(link::CyclicState);
static_assert(sizeof(AuxLinkNode) + sizeof(AuxLinkEngine) + 768U <= kLinkRamBytes);
const core::ModuleType kAuxLinkType{d::kDesc, make, kLinkRamBytes, sizeof(core::AuxUpdateJob)};

} // namespace mod_aux_link
