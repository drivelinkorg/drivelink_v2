#include "core_version.hpp"
#include "doctest.h"
#include "drivelink/client.hpp"
#include "drivelink/ota.hpp"
#include "drivelink/protocol/core_codec.hpp"
#include "older_core_frames.hpp"
#include "peer.hpp"
#include "test_options.hpp"

#include <mutex>
#include <set>
#include <utility>

namespace
{
using namespace drivelink;
namespace p = drivelink::protocol;
namespace v12 = older_core_frames::v12;
using drivelink_test::readPacket;
using drivelink_test::sendFrame;
using drivelink_test::Socket;
using older_core_frames::body;
using older_core_frames::frame;
constexpr auto kResponse = p::defs::msg::kCoreResponse;
constexpr uint16_t kPayload = 1024;

// A device with core v12 that answers with the frames of v0.3.2 and notes what it was asked.
class V12Device
{
  public:
    // The reply to one request.
    void answer(Socket &socket)
    {
        const auto request = readPacket(socket);
        if (request.payload.at(0) != 12)
        {
            ++m_refused;
            sendFrame(socket, kResponse, frame(v12::kRefusal));
            return;
        }
        const auto op = std::pair{request.payload.at(2), request.payload.at(3)};
        {
            std::lock_guard lock(m_mutex);
            m_seen.insert(op);
        }
        auto reply = replyTo(op);
        reply.at(1) = request.payload.at(1);
        sendFrame(socket, kResponse, reply);
    }
    std::set<std::pair<uint8_t, uint8_t>> seen() const
    {
        std::lock_guard lock(m_mutex);
        return m_seen;
    }
    int refused() const { return m_refused; }

  private:
    static Bytes replyTo(std::pair<uint8_t, uint8_t> op)
    {
        if (op == std::pair<uint8_t, uint8_t>{1, 1}) { return frame(v12::kInfoSaved); }
        if (op == std::pair<uint8_t, uint8_t>{1, 3}) { return frame(v12::kDisarm); }
        if (op == std::pair<uint8_t, uint8_t>{1, 8}) { return frame(v12::kReboot); }
        if (op == std::pair<uint8_t, uint8_t>{9, 3}) { return frame(v12::kFinishBackend); }
        if (op == std::pair<uint8_t, uint8_t>{9, 4}) { return frame(v12::kAbort); }
        if (op == std::pair<uint8_t, uint8_t>{9, 6}) { return frame(v12::kStatusIdle); }
        return {12, 0, op.first, op.second, 0, 0}; // anything else would take effect
    }
    mutable std::mutex m_mutex;
    std::set<std::pair<uint8_t, uint8_t>> m_seen;
    std::atomic<int> m_refused{0};
};
struct Peer : drivelink_test::Peer
{
    using drivelink_test::Peer::Peer;
    ~Peer() { joinClosed(); }
};
SessionOptions updateMode()
{
    auto options = testOptions();
    options.update_mode = true;
    options.read_retries = 0;
    return options;
}
// A session in update mode with a device that only such a V12Device answers for.
struct OlderLink
{
    V12Device v0_3_2;
    Peer device{[this](Socket &socket) { for (;;) { v0_3_2.answer(socket); } }};
    Session session{device.endpoint(), updateMode()};
    Client client{session};
};
// What `call` throws.
template <class F> Error thrown(F call)
{
    try { call(); }
    catch (const Error &e) { return e; }
    FAIL("nothing was thrown");
    return {ErrorKind::Usage, ""};
}
} // namespace

TEST_CASE("the table of older core versions is complete")
{
    // v12 is that of the first releases with updates. v15 is the first that is recorded in each package, and from
    // there on a raised core version needs the one before it: protocol/CLAUDE.md says what to add.
    CHECK(detail::findOlderCore(12) != nullptr);
    CHECK(updatesCore(12));
    for (unsigned version = 15; version < p::core_wire::kVersion; ++version)
    {
        CAPTURE(version);
        CHECK(detail::findOlderCore(static_cast<uint8_t>(version)) != nullptr);
    }
    for (const uint8_t never : {uint8_t{10}, uint8_t{13}, uint8_t{14}, p::core_wire::kVersion})
    {
        CHECK(detail::findOlderCore(never) == nullptr);
        CHECK(updatesCore(never) == (never == p::core_wire::kVersion));
    }
}

TEST_CASE("a raised diag version raises the core version too")
{
    // The table finds a device's diag version by its core version, so two firmwares with one core version can't differ in diag.
    CHECK(detail::currentCore().core == p::core_wire::kVersion);
    CHECK(detail::currentCore().diag == p::diag_wire::kVersion);
    if (p::core_wire::kVersion == 15) { CHECK(p::diag_wire::kVersion == 4); }
}

TEST_CASE("the mismatch message says what is possible")
{
    const auto expected = "; expected v" + std::to_string(p::core_wire::kVersion);
    CHECK(detail::incompatibleCore(12) == "incompatible core protocol v12" + expected + "; only a firmware update is possible");
    CHECK(detail::incompatibleCore(10) == "incompatible core protocol v10" + expected);
    CHECK(detail::incompatibleCore(255) == "incompatible core protocol v255" + expected + "; update DriveLink first");
}

TEST_CASE("v12: GET_INFO of v0.3.2")
{
    const auto &version = *detail::findOlderCore(12);
    const auto factory = detail::decodeInfo(body(v12::kInfoFactory), version);
    CHECK(factory.update_only);
    CHECK(factory.protocol_version == 12);
    CHECK(factory.firmware_version == "0.3.2");
    CHECK(factory.build_id == "12b7ca7fd54959fe");
    CHECK(factory.max_payload == 1024);
    CHECK(factory.running_instances == 2);
    CHECK_FALSE(factory.configLoaded());
    REQUIRE(factory.loops.size() == 2);
    CHECK(factory.loops[0].name == "control");
    CHECK(factory.loops[1].rate_hz == 100);
    CHECK(factory.device_id.size() == 6);
    CHECK(factory.name.empty());
    CHECK(factory.image.empty());
    CHECK(factory.platform.mcu_kind == static_cast<uint8_t>(hwcaps::McuKind::Esp32s3));
    CHECK(factory.platform.board_id == static_cast<uint16_t>(hwcaps::BoardId::Esp32s3Devkit));
    CHECK(factory.matchingBoard() == nullptr); // its table of capabilities isn't known

    const auto saved = detail::decodeInfo(body(v12::kInfoSaved), version);
    CHECK(saved.name == "KeepMe");
    CHECK(saved.configLoaded());

    // A real board's MAC, which stands 11 bytes before the end when there is no name.
    auto with_mac = body(v12::kInfoFactory);
    const Bytes mac{0x02, 0x44, 0x4c, 0x00, 0x00, 0x01};
    std::copy(mac.begin(), mac.end(), with_mac.end() - 11);
    CHECK(detail::decodeInfo(with_mac, version).device_id == p::DeviceId{0x02, 0x44, 0x4c, 0x00, 0x00, 0x01});
}

TEST_CASE("v12: OTA STATUS of v0.3.2")
{
    const auto &version = *detail::findOlderCore(12);
    const auto idle = detail::decodeOtaStatus(body(v12::kStatusIdle), version, kPayload);
    CHECK(idle.state == 0);
    CHECK(idle.capacity == 4U << 20);
    CHECK(idle.chunk_bytes == 512);
    CHECK(idle.window == 4);
    CHECK(hex(idle.elf_sha256).starts_with("12b7ca7fd54959fe"));
    const auto receiving = detail::decodeOtaStatus(body(v12::kStatusReceiving), version, kPayload);
    CHECK(receiving.state == 1);
    CHECK(receiving.size == 1024);
    CHECK(receiving.offset == 512);
    const auto failed = detail::decodeOtaStatus(body(v12::kStatusError), version, kPayload);
    CHECK(failed.state == 3);
    CHECK(failed.backend_error == 0x1503);
    CHECK(failed.stage == 5);
    CHECK(failed.error_category == p::defs::ErrorCategory::Fail);
}

TEST_CASE("bodies of another length or version are refused")
{
    const auto &older = *detail::findOlderCore(12);
    for (auto bytes : {body(v12::kInfoSaved), body(v12::kStatusIdle)})
    {
        const bool info = bytes.size() != body(v12::kStatusIdle).size();
        const auto decode = [&](const Bytes &b, const detail::CoreVersion &version) {
            if (info) { (void)detail::decodeInfo(b, version); }
            else { (void)detail::decodeOtaStatus(b, version, kPayload); }
        };
        CHECK_THROWS_AS(decode(bytes, detail::currentCore()), Error);
        for (size_t n = 0; n < bytes.size(); ++n)
        {
            CAPTURE(n);
            CHECK_THROWS_AS(decode(Bytes(bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(n)), older), Error);
        }
        bytes.push_back(0);
        CHECK_THROWS_AS(decode(bytes, older), Error);
    }
}

TEST_CASE("an older device is refused without update mode")
{
    V12Device v0_3_2;
    Peer device([&](Socket &socket) { for (;;) { v0_3_2.answer(socket); } });
    auto options = testOptions();
    options.read_retries = 0;
    Session session(device.endpoint(), options);
    Client client(session);
    const auto e = thrown([&] { (void)client.info(); });
    CHECK(e.kind == ErrorKind::Protocol);
    CHECK(e.peer_version == 12);
    session.close();
    CHECK(v0_3_2.seen().empty());
}

TEST_CASE("update mode sends an older device nothing but the update's requests")
{
    OlderLink link;
    auto &v0_3_2 = link.v0_3_2;
    auto &session = link.session;
    auto &client = link.client;
    const auto info = client.info();
    CHECK(info.update_only);
    CHECK(info.name == "KeepMe");
    CHECK(v0_3_2.refused() == 1);

    const std::array<Ref, 1> ref{Ref{0, 0, 1}};
    const std::array<uint32_t, 1> value{0};
    const std::vector<std::pair<const char *, std::function<void()>>> refused{
        {"arm", [&] { client.arm(); }},
        {"ack-fault", [&] { client.acknowledgeFault(); }},
        {"save", [&] { client.system(5); }},
        {"revert", [&] { client.system(6); }},
        {"factory-reset", [&] { client.system(7); }},
        {"exit-safe-mode", [&] { client.system(9); }},
        {"name", [&] { client.setName("x"); }},
        {"link-confirm", [&] { client.system(11); }},
        {"reboot-to-loader, which v12 lacks", [&] { client.system(12); }},
        {"task stats", [&] { client.taskStats(); }},
        {"instances", [&] { client.instances(); }},
        {"add", [&] { client.add(5, "x"); }},
        {"types", [&] { client.types(); }},
        {"get", [&] { client.get(ref); }},
        {"set", [&] { client.set(ref, value); }},
        {"groups", [&] { client.groups(); }},
        {"action", [&] { client.action(ref[0]); }},
        {"capture", [&] { client.captureArm(); }},
        {"testgen", [&] { client.testgenStop(0); }},
        {"aux update", [&] { client.auxUpdateStatus(); }},
        {"diag", [&] { client.diagInfo(); }},
        {"command values", [&] { client.command(0, 1, 1); }},
        {"managed command", [&] { session.manageCommand(0, 1, {}, {}, 100); }},
    };
    for (const auto &[name, call] : refused)
    {
        CAPTURE(name);
        const auto e = thrown(call);
        CHECK(e.kind == ErrorKind::Usage);
        CHECK_FALSE(e.outcome_unknown);
        CHECK(std::string(e.what()).find("only a firmware update is possible") != std::string::npos);
    }
    CHECK(client.otaStatus().capacity == 4U << 20);
    CHECK(client.otaAbort().ok);
    CHECK(client.disarm().ok);
    CHECK(client.system(8).ok);
    // v12 says only that its flash driver or the image check failed.
    const auto backend = thrown([&] { client.otaFinish(); });
    CHECK(backend.kind == ErrorKind::Rejected);
    CHECK(backend.detail == static_cast<uint8_t>(p::defs::Detail::OtaBackend));
    session.close();
    CHECK(v0_3_2.seen() == std::set<std::pair<uint8_t, uint8_t>>{{1, 1}, {1, 3}, {1, 8}, {9, 3}, {9, 4}, {9, 6}});
    CHECK(v0_3_2.refused() == 1);
}

TEST_CASE("DISARM finds an older device's version by itself")
{
    OlderLink link;
    auto &v0_3_2 = link.v0_3_2;
    auto &session = link.session;
    auto &client = link.client;
    SUBCASE("synchronous") { CHECK(client.disarm().ok); }
    SUBCASE("asynchronous")
    {
        std::promise<bool> done;
        client.disarmAsync([&](std::expected<SystemResult, Error> result) { done.set_value(result.has_value()); });
        CHECK(done.get_future().get());
    }
    session.close();
    CHECK(v0_3_2.seen() == std::set<std::pair<uint8_t, uint8_t>>{{1, 3}});
}

TEST_CASE("a DISARM that waits while the version is found goes out in the right one")
{
    V12Device v0_3_2;
    std::promise<void> asked, queued;
    Peer device([&](Socket &socket) {
        CHECK(readPacket(socket).payload.at(0) == p::core_wire::kVersion); // GET_INFO
        asked.set_value();
        queued.get_future().wait();
        sendFrame(socket, kResponse, frame(v12::kRefusal));
        for (;;) { v0_3_2.answer(socket); }
    });
    Session session(device.endpoint(), updateMode());
    Client client(session);
    std::promise<uint8_t> version;
    std::promise<bool> disarmed;
    session.asyncRequest(1, 1, {}, [&](std::expected<Reply, Error> reply) { version.set_value(reply ? reply->body.at(0) : uint8_t{0}); });
    asked.get_future().wait();
    client.disarmAsync([&](std::expected<SystemResult, Error> result) { disarmed.set_value(result.has_value()); });
    queued.set_value();
    CHECK(version.get_future().get() == 12);
    CHECK(disarmed.get_future().get());
    session.close();
    CHECK(v0_3_2.seen() == std::set<std::pair<uint8_t, uint8_t>>{{1, 1}, {1, 3}});
}

TEST_CASE("a peer that changes its version with every refusal gets one more request")
{
    std::atomic<int> requests{0};
    Peer device([&](Socket &socket) {
        for (;;)
        {
            const bool older = readPacket(socket).payload.at(0) == 12;
            ++requests;
            sendFrame(socket, kResponse, {older ? p::core_wire::kVersion : uint8_t{12}, 0, 0xFF, 0xFF, 1, 10});
        }
    });
    Session session(device.endpoint(), updateMode());
    Client client(session);
    const auto e = thrown([&] { client.disarm(); });
    CHECK(e.kind == ErrorKind::Protocol);
    CHECK(std::string(e.what()).find("read its info again") != std::string::npos);
    session.close();
    CHECK(requests == 2);
}

TEST_CASE("update mode follows a device whose version changes at a reboot")
{
    // The same connection, as on a serial port: v12, then the new image, then v12 again after a rollback.
    V12Device v0_3_2;
    const auto refuse = [](Socket &socket) {
        sendFrame(socket, kResponse, {p::core_wire::kVersion, 0, 0xFF, 0xFF, 1, 10});
    };
    Peer device([&](Socket &socket) {
        v0_3_2.answer(socket); // refuses the host's own version
        v0_3_2.answer(socket);
        Bytes boot = frame(v12::kBoot);
        boot.at(0) = p::diag_wire::kVersion;
        sendFrame(socket, p::defs::msg::kDiagEvent, boot);
        CHECK(readPacket(socket).payload.at(0) == 12);
        refuse(socket);
        const auto request = readPacket(socket);
        CHECK(request.payload.at(0) == p::core_wire::kVersion);
        sendFrame(socket, kResponse, {p::core_wire::kVersion, request.payload.at(1), 1, 3, 0, 0});
        sendFrame(socket, p::defs::msg::kDiagEvent, frame(v12::kBoot));
        for (;;) { v0_3_2.answer(socket); }
    });
    Session session(device.endpoint(), updateMode());
    Client client(session);
    auto generation = session.generation();
    const auto waitForBoot = [&] {
        Frame event;
        REQUIRE(session.nextEvent(event, std::chrono::seconds(10)));
        CHECK(session.generation() != generation);
        generation = session.generation();
    };
    CHECK(client.info().protocol_version == 12);
    waitForBoot();
    CHECK(client.disarm().ok); // by the new image
    waitForBoot();
    CHECK(client.info().protocol_version == 12);
    session.close();
}
