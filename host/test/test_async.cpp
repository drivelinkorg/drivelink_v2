#include "doctest.h"
#include "test_options.hpp"
#include "test_dispatcher.hpp"
#include "arm_retry.hpp"
#include "drivelink/buffers.hpp"
#include "drivelink/command.hpp"
#include "drivelink/client.hpp"
#include "drivelink/protocol/core_codec.hpp"
#include "drivelink/protocol/framing.hpp"
#include "drivelink/protocol/time_codec.hpp"
#include <asio.hpp>
#include <future>
#include <thread>
#include <deque>
#include <bit>
#include <limits>
#include <optional>
#include <cmath>

using namespace drivelink;
namespace {
namespace p=drivelink::protocol;
using Socket=asio::ip::tcp::socket;
struct Packet {uint8_t type;Bytes payload;};
Packet read(Socket &socket) {
    std::array<uint8_t,7> h{};asio::read(socket,asio::buffer(h));
    const auto size=size_t(h[4])+(size_t(h[5])<<8);if(size>1024) {throw std::runtime_error("bad frame");}
    Bytes b(size+2);asio::read(socket,asio::buffer(b));b.resize(size);return {h[3],std::move(b)};
}
void send(Socket &socket,uint8_t type,const Bytes &payload) {
    Bytes b(p::frameSize(payload.size()));p::encodeFrame(b.data(),b.size(),type,payload.data(),payload.size());asio::write(socket,asio::buffer(b));
}
void answer(Socket &socket,const Packet &packet,const Bytes &body={}) {
    const auto &r=packet.payload;Bytes b{p::core_wire::kVersion,r[1],r[2],r[3],0,0};b.insert(b.end(),body.begin(),body.end());send(socket,0x41,b);
}
void untilClosed(Socket &socket) {try {for(;;) {(void)read(socket);}}catch(const asio::system_error &) {}}
struct Peer {
    asio::io_context io;asio::ip::tcp::acceptor acceptor{io,{asio::ip::address_v4::loopback(),0}};
    std::exception_ptr error;std::thread worker; // The worker writes error, so it starts last.
    explicit Peer(std::function<void(Socket &)> fn):worker([this,fn=std::move(fn)] {
        try {Socket s(io);acceptor.accept(s);s.set_option(asio::ip::tcp::no_delay(true));fn(s);}
        catch(...) {error=std::current_exception();}
    }) {}
    ~Peer() {worker.join();CHECK_NOTHROW(rethrow());}
    void rethrow() const {if(error) {std::rethrow_exception(error);}}
    std::string endpoint() const {return "tcp://127.0.0.1:"+std::to_string(acceptor.local_endpoint().port());}
};
using drivelink_test::ManualDispatcher;
Bytes boot() {Bytes b(17);p::wire::Writer w(b.data(),b.size());w.appendU8(p::diag_wire::kVersion);w.appendU16Le(1);w.appendU8(4);w.appendU8(0);w.appendU64Le(1);w.appendU8(0);w.appendU8(0);w.appendU8(0);w.appendU8(0);return b;}
Bytes sample(uint32_t n,size_t width=64,uint8_t epoch=4) {
    Bytes b(12+4*width);p::wire::Writer w(b.data(),b.size());w.appendU8(p::core_wire::kVersion);w.appendU8(epoch);
    w.appendU16Le(static_cast<uint16_t>(n));w.appendU64Le(n);for(size_t i=0;i<width;++i) {w.appendU32Le(n);}return b;
}
// Command frames until the peer, which has stopped reading, blocks the writer
// for good. A shorter standstill is no proof: Windows Server 2025 takes more
// data once, 1 to 2.2 s after the first stop (measured in ci_gate G2).
void blockWriter(Session &session) {
    const Bytes payload(260);auto progress=std::chrono::steady_clock::now();
    while(std::chrono::steady_clock::now()-progress<std::chrono::seconds(4)) {
        if(session.sendCommandGroup(0,payload)) {progress=std::chrono::steady_clock::now();}
        else {std::this_thread::sleep_for(std::chrono::milliseconds(1));}
    }
}
void answerAgent(Socket &s,const agent::Command &command,const Bytes &body={}) {send(s,p::defs::msg::kAgentResponse,agent::encodeResponse({command.seq,command.op,0,0,body}));}
void acceptAgent(Socket &s) {
    const auto hello=agent::decodeCommand(read(s).payload);REQUIRE(hello);
    agent::HelloAccepted accepted;accepted.client_id=1;accepted.lobby=false;accepted.device.alias="dut";
    answerAgent(s,*hello,agent::encodeHelloAccepted(accepted));
}
using Gate=std::promise<void>;
bool passed(std::future<void> gate) {return gate.wait_for(std::chrono::seconds(10))==std::future_status::ready;}
}

TEST_CASE("async completions use the supplied dispatcher exactly once in reply order") {
    Peer peer([](Socket &s) {
        std::array<Packet,3> requests;for(auto &r:requests) {r=read(s);}
        for(size_t i=3;i>0;--i) {answer(s,requests[i-1],{uint8_t(i)});answer(s,requests[i-1],{99});}
        answer(s,read(s));untilClosed(s);
    });
    ManualDispatcher dispatcher;auto options=testOptions();options.dispatcher=dispatcher.dispatcher();
    Session session(peer.endpoint(),options);std::vector<int> order;const auto caller=std::this_thread::get_id();
    std::array<RequestHandle,3> handles;
    for(size_t i=0;i<3;++i) {handles[i]=session.asyncRequest(3,1,{},[&](auto result) {
        CHECK(std::this_thread::get_id()==caller);REQUIRE(result);order.push_back(result->body.at(0));
    });}
    CHECK(order.empty());for(int i=0;i<3;++i) {REQUIRE(dispatcher.run());}
    CHECK(order==std::vector<int>{3,2,1});for(auto &h:handles) {h.cancel();}
    // This reply follows every duplicate: the peer has finished writing and the
    // session has read them all, without queueing another completion.
    (void)session.request(3,1);{std::lock_guard lock(dispatcher.mutex);CHECK(dispatcher.queue.empty());}
    session.close();CHECK(order.size()==3);
}
TEST_CASE("the tests' ARM is repeated only when it raced the monitor's sweep") {
    using p::defs::Detail;using p::defs::Result;
    std::atomic<unsigned> arms{0};
    Peer peer([&](Socket &s) {
        const auto refuse=[&](const Packet &r,Result result,Detail detail) {
            send(s,p::defs::msg::kCoreResponse,{p::core_wire::kVersion,r.payload[1],1,2,uint8_t(result),uint8_t(detail)});
        };
        for(int i=0;i<2;++i) {const auto r=read(s);++arms;refuse(r,Result::Busy,Detail::DisarmRaced);}
        auto r=read(s);++arms;answer(s,r);
        r=read(s);++arms;refuse(r,Result::Busy,Detail::NotAtBoot);
        try {(void)read(s);++arms;}catch(const asio::system_error &) {}
    });
    {
        Session session(peer.endpoint(),testOptions());Client client(session);
        CHECK_NOTHROW(drivelink_test::armDevice(client));CHECK(arms==3);
        CHECK_THROWS_AS(drivelink_test::armDevice(client),Error);
    }
    peer.worker.join();peer.worker=std::thread([]{});CHECK(arms==4);
}
TEST_CASE("a client's ARM is repeated once, only on DisarmRaced and while still wanted") {
    using p::defs::Detail;using p::defs::Result;
    struct Case {std::vector<Detail> refusals;bool wanted;unsigned arms;std::optional<Detail> error;};
    const std::vector<Case> cases{
        {{},true,1,{}},
        {{Detail::DisarmRaced},true,2,{}},
        {{Detail::DisarmRaced,Detail::DisarmRaced},true,2,Detail::DisarmRaced},
        {{Detail::DisarmRaced,Detail::NotAtBoot},true,2,Detail::NotAtBoot},
        {{Detail::NotAtBoot},true,1,Detail::NotAtBoot},
        {{Detail::DisarmRaced},false,1,Detail::DisarmRaced},
    };
    for(const auto &c:cases) {
        std::atomic<unsigned> arms{0};
        Peer peer([&](Socket &s) {
            try {
                for(;;) {
                    const auto r=read(s);const auto n=arms++;
                    if(n>=c.refusals.size()) {answer(s,r);continue;}
                    send(s,p::defs::msg::kCoreResponse,{p::core_wire::kVersion,r.payload[1],1,2,uint8_t(Result::Busy),uint8_t(c.refusals[n])});
                }
            } catch(const asio::system_error &) {}
        });
        Session session(peer.endpoint(),testOptions());Client client(session);
        std::optional<Detail> error;
        try {(void)client.armRepeatingRace([&] {return c.wanted;});}
        catch(const Error &e) {CHECK(e.kind==ErrorKind::Rejected);CHECK_FALSE(e.outcome_unknown);error=Detail(e.detail);}
        CHECK(error==c.error);CHECK(arms==c.arms);
        session.close();
    }
}
TEST_CASE("async cancel and close deliver errors without waiting for a stalled dispatcher") {
    std::promise<void> received;auto got=received.get_future();
    Peer peer([&](Socket &s) {(void)read(s);received.set_value();untilClosed(s);});
    ManualDispatcher dispatcher;auto options=testOptions();options.dispatcher=dispatcher.dispatcher();
    Session session(peer.endpoint(),options);std::vector<Error> errors;
    auto handle=session.asyncRequest(1,5,{},[&](auto r){REQUIRE_FALSE(r);errors.push_back(r.error());});
    REQUIRE(got.wait_for(std::chrono::seconds(2))==std::future_status::ready);handle.cancel();handle.cancel();
    session.close();REQUIRE(dispatcher.run());REQUIRE(errors.size()==1);
    CHECK(errors[0].kind==ErrorKind::Cancelled);CHECK(errors[0].outcome_unknown);CHECK(errors[0].family==1);CHECK(errors[0].op==5);
}
TEST_CASE("completion admission stays bounded while the dispatcher is paused") {
    Peer peer([](Socket &s){for(int i=0;i<2;++i) {auto r=read(s);answer(s,r);}untilClosed(s);});
    ManualDispatcher dispatcher;auto options=testOptions();options.request_capacity=2;options.dispatcher=dispatcher.dispatcher();
    Session session(peer.endpoint(),options);std::atomic<int> calls=0;
    for(int i=0;i<2;++i) {session.asyncRequest(3,1,{},[&](auto r){CHECK(r.has_value());++calls;});}
    CHECK_THROWS_AS(session.asyncRequest(3,1,{},[](auto){}),Error);
    REQUIRE(dispatcher.run());REQUIRE(dispatcher.run());CHECK(calls==2);session.close();
}
TEST_CASE("typed asynchronous operations own inputs and propagate typed errors") {
    Peer peer([](Socket &s) {auto req=read(s);CHECK(req.payload[2]==4);CHECK(req.payload[3]==1);answer(s,req,{1,42,0,0,0});untilClosed(s);});
    std::promise<std::expected<ParamResult,Error>> promise;auto future=promise.get_future();
    Session session(peer.endpoint(),testOptions());Client client(session);
    client.async([refs=std::vector<Ref>{{0,0,4}}](Client &c){return c.get(refs);},
                 [&promise](std::expected<ParamResult,Error> result){promise.set_value(std::move(result));});
    REQUIRE(future.wait_for(std::chrono::seconds(2))==std::future_status::ready);
    auto result=future.get();REQUIRE(result);CHECK(result->values==std::vector<uint32_t>{42});
}
TEST_CASE("typed and raw completions preserve reply order while a typed parser finishes") {
    std::promise<void> first,answered,decoded,release;
    auto got_first=first.get_future(),both_answered=answered.get_future(),parsed=decoded.get_future();auto allowed=release.get_future().share();
    Peer peer([&](Socket &s) {auto a=read(s);first.set_value();auto b=read(s);answer(s,a,{1,42,0,0,0});answer(s,b);answered.set_value();untilClosed(s);});
    ManualDispatcher dispatcher;auto options=testOptions();options.dispatcher=dispatcher.dispatcher();
    Session session(peer.endpoint(),options);Client client(session);std::vector<int> order;
    client.async([&](Client &c) {const Ref ref{0,0,4};auto value=c.get({&ref,1});decoded.set_value();allowed.wait();return value;},
                 [&](auto r) {REQUIRE(r);order.push_back(1);});
    REQUIRE(got_first.wait_for(std::chrono::seconds(2))==std::future_status::ready);
    session.asyncRequest(3,1,{},[&](auto r) {REQUIRE(r);order.push_back(2);});
    REQUIRE(both_answered.wait_for(std::chrono::seconds(2))==std::future_status::ready);
    REQUIRE(parsed.wait_for(std::chrono::seconds(2))==std::future_status::ready);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    {std::lock_guard lock(dispatcher.mutex);CHECK(dispatcher.queue.empty());}
    release.set_value();REQUIRE(dispatcher.run());REQUIRE(dispatcher.run());CHECK(order==std::vector<int>{1,2});
}
TEST_CASE("DISARM bypasses a stalled service and reserves admission when ordinary requests are full") {
    std::promise<void> received;auto ready=received.get_future();
    Peer peer([&](Socket &s) {
        (void)read(s);received.set_value();
        auto disarm=read(s);CHECK(disarm.type==3);CHECK(disarm.payload[2]==1);CHECK(disarm.payload[3]==3);
        answer(s,disarm);untilClosed(s);
    });
    std::promise<void> closed;auto pending=closed.get_future();
    std::promise<std::expected<SystemResult,Error>> promise;auto done=promise.get_future();
    auto options=testOptions();options.request_capacity=1;Session session(peer.endpoint(),options);Client client(session);
    client.async([](Client &c){return c.info();},[&](auto r){CHECK_FALSE(r);closed.set_value();});
    REQUIRE(ready.wait_for(std::chrono::seconds(2))==std::future_status::ready);
    client.disarmAsync([&](auto r){promise.set_value(std::move(r));});
    REQUIRE(done.wait_for(std::chrono::seconds(2))==std::future_status::ready);CHECK(done.get().has_value());
    session.close();REQUIRE(pending.wait_for(std::chrono::seconds(2))==std::future_status::ready);
}
namespace {
std::future<std::expected<Reply,Error>> submit(Session &session,uint8_t family,uint8_t op,Bytes body={}) {
    auto done=std::make_shared<std::promise<std::expected<Reply,Error>>>();auto result=done->get_future();
    session.asyncRequest(family,op,std::move(body),[done](auto r){done->set_value(std::move(r));});return result;
}
// Room to retire every sequence ID in a few rounds of loseRequests().
SessionOptions exhaustingOptions() {
    auto options=testOptions();options.timeout=std::chrono::seconds(10);options.read_retries=0;
    options.request_capacity=128;return options;
}
// Sends `count` requests the peer leaves unanswered and gives them up once it
// has read them all (`received` counts what it read), which retires their IDs.
void loseRequests(Session &session,const std::atomic<unsigned> &received,unsigned count,uint8_t family,uint8_t op,const Bytes &body={}) {
    const auto target=received.load()+count;
    std::vector<RequestHandle> handles;std::vector<std::future<void>> ended;
    for(unsigned i=0;i<count;++i) {
        auto done=std::make_shared<std::promise<void>>();ended.push_back(done->get_future());
        handles.push_back(session.asyncRequest(family,op,body,[done](auto r){CHECK_FALSE(r);done->set_value();}));
    }
    const auto until=std::chrono::steady_clock::now()+std::chrono::seconds(8);
    while(received<target && std::chrono::steady_clock::now()<until) {std::this_thread::sleep_for(std::chrono::milliseconds(1));}
    REQUIRE(received>=target);
    for(const auto &handle:handles) {handle.cancel();}
    for(auto &end:ended) {REQUIRE(end.wait_for(std::chrono::seconds(5))==std::future_status::ready);}
}
}
TEST_CASE("DISARM goes out after every sequence ID is retired, and a quarantine frees them") {
    // The peer answers only system ops 1 (as a ping-free probe) and 3; mutations are lost.
    std::atomic<bool> answer_probe{false};std::atomic<unsigned> received{0};
    Peer peer([&](Socket &s) {
        try {
            for(;;) {
                auto packet=read(s);++received;
                if(packet.payload.size()<4) {continue;}
                if(packet.payload[2]==1 && (packet.payload[3]==3 || (packet.payload[3]==1 && answer_probe))) {answer(s,packet);}
            }
        } catch(const asio::system_error &) {}
    });
    auto options=exhaustingOptions();options.retire_quarantine=std::chrono::milliseconds(1500);
    std::promise<std::expected<Reply,Error>> refused,later;
    auto refusal=refused.get_future(),again=later.get_future();
    Session session(peer.endpoint(),options);
    for(int round=0;round<2;++round) {loseRequests(session,received,128,4,2,Bytes{1,0,0,0,0,0,0,0});}
    // Ordinary requests have no ID left...
    session.asyncRequest(1,1,{},[&](auto r){refused.set_value(std::move(r));});
    REQUIRE(refusal.wait_for(std::chrono::seconds(2))==std::future_status::ready);
    auto r=refusal.get();REQUIRE_FALSE(r);CHECK(r.error().kind==ErrorKind::Connection);CHECK_FALSE(r.error().outcome_unknown);
    // ...but DISARM still reaches the peer and is answered.
    auto stop=submit(session,1,3);
    REQUIRE(stop.wait_for(std::chrono::seconds(2))==std::future_status::ready);CHECK(stop.get().has_value());
    // After the quarantine the retired IDs are reusable.
    std::this_thread::sleep_for(std::chrono::milliseconds(1600));answer_probe=true;
    session.asyncRequest(1,1,{},[&](auto reply){later.set_value(std::move(reply));});
    REQUIRE(again.wait_for(std::chrono::seconds(2))==std::future_status::ready);CHECK(again.get().has_value());
    session.close();
}
TEST_CASE("a reply that arrives before its request has started sending is ignored") {
    Gate blocked,drain;
    Peer peer([&](Socket &s) {
        (void)read(s); // GET_INFO, sequence 0, left unanswered
        CHECK(passed(blocked.get_future()));
        // As a late reply to an earlier DISARM on the same ID would look.
        send(s,p::defs::msg::kCoreResponse,{p::core_wire::kVersion,1,1,3,0,0});
        send(s,p::defs::kSubGroupChannelFirst,sample(1,1));
        CHECK(passed(drain.get_future()));
        for(;;) {
            const auto packet=read(s);
            if(packet.type==p::defs::msg::kDisarm) {CHECK(packet.payload[1]==1);answer(s,packet);break;}
        }
        untilClosed(s);
    });
    auto options=testOptions();options.timeout=std::chrono::seconds(20);
    Session session(peer.endpoint(),options);
    session.asyncRequest(1,1,{},[](auto){});
    blockWriter(session);
    auto stop=submit(session,1,3);
    blocked.set_value();
    Frame marker;REQUIRE(session.nextEvent(marker,std::chrono::seconds(5))); // sent after the early reply
    CHECK(stop.wait_for(std::chrono::milliseconds(50))==std::future_status::timeout);
    drain.set_value();
    REQUIRE(stop.wait_for(std::chrono::seconds(10))==std::future_status::ready);CHECK(stop.get().has_value());
}
TEST_CASE("DISARM prefers an ID no DISARM was lost on, and reports an ambiguous reply as uncertain") {
    std::atomic<bool> answering{false};std::atomic<int> answered_seq{-1};std::atomic<unsigned> received{0};
    Peer peer([&](Socket &s) {
        try {for(;;) {
            const auto packet=read(s);const bool reply=answering;++received;
            if(reply) {answered_seq=packet.payload[1];answer(s,packet);}
        }}
        catch(const asio::system_error &) {}
    });
    Session session(peer.endpoint(),exhaustingOptions());
    // Sequence 0 is lost on a parameter write, all the others on DISARMs.
    loseRequests(session,received,1,4,2,Bytes{1,0,0,0,0,0,0,0});
    for(int round=0;round<3;++round) {loseRequests(session,received,85,1,3);}
    answering=true;
    CHECK(submit(session,1,3).get().has_value());CHECK(answered_seq==0);
    // That ID stays retired: only DISARM may use it.
    const auto refused=submit(session,1,1).get();REQUIRE_FALSE(refused);CHECK_FALSE(refused.error().outcome_unknown);
    // Lost once more, now on a DISARM, no ID is left whose reply is certain.
    answering=false;loseRequests(session,received,1,1,3);answering=true;answered_seq=-1;
    const auto uncertain=submit(session,1,3).get();
    REQUIRE_FALSE(uncertain);CHECK(answered_seq>=0);
    CHECK(uncertain.error().kind==ErrorKind::Protocol);CHECK(uncertain.error().outcome_unknown);
    CHECK(uncertain.error().family==1);CHECK(uncertain.error().op==3);
}
TEST_CASE("an agent command that times out in the TX queue is never sent, and a read is never uncertain") {
    using Op=p::defs::AgentOp;
    Gate blocked,drain;std::vector<uint8_t> seen;
    Peer peer([&](Socket &s) {
        acceptAgent(s);
        CHECK(passed(drain.get_future()));
        try {
            for(;;) {
                const auto packet=read(s);if(packet.type!=p::defs::msg::kAgentCommand) {continue;}
                const auto command=agent::decodeCommand(packet.payload);REQUIRE(command);seen.push_back(command->op);
                if(seen.size()==1) {answerAgent(s,*command,{0});}
            }
        } catch(const asio::system_error &) {}
    });
    {
        auto options=testOptions();options.timeout=std::chrono::seconds(20);options.agent=AgentHello{"token","dut","test",0};
        Session session(peer.endpoint(),options);
        auto uncertain=[&](Op op) {
            try {(void)session.agentRequest(static_cast<uint8_t>(op),{},std::chrono::milliseconds(100));FAIL("answered");}
            catch(const Error &e) {CHECK(e.kind==ErrorKind::Timeout);return e.outcome_unknown;}
            return false;
        };
        blockWriter(session);
        CHECK_FALSE(uncertain(Op::LeaseTake)); // still queued: the agent cannot have seen it
        drain.set_value();
        CHECK(agentClients(session).empty());
        CHECK(uncertain(Op::LeaseTake)); // sent, and left unanswered
        CHECK_FALSE(uncertain(Op::ClientList)); // sent too, but it changes nothing
    }
    peer.worker.join();peer.worker=std::thread([]{});
    CHECK(seen==std::vector<uint8_t>{static_cast<uint8_t>(Op::ClientList),static_cast<uint8_t>(Op::LeaseTake),
                                     static_cast<uint8_t>(Op::ClientList)});
}
TEST_CASE("test-generator STATUS is a read that is never sent again, OTA WRITE a batched mutation") {
    std::atomic<unsigned> requests=0;
    Peer peer([&](Socket &s) {try {for(;;) {(void)read(s);++requests;}}catch(const asio::system_error &) {}});
    auto options=testOptions();options.timeout=std::chrono::milliseconds(40);options.read_retries=2;
    Session session(peer.endpoint(),options);
    // How often `call` was sent, waiting for the peer to have read `expected`.
    auto lost=[&](unsigned expected,auto &&call) {
        const auto before=requests.load();
        try {call();FAIL("answered");}
        catch(const Error &e) {
            CHECK(e.kind==ErrorKind::Timeout);
            const auto until=std::chrono::steady_clock::now()+std::chrono::seconds(5);
            while(requests-before<expected && std::chrono::steady_clock::now()<until) {std::this_thread::sleep_for(std::chrono::milliseconds(1));}
            return std::pair{requests.load()-before,e.outcome_unknown};
        }
        return std::pair{0U,false};
    };
    const std::array<Bytes,1> chunk{Bytes{0,0,0,0,1,0,7}};
    CHECK(lost(1,[&]{(void)session.request(7,3);})==std::pair{1U,false});
    CHECK(lost(3,[&]{(void)session.request(3,1);})==std::pair{3U,false});
    CHECK(lost(1,[&]{(void)session.request(7,1);})==std::pair{1U,true});
    CHECK(lost(1,[&]{(void)session.otaWriteBatch(chunk);})==std::pair{1U,true});
    CHECK_THROWS_AS(session.requestBatch(7,3,chunk),Error);
}
TEST_CASE("close racing synchronous requests, time pings and agent requests ends each with a connection error") {
    for(unsigned iteration=0;iteration<48;++iteration) {
        Peer peer([](Socket &s){acceptAgent(s);untilClosed(s);});
        auto options=testOptions();options.agent=AgentHello{"token","dut","test",0};
        Session session(peer.endpoint(),options);
        std::atomic<bool> go{false};std::array<std::thread,3> callers;
        for(size_t kind=0;kind<callers.size();++kind) {callers[kind]=std::thread([&,kind] {
            while(!go) {std::this_thread::yield();}
            try {
                if(kind==0) {(void)session.request(1,3);} // DISARM: no call lock shared with the ping
                else if(kind==1) {(void)session.timePing();}
                else {(void)session.agentRequest(static_cast<uint8_t>(p::defs::AgentOp::ClientList));}
                FAIL_CHECK("answered");
            } catch(const Error &e) {CHECK(e.kind==ErrorKind::Connection);}
        });}
        go=true;
        for(unsigned i=0;i<iteration%8;++i) {std::this_thread::yield();}
        session.close();
        for(auto &caller:callers) {caller.join();}
    }
}
TEST_CASE("DISARM reserves a TX entry when ordinary requests and command frames fill the queue") {
    using namespace drivelink_test;
    std::promise<void> trigger,drained;auto start=trigger.get_future().share();auto all_sent=drained.get_future();
    Peer peer([&](Socket &s) {
        start.wait();send(s,0x80,{});
        auto first=read(s);CHECK(first.type==1);answer(s,first);
        auto emergency=read(s);CHECK(emergency.type==3);answer(s,emergency);
        for(unsigned i=0;i<11;++i) {auto packet=read(s);if(packet.type==1) {answer(s,packet);}}
        drained.set_value();
        untilClosed(s);
    });
    auto options=testOptions();options.request_capacity=4;
    GatedSession gated(peer.endpoint(),options);
    auto &session=gated.session;
    REQUIRE(gated.pauseOnPeerFrame(trigger));
    unsigned ordinary=0;bool disarmed=false;
    for(unsigned i=0;i<4;++i) {session.asyncRequest(3,1,{},[&](auto r){CHECK(r.has_value());++ordinary;});}
    const auto payload=commandPayload(1,0,{});
    for(unsigned i=0;i<8;++i) {REQUIRE(session.sendCommandGroup(0,payload));}
    Client client(session);client.disarmAsync([&](auto r){CHECK(r.has_value());disarmed=true;});
    gated.gate->open();
    for(unsigned i=0;i<6 && (!disarmed || ordinary<4);++i) {REQUIRE(gated.gate->output.run());}
    CHECK(disarmed);CHECK(ordinary==4);
    REQUIRE(all_sent.wait_for(std::chrono::seconds(2))==std::future_status::ready);
    session.close();
}
TEST_CASE("DISARM cancels only older ARM requests that have not started writing") {
    using namespace drivelink_test;
    namespace defs=p::defs;
    const auto system=static_cast<uint8_t>(defs::Family::System);
    const auto arm=static_cast<uint8_t>(defs::SystemOp::Arm);
    const auto disarm=static_cast<uint8_t>(defs::SystemOp::Disarm);
    const auto info=static_cast<uint8_t>(defs::SystemOp::GetInfo);
    std::promise<void> trigger;
    auto start=trigger.get_future().share();
    Peer peer([&](Socket &socket) {
        start.wait();
        send(socket,0x80,{});
        // An ARM already writing, the DISARM, then the other queued requests.
        for (const auto op : {arm, disarm, info, arm}) {
            const auto request=read(socket);
            CHECK(request.payload[3]==op);
            CHECK(request.type==(op==disarm ? defs::msg::kDisarm : defs::msg::kCoreCommand));
            answer(socket,request);
        }
        try {
            while (true) {
                const auto extra=read(socket);
                FAIL_CHECK("Unexpected request after the fresh ARM");
                answer(socket,extra);
            }
        } catch (const asio::system_error &) {}
    });
    GatedSession gated(peer.endpoint(),testOptions());
    auto &session=gated.session;
    REQUIRE(gated.pauseOnPeerFrame(trigger));

    unsigned succeeded=0, cancelled=0;
    const auto success=[&](auto r) { CHECK(r.has_value()); ++succeeded; };
    session.asyncRequest(system,arm,{},success);
    session.asyncRequest(system,info,{},success);
    session.asyncRequest(system,arm,{},[&](auto r) {
        REQUIRE_FALSE(r);
        CHECK(r.error().kind==ErrorKind::Cancelled);
        CHECK_FALSE(r.error().outcome_unknown);
        CHECK(r.error().family==system);
        CHECK(r.error().op==arm);
        ++cancelled;
    });
    session.asyncRequest(system,disarm,{},success);
    session.asyncRequest(system,arm,{},success);
    gated.gate->open();
    for (unsigned i=0; i<6 && succeeded+cancelled<5; ++i) { REQUIRE(gated.gate->output.run()); }
    CHECK(succeeded==4);
    CHECK(cancelled==1);
    session.close();
}

TEST_CASE("submissions racing peer EOF all finish and explicit close remains bounded") {
    for(unsigned iteration=0;iteration<24;++iteration) {
        Peer peer([](Socket &s) {(void)read(s);});
        auto options=testOptions();options.request_capacity=128;options.read_retries=0;
        std::atomic<unsigned> accepted=0,completed=0;Session session(peer.endpoint(),options);
        std::array<std::thread,4> callers;
        for(auto &caller:callers) {caller=std::thread([&] {
            for(unsigned i=0;i<16;++i) {session.asyncRequest(3,1,{},[&](auto r){CHECK_FALSE(r);++completed;});++accepted;}
        });}
        for(auto &caller:callers) {caller.join();}
        const auto until=std::chrono::steady_clock::now()+std::chrono::seconds(2);
        while(completed<accepted && std::chrono::steady_clock::now()<until) {std::this_thread::yield();}
        CHECK(completed==accepted);session.close();
    }
}
TEST_CASE("close completes queued typed operations without sending their mutations") {
    std::promise<void> received;auto ready=received.get_future();std::atomic<unsigned> requests=0;
    Peer peer([&](Socket &s) {(void)read(s);++requests;received.set_value();try {for(;;) {(void)read(s);++requests;}}catch(const asio::system_error &) {}});
    std::atomic<unsigned> callbacks=0;Session session(peer.endpoint(),testOptions());Client client(session);
    for(int i=0;i<3;++i) {client.async([](Client &c){return c.system(5);},[&](auto r){CHECK_FALSE(r);CHECK(r.error().kind==ErrorKind::Connection);++callbacks;});}
    REQUIRE(ready.wait_for(std::chrono::seconds(2))==std::future_status::ready);session.close();
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(2);
    while(callbacks<3 && std::chrono::steady_clock::now()<deadline) {std::this_thread::yield();}
    CHECK(callbacks==3);CHECK(requests==1);
}
TEST_CASE("requests submitted after close still dispatch one terminal completion") {
    Peer peer([](Socket &s) {untilClosed(s);});ManualDispatcher dispatcher;
    auto options=testOptions();options.dispatcher=dispatcher.dispatcher();Session session(peer.endpoint(),options);session.close();
    unsigned callbacks=0;
    session.asyncRequest(1,5,{},[&](auto r){REQUIRE_FALSE(r);CHECK_FALSE(r.error().outcome_unknown);++callbacks;});
    session.async<int>([]{return 7;},[&](auto r){REQUIRE_FALSE(r);CHECK(r.error().kind==ErrorKind::Connection);++callbacks;});
    CHECK(callbacks==0);REQUIRE(dispatcher.run());REQUIRE(dispatcher.run());CHECK(callbacks==2);
}
TEST_CASE("close racing typed request admission completes single and batched calls") {
    for(bool batch:{false,true}) {
        for(unsigned iteration=0;iteration<64;++iteration) {
            Peer peer([](Socket &s){untilClosed(s);});
            auto options=testOptions();options.periodic_time=false;
            std::promise<void> entered,release;
            auto starting=entered.get_future();auto allowed=release.get_future().share();
            std::promise<std::expected<int,Error>> completed;auto result=completed.get_future();
            Session session(peer.endpoint(),options);
            session.async<int>([&] {
                entered.set_value();allowed.wait();
                if(batch) {const std::array<Bytes,2> bodies{};(void)session.requestBatch(3,1,bodies);}
                else {(void)session.request(3,1);}
                return 1;
            },[&](auto value){completed.set_value(std::move(value));});
            const auto started=starting.wait_for(std::chrono::seconds(2));
            if(started!=std::future_status::ready) {release.set_value();}
            REQUIRE(started==std::future_status::ready);
            std::thread closer([&] {
                allowed.wait();
                for(unsigned i=0;i<iteration%8;++i) {std::this_thread::yield();}
                session.close();
            });
            release.set_value();closer.join();
            REQUIRE(result.wait_for(std::chrono::seconds(2))==std::future_status::ready);
            const auto value=result.get();CHECK_FALSE(value);
            if(!value) {CHECK((value.error().kind==ErrorKind::Connection || value.error().kind==ErrorKind::Cancelled));}
        }
    }
}
TEST_CASE("the last service task can destroy the session with others queued behind it") {
    // As the GUI after a lost link: only its running service task still holds the Session.
    for(int round=0;round<200;++round) {
        Peer peer([](Socket &s) {untilClosed(s);});
        std::promise<void> running,release;auto started=running.get_future();auto released=release.get_future().share();
        std::atomic<unsigned> ended{0};
        auto session=std::make_shared<Session>(peer.endpoint(),testOptions());const std::weak_ptr<Session> alive=session;
        session->async<int>([session,&running,released] {running.set_value();released.wait();return 1;},[&](auto) {++ended;});
        for(int i=0;i<3;++i) {session->async<int>([] {return 2;},[&](auto) {++ended;});}
        REQUIRE(started.wait_for(std::chrono::seconds(10))==std::future_status::ready);
        session->close();session.reset();CHECK_FALSE(alive.expired());release.set_value();
        const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(10);
        while((!alive.expired() || ended<4) && std::chrono::steady_clock::now()<deadline) {std::this_thread::sleep_for(std::chrono::milliseconds(1));}
        CHECK(alive.expired());CHECK(ended==4);
    }
}
TEST_CASE("a default-dispatch completion can destroy the session") {
    Peer peer([](Socket &s) {auto request=read(s);answer(s,request);untilClosed(s);});
    auto session=std::make_unique<Session>(peer.endpoint(),testOptions());
    std::promise<void> submitted;auto allowed=submitted.get_future().share();
    // The callback thread outlives the session it destroys, so it shares the promise.
    auto done=std::make_shared<std::promise<void>>();auto finished=done->get_future();
    auto handle=session->asyncRequest(3,1,{},[&session,allowed,done](auto r) {CHECK(r.has_value());allowed.wait();session.reset();done->set_value();});
    submitted.set_value();REQUIRE(finished.wait_for(std::chrono::seconds(2))==std::future_status::ready);handle.cancel();
}
TEST_CASE("cancelled composite operations never advance to another mutation") {
    std::promise<void> received;auto got=received.get_future();std::atomic<int> frames=0;
    Peer peer([&](Socket &s) {(void)read(s);++frames;received.set_value();try {for(;;) {(void)read(s);++frames;}}catch(const asio::system_error &) {}});
    std::promise<std::expected<SystemResult,Error>> done;auto future=done.get_future();
    Session session(peer.endpoint(),testOptions());Client client(session);
    auto handle=client.async([](Client &c){c.system(5);return c.system(6);},[&](auto result){done.set_value(std::move(result));});
    REQUIRE(got.wait_for(std::chrono::seconds(2))==std::future_status::ready);handle.cancel();
    REQUIRE(future.wait_for(std::chrono::seconds(2))==std::future_status::ready);auto result=future.get();
    REQUIRE_FALSE(result);CHECK(result.error().kind==ErrorKind::Cancelled);CHECK(result.error().outcome_unknown);
    session.close();CHECK(frames==1);
}
TEST_CASE("group seqlock and sample ring reject torn values under concurrent overwrite") {
    constexpr uint32_t count=12000;std::atomic<uint64_t> reads=0,ring_reads=0;
    Peer peer([](Socket &s) {auto fence=read(s);for(uint32_t n=1;n<=count;++n) {send(s,0x81,sample(n));}answer(s,fence);untilClosed(s);});
    // The fence is answered after the last sample, which takes seconds on a
    // loaded PC. The peer reads one request, so a retry could not be answered.
    auto options=testOptions();options.timeout=std::chrono::seconds(30);options.read_retries=0;
    Session session(peer.endpoint(),options);auto buffer=session.subscribeBuffer(0,4,64,32);
    auto check=[](const GroupSample &s) {CHECK(s.count==64);for(auto value:s.values) {CHECK(value==s.device_us);}CHECK(s.epoch==4);};
    std::jthread latest([&](std::stop_token stop) {GroupSample s;while(!stop.stop_requested()) {if(buffer->latest(s)) {check(s);++reads;}}});
    std::jthread ring([&](std::stop_token stop) {GroupSample s;uint64_t previous=0;while(!stop.stop_requested()) {if(buffer->pop(s)) {check(s);CHECK(s.device_us>previous);previous=s.device_us;++ring_reads;}}});
    (void)session.request(3,1);
    latest.request_stop();ring.request_stop();latest.join();ring.join();
    GroupSample s;REQUIRE(buffer->latest(s));CHECK(s.device_us==count);CHECK(reads>0);CHECK(ring_reads>0);
    buffer->invalidate();CHECK_FALSE(buffer->latest(s));CHECK_FALSE(buffer->pop(s));
}
TEST_CASE("group rings drop oldest and stale epochs cannot enter the buffer") {
    Peer peer([](Socket &s) {auto fence=read(s);send(s,0x81,sample(1,1));send(s,0x81,sample(9,1,3));
        send(s,0x81,sample(2,1));send(s,0x81,sample(3,1));answer(s,fence);untilClosed(s);});
    Session session(peer.endpoint(),testOptions());auto buffer=session.subscribeBuffer(0,4,1,2);(void)session.request(3,1);
    CHECK(buffer->dropped()==1);GroupSample s;REQUIRE(buffer->pop(s));CHECK(s.device_us==2);REQUIRE(buffer->pop(s));CHECK(s.device_us==3);CHECK_FALSE(buffer->pop(s));
}
TEST_CASE("group buffers count every malformed frame of their channel") {
    Peer peer([](Socket &s) {
        auto fence=read(s);auto wrong_version=sample(1,1);wrong_version[0]=0;auto longer=sample(1,1);longer.push_back(0);
        for(const auto &bad:{Bytes{},Bytes{p::core_wire::kVersion},wrong_version,longer,sample(1,2)}) {send(s,0x81,bad);}
        send(s,0x82,Bytes{});            // another group's
        send(s,0x81,sample(1,1,3));      // a stale epoch
        send(s,0x81,sample(5,1));answer(s,fence);untilClosed(s);
    });
    Session session(peer.endpoint(),testOptions());auto buffer=session.subscribeBuffer(0,4,1);(void)session.request(3,1);
    CHECK(buffer->malformed()==5);GroupSample s;REQUIRE(buffer->pop(s));CHECK(s.device_us==5);CHECK_FALSE(buffer->pop(s));
}
TEST_CASE("Boot invalidates group buffers before subsequent samples") {
    std::promise<void> sent;auto all_sent=sent.get_future();
    Peer peer([&](Socket &s) {auto fence=read(s);send(s,0x81,sample(1,1));send(s,0xc0,boot());send(s,0x81,sample(2,1));answer(s,fence);sent.set_value();untilClosed(s);});
    Session session(peer.endpoint(),testOptions());auto buffer=session.subscribeBuffer(0,4,1);const auto generation=session.generation();
    CHECK_THROWS_AS(session.request(3,1),Error);GroupSample s;CHECK_FALSE(buffer->latest(s));CHECK(session.generation()!=generation);
    // Boot fails the request while the peer is still sending; closing now would break its writes.
    REQUIRE(all_sent.wait_for(std::chrono::seconds(2))==std::future_status::ready);
}
TEST_CASE("a sync request queued across Boot receives its actual reply generation") {
    std::promise<void> first,release,second_started;auto received=first.get_future();auto allowed=release.get_future().share();auto started=second_started.get_future();
    Peer peer([&](Socket &s) {(void)read(s);first.set_value();allowed.wait();send(s,0xc0,boot());auto request=read(s);answer(s,request,{42});untilClosed(s);});
    Session session(peer.endpoint(),testOptions());const auto original=session.generation();
    auto first_call=std::async(std::launch::async,[&] {
        try {(void)session.request(3,1);return false;}catch(const Error &e) {return e.kind==ErrorKind::Protocol && e.boot_changed;}
    });
    REQUIRE(received.wait_for(std::chrono::seconds(2))==std::future_status::ready);
    auto second_call=std::async(std::launch::async,[&] {second_started.set_value();return session.request(3,1);});
    REQUIRE(started.wait_for(std::chrono::seconds(2))==std::future_status::ready);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));release.set_value();
    CHECK(first_call.get());const auto reply=second_call.get();CHECK(reply.body==Bytes{42});
    CHECK(reply.generation!=original);CHECK(reply.generation==session.generation());
}
TEST_CASE("managed command groups map NaN to finite hold and keepalives stay prefix only") {
    std::promise<void> observed;auto ready=observed.get_future();std::atomic<bool> value_seen=false;
    Peer peer([&](Socket &s) {
        bool keepalive=false;
        while(!keepalive || !value_seen) {
            auto packet=read(s);CHECK(packet.type==0xa0);const auto &b=packet.payload;CHECK(b[1]==7);
            if(b.size()==4) {keepalive=true;}
            else {REQUIRE(b.size()==8);p::wire::Reader r(b.data()+4,4);CHECK(r.readU32Le()==std::bit_cast<uint32_t>(2.5f));value_seen=true;}
        }observed.set_value();untilClosed(s);
    });
    Session session(peer.endpoint(),testOptions());ItemDescriptor descriptor;descriptor.kind=ItemKind::Input;descriptor.value_type=ValueType::F32;
    const uint32_t hold=std::bit_cast<uint32_t>(2.5f);auto command=session.manageCommand(0,7,{descriptor},{&hold,1},60);
    const double nan=std::numeric_limits<double>::quiet_NaN();REQUIRE(command->write({&nan,1}));
    const double inf=std::numeric_limits<double>::infinity();CHECK_FALSE(command->write({&inf,1}));
    REQUIRE(ready.wait_for(std::chrono::seconds(2))==std::future_status::ready);
    command->stop();CHECK_FALSE(command->write({&nan,1}));CHECK(command->rejected()>=2);
}
TEST_CASE("managed command groups without keepalives send only written frames") {
    // Watchdog 60 ms: a keepalive would go out every 20 ms. The first two
    // frames the peer sees must be the two written values, 150 ms apart.
    std::promise<void> observed;auto ready=observed.get_future();
    Peer peer([&](Socket &s) {
        for(uint32_t expected:{1u,2u}) {
            auto packet=read(s);CHECK(packet.type==0xa0);const auto &b=packet.payload;
            REQUIRE(b.size()==8);p::wire::Reader r(b.data()+4,4);CHECK(r.readU32Le()==std::bit_cast<uint32_t>(float(expected)));
        }observed.set_value();untilClosed(s);
    });
    Session session(peer.endpoint(),testOptions());ItemDescriptor descriptor;descriptor.kind=ItemKind::Input;descriptor.value_type=ValueType::F32;
    const uint32_t hold=0;auto command=session.manageCommand(0,7,{descriptor},{&hold,1},60,0,false);
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    const double one=1;REQUIRE(command->write({&one,1}));
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    const double two=2;REQUIRE(command->write({&two,1}));
    REQUIRE(ready.wait_for(std::chrono::seconds(2))==std::future_status::ready);command->stop();
}
TEST_CASE("managed command queue stays coherent across producer backpressure and flushes") {
    std::promise<void> last;auto done=last.get_future();
    Peer peer([&](Socket &s) {
        uint32_t previous=0;
        for(;;) {
            const auto packet=read(s);if(packet.payload.size()==4) {continue;}
            REQUIRE(packet.payload.size()==260);p::wire::Reader r(packet.payload.data()+4,256);
            const auto value=r.readU32Le();CHECK(value>previous);previous=value;
            for(unsigned i=1;i<64;++i) {CHECK(r.readU32Le()==value);}
            if(value==100) {last.set_value();break;}
        }untilClosed(s);
    });
    Session session(peer.endpoint(),testOptions());std::vector<ItemDescriptor> descriptors(64);
    for(auto &d:descriptors) {d.kind=ItemKind::Input;d.value_type=ValueType::U32;}
    std::array<uint32_t,64> values{};auto command=session.manageCommand(0,3,std::move(descriptors),values,200);
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(8);
    for(uint32_t n=1;n<=100;++n) {
        if(n%10==1) {command->discardQueued();}values.fill(n);
        while(!command->writeBits(values) && std::chrono::steady_clock::now()<deadline) {std::this_thread::sleep_for(std::chrono::milliseconds(1));}
    }
    REQUIRE(done.wait_for(std::chrono::seconds(8))==std::future_status::ready);command->stop();
}
TEST_CASE("periodic ping ownership and mapping reset across Boot") {
    std::atomic<unsigned> pings=0;
    Peer peer([&](Socket &s) {
        const auto origin=monotonicUs()-1000000;
        try {for(;;) {
            const auto packet=read(s);if(packet.type!=2) {continue;}
            p::wire::Reader r(packet.payload.data()+1,2);const auto id=r.readU16Le();
            Bytes payload(19);p::wire::Writer w(payload.data(),payload.size());w.appendU8(1);w.appendU16Le(id);
            const auto device=monotonicUs()-origin;w.appendU64Le(device);w.appendU64Le(device);
            send(s,0x42,payload);if(++pings==2) {send(s,0xc0,boot());}
        }}catch(const asio::system_error &) {}
    });
    auto options=testOptions();options.periodic_time=true;Session session(peer.endpoint(),options);const auto original=session.generation();
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(3);
    while((pings<3 || !session.clockModel().offset_valid) && std::chrono::steady_clock::now()<deadline) {std::this_thread::sleep_for(std::chrono::milliseconds(5));}
    CHECK(pings>=3);CHECK(session.generation()!=original);const auto model=session.clockModel();REQUIRE(model.offset_valid);
    CHECK(std::isfinite(model.map(model.device_reference_us)));CHECK(model.uncertainty(model.device_reference_us)>=model.min_rtt_us/2);
}
