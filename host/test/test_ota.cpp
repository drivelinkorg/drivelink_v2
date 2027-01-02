#include "doctest.h"
#include "peer.hpp"
#include "test_options.hpp"
#include "drivelink/agent.hpp"
#include "drivelink/client.hpp"
#include "drivelink/ota.hpp"
#include "drivelink/protocol/framing.hpp"
#include "drivelink/protocol/core_codec.hpp"
#include "drivelink/protocol/diag_codec.hpp"
#include "drivelink/protocol/gen/diag_codes.hpp"
#include "core/core.hpp"
#include "core/command_service.hpp"
#include "core/persistence.hpp"
#include "core_os/native_ota.hpp"
#include "mod_mock/modules.hpp"
#include "drivelink/hwcaps/gen/boards.hpp"
#include "../../protocol/test/ota_fixture.hpp"
#include <asio.hpp>
#include <atomic>
#include <future>
#include <memory>
#include <thread>

static_assert(kOtaFixtureHwcapsHash==drivelink::hwcaps::kBoardEsp32s3DevkitHash,
              "protocol/test/ota_fixture.hpp: the fixture's hwcaps hash must be the S3 devkit's");

namespace {
using namespace drivelink;
namespace p=drivelink::protocol;
using drivelink_test::readFrame;
using drivelink_test::Socket;
void send(Socket &s,const Bytes &payload) { drivelink_test::sendFrame(s,p::defs::msg::kCoreResponse,payload); }
void answer(Socket &s,const Bytes &req,uint32_t offset) {
    Bytes body;for (unsigned i=0;i<4;++i) { body.push_back(static_cast<uint8_t>(offset>>(8*i))); }
    drivelink_test::answer(s,req,body);
}
// The script ends when the SDK closes the connection.
struct Device : drivelink_test::Peer {
    using drivelink_test::Peer::Peer;
    ~Device() { joinClosed(); }
};
// A core whose replies `change` may alter; it returns false to drop one.
using ChangeReply=std::function<bool(const Bytes &request,Bytes &reply)>;
// `diag` is the only entry of its diagnostics, if any.
void serveCommands(Socket &s,core::Core &core,const core::DeviceInfo &info,const ChangeReply &change,
                   const std::optional<p::defs::diag::Code> &diag={}) {
    core::CommandService commands(core,info);std::array<uint8_t,1024> response{};
    for (;;) {
        const auto [type,req]=drivelink_test::readPacket(s);
        if (type==p::defs::msg::kDiagQuery) {
            Bytes entries{p::diag_wire::kVersion,req[1],req[2],0,uint8_t(diag?1:0),255,uint8_t(diag?1:0)};
            if (diag) {
                for (const auto b:{static_cast<uint8_t>(diag->source),uint8_t{255},uint8_t(diag->code),uint8_t(diag->code>>8),DiagEntry::kOccurred,
                                   uint8_t{1},uint8_t{0},uint8_t{0},uint8_t{0}}) { entries.push_back(b); }
            }
            drivelink_test::sendFrame(s,p::defs::msg::kDiagQueryResponse,entries);continue;
        }
        const auto n=commands.handle(req,response);
        Bytes reply(response.begin(),response.begin()+n);
        if (change(req,reply)) { send(s,reply); }
    }
}
bool unchanged(const Bytes &,Bytes &) { return true; }
// The same on an ordinary core, after `prepare`; `board` is the core's own when set.
void serveCore(Socket &s,const ChangeReply &change,const std::function<void(core::Core &)> &prepare={},
               const core::DeviceInfo &info={"native","native",1024,false,4},const hwcaps::Board *board=nullptr) {
    core_os::KvStore store;core::CoreConfig config;if (board) { config.board=board; }
    core::Core core(config);REQUIRE(core.init(mod_mock::kTypes).ok());
    REQUIRE(core.boot(core::prepareBoot(store,board?*board:hwcaps::kBoardEsp32s3Devkit)).ok());
    if (prepare) { prepare(core); }
    serveCommands(s,core,info,change);
}
// Runs `image` in the other slot, awaiting CONFIRM.
void bootCandidate(core::Core &core,const OtaImage &image) {
    auto &ota=core.ota().platform();
    REQUIRE(ota.begin(static_cast<uint32_t>(image.bytes.size()))==0);REQUIRE(ota.write(image.bytes)==0);
    REQUIRE(ota.finish()==0);REQUIRE(ota.select()==0);
    core_os::native::rebootOta(ota);REQUIRE(core.ota().refresh().ok());
}
bool isOta(const Bytes &request,p::defs::OtaOp op) { return request[2]==9 && request[3]==static_cast<uint8_t>(op); }
ChangeReply countConfirms(std::atomic<int> &confirms) {
    return [&confirms](const Bytes &request,Bytes &) { if (isOta(request,p::defs::OtaOp::Confirm)) { ++confirms; } return true; };
}
// The confirm is held back for `hold`, until the user allows it.
void checkHeldBack(const std::string &endpoint,const OtaImage &image,OtaHold hold,const std::atomic<int> &confirms) {
    Session session(endpoint,testOptions());Client client(session);
    const OtaCandidate candidate{image.elf_sha256,0,image.platform};
    const auto held=confirmOtaCandidate(client,candidate,true);
    CHECK(held.verdict==OtaBoot::HeldBack);REQUIRE_FALSE(held.holds.empty());CHECK(held.holds.front()==hold);
    CHECK_FALSE(held.confirmed);CHECK(confirms==0);
    const auto allowed=confirmOtaCandidate(client,candidate,true,{},true);
    CHECK(allowed.verdict==OtaBoot::Confirmed);CHECK(allowed.confirmed);CHECK(confirms==1);
    session.close();
}
Bytes body(uint32_t offset) {
    Bytes bytes(7);p::wire::Writer w(bytes.data(),bytes.size());w.appendU32Le(offset);w.appendU16Le(1);w.appendU8(42);return bytes;
}
}
TEST_CASE("OTA writes actually pipeline and correlate reversed and unrelated replies") {
    Device device([](Socket &s) {
        std::array<Bytes,4> requests;for (auto &r:requests) { r=readFrame(s); }
        auto wrong=requests[0];wrong[2]=1;answer(s,wrong,99); // same seq, other family ignored
        for (size_t i=4;i>0;--i) { answer(s,requests[i-1],static_cast<uint32_t>(i)); }
    });
    Session session(device.endpoint(),testOptions());std::array<Bytes,4> bodies{body(0),body(1),body(2),body(3)};
    const auto replies=session.otaWriteBatch(bodies);REQUIRE(replies.size()==4);
    for (size_t i=0;i<4;++i) { CHECK(replies[i].result==0);CHECK(replies[i].body==Bytes{static_cast<uint8_t>(i+1),0,0,0}); }
}
TEST_CASE("OTA missing replies retire IDs and stale replies cannot complete later batches") {
    Device device([](Socket &s) {
        const auto first=readFrame(s);const auto second=readFrame(s);answer(s,second,2);
        std::this_thread::sleep_for(std::chrono::milliseconds(220));
        const auto fresh=readFrame(s);CHECK(fresh[1]!=first[1]);CHECK(fresh[1]!=second[1]);
        answer(s,first,99);answer(s,fresh,3);
    });
    SessionOptions options=testOptions();options.timeout=std::chrono::milliseconds(150);options.read_retries=0;
    Session session(device.endpoint(),options);std::array<Bytes,2> bodies{body(0),body(1)};
    CHECK_THROWS_AS(session.otaWriteBatch(bodies),Error);
    const std::array<Bytes,1> fresh{body(2)};const auto replies=session.otaWriteBatch(fresh);
    CHECK(replies[0].body==Bytes{3,0,0,0});
}
TEST_CASE("OTA matching malformed response and explicit close wake all waiters") {
    SUBCASE("malformed") {
        Device device([](Socket &s) {const auto r=readFrame(s);send(s,{7,r[1],9,2,0,0});});
        Session session(device.endpoint(),testOptions());const std::array<Bytes,1> bodies{body(0)};
        try { session.otaWriteBatch(bodies);FAIL("accepted wrong version"); }catch (const Error &e) { CHECK(e.kind==ErrorKind::Protocol); }
    }
    SUBCASE("close") {
        std::promise<void> received;auto ready=received.get_future();
        Device device([&](Socket &s) {readFrame(s);received.set_value();std::this_thread::sleep_for(std::chrono::milliseconds(100));});
        Session session(device.endpoint(),testOptions());auto pending=std::async(std::launch::async,[&] {
            try { const std::array<Bytes,1> bodies{body(0)};session.otaWriteBatch(bodies);return false; }
            catch (const Error &e) { return e.kind==ErrorKind::Connection; }
        });
        ready.wait();session.close();CHECK(pending.get());
    }
}
TEST_CASE("OTA status parser rejects invalid states limits and truncated payloads") {
    Device device([](Socket &s) {
        for (unsigned mode=0;mode<5;++mode) {
            const auto req=readFrame(s);Bytes out{p::core_wire::kVersion,req[1],9,6,0,0};Bytes b(89);
            p::wire::Writer w(b.data(),b.size());
            w.appendU8(mode==1?9:0);w.appendU8(0);w.appendU8(0);w.appendU8(mode==2?2:0);
            w.appendU32Le(0);w.appendU32Le(0);w.appendU32Le(p::kOtaSlotBytes);w.appendU16Le(512);w.appendU8(mode==3?5:4);
            if (mode==4) { b.pop_back(); }out.insert(out.end(),b.begin(),b.end());send(s,out);
        }
    });
    Session session(device.endpoint(),testOptions());Client client(session);CHECK(client.otaStatus().state==0);
    for (unsigned i=0;i<4;++i) { CHECK_THROWS_AS(client.otaStatus(),Error); }
}
TEST_CASE("OTA status accepts an idle device without an update slot and upload refuses it") {
    // multi_controller/D-121: Idle with capacity 0 means unsupported; capacity 0 while busy is malformed.
    Device device([](Socket &s) {
        for (unsigned mode=0;mode<4;++mode) {
            const auto req=readFrame(s);Bytes out{p::core_wire::kVersion,req[1],9,6,0,0};Bytes b(89);
            p::wire::Writer w(b.data(),b.size());
            w.appendU8(mode==1?1:0);w.appendU8(0);w.appendU8(0);w.appendU8(mode==2?1:0);
            w.appendU32Le(mode==1?4:0);w.appendU32Le(0);w.appendU32Le(0);w.appendU16Le(512);w.appendU8(4);
            out.insert(out.end(),b.begin(),b.end());send(s,out);
        }
    });
    Session session(device.endpoint(),testOptions());Client client(session);
    const auto status=client.otaStatus();CHECK(status.state==0);CHECK(status.capacity==0);
    CHECK_THROWS_AS(client.otaStatus(),Error); // Receiving
    CHECK_THROWS_AS(client.otaStatus(),Error); // pending confirmation
    CHECK(client.otaStatus().capacity==0);
}
TEST_CASE("SDK reconciles applied BEGIN WRITE and FINISH after lost replies") {
    Device device([](Socket &s) {
        core_os::KvStore store;core::Core core({});REQUIRE(core.init(mod_mock::kTypes).ok());REQUIRE(core.boot(core::prepareBoot(store, drivelink::hwcaps::kBoardEsp32s3Devkit)).ok());
        core::CommandService commands(core,{"native","native",1024,false,4});
        std::array<bool,7> dropped{};std::array<uint8_t,1024> response{};
        for (;;) {
            const auto req=readFrame(s);const auto n=commands.handle(req,response);
            if (req[2]==9 && (req[3]==1 || req[3]==2 || req[3]==3) && !dropped[req[3]]) { dropped[req[3]]=true;continue; }
            send(s,Bytes(response.begin(),response.begin()+n));
        }
    });
    SessionOptions options=testOptions();options.timeout=std::chrono::milliseconds(150);options.read_retries=0;
    Session session(device.endpoint(),options);Client client(session);const auto image=otaFixture();
    CHECK(client.otaUpload(image).state==2);CHECK(client.otaStatus().offset==image.size());
    CHECK(client.otaAbort().ok==true);CHECK(client.otaStatus().state==0);
}
namespace {
// An ordinary core that counts the ABORTs it is sent; `change` as ChangeReply.
struct CoreDevice {
    std::atomic<int> aborts{0};
    Device device;
    explicit CoreDevice(std::function<bool(core::Core &,const Bytes &,Bytes &)> change) : device([this,change](Socket &s) {
        core::Core *core=nullptr;
        serveCore(s,[&](const Bytes &req,Bytes &reply) {
            if (isOta(req,p::defs::OtaOp::Abort)) { ++aborts; }
            return change(*core,req,reply);
        },[&](core::Core &c) { core=&c; });
    }) {}
};
// An upload whose replies `change` alters still ends Ready, without an ABORT.
void checkUploadPrepares(const ChangeReply &change) {
    CoreDevice peer([&](core::Core &,const Bytes &req,Bytes &reply) { return change(req,reply); });
    Session session(peer.device.endpoint(),testOptions());Client client(session);
    CHECK(client.otaUpload(otaFixture()).state==2);
    CHECK(peer.aborts==0);CHECK(client.otaStatus().state==2);
}
// The DeviceError message of an upload, when `interfere` runs right after the
// preflight STATUS and BEGIN is then refused; no ABORT may follow.
struct Refused { std::string message;uint8_t detail=0;OtaStatus left; };
Refused refusedUpload(const std::function<void(core::Core &)> &interfere,const std::function<void(Client &)> &after={}) {
    bool started=false;
    CoreDevice peer([&](core::Core &core,const Bytes &req,Bytes &) {
        if (isOta(req,p::defs::OtaOp::Status) && !started) { started=true;interfere(core); }
        return true;
    });
    Session session(peer.device.endpoint(),testOptions());Client client(session);Refused result;
    try { client.otaUpload(otaFixture());FAIL("accepted a refused BEGIN"); }
    catch (const DeviceError &e) { CHECK(e.op==1);result.message=e.what();result.detail=e.detail; }
    CHECK(peer.aborts==0);result.left=client.otaStatus();
    if (after) { after(client); }
    return result;
}
}
TEST_CASE("SDK reconciles applied BEGIN and FINISH after malformed replies") {
    checkUploadPrepares([](const Bytes &req,Bytes &reply) {
        if (isOta(req,p::defs::OtaOp::Begin) || isOta(req,p::defs::OtaOp::Finish)) { reply.push_back(0); }
        return true;
    });
}
TEST_CASE("SDK keeps a prepared image when the STATUS after FINISH is unusable") {
    bool finished=false;
    checkUploadPrepares([&](const Bytes &req,Bytes &reply) {
        if (isOta(req,p::defs::OtaOp::Finish)) { finished=true; }
        else if (finished && isOta(req,p::defs::OtaOp::Status)) { finished=false;reply.push_back(0); }
        return true;
    });
}
TEST_CASE("SDK leaves the device alone when STATUS cannot be read after a failure") {
    std::atomic<bool> unreadable{false};
    CoreDevice peer([&](core::Core &,const Bytes &req,Bytes &reply) {
        if (isOta(req,p::defs::OtaOp::Begin)) { unreadable=true;reply.push_back(0); }
        else if (unreadable && isOta(req,p::defs::OtaOp::Status)) { reply.push_back(0); }
        return true;
    });
    Session session(peer.device.endpoint(),testOptions());Client client(session);
    try { client.otaUpload(otaFixture());FAIL("accepted an unreadable STATUS"); }
    catch (const Error &e) {
        CHECK(e.outcome_unknown);CHECK(std::string(e.what()).find("use ota-abort")!=std::string::npos);
    }
    unreadable=false;
    CHECK(client.otaStatus().state==1);CHECK(peer.aborts==0);
}
TEST_CASE("SDK names the recovery when BEGIN fails before the device stores the upload") {
    const auto failed=refusedUpload(
        // The boot info read inside BEGIN fails.
        [](core::Core &core) { core_os::native::failOtaOperation(core.ota().platform(),"info"); },
        [](Client &client) { CHECK(client.otaAbort().ok);CHECK(client.otaStatus().state==0); });
    CHECK(failed.message.find("use ota-abort")!=std::string::npos);
    CHECK(failed.message.find("another update")==std::string::npos);
    CHECK(failed.left.state==3);
}
TEST_CASE("SDK never aborts another client's upload") {
    const auto other=otaFixture(4096,3);
    const auto refused=refusedUpload([&](core::Core &core) {
        CHECK(core.ota().begin(static_cast<uint32_t>(other.size()),p::sha256(other)).ok());
    });
    CHECK(refused.detail==static_cast<uint8_t>(p::defs::Detail::OtaActive));
    CHECK(refused.message.find("another update")!=std::string::npos);
    CHECK(refused.left.state==1);CHECK(refused.left.sha256==p::sha256(other));
}
namespace {
// Alters the reply to the first WRITE of an upload, which the device has applied.
ChangeReply changeFirstWrite(const std::function<void(const Bytes &,Bytes &)> &change) {
    return [change,done=false](const Bytes &req,Bytes &reply) mutable {
        if (isOta(req,p::defs::OtaOp::Write) && !done) { done=true;change(req,reply); }
        return true;
    };
}
Bytes refusedWrite(const Bytes &req,p::defs::Result result,p::defs::Detail detail) {
    return {p::core_wire::kVersion,req[1],req[2],req[3],static_cast<uint8_t>(result),static_cast<uint8_t>(detail)};
}
Bytes wrongOffset(const Bytes &req,uint32_t expected) {
    auto reply=refusedWrite(req,p::defs::Result::InvalidArgument,p::defs::Detail::OtaOffset);
    for (unsigned i=0;i<4;++i) { reply.push_back(static_cast<uint8_t>(expected>>(8*i))); }
    return reply;
}
// The message of an upload that must fail with `kind`.
std::string failedUpload(Client &client,ErrorKind kind,uint8_t window=4) {
    try { client.otaUpload(otaFixture(),window);FAIL("accepted the upload"); }
    catch (const Error &e) { CHECK(e.kind==kind);return e.what(); }
    return {};
}
}
TEST_CASE("SDK refuses a wrong window and a device that already holds an update") {
    CoreDevice peer([](core::Core &,const Bytes &,Bytes &) { return true; });
    Session session(peer.device.endpoint(),testOptions());Client client(session);
    for (const uint8_t window:{uint8_t{0},uint8_t{p::kOtaWindow+1}}) {
        CHECK(failedUpload(client,ErrorKind::Usage,window)=="invalid OTA image/window");
    }
    CHECK(client.otaUpload(otaFixture()).state==2);
    CHECK(failedUpload(client,ErrorKind::Rejected)=="OTA is not ready; inspect ota-status and confirm or abort explicitly");
    CHECK(peer.aborts==0);CHECK(client.otaStatus().state==2);
}
TEST_CASE("SDK asks STATUS where to go on when a WRITE is busy or names another offset") {
    checkUploadPrepares(changeFirstWrite([](const Bytes &req,Bytes &reply) {
        reply=refusedWrite(req,p::defs::Result::Busy,p::defs::Detail::StagingBusy);
    }));
    checkUploadPrepares(changeFirstWrite([](const Bytes &req,Bytes &reply) { reply=wrongOffset(req,0); }));
}
TEST_CASE("SDK aborts its upload when a WRITE names an offset outside the batch") {
    const auto change=changeFirstWrite([](const Bytes &req,Bytes &reply) { reply=wrongOffset(req,UINT32_MAX); });
    CoreDevice peer([&](core::Core &,const Bytes &req,Bytes &reply) { return change(req,reply); });
    Session session(peer.device.endpoint(),testOptions());Client client(session);
    CHECK(failedUpload(client,ErrorKind::Protocol)=="malformed OTA response; update aborted");
    CHECK(peer.aborts==1);CHECK(client.otaStatus().state==0);
}
TEST_CASE("SDK stops when its upload is gone from the device") {
    bool gone=false;
    CoreDevice peer([&](core::Core &core,const Bytes &req,Bytes &reply) {
        if (isOta(req,p::defs::OtaOp::Write) && !gone) {
            gone=true;CHECK(core.ota().abort().ok());
            reply=refusedWrite(req,p::defs::Result::Busy,p::defs::Detail::StagingBusy);
        }
        return true;
    });
    Session session(peer.device.endpoint(),testOptions());Client client(session);
    CHECK(failedUpload(client,ErrorKind::Protocol,1)==
          "OTA state changed during upload; outcome uncertain; no update is staged");
    CHECK(peer.aborts==0);
}
namespace {
// The fields of a STATUS reply that a test alters.
constexpr size_t kStatusState=6,kStatusOffset=14,kStatusCapacity=18;
uint32_t field(const Bytes &reply,size_t at) { return p::wire::Reader(reply.data()+at,4).readU32Le(); }
void setField(Bytes &reply,size_t at,uint32_t value) { p::wire::Writer(reply.data()+at,4).appendU32Le(value); }
Bytes busyWrite(const Bytes &req) { return refusedWrite(req,p::defs::Result::Busy,p::defs::Detail::StagingBusy); }
}
TEST_CASE("SDK refuses an image that the device has no room for before BEGIN") {
    std::atomic<uint32_t> capacity{0};std::atomic<int> begins{0};
    CoreDevice peer([&](core::Core &,const Bytes &req,Bytes &reply) {
        if (isOta(req,p::defs::OtaOp::Begin)) { ++begins; }
        if (isOta(req,p::defs::OtaOp::Status)) { setField(reply,kStatusCapacity,capacity); }
        return true;
    });
    Session session(peer.device.endpoint(),testOptions());Client client(session);
    CHECK(failedUpload(client,ErrorKind::Rejected)=="device does not support OTA updates");
    capacity=static_cast<uint32_t>(otaFixture().size()-1);
    CHECK(failedUpload(client,ErrorKind::Usage)=="image exceeds device OTA capacity");
    CHECK(begins==0);CHECK(peer.aborts==0);
}
TEST_CASE("SDK sends the rest of a batch again that the device took in part") {
    bool busy=false;
    CoreDevice peer([&](core::Core &,const Bytes &req,Bytes &reply) {
        // The first batch of four ends busy, and STATUS shows only its first chunk.
        if (isOta(req,p::defs::OtaOp::Write) && !busy) { busy=true;reply=busyWrite(req); }
        else if (busy && isOta(req,p::defs::OtaOp::Status) && field(reply,kStatusOffset)==4*p::kOtaChunkBytes) {
            setField(reply,kStatusOffset,p::kOtaChunkBytes);
        }
        return true;
    });
    Session session(peer.device.endpoint(),testOptions());Client client(session);
    std::vector<OtaProgress> seen;
    const auto status=client.otaUpload(otaFixture(),4,[&](const OtaProgress &now) { seen.push_back(now);return true; });
    CHECK(status.state==2);CHECK(peer.aborts==0);
    REQUIRE(seen.size()>=3);
    CHECK(seen[0].offset==0);CHECK(seen[0].retries==0);
    CHECK(seen[1].offset==p::kOtaChunkBytes);CHECK(seen[1].retries==3);
    CHECK(seen[2].offset==5*p::kOtaChunkBytes);CHECK(seen.back().retries==3);
}
TEST_CASE("SDK gives up when the upload makes no progress") {
    std::atomic<int> writes{0};
    CoreDevice peer([&](core::Core &,const Bytes &req,Bytes &reply) {
        if (isOta(req,p::defs::OtaOp::Write)) { ++writes;reply=busyWrite(req); }
        else if (writes>0 && isOta(req,p::defs::OtaOp::Status)) { setField(reply,kStatusOffset,0); }
        return true;
    });
    Session session(peer.device.endpoint(),testOptions());Client client(session);
    CHECK(failedUpload(client,ErrorKind::Timeout,1)=="OTA upload made no progress; update aborted");
    CHECK(writes==6);CHECK(peer.aborts==1);
}
TEST_CASE("SDK counts the attempts without progress anew after each step") {
    int stalled=0;uint32_t shown=0;bool writing=false;
    checkUploadPrepares([&](const Bytes &req,Bytes &reply) {
        if (isOta(req,p::defs::OtaOp::Write)) { writing=true;reply=busyWrite(req); }
        else if (writing && isOta(req,p::defs::OtaOp::Status) && reply[kStatusState]==1) {
            // Five attempts without progress are allowed before each batch counts.
            if (stalled++<5) { setField(reply,kStatusOffset,shown); }
            else { stalled=0;shown=field(reply,kStatusOffset); }
        }
        return true;
    });
}
TEST_CASE("SDK aborts its upload when a FINISH without a usable reply was not applied") {
    bool finished=false;
    CoreDevice peer([&](core::Core &,const Bytes &req,Bytes &reply) {
        if (isOta(req,p::defs::OtaOp::Finish)) { finished=true;reply.push_back(0); }
        else if (isOta(req,p::defs::OtaOp::Abort)) { finished=false; }
        else if (finished && isOta(req,p::defs::OtaOp::Status)) { reply[kStatusState]=1; }
        return true;
    });
    Session session(peer.device.endpoint(),testOptions());Client client(session);
    try { client.otaUpload(otaFixture());FAIL("accepted a FINISH that was not applied"); }
    catch (const Error &e) {
        CHECK(e.kind==ErrorKind::Protocol);CHECK(e.op==3);CHECK(e.outcome_unknown);
        CHECK(std::string(e.what())=="malformed OTA response; update aborted");
    }
    CHECK(peer.aborts==1);CHECK(client.otaStatus().state==0);
}
TEST_CASE("SDK cancellation attempts ABORT and clears update state") {
    Device device([](Socket &s) { serveCore(s,unchanged,{},{}); });
    Session session(device.endpoint(),testOptions());Client client(session);const auto image=otaFixture();
    CHECK_THROWS_AS(client.otaUpload(image,1,[](const OtaProgress &){return false;}),Error);
    CHECK(client.otaStatus().state==0);
}
TEST_CASE("SDK OTA cleanup preserves DeviceError context and dynamic type") {
    Device device([](Socket &s) {
        serveCore(s,[](const Bytes &req,Bytes &reply) {
            // Refused in the reply, yet Receiving in STATUS: this upload's to abort.
            if(isOta(req,p::defs::OtaOp::Begin)) { reply={p::core_wire::kVersion,req[1],9,1,1,10}; }
            return true;
        });
    });
    Session session(device.endpoint(),testOptions());Client client(session);
    try { client.otaUpload(otaFixture());FAIL("accepted BEGIN refusal"); }
    catch(const DeviceError &e) {
        CHECK(e.kind==ErrorKind::Rejected);CHECK(e.result==1);CHECK(e.detail==10);
        CHECK(e.family==9);CHECK(e.op==1);CHECK(e.has_request_context);CHECK_FALSE(e.outcome_unknown);
        CHECK(std::string(e.what()).find("update aborted")!=std::string::npos);
    }
}
TEST_CASE("SDK OTA failed reconciliation retains the lost mutation's uncertainty") {
    Device device([](Socket &s) {
        bool dropped=false;
        serveCore(s,[&](const Bytes &req,Bytes &) {
            if(isOta(req,p::defs::OtaOp::Begin)) { dropped=true;return false; }
            if(dropped && isOta(req,p::defs::OtaOp::Status)) { throw asio::system_error(asio::error::eof); } // hang up
            return true;
        });
    });
    SessionOptions options=testOptions();options.timeout=std::chrono::milliseconds(60);options.read_retries=0;
    Session session(device.endpoint(),options);Client client(session);
    try { client.otaUpload(otaFixture());FAIL("accepted missing reconciliation"); }
    catch(const Error &e) {
        CHECK(e.kind==ErrorKind::Connection);CHECK(e.family==9);CHECK(e.op==6);CHECK(e.outcome_unknown);
        CHECK(std::string(e.what()).find("cleanup uncertain")!=std::string::npos);
    }
}
TEST_CASE("SDK pipelined OTA malformed WRITE bodies retain mutation context") {
    Device device([](Socket &s) {
        core_os::KvStore store;core::Core core({});REQUIRE(core.init(mod_mock::kTypes).ok());REQUIRE(core.boot(core::prepareBoot(store, drivelink::hwcaps::kBoardEsp32s3Devkit)).ok());
        core::CommandService commands(core,{});std::array<uint8_t,1024> response{};
        bool malformed=false;
        for (;;) {
            const auto req=readFrame(s);const auto n=commands.handle(req,response);
            if(req[2]==9 && req[3]==2 && !malformed) {
                malformed=true;send(s,{p::core_wire::kVersion,req[1],9,2,0,0,0});
            } else { send(s,Bytes(response.begin(),response.begin()+n)); }
        }
    });
    Session session(device.endpoint(),testOptions());Client client(session);
    try { client.otaUpload(otaFixture());FAIL("accepted malformed WRITE"); }
    catch(const Error &e) {
        CHECK(e.kind==ErrorKind::Protocol);CHECK(e.has_request_context);
        CHECK(e.family==9);CHECK(e.op==2);CHECK(e.outcome_unknown);
        CHECK(std::string(e.what()).find("update aborted")!=std::string::npos);
    }
}
TEST_CASE("SDK OTA honors reduced payload limits including batch acknowledgements") {
    Device device([](Socket &s) {
        core_os::KvStore store;core::Core core({});REQUIRE(core.init(mod_mock::kTypes).ok());REQUIRE(core.boot(core::prepareBoot(store, drivelink::hwcaps::kBoardEsp32s3Devkit)).ok());
        core::CommandService commands(core,{"native","native",512,false,4});std::array<uint8_t,1024> response{};
        for (;;) { const auto req=readFrame(s);CHECK(req.size()<=512);const auto n=commands.handle(req,response);send(s,Bytes(response.begin(),response.begin()+n)); }
    });
    Session session(device.endpoint(),testOptions());Client client(session);client.info();
    CHECK(client.otaStatus().chunk_bytes==502);
    const auto image=otaFixture();CHECK(client.otaUpload(image).state==2);client.otaAbort();
}
TEST_CASE("OTA image description reads the app descriptor and both digests") {
    auto bytes=otaFixture(4096,9);
    std::copy_n("1.2.3-rc",9,bytes.data()+48);std::copy_n("drivelink_v2",13,bytes.data()+80);
    std::copy_n(bytes.data()+48,32,bytes.data()+304);
    std::copy_n("12:00:00",9,bytes.data()+112);std::copy_n("Nov 17 2026",12,bytes.data()+128);
    sealOtaFixture(bytes,4096);
    const auto image=describeOtaImage(bytes);
    CHECK(image.version=="1.2.3-rc");CHECK(image.project=="drivelink_v2");
    CHECK(image.time=="12:00:00");CHECK(image.date=="Nov 17 2026");
    CHECK(image.elf_sha256[0]==9);CHECK(image.sha256==p::sha256(bytes));
    CHECK(image.buildId()==hex(image.elf_sha256).substr(0,16));CHECK(image.bytes==bytes);
    bytes.push_back(0);CHECK_THROWS_AS(describeOtaImage(bytes),Error);
}
TEST_CASE("OTA image description rejects an S3 format-1 app descriptor") {
    const auto bytes=otaFormat1Fixture();
    p::Sha256Digest elf{};
    REQUIRE(p::esp32s3ImageIdentity(bytes,elf));
    CHECK_THROWS_WITH_AS(describeOtaImage(bytes),
                        "expected a complete DriveLink application image with a format-2 app descriptor",Error);
}
TEST_CASE("OTA image check warns when the file's image name differs from the device's") {
    const auto image=describeOtaImage(otaFixture(4096,5,1,kOtaFixtureHwcapsHash,"esp32s3-r2-xip"));
    CHECK(image.image=="esp32s3-r2-xip");
    DeviceInfo info;
    CHECK(otaImageWarning(image,info).empty()); // an old device reports no image
    info.image="esp32s3-r2-xip";CHECK(otaImageWarning(image,info).empty());
    info.image="esp32s3-r8-xip";
    const auto warning=otaImageWarning(image,info);
    CHECK(warning.find("esp32s3-r2-xip")!=std::string::npos);CHECK(warning.find("esp32s3-r8-xip")!=std::string::npos);
}
namespace {
// `image`, uploaded while slot 0 ran, now runs in slot 1 and awaits CONFIRM.
struct TrialBoot { OtaCandidate candidate;DeviceInfo info;OtaStatus status; };
TrialBoot trialBoot(const OtaImage &image) {
    TrialBoot boot{{image.elf_sha256,0,image.platform},{},{}};
    boot.info.build_id=image.buildId();boot.info.platform=image.platform;
    boot.status.running_slot=1;boot.status.boot_slot=1;boot.status.pending_confirm=true;
    boot.status.elf_sha256=image.elf_sha256;
    return boot;
}
}
TEST_CASE("OTA boot classification confirms only the uploaded build in the new slot") {
    const auto image=describeOtaImage(otaFixture(4096,5));
    auto [candidate,info,s]=trialBoot(image);
    CHECK(classifyOtaBoot(candidate,info,s)==OtaBoot::Confirmable);
    s.pending_confirm=false;CHECK(classifyOtaBoot(candidate,info,s)==OtaBoot::Confirmed);
    CHECK(otaBootProblem(OtaBoot::Confirmed).empty());
    auto wrongBuild=info;wrongBuild.build_id="0000000000000000";
    CHECK(classifyOtaBoot(candidate,wrongBuild,s)==OtaBoot::Mismatch);
    auto wrongTable=info;wrongTable.platform.hwcaps_hash^=1;
    CHECK(classifyOtaBoot(candidate,wrongTable,s)==OtaBoot::Mismatch);
    auto other=s;other.elf_sha256[0]^=1;CHECK(classifyOtaBoot(candidate,info,other)==OtaBoot::Mismatch);
    auto split=s;split.boot_slot=0;CHECK(classifyOtaBoot(candidate,info,split)==OtaBoot::Mismatch);
    auto busy=s;busy.state=1;CHECK(classifyOtaBoot(candidate,info,busy)==OtaBoot::Mismatch);
    // The old slot runs with the prepared (or failed) image: REBOOT did not commit.
    OtaStatus old;old.running_slot=0;old.boot_slot=0;old.state=2;
    CHECK(classifyOtaBoot(candidate,info,old)==OtaBoot::NotCommitted);
    old.state=3;CHECK(classifyOtaBoot(candidate,info,old)==OtaBoot::NotCommitted);
    CHECK(otaBootProblem(OtaBoot::NotCommitted).find("commit did not complete")!=std::string::npos);
    // The old slot runs again, idle and confirmed: the bootloader rolled back.
    old.state=0;CHECK(classifyOtaBoot(candidate,info,old)==OtaBoot::RolledBack);
    CHECK(otaBootProblem(OtaBoot::RolledBack)=="running image/slot does not match uploaded candidate; not confirmed");
    old.pending_confirm=true;CHECK(classifyOtaBoot(candidate,info,old)==OtaBoot::Mismatch);
}
TEST_CASE("OTA reboot outcome: a lost reply is uncertain and a refusal throws") {
    // The peer answers GET_INFO, then refuses, ignores or garbles REBOOT.
    enum class Peer { Ignore, Refuse, Garble };
    for (const auto peer : {Peer::Ignore,Peer::Refuse,Peer::Garble}) {
        const bool refuse=peer==Peer::Refuse;
        Device device([peer,refuse](Socket &s) {
            core_os::KvStore store;core::Core core({});REQUIRE(core.init(mod_mock::kTypes).ok());REQUIRE(core.boot(core::prepareBoot(store, drivelink::hwcaps::kBoardEsp32s3Devkit)).ok());
            core::CommandService commands(core,{});std::array<uint8_t,1024> response{};
            for (;;) {
                const auto req=readFrame(s);
                if (req[2]==1 && req[3]==8) {
                    if (peer==Peer::Ignore) { continue; }
                    if (!refuse) { send(s,Bytes{p::core_wire::kVersion,req[1],req[2],req[3],0,0,0});continue; }
                    send(s,Bytes{p::core_wire::kVersion,req[1],req[2],req[3],
                                 uint8_t(p::defs::Result::Armed),uint8_t(p::defs::Detail::LockedWhileArmed)});continue;
                }
                const auto n=commands.handle(req,response);send(s,Bytes(response.begin(),response.begin()+n));
            }
        });
        SessionOptions options=testOptions();options.timeout=std::chrono::milliseconds(150);
        Session session(device.endpoint(),options);Client client(session);client.info();
        if (refuse) { CHECK_THROWS_AS(requestOtaReboot(client),DeviceError); }
        else { CHECK(requestOtaReboot(client)==OtaReboot::Uncertain); }
        session.close();
    }
}
namespace {
// Runs `first` on the first connection until the client closes it for the reboot, then
// `rebooted`, which accepts the later connections itself.
std::unique_ptr<Device> rebootingDevice(std::function<void(Socket &)> first,std::function<void(Device &)> rebooted) {
    auto self=std::make_shared<std::promise<Device *>>();
    auto device=std::make_unique<Device>([self,first=std::move(first),rebooted=std::move(rebooted)](Socket &s) {
        try { first(s); } catch (const asio::system_error &) {} // the client closed it
        rebooted(*self->get_future().get());
    });
    self->set_value(device.get());
    return device;
}
}
TEST_CASE("OTA update names the way back when the new image has another core version") {
    const auto device=rebootingDevice([](Socket &s) { serveCore(s,unchanged); },[](Device &rebooted) {
        Socket next(rebooted.io);rebooted.acceptor.accept(next);
        readFrame(next);send(next,{uint8_t(p::core_wire::kVersion+1),0,0xFF,0xFF,1,1});
        readFrame(next); // until the client closes
    });
    try { (void)otaUpdate(device->endpoint(),testOptions(),describeOtaImage(otaFixture(4096,5)),{});FAIL("confirmed an image it cannot read"); }
    catch (const Error &e) {
        CHECK(e.kind==ErrorKind::Protocol);CHECK(e.peer_version==p::core_wire::kVersion+1);
        const std::string what=e.what();CAPTURE(what);
        CHECK(what.find("incompatible core protocol v"+std::to_string(p::core_wire::kVersion+1))==0);
        CHECK(what.find("runs unconfirmed")!=std::string::npos);
    }
}
TEST_CASE("an update holds back its confirm for what it lost, and for nothing that was lost before") {
    using enum OtaHold;
    using Holds=std::vector<OtaHold>;
    const OtaHealth::Ids loops{{5,0},{5,1}},motor{{33,0}},imu{{48,0}};
    const auto with=[](OtaHealth health,OtaHealth::Ids running,const OtaHealth::Ids &more,OtaHealth::Ids failed={}) {
        running.insert(running.end(),more.begin(),more.end());
        health.listed=true;health.running_instances=static_cast<uint8_t>(running.size());
        health.running=std::move(running);health.failed=std::move(failed);return health;
    };
    const OtaHealth saved{false,true,false,4};
    const OtaHealth factory{false,false,false,2};
    CHECK(otaHolds(saved,saved).empty());
    CHECK(otaHolds(factory,factory).empty());
    CHECK(otaHolds(saved,{true,true,false,3})==Holds{LayoutInvalid});
    CHECK(otaHolds({true,true,false,3},{true,true,false,3}).empty());
    // A layout that the new image can't read: with the flag, without the report, and never loaded by a restart.
    CHECK(otaHolds(saved,{false,false,true,2})==Holds{ConfigLost});
    CHECK(otaHolds(saved,factory)==Holds{ConfigLost});
    CHECK(otaHolds(factory,{false,false,true,2})==Holds{ConfigLost});
    // A module that ran before, one that had failed before, and one fewer without a failure.
    const auto both=with(saved,loops,{{33,0},{48,0}});
    const auto imu_failed=with(saved,loops,motor,imu);
    CHECK(otaHolds(both,imu_failed)==Holds{ModuleFailed});
    CHECK(otaHolds(imu_failed,imu_failed).empty());
    CHECK(otaHolds(both,with(saved,loops,motor)).empty());
    // A layout that was saved without a restart also changes: a new module hides none that fails, and a removed one is no failure.
    CHECK(otaHolds(both,with(saved,loops,{{33,0},{33,1}},imu))==Holds{ModuleFailed});
    CHECK(otaHolds(imu_failed,with(saved,loops,{},imu)).empty());
    // An older device tells only how many ran.
    CHECK(otaHolds(saved,imu_failed)==Holds{ModuleFailed});
    CHECK(otaHolds({false,true,false,3},imu_failed).empty());
    for (const auto hold:{LayoutInvalid,ConfigLost,ModuleFailed}) {
        const auto problem=otaBootProblem(OtaBoot::HeldBack,{hold});CAPTURE(problem);
        CHECK(problem.starts_with(otaHoldReason(hold)));
        CHECK(problem.find("run ota-confirm to keep it or reboot to roll back")!=std::string::npos);
        CHECK_FALSE(otaHoldName(hold).empty());
    }
}
TEST_CASE("OTA confirmation holds back when the new image reports ConfigLoadFailed") {
    const auto image=describeOtaImage(otaFixture(4096,5));const auto build_id=image.buildId();
    std::atomic<int> confirms{0};
    Device device([&](Socket &s) {
        core_os::KvStore store;core::Core core({});REQUIRE(core.init(mod_mock::kTypes).ok());
        REQUIRE(core.boot(core::prepareBoot(store,drivelink::hwcaps::kBoardEsp32s3Devkit)).ok());
        bootCandidate(core,image);
        core::DeviceInfo info;info.build_id=build_id.c_str();
        serveCommands(s,core,info,countConfirms(confirms),p::defs::diag::codes::core::kConfigLoadFailed);
    });
    checkHeldBack(device.endpoint(),image,OtaHold::ConfigLost,confirms);
}
TEST_CASE("OTA confirmation sends nothing for an idle device that never ran the candidate") {
    std::atomic<int> confirms{0};
    Device device([&confirms](Socket &s) { serveCore(s,countConfirms(confirms)); });
    Session session(device.endpoint(),testOptions());Client client(session);
    const auto running=client.otaStatus();
    const auto image=describeOtaImage(otaFixture(4096,3));
    const auto result=confirmOtaCandidate(client,{image.elf_sha256,running.running_slot,image.platform},true);
    CHECK(result.verdict==OtaBoot::RolledBack);CHECK_FALSE(result.confirmed);CHECK(confirms==0);
    session.close();
}

TEST_CASE("OTA confirmation settles a malformed CONFIRM reply through STATUS") {
    const auto image=describeOtaImage(otaFixture(4096,5));const auto build_id=image.buildId();
    std::atomic<int> confirms{0};
    Device device([&](Socket &s) {
        core::DeviceInfo info;info.build_id=build_id.c_str();
        serveCore(s,[&](const Bytes &req,Bytes &reply) {
            if (isOta(req,p::defs::OtaOp::Confirm)) { ++confirms;reply.push_back(0); }
            return true;
        },[&](core::Core &core) { bootCandidate(core,image); },info);
    });
    Session session(device.endpoint(),testOptions());Client client(session);
    const auto result=confirmOtaCandidate(client,{image.elf_sha256,0,image.platform},true);
    CHECK(result.verdict==OtaBoot::Confirmed);CHECK(result.confirmed);CHECK(confirms==1);
}

TEST_CASE("OTA confirmation holds back automatic confirm when layout_invalid becomes set") {
    const auto image=describeOtaImage(otaFixture(4096,7));
    std::atomic<int> confirms{0};
    Device device([&confirms,&image](Socket &s) {
        core_os::KvStore store;
        std::array<core::persist::StoredInstance,2> layout{};
        layout[0].type_id=p::defs::kLoopTypeId;layout[0].instance=0;layout[0].loop=255;
        std::strcpy(layout[0].label,"control");layout[0].pairs={{1,1000},{2,1}};
        layout[1].type_id=0xFE;layout[1].instance=0;layout[1].loop=0;std::strcpy(layout[1].label,"missing");
        REQUIRE(core::persist::saveConfig(store,1,layout,{}).ok());

        core::Core core({});REQUIRE(core.init(mod_mock::kTypes).ok());
        REQUIRE(core.boot(core::prepareBoot(store,drivelink::hwcaps::kBoardEsp32s3Devkit)).ok());
        REQUIRE(core.layoutInvalid());
        bootCandidate(core,image);

        const std::string build_id=image.buildId();
        core::DeviceInfo dev_info;dev_info.build_id=build_id.c_str();
        serveCommands(s,core,dev_info,countConfirms(confirms));
    });
    checkHeldBack(device.endpoint(),image,OtaHold::LayoutInvalid,confirms);
}
namespace {
Bytes h723Fixture(size_t size=8192,uint8_t seed=11) {
    const auto &board=drivelink::hwcaps::kBoardWeactMiniStm32h723;
    return h723OtaFixture(static_cast<uint16_t>(board.id),board.hash,size,seed);
}
}
TEST_CASE("OTA accepts an STM32H723 image by its descriptor and uploads it to an H723 device") {
    namespace hw=drivelink::hwcaps;
    const auto image=describeOtaImage(h723Fixture());
    CHECK(image.platform.mcu_kind==static_cast<uint8_t>(hw::kBoardWeactMiniStm32h723.mcu->kind));
    CHECK(image.platform.board_id==static_cast<uint16_t>(hw::kBoardWeactMiniStm32h723.id));
    // Feedback 415: its loader programs the flash before the app starts; an S3 only switches slots.
    CHECK(otaInstallAllowance(image.platform)==std::chrono::seconds(60));
    CHECK(otaInstallAllowance(describeOtaImage(otaFixture()).platform)==std::chrono::seconds(0));
    CHECK(image.version=="0.3.2-h723");CHECK(image.project.empty());CHECK(image.elf_sha256[0]==11);
    // A second descriptor in the scanned prefix makes the image ambiguous.
    auto twice=h723Fixture();std::copy_n(twice.begin()+716,p::kAppDescriptorBytes,twice.begin()+2048);
    CHECK_THROWS_AS(describeOtaImage(twice),Error);
    Device device([](Socket &s) { serveCore(s,unchanged,{},{},&hw::kBoardWeactMiniStm32h723); });
    Session session(device.endpoint(),testOptions());Client client(session);client.info();
    // An ESP32-S3 build is refused before BEGIN; the H723 build uploads and finishes.
    CHECK_THROWS_AS(client.otaUpload(otaFixture()),Error);CHECK(client.otaStatus().state==0);
    const auto status=client.otaUpload(image.bytes);
    CHECK(status.state==2);CHECK(status.size==image.bytes.size());CHECK(status.sha256==image.sha256);
    client.otaAbort();CHECK(client.otaStatus().state==0);
    session.close();
}
namespace {
// The agent's answer to the Hello that opens a connection.
void answerHello(Socket &s,p::defs::Result result=p::defs::Result::Ok,p::defs::Detail detail=p::defs::Detail::None) {
    const auto hello=agent::decodeCommand(readFrame(s));REQUIRE(hello);
    agent::Response response{hello->seq,hello->op,static_cast<uint8_t>(result),static_cast<uint8_t>(detail),{}};
    if (result==p::defs::Result::Ok) { response.body=agent::encodeHelloAccepted({1,false,{}}); }
    drivelink_test::sendFrame(s,p::defs::msg::kAgentResponse,agent::encodeResponse(response));
}
// Updates an H723 with nothing but otaInstallAllowance() to wait for it. Through an
// agent, that refuses `offline` connections first, as it does while the loader installs.
OtaUpdateResult updateH723(const SessionOptions &options,int offline=0) {
    const auto &board=hwcaps::kBoardWeactMiniStm32h723;
    const bool through_agent=options.agent.has_value();
    const auto image=describeOtaImage(h723Fixture());const auto build_id=image.buildId();
    const auto device=rebootingDevice([&](Socket &s) {
        if (through_agent) { answerHello(s); }
        serveCore(s,unchanged,{},{"native","native",1024,false,4},&board);
    },[&](Device &rebooted) {
        for (int i=0;i<offline;++i) {
            Socket refused(rebooted.io);rebooted.acceptor.accept(refused);
            answerHello(refused,p::defs::Result::Busy,p::defs::Detail::DeviceOffline);
        }
        Socket next(rebooted.io);rebooted.acceptor.accept(next);
        if (through_agent) { answerHello(next); }
        serveCore(next,unchanged,[&](core::Core &core) { bootCandidate(core,image); },
                  {"native",build_id.c_str(),1024,false,4},&board);
    });
    OtaUpdateOptions update;update.reconnect_window=std::chrono::milliseconds(0);
    return otaUpdate(device->endpoint(),options,image,update);
}
}
// Feedback 415
TEST_CASE("OTA update waits for the loader of an H723, but not for an S3") {
    CHECK(updateH723(testOptions()).confirmed);
    Device s3([](Socket &s) { serveCore(s,unchanged); });
    OtaUpdateOptions update;update.reconnect_window=std::chrono::milliseconds(0);
    try { (void)otaUpdate(s3.endpoint(),testOptions(),describeOtaImage(otaFixture()),update);FAIL("waited for an S3"); }
    catch (const Error &e) { CHECK(e.kind==ErrorKind::Timeout); }
}
TEST_CASE("OTA update through an agent goes on while the agent has the device offline") {
    auto options=testOptions();options.agent=AgentHello{"token","robot"};
    CHECK(updateH723(options,2).confirmed);
}
TEST_CASE("OTA boot classification follows the H723 logical slot flip") {
    // multi_controller/D-140: the loader flips the generation bit after an install, so the
    // running slot moves 0 to 1 like an ESP partition switch, and back on rollback.
    const auto image=describeOtaImage(h723Fixture(8192,21));
    auto [candidate,info,trial]=trialBoot(image);
    CHECK(classifyOtaBoot(candidate,info,trial)==OtaBoot::Confirmable);
    trial.pending_confirm=false;CHECK(classifyOtaBoot(candidate,info,trial)==OtaBoot::Confirmed);
    DeviceInfo old=info;old.build_id="0000000000000000";
    OtaStatus rolled;rolled.running_slot=0;rolled.boot_slot=0;
    CHECK(classifyOtaBoot(candidate,old,rolled)==OtaBoot::RolledBack);
    // INSTALL_REQUESTED in the journal shows as selected!=running until reset.
    OtaStatus requested;requested.running_slot=0;requested.boot_slot=1;requested.state=2;
    CHECK(classifyOtaBoot(candidate,old,requested)==OtaBoot::NotCommitted);
}
