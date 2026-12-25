#include <array>
#include <bitset>
#include <memory>

#include "core_os/clock.hpp"
#include "bus_master/gpio.hpp"
#include "bus_master/i2c.hpp"
#include "core/pin_drive.hpp"
#include "drivelink/protocol/gen/diag_codes.hpp"
#include "drivelink/protocol/gen/type_bus_i2c.hpp"
#include "hardware_bus.hpp"
#include "i2c_recovery.hpp"
#include "mod_bus/i2c_ports.hpp"
#include "mod_bus/i2c_registers.hpp"
#include "mod_bus/modules.hpp"

namespace mod_bus {
namespace {

namespace d = core::defs::bus_i2c;
namespace codes = core::defs::diag::codes::bus_i2c;

constexpr uint32_t kStagePins = 1;
constexpr uint32_t kStagePort = 2;
constexpr uint32_t kStageController = 3;
constexpr uint32_t kStageBoot0 = 4;
constexpr uint32_t kStageRom = 5;
constexpr uint32_t kStageDrive = 6;
constexpr int64_t kRecordIntervalUs = 1'000'000;

struct Peer {
    bus_master::I2cMaster::Device device;
    std::array<uint8_t, kMaxExchangeBytes> rx{};
    Exchange result{};
    uint32_t reply_round = 0;
    bool registers = false;
};

class I2cBus final : public HardwareBus, public I2cRegisters, public RomAccess {
public:
    I2cBus() : HardwareBus(codes::kBusOverloaded, codes::kBusFault) {}

    ~I2cBus() override { (void)close(); }

    bool start(core::InstanceContext &ctx) override
    {
        bindContext(ctx);
        if (!m_drives.bind(ctx, &onDriveChanged)) {
            return false;
        }
        if (!ctx.bindParam(d::kUnit, &m_unit) || !ctx.bindParam(d::kSda, &m_sda) ||
            !ctx.bindParam(d::kScl, &m_scl) || !ctx.bindParam(d::kBoot0, &m_boot0_pin) ||
            !ctx.bindParam(d::kClockHz, &m_clock_hz) || !ctx.bindParam(d::kTimeoutMs, &m_timeout_ms)) {
            return false;
        }
        if (!bus_master::validOutputPin(m_sda) || !bus_master::validOutputPin(m_scl)) {
            ctx.fail(kStagePins, bus_master::invalidPinError());
            return false;
        }
        uint16_t conflict = 0;
        const bool ready = m_claim.initialize(sharedI2cPorts(), m_unit, i2cOwner(ctx.typeId(), ctx.instanceId()),
                                              conflict, [&] { return initializeDriver(ctx); });
        if (!ready && !ctx.failed()) {
            ctx.fail(kStagePort, bus_master::unavailablePortError(), i2cConflict(m_unit, conflict));
        }
        return ready;
    }

    void *queryInterface(uint32_t id) override
    {
        return id == kI2cRegistersInterface ? static_cast<I2cRegisters *>(this) : HardwareBus::queryInterface(id);
    }

    Framing framing() const override { return Framing::I2c; }
    uint32_t clockHz() const override { return m_clock_hz; }
    bool attach(uint8_t node) override { return attachPeer(node, false) == core_os::kOk; }
    void detach(uint8_t node) override { detachPeer(node, false); }

    core_os::Err attachRegisters(uint8_t address, RegisterBudget budget) override
    {
        if (budget.transfers == 0U || budget.bytes == 0U) {
            return bus_master::invalidPinError();
        }
        const auto err = attachPeer(address, true);
        if (err == core_os::kOk) {
            setRegisterBudget(address, budget);
        }
        return err;
    }

    void setRegisterBudget(uint8_t address, RegisterBudget budget) override
    {
        if (activePeer(address, true) != nullptr) {
            setBudgetUs(address, i2cTimeUs(m_clock_hz, budget));
        }
    }

    void detachRegisters(uint8_t address) override { detachPeer(address, true); }

    bool recoverStartupFault() override
    {
        if (!m_recovery.blocked()) {
            return false;
        }
        serviceRecovery(core_os::nowUs());
        return !m_recovery.blocked();
    }

    core_os::Err transferRegisters(uint8_t address, std::span<const uint8_t> tx,
                                   std::span<uint8_t> rx) override
    {
        Peer *peer = activePeer(address, true);
        if (!peer || tx.empty() || tx.size() > kMaxExchangeBytes || rx.size() > kMaxExchangeBytes) {
            return bus_master::invalidPinError();
        }
        if (!ready(*peer)) {
            return bus_master::unavailablePortError();
        }
        const auto before = core_os::nowUs();
        const auto err = transfer(*peer, tx, rx, nullptr);
        if (m_in_tick) {
            accountInTick(address, static_cast<uint32_t>(core_os::nowUs() - before));
        }
        return err;
    }

    void delayMs(uint32_t ms) override { bus_master::sleepMs(ms); }

    bool start(uint8_t node, std::span<const uint8_t> tx, size_t rx_len) override
    {
        Peer *peer = activePeer(node, false);
        if (!peer || tx.empty() || tx.size() > kMaxExchangeBytes || rx_len == 0U || rx_len > kMaxExchangeBytes) {
            return false;
        }
        peer->result = {.status = ExchangeStatus::Failed, .rx = {}};
        if (!ready(*peer)) {
            return false;
        }
        int64_t call_us = 0;
        const std::span rx{peer->rx.data(), rx_len};
        const auto err = transfer(*peer, tx, rx, &call_us);
        if (err == core_os::kOk) {
            peer->result = {ExchangeStatus::Done, rx, call_us + bus_master::kI2cCallToRequestUs, true};
            peer->reply_round = m_recovery.round();
        }
        return true;
    }

    Exchange poll(uint8_t node) override
    {
        const Peer *peer = activePeer(node, false);
        return peer ? peer->result : Exchange{};
    }

    uint32_t exchangeTimeUs(size_t tx, size_t rx) const override
    {
        return i2cTimeUs(m_clock_hz, tx, rx);
    }

    void checkedReply(uint8_t node, bool valid) override
    {
        if (const Peer *peer = activePeer(node, false)) {
            m_recovery.observed(peer->reply_round, valid);
        }
    }

    // ---- RomAccess ----

    RomAccess *romAccess() override { return this; }
    bool boot0Wired() const override { return m_boot0_pin != core::defs::kNoGpio; }
    core_os::Err setBoot0(bool high) override { return m_boot0.set(high); }
    /// About 6 ms on the wire at either clock.
    size_t romBlockBytes() const override { return m_clock_hz >= 400'000U ? 256U : 64U; }

    bool startRom(std::span<const uint8_t> tx, size_t rx_len) override
    {
        if (!claimed() || tx.empty() == (rx_len == 0U) || tx.size() > kMaxExchangeBytes || rx_len > kMaxExchangeBytes) {
            return false;
        }
        m_rom.result = {.status = ExchangeStatus::Failed, .rx = {}};
        if (!ready(m_rom)) {
            return false;
        }
        const std::span rx{m_rom.rx.data(), rx_len};
        if (transfer(m_rom, tx, rx, nullptr) == core_os::kOk) {
            m_rom.result = {ExchangeStatus::Done, rx};
        }
        return true;
    }

    Exchange pollRom() override { return m_rom.result; }

    void tick(const core::TickContext &t) override
    {
        beginBudgetTick();
        m_in_tick = true;
        m_period_us = t.period_us;
        serviceRecovery(t.now_us);
    }

private:
    friend class mod_bus::I2cRecovery;

    void serviceRecovery(int64_t now_us)
    {
        const I2cRecoveryAttempt attempt = m_recovery.service(now_us, m_period_us, *this);
        if (attempt.clocked) {
            core_os::countDiag(codes::kRecoveries, 1, instanceId());
            if (now_us >= m_next_record_us || attempt.clear.error == core_os::kOk) {
                m_next_record_us = now_us + kRecordIntervalUs;
                core_os::reportDiag(codes::kBusRecovered, attempt.clear.error, attempt.before, attempt.clear.low,
                                    instanceId());
            }
        }
        if (attempt.reopened) {
            core_os::countDiag(codes::kBusRecreated, 1, instanceId());
        }
        if (attempt.driver_error != core_os::kOk) {
            core_os::countDiag(codes::kDriverErrors, 1, instanceId());
        }
        setFault(m_recovery.blocked());
    }

    void afterModuleTicks(const core::TickContext &t) override
    {
        m_in_tick = false;
        m_recovery.finishTick(t.now_us + t.before_end_us);
        setFault(m_recovery.blocked());
    }

    core_os::Err attachPeer(uint8_t address, bool registers)
    {
        if (!validI2cNode(address)) {
            return bus_master::invalidPinError();
        }
        if (m_attached.test(address)) {
            return bus_master::unavailablePortError();
        }
        auto &slot = m_peers[address];
        // A failed rollback leaves the old handle with the bus until removal succeeds.
        if (slot) {
            const auto err = m_master.remove(slot->device);
            if (err != core_os::kOk) {
                core_os::countDiag(codes::kDriverErrors, 1, instanceId());
                return err;
            }
            slot.reset();
        }
        auto peer = std::make_unique<Peer>();
        const auto err = m_master.add(peer->device, address, m_clock_hz);
        if (err != core_os::kOk) {
            core_os::countDiag(codes::kDriverErrors, 1, instanceId());
            return err;
        }
        peer->registers = registers;
        slot = std::move(peer);
        m_attached.set(address);
        return core_os::kOk;
    }

    Peer *activePeer(uint8_t address, bool registers)
    {
        if (address >= m_peers.size() || !m_attached.test(address)) {
            return nullptr;
        }
        Peer *peer = m_peers[address].get();
        return peer->registers == registers ? peer : nullptr;
    }

    void detachPeer(uint8_t address, bool registers)
    {
        if (Peer *peer = activePeer(address, registers)) {
            m_attached.reset(address);
            releaseBudget(address);
            // Keep the handle for teardown if IDF refuses to remove it.
            if (m_master.remove(peer->device) == core_os::kOk) {
                m_peers[address].reset();
            } else {
                core_os::countDiag(codes::kDriverErrors, 1, instanceId());
                m_recovery.requestReopen();
                setFault(true);
            }
        }
    }

    bool ready(const Peer &peer)
    {
        if (!peer.device.ready() || m_recovery.blocked()) {
            return false;
        }
        const uint8_t low = lowLines();
        if (low != 0U) {
            requestClear(low);
            return false;
        }
        return true;
    }

    core_os::Err transfer(Peer &peer, std::span<const uint8_t> tx, std::span<uint8_t> rx, int64_t *call_us)
    {
        bus_master::I2cDriverCounts counts;
        const auto err = m_master.transfer(peer.device, tx, rx, m_timeout_ms, call_us, &counts);
        if (counts.bus_errors != 0U) {
            core_os::countDiag(codes::kBusErrors, counts.bus_errors, instanceId());
        }
        if (counts.unit_resets != 0U) {
            core_os::countDiag(codes::kUnitResets, counts.unit_resets, instanceId());
        }
        if (err != core_os::kOk) {
            failedTransfer(err, peer.registers);
        }
        return err;
    }

    bool initializeDriver(core::InstanceContext &ctx)
    {
        const core_os::Err boot0_err = m_boot0.open(m_boot0_pin);
        if (boot0_err != core_os::kOk) {
            ctx.fail(kStageBoot0, boot0_err);
            m_boot0.reset();
            return false;
        }
        const core_os::Err err = m_master.open(m_unit, m_sda, m_scl);
        if (err != core_os::kOk) {
            ctx.fail(kStageController, err);
            m_boot0.reset();
            return false;
        }
        if (const core_os::Err drive_err = m_drives.apply(); drive_err != core_os::kOk) {
            ctx.fail(kStageDrive, drive_err);
            (void)m_master.close();
            m_boot0.reset();
            return false;
        }
        if (boot0Wired()) {
            m_rom.registers = true;
            const core_os::Err rom_err = m_master.add(m_rom.device, kF411RomAddress, m_clock_hz);
            if (rom_err != core_os::kOk) {
                ctx.fail(kStageRom, rom_err);
                (void)m_master.close();
                m_boot0.reset();
                return false;
            }
        }
        return true;
    }

    core_os::Err close()
    {
        const auto rom_err = m_master.remove(m_rom.device);
        if (rom_err != core_os::kOk) {
            return rom_err;
        }
        for (size_t i = 0; i < m_peers.size(); ++i) {
            auto &peer = m_peers[i];
            if (peer) {
                const auto err = m_master.remove(peer->device);
                if (err != core_os::kOk) {
                    return err;
                }
                if (!m_attached.test(i)) {
                    peer.reset();
                }
            }
        }
        return m_master.close();
    }

    uint8_t lowLines() const { return m_master.lowLines(); }
    I2cClearResult clearLines() { return m_master.clearLines(); }

    void failedTransfer(core_os::Err err, bool registers)
    {
        switch (bus_master::i2cFailure(err)) {
        case bus_master::I2cFailure::Aborted:
            core_os::countDiag(codes::kTransferAborted, 1, instanceId());
            break;
        case bus_master::I2cFailure::Timeout:
            core_os::countDiag(codes::kTimeouts, 1, instanceId());
            break;
        case bus_master::I2cFailure::Driver:
            core_os::countDiag(codes::kDriverErrors, 1, instanceId());
            m_recovery.requestReopen();
            break;
        }
        const uint8_t low = lowLines();
        if (low != 0U) {
            requestClear(low);
        } else if (!registers) {
            // Only aux exchanges participate in malformed-frame recovery.
            m_recovery.aborted(core_os::nowUs(), m_period_us);
        }
        setFault(m_recovery.blocked());
    }

    void requestClear(uint8_t low)
    {
        m_recovery.requestClear(low);
        setFault(true);
    }

    /// The bus still works at the level a failed call left, so it only counts.
    void applyDrives()
    {
        if (m_drives.apply() != core_os::kOk) {
            core_os::countDiag(codes::kDriverErrors, 1, instanceId());
        }
    }

    /// The loop, which also runs every transfer: none is on the wire here.
    static void onDriveChanged(void *self, uint16_t)
    {
        static_cast<I2cBus *>(static_cast<core::Instance *>(self))->applyDrives();
    }

    core_os::Err reopen()
    {
        core_os::Err err = m_master.open(m_unit, m_sda, m_scl);
        if (err == core_os::kOk) {
            applyDrives(); // the open sets a level of its own on the STM32
        }
        for (size_t i = 0; err == core_os::kOk && i < m_peers.size(); ++i) {
            if (m_attached.test(i)) {
                err = m_master.add(m_peers[i]->device, static_cast<uint8_t>(i), m_clock_hz);
            }
        }
        if (err == core_os::kOk && boot0Wired()) {
            err = m_master.add(m_rom.device, kF411RomAddress, m_clock_hz);
        }
        return err;
    }

    I2cPortClaim m_claim;
    bus_master::Boot0 m_boot0;
    bus_master::I2cMaster m_master;
    std::array<std::unique_ptr<Peer>, kI2cAddresses> m_peers{};
    /// The ROM bootloader's address, set up with BOOT0. As a register client it
    /// stays out of the malformed-frame recovery: a busy ROM doesn't acknowledge.
    Peer m_rom;
    std::bitset<kI2cAddresses> m_attached;
    I2cRecovery m_recovery;
    bool m_in_tick = false;
    int64_t m_next_record_us = 0;
    uint32_t m_period_us = 0;
    uint32_t m_clock_hz = 400'000;
    uint16_t m_timeout_ms = 10;
    uint8_t m_unit = 0;
    uint8_t m_sda = core::defs::kNoGpio;
    uint8_t m_scl = core::defs::kNoGpio;
    uint8_t m_boot0_pin = core::defs::kNoGpio;
    core::PinDrives<3> m_drives;
};

core::Instance *make(const core::InstanceConfig &) { return new I2cBus(); }

} // namespace

// The platform controller, queues and object. Peer storage and device
// handles are covered by each link.aux or imu.i2c instance's RAM allowance.
const core::ModuleType kI2cType{d::kDesc, make, sizeof(I2cBus) + 4096U};

} // namespace mod_bus
