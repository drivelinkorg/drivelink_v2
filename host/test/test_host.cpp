#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "core_os/native_file.hpp"
#include "core_os/native_kv.hpp"
#include "diag_protocol.hpp"
#include "doctest.h"
#include "peer.hpp"
#include "test_options.hpp"
#include "drivelink/client.hpp"
#include "drivelink/config.hpp"
#include "drivelink/protocol/framing.hpp"
#include "drivelink/protocol/core_codec.hpp"
#include "drivelink/protocol/time_codec.hpp"
#include <atomic>
#include <asio.hpp>
#include <bit>
#include <filesystem>
#include <future>
#include <expected>
#include <limits>
#include <thread>

using namespace drivelink;
namespace
{
using drivelink_test::answer;
using drivelink_test::readFrame;
using drivelink_test::sendFrame;
using drivelink_test::Socket;
using FakeDevice = drivelink_test::Peer;

// Waits until the SDK closes its end, having sent nothing more.
void expectClosed(Socket &socket)
{
    std::array<uint8_t, 1> byte{};
    asio::error_code error;
    CHECK(socket.read_some(asio::buffer(byte), error) == 0);
}
void expectError(const Error &error, ErrorKind kind, uint8_t family, uint8_t op, bool mutation)
{
    CHECK(error.kind == kind);
    CHECK(error.has_request_context);
    CHECK(error.family == family);
    CHECK(error.op == op);
    CHECK(error.outcome_unknown == mutation);
}
// The one value the durable-write tests store, read by a second store on the same files.
uint8_t storedValue(const std::filesystem::path &dir)
{
    core_os::KvStore store;
    REQUIRE(core_os::native::openFileStore(store, dir) == 0);
    uint8_t value = 0;
    size_t size = 1;
    REQUIRE(store.get("test", "p_a", &value, size) == 0);
    return value;
}
} // namespace

using namespace drivelink;
TEST_CASE("device refusal metadata survives value-based error propagation") {
    FakeDevice device([](Socket &socket) {
        const auto request=readFrame(socket);
        sendFrame(socket,0x41,{protocol::core_wire::kVersion,request[1],request[2],request[3],6,8});
    });
    Session session(device.endpoint(),testOptions());Client client(session);
    try { client.system(5);FAIL("accepted refusal"); }
    catch(const DeviceError &e) {
        CHECK(e.kind==ErrorKind::Rejected);CHECK(e.result==6);CHECK(e.detail==8);
        CHECK(e.has_request_context);CHECK(e.family==1);CHECK(e.op==5);CHECK_FALSE(e.outcome_unknown);
        std::expected<void,Error> completion(std::unexpect,e);
        CHECK(completion.error().result==6);CHECK(completion.error().detail==8);
        CHECK(completion.error().family==1);CHECK(completion.error().op==5);
    }
}

TEST_CASE("fresh status ignores a queued frame and leaves the event queue intact")
{
    FakeDevice device([](Socket &socket) {
        const auto request = readFrame(socket);
        Bytes status(19, 0);
        status.front() = protocol::core_wire::kVersion;
        sendFrame(socket, 0x80, status);
        answer(socket, request);
        expectClosed(socket);
    });
    Session session(device.endpoint(), testOptions());
    Client client(session);
    session.request(1, 5); // The preceding status frame is now queued.
    try
    {
        client.waitForFreshStatus(std::chrono::milliseconds(30));
        FAIL("accepted an old status frame");
    }
    catch (const Error &error) { CHECK(error.kind == ErrorKind::Timeout); }
    Frame queued{};
    REQUIRE(session.nextEvent(queued, std::chrono::milliseconds::zero()));
    CHECK(queued.type == 0x80);
}

TEST_CASE("status wait at the device rate allows a late fresh frame")
{
    bool send_status = true;
    SUBCASE("a late frame is accepted") { send_status = true; }
    SUBCASE("a missing frame still times out") { send_status = false; }
    FakeDevice device([send_status](Socket &socket) {
        const auto request = readFrame(socket);
        answer(socket, request, {1, 100, 0, 0, 0}); // One value, status rate 100 Hz.
        if (send_status)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(70));
            Bytes status(19, 0);
            status.front() = protocol::core_wire::kVersion;
            sendFrame(socket, 0x80, status);
        }
        expectClosed(socket);
    });
    Session session(device.endpoint(), testOptions());
    Client client(session);
    if (send_status) { CHECK(client.waitForFreshStatusAtDeviceRate().arm_state == 0); }
    else
    {
        try
        {
            client.waitForFreshStatusAtDeviceRate();
            FAIL("accepted an absent status frame");
        }
        catch (const Error &error) { CHECK(error.kind == ErrorKind::Timeout); }
    }
}

TEST_CASE("config apply splits SET at the payload cap and stops on an uncertain reply")
{
    bool malformed = false;
    bool rebooted = false;
    SUBCASE("timeout") { malformed = false; }
    SUBCASE("malformed success") { malformed = true; }
    SUBCASE("boot during write") { rebooted = true; }
    constexpr uint16_t max_payload = 32;
    FakeDevice device([malformed, rebooted](Socket &socket) {
        auto request = readFrame(socket);
        REQUIRE(request.size() == 4);
        CHECK(request[2] == 1);
        CHECK(request[3] == 1);
        Bytes info(41, 0); // ends with an empty image name and no closed pin groups
        info.front() = protocol::core_wire::kVersion;
        info[13] = max_payload;
        info[18] = 6;
        answer(socket, request, info);
        for (const uint8_t count : std::array<uint8_t, 2>{3, 2})
        {
            request = readFrame(socket);
            REQUIRE(request.size() == size_t{5} + 8 * count);
            CHECK(request[2] == 4);
            CHECK(request[3] == 2);
            CHECK(request[4] == count);
            Bytes applied{count};
            for (size_t i = 9; i < request.size(); i += 8)
            {
                applied.insert(applied.end(), request.begin() + i, request.begin() + i + 4);
            }
            if (count == 3) { answer(socket, request, applied); }
            else if (malformed) { answer(socket, request); }
            else if (rebooted)
            {
                Bytes boot(17, 0);
                boot[0] = protocol::diag_wire::kVersion;
                boot[3] = 4;
                sendFrame(socket, protocol::defs::msg::kDiagEvent, boot);
            }
        }
        expectClosed(socket); // No retry, SAVE or rollback.
    });
    auto options = testOptions();
    options.timeout = std::chrono::milliseconds(80);
    Session session(device.endpoint(), options);
    Client client(session);
    DeviceSnapshot snapshot;
    snapshot.generation = session.generation();
    snapshot.info.device_id = {0, 0, 0, 0, 0, 0};
    DeviceConfig config;
    config.version = 1;
    config.system.emplace();
    auto &system = snapshot.types[0];
    for (uint16_t id = 1; id <= 5; ++id)
    {
        auto &descriptor = system.items[id].descriptor;
        descriptor.id = id;
        descriptor.name = "test." + std::to_string(id);
        descriptor.kind = ItemKind::Param;
        descriptor.value_type = ValueType::U8;
        snapshot.system_params[id] = uint8_t{0};
        config.system->emplace(descriptor.name, ConfigValue{uint64_t{id}, {}});
    }
    const auto result = applyConfig(client, snapshot, config, {.patch = true}, {.skip_state_guards_for_tests = true});
    REQUIRE(result.error);
    CAPTURE(result.error->what());
    CHECK(result.error->kind == (malformed || rebooted ? ErrorKind::Protocol : ErrorKind::Timeout));
    CHECK(result.error->outcome_unknown);
    CHECK(result.error->boot_changed == rebooted);
    CHECK(result.failed_stage == ConfigApplyStage::Operations);
    CHECK(result.completed_operations == 3);
    CHECK(result.rollback == ConfigRollbackState::SkippedUncertain);
    CHECK_FALSE(result.saved);
    CHECK_FALSE(result.pending_reboot.has_value());
}

TEST_CASE("an incompatible peer reports its wire version, and its refusal of a mutation is certain") {
    // The first request has sequence ID 0, as the refusal does; a later one hasn't.
    for(const bool first:{true,false}) for(const bool disarm:{false,true}) {
        CAPTURE(first);CAPTURE(disarm);
        // A device can't echo the ID, family or op of a header it doesn't read.
        FakeDevice device([first](Socket &socket) {
            if(!first) {answer(socket,readFrame(socket));}
            const auto request=readFrame(socket);
            CHECK((request[1]==0)==first);
            // Another host's late reply is not the refusal.
            if(!first) {sendFrame(socket,0x41,{uint8_t(protocol::core_wire::kVersion-2),0,1,1,0,0});}
            sendFrame(socket,0x41,{uint8_t(protocol::core_wire::kVersion-1),0,0xFF,0xFF,1,1});
        });
        SessionOptions options=testOptions();options.read_retries=0;
        Session session(device.endpoint(),options);Client client(session);
        if(!first) {session.request(1,1);}
        try { if(disarm) {client.disarm();} else {client.info();}FAIL("accepted an incompatible reply"); }
        catch(const Error &e) {
            CHECK(e.kind==ErrorKind::Protocol);CHECK(e.peer_version==protocol::core_wire::kVersion-1);
            CHECK(std::string(e.what())==
                  "incompatible core protocol v"+std::to_string(protocol::core_wire::kVersion-1)+
                  "; expected v"+std::to_string(protocol::core_wire::kVersion));
            CHECK(e.op==(disarm?3:1));CHECK_FALSE(e.outcome_unknown);
        }
    }
}
TEST_CASE("one refusal of another core version fails every request that was sent") {
    FakeDevice device([](Socket &socket) {
        answer(socket,readFrame(socket)); // the refusal's ID 0 is no pending request's
        readFrame(socket);readFrame(socket);
        sendFrame(socket,0x41,{uint8_t(protocol::core_wire::kVersion-1),0,0xFF,0xFF,1,1});
        readFrame(socket); // until the session closes
    });
    SessionOptions options=testOptions();options.read_retries=0;
    Session session(device.endpoint(),options);
    session.request(1,1);
    std::promise<std::expected<Reply,Error>> read,mutation;
    session.asyncRequest(1,1,{},[&](auto result) {read.set_value(std::move(result));});
    session.asyncRequest(1,5,{},[&](auto result) {mutation.set_value(std::move(result));});
    const auto refused_read=read.get_future().get(),refused_mutation=mutation.get_future().get();
    for(const auto *result:{&refused_read,&refused_mutation}) {
        REQUIRE_FALSE(result->has_value());
        CHECK(result->error().kind==ErrorKind::Protocol);
        CHECK(result->error().peer_version==protocol::core_wire::kVersion-1);
    }
    // Which one the device refused is not known: the write stays uncertain.
    CHECK_FALSE(refused_read.error().outcome_unknown);CHECK(refused_mutation.error().outcome_unknown);
}
TEST_CASE("submitted mutation failures report uncertainty while reads and preflight do not") {
    struct Request { uint8_t family,op;bool mutation; };
    for(const auto request:{Request{1,1,false},Request{1,5,true},Request{7,3,false}}) {
        FakeDevice device([](Socket &socket) {
            readFrame(socket);
            // Keep the peer alive until Session teardown. A fixed sleep races
            // timeout delivery on a descheduled runner and can produce EOF first.
            std::array<uint8_t,1> byte{};asio::error_code error;
            CHECK(socket.read_some(asio::buffer(byte),error)==0);
            CHECK((error==asio::error::eof || error==asio::error::connection_reset));
        });
        SessionOptions options=testOptions();options.timeout=std::chrono::milliseconds(40);options.read_retries=0;
        Session session(device.endpoint(),options);
        try { session.request(request.family,request.op);FAIL("missing timeout"); }
        catch(const Error &e) {
            expectError(e,ErrorKind::Timeout,request.family,request.op,request.mutation);
        }
    }
    SUBCASE("oversized request is local") {
        std::promise<size_t> received;
        FakeDevice device([&](Socket &socket) {
            std::array<uint8_t,1> byte{};asio::error_code error;
            received.set_value(socket.read_some(asio::buffer(byte),error));
        });
        Session session(device.endpoint(),testOptions());session.setMaxPayload(16);
        try { session.request(1,5,Bytes(17));FAIL("accepted oversized mutation"); }
        catch(const Error &e) { CHECK(e.kind==ErrorKind::Usage);CHECK_FALSE(e.outcome_unknown);CHECK(e.op==5); }
        session.close();CHECK(received.get_future().get()==0);
    }
    SUBCASE("peer closes after mutation") {
        FakeDevice device([](Socket &socket) { readFrame(socket); });
        Session session(device.endpoint(),testOptions());
        try { session.request(1,5);FAIL("missing disconnect"); }
        catch(const Error &e) { CHECK(e.kind==ErrorKind::Connection);CHECK(e.outcome_unknown);CHECK(e.op==5); }
    }
    SUBCASE("closed session never submits") {
        FakeDevice device([](Socket &socket) { std::array<uint8_t,1> b{};asio::error_code ec;socket.read_some(asio::buffer(b),ec); });
        Session session(device.endpoint(),testOptions());session.close();
        try { session.request(1,5);FAIL("accepted closed session"); }
        catch(const Error &e) { CHECK(e.kind==ErrorKind::Connection);CHECK_FALSE(e.outcome_unknown); }
    }
}
TEST_CASE("scalar variants preserve distinct types and exact bits") {
    for(auto pair:{std::pair{ValueType::Bool,1U}, {ValueType::U8,255U}, {ValueType::U16,65535U},
                  {ValueType::U32,UINT32_MAX}, {ValueType::I32,0x80000000U},
                  {ValueType::F32,std::bit_cast<uint32_t>(-0.0F)}, {ValueType::Enum,255U}}) {
        CHECK(valueBits(decodeValue(pair.first,pair.second))==pair.second);
    }
    CHECK(std::holds_alternative<EnumValue>(decodeValue(ValueType::Enum,1)));
    CHECK(std::holds_alternative<uint8_t>(decodeValue(ValueType::U8,1)));
    for(auto pair:{std::pair{ValueType::Bool,2U},{ValueType::U8,256U},{ValueType::U16,65536U},
                  {ValueType::Enum,256U},{ValueType::None,0U},{ValueType::F32,0x7f800000U}}) {
        CHECK_THROWS_AS(decodeValue(pair.first,pair.second),Error);
    }
    CHECK_THROWS_AS(valueBits(Value(std::numeric_limits<float>::infinity())),Error);
}
TEST_CASE("malformed successful service replies keep request context and mutation uncertainty") {
    struct Case { uint8_t family,op;bool mutation; };
    const std::array cases{Case{1,1,false},Case{4,2,true},Case{8,1,true},Case{5,2,true},
                           Case{7,1,true},Case{7,3,false},Case{9,1,true}};
    for(const auto &test:cases) {
        FakeDevice device([&](Socket &socket) {
            const auto req=readFrame(socket);
            answer(socket,req,Bytes{test.family==1?protocol::core_wire::kVersion:uint8_t{1}});
        });
        Session session(device.endpoint(),testOptions());Client client(session);
        try {
            const std::array<Ref,1> refs{{{0,0,4}}};const std::array<uint32_t,1> values{200};
            switch(test.family) {
            case 1: client.info();break;
            case 4: client.set(refs,values);break;
            case 5: client.subEnable(0,true);break;
            case 7: if(test.op==1) { client.testgenStart({}); }else { client.testgenStatus(0); }break;
            case 8: client.action({0,0,1});break;
            case 9: client.otaBegin(512,{});break;
            }
            FAIL("accepted malformed service result");
        } catch(const Error &e) {
            expectError(e,ErrorKind::Protocol,test.family,test.op,test.mutation);
        }
    }
}
TEST_CASE("time pings correlate u16 IDs, reject stale replies and timestamp on I/O") {
    FakeDevice device([](Socket &socket) {
        namespace tw=protocol::time_wire;
        auto req=readFrame(socket);uint16_t id=0;REQUIRE(tw::decodeRequest(req.data(),req.size(),id));
        std::this_thread::sleep_for(std::chrono::milliseconds(80)); // first ping times out
        std::array<uint8_t,19> p{};tw::response(p.data(),p.size(),{id,10,20});
        sendFrame(socket,protocol::defs::msg::kTimeResponse,Bytes(p.begin(),p.end()));
        req=readFrame(socket);uint16_t second=0;REQUIRE(tw::decodeRequest(req.data(),req.size(),second));
        CHECK(second!=id);
        // Repeated stale reply cannot complete the second request.
        sendFrame(socket,protocol::defs::msg::kTimeResponse,Bytes(p.begin(),p.end()));
        tw::response(p.data(),p.size(),{second,30,40});
        sendFrame(socket,protocol::defs::msg::kTimeResponse,Bytes(p.begin(),p.end()));
    });
    SessionOptions o=testOptions();o.timeout=std::chrono::milliseconds(60);o.read_retries=0;
    Session session(device.endpoint(),o);
    CHECK_THROWS_AS(session.timePing(),Error);
    const auto before=monotonicUs();const auto s=session.timePing();const auto after=monotonicUs();
    CHECK(s.esp_rx_us==30);CHECK(s.esp_tx_us==40);
    CHECK(s.host_tx_us>=before);CHECK(s.host_rx_us>=s.host_tx_us);CHECK(s.host_rx_us<=after);
}
TEST_CASE("matching malformed time reply is an explicit protocol failure") {
    for(bool bad_version:{false,true}) {
        FakeDevice device([bad_version](Socket &socket) {
            auto req=readFrame(socket);uint16_t id=0;REQUIRE(protocol::time_wire::decodeRequest(req.data(),req.size(),id));
            std::array<uint8_t,19> p{};protocol::time_wire::response(p.data(),p.size(),{id,1,2});
            if(bad_version){p[0]=2;}
            sendFrame(socket,protocol::defs::msg::kTimeResponse,Bytes(p.begin(),bad_version?p.end():p.end()-1));
        });
        Session session(device.endpoint(),testOptions());
        try {session.timePing();FAIL("accepted malformed ping");} catch(const Error &e){CHECK(e.kind==ErrorKind::Protocol);}
    }
}
TEST_CASE("closing session wakes a pending time ping") {
    std::promise<void> received;auto got=received.get_future();
    FakeDevice device([&](Socket &socket) {readFrame(socket);received.set_value();std::this_thread::sleep_for(std::chrono::milliseconds(80));});
    Session session(device.endpoint(),testOptions());
    auto pending=std::async(std::launch::async,[&] {try{session.timePing();return false;}catch(const Error &e){return e.kind==ErrorKind::Connection;}});
    got.wait();session.close();CHECK(pending.get());
}
TEST_CASE("Boot rejects a ping spanning reset and changes the next sample generation") {
    FakeDevice device([](Socket &socket) {
        auto answer_ping=[&] {
            auto req=readFrame(socket);uint16_t id=0;REQUIRE(protocol::time_wire::decodeRequest(req.data(),req.size(),id));
            std::array<uint8_t,19> p{};protocol::time_wire::response(p.data(),p.size(),{id,100,101});
            sendFrame(socket,protocol::defs::msg::kTimeResponse,Bytes(p.begin(),p.end()));
        };
        answer_ping();readFrame(socket);
        diag::protocol::BootEvent boot{};std::array<uint8_t,32> event{};
        const auto n=diag::protocol::encodeBootEvent(0,0,boot,event.data(),event.size());
        sendFrame(socket,protocol::defs::msg::kDiagEvent,Bytes(event.begin(),event.begin()+static_cast<ptrdiff_t>(n)));
        answer_ping();
    });
    Session session(device.endpoint(),testOptions());const auto first=session.timePing();
    try {session.timePing();FAIL("ping spanned Boot");}catch(const Error &e){CHECK(e.kind==ErrorKind::Protocol);}
    const auto next=session.timePing();CHECK(first.boot_generation!=next.boot_generation);
}
TEST_CASE("typed values reject malformed inputs instead of narrowing")
{
    auto d=ValueType::U8;
    CHECK(parseValue(d, "255") == 255);
    for (auto s : {"256", "-1", "1junk", "", "0x"})
    {
        CHECK_THROWS_AS(parseValue(d, s), Error);
    }
    d=ValueType::F32;
    CHECK(parseValue(d, "0.5") == std::bit_cast<uint32_t>(0.5f));
    for (auto s : {"NaN", "inf", "1e100", "2x"})
    {
        CHECK_THROWS_AS(parseValue(d, s), Error);
    }
    d=ValueType::Bool;
    CHECK(parseValue(d, "true") == 1);
    CHECK_THROWS_AS(parseValue(d, "2"), Error);
    d=ValueType::I32;
    CHECK(std::get<int32_t>(decodeValue(ValueType::I32, parseValue(d, "-2147483648"))) == -2147483648LL);
    CHECK_THROWS_AS(parseValue(d, "2147483648"), Error);
    d=ValueType::Enum;
    const std::array<EnumEntry,1> enums{{{1,"on"}}};
    CHECK(parseValue(d, "on", enums) == 1);
    CHECK_THROWS_AS(parseValue(d, "0", enums), Error);
    CHECK_THROWS_AS(decodeValue(ValueType::F32, 0x7fc00000), Error);
}
TEST_CASE("refs and blobs have explicit bounds")
{
    auto r = parseRef("0x70:2:768");
    CHECK(r.type == 112);
    CHECK(r.instance == 2);
    CHECK(r.item == 768);
    for (auto s : {"256:0:1", "1:255:1", "1:0:65536", "1:0", "1:0:1:2"})
    {
        CHECK_THROWS_AS(parseRef(s), Error);
    }
    CHECK(hex(parseHex("00ffAA")) == "00ffaa");
    CHECK_THROWS_AS(parseHex("a"), Error);
    CHECK_THROWS_AS(parseHex("zz"), Error);
}
TEST_CASE("blobs written without flushing still replace and reopen")
{
    const auto dir =
        std::filesystem::temp_directory_path() /
        std::filesystem::path("drivelink-host-nosync-" +
                              std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    // Restores flushing even if a REQUIRE below fails, so later tests stay durable.
    struct RestoreDurable
    {
        ~RestoreDurable() { core_os::native::setDurableWrites(true); }
    } restore;
    core_os::native::setDurableWrites(false);
    core_os::KvStore a;
    REQUIRE(core_os::native::openFileStore(a, dir) == 0);
    for (uint8_t value : {uint8_t(1), uint8_t(2)})
    {
        CHECK(a.set("test", "p_a", &value, 1) == 0);
    }
    core_os::native::setDurableWrites(true);
    CHECK(storedValue(dir) == 2);
    CHECK_FALSE(std::filesystem::exists(dir / "test.p_a.blob.tmp"));
    std::filesystem::remove_all(dir);
}
TEST_CASE("a file observer gets the file, time and result of each write and erase")
{
    const auto dir =
        std::filesystem::temp_directory_path() /
        std::filesystem::path("drivelink-host-observer-" +
                              std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    struct Seen
    {
        int begun = 0, ended = 0;
        core_os::native::FileOp op = core_os::native::FileOp::Erase;
        std::string file;
        core_os::Err result = core_os::kOk;
        std::chrono::microseconds took{};
    } seen;
    static constexpr std::chrono::milliseconds kWait{20}; // Windows can end a wait a little early
    const core_os::native::FileObserver observer{
        [](void *ctx, core_os::native::FileOp, const std::filesystem::path &)
        {
            ++static_cast<Seen *>(ctx)->begun;
            std::this_thread::sleep_for(kWait);
        },
        [](void *ctx, core_os::native::FileOp op, const std::filesystem::path &path, core_os::Err result,
           std::chrono::microseconds took)
        {
            auto &out = *static_cast<Seen *>(ctx);
            ++out.ended;
            out.op = op;
            out.file = path.filename().string();
            out.result = result;
            out.took = took;
        },
        &seen};
    struct End
    {
        ~End() { core_os::native::setFileObserver(nullptr); }
    } end;
    core_os::KvStore store;
    REQUIRE(core_os::native::openFileStore(store, dir) == 0);
    core_os::native::setFileObserver(&observer);
    const uint8_t value = 1;
    CHECK(store.set("test", "p_a", &value, 1) == 0);
    CHECK(seen.begun == 1);
    CHECK(seen.ended == 1);
    CHECK(seen.file == "test.p_a.blob");
    CHECK(seen.result == core_os::kOk);
    CHECK(seen.took >= kWait - std::chrono::milliseconds(2));
    CHECK(seen.op == core_os::native::FileOp::Write);
    seen.took = {};
    CHECK(store.eraseNamespace("test") == 0);
    CHECK(seen.ended == 2);
    CHECK(seen.op == core_os::native::FileOp::Erase);
    CHECK(seen.file == "test.p_a.blob");
    CHECK(seen.result == core_os::kOk);
    CHECK(seen.took >= kWait - std::chrono::milliseconds(2));
    std::filesystem::remove_all(dir); // the next write finds no folder
    CHECK(store.set("test", "p_a", &value, 1) != 0);
    CHECK(seen.ended == 3);
    CHECK(seen.result != core_os::kOk);
    core_os::native::setFileObserver(nullptr);
    CHECK(store.set("test", "p_a", &value, 1) != 0);
    CHECK(seen.begun == 3);
}
TEST_CASE("a slow write of the boot file doesn't hold up bootFileHealthy()")
{
    const auto file =
        std::filesystem::temp_directory_path() /
        ("drivelink-host-boot-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    struct End
    {
        ~End()
        {
            core_os::native::setFileObserver(nullptr);
            (void)core_os::native::openBootFile({}); // no file, as before
        }
    } end;
    bool answered = false;
    std::future<bool> healthy;
    struct Asked
    {
        bool &answered;
        std::future<bool> &healthy;
    } asked{answered, healthy};
    // While the file is written, and its lock held. The write waits for the answer, but not for good.
    const core_os::native::FileObserver observer{
        [](void *ctx, core_os::native::FileOp, const std::filesystem::path &)
        {
            auto &out = *static_cast<Asked *>(ctx);
            out.healthy = std::async(std::launch::async, core_os::native::bootFileHealthy);
            out.answered = out.healthy.wait_for(std::chrono::seconds(5)) == std::future_status::ready;
        },
        [](void *, core_os::native::FileOp, const std::filesystem::path &, core_os::Err, std::chrono::microseconds) {},
        &asked};
    core_os::native::setFileObserver(&observer);
    CHECK(core_os::native::openBootFile(file) == 0);
    CHECK(answered);
    std::filesystem::remove(file);
}
TEST_CASE("durable blobs survive reopening and an interrupted write")
{
    const auto dir =
        std::filesystem::temp_directory_path() /
        std::filesystem::path("drivelink-host-test-" +
                              std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    core_os::KvStore a;
    REQUIRE(core_os::native::openFileStore(a, dir) == 0);
    uint8_t original = 42;
    REQUIRE(a.set("test", "p_a", &original, 1) == 0);
    core_os::native::failNextWrite(a, -1);
    uint8_t changed = 99;
    CHECK(a.set("test", "p_a", &changed, 1) != 0);
    CHECK(storedValue(dir) == 42);
    core_os::native::clearFaults(a);
    core_os::native::tearNextWrite(a);
    const std::array<uint8_t, 4> full{1, 2, 3, 4};
    REQUIRE(a.set("test", "p_b", full.data(), full.size()) == 0);
    core_os::KvStore torn;
    REQUIRE(core_os::native::openFileStore(torn, dir) == 0);
    std::array<uint8_t, 4> shortened{};
    size_t size = shortened.size();
    REQUIRE(torn.get("test", "p_b", shortened.data(), size) == 0);
    CHECK(size == 2);
    CHECK(shortened[0] == 1);
    CHECK(shortened[1] == 2);
    uint8_t result = 0;
    CHECK(torn.set("../bad", "x", &result, 1) != 0);
    CHECK(torn.eraseNamespace("test") == 0);
    core_os::KvStore c;
    REQUIRE(core_os::native::openFileStore(c, dir) == 0);
    CHECK(c.get("test", "p_a", &result, size) != 0);
    CHECK(c.get("test", "p_b", &result, size) != 0);
    std::filesystem::remove_all(dir);
}
TEST_CASE("session matches family and seq through wrap and bounds its event queue")
{
    FakeDevice device(
        [](Socket &socket)
        {
            for (unsigned i = 0; i < 300; ++i)
            {
                auto request = readFrame(socket);
                Bytes wrong = request;
                wrong[2] = 2;
                answer(socket, wrong, {99});
                sendFrame(socket, 128, {1});
                sendFrame(socket, 128, {2});
                sendFrame(socket, 128, {3});
                answer(socket, request, {static_cast<uint8_t>(i)});
            }
        });
    SessionOptions opts=testOptions();
    opts.event_capacity = 2;
    opts.read_retries = 0;
    Session session(device.endpoint(), opts);
    for (unsigned i = 0; i < 300; ++i)
    {
        auto reply = session.request(3, 1);
        REQUIRE(reply.body.size() == 1);
        CHECK(reply.body[0] == static_cast<uint8_t>(i));
    }
    CHECK(session.droppedEvents() >= 898);
    Frame frame;
    unsigned n = 0;
    while (session.nextEvent(frame, std::chrono::milliseconds(0)))
    {
        ++n;
    }
    CHECK(n == 2);
}
TEST_CASE("read retries retire timed out seqs, writes do not retry, close cancels a pending call")
{
    std::promise<void> pending;
    FakeDevice device(
        [&](Socket &socket)
        {
            auto first = readFrame(socket);
            auto retry = readFrame(socket);
            if (first[1] == retry[1])
            {
                throw std::runtime_error("timed out seq reused");
            }
            answer(socket, first, {99});
            answer(socket, retry, {42});
            auto write = readFrame(socket); // deliberately never acknowledged
            auto read = readFrame(socket);
            if (read[2] != 3 || write[2] != 4 || read[1] == write[1])
            {
                throw std::runtime_error("write retried or ID reused");
            }
            pending.set_value();
            std::array<uint8_t, 1> ignored{};
            asio::error_code ec;
            socket.read_some(asio::buffer(ignored), ec);
        });
    SessionOptions opts=testOptions();
    opts.timeout = std::chrono::milliseconds(100);
    opts.read_retries = 1;
    Session session(device.endpoint(), opts);
    CHECK(session.request(3, 1).body == Bytes{42});
    try
    {
        session.request(4, 2);
        FAIL("write should time out");
    }
    catch (const Error &e)
    {
        CHECK(e.kind == ErrorKind::Timeout);
    }
    auto future = std::async(std::launch::async,
                             [&]
                             {
                                 try
                                 {
                                     session.request(3, 1);
                                     return false;
                                 }
                                 catch (const Error &e)
                                 {
                                     return e.kind == ErrorKind::Connection;
                                 }
                             });
    REQUIRE(pending.get_future().wait_for(std::chrono::seconds(2)) == std::future_status::ready);
    session.close();
    session.close();
    CHECK(future.get());
}
TEST_CASE("client rejects truncated replies, nonprogress pages and malformed streams")
{
    FakeDevice device(
        [](Socket &socket)
        {
            answer(socket, readFrame(socket), {1});
            answer(socket, readFrame(socket), {1, 0, 0, 0, 0});
        });
    Session session(device.endpoint(),testOptions());
    Client client(session);
    CHECK_THROWS_AS(client.info(), Error);
    CHECK_THROWS_AS(client.types(), Error);
    CHECK_THROWS_AS(client.event({128, Bytes(25, 0)}), Error);
    CHECK_THROWS_AS(client.event({192, {3, 0, 0, 2, 0, 0}}), Error);
}
TEST_CASE("protocol mismatch is an explicit connection error rather than a timeout")
{
    FakeDevice device(
        [](Socket &socket)
        {
            auto request = readFrame(socket);
            sendFrame(socket, 0x41, {1, request[1], 1, 1, 0, 0});
        });
    Session session(device.endpoint(),testOptions());
    try
    {
        session.request(1, 1);
        FAIL("version mismatch accepted");
    }
    catch (const Error &e)
    {
        CHECK(e.kind == ErrorKind::Protocol);
    }
}
TEST_CASE("diagnostic pages cannot end before their advertised total")
{
    FakeDevice device(
        [](Socket &socket)
        {
            auto request = readFrame(socket);
            sendFrame(socket, 0x63, {protocol::diag_wire::kVersion, request[1], 2, 0, 1, 255, 0});
        });
    Session session(device.endpoint(),testOptions());
    Client client(session);
    CHECK_THROWS_AS(client.diagEntries(), Error);
}
TEST_CASE("diagnostic event decoding preserves instance identity and exact lengths")
{
    FakeDevice device([](Socket &) {});
    Session session(device.endpoint(),testOptions());
    Client client(session);
    std::array<uint8_t, 1024> buffer{};
    diag::protocol::RecordEvent report{123456789, 2, 112, 7, 42, -1, 99, 101,
                                       protocol::diag_wire::ErrorCategory::Fail};
    auto n = diag::protocol::encodeRecordEvent(65535, 0, report, buffer.data(), buffer.size());
    Frame frame{192, Bytes(buffer.begin(), buffer.begin() + n)};
    auto decoded = std::get<DiagRecord>(client.event(frame));
    CHECK(decoded.instance == 7);
    CHECK(decoded.code == 42);
    CHECK(decoded.error == -1);
    CHECK(decoded.timestamp_us == 123456789);
    CHECK(decoded.sequence == 65535);
    frame.payload.push_back(0);
    CHECK_THROWS_AS(client.event(frame), Error);
    diag::protocol::CounterEntry entry{112, 42, 3, 9, 7};
    n = diag::protocol::encodeCounterDeltaEvent(1, 0, 123, &entry, 1, buffer.data(), buffer.size());
    const auto counters=std::get<DiagCounters>(client.event({192, Bytes(buffer.begin(), buffer.begin() + n)}));
    CHECK(counters.entries[0].instance == 7);
    CHECK(counters.entries[0].delta == 3);
    diag::protocol::BootEvent boot{1, 0, 3, 1, 1};
    n = diag::protocol::encodeBootEvent(2, 0, boot, buffer.data(), buffer.size());
    CHECK(std::get<BootEvent>(client.event({192, Bytes(buffer.begin(), buffer.begin() + n)})).safe_mode == 1);
    diag::protocol::ClearedEvent clear{22, 112, 7, 42};
    n = diag::protocol::encodeClearedEvent(3, 0, clear, buffer.data(), buffer.size());
    CHECK(std::get<DiagCleared>(client.event({192, Bytes(buffer.begin(), buffer.begin() + n)})).instance == 7);
}

TEST_CASE("GET_TASK_STATS accepts every fixed kind and full replies, and rejects duplicates and unknown kinds")
{
    using protocol::TaskKind;
    const protocol::HeapStats heap{180000,150000,120000};
    auto body=[&](std::vector<protocol::TaskStats> rows, int count=-1, int heap_bytes=protocol::kHeapStatsBytes) {
        Bytes bytes(512);protocol::wire::Writer w(bytes.data(),bytes.size());
        w.appendU8(static_cast<uint8_t>(count<0 ? rows.size() : static_cast<size_t>(count)));
        for (const auto &row : rows) { protocol::writeTaskStats(w,row); }
        protocol::writeHeapStats(w,heap);
        bytes.resize(w.size()-protocol::kHeapStatsBytes+heap_bytes);return bytes;
    };
    std::vector<protocol::TaskStats> full;
    for (uint8_t k=0;k<protocol::kTaskKindCount;++k) {
        if (static_cast<TaskKind>(k)!=TaskKind::Loop) { full.push_back({static_cast<TaskKind>(k),255,2048,{}}); }
    }
    for (uint8_t loop=0;loop<protocol::kMaxLoopTaskStats;++loop) { full.push_back({TaskKind::Loop,static_cast<uint8_t>(loop*3),1500,{}}); }
    REQUIRE(full.size()==protocol::kMaxTaskStats);
    auto duplicate=full;duplicate[1].kind=duplicate[0].kind;
    auto unknown=full;unknown[0].kind=static_cast<TaskKind>(9);
    auto too_many=full;too_many.push_back({TaskKind::Loop,200,1,{}});
    std::vector<protocol::TaskStats> loops;
    for (uint8_t id = 0; id < 16; ++id) { loops.push_back({TaskKind::Loop, id, 2048, {}}); }
    FakeDevice device([&](Socket &socket) {
        answer(socket,readFrame(socket),body(full));
        answer(socket,readFrame(socket),body(duplicate));
        answer(socket,readFrame(socket),body(unknown));
        answer(socket,readFrame(socket),body(too_many));
        answer(socket,readFrame(socket),body(loops));
        loops.resize(9);
        answer(socket,readFrame(socket),body(loops));
        answer(socket,readFrame(socket),body(full,static_cast<int>(full.size())-1));
        answer(socket,readFrame(socket),body(full,-1,0));   // no heap block (multi_controller/D-123)
        answer(socket,readFrame(socket),body(full,-1,11));  // a short heap block
    });
    Session session(device.endpoint(),testOptions());Client client(session);
    const auto report=client.taskStats();
    const auto &rows=report.tasks;
    REQUIRE(rows.size()==protocol::kMaxTaskStats);
    CHECK(report.heap==heap);
    CHECK(rows[6].kind==TaskKind::UsbService);CHECK(rows[7].kind==TaskKind::Watchdog);
    CHECK(rows.back().loop==21);
    for (int i=0;i<8;++i) { CAPTURE(i);CHECK_THROWS_AS(client.taskStats(),Error); }
}

TEST_CASE("status v5 carries sparse loop ids and rejects duplicate ids and bad counts")
{
    FakeDevice device([](Socket &socket) {
        std::array<uint8_t,1> byte{};asio::error_code ec;
        socket.read_some(asio::buffer(byte),ec);
    });
    Session session(device.endpoint(),testOptions()); Client client(session);
    Bytes payload(18,0); payload[0]=protocol::core_wire::kVersion; payload[17]=2;
    payload.insert(payload.end(), {3,1,0,0,0, 19,9,0,0,0, 0});
    auto status=std::get<StatusFrame>(client.event({128,payload}));
    CHECK(status.overruns[0].loop_id==3);
    CHECK(status.overruns[1].loop_id==19);
    CHECK(status.overruns[1].overruns==9);
    payload[23]=3;CHECK_THROWS_AS(client.event({128,payload}),Error);
    payload[23]=19;payload[17]=9;CHECK_THROWS_AS(client.event({128,payload}),Error);
    payload[17]=2;payload.push_back(0);CHECK_THROWS_AS(client.event({128,payload}),Error);
}

namespace {
// GET_INFO after the loops: device ID, no name, no link trial, platform, image.
void appendIdentity(protocol::wire::Writer &w) {
    protocol::writeDeviceId(w, {2,0x44,0x4c,0,0,1});w.appendU8(0);w.appendU32Le(0);
    protocol::writePlatformIdentity(w, {1,2,1,123,1});(void)protocol::writeImageIdentity(w,"",protocol::kClosedGroupMask);
}
}
TEST_CASE("GET_INFO validates sparse ids, loop flags and duplicate loop identities")
{
    auto body=[](bool duplicate, bool bad_flags) {
        Bytes bytes(256);protocol::wire::Writer w(bytes.data(),bytes.size());
        w.appendU8(protocol::core_wire::kVersion);protocol::core_wire::string(w,"test");protocol::core_wire::string(w,"build");
        w.appendU32Le(1);w.appendU32Le(0);w.appendU16Le(1024);w.appendU8(2);w.appendU8(0);w.appendU8(2);
        w.appendU8(3);protocol::core_wire::string(w,"first");w.appendU32Le(1000);w.appendU8(1);
        w.appendU8(duplicate?3:19);protocol::core_wire::string(w,"second");w.appendU32Le(100);w.appendU8(bad_flags?2:0);
        appendIdentity(w);bytes.resize(w.size());return bytes;
    };
    FakeDevice device([&](Socket &socket) {
        answer(socket,readFrame(socket),body(false,false));
        answer(socket,readFrame(socket),body(true,false));
        answer(socket,readFrame(socket),body(false,true));
    });
    Session session(device.endpoint(),testOptions());Client client(session);
    const auto info=client.info();CHECK(info.loops[0].realtime()==true);
    CHECK(info.loops[1].id==19);CHECK(info.loops[1].realtime()==false);
    CHECK_THROWS_AS(client.info(),Error);CHECK_THROWS_AS(client.info(),Error);
}

TEST_CASE("command payloads and subscription decoding preserve types and reject malformed streams")
{
    const std::array<uint32_t,2> values{std::bit_cast<uint32_t>(1.5F), 42};
    const auto payload=commandPayload(255,65535,values);
    CHECK(payload==Bytes{protocol::core_wire::kVersion,255,255,255,0,0,192,63,42,0,0,0});
    CHECK(commandPayload(1,0,{}).size()==4);
    std::array<uint32_t,65> too_many{};CHECK_THROWS_AS(commandPayload(1,0,too_many),Error);
    Group group;group.channel=129;group.epoch=255;group.configured=true;group.refs.resize(2);
    std::array<ItemDescriptor,2> descriptors{};descriptors[0].value_type=ValueType::F32;descriptors[1].value_type=ValueType::U32;
    Frame frame{129,Bytes{protocol::core_wire::kVersion,255,255,255,1,0,0,0,0,0,0,0,0,0,192,63,42,0,0,0}};
    const auto decoded=decodeSubscription(frame,group,descriptors);
    REQUIRE(decoded);CHECK(decoded->counter==65535);CHECK(decoded->timestamp_us==1);
    REQUIRE(decoded);CHECK(std::get<float>(decoded->typed_values[0])==1.5F);CHECK(std::get<uint32_t>(decoded->typed_values[1])==42);
    frame.payload[1]=254;CHECK(!decodeSubscription(frame,group,descriptors));
    frame.payload[1]=255;frame.type=130;CHECK(!decodeSubscription(frame,group,descriptors));frame.type=129;
    for(size_t n=0;n<20;++n) {
        Frame truncated{129,Bytes(frame.payload.begin(),frame.payload.begin()+n)};
        CHECK_THROWS_AS(decodeSubscription(truncated,group,descriptors),Error);
    }
    frame.payload.push_back(0);CHECK_THROWS_AS(decodeSubscription(frame,group,descriptors),Error);
    frame.payload.pop_back();frame.payload[0]=2;CHECK_THROWS_AS(decodeSubscription(frame,group,descriptors),Error);
}

TEST_CASE("host groups validate pages and mutations and send stream frames on the same session")
{
    FakeDevice device([](Socket &socket) {
        // Limits are GET params; GROUP LIST only carries the page header.
        answer(socket,readFrame(socket),{3,1,0,0,0,1,0,0,0,64,0,0,0});
        answer(socket,readFrame(socket),{2,0,1,0,1, 0,0,3,19,7,2,0,1,112,0,0,1});
        answer(socket,readFrame(socket),{2,0,255,255,1, 1,0,0,255,0,1,0,0});
        answer(socket,readFrame(socket),{8,129});
        answer(socket,readFrame(socket),{9,130}); // wrong channel for group zero
        const auto command=readFrame(socket);
        if(command!=Bytes{protocol::core_wire::kVersion,8,99,0,42,0,0,0}) { throw std::runtime_error("bad command payload"); }
        answer(socket,readFrame(socket)); // drain barrier
        // A non-progressing page must fail rather than loop forever.
        answer(socket,readFrame(socket),{3,1,0,0,0,1,0,0,0,64,0,0,0});
        answer(socket,readFrame(socket),{2,0,0,0,0});
    });
    Session session(device.endpoint(),testOptions());Client client(session);
    const auto listing=client.groups();CHECK(listing.groups.size()==2);
    CHECK(listing.groups[0].loop==19);CHECK(listing.groups[0].refs[0].item==256);
    CHECK(client.subEnable(0,true).epoch==8);
    CHECK_THROWS_AS(client.subEnable(0,false),Error);
    const std::array<uint32_t,1> values{42};REQUIRE(client.command(0,8,99,values));
    client.system(5);
    CHECK_THROWS_AS(client.groups(),Error);
}

namespace {
Bytes captureInfo(uint32_t capacity) {
    Bytes info(64);protocol::wire::Writer iw(info.data(),info.size());
    iw.appendU8(protocol::core_wire::kVersion);protocol::core_wire::string(iw,"t");protocol::core_wire::string(iw,"b");
    iw.appendU32Le(1);iw.appendU32Le(capacity);iw.appendU16Le(28);iw.appendU8(0);iw.appendU8(0);iw.appendU8(0);
    appendIdentity(iw);info.resize(iw.size());return info;
}
}
TEST_CASE("host capture refuses a STATUS beyond the ring or a trigger outside the samples before any READ")
{
    struct Case { uint32_t samples,recorded,trigger; };
    for(const Case c : {Case{4,4,1},Case{0xFFFFFFFF,0xFFFFFFFF,1},Case{3,3,3},Case{3,0,0}}) {
        CAPTURE(c.samples);CAPTURE(c.trigger);
        std::atomic<int> reads{0};
        {
        FakeDevice device([&](Socket &socket) {
            Bytes b(64);protocol::wire::Writer w(b.data(),b.size());
            w.appendU8(3);w.appendU8(1);w.appendU8(3);w.appendU16Le(2);w.appendU32Le(c.samples);w.appendU32Le(1);
            for(int i=0;i<10;++i) { w.appendU8(0); } // manual trigger
            w.appendU32Le(c.recorded);w.appendU32Le(c.trigger);w.appendU32Le(1000);w.appendU64Le(77);w.appendU8(1);
            w.appendU8(32);w.appendU8(0);w.appendU16Le(256);
            b.resize(w.size());
            for(;;) {
                asio::error_code ec;std::array<uint8_t,1> peek{};
                if(!socket.receive(asio::buffer(peek),Socket::message_peek,ec)) { return; } // closed
                const auto request=readFrame(socket);
                if(request[2]==6 && request[3]==5) { ++reads;return; }
                answer(socket,request,request[2]==1?captureInfo(12):b); // a ring of three one-value samples
            }
        });
        Session session(device.endpoint(),testOptions());Client client(session);
        try { (void)client.captureData();FAIL_CHECK("accepted"); }
        catch(const Error &e) { CHECK(e.kind==ErrorKind::Protocol);CHECK_FALSE(e.outcome_unknown); }
        }
        CHECK(reads==0);
    }
}
TEST_CASE("host capture decodes STATUS, pages READ within the payload and decodes the done event")
{
    // STATUS: done, configured, loop 3, divider 2, 3 samples, pre 1, threshold
    // on 32:0:256 falling at 0, recorded 3, trigger 1, period 1000, ts 77, two refs.
    auto status=[](uint8_t refs, uint8_t flags) {
        Bytes b(64);protocol::wire::Writer w(b.data(),b.size());
        w.appendU8(3);w.appendU8(flags);w.appendU8(3);w.appendU16Le(2);w.appendU32Le(3);w.appendU32Le(1);
        w.appendU8(3);w.appendU8(32);w.appendU8(0);w.appendU16Le(256);w.appendU8(1);w.appendU32Le(0);
        w.appendU32Le(3);w.appendU32Le(1);w.appendU32Le(1000);w.appendU64Le(77);w.appendU8(refs);
        for(uint8_t i=0;i<refs;++i) { w.appendU8(32);w.appendU8(0);w.appendU16Le(static_cast<uint16_t>(256+i)); }
        b.resize(w.size());return b;
    };
    auto page=[](uint32_t first,uint16_t count) {
        Bytes b(6+8U*count);protocol::wire::Writer w(b.data(),b.size());
        w.appendU32Le(first);w.appendU16Le(count);
        for(uint32_t i=0;i<count;++i) { w.appendU32Le(first+i);w.appendU32Le(100+first+i); }
        return b;
    };
    FakeDevice device([&](Socket &socket) {
        answer(socket,readFrame(socket),status(2,3));
        // GET_INFO advertises a 28-byte payload: two samples of two values per
        // READ. The ring is exactly the capture's 3 * 2 * 4 bytes.
        const auto info=captureInfo(24);
        answer(socket,readFrame(socket),info);
        answer(socket,readFrame(socket),info);
        answer(socket,readFrame(socket),status(2,1));
        for(uint32_t first:{0U,2U}) {
            const auto request=readFrame(socket);
            if(request.size()!=10 || request[4]!=first || request[8]!=(first==0?2:1)) { throw std::runtime_error("bad read"); }
            answer(socket,request,page(first,first==0?2:1));
        }
        answer(socket,readFrame(socket),status(1,1)); // a valid one-ref status
        answer(socket,readFrame(socket),page(0,1));    // two values for a one-ref capture
        answer(socket,readFrame(socket),status(0,1));   // configured without refs
    });
    Session session(device.endpoint(),testOptions());Client client(session);
    const auto s=client.captureStatus();
    CHECK(s.state==CaptureState::Done);CHECK(s.irregular==true);CHECK(s.divider==2);
    CHECK(s.trigger.kind==3);CHECK(s.trigger.edge==1);
    CHECK(s.trigger_index==1);CHECK(s.sample_period_us==2000);CHECK(s.refs.size()==2);
    CHECK(client.info().max_payload==28);
    const auto all=client.captureData(); // pages 0..1, then 2
    CHECK(all.status.irregular==false);
    CHECK(all.data==std::vector<std::vector<uint32_t>>{{0,100},{1,101},{2,102}});
    CHECK(client.captureStatus().refs.size()==1);
    CHECK_THROWS_AS(client.captureRead(0,1,1),Error);
    CHECK_THROWS_AS(client.captureRead(0,1,65),Error);
    CHECK_THROWS_AS(client.captureStatus(),Error);
    Bytes event{protocol::core_wire::kVersion,1,3,0,0,0,1,0,0,0,2};
    const auto done=std::get<CaptureDone>(client.event({protocol::defs::msg::kCoreEvent,event}));
    CHECK(done.recorded==3);CHECK(done.irregular==true);
    event[1]=2;CHECK_THROWS_AS(client.event({protocol::defs::msg::kCoreEvent,event}),Error);
    event[1]=1;event.push_back(0);CHECK_THROWS_AS(client.event({protocol::defs::msg::kCoreEvent,event}),Error);
    CaptureTrigger bad;bad.kind=4;const std::array<Ref,1> refs{{{32,0,256}}};
    CHECK_THROWS_AS(client.captureConfig(0,1,10,0,bad,refs),Error);
    CHECK_THROWS_AS(client.captureConfig(0,1,10,10,{},refs),Error);
}

TEST_CASE("testgen SDK encodes requests and rejects malformed status and events")
{
    auto status=[] {
        Bytes b(48); protocol::wire::Writer w(b.data(),b.size());
        w.appendU8(3); w.appendU8(2); w.appendU8(1); // loop 3, done/completed
        w.appendU32Le(42); w.appendU32Le(2000); w.appendU32Le(1); w.appendU32Le(protocol::defs::f32Bits(.1F));
        w.appendU8(32); w.appendU8(0); w.appendU16Le(514); w.appendU8(4);
        for (float x : {0.F,.1F,.5F,3.F}) { w.appendU32Le(protocol::defs::f32Bits(x)); }
        w.appendU32Le(2000); w.appendU32Le(1); return b;
    };
    FakeDevice device([&](Socket &socket) {
        const auto start=readFrame(socket);
        if (start.size()!=34 || start[2]!=7 || start[3]!=1 || start[4]!=3 || start[9]!=4) {
            throw std::runtime_error("wrong START encoding");
        }
        answer(socket,start,Bytes{42,0,0,0});
        answer(socket,readFrame(socket),status());
        answer(socket,readFrame(socket)); // STOP
        auto malformed=status(); malformed.push_back(0);
        answer(socket,readFrame(socket),malformed);
        malformed=status(); malformed[1]=9; answer(socket,readFrame(socket),malformed);
        answer(socket,readFrame(socket),Bytes{1}); // truncated START reply
    });
    Session session(device.endpoint(),testOptions()); Client client(session);
    TestgenConfig c; c.loop=3; c.target={32,0,514}; c.waveform=4;
    c.amplitude=.1F; c.frequency_start=.5F; c.frequency_end=3; c.duration_ms=2000;
    CHECK(client.testgenStart(c).run==42);
    const auto s=client.testgenStatus(3); CHECK(s.state==TestgenState::Done); CHECK(s.reason==TestgenReason::Completed);
    CHECK(s.waveform==4); CHECK(s.target.item==514);
    CHECK(client.testgenStop(3).ok==true);
    CHECK_THROWS_AS(client.testgenStatus(3),Error); CHECK_THROWS_AS(client.testgenStatus(3),Error);
    CHECK_THROWS_AS(client.testgenStart(c),Error);
    Bytes event{protocol::core_wire::kVersion,2,3,42,0,0,0,2};
    CHECK(std::get<TestgenDone>(client.event({protocol::defs::msg::kCoreEvent,event})).reason==TestgenReason::Stopped);
    event[7]=0; CHECK_THROWS_AS(client.event({protocol::defs::msg::kCoreEvent,event}),Error);
    event[7]=3; event.push_back(0); CHECK_THROWS_AS(client.event({protocol::defs::msg::kCoreEvent,event}),Error);
    CHECK(parseTestgenWaveform("chirp_log")==5); CHECK_THROWS_AS(parseTestgenWaveform("invalid"),Error);
}


TEST_CASE("SET_NAME owns valid UTF-8 bytes and reports uncertain malformed mutation replies")
{
    FakeDevice device([](Socket &socket) {
        const auto req=readFrame(socket);
        if (req.size()!=7 || req[2]!=1 || req[3]!=10 || req[4]!=2 || req[5]!=0xC3 || req[6]!=0xA9) {
            throw std::runtime_error("bad SET_NAME encoding");
        }
        answer(socket,req,{});
        answer(socket,readFrame(socket),{42}); // a success with an impossible body
    });
    Session session(device.endpoint(),testOptions()); Client client(session);
    try {client.setName(std::string(17,'a')); FAIL("accepted oversized name");}
    catch(const Error &e) {CHECK(e.kind==ErrorKind::Usage);CHECK_FALSE(e.outcome_unknown);}
    CHECK(client.setName("\xC3\xA9").ok);
    try {client.setName(""); FAIL("accepted malformed reply");}
    catch(const Error &e) {CHECK(e.kind==ErrorKind::Protocol);CHECK(e.outcome_unknown);CHECK(e.family==1);CHECK(e.op==10);}
}

TEST_CASE("GET_INFO requires complete identity, trial time and image identity, and validates name bytes")
{
    auto info=[] {
        Bytes b(128); protocol::wire::Writer w(b.data(),b.size());
        w.appendU8(protocol::core_wire::kVersion);
        protocol::core_wire::string(w,"test");protocol::core_wire::string(w,"id");
        w.appendU32Le(1);w.appendU32Le(0);w.appendU16Le(1024);
        w.appendU8(0);w.appendU8(8);w.appendU8(0);
        protocol::writeDeviceId(w, {2,4,6,8,10,12});
        (void)protocol::writeDeviceName(w,"robot");w.appendU32Le(29500);
        protocol::writePlatformIdentity(w, {1,2,1,123,1});
        (void)protocol::writeImageIdentity(w,"esp32s3",protocol::kClosedGroupMask&~1U);b.resize(w.size());return b;
    };
    FakeDevice device([&](Socket &socket) {
        auto good=info();answer(socket,readFrame(socket),good);
        auto b=good;b.pop_back();answer(socket,readFrame(socket),b);
        b=good;b[b.size()-23]=0;answer(socket,readFrame(socket),b);
        b=good;b.push_back(0);answer(socket,readFrame(socket),b);
        b=good;b.resize(b.size()-13);answer(socket,readFrame(socket),b);
        b=good;b.resize(b.size()-25);answer(socket,readFrame(socket),b);
        b=good;b.back()=4;answer(socket,readFrame(socket),b);          // a pin group the protocol does not name
        b=good;b[b.size()-5]=' ';answer(socket,readFrame(socket),b);   // not an image name
        b=good;b[b.size()-9]=17;answer(socket,readFrame(socket),b);    // longer than 16 bytes
    });
    Session session(device.endpoint(),testOptions());Client client(session);
    const auto result=client.info();
    CHECK(hex(result.device_id)=="020406080a0c");CHECK(result.name=="robot");CHECK(result.link_trial_ms==29500);
    CHECK(result.image=="esp32s3");CHECK(result.closed_groups==hwcaps::pin_group::kPsram);
    for(int i=0;i<8;++i) {CHECK_THROWS_AS(client.info(),Error);}
}

TEST_CASE("resolveTcpEndpoint keeps numeric addresses, resolves names and refuses malformed endpoints")
{
    CHECK(drivelink::resolveTcpEndpoint("tcp://127.0.0.1:47620") == "tcp://127.0.0.1:47620");
    CHECK(drivelink::resolveTcpEndpoint("tcp://[::1]:9") == "tcp://::1:9");
    const auto local = drivelink::resolveTcpEndpoint("tcp://localhost:47620");
    CHECK((local == "tcp://127.0.0.1:47620" || local == "tcp://::1:47620"));
    for (const char *bad : {"127.0.0.1:1", "tcp://:1", "tcp://host", "tcp://host:0", "tcp://host:70000", "tcp://host:1x"})
    {
        INFO(bad);
        try
        {
            (void)drivelink::resolveTcpEndpoint(bad);
            CHECK(false);
        }
        catch (const drivelink::Error &e)
        {
            CHECK(e.kind == drivelink::ErrorKind::Usage);
        }
    }
    try
    {
        (void)drivelink::resolveTcpEndpoint("tcp://name.invalid:1");
        CHECK(false);
    }
    catch (const drivelink::Error &e)
    {
        CHECK(e.kind == drivelink::ErrorKind::Connection);
    }
}
