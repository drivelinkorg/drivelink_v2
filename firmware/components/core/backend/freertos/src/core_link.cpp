#include "core/core_link.hpp"
#include <algorithm>
#include <optional>
#include <atomic>
#include "core/command_service.hpp"
#include "core_link_platform.hpp"
#include "core_link_platform_config.hpp"
#include "core_os/boot_info.hpp"
#include "core_os/clock.hpp"
#include "core_os/device_identity.hpp"
#include "core_os/periodic_task.hpp"
#include "drivelink/link.hpp"
#include "rtos_sync.hpp"
#include "diag.hpp"

namespace core {
namespace msg=drivelink::protocol::defs::msg;
namespace {
using drivelink::link::Link;
using LinkResult = drivelink::link::Result;
using RxFrame = drivelink::link::RxFrame;
using CommandFrame = drivelink::link::FrameBuffer<platform::kMaxPayload>;
struct QueuedCommand {
    CommandFrame frame;
    uint32_t disarm_generation;
};

drivelink::protocol::DeviceId wireDeviceId(const core_os::DeviceIdentity& identity)
{
    drivelink::protocol::DeviceId result{};
    if (identity.id_size <= identity.id.size()) {
        result.assign(std::span{identity.id}.first(identity.id_size));
    }
    return result;
}
}
static_assert(platform::kMaxPayload>=defs::kDescriptorMinPayload,"receive limit cannot hold a complete descriptor");
struct CoreLink::Impl {
    Core &core; Link &uart; CommandService service;
    std::array<uint8_t, platform::kCommandQueueDepth * sizeof(QueuedCommand)> queue_bytes{};
    rtos_util::Queue queue{queue_bytes, sizeof(QueuedCommand)};
    QueuedCommand incoming{}; // RX callback scratch, off the RX task's stack
    drivelink::link::CallbackRegistration registration;
    drivelink::link::CallbackRegistration disarm_registration;
    drivelink::link::CallbackRegistration time_registration;
    std::array<drivelink::link::CallbackRegistration, defs::kCmdGroupChannelCount> command_registrations;
    std::array<uint8_t, kGroupStreamBytes> group_stream{};
    std::array<uint8_t, kCaptureDoneEventBytes> event{};
    core_os::PeriodicTask task;
    QueuedCommand command{};
    std::array<uint8_t,platform::kMaxPayload> reply{};
    std::array<uint8_t,19 + 5*kMaxLoops> status{};
    uint16_t counter=0;
    int64_t next_status=0;
    bool valid=false;
    std::atomic<bool> progressed{false};
    Impl(Core &c, Link &u, const core_os::DeviceIdentity& identity) : core(c), uart(u),
        service(c,{identity.firmware_version, identity.build_id.data(), platform::kMaxPayload, platform::kBenchCrash,
        static_cast<uint8_t>(std::min<size_t>(platform::kCommandQueueDepth,drivelink::protocol::kOtaWindow)),wireDeviceId(identity),true,
        identity.image.data()}) {}
    static bool connectionOpen(const void *ctx, uint32_t connection) {
        return static_cast<const Link *>(ctx)->connectionOpen(connection);
    }
    void run() {
        // A command from a closed connection executes nothing and has no reply
        // (multi_controller/D-114): handle() returns 0 for it.
        const auto &frame = command.frame;
        const auto n=queue.receive(&command)
            ? service.handle({frame.payload.data(), frame.header.len},reply,
                             ConnectionGuard{&Impl::connectionOpen, &uart, frame.header.connection},
                             command.disarm_generation)
            : std::optional<size_t>{};
        if (n && *n==0) {
            DIAG_COUNT(diag::codes::core::kResponseDropped);
        } else if (n) {
            drivelink::link::TxReceipt receipt{};
            auto err=uart.sendResponse(frame.header,msg::kCoreResponse,reply.data(),*n,false,&receipt);
            for(unsigned i=0;err==LinkResult::NoMemory && i<100;++i) {
                rtos_util::delayTicks(1);err=uart.sendResponse(frame.header,msg::kCoreResponse,reply.data(),*n,false,&receipt);
            }
            if(err!=LinkResult::Ok) { DIAG_COUNT(diag::codes::core::kResponseDropped); }
            const auto after=service.takeAfterReply();
            if(after!=AfterReply::None && err==LinkResult::Ok) {
                if(uart.waitForDelivery(receipt,1000)!=LinkResult::Ok) { return; }
                if(after==AfterReply::Crash) { platform::benchCrash(); }
                if(after==AfterReply::CommitAndReboot && !core.ota().commit().ok()) {
                    return;
                }
                if (after == AfterReply::RebootToLoader) {
                    platform::prepareRebootToLoader();
                }
                core_os::reboot();
            }
        }
        // Events are reliable frames: the command pool, retried briefly.
        const auto send_event=[this](size_t size) {
            auto err=uart.sendEvent(msg::kCoreEvent,event.data(),size);
            for(unsigned i=0;err==LinkResult::NoMemory && i<100;++i) { rtos_util::delayTicks(1);err=uart.sendEvent(msg::kCoreEvent,event.data(),size); }
            if(err!=LinkResult::Ok) { DIAG_COUNT(diag::codes::core::kResponseDropped); }
        };
        if (const auto bytes=captureDoneEvent(core,event); bytes) { send_event(bytes); }
        for (size_t i=0; i<core.loopCapacity(); ++i) {
            const auto bytes=testgenDoneEvent(core,event); if (!bytes) { break; }
            send_event(bytes);
        }
        for (size_t i=0;i<core.groups().capacity(GroupKind::Subscription);++i) {
            const auto bytes=core.groups().takeStream(static_cast<uint8_t>(i),group_stream);
            if (bytes) {
                const auto err=uart.sendData(static_cast<uint8_t>(defs::kSubGroupChannelFirst+i),group_stream.data(),bytes);
                if(err!=LinkResult::Ok && err!=LinkResult::Timeout) { DIAG_COUNT(diag::codes::core::kResponseDropped); }
            }
        }
        const auto now=core_os::nowUs();
        if(core.serviceLink(now)) {
            // Unconfirmed link trial: the report has left or never will.
            (void)uart.waitTxIdle(1000);core_os::reboot();
        }
        if(now<next_status) { return; }
        const Ref rate{0,0,3};uint32_t hz=10;
        (void)core.params().get({&rate,1},{&hz,1}); // a failed read keeps 10 Hz
        next_status=now+1000000/hz;
        drivelink::protocol::wire::Writer w(status.data(),status.size());
        w.appendU8(drivelink::protocol::core_wire::kVersion);w.appendU8(0);w.appendU16Le(counter++);w.appendU64Le(static_cast<uint64_t>(now));
        w.appendU8(static_cast<uint8_t>(core.armStatus()));
        w.appendU8((core.armStatus()==ArmStatus::Fault?1:0)|(core.blocksArm()?2:0)|
            (core.pendingReboot()?4:0)|(core.nvsDirty()?8:0)|(core.safeMode()?32:0)|captureStatusBits(core)|testgenStatusBits(core));
        w.appendU8(diag::activeErrorCount());
        const std::array<uint8_t,2> load=platform::sampleCpuLoad(now);
        w.appendU8(load[0]);w.appendU8(load[1]);
        w.appendU8(static_cast<uint8_t>(core.loopCount()));
        for(size_t i=0;i<core.loopCapacity();++i) {
            const auto *loop=core.loopAt(i);if (!loop) { continue; }
            w.appendU8(loop->id());w.appendU32Le(loop->stats().overruns);
        }
        w.appendU8(static_cast<uint8_t>(core.lastDisarmReason()));
        (void)uart.sendData(msg::kStatusStream,status.data(),w.size());
    }
};
CoreLink::CoreLink(Core &core, Link &uart)
    : m_impl(std::make_unique<Impl>(core, uart, core_os::deviceIdentity()))
{
    const auto& identity = core_os::deviceIdentity();
    if (identity.error != core_os::kOk || identity.id_size == 0 || identity.id_size > identity.id.size()) {
        return;
    }
    if (uart.maxPayload() != platform::kMaxPayload) {
        return;
    }
    auto &d = *m_impl;
    auto err=uart.openStream(msg::kStatusStream,d.status.size());
    if(err!=LinkResult::Ok) { return; }
    auto *impl=&d;
    err=drivelink::link::registerTimeResponder(uart, d.time_registration, [](drivelink::link::TimeReplyError error) {
        if (error == drivelink::link::TimeReplyError::BadRequest) {
            DIAG_COUNT(diag::codes::core::kBadTimeRequest);
        } else {
            DIAG_COUNT(diag::codes::core::kResponseDropped);
        }
    });
    if(err!=LinkResult::Ok) { return; }
    err=uart.registerCallback(msg::kDisarm, [impl](const RxFrame &f) {
        std::array<uint8_t, 6> reply{};
        const auto n = fastDisarm(impl->core, {f.payload, f.len}, reply);
        if (impl->uart.sendResponse(f, msg::kCoreResponse, reply.data(), n) != LinkResult::Ok) { DIAG_COUNT(diag::codes::core::kResponseDropped); }
    }, d.disarm_registration);
    if(err!=LinkResult::Ok) { return; }
    for (size_t i=0;i<core.groups().capacity(GroupKind::Subscription);++i) {
        err=uart.openStream(static_cast<uint8_t>(defs::kSubGroupChannelFirst+i),12+4*core.groups().entryCapacity());
        if(err!=LinkResult::Ok) { return; }
    }
    for (size_t i=0;i<core.groups().capacity(GroupKind::Command);++i) {
        err=uart.registerCallback(static_cast<uint8_t>(defs::kCmdGroupChannelFirst+i),
            [impl,i](const RxFrame &f) {
                impl->core.groups().receiveCommand(static_cast<uint8_t>(i),{f.payload,f.len},core_os::nowUs());
            },d.command_registrations[i]);
        if(err!=LinkResult::Ok) { return; }
    }
    err=uart.registerCallback(msg::kCoreCommand,[impl](const RxFrame &f) {
        if (f.len >= 4 && f.payload[2] == static_cast<uint8_t>(defs::Family::System) &&
            f.payload[3] == static_cast<uint8_t>(defs::SystemOp::Disarm)) {
            std::array<uint8_t, 6> reply{};
            const auto n=fastDisarm(impl->core, {f.payload, f.len}, reply);
            if(impl->uart.sendResponse(f,msg::kCoreResponse,reply.data(),n)!=LinkResult::Ok) { DIAG_COUNT(diag::codes::core::kResponseDropped); }
            return;
        }
        auto &incoming = impl->incoming;
        incoming.disarm_generation = impl->core.disarmGeneration();
        incoming.frame.header = {f.len, f.msg_type, 0, f.connection};
        std::copy_n(f.payload, f.len, incoming.frame.payload.data());
        if (impl->queue.send(&incoming)) { return; }
        DIAG_COUNT(diag::codes::core::kCommandDropped);
        drivelink::protocol::core_wire::Header h;
        drivelink::protocol::wire::Reader r(f.payload,f.len);
        drivelink::protocol::core_wire::decodeHeader(r,h);
        uint8_t out[6]{};drivelink::protocol::wire::Writer w(out,sizeof(out));
        drivelink::protocol::core_wire::response(w,h,Result::Busy,Detail::StagingBusy);
        if(impl->uart.sendResponse(f,msg::kCoreResponse,out,w.size())!=LinkResult::Ok) { DIAG_COUNT(diag::codes::core::kResponseDropped); }
    },d.registration);
    if(err!=LinkResult::Ok) { return; }
    d.task.setSupervised(platform::kCommandTaskSupervised);
    const auto task_error=d.task.start("core_cfg",platform::kCommandTaskStack,platform::kCommandTaskPriority,0,1000,
        [](void *ctx,uint32_t) {
            auto &worker = *static_cast<Impl *>(ctx);
            worker.run();
            worker.progressed.store(true, std::memory_order_release);
        },impl);
    if (task_error != core_os::kOk) { return; }
    d.valid=true;
}
CoreLink::~CoreLink() { m_impl->time_registration.reset(); m_impl->disarm_registration.reset();for(auto &r:m_impl->command_registrations) { r.reset(); } m_impl->registration.reset();m_impl->task.stop();}
size_t CoreLink::ramBytes() {
    return sizeof(Impl)+platform::kCommandTaskStack+Link::streamSlotBytes(sizeof(Impl::status));
}
bool CoreLink::isValid() const { return m_impl->valid; }
bool CoreLink::hasProgressed() const { return m_impl->progressed.load(std::memory_order_acquire); }
uint32_t CoreLink::stackHighWater() const { return m_impl->task.stackHighWaterMark(); }
}
