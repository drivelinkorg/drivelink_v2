// AuxLinkEngine (mod_aux_link): DriveLink's side of the aux link against the
// aux's own LinkSlave (aux_controller/common) over FakeBus, and against a
// scripted aux for answers a correct aux never gives.

#include "doctest.h"

#include <algorithm>
#include <cstring>
#include <atomic>
#include <functional>
#include <memory>
#include <thread>
#include <vector>

#include "aux_bus_adapter.hpp"
#include "aux_link_rig.hpp"
#include "aux_test/fake_bus.hpp"
#include "aux_test/fake_hal.hpp"
#include "aux_test/test_boards.hpp"
#include "drivelink/aux_common/link_slave.hpp"
#include "drivelink/protocol/aux_link/transfer.hpp"
#include "mod_aux_link/engine.hpp"

using namespace mod_aux_link;
using namespace aux_link_test;

namespace {

/// A minimal aux written from the spec, for answers LinkSlave never gives:
/// SPI framing, node 0, always the empty image. `respond` answers each
/// request: it returns the response id and fills the body.
class ScriptedAux final : public mod_bus::Bus {
public:
    using Responder = std::function<uint8_t(uint8_t request, std::vector<uint8_t> &body)>;

    explicit ScriptedAux(Responder respond) : m_respond(std::move(respond)) { prepare(); }

    mod_bus::Framing framing() const override { return mod_bus::Framing::Spi; }
    uint32_t clockHz() const override { return 10'000'000; }
    bool attach(uint8_t) override { return true; }
    void detach(uint8_t) override {}
    uint32_t exchangeTimeUs(size_t, size_t) const override { return 100; }

    bool start(uint8_t, std::span<const uint8_t> tx, size_t rx_len) override
    {
        m_rx.assign(m_prepared.begin(), m_prepared.end());
        m_rx.resize(rx_len, 0);
        m_now += 1000;
        if (silent) {
            return true;
        }

        link::FrameHeader header;
        link::CyclicCommand command;
        link::Image image = link::Image::Configured;
        const link::Layout empty;
        const link::TransferGeometry g = link::transferGeometry(link::Transport::Spi, empty);
        if (link::decodeRequest(empty, 0, tx.data(), tx.size(), header, command, image) == link::FrameError::None) {
            m_cyc_seq = header.seq;
            if ((command.flags & link::command_flag::kNewSession) != 0U) {
                m_mailbox.reset();
                link_broken = false;
            }
            if (m_expect_packed && tx.size() >= g.rxBytes(true)) {
                link::FrameHeader mh;
                link::Fragment f;
                if (link::decodeMailbox(tx.data() + g.rx_mailbox_offset, link::kMailboxFrameBytes,
                                        link::Kind::MailboxRequest, 0, mh, f) == link::FrameError::None) {
                    m_mbx_seq = mh.seq;
                    m_mailbox.incoming(f);
                }
            }
            if (breaks_at_drive && !requests.empty() && requests.back() == link::msg::kPinDriveRequest &&
                !m_mailbox.sending()) {
                link_broken = true; // its answer is acknowledged: the new level
            }
            if (m_mailbox.hasMessage()) {
                std::vector<uint8_t> body;
                requests.push_back(m_mailbox.messageId());
                message.assign(m_mailbox.message(), m_mailbox.message() + m_mailbox.messageBytes());
                const uint8_t id = m_respond(m_mailbox.messageId(), body);
                m_mailbox.release();
                if (id != 0U) {
                    (void)m_mailbox.send(id, body.data(), body.size());
                }
            }
            m_expect_packed = (command.flags & link::command_flag::kMailboxFollows) != 0U;
        }
        prepare();
        return true;
    }

    mod_bus::Exchange poll(uint8_t) override
    {
        mod_bus::Exchange e;
        e.status = silent || link_broken ? mod_bus::ExchangeStatus::Failed : mod_bus::ExchangeStatus::Done;
        e.rx = m_rx;
        e.start_us = m_now;
        e.have_start = true;
        return e;
    }

    int64_t now() const { return m_now; }
    const drivelink::hwcaps::Board *simulatedBoard() const override { return board; }

    const drivelink::hwcaps::Board *board = nullptr;
    std::vector<uint8_t> requests; ///< the id of each request
    std::vector<uint8_t> message;  ///< the last one's body
    bool silent = false;
    bool breaks_at_drive = false; ///< replies fail from PIN_DRIVE's acknowledgement to the next session
    bool link_broken = false;

private:
    void prepare()
    {
        const link::Layout empty;
        link::CyclicState state;
        state.session_id = 0x0042;
        state.status = link::status_flag::kUnconfigured;
        if (m_mailbox.sending()) {
            state.status = static_cast<uint8_t>(state.status | link::status_flag::kMailboxPending);
        }
        std::array<uint8_t, link::kMaxStateFrameBytes> cyc{};
        const size_t n = link::encodeState(empty, 0, m_cyc_seq, state, cyc.data(), cyc.size());
        std::array<uint8_t, link::kMailboxFrameBytes> mbx{};
        std::span<const uint8_t> mbx_span;
        if (m_expect_packed) {
            const link::Fragment f = m_mailbox.outgoing();
            (void)link::encodeMailbox(mbx.data(), mbx.size(), {link::Kind::MailboxReply, 0, m_mbx_seq}, f);
            mbx_span = mbx;
        }
        std::array<uint8_t, link::kMaxTransferBytes> out{};
        const size_t len = link::packReply(link::Transport::Spi, empty, {cyc.data(), n}, mbx_span, out.data(), out.size());
        m_prepared.assign(out.begin(), out.begin() + static_cast<std::ptrdiff_t>(len));
    }

    Responder m_respond;
    link::MailboxEndpoint m_mailbox;
    std::vector<uint8_t> m_prepared;
    std::vector<uint8_t> m_rx;
    uint8_t m_cyc_seq = 0;
    uint8_t m_mbx_seq = 0;
    bool m_expect_packed = false;
    int64_t m_now = 1000;
};

std::vector<uint8_t> helloBody(uint8_t link_version = link::kVersion)
{
    link::Hello hello;
    hello.fw_major = kMajor;
    hello.fw_minor = kMinor;
    hello.fw_patch = kPatch;
    hello.max_channels = 4;
    hello.max_command_bytes = 77;
    hello.max_state_bytes = 141;
    std::vector<uint8_t> body(link::kMaxHelloBytes);
    body.resize(link::encodeHello(hello, body.data(), body.size()));
    body[0] = link_version;
    return body;
}

void tickScripted(AuxLinkEngine &engine, ScriptedAux &aux, int ticks)
{
    for (int i = 0; i < ticks; ++i) {
        engine.poll(aux.now());
        engine.startExchange(aux.now());
    }
}

} // namespace

TEST_CASE("aux link engine: bring-up to cyclic on SPI and I2C")
{
    for (const link::Transport transport : {link::Transport::Spi, link::Transport::I2c}) {
        CAPTURE(static_cast<int>(transport));
        Rig rig(transport);
        CHECK(rig.engine.state() == LinkState::Down);
        REQUIRE(rig.tickUntil([&] { return rig.engine.state() == LinkState::Hello; }, 10));
        REQUIRE(rig.tickUntil([&] { return rig.engine.state() == LinkState::Configuring; }));
        REQUIRE(rig.toCyclic());
        CHECK(rig.engine.helloValid());
        CHECK(rig.engine.hello().build_id == 0xB0B0CAFE);
        CHECK(rig.engine.linkVersion() == link::kVersion);
        CHECK_FALSE(rig.engine.versionMismatch());
        CHECK(rig.engine.epoch() != 0U);
        CHECK(rig.slave->activeEpoch() == rig.engine.epoch());
        CHECK(rig.slave->wireLayout() == layoutFor(transport));
        CHECK_FALSE(rig.slave->pendingLayoutSwitch());
        // A while of cyclic exchanges: no lost cycle, every reply good.
        const EngineCounters before = rig.engine.counters();
        for (int i = 0; i < 50; ++i) {
            rig.tick();
        }
        CHECK(rig.engine.state() == LinkState::Cyclic);
        CHECK(rig.engine.counters().lost_cycles == before.lost_cycles);
        CHECK(rig.engine.counters().good_cycles == before.good_cycles + 50U);
        CHECK(rig.engine.replyAgeUs(rig.now()) <= 2 * kPeriodUs);
        CHECK(rig.engine.counters().crc_errors == 0U);
        CHECK(rig.engine.counters().request_retries == 0U);
    }
}

TEST_CASE("aux link engine: a node without channels runs cyclic on the empty image")
{
    Rig rig(link::Transport::Spi, false);
    REQUIRE(rig.toCyclic());
    CHECK(rig.engine.epoch() == 0U);
    CHECK(rig.slave->activeEpoch() == 0U);
    // (The very first reply echoes no request of ours: one lost cycle.)
    const uint32_t lost = rig.engine.counters().lost_cycles;
    for (int i = 0; i < 20; ++i) {
        rig.tick();
    }
    CHECK(rig.engine.state() == LinkState::Cyclic);
    CHECK(rig.engine.counters().lost_cycles == lost);
}

TEST_CASE("aux link engine: the new-session flag until a reply echoes it, then the mailbox")
{
    Rig rig(link::Transport::Spi);
    const link::Layout empty;
    link::CyclicCommand command;
    rig.tick();
    REQUIRE(rig.adapter.lastCommand(command, empty, rig.node));
    CHECK((command.flags & link::command_flag::kNewSession) != 0U);
    CHECK((command.flags & link::command_flag::kMailboxFollows) == 0U);
    // The first reply echoes the aux's boot SEQ; the second echoes the first
    // flagged command, which ends the new session.
    REQUIRE(rig.tickUntil([&] { return rig.engine.state() == LinkState::Hello; }, 5));
    rig.tick();
    REQUIRE(rig.adapter.lastCommand(command, empty, rig.node));
    CHECK((command.flags & link::command_flag::kNewSession) == 0U);
    CHECK((command.flags & link::command_flag::kMailboxFollows) != 0U);
}

TEST_CASE("aux link engine: the START switch")
{
    Rig rig(link::Transport::Spi);
    REQUIRE(rig.tickUntil([&] { return rig.slave->pendingLayoutSwitch(); }));
    // The aux has started the new configuration; DriveLink has START Ok at
    // its next poll. Record the commands from here on.
    const size_t from = rig.adapter.txs.size();
    const uint32_t lost = rig.engine.counters().lost_cycles;
    const auto invalid = rig.adapter.invalid_replies;
    REQUIRE(rig.toCyclic(10));
    const link::Layout empty;
    const link::Layout layout = layoutFor(link::Transport::Spi);
    // Find the first command in the new layout: the switch transfer.
    size_t first_new = 0;
    for (size_t i = from; i < rig.adapter.txs.size(); ++i) {
        link::CyclicCommand c;
        if (FakeBusAdapter::decode(rig.adapter.txs[i], c, layout, rig.node) && c.epoch != 0U) {
            first_new = i;
            break;
        }
    }
    REQUIRE(first_new > from);
    link::CyclicCommand before;
    REQUIRE(FakeBusAdapter::decode(rig.adapter.txs[first_new - 1U], before, empty, rig.node));
    // One more command in the old layout without "mailbox follows" ...
    CHECK((before.flags & link::command_flag::kMailboxFollows) == 0U);
    // ... then the switch transfer, cyclic-only (L bytes).
    const link::TransferGeometry g = link::transferGeometry(link::Transport::Spi, layout);
    CHECK(rig.adapter.packed_tx_bytes == g.rxBytes(true));
    CHECK(rig.adapter.packed_rx_bytes == g.txBytes(true));
    CHECK(rig.adapter.txs[first_new].size() == g.rxBytes(false));
    link::CyclicCommand sw;
    REQUIRE(FakeBusAdapter::decode(rig.adapter.txs[first_new], sw, layout, rig.node));
    CHECK((sw.flags & link::command_flag::kMailboxFollows) == 0U);
    CHECK(sw.epoch == rig.engine.epoch());
    // Its old-layout reply was ignored: no lost cycle.
    CHECK(rig.engine.counters().lost_cycles == lost);
    CHECK(rig.adapter.invalid_replies == invalid); // ignored switch reply is not driver evidence
    CHECK(rig.slave->wireEpoch() == rig.engine.epoch());
}

TEST_CASE("aux link engine: a new epoch for every CONFIGURE, sent while disarmed")
{
    Rig rig(link::Transport::I2c);
    REQUIRE(rig.toCyclic());
    const uint16_t first = rig.engine.epoch();
    const uint16_t timeout = rig.engine.effectiveTimeoutMs();
    // An explicit timeout reaches the aux by a new CONFIGURE.
    rig.engine.setTiming(kPeriodUs, static_cast<uint16_t>(timeout + 20U));
    CHECK(rig.engine.effectiveTimeoutMs() == timeout + 20U);
    rig.tick();
    CHECK(rig.engine.state() == LinkState::Configuring);
    REQUIRE(rig.toCyclic());
    CHECK(rig.engine.epoch() != first);
    CHECK(rig.engine.epoch() != 0U);
    CHECK(rig.slave->activeEpoch() == rig.engine.epoch());

    // Armed, a change waits for the disarm.
    rig.engine.setForced(0, true);
    rig.engine.setArmed(true);
    const uint16_t second = rig.engine.epoch();
    rig.engine.setTiming(kPeriodUs, static_cast<uint16_t>(timeout + 40U));
    for (int i = 0; i < 20; ++i) {
        rig.tick();
    }
    CHECK(rig.engine.state() == LinkState::Cyclic);
    CHECK(rig.engine.epoch() == second);
    rig.engine.setArmed(false);
    REQUIRE(rig.tickUntil([&] { return rig.engine.epoch() != second && rig.engine.state() == LinkState::Cyclic; }));
}

TEST_CASE("aux link engine: force bits and the arm generation in every command")
{
    Rig rig(link::Transport::Spi);
    REQUIRE(rig.toCyclic());
    const link::Layout layout = layoutFor(link::Transport::Spi);
    link::CyclicCommand command;
    rig.engine.setForced(0, true);
    rig.engine.setForced(1, true); // the encoder: not a motor, never on the wire
    rig.engine.setDuty(0, -16384);
    rig.engine.setServo(2, 1500, 1400);
    rig.tick();
    REQUIRE(rig.adapter.lastCommand(command, layout, rig.node));
    CHECK(command.force_mask == 0x0001U);
    CHECK(command.channels[0].duty == -16384);
    CHECK(command.channels[2].output_us == 1500);
    CHECK(command.channels[2].fallback_us == 1400);
    const uint16_t gen = command.arm_gen;
    rig.engine.setArmed(true);
    rig.engine.setForced(0, false);
    rig.engine.setDuty(0, -32768); // malformed on the wire: sent as -32767
    rig.tick();
    REQUIRE(rig.adapter.lastCommand(command, layout, rig.node));
    CHECK(command.arm_gen == static_cast<uint16_t>(gen + 1U));
    CHECK(command.force_mask == 0U);
    CHECK(command.channels[0].duty == -32767);
    rig.engine.setArmed(false);
    rig.engine.setArmed(true);
    rig.tick();
    REQUIRE(rig.adapter.lastCommand(command, layout, rig.node));
    CHECK(command.arm_gen == static_cast<uint16_t>(gen + 2U));
    CHECK(rig.engine.state() == LinkState::Cyclic);
    CHECK_FALSE(rig.engine.takeLinkLost());
}

TEST_CASE("aux link engine: the servo output and fallback halves are set apart")
{
    Rig rig(link::Transport::Spi);
    REQUIRE(rig.toCyclic());
    const link::Layout layout = layoutFor(link::Transport::Spi);
    link::CyclicCommand command;
    rig.engine.setServo(2, 1500, 1400);
    rig.engine.setServoOutput(2, 0);
    rig.tick();
    REQUIRE(rig.adapter.lastCommand(command, layout, rig.node));
    CHECK(command.channels[2].output_us == 0);
    CHECK(command.channels[2].fallback_us == 1400);
    rig.engine.setServoFallback(2, 1600);
    rig.engine.setServoOutput(2, 1700);
    rig.tick();
    REQUIRE(rig.adapter.lastCommand(command, layout, rig.node));
    CHECK(command.channels[2].output_us == 1700);
    CHECK(command.channels[2].fallback_us == 1600);

    // A monitor stopping the output while the loop moves the fallback: the
    // last stop always wins, whatever the interleaving.
    std::atomic<bool> go{false};
    std::thread monitor([&] {
        while (!go.load()) {
        }
        for (int i = 0; i < 20000; ++i) {
            rig.engine.setServoOutput(2, static_cast<uint16_t>(i % 2 == 0 ? 1500 : 0));
        }
        rig.engine.setServoOutput(2, 0);
    });
    go.store(true);
    for (int i = 0; i < 20000; ++i) {
        rig.engine.setServoFallback(2, static_cast<uint16_t>(1000 + i % 1000));
    }
    monitor.join();
    rig.tick();
    REQUIRE(rig.adapter.lastCommand(command, layout, rig.node));
    CHECK(command.channels[2].output_us == 0);
    CHECK(command.channels[2].fallback_us == 1999);
}

TEST_CASE("aux link engine: encoder sample times on DriveLink's clock")
{
    Rig rig(link::Transport::Spi);
    rig.bus.setProcDelayUs(70);
    REQUIRE(rig.toCyclic());
    rig.hal.counts[1] = 1234;
    rig.tick();
    rig.tick();
    rig.engine.poll(rig.now());
    const ChannelReading &r = rig.engine.reading(1);
    CHECK(r.fresh);
    CHECK(r.count == 1234);
    // The aux sampled 70 µs after the start of the exchange before the one
    // that carried this reply.
    REQUIRE(rig.adapter.starts.size() >= 2U);
    CHECK(r.sample_us == rig.adapter.starts[rig.adapter.starts.size() - 2U] + 70);
    CHECK_FALSE(r.fault);
}

TEST_CASE("aux link engine: the previous-request sequence rule")
{
    Rig rig(link::Transport::Spi);
    REQUIRE(rig.toCyclic());
    // The aux misses one request: the next reply still echoes the one before.
    rig.bus.injectNext({aux_test::BusFault::Kind::DropRequest});
    rig.tick(); // the request is lost
    rig.tick(); // that exchange's reply was prepared before: still good
    const EngineCounters before = rig.engine.counters();
    const auto valid = rig.adapter.valid_replies;
    const auto invalid = rig.adapter.invalid_replies;
    rig.tick(); // the next reply: no echo of the lost request
    CHECK(rig.engine.counters().seq_errors == before.seq_errors + 1U);
    CHECK(rig.engine.counters().lost_cycles == before.lost_cycles + 1U);
    CHECK(rig.adapter.valid_replies == valid + 1U); // stale sequence, intact frame
    CHECK(rig.adapter.invalid_replies == invalid);
    CHECK_FALSE(rig.engine.reading(1).fresh);
    rig.tick();
    CHECK(rig.engine.counters().lost_cycles == before.lost_cycles + 1U);
    CHECK(rig.engine.reading(1).fresh);
    CHECK(rig.engine.state() == LinkState::Cyclic);
}

TEST_CASE("aux link engine: lost cycles only count until the effective timeout")
{
    Rig rig(link::Transport::Spi);
    REQUIRE(rig.toCyclic());
    const uint16_t timeout = rig.engine.effectiveTimeoutMs();
    rig.bus.setPersistentFault({aux_test::BusFault::Kind::DropBoth});
    const uint32_t lost = rig.engine.counters().lost_cycles;
    for (int i = 0; i < timeout - 1; ++i) {
        rig.tick();
    }
    CHECK(rig.engine.state() == LinkState::Cyclic);
    CHECK(rig.engine.counters().lost_cycles > lost);
    REQUIRE(rig.tickUntil([&] { return rig.engine.state() == LinkState::Down; }, 5));
    CHECK_FALSE(rig.engine.takeLinkLost()); // disarmed
    rig.bus.clearPersistentFault();
    REQUIRE(rig.toCyclic());
}

TEST_CASE("aux link engine: a late or refused exchange is a lost cycle")
{
    Rig rig(link::Transport::I2c);
    REQUIRE(rig.toCyclic());
    EngineCounters before = rig.engine.counters();
    rig.adapter.late_polls = 1;
    rig.tick();
    rig.tick();
    CHECK(rig.engine.counters().reply_late == before.reply_late + 1U);
    CHECK(rig.engine.counters().lost_cycles >= before.lost_cycles + 1U);
    before = rig.engine.counters();
    rig.adapter.refuse_next = true;
    rig.tick();
    CHECK(rig.engine.counters().bus_errors == before.bus_errors + 1U);
    REQUIRE(rig.toCyclic(20));
    for (int i = 0; i < 5; ++i) {
        rig.tick();
    }
    CHECK(rig.engine.state() == LinkState::Cyclic);
}

TEST_CASE("aux link engine: held in reset, the pending exchange ends and none starts until it is let go")
{
    Rig rig(link::Transport::Spi);
    REQUIRE(rig.toCyclic());
    rig.adapter.late_polls = 3;
    rig.tick();
    rig.engine.setHeld(true);
    CHECK(rig.engine.state() == LinkState::HeldInReset);
    rig.tick();
    CHECK_FALSE(rig.engine.quiet()); // still on the bus
    REQUIRE(rig.tickUntil([&] { return rig.engine.quiet(); }));
    const auto held = rig.engine.counters();
    for (int i = 0; i < 2000; ++i) {
        rig.tick();
    }
    CHECK(rig.engine.quiet());
    CHECK(rig.engine.counters().bus_errors == held.bus_errors);
    CHECK(rig.engine.counters().lost_cycles == held.lost_cycles);
    CHECK(rig.adapter.starts_while_pending == 0);
    rig.engine.setHeld(false);
    CHECK(rig.engine.state() == LinkState::Down);
    CHECK(rig.toCyclic());
}

TEST_CASE("aux link engine: a pending exchange is polled again; nothing starts until it ends")
{
    Rig rig(link::Transport::I2c);
    REQUIRE(rig.toCyclic());
    rig.adapter.late_polls = 3;
    rig.tick(); // starts the exchange that stays pending for three polls
    const EngineCounters before = rig.engine.counters();
    const size_t sent = rig.adapter.txs.size();
    for (int i = 0; i < 3; ++i) {
        rig.tick();
    }
    CHECK(rig.adapter.txs.size() == sent);
    CHECK(rig.adapter.starts_while_pending == 0);
    CHECK(rig.engine.counters().reply_late == before.reply_late + 1U);
    CHECK(rig.engine.counters().lost_cycles == before.lost_cycles + 3U);
    CHECK(rig.engine.counters().bus_errors == before.bus_errors);
    // It ends: its late reply is discarded and the next exchange starts.
    rig.tick();
    CHECK(rig.adapter.txs.size() == sent + 1U);
    CHECK(rig.engine.counters().good_cycles == before.good_cycles);
    for (int i = 0; i < 5; ++i) {
        rig.tick();
    }
    CHECK(rig.engine.state() == LinkState::Cyclic);
    CHECK(rig.engine.counters().good_cycles > before.good_cycles);
    CHECK(rig.adapter.starts_while_pending == 0);
}

TEST_CASE("aux link engine: armed while not cyclic is a lost link, and nothing is configured armed")
{
    Rig rig(link::Transport::Spi);
    REQUIRE(rig.toCyclic());
    // The aux reboots while disarmed, and an ARM races the restart (the core
    // checks LinkDown before the node raises it).
    rig.bootAux(identity(0x2222));
    REQUIRE(rig.tickUntil([&] { return rig.engine.state() != LinkState::Cyclic; }, 5));
    CHECK_FALSE(rig.engine.takeLinkLost());
    rig.engine.setArmed(true);
    rig.tick();
    CHECK(rig.engine.takeLinkLost());
    // Armed, the session gets through HELLO and waits: no CONFIGURE, START
    // or switch, and the lost link stays reported at every poll.
    for (int i = 0; i < 200; ++i) {
        rig.tick();
        REQUIRE(rig.engine.state() != LinkState::Cyclic);
        REQUIRE(rig.engine.takeLinkLost());
    }
    CHECK(rig.engine.state() == LinkState::Configuring);
    CHECK(rig.engine.helloValid());
    CHECK(rig.engine.epoch() == 0U);
    CHECK(rig.slave->activeEpoch() == 0U);
    CHECK_FALSE(rig.slave->pendingLayoutSwitch());
    // Disarmed, it configures.
    rig.engine.setArmed(false);
    REQUIRE(rig.toCyclic());
    CHECK(rig.slave->activeEpoch() == rig.engine.epoch());
    CHECK_FALSE(rig.engine.takeLinkLost());
}

TEST_CASE("aux link engine: arming during a reconfiguration never switches while armed")
{
    // Arm at every tick of a reconfiguration: whatever is in flight, the
    // epoch on the wire never changes while armed, and every poll that
    // leaves the link not cyclic reports the lost link.
    int lost_runs = 0;
    for (int at = 0; at < 60; ++at) {
        CAPTURE(at);
        Rig rig(link::Transport::I2c);
        REQUIRE(rig.toCyclic());
        rig.engine.setTiming(kPeriodUs, static_cast<uint16_t>(rig.engine.effectiveTimeoutMs() + 20U));
        for (int i = 0; i < at; ++i) {
            rig.tick();
        }
        const uint16_t armed_epoch = rig.engine.epoch();
        rig.engine.setArmed(true);
        bool lost = false;
        for (int i = 0; i < 60; ++i) {
            rig.tick();
            const bool lost_now = rig.engine.takeLinkLost();
            lost = lost || lost_now;
            if (rig.engine.state() != LinkState::Cyclic) {
                REQUIRE(lost_now);
            }
            const uint16_t epoch = rig.engine.epoch();
            REQUIRE((epoch == armed_epoch || epoch == 0U));
        }
        lost_runs += lost ? 1 : 0;
    }
    CHECK(lost_runs > 0);
    CHECK(lost_runs < 60);
}

TEST_CASE("aux link engine: an aux reset restarts the session and is reported")
{
    Rig rig(link::Transport::Spi);
    REQUIRE(rig.toCyclic());
    rig.bootAux(identity(0x2002));
    REQUIRE(rig.tickUntil([&] { return rig.engine.state() != LinkState::Cyclic; }, 5));
    uint16_t old_session = 0;
    uint16_t new_session = 0;
    REQUIRE(rig.engine.takeAuxReset(old_session, new_session));
    CHECK(old_session == 0x1001);
    CHECK(new_session == 0x2002);
    CHECK(rig.engine.resetCount() == 1U);
    CHECK_FALSE(rig.engine.takeLinkLost()); // disarmed
    REQUIRE(rig.toCyclic());

    // Armed, it is a lost link.
    rig.engine.setArmed(true);
    rig.tick();
    rig.bootAux(identity(0x3003));
    REQUIRE(rig.tickUntil([&] { return rig.engine.state() != LinkState::Cyclic; }, 5));
    CHECK(rig.engine.takeLinkLost());
    CHECK(rig.engine.resetCount() == 2U);
}

TEST_CASE("aux link engine: an empty or unconfigured reply restarts a running session")
{
    Rig rig(link::Transport::I2c);
    REQUIRE(rig.toCyclic());
    // The same aux drops its configuration without a new session id.
    rig.bootAux(identity(0x1001));
    REQUIRE(rig.tickUntil([&] { return rig.engine.state() != LinkState::Cyclic; }, 5));
    CHECK(rig.engine.resetCount() == 0U);
    REQUIRE(rig.toCyclic());
}

TEST_CASE("aux link engine: armed, the reply flags and the timeout report a lost link")
{
    Rig rig(link::Transport::Spi);
    REQUIRE(rig.toCyclic());
    rig.engine.setForced(0, true);
    rig.engine.setArmed(true);
    rig.tick();
    rig.tick();
    CHECK_FALSE(rig.engine.takeLinkLost());

    // DriveLink's loop stalls past the aux timeout: the aux trips, and its
    // replies keep the latch with the same arm generation.
    rig.bus.advanceAndPoll(static_cast<uint32_t>(rig.engine.effectiveTimeoutMs()) * 1000U + 2000U, 1000);
    REQUIRE(rig.tickUntil([&] { return rig.engine.takeLinkLost(); }, 3));

    // A fresh arm generation releases the latch.
    rig.engine.setArmed(false);
    REQUIRE(rig.toCyclic());
    rig.engine.setArmed(true);
    for (int i = 0; i < 5; ++i) {
        rig.tick();
    }
    CHECK_FALSE(rig.engine.takeLinkLost());

    // Every exchange lost while armed: the timeout reports it.
    rig.bus.setPersistentFault({aux_test::BusFault::Kind::DropBoth});
    REQUIRE(rig.tickUntil([&] { return rig.engine.state() == LinkState::Down; }, rig.engine.effectiveTimeoutMs() + 5));
    CHECK(rig.engine.takeLinkLost());
}

TEST_CASE("aux link engine: armed, a reply in another epoch reports a lost link")
{
    Rig rig(link::Transport::Spi);
    REQUIRE(rig.toCyclic());
    rig.engine.setForced(0, true);
    rig.engine.setArmed(true);
    rig.tick();
    rig.tick();
    CHECK_FALSE(rig.engine.takeLinkLost());
    const link::Layout layout = layoutFor(link::Transport::Spi);
    rig.adapter.rewrite_reply = [&](std::vector<uint8_t> &rx) {
        link::FrameHeader header;
        link::CyclicState state;
        link::Image image = link::Image::Configured;
        if (link::decodeReply(layout, rig.node, rx.data(), rx.size(), header, state, image) ==
            link::FrameError::None) {
            state.epoch = static_cast<uint16_t>(state.epoch + 1U);
            (void)link::encodeState(layout, rig.node, header.seq, state, rx.data(), rx.size());
        }
    };
    rig.tick(); // polls the last reply as it was; the next one is rewritten
    const uint32_t good = rig.engine.counters().good_cycles;
    rig.tick();
    CHECK(rig.engine.takeLinkLost());
    CHECK(rig.engine.counters().good_cycles == good);
    rig.adapter.rewrite_reply = nullptr;
    rig.engine.setArmed(false);
    REQUIRE(rig.toCyclic());
}

TEST_CASE("aux link engine: request stalls are retried, then the session restarts")
{
    Rig rig(link::Transport::Spi);
    REQUIRE(rig.tickUntil([&] { return rig.engine.state() == LinkState::Hello; }, 10));
    rig.tick();
    // The aux vanishes in the middle of HELLO.
    rig.removeAux();
    REQUIRE(rig.tickUntil([&] { return rig.engine.state() == LinkState::Down; },
                          static_cast<int>(link::kRequestStallExchanges * link::kRequestAttempts) + 10));
    CHECK(rig.engine.counters().request_retries == link::kRequestAttempts - 1U);
    // It comes back: a new session reaches cyclic.
    rig.bootAux(identity(0x5005));
    REQUIRE(rig.toCyclic());
}

TEST_CASE("aux link engine: no aux keeps the link down without retries")
{
    Rig rig(link::Transport::I2c);
    rig.removeAux();
    for (int i = 0; i < 100; ++i) {
        rig.tick();
    }
    CHECK(rig.engine.state() == LinkState::Down);
    CHECK(rig.engine.counters().request_retries == 0U);
    CHECK(rig.engine.counters().bus_errors >= 99U); // I2C: no acknowledge
    CHECK(rig.engine.replyAgeUs(rig.now()) == UINT32_MAX);
}

TEST_CASE("aux link engine: a node id mismatch keeps the link down")
{
    Rig rig(link::Transport::Spi, true, 3);
    rig.adapter.route_to = rig.node; // the bus reaches the aux at node 2
    for (int i = 0; i < 50; ++i) {
        rig.tick();
    }
    CHECK(rig.engine.state() == LinkState::Down);
    CHECK(rig.engine.counters().node_id_errors > 0U);
    CHECK(rig.engine.counters().good_cycles == 0U);
}

TEST_CASE("aux link engine: a refused channel holds the link down with its reason")
{
    Rig rig(link::Transport::Spi, false);
    link::ChannelConfig bad = aux_test::motor(0xFE, 0x10); // no such pin
    REQUIRE(rig.engine.addChannel(bad, 0x2405) == 0);
    REQUIRE(rig.tickUntil([&] { return rig.engine.lastRefusal() != 0U; }));
    Refusal refusal;
    REQUIRE(rig.engine.takeRefusal(refusal));
    CHECK(refusal.kind == refusal::kChannel);
    CHECK(refusal.reason == static_cast<uint8_t>(link::ConfigResult::NoSuchPin));
    CHECK(refusal.owner == 0x2405);
    CHECK(rig.engine.channelResult(0) == link::ConfigResult::NoSuchPin);
    CHECK(rig.engine.lastRefusal() == ((refusal::kChannel << 8U) | 2U));
    CHECK(rig.engine.state() == LinkState::Down);
    // After the hold it tries again, and is refused again.
    for (int i = 0; i < 900; ++i) {
        rig.tick();
    }
    CHECK(rig.engine.state() == LinkState::Down);
    REQUIRE(rig.tickUntil([&] { return rig.engine.takeRefusal(refusal); }, 400));
}

TEST_CASE("aux link engine: REJECTED (a motor released at reconfiguration) holds the link down")
{
    Rig rig(link::Transport::Spi);
    REQUIRE(rig.toCyclic());
    // A released motor (no force bit, a fresh arm generation): the aux
    // refuses CONFIGURE while it runs. (The aux types keep their force bits
    // set while disarmed; this test leaves them clear on purpose.)
    rig.engine.setArmed(true);
    rig.engine.setArmed(false);
    rig.engine.setForced(0, false);
    rig.tick();
    rig.engine.setTiming(kPeriodUs, 50);
    Refusal refusal;
    REQUIRE(rig.tickUntil([&] { return rig.engine.takeRefusal(refusal); }));
    CHECK(refusal.kind == refusal::kRejected);
    CHECK(refusal.reason == static_cast<uint8_t>(link::RejectReason::WrongState));
    CHECK(refusal.owner == kWholeRequest);
    CHECK(rig.engine.state() == LinkState::Down);
    // Held down on the empty image, the aux drops its configuration; with the
    // motor forced again the next session succeeds.
    rig.engine.setForced(0, true);
    REQUIRE(rig.toCyclic(2000));
    CHECK(rig.slave->activeEpoch() == rig.engine.epoch());
}

TEST_CASE("aux link engine: another firmware VERSION is a version mismatch")
{
    Rig rig(link::Transport::I2c);
    rig.bootAux(identity(0x1001, kMinor + 1U));
    REQUIRE(rig.tickUntil([&] { return rig.engine.versionMismatch(); }));
    CHECK(rig.engine.state() == LinkState::Down);
    CHECK(rig.engine.helloValid());
    for (int i = 0; i < 1500; ++i) {
        rig.tick();
    }
    CHECK(rig.engine.versionMismatch());
    CHECK(rig.engine.state() != LinkState::Cyclic);
    // The right firmware: the mismatch clears.
    rig.bootAux(identity(0x1002));
    REQUIRE(rig.toCyclic(2000));
    CHECK_FALSE(rig.engine.versionMismatch());
}

TEST_CASE("aux link engine: another link version, UNSUPPORTED and a malformed HELLO (scripted aux)")
{
    SUBCASE("link version 2")
    {
        ScriptedAux aux([](uint8_t, std::vector<uint8_t> &body) {
            body = helloBody(2);
            return link::msg::kHelloResponse;
        });
        AuxLinkEngine engine(aux, EngineConfig{0, kMajor, kMinor, kPatch});
        engine.setTiming(kPeriodUs, 0);
        int ticks = 0;
        while (!engine.versionMismatch() && ticks++ < 200) {
            tickScripted(engine, aux, 1);
        }
        CHECK(engine.versionMismatch());
        CHECK_FALSE(engine.helloValid());
        CHECK(engine.linkVersion() == 2U);
        CHECK(engine.state() == LinkState::Down);
    }
    SUBCASE("UNSUPPORTED")
    {
        ScriptedAux aux([](uint8_t request, std::vector<uint8_t> &body) {
            body.assign(4, 0);
            body.resize(link::encodeUnsupported(request, body.data(), body.size()));
            return link::msg::kUnsupported;
        });
        AuxLinkEngine engine(aux, EngineConfig{0, kMajor, kMinor, kPatch});
        engine.setTiming(kPeriodUs, 0);
        Refusal refusal;
        int ticks = 0;
        while (!engine.takeRefusal(refusal) && ticks++ < 200) {
            tickScripted(engine, aux, 1);
        }
        CHECK(refusal.kind == refusal::kUnsupported);
        CHECK(refusal.reason == link::msg::kHelloRequest);
        CHECK(engine.state() == LinkState::Down);
        CHECK_FALSE(engine.versionMismatch());
    }
    SUBCASE("a malformed HELLO")
    {
        ScriptedAux aux([](uint8_t, std::vector<uint8_t> &body) {
            body = helloBody();
            body.pop_back();
            return link::msg::kHelloResponse;
        });
        AuxLinkEngine engine(aux, EngineConfig{0, kMajor, kMinor, kPatch});
        engine.setTiming(kPeriodUs, 0);
        tickScripted(engine, aux, 150);
        CHECK_FALSE(engine.helloValid());
        CHECK_FALSE(engine.versionMismatch());
        CHECK(engine.state() == LinkState::Down);
    }
    SUBCASE("an unknown board, no channels: cyclic diagnostics")
    {
        ScriptedAux aux([](uint8_t, std::vector<uint8_t> &body) {
            body = helloBody();
            return link::msg::kHelloResponse;
        });
        AuxLinkEngine engine(aux, EngineConfig{0, kMajor, kMinor, kPatch});
        engine.setTiming(kPeriodUs, 0);
        tickScripted(engine, aux, 150);
        CHECK(engine.helloValid());
        CHECK(engine.boardMismatch());
        CHECK(engine.state() == LinkState::Cyclic);
    }
}

TEST_CASE("aux link engine: identity mismatch keeps only diagnostic exchanges")
{
    for (bool unknown_id : {false, true}) {
        CAPTURE(unknown_id);
        Rig rig(link::Transport::Spi);
        REQUIRE(rig.toCyclic());
        const auto *expected = rig.board.hardware;
        auto other = *expected;
        other.hash ^= 1U;
        if (unknown_id) {
            other.id = static_cast<drivelink::hwcaps::BoardId>(0xFEFF);
        }
        rig.board.hardware = &other;
        rig.bootAux(identity(0x1002));
        REQUIRE(rig.tickUntil([&] { return rig.engine.boardMismatch(); }));
        REQUIRE(rig.engine.helloValid());
        const uint32_t good = rig.engine.counters().good_cycles;
        for (int i = 0; i < 30; ++i) {
            rig.tick();
        }
        CHECK(rig.engine.counters().good_cycles >= good + 20U);
        CHECK(rig.engine.epoch() == 0U);
        CHECK(rig.slave->activeEpoch() == 0U);
        CHECK_FALSE(rig.slave->pendingLayoutSwitch());
        CHECK(rig.engine.state() == LinkState::Down);
        rig.engine.setArmed(true);
        rig.tick();
        CHECK(rig.engine.takeLinkLost());
        rig.engine.setArmed(false);

        rig.board.hardware = expected;
        rig.bootAux(identity(0x1003));
        REQUIRE(rig.toCyclic());
        CHECK_FALSE(rig.engine.boardMismatch());
        CHECK(rig.slave->activeEpoch() != 0U);
    }
}

TEST_CASE("aux link engine: the timeout floor and TimeoutTooShort")
{
    aux_test::FakeBus bus(link::Transport::Spi);
    FakeBusAdapter adapter(bus);
    adapter.exchange_us = 100;
    AuxLinkEngine engine(adapter, EngineConfig{2, kMajor, kMinor, kPatch});
    // Empty layout on SPI: 16 + 32 bytes each way, so the estimate is 196 µs.
    engine.setTiming(1000, 0);
    CHECK(engine.effectiveTimeoutMs() == 9U); // 3 ms + 5 ms + 0.196 ms, rounded up
    CHECK_FALSE(engine.timeoutTooShort());
    engine.setTiming(1000, 8);
    CHECK(engine.effectiveTimeoutMs() == 8U);
    CHECK(engine.timeoutTooShort());
    engine.setTiming(1000, 9);
    CHECK_FALSE(engine.timeoutTooShort());
    // A slow loop: the floor is over the cap.
    engine.setTiming(400'000, 0);
    CHECK(engine.effectiveTimeoutMs() == kMaxTimeoutMs);
    CHECK(engine.timeoutTooShort());
    engine.setTiming(400'000, 1000);
    CHECK(engine.timeoutTooShort());
    // The layout counts: an encoder channel lengthens the exchange.
    engine.setTiming(10'000, 0);
    const uint16_t before = engine.effectiveTimeoutMs();
    adapter.exchange_us = 2000;
    REQUIRE(engine.addChannel(aux_test::encoder(0x06, 0x07, 0, 3), 1) == 0);
    CHECK(engine.effectiveTimeoutMs() > before);
    // Channels only before the first exchange.
    REQUIRE(adapter.attach(2));
    engine.startExchange(static_cast<int64_t>(bus.now()));
    CHECK(engine.addChannel(aux_test::encoder(0x00, 0x01, 0, 2), 2) == -1);
}

namespace {

/// An aux bootloader that holds with `reason`: UPDATE_STATUS reports it,
/// the other program requests answer empty.
struct HoldingBootloader final : drivelink::aux_common::ProgramHandler {
    explicit HoldingBootloader(link::HoldReason why) : reason(why) {}
    link::HoldReason reason;
    int status_asked = 0;
    link::Program program() const override { return link::Program::Bootloader; }
    drivelink::aux_common::ProgramAnswer handle(uint8_t id, const uint8_t *, size_t, std::span<uint8_t> out,
                                                drivelink::aux_common::TimeUs) override
    {
        if (id != link::msg::kUpdateStatusRequest) {
            return drivelink::aux_common::ProgramAnswer::respond(0);
        }
        ++status_asked;
        link::UpdateReport report;
        report.hold_reason = reason;
        return drivelink::aux_common::ProgramAnswer::respond(link::encodeUpdateReport(report, out.data(), out.size()));
    }
    void responseDelivered(uint8_t, drivelink::aux_common::TimeUs) override {}
};

} // namespace

TEST_CASE("aux link engine: an aux held in its bootloader raises AuxInBootloader until its app answers")
{
    for (const link::HoldReason reason : {link::HoldReason::NoRecord, link::HoldReason::Requested,
                                          link::HoldReason::BadImage, link::HoldReason::Interrupted}) {
        CAPTURE(static_cast<int>(reason));
        Rig rig(link::Transport::Spi);
        HoldingBootloader boot(reason);
        // Another version: a bootloader's HELLO is not compared.
        rig.bootAux(identity(0x2001, kMinor + 1U), &boot);
        REQUIRE(rig.tickUntil([&] { return rig.engine.auxInBootloader(); }));
        CHECK(rig.engine.bootloaderHold() == reason);
        CHECK(rig.engine.hello().program == link::Program::Bootloader);
        CHECK_FALSE(rig.engine.versionMismatch());
        CHECK(rig.engine.state() == LinkState::Down);
        CHECK(boot.status_asked == 1);

        // Nothing is configured, the empty image keeps running, HELLO again every second.
        const uint32_t good = rig.engine.counters().good_cycles;
        const int64_t start = rig.now();
        while (rig.now() - start < 2'500'000) {
            rig.tick();
        }
        CHECK(rig.engine.counters().good_cycles > good + 1000U);
        CHECK(rig.slave->activeEpoch() == 0U);
        CHECK(rig.engine.epoch() == 0U);
        CHECK(boot.status_asked >= 3);
        CHECK(rig.engine.auxInBootloader());

        // ARM is refused: armed while not cyclic is a lost link.
        rig.engine.setArmed(true);
        rig.tick();
        CHECK(rig.engine.takeLinkLost());
        rig.engine.setArmed(false);

        // Its app answers: cleared, and configured as usual.
        rig.bootAux(identity(0x2002));
        REQUIRE(rig.toCyclic(4000));
        CHECK_FALSE(rig.engine.auxInBootloader());
        CHECK(rig.engine.bootloaderHold() == link::HoldReason::None);
        CHECK(rig.slave->activeEpoch() != 0U);
    }
}

TEST_CASE("aux link engine: a bootloader in its reset window raises nothing, and its app is configured")
{
    Rig rig(link::Transport::I2c);
    HoldingBootloader boot(link::HoldReason::Window);
    rig.bootAux(identity(0x3001), &boot);
    REQUIRE(rig.tickUntil([&] { return boot.status_asked > 0 && rig.engine.bootloaderHold() == link::HoldReason::Window; }));
    for (int i = 0; i < 50; ++i) {
        rig.tick();
    }
    CHECK_FALSE(rig.engine.auxInBootloader());
    CHECK(rig.engine.state() == LinkState::Down);
    CHECK(rig.slave->activeEpoch() == 0U);
    // The window ran out: the app starts with a new session id.
    rig.bootAux(identity(0x3002));
    REQUIRE(rig.toCyclic(4000));
    CHECK_FALSE(rig.engine.auxInBootloader());
}

TEST_CASE("aux link engine: a malformed UPDATE_STATUS holds the link down (scripted aux)")
{
    ScriptedAux aux([](uint8_t request, std::vector<uint8_t> &body) {
        if (request == link::msg::kHelloRequest) {
            body = helloBody();
            link::Hello hello;
            REQUIRE(link::decodeHello(body.data(), body.size(), hello));
            hello.program = link::Program::Bootloader;
            body.resize(link::kMaxHelloBytes);
            body.resize(link::encodeHello(hello, body.data(), body.size()));
            return link::msg::kHelloResponse;
        }
        body.assign(3, 0); // not an 18-byte report
        return link::msg::responseTo(request);
    });
    AuxLinkEngine engine(aux, EngineConfig{0, kMajor, kMinor, kPatch});
    engine.setTiming(kPeriodUs, 0);
    tickScripted(engine, aux, 200);
    CHECK(engine.helloValid());
    CHECK_FALSE(engine.auxInBootloader());
    CHECK(engine.state() == LinkState::Down);
}

// ---- PIN_DRIVE ------------------------------------------------------------------

namespace {

using drivelink::hwcaps::DriveLevel;
using link::LinkRole;
constexpr uint8_t kMiso = 0x1E; ///< of aux_test::stmBoard()

/// What a scripted aux answers to PIN_DRIVE.
enum class DriveAnswer { Ok, UnknownTarget, LevelMissing, Unsupported, Malformed, WrongState, BadBody };

/// An engine and a scripted aux on kStmBoard, whose program is `program`. CONFIGURE is never answered.
struct DriveScript {
    explicit DriveScript(link::Program program, bool with_motor = false)
        : aux([this, program](uint8_t request, std::vector<uint8_t> &body) { return respond(program, request, body); }),
          engine(aux, EngineConfig{0, kMajor, kMinor, kPatch})
    {
        aux.board = &aux_test::kStmBoard;
        if (with_motor) {
            REQUIRE(engine.addChannel(aux_test::motor(0x08, 0x10, 20000, 1), 0x2400) == 0);
        }
        engine.setTiming(kPeriodUs, 0);
    }

    uint8_t respond(link::Program program, uint8_t request, std::vector<uint8_t> &body)
    {
        body.assign(link::kMaxHelloBytes, 0);
        if (request == link::msg::kHelloRequest) {
            link::Hello hello;
            const auto plain = helloBody();
            REQUIRE(link::decodeHello(plain.data(), plain.size(), hello));
            hello.program = program;
            hello.mcu = link::McuKind::Stm32f411;
            hello.board_id = static_cast<uint16_t>(aux.board->id);
            hello.hwcaps_hash = aux.board->hash;
            body.resize(link::encodeHello(hello, body.data(), body.size()));
        } else if (request == link::msg::kPinDriveRequest) {
            return respondDrive(body);
        } else if (request == link::msg::kUpdateStatusRequest) {
            link::UpdateReport report;
            report.hold_reason = link::HoldReason::NoRecord;
            body.resize(link::encodeUpdateReport(report, body.data(), body.size()));
        } else if (request == link::msg::kEnterBootloaderRequest) {
            body.clear();
        } else {
            return 0; // no answer
        }
        return link::msg::responseTo(request);
    }

    uint8_t respondDrive(std::vector<uint8_t> &body)
    {
        const DriveAnswer now = answer;
        if (refusals > 0 && --refusals == 0) {
            answer = DriveAnswer::Ok;
        }
        if (now == DriveAnswer::Unsupported) {
            body.resize(link::encodeUnsupported(link::msg::kPinDriveRequest, body.data(), body.size()));
            return link::msg::kUnsupported;
        }
        if (now == DriveAnswer::Malformed || now == DriveAnswer::WrongState) {
            const auto reason = now == DriveAnswer::Malformed ? link::RejectReason::Malformed : link::RejectReason::WrongState;
            body.resize(link::encodeRejected({link::msg::kPinDriveRequest, reason}, body.data(), body.size()));
            return link::msg::kRejected;
        }
        link::PinDriveResponse response;
        if (now == DriveAnswer::UnknownTarget || now == DriveAnswer::LevelMissing) {
            response.result = now == DriveAnswer::UnknownTarget ? link::DriveResult::UnknownTarget : link::DriveResult::LevelMissing;
        }
        body.resize(link::encodePinDriveResponse(response, body.data(), body.size()));
        if (now == DriveAnswer::BadBody) {
            body.push_back(0);
        }
        return link::msg::kPinDriveResponse;
    }

    bool tickUntil(const std::function<bool()> &done, int max_ticks = 20000)
    {
        for (int i = 0; i < max_ticks && !done(); ++i) {
            tickScripted(engine, aux, 1);
        }
        return done();
    }
    int asked(uint8_t id) const { return static_cast<int>(std::count(aux.requests.begin(), aux.requests.end(), id)); }
    bool askedOnce(uint8_t id) { return tickUntil([&] { return asked(id) > 0; }); }

    void startUpdate(hw::ResetLine *reset = nullptr)
    {
        core::AuxUpdateJob::Begin b;
        b.size = 4000;
        b.target.mcu_kind = static_cast<uint8_t>(link::McuKind::Stm32f411);
        b.target.board_id = static_cast<uint16_t>(aux.board->id);
        job.reset(b);
        engine.startUpdate(job, reset, aux.now());
    }

    DriveAnswer answer = DriveAnswer::Ok;
    int refusals = 0; ///< answer Ok after this many; 0: `answer` stays
    core::AuxUpdateJob job;
    ScriptedAux aux;
    AuxLinkEngine engine;
};

using Ids = std::vector<uint8_t>;

} // namespace

TEST_CASE("aux link drive: PIN_DRIVE follows HELLO, with the link pins and the channels' outputs")
{
    DriveScript s(link::Program::App, true);
    s.engine.setPinDrive(0, 1, DriveLevel::Low);
    REQUIRE(s.askedOnce(link::msg::kPinDriveRequest));
    link::PinDriveRequest list;
    REQUIRE(link::decodePinDriveRequest(s.aux.message.data(), s.aux.message.size(), list));
    REQUIRE(list.count == 3);
    const auto is = [&](size_t i, link::DriveTarget target, uint8_t id, DriveLevel level) {
        const auto &e = list.entries[i];
        return e.target == target && e.id == id && e.level == static_cast<uint8_t>(level);
    };
    CHECK(is(0, link::DriveTarget::LinkRole, static_cast<uint8_t>(LinkRole::Miso), DriveLevel::Medium));
    CHECK(is(1, link::DriveTarget::ChannelPin, 0x08, DriveLevel::Medium));
    CHECK(is(2, link::DriveTarget::ChannelPin, 0x10, DriveLevel::Low));
    REQUIRE(s.askedOnce(link::msg::kConfigureRequest));
    CHECK(s.aux.requests == Ids{link::msg::kHelloRequest, link::msg::kPinDriveRequest, link::msg::kConfigureRequest});
    CHECK_FALSE(s.engine.driveNotApplied());
}

TEST_CASE("aux link drive: the settings reach the aux's pins, and auto is the default level")
{
    for (const link::Transport transport : {link::Transport::Spi, link::Transport::I2c}) {
        CAPTURE(static_cast<int>(transport));
        const bool spi = transport == link::Transport::Spi;
        Rig rig(transport);
        const std::vector<uint8_t> link_pins = spi ? std::vector<uint8_t>{kMiso} : std::vector<uint8_t>{50, 51};
        const uint8_t pwm = spi ? 0x08 : 1;
        for (const uint8_t pin : link_pins) {
            rig.hal.drives[pin] = DriveLevel::Auto;
        }
        REQUIRE(rig.tickUntil([&] { return rig.engine.state() == LinkState::Hello; }));
        for (const uint8_t pin : link_pins) {
            CHECK(rig.hal.drives[pin] == DriveLevel::Medium); // the new session's
        }
        REQUIRE(rig.toCyclic());
        for (const uint8_t pin : link_pins) {
            CHECK(rig.hal.drives[pin] == DriveLevel::Medium);
        }
        CHECK(rig.hal.drives[pwm] == DriveLevel::Medium);

        // A change while disarmed: one new session takes all of them.
        const uint16_t epoch = rig.engine.epoch();
        for (const LinkRole role : {LinkRole::Miso, LinkRole::Sda, LinkRole::Scl}) {
            rig.engine.setLinkDrive(role, DriveLevel::High);
        }
        rig.engine.setPinDrive(0, 0, DriveLevel::Low);
        rig.tick();
        CHECK(rig.engine.state() != LinkState::Cyclic);
        REQUIRE(rig.toCyclic());
        CHECK(rig.engine.epoch() == epoch + 1U);
        for (const uint8_t pin : link_pins) {
            CHECK(rig.hal.drives[pin] == DriveLevel::High);
        }
        CHECK(rig.hal.drives[pwm] == DriveLevel::Low);
        CHECK_FALSE(rig.engine.driveNotApplied());
        CHECK_FALSE(rig.engine.takeLinkLost());
        // The same value again changes nothing.
        rig.engine.setPinDrive(0, 0, DriveLevel::Low);
        rig.tick();
        CHECK(rig.engine.state() == LinkState::Cyclic);
    }
}

TEST_CASE("aux link drive: a change and ARM")
{
    Rig rig(link::Transport::Spi);
    REQUIRE(rig.toCyclic());
    SUBCASE("a change that arrives while armed waits for the disarm")
    {
        rig.engine.setArmed(true);
        rig.engine.setLinkDrive(LinkRole::Miso, DriveLevel::High);
        for (int i = 0; i < 100; ++i) {
            rig.tick();
            REQUIRE(rig.engine.state() == LinkState::Cyclic);
        }
        CHECK(rig.hal.drives[kMiso] == DriveLevel::Medium);
        CHECK_FALSE(rig.engine.takeLinkLost());
        rig.engine.setArmed(false);
        rig.tick();
        CHECK(rig.engine.state() != LinkState::Cyclic);
    }
    SUBCASE("ARM right after a change disarms the device")
    {
        rig.engine.setLinkDrive(LinkRole::Miso, DriveLevel::High);
        rig.tick();
        rig.engine.setArmed(true); // it was granted before LinkDown was raised
        rig.tick();
        CHECK(rig.engine.takeLinkLost());
        rig.engine.setArmed(false);
    }
    REQUIRE(rig.toCyclic());
    CHECK(rig.hal.drives[kMiso] == DriveLevel::High);
}

TEST_CASE("aux link drive: a change while armed, at any tick of the start, applies after the disarm")
{
    for (int ticks = 0; ticks < 40; ++ticks) {
        CAPTURE(ticks);
        Rig rig(link::Transport::Spi);
        for (int i = 0; i < ticks; ++i) {
            rig.tick();
        }
        rig.engine.setArmed(true);
        rig.engine.setLinkDrive(LinkRole::Miso, DriveLevel::High);
        rig.engine.setPinDrive(0, 0, DriveLevel::Low);
        for (int i = 0; i < 100; ++i) {
            rig.tick();
            REQUIRE(rig.hal.drives[0x08] != DriveLevel::Low); // no CONFIGURE while armed
        }
        rig.engine.setArmed(false);
        rig.tick();
        REQUIRE(rig.toCyclic(3000));
        CHECK(rig.hal.drives[kMiso] == DriveLevel::High);
        CHECK(rig.hal.drives[0x08] == DriveLevel::Low);
    }
}

TEST_CASE("aux link drive: the link is cyclic only at its levels, whichever frames of the start are lost")
{
    using Kind = aux_test::BusFault::Kind;
    // A request's last byte is its mailbox frame's when it has one: the cyclic frame arrives.
    for (const link::Transport transport : {link::Transport::Spi, link::Transport::I2c}) {
        for (const bool with_channels : {true, false}) {
            for (const Kind fault : {Kind::DropReply, Kind::CorruptRequestByte}) {
                for (int first = 0; first < 30; ++first) {
                    CAPTURE(static_cast<int>(transport));
                    CAPTURE(with_channels);
                    CAPTURE(static_cast<int>(fault));
                    CAPTURE(first);
                    Rig rig(transport, with_channels);
                    const auto &pin = rig.hal.drives[transport == link::Transport::Spi ? kMiso : 50];
                    rig.engine.setLinkDrive(LinkRole::Miso, DriveLevel::High);
                    rig.engine.setLinkDrive(LinkRole::Sda, DriveLevel::High);
                    rig.engine.setLinkDrive(LinkRole::Scl, DriveLevel::High);
                    for (int i = 0; i < 1500; ++i) {
                        if (i == first) {
                            rig.bus.setPersistentFault({.kind = fault});
                        } else if (i == first + 3) {
                            rig.bus.clearPersistentFault();
                        }
                        rig.tick();
                        REQUIRE((rig.engine.state() != LinkState::Cyclic || pin == DriveLevel::High));
                    }
                    CHECK(rig.engine.state() == LinkState::Cyclic);
                    CHECK_FALSE(rig.engine.driveNotApplied());
                }
            }
        }
    }
}

TEST_CASE("aux link drive: a refused channel is reported and the link pins get their levels all the same")
{
    const bool conflict = [] {
        bool two = false;
        SUBCASE("two channels on one pin") { two = true; }
        SUBCASE("a level the pin lacks") {}
        return two;
    }();
    Rig rig(aux_test::stmBoard(), conflict ? std::vector{aux_test::motor(0x08, 0x10, 20000, 1), aux_test::motor(0x08, 0x11, 20000, 1)}
                                           : std::vector{aux_test::motor(0x08, 0x10, 20000, 1)});
    if (!conflict) {
        rig.engine.setPinDrive(0, 1, DriveLevel::VeryHigh);
    }
    rig.engine.setLinkDrive(LinkRole::Miso, DriveLevel::High);
    REQUIRE(rig.tickUntil([&] { return rig.engine.lastRefusal() != 0U; }));
    const size_t channel = conflict ? 1 : 0;
    CHECK(rig.engine.channelResult(channel) == (conflict ? link::ConfigResult::PinConflict : link::ConfigResult::OutOfRange));
    Refusal refusal;
    REQUIRE(rig.engine.takeRefusal(refusal));
    CHECK(refusal.kind == refusal::kChannel);
    CHECK(refusal.owner == 0x2400 + channel);
    CHECK(rig.engine.state() == LinkState::Down);
    CHECK(rig.tickUntil([&] { return rig.hal.drives[kMiso] == DriveLevel::High; }, 20));
    CHECK_FALSE(rig.engine.driveNotApplied());
    for (int i = 0; i < 500; ++i) { // held on the empty image, with those levels
        rig.tick();
    }
    CHECK(rig.hal.drives[kMiso] == DriveLevel::High);
    CHECK(rig.engine.state() == LinkState::Down);
    if (!conflict) {
        rig.engine.setPinDrive(0, 1, DriveLevel::High);
        REQUIRE(rig.toCyclic());
        CHECK(rig.hal.drives[0x10] == DriveLevel::High);
    }
}

TEST_CASE("aux link drive: a link pin without its level stays at its default, with the warning")
{
    Rig rig(link::Transport::Spi);
    rig.engine.setLinkDrive(LinkRole::Miso, DriveLevel::VeryHigh);
    rig.engine.setPinDrive(0, 0, DriveLevel::Low);
    REQUIRE(rig.toCyclic());
    CHECK(rig.engine.driveNotApplied());
    CHECK(rig.hal.drives[kMiso] == DriveLevel::Medium);
    CHECK(rig.hal.drives[0x08] == DriveLevel::Low); // the rest of the list applies
    rig.engine.setLinkDrive(LinkRole::Miso, DriveLevel::Low);
    rig.tick();
    REQUIRE(rig.toCyclic());
    CHECK_FALSE(rig.engine.driveNotApplied());
    CHECK(rig.hal.drives[kMiso] == DriveLevel::Low);
}

TEST_CASE("aux link drive: a node without channels whose link breaks at its level is never cyclic")
{
    Rig rig(link::Transport::Spi, false);
    rig.adapter.rewrite_reply = [&](std::vector<uint8_t> &rx) {
        if (rig.hal.drives[kMiso] == DriveLevel::High) {
            std::fill(rx.begin(), rx.end(), uint8_t{0xFF});
        }
    };
    rig.engine.setLinkDrive(LinkRole::Miso, DriveLevel::High);
    int broken = 0;
    for (int i = 0; i < 2000; ++i) {
        rig.tick();
        REQUIRE(rig.engine.state() != LinkState::Cyclic);
        broken += rig.hal.drives[kMiso] == DriveLevel::High ? 1 : 0;
    }
    CHECK(broken > 0);
    rig.engine.setLinkDrive(LinkRole::Miso, DriveLevel::Low);
    REQUIRE(rig.toCyclic());
    CHECK(rig.hal.drives[kMiso] == DriveLevel::Low);
}

TEST_CASE("aux link drive: an aux that doesn't take the list runs at its defaults, with the warning")
{
    for (const DriveAnswer answer : {DriveAnswer::Unsupported, DriveAnswer::UnknownTarget, DriveAnswer::LevelMissing,
                                     DriveAnswer::Malformed}) {
        CAPTURE(static_cast<int>(answer));
        DriveScript with_motor(link::Program::App, true);
        with_motor.answer = answer;
        REQUIRE(with_motor.askedOnce(link::msg::kConfigureRequest));
        CHECK(with_motor.engine.driveNotApplied());
        CHECK(with_motor.engine.lastRefusal() == 0U);

        DriveScript s(link::Program::App);
        s.answer = answer;
        REQUIRE(s.tickUntil([&] { return s.engine.state() == LinkState::Cyclic; }));
        CHECK(s.engine.driveNotApplied());
        // A session that takes them clears it.
        s.answer = DriveAnswer::Ok;
        s.engine.setLinkDrive(LinkRole::Miso, DriveLevel::Low);
        tickScripted(s.engine, s.aux, 1);
        REQUIRE(s.tickUntil([&] { return s.engine.state() == LinkState::Cyclic; }));
        CHECK_FALSE(s.engine.driveNotApplied());
    }
}

TEST_CASE("aux link drive: a wrong state or a malformed answer holds, then a new session asks again")
{
    for (const DriveAnswer answer : {DriveAnswer::WrongState, DriveAnswer::BadBody}) {
        for (const auto program : {link::Program::App, link::Program::Bootloader}) {
            CAPTURE(static_cast<int>(answer));
            CAPTURE(static_cast<int>(program));
            DriveScript s(program);
            s.answer = answer;
            s.refusals = 1;
            REQUIRE(s.askedOnce(link::msg::kPinDriveRequest));
            tickScripted(s.engine, s.aux, 20);
            CHECK(s.engine.state() == LinkState::Down);
            CHECK((s.engine.lastRefusal() != 0U) == (answer == DriveAnswer::WrongState));
            CHECK_FALSE(s.engine.driveNotApplied());
            CHECK(s.asked(link::msg::kPinDriveRequest) == 1);
            REQUIRE(s.tickUntil([&] { return s.asked(link::msg::kPinDriveRequest) == 2; }));
            REQUIRE(s.tickUntil([&] { return s.engine.state() == LinkState::Cyclic || s.engine.auxInBootloader(); }));
        }
    }
}

TEST_CASE("aux link drive: a held bootloader gets the link pins once per session")
{
    DriveScript s(link::Program::Bootloader, true);
    s.engine.setLinkDrive(LinkRole::Miso, DriveLevel::High);
    REQUIRE(s.askedOnce(link::msg::kPinDriveRequest));
    link::PinDriveRequest list;
    REQUIRE(link::decodePinDriveRequest(s.aux.message.data(), s.aux.message.size(), list));
    CHECK(list.count == 1); // no channel pins
    CHECK(list.entries[0].target == link::DriveTarget::LinkRole);
    REQUIRE(s.tickUntil([&] { return s.asked(link::msg::kUpdateStatusRequest) == 3; }));
    CHECK(s.aux.requests == Ids{link::msg::kHelloRequest, link::msg::kPinDriveRequest, link::msg::kUpdateStatusRequest,
                                link::msg::kHelloRequest, link::msg::kUpdateStatusRequest, link::msg::kHelloRequest,
                                link::msg::kUpdateStatusRequest});
}

TEST_CASE("aux link drive: nothing is sent to an aux held in reset; the change is in its next session")
{
    Rig rig(link::Transport::Spi);
    REQUIRE(rig.toCyclic());
    rig.engine.setHeld(true);
    rig.engine.setLinkDrive(LinkRole::Miso, DriveLevel::High);
    const size_t sent = rig.adapter.txs.size();
    for (int i = 0; i < 50; ++i) {
        rig.tick();
    }
    CHECK(rig.adapter.txs.size() == sent);
    CHECK(rig.engine.state() == LinkState::HeldInReset);
    rig.engine.setHeld(false);
    REQUIRE(rig.toCyclic());
    CHECK(rig.hal.drives[kMiso] == DriveLevel::High);
}

TEST_CASE("aux link drive: an update sends PIN_DRIVE before UPDATE_STATUS, and goes on without it")
{
    for (const DriveAnswer answer : {DriveAnswer::Ok, DriveAnswer::Unsupported, DriveAnswer::UnknownTarget,
                                     DriveAnswer::LevelMissing, DriveAnswer::Malformed}) {
        CAPTURE(static_cast<int>(answer));
        DriveScript s(link::Program::Bootloader);
        s.answer = answer;
        s.startUpdate();
        REQUIRE(s.askedOnce(link::msg::kUpdateBeginRequest));
        CHECK(s.aux.requests == Ids{link::msg::kHelloRequest, link::msg::kPinDriveRequest,
                                    link::msg::kUpdateStatusRequest, link::msg::kUpdateBeginRequest});
        CHECK(s.job.active());
        CHECK(s.engine.driveNotApplied() == (answer != DriveAnswer::Ok));
    }
}

TEST_CASE("aux link drive: an update asks again after a wrong state, up to a bound")
{
    DriveScript s(link::Program::Bootloader);
    s.answer = DriveAnswer::WrongState;
    SUBCASE("it passes")
    {
        s.refusals = 2;
        s.startUpdate();
        REQUIRE(s.askedOnce(link::msg::kUpdateBeginRequest));
        CHECK(s.asked(link::msg::kPinDriveRequest) == 3);
        CHECK(s.asked(link::msg::kHelloRequest) == 1);
        CHECK(s.job.active());
        CHECK_FALSE(s.engine.driveNotApplied());
    }
    SUBCASE("it stays")
    {
        s.startUpdate();
        REQUIRE(s.tickUntil([&] { return !s.job.active(); }));
        CHECK(s.job.status().error == core::AuxUpdateJob::Error::Refused);
        CHECK(s.asked(link::msg::kPinDriveRequest) == static_cast<int>(UpdateDriver::kMaxTries));
    }
    SUBCASE("an abort meanwhile starts the app")
    {
        s.startUpdate();
        REQUIRE(s.askedOnce(link::msg::kPinDriveRequest));
        s.job.requestAbort();
        REQUIRE(s.askedOnce(link::msg::kBootAppRequest));
        CHECK(s.asked(link::msg::kUpdateStatusRequest) == 0);
    }
}

TEST_CASE("aux link drive: a level that breaks the link ends an update")
{
    DriveScript s(link::Program::Bootloader);
    s.aux.breaks_at_drive = true;
    s.startUpdate();
    REQUIRE(s.tickUntil([&] { return !s.job.active(); }));
    CHECK(s.job.status().error == core::AuxUpdateJob::Error::Unreachable);
    CHECK(s.asked(link::msg::kPinDriveRequest) == static_cast<int>(UpdateDriver::kMaxTries));
}

TEST_CASE("aux link drive: a level that breaks the link after UPDATE_BEGIN ends the update, and an abort of it")
{
    for (const bool abort : {false, true}) {
        CAPTURE(abort);
        DriveScript s(link::Program::Bootloader); // never answers UPDATE_BEGIN
        s.startUpdate();
        REQUIRE(s.askedOnce(link::msg::kUpdateBeginRequest));
        const int before = s.asked(link::msg::kPinDriveRequest);
        s.aux.breaks_at_drive = true;
        if (abort) {
            s.job.requestAbort();
        }
        REQUIRE(s.tickUntil([&] { return !s.job.active(); }));
        CHECK(s.asked(link::msg::kPinDriveRequest) == before + static_cast<int>(UpdateDriver::kMaxTries));
        if (abort) {
            CHECK(s.job.state() == core::AuxUpdateJob::State::Idle);
        } else {
            CHECK(s.job.status().error == core::AuxUpdateJob::Error::LinkLost);
        }
    }
}

TEST_CASE("aux link drive: after an NRST pulse ENTER_BOOTLOADER still comes first")
{
    struct Line final : hw::ResetLine {
        explicit Line(ScriptedAux &a) : aux(a) {}
        core_os::Err hold(bool in_reset) override
        {
            ++calls;
            aux.silent = in_reset;
            return core_os::kOk;
        }
        ScriptedAux &aux;
        int calls = 0;
    };
    DriveScript s(link::Program::Bootloader);
    Line line(s.aux);
    s.aux.silent = true; // it hangs
    s.startUpdate(&line);
    REQUIRE(s.askedOnce(link::msg::kUpdateBeginRequest));
    CHECK(line.calls == 2);
    CHECK(s.aux.requests == Ids{link::msg::kEnterBootloaderRequest, link::msg::kHelloRequest,
                                link::msg::kPinDriveRequest, link::msg::kUpdateStatusRequest,
                                link::msg::kUpdateBeginRequest});
}
