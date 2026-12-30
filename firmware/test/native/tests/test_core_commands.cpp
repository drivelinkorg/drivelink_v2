#include "doctest.h"
#include "core/command_service.hpp"
#include "core/cpu_load.hpp"
#include "core_os/diag_sink.hpp"
#include "core_os/native_diag.hpp"
#include "core_os/native_task.hpp"
#include "core_os/boot_info.hpp"
#include "mod_mock/modules.hpp"
#include "drivelink/protocol/gen/types.hpp"
#include "core_test_modules.hpp"
#include <algorithm>
#include <atomic>
#include <string>
#include <string_view>
#include <vector>
#include <thread>
#include <chrono>

namespace {
struct Fixture {
    core_os::KvStore store;
    core::Core core{core::CoreConfig{}};
    core::CommandService service{core,{}};
    std::array<uint8_t,1024> out{};
    Fixture() { core_os::storeCrashCount(0); REQUIRE(core.init(mod_mock::kTypes).ok());REQUIRE(core.boot(core::prepareBoot(store, drivelink::hwcaps::kBoardEsp32s3Devkit)).ok()); }
    size_t call(std::initializer_list<uint8_t> bytes,size_t cap=1024) {
        const std::vector<uint8_t> p(bytes);return service.handle(p,{out.data(),cap});
    }
};
}
TEST_CASE("Core wire rejects malformed commands before mutation") {
    Fixture f;
    CHECK(f.call({})==6);CHECK(f.out[2]==255);CHECK(f.out[3]==255);
    CHECK(f.call({1,7,2,2,112,0,1,'a'})==6);CHECK(f.core.pendingLayout().entries().empty());
    CHECK(f.call({drivelink::protocol::core_wire::kVersion,7,2,2,112,0,1,'a',0})==6);CHECK(f.out[4]!=0);
    CHECK(f.call({drivelink::protocol::core_wire::kVersion,7,2,2,112,0,1,'a'},6)==6);CHECK(f.core.pendingLayout().entries().empty());
    CHECK(f.call({drivelink::protocol::core_wire::kVersion,7,2,2,112,255,1,'a'})==7);CHECK(f.out[4]==0);CHECK(f.out[6]==0);
    CHECK(f.call({drivelink::protocol::core_wire::kVersion,7,4,3,1,112,0,2,0})==11);
    CHECK(f.out[4]==0);CHECK(f.out[9]==0x20);CHECK(f.out[10]==0x41);
    CHECK(f.call({drivelink::protocol::core_wire::kVersion,7,2,1,0,0,0})>11);CHECK(f.out[6]==2); // factory loop records
    CHECK(f.call({drivelink::protocol::core_wire::kVersion,7,2,1,1,0,0})>11);CHECK(f.out[6]==3); // factory loops and pending mock
    CHECK(f.call({drivelink::protocol::core_wire::kVersion,7,2,1,1,4,0})==6);CHECK(f.out[4]!=0); // invalid cursor
}
TEST_CASE("Every wire reboot path is refused while armed") {
    Fixture f;
    f.core.params().setArmed(true);
    for(uint8_t op : {uint8_t{7},uint8_t{8},uint8_t{9},uint8_t{12}}) {
        CHECK(f.call({drivelink::protocol::core_wire::kVersion,1,1,op})==6);
        CHECK(f.out[4]==static_cast<uint8_t>(core::Result::Armed));
        CHECK(f.service.takeAfterReply()==core::AfterReply::None);
    }
    CHECK(f.call({drivelink::protocol::core_wire::kVersion,1,1,254})==6);
    CHECK(f.out[5]==static_cast<uint8_t>(core::Detail::Unsupported));
    CHECK(f.service.takeAfterReply()==core::AfterReply::None);
}
TEST_CASE("Core describe fits whole descriptors and makes paging progress") {
    Fixture f;
    for(const auto *type:drivelink::protocol::defs::kTypeTable) {
        const bool registered = type->type_id == drivelink::protocol::defs::kSystemTypeId ||
                                f.core.registry().find(type->type_id) != nullptr;
        size_t cursor=0;
        do {
            const uint8_t lo=static_cast<uint8_t>(cursor),hi=static_cast<uint8_t>(cursor>>8);
            const auto n=f.call({drivelink::protocol::core_wire::kVersion,9,3,2,type->type_id,lo,hi},drivelink::protocol::defs::kDescriptorMinPayload);
            if (!registered) {
                CHECK(n == 6);
                CHECK(f.out[5] == static_cast<uint8_t>(core::Detail::UnknownType));
                break;
            }
            REQUIRE(f.out[4]==0);REQUIRE(n>11);
            const size_t next=f.out[8]|(f.out[9]<<8);
            REQUIRE((next==65535 || next>cursor));
            cursor=next;
        } while(cursor!=65535);
        for(const auto &item:type->items) {
            std::array<uint8_t,1024> bytes{};drivelink::protocol::wire::Writer w(bytes.data(),bytes.size());
            drivelink::protocol::core_wire::item(w,item);
            CHECK(w.ok());CHECK(w.size()==drivelink::protocol::core_wire::itemSize(item));
        }
    }
}
TEST_CASE("Mock actions run through loop and paused handoffs after save and reboot") {
    Fixture f;
    uint8_t instance=255;REQUIRE(f.core.addInstance(112,0,"motor",instance).ok());REQUIRE(f.core.save().ok());
    core::Core rebooted{core::CoreConfig{}};
    REQUIRE(rebooted.init(mod_mock::kTypes).ok());REQUIRE(rebooted.boot(core::prepareBoot(f.store, drivelink::hwcaps::kBoardEsp32s3Devkit)).ok());const core::SetEntry rate{{drivelink::protocol::defs::kLoopTypeId,0,1},100};uint32_t applied=0;
    REQUIRE(rebooted.params().set({&rate,1},{&applied,1}).ok());REQUIRE(rebooted.start().ok());
    core::ActionArgs args;args.values[0]=drivelink::protocol::defs::f32Bits(.5F);core::ActionOut out;
    REQUIRE(rebooted.runAction({112,0,768},args,out).ok());
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    REQUIRE(rebooted.runAction({112,0,768},args,out).ok());
    CHECK(drivelink::protocol::defs::f32FromBits(out.values[0])==0); // disarmed actions cannot drive a mock
    args={};const uint8_t data[]={1,2,3};args.blob=data;
    REQUIRE(rebooted.runAction({112,0,769},args,out).ok());CHECK(out.blob_size==3);CHECK(out.blob[2]==3);
    CHECK(rebooted.loop(0).actionSlot().state.load()==core::ActionState::Empty);
    args={};args.values[0]=0x7FC00000;
    CHECK_FALSE(rebooted.runAction({112,0,768},args,out).accepted());
    rebooted.params().setArmed(true);args={};
    CHECK(rebooted.runAction({112,0,769},args,out).result==core::Result::Armed);
}

TEST_CASE("Action completion events are wake hints, not timeout evidence") {
    testmod::reset();
    namespace fx=drivelink::protocol::defs::fixture_full;
    const std::array<const core::ModuleType *,1> types{&testmod::kFullType};
    core_os::KvStore store;
    {
        core::Core first{core::CoreConfig{}};uint8_t instance=0;
        REQUIRE(first.init(types).ok());REQUIRE(first.boot(core::prepareBoot(store, drivelink::hwcaps::kBoardEsp32s3Devkit)).ok());
        REQUIRE(first.addInstance(fx::kTypeId,1,"full",instance).ok());REQUIRE(first.save().ok());
    }
    // The loop ticks here, not on its timer: the stale completion always
    // arrives while the action is still queued, however the scheduler runs
    // the threads. At 1 Hz, runAction's staging timeout (3 periods) leaves
    // seconds between that wake and the tick that runs the action.
    struct Manual {
        Manual() { core_os::native::setManualScheduling(true); }
        ~Manual() { core_os::native::setManualScheduling(false); }
    } manual;
    core::Core c{core::CoreConfig{}};REQUIRE(c.init(types).ok());REQUIRE(c.boot(core::prepareBoot(store, drivelink::hwcaps::kBoardEsp32s3Devkit)).ok());
    const core::SetEntry rate{{drivelink::protocol::defs::kLoopTypeId,1,1},1};uint32_t applied=0;
    REQUIRE(c.params().set({&rate,1},{&applied,1}).ok());REQUIRE(c.start().ok());
    auto &slot=c.loop(1).actionSlot();
    std::atomic<bool> done{false};core::Status st;core::ActionOut out;
    std::thread config([&] { st=c.runAction({fx::kTypeId,0,fx::kReset},{},out);done.store(true,std::memory_order_release); });
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(10);
    while(slot.state.load(std::memory_order_acquire)!=core::ActionState::Ready && std::chrono::steady_clock::now()<deadline) {
        std::this_thread::yield();
    }
    const bool injected=slot.state.load(std::memory_order_acquire)==core::ActionState::Ready;
    if(injected) { slot.completed.signal(); }
    while(!done.load(std::memory_order_acquire)) {
        c.loop(1).runTick(1);std::this_thread::sleep_for(std::chrono::microseconds(100));
    }
    config.join();
    CHECK(injected);CHECK(st.ok());
}

TEST_CASE("SET and ACTION envelopes reject wrong counts and trailing bytes") {
    Fixture f;
    const auto before=f.core.nvsDirty();
    f.call({drivelink::protocol::core_wire::kVersion,1,4,2,1,0,0,1,0});CHECK(f.out[4]!=0);
    f.call({drivelink::protocol::core_wire::kVersion,1,4,2,0,42});CHECK(f.out[4]!=0);
    f.call({drivelink::protocol::core_wire::kVersion,1,4,1,65});CHECK(f.out[4]!=0);
    CHECK(f.core.nvsDirty()==before);
    f.call({drivelink::protocol::core_wire::kVersion,1,8,1,112,0,0,3});CHECK(f.out[4]!=0);
    std::array<uint8_t,27> action{drivelink::protocol::core_wire::kVersion,1,8,1,112,0,0,3};
    action[24]=2; // declares two blob bytes, but only one follows
    f.service.handle(action,f.out);
    CHECK(f.out[4]==static_cast<uint8_t>(core::Result::InvalidArgument));
    CHECK(f.out[5]==static_cast<uint8_t>(core::Detail::BadValue));
    f.call({drivelink::protocol::core_wire::kVersion,1,4,3,1,0,0,3,0});REQUIRE(f.out[4]==0);CHECK(f.out[6]==1);
}

TEST_CASE("CPU load samples idle deltas with wrap and clamps delayed accounting") {
    core::CpuLoadSampler cpu;
    CHECK(cpu.sample(0xFFFFFFF0,{0xFFFFFFF0,0xFFFFFFF0})[0]==255);
    const auto load=cpu.sample(84,{34,64}); // elapsed 100; idle deltas 50,80
    CHECK(load[0]==50);CHECK(load[1]==20);
    CHECK(cpu.sample(184,{234,64})[0]==0); // delayed accounting exceeds interval
    CHECK(cpu.sample(184,{234,64})[0]==255); // no elapsed interval
}
TEST_CASE("Pure diagnostic counter bridge keeps instance identity") {
    core_os::native::resetRecordedDiag();
    const auto code=drivelink::protocol::defs::diag::codes::uart_comm::kCrcError;
    core_os::countDiag(code,3,2);core_os::countDiag(code,4,3);
    CHECK(core_os::native::counterTotal(code,2)==3);
    CHECK(core_os::native::counterTotal(code,3)==4);
    CHECK(core_os::native::counterTotal(code)==0);
}


TEST_CASE("SET_NAME validates the entire request before applying and GET_INFO exposes identity")
{
    Fixture f;
    constexpr auto v = drivelink::protocol::core_wire::kVersion;
    CHECK(f.call({v,1,1,10,3,'b','o','t'}) == 6); REQUIRE(f.out[4] == 0);
    CHECK(std::string(f.core.name()) == "bot"); CHECK(f.core.nvsDirty());
    for (const auto &request : {std::vector<uint8_t>{v,1,1,10},
            std::vector<uint8_t>{v,1,1,10,2,'x'},
            std::vector<uint8_t>{v,1,1,10,1,'x',0},
            std::vector<uint8_t>{v,1,1,10,1,0},
            std::vector<uint8_t>{v,1,1,10,2,0xC0,0xAF}}) {
        CHECK(f.service.handle(request, f.out) == 6);
        CHECK(f.out[4] == static_cast<uint8_t>(core::Result::InvalidArgument));
        CHECK(std::string(f.core.name()) == "bot");
    }
    f.core.params().setArmed(true);
    CHECK(f.call({v,1,1,10,0}) == 6); CHECK(f.out[4] == 0);
    CHECK(std::string(f.core.name()).empty());
    core::DeviceInfo info; info.device_id = {2,4,6,8,10,12}; info.image = "esp32s3-r8-xip";
    // As boot configures a device with quad PSRAM: only the psram group closed.
    core::CoreConfig quad_config;
    quad_config.closed_pin_groups = drivelink::hwcaps::pin_group::kPsram;
    core::Core quad{quad_config};
    REQUIRE(quad.init(mod_mock::kTypes).ok());
    REQUIRE(quad.boot(core::prepareBoot(f.store, drivelink::hwcaps::kBoardEsp32s3Devkit)).ok());
    core::CommandService service(quad, info);
    const std::array<uint8_t,4> request{v,1,1,1};
    const auto n = service.handle(request, f.out);
    // device id (7) | name (1) | link trial (4) | platform (9) | image (1 + 14) | closed groups (1)
    REQUIRE(n >= 37); CHECK(f.out[4] == 0);
    namespace p = drivelink::protocol;
    p::wire::Reader tail(f.out.data() + n - 37, 37);
    p::DeviceId id;
    REQUIRE(p::readDeviceId(tail, id));
    CHECK(id == info.device_id);
    CHECK(tail.readU8() == 0);
    CHECK(tail.readU32Le() == 0);
    const auto platform = p::readPlatformIdentity(tail);
    CHECK(platform.board_id == static_cast<uint16_t>(f.core.board().id));
    CHECK(platform.core_count == 2);
    CHECK(platform.hwcaps_hash == f.core.board().hash);
    p::ImageIdentity image;
    REQUIRE(p::readImageIdentity(tail, image));
    CHECK(image.imageName() == "esp32s3-r8-xip");
    CHECK(image.closed_groups == drivelink::hwcaps::pin_group::kPsram);
    CHECK(tail.done());
    // Without a descriptor the image is empty; the fixture core keeps CoreConfig's default, every group closed.
    core::CommandService plain(f.core, core::DeviceInfo{});
    const auto m = plain.handle(request, f.out);
    REQUIRE(m >= 2);
    CHECK(f.out[m - 2] == 0);
    CHECK(f.out[m - 1] == drivelink::hwcaps::pin_group::kAll);
}

// The command service's families and ops, their refusals and the order of their checks.
namespace {
namespace cw = drivelink::protocol::core_wire;
namespace pd = drivelink::protocol::defs;
using core::Detail;
using core::Result;
using Bytes = std::vector<uint8_t>;

struct Reply {
    size_t size;
    Result result;
    Detail detail;
    Bytes body;

    bool refused(Result r, Detail d) const { return size == cw::kResponseHeader && result == r && detail == d; }
    bool invalid(Detail d) const { return refused(Result::InvalidArgument, d); }
};

/// Sends one request; `cap` is the room for its reply.
template <class Op>
Reply ask(core::CommandService &service, pd::Family family, Op op, const Bytes &body = {}, size_t cap = 1024)
{
    Bytes request{cw::kVersion, 1, static_cast<uint8_t>(family), static_cast<uint8_t>(op)};
    request.insert(request.end(), body.begin(), body.end());
    std::array<uint8_t, 1024> out{};
    const size_t n = service.handle(request, {out.data(), cap});
    REQUIRE(n >= cw::kResponseHeader);
    return {n, static_cast<Result>(out[4]), static_cast<Detail>(out[5]), {out.begin() + cw::kResponseHeader, out.begin() + n}};
}

template <class Op>
Reply ask(Fixture &f, pd::Family family, Op op, const Bytes &body = {}, size_t cap = 1024)
{
    return ask(f.service, family, op, body, cap);
}

/// `ask` for one family of `f`.
struct Asker {
    Fixture &f;
    pd::Family family;
    template <class Op>
    Reply operator()(Op op, const Bytes &body = {}, size_t cap = 1024) const { return ask(f, family, op, body, cap); }
};

uint16_t u16(const Bytes &body, size_t at) { return static_cast<uint16_t>(body[at] | (body[at + 1] << 8)); }
uint32_t u32(const Bytes &body, size_t at) { return u16(body, at) | (static_cast<uint32_t>(u16(body, at + 2)) << 16); }

/// Every page of a list, read with `cap` bytes of room: the entries without the page headers.
/// `prefix` is the request up to its cursor. Checks the total and that each page makes progress.
template <class Op>
Bytes pages(core::CommandService &service, pd::Family family, Op op, const Bytes &prefix, size_t cap, size_t total)
{
    Bytes all;
    size_t cursor = 0, count = 0;
    do {
        Bytes body = prefix;
        body.push_back(static_cast<uint8_t>(cursor));
        body.push_back(static_cast<uint8_t>(cursor >> 8));
        const Reply page = ask(service, family, op, body, cap);
        REQUIRE(page.result == Result::Ok);
        REQUIRE(page.body.size() >= 5);
        CHECK(u16(page.body, 0) == total);
        count += page.body[4];
        const size_t next = u16(page.body, 2);
        REQUIRE((next == cw::kEnd || next == count));
        REQUIRE((next == cw::kEnd || next > cursor));
        all.insert(all.end(), page.body.begin() + 5, page.body.end());
        cursor = next;
    } while (cursor != cw::kEnd);
    CHECK(count == total);
    return all;
}

core::DeviceInfo benchImage()
{
    core::DeviceInfo info;
    info.bench_crash = true;
    return info;
}
} // namespace

TEST_CASE("Command service: unknown families and ops, and what System checks before an op")
{
    Fixture f;
    for (const uint8_t family : {uint8_t{0}, uint8_t{11}, uint8_t{255}}) {
        CAPTURE(family);
        CHECK(ask(f, static_cast<pd::Family>(family), 1).invalid(Detail::Unsupported));
        CHECK(ask(f, static_cast<pd::Family>(family), 1, {1, 2, 3}).invalid(Detail::Unsupported)); // the body isn't read
    }
    // System refuses trailing bytes before it looks at the op.
    CHECK(ask(f, pd::Family::System, 200).invalid(Detail::Unsupported));
    CHECK(ask(f, pd::Family::System, 200, {0}).invalid(Detail::BadValue));
    for (const auto op : {pd::SystemOp::GetInfo, pd::SystemOp::Arm, pd::SystemOp::Disarm, pd::SystemOp::AckFault,
                          pd::SystemOp::Save, pd::SystemOp::Revert, pd::SystemOp::FactoryReset, pd::SystemOp::Reboot,
                          pd::SystemOp::ExitSafeMode, pd::SystemOp::LinkConfirm, pd::SystemOp::RebootToLoader,
                          pd::SystemOp::GetTaskStats, pd::SystemOp::GetCrashRecord, pd::SystemOp::BenchCrash}) {
        CAPTURE(static_cast<int>(op));
        CHECK(ask(f, pd::Family::System, op, {0}).invalid(Detail::BadValue));
        CHECK(f.service.takeAfterReply() == core::AfterReply::None);
    }
    CHECK(ask(f, pd::Family::Layout, 6).invalid(Detail::Unsupported));
    CHECK(ask(f, pd::Family::Describe, 5, {0, 0}).invalid(Detail::Unsupported));
    CHECK(ask(f, pd::Family::Describe, 5).invalid(Detail::BadValue)); // its cursor is read first
    CHECK(ask(f, pd::Family::Param, 0, {0}).invalid(Detail::BadValue));
    CHECK(ask(f, pd::Family::Param, 4, {0}).invalid(Detail::BadValue));
    CHECK(ask(f, pd::Family::Action, 2).invalid(Detail::Unsupported));
}

TEST_CASE("Command service: BENCH_STALL checks its body, then the image, then the loop")
{
    Fixture f;
    core::CommandService bench(f.core, benchImage());
    constexpr auto op = pd::SystemOp::BenchStall;
    const Bytes longest{0, 0x10, 0x27}, too_long{0, 0x11, 0x27}; // 10,000 and 10,001 ms
    for (const Bytes &body : {Bytes{}, Bytes{0, 1}, Bytes{0, 1, 0, 0}, Bytes{0, 0, 0}, too_long}) {
        CHECK(ask(f, pd::Family::System, op, body).invalid(Detail::BadValue));
        CHECK(ask(bench, pd::Family::System, op, body).invalid(Detail::BadValue));
    }
    CHECK(ask(f, pd::Family::System, op, {9, 1, 0}).invalid(Detail::Unsupported));
    CHECK(ask(bench, pd::Family::System, op, {9, 1, 0}).invalid(Detail::LoopMismatch));
    // Accepted: the loop stalls in its next tick, which nothing runs here.
    CHECK(ask(bench, pd::Family::System, op, longest).refused(Result::Ok, Detail::None));
}

TEST_CASE("Command service: GET_TASK_STATS lists the loops, then the heap; GET_CRASH_RECORD the last reset")
{
    namespace p = drivelink::protocol;
    Fixture f;
    const Reply stats = ask(f, pd::Family::System, pd::SystemOp::GetTaskStats);
    REQUIRE(stats.result == Result::Ok);
    p::wire::Reader r(stats.body.data(), stats.body.size());
    REQUIRE(r.readU8() == 2); // the native backend has no fixed task
    for (const uint8_t loop : {uint8_t{0}, uint8_t{1}}) {
        p::TaskStats row;
        REQUIRE(p::readTaskStats(r, row));
        CHECK(row.kind == p::TaskKind::Loop);
        CHECK(row.loop == loop);
        CHECK(row.free_stack == 0);
        CHECK(row.placement.cpu == p::kUnknownPlacement);
    }
    p::HeapStats heap;
    REQUIRE(p::readHeapStats(r, heap));
    CHECK(heap == p::HeapStats{});
    CHECK(r.done());
    CHECK(ask(f, pd::Family::System, pd::SystemOp::GetTaskStats, {}, stats.size).result == Result::Ok);
    CHECK(ask(f, pd::Family::System, pd::SystemOp::GetTaskStats, {}, stats.size - 1).invalid(Detail::BufferTooSmall));

    const Reply crash = ask(f, pd::Family::System, pd::SystemOp::GetCrashRecord);
    CHECK(crash.result == Result::Ok);
    CHECK(crash.body == Bytes{0, 0}); // reset reason 0, no crash
    CHECK(ask(f, pd::Family::System, pd::SystemOp::GetCrashRecord, {}, 7).invalid(Detail::BufferTooSmall));
}

TEST_CASE("Command service: BENCH_CRASH and REBOOT_TO_LOADER act after the reply, on images that have them")
{
    Fixture f;
    core::DeviceInfo info = benchImage();
    info.rom_loader = true;
    core::CommandService bench(f.core, info);
    CHECK(ask(f, pd::Family::System, pd::SystemOp::BenchCrash).invalid(Detail::Unsupported));
    CHECK(ask(f, pd::Family::System, pd::SystemOp::RebootToLoader).invalid(Detail::Unsupported));
    CHECK(f.service.takeAfterReply() == core::AfterReply::None);
    CHECK(ask(bench, pd::Family::System, pd::SystemOp::BenchCrash).refused(Result::Ok, Detail::None));
    CHECK(bench.takeAfterReply() == core::AfterReply::Crash);
    CHECK(bench.takeAfterReply() == core::AfterReply::None);
    CHECK(ask(bench, pd::Family::System, pd::SystemOp::RebootToLoader).refused(Result::Ok, Detail::None));
    CHECK(bench.takeAfterReply() == core::AfterReply::RebootToLoader);

    // Armed: BENCH_CRASH asks the image first, REBOOT_TO_LOADER the arm state.
    f.core.params().setArmed(true);
    CHECK(ask(bench, pd::Family::System, pd::SystemOp::BenchCrash).refused(Result::Armed, Detail::LockedWhileArmed));
    CHECK(ask(f, pd::Family::System, pd::SystemOp::BenchCrash).invalid(Detail::Unsupported));
    CHECK(ask(f, pd::Family::System, pd::SystemOp::RebootToLoader).refused(Result::Armed, Detail::LockedWhileArmed));
    CHECK(bench.takeAfterReply() == core::AfterReply::None);
}

TEST_CASE("Command service: SAVE, REVERT, DISARM and FACTORY_RESET reach the core")
{
    Fixture f;
    const Asker system{f, pd::Family::System};
    CHECK(system(pd::SystemOp::Revert).refused(Result::NotFound, Detail::NoSavedConfig));
    REQUIRE(f.core.setName("bot").ok());
    CHECK(f.core.nvsDirty());
    CHECK(system(pd::SystemOp::Save).refused(Result::Ok, Detail::None));
    CHECK_FALSE(f.core.nvsDirty());
    REQUIRE(f.core.setName("other").ok());
    CHECK(system(pd::SystemOp::Revert).refused(Result::Ok, Detail::None));
    CHECK(std::string(f.core.name()) == "bot");
    CHECK(f.service.takeAfterReply() == core::AfterReply::None);

    const uint32_t generation = f.core.disarmGeneration();
    CHECK(system(pd::SystemOp::Disarm).refused(Result::Ok, Detail::None));
    CHECK(f.core.disarmGeneration() != generation);

    // Only a reset that worked reboots.
    f.core.params().setArmed(true);
    CHECK(system(pd::SystemOp::FactoryReset).refused(Result::Armed, Detail::None));
    CHECK(f.service.takeAfterReply() == core::AfterReply::None);
    CHECK(system(pd::SystemOp::Save).refused(Result::Armed, Detail::None));
    f.core.params().setArmed(false);
    CHECK(system(pd::SystemOp::FactoryReset).refused(Result::Ok, Detail::None));
    CHECK(f.service.takeAfterReply() == core::AfterReply::Reboot);
    CHECK(system(pd::SystemOp::Revert).refused(Result::NotFound, Detail::NoSavedConfig));
}

TEST_CASE("Command service: GET_INFO's flags, and a reply that fits whole or not at all")
{
    testmod::reset();
    core_os::KvStore store;
    // GPIO 19 is the S3's USB: the saved layout is invalid.
    testmod::writeLayout(store, {{testmod::act::kTypeId, 0, 0, "a", {{testmod::act::kPin, 19}}}});
    const auto flagsOf = [](core::Core &c) {
        core::CommandService service(c, {});
        const Reply info = ask(service, pd::Family::System, pd::SystemOp::GetInfo);
        REQUIRE(info.result == Result::Ok);
        const size_t version = u16(info.body, 1), build_id = u16(info.body, 3 + version);
        return info.body.at(1U + 2U + version + 2U + build_id + 4U + 4U + 2U + 1U);
    };
    {
        core::Core c{core::CoreConfig{}};
        REQUIRE(testmod::bootCore(c, store).ok());
        CHECK(flagsOf(c) == (2 | 4)); // invalid, loaded from NVS
        uint8_t instance = 0;
        REQUIRE(c.addInstance(testmod::fx::kTypeId, 0, "b", instance).ok());
        CHECK(flagsOf(c) == (1 | 2 | 4)); // a reboot is pending
    }
    core_os::native::setResetWasCrash(true);
    core_os::storeCrashCount(2);
    core::Core safe{core::CoreConfig{}};
    REQUIRE(testmod::bootCore(safe, store).ok());
    CHECK(flagsOf(safe) == (2 | 4 | 8)); // safe mode
    testmod::reset();

    Fixture f;
    const Reply whole = ask(f, pd::Family::System, pd::SystemOp::GetInfo);
    CHECK(flagsOf(f.core) == 0);
    for (size_t cap = cw::kResponseHeader; cap < whole.size; ++cap) {
        CAPTURE(cap);
        CHECK(ask(f, pd::Family::System, pd::SystemOp::GetInfo, {}, cap).invalid(Detail::BufferTooSmall));
    }
    CHECK(ask(f, pd::Family::System, pd::SystemOp::GetInfo, {}, whole.size).body == whole.body);
}

TEST_CASE("Command service: GET_INFO gives each loop with its ID and its rate")
{
    namespace lp = pd::loop;
    core_os::KvStore store;
    core::Core c{core::CoreConfig{}};
    testmod::reset();
    REQUIRE(testmod::bootCore(c, store).ok());
    // The ID of the loop that goes stays free, so the other's isn't its place in the list.
    uint8_t gone = 0, id = 0;
    REQUIRE(c.addInstance(pd::kLoopTypeId, core::kNoLoop, "gone", gone).ok());
    REQUIRE(c.addInstance(pd::kLoopTypeId, core::kNoLoop, "extra", id).ok());
    REQUIRE(c.removeInstance(pd::kLoopTypeId, gone).ok());
    REQUIRE(module_test::setNow(c, {{{pd::kLoopTypeId, id, lp::kRateHz}, 250}}).accepted());
    REQUIRE(c.save().ok());
    core::Core next{core::CoreConfig{}};
    testmod::reset();
    REQUIRE(testmod::bootCore(next, store).ok());
    core::CommandService service(next, {});
    const Reply info = ask(service, pd::Family::System, pd::SystemOp::GetInfo);
    REQUIRE(info.result == Result::Ok);
    size_t at = 1;
    at += 2U + u16(info.body, at);          // version
    at += 2U + u16(info.body, at) + 12U;    // build ID, then up to the flags
    const size_t loops = info.body.at(at++);
    CHECK(loops == next.loopCount());
    bool found = false;
    for (size_t i = 0; i < loops; ++i) {
        const uint8_t loop = info.body.at(at++);
        at += 2U + u16(info.body, at);
        CHECK(u32(info.body, at) == testmod::getParam(next, pd::kLoopTypeId, loop, lp::kRateHz));
        if (loop == id) { found = true; CHECK(u32(info.body, at) == 250); }
        at += 5U;
    }
    CHECK(found);
}

TEST_CASE("Command service: LIST_INSTANCES pages; ADD, REMOVE, SET_LABEL and DISCARD report the first failed check")
{
    Fixture f;
    const Asker layout{f, pd::Family::Layout};
    CHECK(layout(pd::LayoutOp::ListInstances, {0, 0}).invalid(Detail::BadValue));
    CHECK(layout(pd::LayoutOp::ListInstances, {0, 0, 0, 0}).invalid(Detail::BadValue));
    CHECK(layout(pd::LayoutOp::ListInstances, {2, 0, 0}).invalid(Detail::BadValue));
    CHECK(layout(pd::LayoutOp::ListInstances, {0, 3, 0}).invalid(Detail::BadValue)); // past the end
    CHECK(layout(pd::LayoutOp::ListInstances, {0, 2, 0}).body == Bytes{2, 0, 0xFF, 0xFF, 0}); // at it
    // The two factory loops, whole or one by one. View 1 is the same layout until something is pending.
    const Bytes loops = pages(f.service, pd::Family::Layout, pd::LayoutOp::ListInstances, {0}, 1024, 2);
    CHECK(pages(f.service, pd::Family::Layout, pd::LayoutOp::ListInstances, {0}, 6 + 5 + 13, 2) == loops);
    CHECK(pages(f.service, pd::Family::Layout, pd::LayoutOp::ListInstances, {1}, 1024, 2) == loops);
    CHECK(layout(pd::LayoutOp::ListInstances, {0, 0, 0}, 6 + 5 + 12).invalid(Detail::BufferTooSmall)); // no room for one

    const auto add = pd::LayoutOp::AddInstance;
    CHECK(layout(add, {200, 0, 0}).invalid(Detail::BadLabel)); // before the type
    CHECK(layout(add, {200, 0, 1, 'a'}).invalid(Detail::UnknownType));
    CHECK(layout(add, {200, 0, 1, 'a'}, 6).invalid(Detail::UnknownType)); // before the room for the reply
    CHECK(layout(add, {112, 9, 1, 'a'}).invalid(Detail::LoopMismatch));
    CHECK_FALSE(f.core.pendingLayout().active());
    CHECK(layout(add, {112, 0, 1, 'a'}).body == Bytes{0});
    const Bytes pending = pages(f.service, pd::Family::Layout, pd::LayoutOp::ListInstances, {1}, 1024, 3);
    CHECK(Bytes(pending.end() - 7, pending.end()) == Bytes{112, 0, 0, 0xFF, 1, 0, 'a'});
    CHECK(pages(f.service, pd::Family::Layout, pd::LayoutOp::ListInstances, {0}, 1024, 2) == loops);

    const auto label = pd::LayoutOp::SetLabel;
    CHECK(layout(label, {112, 0, 1, 'b'}).refused(Result::Ok, Detail::None));
    CHECK(std::string(f.core.pendingLayout().entries().back().label) == "b");
    CHECK(layout(label, {112, 0}).invalid(Detail::BadLabel));
    CHECK(layout(label, {112, 0, 2, 'b', 0}).invalid(Detail::BadLabel));
    CHECK(layout(label, {112, 0, 1, 'c', 'd'}).invalid(Detail::BadLabel));
    CHECK(layout(label, {112, 9, 1, 'c'}).detail == Detail::UnknownRef);

    const auto remove = pd::LayoutOp::RemoveInstance;
    CHECK(layout(remove, {112}).invalid(Detail::BadValue));
    CHECK(layout(remove, {112, 0, 0}).invalid(Detail::BadValue));
    CHECK(layout(remove, {112, 9}).detail == Detail::UnknownRef);
    CHECK(f.core.pendingLayout().entries().size() == 3);
    CHECK(layout(remove, {112, 0}).refused(Result::Ok, Detail::None));
    CHECK(f.core.pendingLayout().entries().size() == 2);

    CHECK(layout(pd::LayoutOp::DiscardPending, {0}).invalid(Detail::BadValue));
    CHECK(f.core.pendingLayout().active());
    CHECK(layout(pd::LayoutOp::DiscardPending, {}).refused(Result::Ok, Detail::None));
    CHECK_FALSE(f.core.pendingLayout().active());
}

TEST_CASE("Command service: DESCRIBE pages the types, an enum and the diagnostic codes")
{
    Fixture f;
    const Asker describe{f, pd::Family::Describe};
    const size_t type_count = 2U + mod_mock::kTypes.size(); // and the system and the loop
    Bytes types;
    std::vector<const pd::TypeDesc *> served{&pd::system::kDesc, &pd::loop::kDesc};
    for (const auto *type : f.core.registry().types()) { served.push_back(&type->desc); }
    std::sort(served.begin(), served.end(), [](const auto *a, const auto *b) { return a->type_id < b->type_id; });
    const auto append = [](Bytes &out, std::string_view name) {
        out.push_back(static_cast<uint8_t>(name.size()));
        out.push_back(static_cast<uint8_t>(name.size() >> 8));
        out.insert(out.end(), name.begin(), name.end());
    };
    for (const auto *type : served) {
        types.push_back(type->type_id);
        types.push_back(type->loops);
        append(types, type->name);
    }
    CHECK(pages(f.service, pd::Family::Describe, pd::DescribeOp::GetTypes, {}, 1024, type_count) == types);
    CHECK(pages(f.service, pd::Family::Describe, pd::DescribeOp::GetTypes, {}, 64, type_count) == types);

    Bytes codes;
    for (const auto &code : pd::diag::kCodeTable) {
        const auto id = static_cast<uint16_t>(code.code);
        codes.insert(codes.end(), {static_cast<uint8_t>(code.source), static_cast<uint8_t>(id), static_cast<uint8_t>(id >> 8),
                                   static_cast<uint8_t>(code.severity), static_cast<uint8_t>(code.kind),
                                   static_cast<uint8_t>((code.clears ? 1 : 0) | (code.blocks_arm ? 2 : 0) | (code.disarms ? 4 : 0))});
        append(codes, code.name);
    }
    CHECK(pages(f.service, pd::Family::Describe, pd::DescribeOp::GetCodes, {}, 1024, pd::diag::kCodeTable.size()) == codes);

    // The first enum of any type: the loop's core.
    const auto *item = pd::findItem(pd::loop::kDesc, pd::loop::kCore);
    REQUIRE(item != nullptr);
    REQUIRE(item->enum_values.size() > 1);
    Bytes values;
    for (const auto &value : item->enum_values) {
        values.push_back(value.value);
        append(values, value.name);
    }
    const Bytes core_enum{pd::kLoopTypeId, static_cast<uint8_t>(pd::loop::kCore), static_cast<uint8_t>(pd::loop::kCore >> 8)};
    CHECK(pages(f.service, pd::Family::Describe, pd::DescribeOp::GetEnum, core_enum, 1024, item->enum_values.size()) == values);

    CHECK(describe(pd::DescribeOp::GetTypes, {0}).invalid(Detail::BadValue));
    CHECK(describe(pd::DescribeOp::GetTypes, {0, 0, 0}).invalid(Detail::BadValue));
    CHECK(describe(pd::DescribeOp::GetTypes, {static_cast<uint8_t>(type_count + 1), 0}).invalid(Detail::BadValue)); // past the end
    CHECK(describe(pd::DescribeOp::GetTypes, {static_cast<uint8_t>(type_count), 0}).body.back() == 0);              // at it
    CHECK(describe(pd::DescribeOp::GetTypes, {0, 0}, 6 + 5 + 4).invalid(Detail::BufferTooSmall)); // no room for one
    CHECK(describe(pd::DescribeOp::GetItems, {200, 0, 0}).invalid(Detail::UnknownType));
    CHECK(describe(pd::DescribeOp::GetEnum, {200, 0, 0, 0, 0}).invalid(Detail::UnknownRef));
    CHECK(describe(pd::DescribeOp::GetEnum, {pd::kLoopTypeId, 0xFF, 0xFF, 0, 0}).invalid(Detail::UnknownRef));
    // An item without an enum has none to list.
    CHECK(describe(pd::DescribeOp::GetEnum, {pd::kLoopTypeId, pd::loop::kRateHz, 0, 0, 0}).body == Bytes{0, 0, 0xFF, 0xFF, 0});
}

TEST_CASE("Command service: GET and SET check the count, an update in progress, then the room for the reply")
{
    Fixture f;
    const Asker param{f, pd::Family::Param};
    const Bytes rate{1, pd::kLoopTypeId, 0, 1, 0}; // one ref: loop 0's rate_hz
    Bytes set = rate;
    set.insert(set.end(), {0xE8, 3, 0, 0});
    CHECK(param(pd::ParamOp::Get, {}).invalid(Detail::BadValue));
    CHECK(param(pd::ParamOp::Get, {1}).invalid(Detail::BadValue));
    CHECK(param(pd::ParamOp::Get, Bytes(1 + 4 * 65, 65)).invalid(Detail::BadValue)); // 64 entries at most
    CHECK(param(pd::ParamOp::Get, {0}).body == Bytes{0});
    CHECK(param(pd::ParamOp::Get, {0}, 6).invalid(Detail::BufferTooSmall));
    CHECK(param(pd::ParamOp::Get, rate).body == Bytes{1, 0xE8, 3, 0, 0});
    CHECK(param(pd::ParamOp::Get, rate, 6 + 5).result == Result::Ok);
    CHECK(param(pd::ParamOp::Get, rate, 6 + 4).invalid(Detail::BufferTooSmall));
    CHECK(param(pd::ParamOp::GetPending, rate).body == Bytes{1, 0xE8, 3, 0, 0});
    CHECK(param(pd::ParamOp::Get, {1, 200, 0, 1, 0}).invalid(Detail::UnknownRef));

    REQUIRE(f.core.ota().begin(4096, {}).ok());
    CHECK(param(pd::ParamOp::Set, set, 6).refused(Result::Busy, Detail::OtaActive)); // before the room
    CHECK(param(pd::ParamOp::Set, rate).invalid(Detail::BadValue));                   // after the count
    CHECK(param(pd::ParamOp::Get, rate).result == Result::Ok);
    REQUIRE(f.core.ota().abort().ok());
    CHECK(param(pd::ParamOp::Set, set, 6).invalid(Detail::BufferTooSmall));
}

TEST_CASE("Command service: RUN returns an action's values and data, and needs room for both first")
{
    Fixture f;
    uint8_t instance = 255;
    REQUIRE(f.core.addInstance(pd::actuator_mock::kTypeId, 0, "motor", instance).ok());
    REQUIRE(f.core.save().ok());
    core::Core running{core::CoreConfig{}};
    module_test::boot(running, f.store, mod_mock::kTypes);
    // Slow loops: the wait for a tick is then longer than a scheduler's delay.
    REQUIRE(module_test::setNow(running, {{{pd::kLoopTypeId, 0, pd::loop::kRateHz}, 100}}).ok());
    REQUIRE(running.start().ok());
    core::CommandService service(running, {});
    // The request of item `id` of mock motor 0, with `blob`.
    const auto request = [](uint16_t id, const Bytes &blob) {
        Bytes body{pd::actuator_mock::kTypeId, 0, static_cast<uint8_t>(id), static_cast<uint8_t>(id >> 8)};
        body.resize(4 + 16);
        body.push_back(static_cast<uint8_t>(blob.size()));
        body.push_back(static_cast<uint8_t>(blob.size() >> 8));
        body.insert(body.end(), blob.begin(), blob.end());
        return body;
    };
    // A late loop answers Withdrawn, which had no effect: only that is repeated.
    const auto act = [&](const Bytes &body, size_t cap = 1024) {
        Reply reply = ask(service, pd::Family::Action, pd::ActionOp::Run, body, cap);
        for (int i = 0; i < 100 && reply.detail == Detail::Withdrawn; ++i) {
            reply = ask(service, pd::Family::Action, pd::ActionOp::Run, body, cap);
        }
        return reply;
    };
    namespace mock = pd::actuator_mock;
    constexpr size_t kNoData = 6 + 16 + 2;
    CHECK(act(request(mock::kDrive, {}), kNoData).body == Bytes(18, 0)); // at rest
    CHECK(act(request(mock::kDrive, {}), kNoData - 1).invalid(Detail::BufferTooSmall));

    Bytes echoed(18, 0);
    echoed[16] = 3;
    echoed.insert(echoed.end(), {1, 2, 3});
    CHECK(act(request(mock::kReset, {1, 2, 3}), kNoData + core::kActionBlobBytes).body == echoed);
    CHECK(act(request(mock::kReset, {1, 2, 3}), kNoData + core::kActionBlobBytes - 1).invalid(Detail::BufferTooSmall));
    CHECK(act(request(mock::kReset, Bytes(core::kActionBlobBytes, 7))).body.size() == 18 + core::kActionBlobBytes);
    CHECK(act(request(mock::kReset, Bytes(core::kActionBlobBytes + 1, 7))).invalid(Detail::BadValue));
    CHECK(act(request(mock::kDrive, {1})).invalid(Detail::BadValue)); // it takes no data

    Bytes unknown = request(mock::kDrive, {});
    unknown[1] = 9; // no such instance
    CHECK(act(unknown, kNoData).refused(Result::NotFound, Detail::UnknownRef));
    CHECK(act(request(0x7777, {}), kNoData).refused(Result::NotFound, Detail::UnknownRef));
    running.stop();
}
