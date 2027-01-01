#include "doctest.h"
#include "core/group_service.hpp"
#include "core/command_service.hpp"
#include "core_os/realtime.hpp"
#include "core_test_modules.hpp"
#include "drivelink/protocol/core_codec.hpp"
#include "staged_swap.hpp"
#include <atomic>
#include <chrono>
#include <thread>

using namespace testmod;
namespace {
using core::GroupKind;
constexpr auto sub = GroupKind::Subscription;
constexpr auto cmd = GroupKind::Command;
struct Groups : TwoFullModules {
    core::GroupService &g() { return c.groups(); }
    // Starts the loops, loop 0 at 100 Hz: looser loop periods make desktop
    // scheduling independent of a 1 ms tick.
    void startSlowLoops() {
        REQUIRE(c.start().ok());
        const core::SetEntry rate{{defs::kLoopTypeId,0,defs::loop::kRateHz},100};uint32_t applied=0;
        REQUIRE(c.params().set({&rate,1},{&applied,1}).ok());
    }
    core::Status install(GroupKind kind, uint8_t id, uint8_t loop, std::span<const core::Ref> refs, uint16_t divider=1) {
        auto st=g().stageConfig(kind,id,loop,divider,refs);
        if (!st.ok()) { return st; }
        // Rebindings are detached by the old owning loop first.
        c.loop(0).runTick(1); c.loop(1).runTick(1);
        return g().complete(kind,id,0);
    }
};
// With loops running autonomously, a config call may meet the owning loop
// holding the slot (StagingBusy) or a late loop wake (Withdrawn). Both are
// definite no-effect refusals the caller retries; retry only those, for at
// most 10 s (a loaded desktop can keep waking the loop late).
template <class Op> core::Status retryGroupBusy(Op op) {
    core::Status st;
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(10);
    for (int attempt=0; attempt==0 || std::chrono::steady_clock::now()<deadline; ++attempt) {
        st=op();
        const bool retry=st.result==core::Result::Busy &&
            (st.detail==core::Detail::StagingBusy || st.detail==core::Detail::Withdrawn);
        if (!retry) { break; }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    if (!st.ok()) {
        MESSAGE("group op refused: result ",static_cast<int>(st.result)," detail ",static_cast<int>(st.detail));
    }
    return st;
}
std::vector<uint8_t> frame(uint8_t epoch, std::initializer_list<uint32_t> values={}) {
    std::vector<uint8_t> bytes(4+4*values.size());
    drivelink::protocol::wire::Writer w(bytes.data(),bytes.size());
    w.appendU8(drivelink::protocol::core_wire::kVersion);w.appendU8(epoch);w.appendU16Le(65535);
    for (auto value:values) { w.appendU32Le(value); } return bytes;
}
}
TEST_CASE("Groups validate before publishing, enforce loop ownership and command exclusivity") {
    Groups f;
    const core::Ref input{fx::kTypeId,0,fx::kVelocitySp}, signal{fx::kTypeId,0,fx::kPosition};
    REQUIRE(f.install(cmd,0,0,{&input,1}).ok());
    CHECK(f.g().info(cmd,0)->epoch==1);
    CHECK(f.g().stageConfig(cmd,1,0,1,{&input,1}).detail==core::Detail::AlreadyBound);
    CHECK(f.g().stageConfig(cmd,0,0,1,{&signal,1}).detail==core::Detail::WrongKind);
    CHECK(f.g().stageConfig(sub,0,1,1,{&signal,1}).detail==core::Detail::LoopMismatch);
    const core::Ref param{fx::kTypeId,0,fx::kGain}, unknown{255,0,0};
    CHECK(f.g().stageConfig(sub,0,0,1,{&param,1}).detail==core::Detail::WrongKind);
    CHECK(f.g().stageConfig(sub,0,0,1,{&unknown,1}).detail==core::Detail::UnknownRef);
    CHECK(f.g().stageConfig(sub,0,8,1,{}).detail==core::Detail::LoopMismatch);
    CHECK(f.g().stageConfig(sub,0,0,0,{}).detail==core::Detail::BadValue);
    CHECK(f.g().stageConfig(sub,255,0,1,{}).detail==core::Detail::Capacity);
    std::array<core::Ref,2> duplicates{signal,signal};
    CHECK(f.g().stageConfig(sub,0,0,1,duplicates).detail==core::Detail::DuplicateRef);
    CHECK(f.g().stageConfig(cmd,0,0,1,{&input,1},true).result==core::Result::Armed);
    CHECK(f.g().clear(cmd,0,true).result==core::Result::Armed);
    CHECK(f.g().info(cmd,0)->epoch==1); // no failed mutation changes the resource
}
TEST_CASE("Groups swap at boundaries, withdraw definitely and migrate across loops") {
    Groups f;
    const core::Ref a{fx::kTypeId,0,fx::kPosition},b{fx::kTypeId,1,fx::kPosition};
    REQUIRE(f.g().stageConfig(sub,0,0,1,{&a,1}).ok());
    CHECK_FALSE(f.g().info(sub,0)->configured);
    CHECK(f.g().stageConfig(sub,0,0,1,{&a,1}).result==core::Result::Busy);
    CHECK(f.g().complete(sub,0,0).detail==core::Detail::Withdrawn);
    f.c.loop(0).runTick(1);
    CHECK_FALSE(f.g().info(sub,0)->configured);
    REQUIRE(f.install(sub,0,0,{&a,1}).ok());
    REQUIRE(f.g().stageConfig(sub,0,1,1,{&b,1}).ok());
    f.c.loop(1).runTick(1); // new loop cannot steal a still-owned group
    CHECK(f.g().info(sub,0)->loop==0);
    f.c.loop(0).runTick(1);
    REQUIRE(f.g().complete(sub,0,0).ok());
    CHECK(f.g().info(sub,0)->loop==1);
    std::array<uint8_t,core::kGroupStreamBytes> bytes{};
    CHECK(f.g().takeStream(0,bytes)==0); // old latched frame invalidated
    f.c.loop(1).runTick(1);
    REQUIRE(f.g().takeStream(0,bytes)==16);CHECK(bytes[1]==2);
    // No loop is running autonomously: clearing withdraws and changes nothing.
    CHECK(f.g().clear(sub,0).detail==core::Detail::Withdrawn);
    CHECK(f.g().info(sub,0)->configured);
}
TEST_CASE("Subscriptions latch ordered typed storage on owning loops with dividers and latest wins") {
    Groups f;
    auto &module=*world().created[0];module.position=3.5F;module.ready=true;
    const std::array<core::Ref,3> refs{{{fx::kTypeId,0,fx::kPosition},{fx::kTypeId,0,fx::kReady},
        {fx::kTypeId,0,fx::kRaw}}};
    REQUIRE(f.install(sub,0,0,refs,2).ok());
    std::array<uint8_t,core::kGroupStreamBytes> bytes{};
    CHECK(f.g().takeStream(0,bytes)==0);
    f.c.loop(0).runTick(1);
    REQUIRE(f.g().takeStream(0,bytes)==24);
    drivelink::protocol::wire::Reader r(bytes.data(),24);
    CHECK(r.readU8()==drivelink::protocol::core_wire::kVersion);CHECK(r.readU8()==1);CHECK(r.readU16Le()==0);CHECK(r.readU64Le()>0);
    CHECK(r.readU32Le()==testmod::f(3.5F));CHECK(r.readU32Le()==1);CHECK(r.readU32Le()==0);CHECK(r.done());
    for(int i=0;i<6;++i) { f.c.loop(0).runTick(1); }
    CHECK(f.g().takeStream(0,{bytes.data(),4})==0); // too small retains the sample
    REQUIRE(f.g().takeStream(0,bytes)==24);
    CHECK(bytes[2]==3); // two intervening samples overwritten
    CHECK(f.g().takeStream(0,bytes)==0);
    const core::Ref stats{defs::kLoopTypeId,1,defs::loop::kTicks};
    CHECK(f.g().stageConfig(sub,1,0,1,{&stats,1}).detail==core::Detail::LoopMismatch);
    REQUIRE(f.install(sub,1,1,{&stats,1}).ok());
    REQUIRE(f.g().takeStream(1,bytes)==16);
    CHECK(bytes[12]>0);
}
TEST_CASE("Subscriptions latch after the end-of-tick hooks, so a hook's signal writes go out that tick") {
    reset();
    world().end_tick={fx::kTypeId<<8};
    core_os::KvStore store; core::Core c(testConfig());
    bootWith(c,store,{{fx::kTypeId,0,0,"a"}});
    const core::Ref ref{fx::kTypeId,0,fx::kPosition};
    REQUIRE(c.groups().stageConfig(sub,0,0,1,{&ref,1}).ok());
    c.loop(0).runTick(1); c.loop(1).runTick(1);
    REQUIRE(c.groups().complete(sub,0,0).ok());
    std::array<uint8_t,core::kGroupStreamBytes> bytes{};
    (void)c.groups().takeStream(0,bytes); // drop a sample from the install
    auto &module=*world().created[0];
    module.position=1.F; module.end_tick_position=2.5F;
    c.loop(0).runTick(1);
    REQUIRE(c.groups().takeStream(0,bytes)==16);
    drivelink::protocol::wire::Reader r(bytes.data(),16);
    r.readU8();r.readU8();r.readU16Le();r.readU64Le();
    CHECK(r.readU32Le()==testmod::f(2.5F)); // the hook's value, not the tick's
}
TEST_CASE("Command frames are atomic, typed, epoch checked and disarmed by default") {
    Groups f;
    const std::array<core::Ref,2> refs{{{fx::kTypeId,0,fx::kVelocitySp},{fx::kTypeId,0,fx::kRaw}}};
    REQUIRE(f.install(cmd,0,0,refs).ok());
    auto &module=*world().created[0];
    const auto good=frame(1,{testmod::f(7.F),99});
    int64_t receipt=0;
    REQUIRE(f.g().receiveCommand(0,good,100));
    f.c.loop(0).runTick(1);CHECK(module.velocity_sp==0);CHECK(module.raw==0);
    REQUIRE(f.g().receiveCommand(0,good,100));
    f.g().beginTick(0,true,100);CHECK(module.raw==0); // must be strictly after ARM
    REQUIRE(f.g().receiveCommand(0,good,101));
    auto nan=frame(1,{0x7fc00000,77});
    CHECK_FALSE(f.g().receiveCommand(0,nan,102));
    REQUIRE(f.g().lastCommandUs(0,receipt));CHECK(receipt==101);
    f.g().beginTick(0,true,100);CHECK(module.velocity_sp==7.F);CHECK(module.raw==99);
    const auto stale=frame(0,{testmod::f(1.F),1});CHECK_FALSE(f.g().receiveCommand(0,stale,103));
    const auto inf=frame(1,{0x7f800000,1});CHECK_FALSE(f.g().receiveCommand(0,inf,104));
    auto short_frame=good;short_frame.pop_back();CHECK_FALSE(f.g().receiveCommand(0,short_frame,105));
    auto long_frame=good;long_frame.push_back(0);CHECK_FALSE(f.g().receiveCommand(0,long_frame,106));
    for(size_t i=0;i<4;++i) { CHECK_FALSE(f.g().receiveCommand(0,{good.data(),i},106)); }
    auto wrong_version=good;wrong_version[0]=2;CHECK_FALSE(f.g().receiveCommand(0,wrong_version,107));
    CHECK_FALSE(f.g().receiveCommand(7,good,108));
    const auto keepalive=frame(1);REQUIRE(f.g().receiveCommand(0,keepalive,110));
    REQUIRE(f.g().lastCommandUs(0,receipt));CHECK(receipt==110);f.g().beginTick(0,true,100);CHECK(module.raw==99);
    CHECK(core_os::native::counterTotal(defs::diag::codes::core::kCommandFrameRejected)>=10);
    REQUIRE(f.install(cmd,0,0,refs).ok());REQUIRE(f.g().lastCommandUs(0,receipt));CHECK(receipt==0);
    CHECK_FALSE(f.g().receiveCommand(0,good,111));
}
TEST_CASE("Group swaps, enables and clears work with autonomous loops and wrap epochs") {
    Groups f;f.startSlowLoops();
    const core::Ref signal{fx::kTypeId,0,fx::kPosition};
    REQUIRE(retryGroupBusy([&] { return f.g().configure(sub,0,0,1,{&signal,1}); }).ok());
    REQUIRE(retryGroupBusy([&] { return f.g().enable(0,false); }).ok());CHECK_FALSE(f.g().info(sub,0)->enabled);
    REQUIRE(retryGroupBusy([&] { return f.g().enable(0,true); }).ok());
    REQUIRE(retryGroupBusy([&] { return f.g().clear(sub,0); }).ok());CHECK_FALSE(f.g().info(sub,0)->configured);
    // Empty clears complete without a loop; epoch is deliberately a wrapping u8.
    for(int i=0;i<252;++i) { REQUIRE(retryGroupBusy([&] { return f.g().clear(sub,0); }).ok()); }
    CHECK(f.g().info(sub,0)->epoch==0);
    f.c.stop();
}
TEST_CASE("The config side's claim waits for a holder and gives up on one that stays") {
    std::atomic_flag owned=ATOMIC_FLAG_INIT;
    core_os::Event wait;
    std::atomic<bool> held{false},calling{false},released{false};
    // Holds the flag until the caller is about to claim it, then lets go: a
    // single attempt would be refused, the bounded wait takes it.
    std::thread holder([&] {
        CHECK_FALSE(owned.test_and_set(std::memory_order_acquire));
        held.store(true);
        while(!calling.load()) { std::this_thread::yield(); }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        released.store(true);
        owned.clear(std::memory_order_release);
    });
    while(!held.load()) { std::this_thread::yield(); }
    calling.store(true);
    // A long bound here is only a hang guard (about 10 s).
    CHECK(core::detail::claimWait(owned,wait,10000));
    CHECK(released.load());
    holder.join();
    // A flag that stays held: give up after the bound, still held.
    CHECK_FALSE(core::detail::claimWait(owned,wait,2));
    CHECK(owned.test_and_set());
}
// Command frames for group 0 from a thread of their own, one after the other. Every
// frame claims the slot, accepted or not (stale epochs included).
class FrameStream {
public:
    explicit FrameStream(core::GroupService &groups) : m_thread([this,&groups] {
        const auto payload=frame(1,{testmod::f(6.F)});
        while(!m_done.load()) { groups.receiveCommand(0,payload,101);m_frames.fetch_add(1);std::this_thread::yield(); }
    }) { while(m_frames.load()==0) { std::this_thread::yield(); } }
    ~FrameStream() { stop(); }
    unsigned frames() const { return m_frames.load(); }
    void stop() { m_done.store(true);if(m_thread.joinable()) { m_thread.join(); } }
private:
    std::atomic<bool> m_done{false};
    std::atomic<unsigned> m_frames{0};
    std::thread m_thread; // last: it uses the others
};
TEST_CASE("Group configure and clear wait out command frames that hold the slot") {
    Groups f;f.startSlowLoops();
    const core::Ref input{fx::kTypeId,0,fx::kVelocitySp};
    FrameStream rx(f.g());
    constexpr int kCycles=20;
    for(int i=0;i<kCycles;++i) {
        REQUIRE(retryGroupBusy([&] { return f.g().configure(cmd,0,0,1,{&input,1}); }).ok());
        CHECK(f.g().info(cmd,0)->configured);
        REQUIRE(retryGroupBusy([&] { return f.g().clear(cmd,0); }).ok());
        CHECK_FALSE(f.g().info(cmd,0)->configured);
    }
    rx.stop();f.c.stop();
    // Each mutation applied exactly once; refusals changed nothing.
    CHECK(f.g().info(cmd,0)->epoch==2*kCycles);
}
TEST_CASE("A clear isn't refused because a command frame holds the group for a moment") {
    Groups f;
    FrameStream rx(f.g());
    // The group is empty, so a clear needs no loop, and only the frames can stand in its way.
    // Clear until enough frames came meanwhile: the scheduler can leave the other thread out for a while.
    constexpr unsigned kFrames=20'000;
    const auto first=rx.frames();
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(20);
    int refused=0,clears=0;
    while(rx.frames()-first<kFrames && std::chrono::steady_clock::now()<deadline) {
        refused+=f.g().clear(cmd,0).ok()?0:1;
        if(++clears%256==0) { std::this_thread::yield(); } // for a machine with one CPU to spare
    }
    const auto came=rx.frames()-first;
    rx.stop();
    REQUIRE(came>=kFrames);
    CHECK(refused<=10); // a frame that the scheduler stopped halfway may hold it for longer than the wait
}
TEST_CASE("Group RX and telemetry slots remain coherent under concurrent use") {
    Groups f;
    const std::array<core::Ref,2> refs{{{fx::kTypeId,0,fx::kVelocitySp},{fx::kTypeId,0,fx::kRaw}}};
    REQUIRE(f.install(cmd,0,0,refs).ok());REQUIRE(f.install(sub,0,0,refs).ok());
    std::atomic<bool> done{false};
    std::thread rx([&] {
        const auto payload=frame(1,{testmod::f(6.F),123});
        while(!done.load()) { f.g().receiveCommand(0,payload,101); }
    });
    std::array<uint8_t,core::kGroupStreamBytes> bytes{};
    for(int i=0;i<1000;++i) {
        { core_os::RealtimeScope guard(true);f.g().beginTick(0,true,100);f.g().endTick(0,200); }
        const auto n=f.g().takeStream(0,bytes);
        if(n) {
            drivelink::protocol::wire::Reader r(bytes.data()+12,n-12);
            const auto first=r.readU32Le(),second=r.readU32Le();
            CHECK(((first==0 && second==0) || (first==testmod::f(6.F) && second==123)));
        }
    }
    done.store(true);rx.join();
}
TEST_CASE("Subscription samples retain config and epoch coherence during concurrent handoffs") {
    Groups f;
    world().created[0]->position=3.F;world().created[1]->position=7.F;
    std::atomic<bool> done{false};
    auto run=[&](uint8_t loop) {
        while(!done.load()) {
            { core_os::RealtimeScope guard(true);f.g().beginTick(loop);f.g().endTick(loop,100); }
            std::this_thread::yield();
        }
    };
    std::thread first(run,0),second(run,1);
    std::array<uint8_t,core::kGroupStreamBytes> bytes{};
    unsigned swaps=0,samples=0;
    // Hang guards only: the loop threads may wait long for the CPU.
    const auto give_up=std::chrono::steady_clock::now()+std::chrono::seconds(20);
    while(swaps<100 && std::chrono::steady_clock::now()<give_up) {
        const auto loop=static_cast<uint8_t>(swaps%2);
        const core::Ref signal{fx::kTypeId,loop,fx::kPosition};
        const auto status=f.g().configure(sub,0,loop,1,{&signal,1});
        if(!status.ok()) {
            CHECK(status.result==core::Result::Busy);
            std::this_thread::yield();continue;
        }
        ++swaps;
        // configure() acknowledges beginTick's swap, before endTick publishes
        // a sample. Give the owning loop time to run before reconfiguring it
        // again; an immediate read can miss every sample on a CI scheduler.
        const auto epoch=f.g().info(sub,0)->epoch;
        const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(10);
        bool sampled=false;
        do {
            if(const auto n=f.g().takeStream(0,bytes)) {
                CHECK(n==16);CHECK(bytes[1]==epoch);
                drivelink::protocol::wire::Reader r(bytes.data()+12,4);
                CHECK(r.readU32Le()==testmod::f(loop==0?3.F:7.F));CHECK(r.done());
                ++samples;sampled=true;break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        } while(std::chrono::steady_clock::now()<deadline);
        CHECK(sampled);
        if(!sampled) { break; }
    }
    done.store(true);first.join();second.join();
    CHECK(swaps==100);CHECK(samples==100);
}
TEST_CASE("Group wire rejects malformed requests before any mutation and pages resources") {
    Groups f; core::CommandService service(f.c,{});std::array<uint8_t,1024> out{};
    const std::array<uint8_t,6> list{drivelink::protocol::core_wire::kVersion,1,5,6,0,0};
    const auto n=service.handle(list,out);REQUIRE(n>11);CHECK(out[4]==0);CHECK(out[6]==16);CHECK(out[7]==0);
    const auto too_small=service.handle(list,{out.data(),14});CHECK(too_small==6);CHECK(out[5]==static_cast<uint8_t>(core::Detail::BufferTooSmall));
    const std::array<uint8_t,13> config{drivelink::protocol::core_wire::kVersion,1,5,1,0,0,1,0,1,fx::kTypeId,0,0,1};
    for(size_t length=4;length<config.size();++length) {
        CHECK(service.handle({config.data(),length},out)==6);CHECK(out[4]!=0);
    }
    CHECK_FALSE(f.g().info(sub,0)->configured);
}

TEST_CASE("Groups support full 64-entry payloads, sparse loop ids and boot-only lifetime") {
    reset();core_os::KvStore store;core::Core c(testConfig(32));
    std::vector<Inst> layout{{defs::kLoopTypeId,19,core::kNoLoop,"sparse",{{defs::loop::kRealtime,0}}}};
    std::vector<core::Ref> refs;
    for(uint8_t i=0;i<32;++i) {
        layout.push_back({fx::kTypeId,i,19,"m"+std::to_string(i)});
        refs.push_back({fx::kTypeId,i,fx::kVelocitySp});refs.push_back({fx::kTypeId,i,fx::kRaw});
    }
    bootWith(c,store,layout);
    REQUIRE(c.groups().stageConfig(cmd,7,19,1,refs).ok());
    c.loop(19).runTick(1);REQUIRE(c.groups().complete(cmd,7,0).ok());
    REQUIRE(c.groups().stageConfig(sub,7,19,1,refs).ok());
    c.loop(19).runTick(1);REQUIRE(c.groups().complete(sub,7,0).ok());
    std::array<uint8_t,core::kGroupStreamBytes> bytes{};
    CHECK(c.groups().takeStream(7,bytes)==268);
    refs.push_back(refs[0]);CHECK(c.groups().stageConfig(sub,7,19,1,refs).detail==core::Detail::BatchTooLarge);
    std::vector<uint8_t> command(260);command[0]=drivelink::protocol::core_wire::kVersion;command[1]=1;
    REQUIRE(c.groups().receiveCommand(7,command,101));
    { core_os::RealtimeScope guard(true);c.groups().beginTick(19,true,100);c.groups().endTick(19,102); }
    REQUIRE(c.save().ok());
    core::Core reboot(testConfig(32));REQUIRE(bootCore(reboot,store).ok());
    CHECK_FALSE(reboot.groups().info(sub,7)->configured);CHECK_FALSE(reboot.groups().info(cmd,7)->configured);
    CHECK(reboot.groups().info(sub,7)->epoch==0);
}

TEST_CASE("Small payload group limits fit complete LIST records and telemetry") {
    namespace cw=drivelink::protocol::core_wire;
    CHECK(cw::groupEntryCapacity(0,64)==0);CHECK(cw::groupEntryCapacity(128,64)==27);
    CHECK(cw::groupEntryCapacity(274,64)==63);CHECK(cw::groupEntryCapacity(275,64)==64);
    CHECK(cw::groupEntryCapacity(1024,255)==64);CHECK(cw::groupEntryCapacity(128,8)==8);
    reset();core_os::KvStore store;auto cfg=testConfig();
    cfg.group_entries=cw::groupEntryCapacity(128,64);
    core::Core c(cfg);std::vector<Inst> layout;std::vector<core::Ref> refs;
    for(uint8_t i=0;i<13;++i) {
        layout.push_back({fx::kTypeId,i,0,"m"+std::to_string(i)});
        refs.push_back({fx::kTypeId,i,fx::kVelocitySp});refs.push_back({fx::kTypeId,i,fx::kRaw});
    }
    bootWith(c,store,layout);
    REQUIRE(c.groups().stageConfig(sub,0,0,1,refs).ok());c.loop(0).runTick(1);
    REQUIRE(c.groups().complete(sub,0,0).ok());
    std::array<uint8_t,128> bytes{};CHECK(c.groups().takeStream(0,bytes)==116);
    refs.push_back(refs[0]);refs.push_back(refs[1]);CHECK(c.groups().stageConfig(sub,0,0,1,refs).detail==core::Detail::BatchTooLarge);
    core::CommandService service(c,{"test","test",128,false});
    std::array<uint8_t,6> request{drivelink::protocol::core_wire::kVersion,1,5,6,0,0};
    const auto length=service.handle(request,bytes);
    REQUIRE(length==123);CHECK(bytes[4]==0);CHECK(bytes[10]==1);
    CHECK(bytes[18]==26); // the full 26-ref record is present, not truncated
    unsigned listed=1;uint16_t cursor=bytes[8]|static_cast<uint16_t>(bytes[9])<<8;
    while(cursor!=cw::kEnd) {
        request[4]=static_cast<uint8_t>(cursor);request[5]=static_cast<uint8_t>(cursor>>8);
        REQUIRE(service.handle(request,bytes)>11);REQUIRE(bytes[4]==0);
        listed+=bytes[10];const uint16_t next=bytes[8]|static_cast<uint16_t>(bytes[9])<<8;
        REQUIRE((next==cw::kEnd || next>cursor));cursor=next;
    }
    CHECK(listed==16);
}

TEST_CASE("Group wire configures, enables, lists and clears, and checks the reply's room before an op")
{
    Groups f;
    f.startSlowLoops();
    core::CommandService service(f.c, {});
    std::array<uint8_t, 1024> out{};
    // One GROUP request; a loop that is late or holds the slot refuses it with no effect, and it is repeated.
    const auto call = [&](defs::GroupOp op, std::vector<uint8_t> body, size_t cap = 1024) {
        body.insert(body.begin(), {drivelink::protocol::core_wire::kVersion, 1, static_cast<uint8_t>(defs::Family::Group),
                                   static_cast<uint8_t>(op)});
        size_t n = 0;
        (void)retryGroupBusy([&] {
            n = service.handle(body, {out.data(), cap});
            const auto result = static_cast<Result>(out[4]);
            return result == Result::Busy ? core::Status::fail(result, static_cast<Detail>(out[5])) : core::Status{};
        });
        return n;
    };
    const auto refused = [&](size_t n, Detail detail) {
        return n == 6 && out[4] == static_cast<uint8_t>(Result::InvalidArgument) && out[5] == static_cast<uint8_t>(detail);
    };
    using Op = defs::GroupOp;
    const uint8_t position[]{fx::kTypeId, 0, static_cast<uint8_t>(fx::kPosition), static_cast<uint8_t>(fx::kPosition >> 8)};
    const uint8_t setpoint[]{fx::kTypeId, 0, static_cast<uint8_t>(fx::kVelocitySp), static_cast<uint8_t>(fx::kVelocitySp >> 8)};

    // The reply's room comes before the op and its body, and both before the group.
    CHECK(refused(call(static_cast<Op>(99), {0}, 7), Detail::BufferTooSmall));
    CHECK(refused(call(static_cast<Op>(99), {0}), Detail::Unsupported));
    CHECK(refused(call(static_cast<Op>(99), {}), Detail::Unsupported));
    CHECK(refused(call(Op::SubClear, {0, 0}, 7), Detail::BufferTooSmall));
    CHECK(refused(call(Op::SubClear, {0, 0}), Detail::BadValue));
    CHECK(refused(call(Op::SubClear, {200}), Detail::Capacity));
    CHECK(refused(call(Op::CmdClear, {200}), Detail::Capacity));
    CHECK(refused(call(Op::SubEnable, {0}), Detail::BadValue));
    CHECK(refused(call(Op::SubEnable, {0, 2}), Detail::BadValue));
    CHECK(refused(call(Op::SubEnable, {0, 1, 0}), Detail::BadValue));
    CHECK(refused(call(Op::SubEnable, {0, 1}), Detail::UnknownRef)); // not configured
    CHECK(refused(call(Op::SubConfig, {0, 0, 1, 0, 65}), Detail::BadValue));
    CHECK(refused(call(Op::SubConfig, {0, 0, 1, 0, 1, 1, 2, 3}), Detail::BadValue)); // half a member

    // Subscription 0: loop 0, divider 3, one member. Its reply is the epoch and the channel.
    REQUIRE(call(Op::SubConfig, {0, 0, 3, 0, 1, position[0], position[1], position[2], position[3]}) == 8);
    CHECK(out[4] == 0);
    CHECK(out[6] == 1);
    CHECK(out[7] == defs::kSubGroupChannelFirst);
    REQUIRE(call(Op::SubEnable, {0, 0}) == 8);
    CHECK(out[6] == 2);
    CHECK_FALSE(f.g().info(sub, 0)->enabled);
    // Command group 1: its body has no divider.
    REQUIRE(call(Op::CmdConfig, {1, 0, 1, setpoint[0], setpoint[1], setpoint[2], setpoint[3]}) == 8);
    CHECK(out[4] == 0);
    CHECK(out[6] == 1);
    CHECK(out[7] == defs::kCmdGroupChannelFirst + 1);
    CHECK(f.g().info(cmd, 1)->divider == 1);
    f.c.params().setArmed(true);
    CHECK(call(Op::CmdClear, {1}) == 6);
    CHECK(out[4] == static_cast<uint8_t>(Result::Armed));
    f.c.params().setArmed(false);

    const auto total = static_cast<uint8_t>(f.g().capacity(sub) + f.g().capacity(cmd));
    CHECK(refused(call(Op::List, {0}), Detail::BadValue));
    CHECK(refused(call(Op::List, {0, 0, 0}), Detail::BadValue));
    CHECK(refused(call(Op::List, {static_cast<uint8_t>(total + 1), 0}), Detail::BadValue));
    CHECK(refused(call(Op::List, {0, 0}, 10), Detail::BufferTooSmall)); // no page header
    CHECK(refused(call(Op::List, {0, 0}, 6 + 5 + 11), Detail::BufferTooSmall)); // no room for group 0's member
    REQUIRE(call(Op::List, {0, 0}, 6 + 5 + 12) == 23);
    CHECK(std::vector<uint8_t>(out.begin() + 6, out.begin() + 23) ==
          std::vector<uint8_t>{total, 0, 1, 0, 1, 0, 0, 1, 0, 2, 3, 0, 1, position[0], position[1], position[2], position[3]});
    const auto second = static_cast<uint8_t>(f.g().capacity(sub) + 1U); // command group 1
    REQUIRE(call(Op::List, {second, 0}, 6 + 5 + 12) == 23);
    CHECK(std::vector<uint8_t>(out.begin() + 11, out.begin() + 23) ==
          std::vector<uint8_t>{1, 1, 3, 0, 1, 1, 0, 1, setpoint[0], setpoint[1], setpoint[2], setpoint[3]});

    REQUIRE(call(Op::SubClear, {0}) == 8);
    CHECK(out[6] == 3);
    CHECK_FALSE(f.g().info(sub, 0)->configured);
    REQUIRE(call(Op::CmdClear, {1}) == 8);
    CHECK(out[7] == defs::kCmdGroupChannelFirst + 1);
    CHECK_FALSE(f.g().info(cmd, 1)->configured);
    f.c.stop();
}
