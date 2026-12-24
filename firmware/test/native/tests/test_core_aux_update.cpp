// Core family AuxUpdate: the service against a test node, over the wire and
// across threads, then the whole path through link.aux and bus.sim's aux.

#include "doctest.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <functional>
#include <memory>
#include <thread>
#include <vector>

#include "armable_core.hpp"
#include "aux_module_manual.hpp"
#include "bus_sim.hpp"
#include "core/command_service.hpp"
#include "core/core.hpp"
#include "core/persistence.hpp"
#include "core_os/native_task.hpp"
#include "drivelink/protocol/aux_update_codec.hpp"
#include "drivelink/protocol/gen/type_actuator_mock.hpp"
#include "drivelink/protocol/gen/type_bus_sim.hpp"
#include "drivelink/protocol/gen/type_link_aux.hpp"
#include "drivelink/protocol/gen/type_loop.hpp"
#include "mod_aux_link/module.hpp"
#include "native_reset_line.hpp"
#include "mod_mock/modules.hpp"
#include "real_clock.hpp"

namespace {

namespace p = drivelink::protocol;
namespace au = p::aux_update;
namespace defs = p::defs;
namespace lp = defs::loop;
namespace la = defs::link_aux;
namespace bs = defs::bus_sim;
using core::AuxUpdateJob;
using core::Detail;
using core::Result;
using State = AuxUpdateJob::State;
using Error = AuxUpdateJob::Error;

/// An instance (of bus.sim's type, which has few items) that hands the job to the test.
struct TestNode final : core::Instance, core::AuxUpdateNode {
    static inline TestNode *last = nullptr;
    static inline core::AuxUpdateFit fit = core::AuxUpdateFit::Ok;
    core::AuxUpdateJob *job = nullptr;

    TestNode() { last = this; }
    bool start(core::InstanceContext &ctx) override
    {
        return ctx.bindParam(bs::kTransport, &m_transport) && ctx.bindParam(bs::kPresentMask, &m_mask) &&
               ctx.bindParam(bs::kLossPermille, &m_loss) && ctx.bindSignal(bs::kExchanges, &m_exchanges) &&
               ctx.bindSignal(bs::kDropped, &m_dropped);
    }
    void tick(const core::TickContext &) override {}
    void *queryInterface(uint32_t id) override
    {
        return id == core::kAuxUpdateInterface ? static_cast<core::AuxUpdateNode *>(this) : nullptr;
    }
    core::AuxUpdateFit auxUpdateFit(AuxUpdateJob::Kind, const au::Begin &) const override { return fit; }
    void startAuxUpdate(core::AuxUpdateJob &j) override { job = &j; }

private:
    enum class Transport : uint8_t { Spi = 1 } m_transport = Transport::Spi;
    uint16_t m_mask = 0, m_loss = 0;
    uint32_t m_exchanges = 0, m_dropped = 0;
};
core::Instance *makeTestNode(const core::InstanceConfig &) { return new TestNode(); }
const core::ModuleType kTestNodeType{bs::kDesc, makeTestNode};

core::persist::StoredInstance entry(uint8_t type, uint8_t instance, uint8_t loop, const char *label,
                                    std::vector<core::ParamPair> pairs)
{
    core::persist::StoredInstance e{};
    e.type_id = type;
    e.instance = instance;
    e.loop = loop;
    std::snprintf(e.label, sizeof(e.label), "%s", label);
    e.pairs = std::move(pairs);
    return e;
}

std::vector<uint8_t> simImage(uint32_t size, const char *version = "0.0.0", const char *name = "sim_spi",
                              uint16_t board = 0xF010)
{
    std::vector<uint8_t> image(size);
    for (size_t i = 0; i < image.size(); ++i) {
        image[i] = static_cast<uint8_t>(i * 7U + i / 251U);
    }
    auto d = p::appDescriptorPlaceholder({1, board, 0, version, name});
    const auto elf = p::sha256(std::span(image).first(64));
    std::copy(elf.begin(), elf.end(), d.begin() + 56);
    std::copy_n(elf.begin(), 8, d.begin() + 48);
    std::copy(d.begin(), d.end(), image.begin() + 512);
    return image;
}

au::Begin beginOf(const std::vector<uint8_t> &image, uint8_t type = la::kTypeId)
{
    p::AppDescriptor d;
    REQUIRE(p::findAppDescriptor(image, d));
    return {{type, 0}, static_cast<uint32_t>(image.size()), p::sha256(image), au::targetOf(d)};
}

/// STATUS with no update.
au::Status idle()
{
    au::Status s;
    s.chunk = au::kChunkBytes;
    return s;
}

struct Fixture {
    Manual manual;
    core_os::KvStore store;
    core::Core c{core::CoreConfig{}};
    std::unique_ptr<core::CommandService> service;
    std::vector<uint8_t> body; ///< of the last reply
    int64_t tick_us = 0;       ///< how far each tick moves the clock, besides the time it takes

    using Layout = std::vector<core::persist::StoredInstance>;

    explicit Fixture(bool sim, bool node = true)
        : Fixture(sim, sim    ? Layout{entry(bs::kTypeId, 0, 0, "bus", {}),
                                       entry(la::kTypeId, 0, 0, "aux0", {{la::kBus, defs::wiringRef(bs::kTypeId, 0)}})}
                       : node ? Layout{entry(bs::kTypeId, 0, 0, "node", {})}
                              : Layout{})
    {
    }

    Fixture(bool sim, const Layout &more)
    {
        TestNode::last = nullptr;
        TestNode::fit = core::AuxUpdateFit::Ok;
        Layout layout{
            entry(defs::kLoopTypeId, 0, core::kNoLoop, "loop0", {{lp::kRateHz, 100}}),
            entry(defs::kLoopTypeId, 1, core::kNoLoop, "loop1", {{lp::kRateHz, 100}, {lp::kRealtime, 1}}),
            entry(defs::actuator_mock::kTypeId, 0, 1, "motor", {}),
        };
        layout.insert(layout.end(), more.begin(), more.end());
        const std::array<const core::ModuleType *, 6> types{
            sim ? &mod_bus::sim::kBusSimType : &kTestNodeType, &mod_aux_link::kAuxLinkType,
            mod_mock::kTypes[0], mod_mock::kTypes[1], mod_mock::kTypes[2], mod_mock::kTypes[3]};
        armable_core::start(c, store, types, layout);
        service = std::make_unique<core::CommandService>(c, core::DeviceInfo{});
    }

    void tick()
    {
        core_os::native::skipTime(tick_us);
        c.loop(0).runTick(1);
        c.loop(1).runTick(1);
    }
    /// Ticks as fast as they run: an update takes thousands.
    bool tickUntil(const std::function<bool()> &done)
    {
        const auto until = std::chrono::steady_clock::now() + real_clock::kHangGuard;
        while (!done() && std::chrono::steady_clock::now() < until) {
            tick();
        }
        return done();
    }

    core::Status request(defs::AuxUpdateOp op, const std::vector<uint8_t> &payload = {}, size_t capacity = 1024)
    {
        std::vector<uint8_t> req{p::core_wire::kVersion, 1, static_cast<uint8_t>(defs::Family::AuxUpdate),
                                 static_cast<uint8_t>(op)};
        req.insert(req.end(), payload.begin(), payload.end());
        std::vector<uint8_t> reply(capacity);
        const size_t n = service->handle(req, reply);
        REQUIRE(n >= p::core_wire::kResponseHeader);
        body.assign(reply.begin() + p::core_wire::kResponseHeader, reply.begin() + static_cast<std::ptrdiff_t>(n));
        core::Status st;
        st.result = static_cast<Result>(reply[4]);
        st.detail = static_cast<Detail>(reply[5]);
        return st;
    }
    core::Status begin(const au::Begin &b, defs::AuxUpdateOp op = defs::AuxUpdateOp::Begin)
    {
        std::vector<uint8_t> payload(au::kBeginBytes);
        p::wire::Writer w(payload.data(), payload.size());
        REQUIRE(au::writeBegin(w, b));
        return request(op, payload);
    }
    core::Status write(uint32_t offset, std::span<const uint8_t> bytes, au::WriteAck *ack = nullptr)
    {
        std::vector<uint8_t> payload(6 + bytes.size());
        p::wire::Writer w(payload.data(), payload.size());
        w.appendU32Le(offset);
        w.appendU16Le(static_cast<uint16_t>(bytes.size()));
        w.appendBytes(bytes.data(), bytes.size());
        const auto st = request(defs::AuxUpdateOp::Write, payload);
        if (ack != nullptr) {
            p::wire::Reader r(body.data(), body.size());
            REQUIRE(au::readWriteAck(r, *ack));
        }
        return st;
    }
    au::Status status()
    {
        REQUIRE(request(defs::AuxUpdateOp::Status).ok());
        au::Status s;
        p::wire::Reader r(body.data(), body.size());
        REQUIRE(au::readStatus(r, s));
        return s;
    }

    /// As the host does it, to the end.
    au::Status update(const std::vector<uint8_t> &image, uint32_t stop_at = UINT32_MAX,
                      defs::AuxUpdateOp op = defs::AuxUpdateOp::Begin)
    {
        REQUIRE(begin(beginOf(image), op).ok());
        au::Status s;
        REQUIRE(tickUntil([&] { s = status(); return s.state == State::Receiving || !au::isActive(s.state); }));
        bool finished = false;
        REQUIRE(tickUntil([&] {
            s = status();
            if (s.state != State::Receiving) {
                return !au::isActive(s.state);
            }
            if (s.programmed >= stop_at) {
                return true;
            }
            const uint32_t n = std::min({uint32_t{s.chunk}, uint32_t{s.free}, s.size - s.next_offset});
            if (s.next_offset < s.size && n > 0U) {
                REQUIRE(write(s.next_offset, std::span(image).subspan(s.next_offset, n)).ok());
            } else if (s.next_offset == s.size && !finished) {
                REQUIRE(request(defs::AuxUpdateOp::Finish).ok());
                finished = true;
            }
            return false;
        }));
        return s;
    }

    uint32_t signal(uint16_t id, uint8_t instance = 0) const
    {
        const auto *r = c.findRecord(la::kTypeId, instance);
        const auto i = r->itemIndex(id);
        return core::loadValue(r->desc->items[i].type, r->bindings[i].ptr);
    }
    bool is(mod_aux_link::LinkState state, uint8_t instance = 0) const
    {
        return signal(la::kState, instance) == static_cast<uint32_t>(state);
    }
    bool cyclic(uint8_t instance = 0)
    {
        return tickUntil([&] { return is(mod_aux_link::LinkState::Cyclic, instance); });
    }
};

constexpr auto kRecover = defs::AuxUpdateOp::Recover;
constexpr uint8_t kNrst0 = 1;
constexpr uint8_t kNrst1 = 2;

/// Two auxes on one bus.sim, with their NRST lines.
struct RecoveryFixture : Fixture {
    explicit RecoveryFixture(bool i2c = false, uint8_t nrst0 = kNrst0, uint8_t nrst1 = kNrst1)
        : Fixture(true, Layout{entry(bs::kTypeId, 0, 0, "bus", {{bs::kTransport, i2c ? 2U : 1U}}),
                               node(0, i2c ? 8 : 0, nrst0), node(1, i2c ? 9 : 1, nrst1)}),
          boot_name(i2c ? "sim_boot_i2c" : "sim_boot_spi"), board(i2c ? 0xF011 : 0xF010)
    {
        tick_us = 10'000;
    }

    static core::persist::StoredInstance node(uint8_t instance, uint8_t id, uint8_t nrst)
    {
        return entry(la::kTypeId, instance, 0, instance == 0 ? "aux0" : "aux1",
                     {{la::kBus, defs::wiringRef(bs::kTypeId, 0)}, {la::kNodeId, id}, {la::kNrst, nrst}});
    }
    std::vector<uint8_t> bootImage(uint32_t size = 3000) const { return simImage(size, "0.7.1", boot_name, board); }

    const char *boot_name;
    uint16_t board;
};

} // namespace

TEST_CASE("AuxUpdate: BEGIN's refusals")
{
    Fixture f(false);
    const auto image = simImage(3000);
    const auto good = beginOf(image, bs::kTypeId);
    CHECK(f.status() == idle());

    auto b = good;
    b.node.instance = 5;
    CHECK(f.begin(b).detail == Detail::UnknownRef);
    b.node = {defs::actuator_mock::kTypeId, 0};
    CHECK(f.begin(b).detail == Detail::Unsupported);
    TestNode::fit = core::AuxUpdateFit::Image;
    CHECK(f.begin(good).detail == Detail::AuxUpdateImage);
    TestNode::fit = core::AuxUpdateFit::Wiring;
    CHECK(f.begin(good, kRecover).detail == Detail::AuxRecoveryWiring);
    TestNode::fit = core::AuxUpdateFit::Ok;
    CHECK(f.request(defs::AuxUpdateOp::Begin, std::vector<uint8_t>(au::kBeginBytes - 1U, 1)).detail == Detail::BadValue);
    CHECK(f.request(kRecover, std::vector<uint8_t>(au::kBeginBytes + 1U, 1)).detail == Detail::BadValue);
    CHECK(f.request(static_cast<defs::AuxUpdateOp>(7)).detail == Detail::Unsupported);
    CHECK(f.request(defs::AuxUpdateOp::Finish, {0}).detail == Detail::BadValue);
    CHECK(f.request(defs::AuxUpdateOp::Status, {}, p::core_wire::kResponseHeader + au::kStatusBytes - 1U).detail ==
          Detail::BufferTooSmall);
    CHECK(TestNode::last->job == nullptr);
    CHECK_FALSE(f.c.blocksArm());

    // Armed: only STATUS.
    REQUIRE(f.c.arm().ok());
    CHECK(f.begin(good).detail == Detail::LockedWhileArmed);
    CHECK(f.begin(good, kRecover).detail == Detail::LockedWhileArmed);
    CHECK(f.write(0, std::span(image).first(4)).detail == Detail::LockedWhileArmed);
    CHECK(f.request(defs::AuxUpdateOp::Finish).detail == Detail::LockedWhileArmed);
    CHECK(f.request(defs::AuxUpdateOp::Abort).detail == Detail::LockedWhileArmed);
    CHECK(f.status().state == State::Idle);
    f.c.disarm();
    f.tick();

    REQUIRE(f.begin(good).ok());
    REQUIRE(TestNode::last->job != nullptr);
    CHECK(f.status().state == State::Entering);
    CHECK(f.status().node == good.node);
    // Active at once: no ARM, no other update, no OTA.
    CHECK(f.c.arm().detail == Detail::AuxUpdateActive);
    CHECK(f.c.blocksArm());
    CHECK(f.begin(good).ok());
    CHECK(f.begin(good, kRecover).detail == Detail::AuxUpdateActive); // the same image, another job
    b = good;
    b.sha256[0] ^= 1U;
    CHECK(f.begin(b).detail == Detail::AuxUpdateActive);
    CHECK(f.c.ota().begin(4096, {}).detail == Detail::AuxUpdateActive);
    // Ended with an error: free again, and readable until cleared.
    TestNode::last->job->fail(Error::Hash, 7);
    CHECK(f.status().error == Error::Hash);
    CHECK(f.status().error_detail == 7U);
    CHECK_FALSE(f.c.blocksArm());
    CHECK(f.c.arm().ok());
    f.c.disarm();
    f.tick();
    REQUIRE(f.request(defs::AuxUpdateOp::Abort).ok());
    CHECK(f.status() == idle());
}

TEST_CASE("AuxUpdate: an OTA transaction refuses BEGIN")
{
    Fixture f(false);
    const auto image = simImage(3000);
    REQUIRE(f.c.ota().begin(4096, {}).ok());
    CHECK(f.begin(beginOf(image, bs::kTypeId)).detail == Detail::OtaActive);
    REQUIRE(f.c.ota().abort().ok());
    CHECK(f.begin(beginOf(image, bs::kTypeId)).ok());
}

TEST_CASE("AuxUpdate: no node that updates, no buffer")
{
    Fixture f(false, false);
    CHECK(f.begin(beginOf(simImage(3000), bs::kTypeId)).detail == Detail::UnknownRef);
    CHECK(f.write(0, std::array<uint8_t, 4>{}).detail == Detail::WrongState);
    CHECK(f.request(defs::AuxUpdateOp::Finish).detail == Detail::WrongState);
    CHECK(f.request(defs::AuxUpdateOp::Abort).ok());
    CHECK(f.status().state == State::Idle);
}

TEST_CASE("AuxUpdate: WRITE's offsets, the full buffer and FINISH")
{
    Fixture f(false);
    const auto image = simImage(4000);
    const std::span<const uint8_t> bytes(image);
    REQUIRE(f.begin(beginOf(image, bs::kTypeId)).ok());
    auto &job = *TestNode::last->job;
    CHECK(f.write(0, bytes.first(512)).detail == Detail::WrongState); // not Receiving yet
    CHECK(f.body.empty());
    job.startReceiving(1000); // resumed
    CHECK(f.status().next_offset == 1000U);
    CHECK(f.status().free == AuxUpdateJob::kRingBytes);
    au::WriteAck ack;
    CHECK(f.write(0, bytes.first(512), &ack).ok()); // taken before
    CHECK(ack == au::WriteAck{1000, 2048});
    CHECK(f.write(900, bytes.subspan(900, 200), &ack).detail == Detail::AuxUpdateOffset);
    CHECK(f.write(1001, bytes.subspan(1001, 100), &ack).detail == Detail::AuxUpdateOffset);
    CHECK(f.write(UINT32_MAX, bytes.first(1), &ack).detail == Detail::AuxUpdateOffset);
    CHECK(ack == au::WriteAck{1000, 2048});
    CHECK(f.request(defs::AuxUpdateOp::Write, {0, 0, 0, 0, 0, 0}).detail == Detail::BadValue);

    for (uint32_t at = 1000; at < 3048; at += 512) {
        CHECK(f.write(at, bytes.subspan(at, 512), &ack).ok());
        CHECK(ack == au::WriteAck{at + 512U, static_cast<uint16_t>(3048U - at - 512U)});
    }
    const auto full = f.write(3048, bytes.subspan(3048, 512), &ack);
    CHECK(full.result == Result::Busy);
    CHECK(full.detail == Detail::AuxUpdateFull);
    CHECK(ack == au::WriteAck{3048, 0});
    CHECK(f.request(defs::AuxUpdateOp::Finish).detail == Detail::WrongState);

    std::vector<uint8_t> out(1020);
    job.read(1000, out);
    CHECK(std::equal(out.begin(), out.end(), image.begin() + 1000));
    job.consume(2020);
    CHECK(f.status().programmed == 2020U);
    CHECK(f.write(3048, bytes.subspan(3048, 512), &ack).ok());
    CHECK(f.write(3560, bytes.subspan(3560, 440), &ack).ok());
    CHECK(ack.next_offset == 4000U);
    CHECK(f.write(4000, bytes.first(1), &ack).detail == Detail::AuxUpdateOffset); // past the size
    out.resize(1980);
    job.read(2020, out);
    CHECK(std::equal(out.begin(), out.end(), image.begin() + 2020)); // across the wrap
    REQUIRE(f.request(defs::AuxUpdateOp::Finish).ok());
    CHECK(job.finishRequested());
    CHECK(f.request(defs::AuxUpdateOp::Finish).ok());
    job.consume(4000);
    job.setState(State::Done);
    CHECK(f.request(defs::AuxUpdateOp::Finish).ok()); // a lost answer
    CHECK(f.c.arm().ok());
}

TEST_CASE("AuxUpdate: an abort holds until the loop has let go")
{
    Fixture f(false);
    const auto image = simImage(3000);
    REQUIRE(f.begin(beginOf(image, bs::kTypeId)).ok());
    auto &job = *TestNode::last->job;
    job.startReceiving(0);
    REQUIRE(f.request(defs::AuxUpdateOp::Abort).ok());
    CHECK(job.abortRequested());
    CHECK(f.c.arm().detail == Detail::AuxUpdateActive);
    CHECK(f.begin(beginOf(image, bs::kTypeId)).detail == Detail::AuxUpdateActive);
    CHECK(f.write(0, std::span(image).first(4)).detail == Detail::WrongState);
    job.setState(State::Idle);
    CHECK(f.c.arm().ok());
    f.c.disarm();
    f.tick();
    REQUIRE(f.begin(beginOf(image, bs::kTypeId)).ok());
    CHECK_FALSE(job.abortRequested());
}

TEST_CASE("AuxUpdate: the bytes cross from the config caller to a loop on another thread")
{
    Fixture f(false);
    const auto image = simImage(200'001);
    REQUIRE(f.begin(beginOf(image, bs::kTypeId)).ok());
    auto &job = *TestNode::last->job;
    std::vector<uint8_t> got(image.size());
    std::atomic<bool> stop{false};
    std::thread loop([&] {
        job.startReceiving(0);
        uint32_t at = 0;
        while (!stop.load() && (!job.finishRequested() || at < image.size())) {
            const uint32_t n = std::min<uint32_t>(job.accepted() - at, 1020);
            if (n == 0U) {
                std::this_thread::yield();
                continue;
            }
            job.read(at, std::span(got).subspan(at, n));
            at += n;
            job.consume(at);
        }
        job.setState(State::Done);
    });
    REQUIRE(real_clock::waitUntil([&] { return job.state() == State::Receiving; }));
    uint32_t at = 0;
    const bool sent = real_clock::waitUntil(
        [&] { return at == image.size(); },
        [&] {
            for (int i = 0; i < 1000 && at < image.size(); ++i) {
                au::WriteAck ack;
                const auto st = f.c.auxUpdate().write(
                    at, std::span(image).subspan(at, std::min<size_t>(512, image.size() - at)), ack);
                at = ack.next_offset;
                if (st.detail == Detail::AuxUpdateFull) {
                    std::this_thread::yield();
                }
            }
        });
    if (sent) {
        CHECK(f.c.auxUpdate().finish().ok());
    } else {
        stop.store(true);
    }
    loop.join();
    REQUIRE(sent);
    CHECK(got == image);
    CHECK(f.status().programmed == image.size());
}

TEST_CASE("AuxUpdate: STATUS has an error only with the Error state, also while the loop fails the job")
{
    constexpr unsigned kRounds = 20'000;
    core::AuxUpdateJob job;
    std::atomic<unsigned> round{0};
    std::thread loop([&] {
        for (unsigned n = 1; n <= kRounds; ++n) {
            while (round.load(std::memory_order_acquire) != n) {
                std::this_thread::yield();
            }
            job.fail(core::AuxUpdateJob::Error::LinkLost, 7);
        }
    });
    unsigned mixed = 0;
    for (unsigned n = 1; n <= kRounds; ++n) {
        job.reset({});
        round.store(n, std::memory_order_release);
        while (true) {
            const auto s = job.status();
            mixed += (s.state == State::Error) != (s.error == core::AuxUpdateJob::Error::LinkLost) ? 1U : 0U;
            if (s.state == State::Error) {
                break;
            }
        }
    }
    loop.join();
    CHECK(mixed == 0U);
}

TEST_CASE("AuxUpdate: bus.sim's aux is updated through link.aux")
{
    Fixture f(true);
    REQUIRE(f.cyclic());
    const auto image = simImage(30'001, "9.8.7");
    const auto s = f.update(image);
    CAPTURE(static_cast<int>(s.error));
    CAPTURE(s.error_detail);
    REQUIRE(s.state == State::Done);
    CHECK(s.programmed == image.size());
    CHECK(s.erase_done == 2U); // 16 KB and 64 KB
    // The new app runs: another version than the main's, which blocks ARM.
    REQUIRE(f.tickUntil([&] { return f.signal(la::kFwVersion) == 0x090807U; }));
    CHECK(f.c.arm().detail == Detail::BlocksArm);
    // The matching one brings it back.
    REQUIRE(f.update(simImage(5000, "0.7.1")).state == State::Done);
    REQUIRE(f.cyclic());
    f.tick();
    CHECK(f.c.arm().ok());
}

TEST_CASE("AuxUpdate: bus.sim's aux refuses another board's image; an interrupted update resumes")
{
    Fixture f(true);
    REQUIRE(f.cyclic());
    CHECK(f.begin(beginOf(simImage(3000, "0.7.1", "sim_i2c"))).detail == Detail::AuxUpdateImage);
    CHECK(f.begin(beginOf(simImage(3000, "0.7.1", "f411_hang"))).detail == Detail::AuxUpdateImage);
    auto s = f.update(simImage(3000, "0.7.1", "sim_spi", 0xF011));
    CHECK(s.state == State::Error);
    CHECK(s.error == Error::Board);
    REQUIRE(f.cyclic());

    const auto image = simImage(20'000, "0.7.1");
    s = f.update(image, 8000);
    REQUIRE(s.state == State::Receiving);
    REQUIRE(f.request(defs::AuxUpdateOp::Abort).ok());
    REQUIRE(f.tickUntil([&] { return !f.c.auxUpdate().active(); }));
    CHECK(f.c.arm().detail == Detail::BlocksArm); // its bootloader holds
    REQUIRE(f.begin(beginOf(image)).ok());
    REQUIRE(f.tickUntil([&] { return f.status().state == State::Receiving; }));
    CHECK(f.status().next_offset >= 8000U);
    REQUIRE(f.update(image).state == State::Done);
    REQUIRE(f.cyclic());
}

TEST_CASE("AuxUpdate: RECOVER writes an aux's bootloader through its ROM while the others are held in reset")
{
    using enum mod_aux_link::LinkState;
    using Line = mod_aux_link::native::ResetLineState;
    using mod_aux_link::native::resetLine;
    bool i2c = false;
    SUBCASE("SPI") {}
    SUBCASE("I2C") { i2c = true; }
    RecoveryFixture f(i2c);
    REQUIRE(f.cyclic(0));
    REQUIRE(f.cyclic(1));
    const auto image = f.bootImage();

    // Stopped after the erase, the aux has no bootloader: nothing answers.
    auto s = f.update(image, 1024, kRecover);
    REQUIRE(s.state == State::Receiving);
    CHECK(s.kind == defs::AuxUpdateKind::Recovery);
    CHECK(s.erase_done == 2U);
    CHECK(f.is(Updating, 0));
    CHECK(f.is(HeldInReset, 1));
    CHECK(resetLine(kNrst0) == Line::Released);
    CHECK(resetLine(kNrst1) == Line::Held);
    CHECK(f.c.arm().detail == Detail::AuxUpdateActive);
    REQUIRE(f.request(defs::AuxUpdateOp::Abort).ok());
    REQUIRE(f.tickUntil([&] { return !f.c.auxUpdate().active(); }));
    CHECK(f.status().state == State::Idle);
    REQUIRE(f.cyclic(1)); // the other one is back at once
    CHECK(resetLine(kNrst1) == Line::Released);
    for (int i = 0; i < 300; ++i) {
        f.tick();
    }
    CHECK(f.is(Down, 0));
    // An update can't reach it.
    s = f.update(simImage(3000, "0.7.1", i2c ? "sim_i2c" : "sim_spi", f.board));
    CHECK(s.error == Error::Unreachable);

    // Recovered, its app runs again: it was never touched.
    s = f.update(image, UINT32_MAX, kRecover);
    CAPTURE(static_cast<int>(s.error));
    CAPTURE(s.error_detail);
    REQUIRE(s.state == State::Done);
    CHECK(s.kind == defs::AuxUpdateKind::Recovery);
    CHECK(s.programmed == image.size());
    REQUIRE(f.cyclic(0));
    REQUIRE(f.cyclic(1));
    CHECK(resetLine(kNrst0) == Line::Released);
    CHECK(f.signal(la::kResetCount, 1) == 0U); // its resets were the node's own
    f.tick();
    CHECK(f.c.arm().ok());
}

TEST_CASE("AuxUpdate: RECOVER's image and wiring refusals")
{
    {
        RecoveryFixture f;
        REQUIRE(f.cyclic());
        CHECK(f.begin(beginOf(simImage(3000)), kRecover).detail == Detail::AuxUpdateImage); // an app
        CHECK(f.begin(beginOf(f.bootImage())).detail == Detail::AuxUpdateImage);            // BEGIN takes no bootloader
        CHECK(f.begin(beginOf(simImage(3000, "0.7.1", "sim_boot_i2c")), kRecover).detail == Detail::AuxUpdateImage);
        CHECK(f.begin(beginOf(f.bootImage(4097)), kRecover).detail == Detail::AuxUpdateImage); // larger than its sectors
        auto b = beginOf(f.bootImage());
        b.target.mcu_kind = 9; // no known ROM
        CHECK(f.begin(b, kRecover).detail == Detail::AuxUpdateImage);
        CHECK_FALSE(f.c.auxUpdate().active());
        CHECK(f.begin(beginOf(f.bootImage(4096)), kRecover).ok());
    }
    {
        RecoveryFixture f(false, defs::kNoGpio);
        CHECK(f.begin(beginOf(f.bootImage()), kRecover).detail == Detail::AuxRecoveryWiring);
    }
    {
        // The other aux would start its ROM bootloader too, should it reset.
        RecoveryFixture f(false, kNrst0, defs::kNoGpio);
        CHECK(f.begin(beginOf(f.bootImage()), kRecover).detail == Detail::AuxRecoveryWiring);
        CHECK(f.begin(beginOf(simImage(3000))).ok());
    }
}

TEST_CASE("AuxUpdate: RECOVER ends in Board when the recovered aux is another board's")
{
    RecoveryFixture f;
    REQUIRE(f.cyclic());
    auto image = simImage(3000, "0.7.1", "sim_boot_spi", 0xF0FF);
    const auto s = f.update(image, UINT32_MAX, kRecover);
    CHECK(s.state == State::Error);
    CHECK(s.error == Error::Board);
    REQUIRE(f.cyclic(0));
    REQUIRE(f.cyclic(1));
}
