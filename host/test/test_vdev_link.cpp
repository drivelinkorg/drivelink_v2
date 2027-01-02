// What stands between vdev's socket and the device's own Link: the frames that a scenario loses
// (frame_faults) and the bounded buffers (link_port).
#include "diag_protocol.hpp"
#include "doctest.h"
#include "drivelink/link.hpp"
#include "drivelink/protocol/core_codec.hpp"
#include "drivelink/protocol/framing.hpp"
#include "drivelink/protocol/gen/registry.hpp"
#include "frame_faults.hpp"
#include "link_port.hpp"
#include "older_core.hpp"
#include "older_core_frames.hpp"
#include <atomic>
#include <chrono>
#include <future>
#include <initializer_list>
#include <thread>
#include <utility>
#include <vector>

namespace {
namespace p = drivelink::protocol;
namespace defs = p::defs;
namespace msg = defs::msg;
using namespace std::chrono_literals;
using Bytes = std::vector<uint8_t>;
using vdev::FrameFaults;
using vdev::LinkPort;
using drivelink::link::Result;
using drivelink::link::WriteStatus;

Bytes frame(uint8_t type, const Bytes &payload)
{
    Bytes bytes(p::frameSize(payload.size()));
    REQUIRE(p::encodeFrame(bytes.data(), bytes.size(), type, payload.data(), payload.size()) == bytes.size());
    return bytes;
}
Bytes command(defs::Family family, auto op, uint8_t seq = 1)
{
    return frame(msg::kCoreCommand, {p::core_wire::kVersion, seq, static_cast<uint8_t>(family), static_cast<uint8_t>(op)});
}
Bytes reply(defs::Family family, auto op, defs::Result result = defs::Result::Ok)
{
    return frame(msg::kCoreResponse, {p::core_wire::kVersion, 1, static_cast<uint8_t>(family), static_cast<uint8_t>(op),
                                      static_cast<uint8_t>(result), 0});
}
Bytes disarm() { return frame(msg::kDisarm, {p::core_wire::kVersion, 1, 1, static_cast<uint8_t>(defs::SystemOp::Disarm)}); }
Bytes join(std::initializer_list<Bytes> parts)
{
    Bytes all;
    for (const auto &part : parts) { all.insert(all.end(), part.begin(), part.end()); }
    return all;
}
Bytes passed(FrameFaults &faults, const Bytes &bytes)
{
    Bytes out;
    (void)faults.receive(bytes, out);
    return out;
}

/// A port that counts how often it asked for the main thread.
struct Port {
    std::atomic<int> attention{0};
    std::atomic<bool> loses{false};
    LinkPort port{{[this] { ++attention; }, [this](std::span<const uint8_t>) { return loses.load(); }}};
    std::unique_ptr<drivelink::link::ByteTransport> transport = port.transport();

    bool asked()
    {
        const auto until = std::chrono::steady_clock::now() + 10s;
        while (attention.load() == 0 && std::chrono::steady_clock::now() < until) { std::this_thread::sleep_for(1ms); }
        return attention.exchange(0) != 0;
    }
};
} // namespace

TEST_CASE("vdev frame faults: each action loses its own requests and counts them")
{
    using defs::Family;
    using defs::SystemOp;
    struct Case { const char *action; Bytes request; uint64_t FrameFaults::Counts::*count; };
    const Case cases[] = {
        {"drop-disarm", disarm(), &FrameFaults::Counts::disarms},
        {"drop-reboot", command(Family::System, SystemOp::Reboot), &FrameFaults::Counts::reboots},
        {"drop-confirm", command(Family::System, SystemOp::LinkConfirm), &FrameFaults::Counts::confirms},
        {"drop-aux-update", command(Family::AuxUpdate, 1), nullptr},
        {"drop-aux-update", command(Family::AuxUpdate, 2), nullptr},
    };
    for (const auto &c : cases) {
        CAPTURE(c.action);
        FrameFaults faults;
        faults.setDrops(c.action, 2);
        // The others pass, also in the middle of the lost ones.
        for (const auto &other : cases) {
            if (std::string_view(other.action) != c.action) { CHECK(passed(faults, other.request) == other.request); }
        }
        CHECK(passed(faults, join({c.request, c.request, c.request})) == c.request);
        if (c.count != nullptr) { CHECK(faults.counts().*c.count == 3); }
        faults.setDrops(c.action, 5);
        faults.setDrops(c.action, 0);
        CHECK(passed(faults, c.request) == c.request);
    }
    CHECK(FrameFaults::dropLimit("drop-aux-update") == 1000U);
    CHECK(FrameFaults::dropLimit("drop-set-reply") == 32U);
    CHECK_FALSE(FrameFaults::dropLimit("drop-set-replies"));
}

TEST_CASE("vdev frame faults: time pings and their replies are told apart from the rest")
{
    FrameFaults faults;
    Bytes out;
    const auto ping = frame(msg::kTimeRequest, {1, 7, 0});
    const auto passed_on = faults.receive(join({ping, disarm(), ping}), out);
    CHECK(passed_on.pings == 2);
    CHECK(passed_on.commands == 0);
    CHECK(out == join({ping, disarm(), ping}));
    CHECK(FrameFaults::isTimeReply(frame(msg::kTimeResponse, Bytes(19))));
    CHECK_FALSE(FrameFaults::isTimeReply(ping));
    CHECK_FALSE(FrameFaults::isTimeReply({}));
    faults.setStalled(true);
    CHECK(faults.receive(ping, out).pings == 0); // it is lost, so nothing will answer it
}

TEST_CASE("vdev frame faults: each action loses the nth reply of its kind, once")
{
    using defs::Family;
    using defs::SystemOp;
    const std::pair<const char *, Bytes> cases[] = {
        {"drop-config-reply", reply(Family::Group, defs::GroupOp::CmdConfig)},
        {"drop-set-reply", reply(Family::Param, defs::ParamOp::Set)},
        {"drop-confirm-reply", reply(Family::System, SystemOp::LinkConfirm)},
        {"drop-action-reply", reply(Family::Action, defs::ActionOp::Run)},
        {"drop-arm-reply", reply(Family::System, SystemOp::Arm)},
    };
    for (const auto &[action, bytes] : cases) {
        CAPTURE(action);
        FrameFaults faults;
        faults.setDrops(action, 2);
        for (const auto &[other, other_bytes] : cases) {
            if (std::string_view(other) != action) { CHECK_FALSE(faults.loses(other_bytes)); }
        }
        CHECK_FALSE(faults.loses(bytes));
        CHECK(faults.loses(bytes));
        CHECK_FALSE(faults.loses(bytes));
    }
    // A refused ARM is answered and doesn't count.
    FrameFaults faults;
    faults.setDrops("drop-arm-reply", 1);
    CHECK_FALSE(faults.loses(reply(Family::System, SystemOp::Arm, defs::Result::Busy)));
    CHECK(faults.loses(reply(Family::System, SystemOp::Arm)));
    // Neither do other frames that carry the same bytes.
    faults.setDrops("drop-arm-reply", 1);
    CHECK_FALSE(faults.loses(frame(msg::kStatusStream, {p::core_wire::kVersion, 1, 1, static_cast<uint8_t>(SystemOp::Arm), 0, 0})));
}

TEST_CASE("vdev frame faults: only the lost frame is cut out, wherever the bytes are split")
{
    using defs::Family;
    using defs::SystemOp;
    const Bytes noise{0x00, 0xAA, 0xAA, 0x55, 0xAA};
    auto broken = command(Family::System, SystemOp::Reboot);
    broken.back() ^= 1U; // its CRC is wrong: the device gets it and refuses it
    const auto reboot = command(Family::System, SystemOp::Reboot);
    const auto info = command(Family::System, SystemOp::GetInfo);
    const auto input = join({noise, info, broken, reboot, noise, reboot, info});
    const auto expected = join({noise, info, broken, noise, reboot, info});
    for (size_t split = 0; split <= input.size(); ++split) {
        CAPTURE(split);
        FrameFaults faults;
        faults.setDrops("drop-reboot", 1);
        const auto at = input.begin() + static_cast<std::ptrdiff_t>(split);
        auto out = passed(faults, Bytes(input.begin(), at));
        CHECK(out.size() <= split);
        out = join({out, passed(faults, Bytes(at, input.end()))});
        CHECK(out == expected);
        CHECK_FALSE(faults.holding());
        CHECK(faults.counts().reboots == 2);
    }
    // More than the scanner's window at once.
    FrameFaults faults;
    const auto big = frame(static_cast<uint8_t>(defs::kCmdGroupChannelFirst), Bytes(p::kMaxPayload, 7));
    CHECK(passed(faults, join({big, big, big, big, big})) == join({big, big, big, big, big}));
    CHECK(faults.counts().values == 5);
    CHECK(passed(faults, frame(static_cast<uint8_t>(defs::kCmdGroupChannelFirst), {1, 2, 3, 4})).size() == p::frameSize(4));
    CHECK(faults.counts().prefixes == 1);
}

TEST_CASE("vdev frame faults: a stale partial frame is let go, with the frame it hid")
{
    using defs::Family;
    using defs::SystemOp;
    FrameFaults faults;
    // A header that promises 200 bytes, then a real frame.
    auto start = frame(msg::kCoreCommand, Bytes(200, 0));
    start.resize(p::kStartLen + p::kHeaderLen);
    const auto reboot = command(Family::System, SystemOp::Reboot);
    faults.setDrops("drop-reboot", 1);
    CHECK(passed(faults, join({start, reboot})).empty());
    CHECK(faults.holding());
    Bytes out;
    (void)faults.release(out);
    CHECK(out == start); // the REBOOT was found, and lost
    CHECK_FALSE(faults.holding());
    CHECK(faults.counts().reboots == 1);
    // A new connection starts without the old one's partial frame.
    CHECK(passed(faults, start).empty());
    faults.clear();
    CHECK(passed(faults, reboot) == reboot);
}

TEST_CASE("vdev frame faults: a stall loses both ways, and commands that wait for the device are counted")
{
    using defs::Family;
    using defs::SystemOp;
    FrameFaults faults;
    const auto save = command(Family::System, SystemOp::Save);
    const auto all = join({save, disarm(), command(Family::System, SystemOp::Disarm), command(Family::Param, defs::ParamOp::Set)});
    Bytes out;
    auto passed_on = faults.receive(all, out);
    CHECK(passed_on.commands == 2); // a DISARM never waits
    CHECK(passed_on.saves == 1);
    CHECK(passed_on.pings == 0);
    CHECK_FALSE(faults.loses(reply(Family::System, SystemOp::Save)));
    CHECK(faults.savesAnswered() == 1);

    faults.setStalled(true);
    out.clear();
    passed_on = faults.receive(all, out);
    CHECK(out.empty());
    CHECK(passed_on.commands == 0);
    CHECK(faults.loses(reply(Family::System, SystemOp::Save)));
    CHECK(faults.counts().disarms == 1);
    faults.setStalled(false);
    CHECK(passed(faults, all) == all);
}

TEST_CASE("vdev frame faults: the Boot event of a boot is lost once, and nothing else with it")
{
    namespace dp = diag::protocol;
    Bytes payload(64);
    const auto event = [&](size_t size) {
        REQUIRE(size != 0);
        return frame(msg::kDiagEvent, Bytes(payload.begin(), payload.begin() + static_cast<std::ptrdiff_t>(size)));
    };
    const auto boot = event(dp::encodeBootEvent(0, 0, {}, payload.data(), payload.size()));
    const dp::CounterEntry counter;
    const std::pair<const char *, Bytes> others[] = {
        {"record", event(dp::encodeRecordEvent(4, 0, {}, payload.data(), payload.size()))},
        {"cleared", event(dp::encodeClearedEvent(4, 0, {}, payload.data(), payload.size()))},
        {"counters", event(dp::encodeCounterDeltaEvent(4, 0, 4, &counter, 1, payload.data(), payload.size()))},
        {"cut short", frame(msg::kDiagEvent, {4, 0, 0})},
        // The bytes of a Boot event in a frame of another type.
        {"status", frame(msg::kStatusStream, Bytes(boot.begin() + p::kStartLen + p::kHeaderLen, boot.end()))},
        {"reply", reply(defs::Family::System, defs::SystemOp::GetInfo)},
    };
    FrameFaults faults;
    CHECK_FALSE(faults.loses(boot)); // a client that was there at the reboot sees it
    faults.setBootEventLost(true);
    for (const auto &[name, bytes] : others) {
        CAPTURE(name);
        CHECK_FALSE(faults.loses(bytes));
    }
    CHECK(faults.loses(boot));
    CHECK_FALSE(faults.loses(boot));
    // The next boot with a client on a PTY.
    faults.setBootEventLost(true);
    faults.setBootEventLost(false);
    CHECK_FALSE(faults.loses(boot));
}

// The payload of a frame, and that of `frame` after vdev has translated it for the client.
Bytes payloadOf(const Bytes &bytes)
{
    return {bytes.begin() + p::kStartLen + p::kHeaderLen, bytes.end() - 2};
}
Bytes toClient(uint8_t type, const Bytes &payload) { return payloadOf(vdev::OlderCore(12).fromDevice(frame(type, payload))); }
// A reply of the current core with the body of the recorded one, made longer by `add`, which knows what came later.
Bytes currentReply(const char *recorded, const std::function<void(Bytes &)> &add = {})
{
    auto payload = older_core_frames::frame(recorded);
    payload.at(0) = p::core_wire::kVersion;
    if (add) { add(payload); }
    return payload;
}

TEST_CASE("vdev older core: replies get the form that the real v12 sent")
{
    namespace v12 = older_core_frames::v12;
    using older_core_frames::frame;
    const auto same = [](const char *recorded, const Bytes &current) {
        CHECK(toClient(msg::kCoreResponse, current) == frame(recorded));
    };
    for (const auto *reply : {v12::kDisarm, v12::kReboot, v12::kBegin, v12::kWrite, v12::kWriteGap, v12::kFinishShort, v12::kAbort,
                              v12::kRefusal})
    {
        same(reply, currentReply(reply));
    }
    for (const auto *info : {v12::kInfoFactory, v12::kInfoSaved})
    {
        same(info, currentReply(info, [&](Bytes &payload) {
            payload.at(6) = p::core_wire::kVersion;
            // The ID's length, before the 6 bytes, the name with its length and link_trial_ms.
            const auto name = std::string_view(info) == v12::kInfoSaved ? 6 : 0;
            payload.insert(payload.end() - (6 + 1 + name + 4), 6);
            // MCU, cores, board, capability table, transport, image name and closed groups.
            payload.insert(payload.end(), {1, 2, 1, 0, 1, 2, 3, 4, 1, 2, 's', '3', 3});
        }));
    }
    for (const auto *status : {v12::kStatusIdle, v12::kStatusReceiving, v12::kStatusError})
    {
        same(status, currentReply(status, [](Bytes &payload) { payload.insert(payload.begin() + 6 + 19, 1); }));
    }
    same(v12::kFinishBackend, currentReply(v12::kFinishBackend, [](Bytes &payload) { payload.insert(payload.end(), {1, 3, 21, 0, 0, 5}); }));
}

TEST_CASE("vdev older core: events and streams get the older versions")
{
    namespace v12 = older_core_frames::v12;
    auto boot = older_core_frames::frame(v12::kBoot);
    boot.at(0) = diag::protocol::kProtocolVersion;
    CHECK(toClient(msg::kDiagEvent, boot) == older_core_frames::frame(v12::kBoot));
    // A Record of diag v3 is one byte shorter: it has no error_category.
    Bytes record(5 + 26, 9);
    record[0] = diag::protocol::kProtocolVersion;
    record[3] = static_cast<uint8_t>(diag::protocol::EventKind::Record);
    record[18] = 0xCC;
    const auto older = toClient(msg::kDiagEvent, record);
    CHECK(older.size() == 5 + 25);
    CHECK(older[0] == 3);
    CHECK(std::ranges::find(older, 0xCC) == older.end());
    CHECK(toClient(msg::kStatusStream, {p::core_wire::kVersion, 7})[0] == 12);
    const auto time = frame(msg::kTimeResponse, {1, 2, 3});
    CHECK(vdev::OlderCore(12).fromDevice(time) == time);
}

TEST_CASE("vdev older core: only requests of the older version reach the core")
{
    const vdev::OlderCore older(12);
    FrameFaults faults;
    faults.setRewrite([&](std::span<uint8_t> bytes) { older.toDevice(bytes); });
    const auto asked = [&](uint8_t type, uint8_t version) {
        const auto out = passed(faults, frame(type, {version, 5, 1, 1}));
        const auto payload = payloadOf(out);
        CHECK(out == frame(type, payload)); // whole, with its checksums
        CHECK(Bytes(payload.begin() + 1, payload.end()) == Bytes{5, 1, 1});
        return payload[0];
    };
    for (const auto type : {msg::kCoreCommand, msg::kDisarm, static_cast<uint8_t>(defs::kCmdGroupChannelFirst)})
    {
        CHECK(asked(type, 12) == p::core_wire::kVersion);
        CHECK(asked(type, p::core_wire::kVersion) == 0); // which the core refuses
    }
    CHECK(asked(msg::kDiagQuery, 3) == diag::protocol::kProtocolVersion);
    CHECK(asked(msg::kDiagQuery, diag::protocol::kProtocolVersion) == 0);
    CHECK(asked(msg::kTimeRequest, 1) == 1);
    CHECK_THROWS(vdev::OlderCore(11));
}

TEST_CASE("vdev link port: a full send buffer blocks the link until a write has ended")
{
    Port p;
    auto &t = *p.transport;
    CHECK(t.writeFor(t.connection(), Bytes(10)) == WriteStatus::Invalidated); // nobody is connected
    p.port.open(true);
    std::atomic<int> ready{0};
    t.setTxReadyCallback([](void *ctx) { ++*static_cast<std::atomic<int> *>(ctx); }, &ready);
    const auto token = t.connection();
    CHECK(t.writeFor(token, Bytes(LinkPort::kSendBytes - 1, 1)) == WriteStatus::Accepted);
    CHECK(p.asked());
    CHECK(t.writeFor(token, Bytes(2)) == WriteStatus::WouldBlock);
    CHECK(p.port.take().size() == LinkPort::kSendBytes - 1);
    CHECK(t.writeFor(token, Bytes(2)) == WriteStatus::WouldBlock); // on its way, not out yet
    CHECK(t.writeFor(token, Bytes(1)) == WriteStatus::Accepted);
    CHECK(p.port.take().empty()); // one write at a time
    CHECK(t.drain(1) == Result::Timeout);
    CHECK(ready == 0);
    p.port.sent(LinkPort::kSendBytes);
    CHECK(ready == 1);
    CHECK(p.port.take().size() == 1);
    p.port.sent(1);
    CHECK(t.drain(0) == Result::Ok);
    // A lost frame counts as written.
    p.loses = true;
    CHECK(t.writeFor(token, Bytes(20)) == WriteStatus::Accepted);
    CHECK(p.port.take().empty());
}

TEST_CASE("vdev link port: a lost client keeps its connection until the next one opens")
{
    Port p;
    auto &t = *p.transport;
    p.port.open(true);
    const auto token = t.connection();
    p.port.received(Bytes{1, 2, 3});
    REQUIRE(t.writeFor(token, Bytes(5)) == WriteStatus::Accepted);
    SUBCASE("after a reply that got out")
    {
        CHECK(p.port.take().size() == 5);
        p.port.lose();
        auto drained = std::async(std::launch::async, [&] { return t.drain(10000); });
        p.port.sent(5);
        CHECK(drained.get() == Result::Ok);
    }
    SUBCASE("before a reply got out")
    {
        p.port.lose();
        CHECK(t.drain(0) == Result::Io);
    }
    SUBCASE("while a reply was going out")
    {
        CHECK(p.port.take().size() == 5);
        p.port.lose();
        CHECK(t.drain(0) == Result::Timeout);
        p.port.sent(4);
        CHECK(t.drain(0) == Result::Io);
    }
    SUBCASE("while a status sample behind the reply was going out")
    {
        Bytes status(p::frameSize(1));
        status[p::kStartLen] = defs::msg::kStatusStream;
        REQUIRE(t.writeFor(token, status) == WriteStatus::Accepted);
        CHECK(p.port.take().size() == 5 + status.size());
        p.port.lose();
        CHECK(t.drain(0) == Result::Timeout);
        p.port.sent(5 + 3);
        CHECK(t.drain(0) == Result::Ok);
    }
    SUBCASE("with a status sample behind the reply that never went out")
    {
        CHECK(p.port.take().size() == 5);
        Bytes status(p::frameSize(1));
        status[p::kStartLen] = defs::msg::kStatusStream;
        REQUIRE(t.writeFor(token, status) == WriteStatus::Accepted);
        p.port.lose();
        CHECK(t.drain(0) == Result::Timeout); // the reply is still on its way
        p.port.sent(5);
        CHECK(t.drain(0) == Result::Ok);
    }
    SUBCASE("with an event behind the reply that never went out")
    {
        CHECK(p.port.take().size() == 5);
        REQUIRE(t.writeFor(token, frame(defs::msg::kDiagEvent, Bytes(17))) == WriteStatus::Accepted);
        CHECK(t.drain(0) == Result::Timeout);
        p.port.sent(5);
        CHECK(t.drain(0) == Result::Timeout); // an open connection still gets the event
        p.port.lose();
        CHECK(t.drain(0) == Result::Ok);
    }
    CHECK(t.connection() == token);
    CHECK_FALSE(t.isOpen(token));
    CHECK(t.writeFor(token, Bytes(1)) == WriteStatus::Invalidated);
    // What it sent is still taken in.
    CHECK_FALSE(p.port.settled());
    Bytes in(8);
    CHECK(t.readFor(token, in) == 3);
    p.attention = 0;
    auto waiting = std::async(std::launch::async, [&] { return t.waitForReceive(10000); });
    CHECK(p.asked());
    CHECK(p.port.settled());
    p.port.open(true);
    CHECK(t.connection() != token);
    CHECK(t.isOpen(t.connection()));
    CHECK_FALSE(t.isOpen(token));
    CHECK(t.readFor(token, in) == 0);
    CHECK(t.drain(0) == Result::Ok);
    p.port.received(Bytes{4});
    (void)waiting.get();
    // A PTY is one permanent link: it opens again without a new token.
    const auto now = t.connection();
    p.port.open(false);
    CHECK(t.connection() == now);
    CHECK(t.read(in) == 0);
}

TEST_CASE("vdev link port: reading pauses while the device takes nothing in")
{
    Port p;
    p.port.open(true);
    CHECK(p.port.hasRoom(2048));
    p.port.received(Bytes(LinkPort::kReceiveBytes - 100));
    CHECK_FALSE(p.port.hasRoom(2048));
    Bytes in(1000);
    CHECK(p.transport->read(in) == in.size());
    CHECK(p.attention == 0);
    CHECK(p.transport->read(in) == in.size());
    CHECK(p.asked());
    CHECK(p.port.hasRoom(2048));
}

TEST_CASE("vdev link port: a reboot loses what the device had not taken in, also on a permanent link")
{
    Port p;
    p.port.open(false);
    p.port.received(Bytes{1, 2, 3});
    p.port.lose();
    p.port.interrupt(true);
    p.transport.reset();
    p.port.interrupt(false);
    const auto next = p.port.transport();
    p.port.open(false);
    Bytes in(8);
    CHECK(next->readFor(next->connection(), in) == 0);
}

TEST_CASE("vdev link port: the device's Link answers over it, and ends without waiting")
{
    Port p;
    p.port.open(true);
    // The main thread's part: every byte that the link writes is written at once.
    const auto written = [&](size_t bytes) {
        Bytes out;
        const auto until = std::chrono::steady_clock::now() + 10s;
        while (out.size() < bytes && std::chrono::steady_clock::now() < until) {
            const auto part = p.port.take();
            out.insert(out.end(), part.begin(), part.end());
            if (part.empty()) { std::this_thread::sleep_for(1ms); }
            else { p.port.sent(part.size()); }
        }
        return out;
    };
    drivelink::link::Link link(p.port.transport(), {p::kMaxPayload, 4, 4, {"rx", 8192, 5}, {"tx", 8192, 5}});
    REQUIRE(link.isValid());
    drivelink::link::CallbackRegistration echo;
    REQUIRE(link.registerCallback(msg::kCoreCommand, [&](const drivelink::link::RxFrame &f) {
        (void)link.sendResponse(f, msg::kCoreResponse, f.payload, f.len);
    }, echo) == Result::Ok);
    const Bytes payload{1, 2, 3, 4, 5};
    const auto answer = frame(msg::kCoreResponse, payload);
    p.port.received(frame(msg::kCoreCommand, payload));
    CHECK(written(answer.size()) == answer);

    // The next client gets nothing of the last one's.
    p.port.received(frame(msg::kCoreCommand, payload));
    p.port.lose();
    while (!p.port.settled()) { REQUIRE(p.asked()); }
    p.port.open(true);
    CHECK(p.port.take().empty());
    p.port.received(frame(msg::kCoreCommand, payload));
    CHECK(written(answer.size()) == answer);

    // A command task that waits for its reply to get out doesn't hold up the end of the link.
    drivelink::link::TxReceipt receipt;
    REQUIRE(link.sendCommand(msg::kCoreResponse, payload.data(), payload.size(), false, std::nullopt, &receipt) == Result::Ok);
    auto delivery = std::async(std::launch::async, [&] { return link.waitForDelivery(receipt, 60000); });
    CHECK(delivery.wait_for(50ms) == std::future_status::timeout);
    p.port.interrupt(true);
    CHECK(delivery.get() == Result::Io);
    echo.reset();
}
