#include "build_info.hpp"
#include "core/command_service.hpp"
#include "core/link_settings.hpp"
#include "core_os/boot_info.hpp"
#include "core_os/clock.hpp"
#include "core_os/diag_sink.hpp"
#include "core_os/realtime.hpp"
#include "core_os/native_boot.hpp"
#include "core_os/native_diag.hpp"
#include "core_os/native_file.hpp"
#include "core_os/native_kv.hpp"
#include "diag_table.hpp"
#include "drivelink/client.hpp"
#include "drivelink/hwcaps/gen/boards.hpp"
#include "core_os/native_ota.hpp"
#include "core_os/native_task.hpp"
#include "drivelink/aux_common/identity.hpp"
#include "drivelink/protocol/framing.hpp"
#include "drivelink/protocol/identity_codec.hpp"
#include "drivelink/protocol/time_codec.hpp"
#include "drivelink/protocol/scanner.hpp"
#include "board_models.hpp"
#include "motor_axes.hpp"
#include "motor_plant.hpp"
#include "pin_drive_sim.hpp"
#include "bus_sim.hpp"
#include "i2c_master_sim.hpp"
#include "spi_master_sim.hpp"
#include <algorithm>
#include <array>
#include <asio.hpp>
#include <cmath>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <string_view>
#include <utility>
#ifdef _WIN32
#include <windows.h>
#include <timeapi.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <termios.h>
#include <unistd.h>
#endif

namespace
{
namespace p = drivelink::protocol;
namespace msg = p::defs::msg;
namespace dp = diag::protocol;
using drivelink::Bytes;

bool environmentFlag(const char *name)
{
    const auto *value = std::getenv(name);
    return value != nullptr && std::string_view(value) == "1";
}
#ifdef _WIN32
// Native loops wait on steady-clock deadlines. Request process-local 1 ms
// waits rather than relying on the desktop/runner's coarse default quantum.
// Keep this alive outside Server so all core threads stop before release.
struct TimerResolution
{
    TimerResolution()
    {
        if (timeBeginPeriod(1) != TIMERR_NOERROR)
        {
            throw std::runtime_error("cannot request 1 ms Windows timer resolution");
        }
    }
    ~TimerResolution() { timeEndPeriod(1); }
    TimerResolution(const TimerResolution &) = delete;
    TimerResolution &operator=(const TimerResolution &) = delete;
};
#endif
struct DirectoryLock
{
#ifdef _WIN32
    HANDLE handle = INVALID_HANDLE_VALUE;
    explicit DirectoryLock(const std::filesystem::path &p)
    {
        handle = CreateFileW(p.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS,
                             FILE_ATTRIBUTE_NORMAL, nullptr);
        if (handle == INVALID_HANDLE_VALUE)
        {
            throw std::runtime_error("state directory already in use or inaccessible");
        }
    }
    ~DirectoryLock()
    {
        CloseHandle(handle);
    }
#else
    int handle = -1;
    explicit DirectoryLock(const std::filesystem::path &p)
    {
        handle = ::open(p.c_str(), O_CREAT | O_RDWR, 0600);
        if (handle < 0 || flock(handle, LOCK_EX | LOCK_NB) != 0)
        {
            if (handle >= 0)
            {
                ::close(handle);
            }
            throw std::runtime_error("state directory already in use or inaccessible");
        }
    }
    ~DirectoryLock()
    {
        ::close(handle);
    }
#endif
};
struct Diagnostics
{
    diag::detail::SlotTable &slots = core_os::native::diagTable();
    std::mutex mutex;
    struct Record
    {
        core_os::native::RecordedReport report;
        uint64_t timestamp;
    };
    // NOLINTNEXTLINE(bugprone-invalid-enum-default-initialization): `count` says which records are written; only those are read
    std::array<Record, 128> records{};
    size_t head = 0, count = 0;
    uint32_t dropped = 0, tx_dropped = 0;
    std::array<uint32_t, 254> last{};
    uint16_t sequence = 0;
    void report(const core_os::native::RecordedReport &r)
    {
        const auto slot = slots.resolve(r.code.slot, r.instance);
        if (slot >= 254)
        {
            ++dropped;
            return;
        }
        std::lock_guard lock(mutex);
        if (count == records.size())
        {
            ++dropped;
            return;
        }
        records[(head + count) % records.size()] = {r, static_cast<uint64_t>(core_os::nowUs())};
        ++count;
    }
    uint8_t activeErrors() const
    {
        unsigned n = 0;
        for (size_t i = 0; i < 254; ++i)
        {
            if (slots.allocated(i) && (slots.read(i).state & 2) &&
                diag::kCodeTable[slots.codeSlot(i)].severity == diag::Severity::Error)
            {
                ++n;
            }
        }
        return static_cast<uint8_t>(n);
    }
};
// --test-setting: the system type with one more param, reboot_required, for
// the pending-settings tests. No generated definition has it.
// The board's system descriptor (multi_controller/D-173) with one more setting.
const p::defs::TypeDesc &testSystemType(const p::defs::TypeDesc &board_type)
{
    static const std::vector<p::defs::ItemDesc> items = [&]
    {
        const auto &real = board_type.items;
        std::vector<p::defs::ItemDesc> all(real.begin(), real.end());
        p::defs::ItemDesc item{};
        item.id = 0x7F00;
        item.kind = p::defs::ItemKind::Param;
        item.type = p::defs::ValueType::U16;
        item.flags = p::defs::flagBits(p::defs::ItemFlag::RebootRequired, p::defs::ItemFlag::Persist);
        item.name = "test.setting";
        item.unit = item.description = "";
        item.min_bits = 1;
        item.max_bits = 100;
        item.default_bits = 10;
        item.has_min = item.has_max = true;
        all.push_back(item);
        return all;
    }();
    static const p::defs::TypeDesc type = [&]
    {
        auto desc = board_type;
        desc.items = items;
        return desc;
    }();
    return type;
}
struct Server;
struct Peer : std::enable_shared_from_this<Peer>
{
    Server &server;
    asio::ip::tcp::socket socket;
#ifndef _WIN32
    std::unique_ptr<asio::posix::stream_descriptor> pty;
    int slave = -1;
#endif
    p::Scanner scanner{1024};
    asio::steady_timer stale;
    asio::steady_timer write_deadline;
    asio::steady_timer drain;
    std::array<uint8_t, 2048> input{};
    std::array<uint8_t, 256> discard{};
    struct Output
    {
        std::shared_ptr<Bytes> bytes;
        core::AfterReply after;
        bool stream;
        bool critical;
        std::chrono::steady_clock::time_point expires;
    };
    std::deque<Output> output;
    bool closed = false, reset_pending = false, draining = false;
    uint64_t generation = 0;
    unsigned delayed = 0;
    explicit Peer(Server &s, asio::io_context &io) : server(s), socket(io), stale(io), write_deadline(io), drain(io) {}
    ~Peer()
    {
#ifndef _WIN32
        if (slave >= 0)
        {
            ::close(slave);
        }
#endif
    }
    bool send(uint8_t type, const uint8_t *data, size_t n, core::AfterReply after = core::AfterReply::None,
              bool stream = false);
    void read();
    void write();
    void close();
    void closeAfterReply();
    void drainRead();
    void finishDrain();
    void armDeadline();
    void recoverPty();
    bool linkPasses() const;
};
struct Server
{
    asio::io_context io;
    asio::ip::tcp::acceptor acceptor{io};
    asio::steady_timer timer{io};
    asio::signal_set signals{io, SIGINT, SIGTERM};
    std::shared_ptr<Peer> peer;
    std::shared_ptr<Peer> pending_peer;
    asio::steady_timer pending_timer{io};
    core_os::KvStore store;
    std::unique_ptr<Diagnostics> diag;
    std::unique_ptr<core::Core> core;
    std::unique_ptr<core::CommandService> commands;
    std::array<uint8_t, 1024> reply{};
    uint16_t counter = 0;
    uint64_t last_rt_violations = 0;
    int64_t next_status = 0;
    p::DeviceId device_id{};
    const drivelink::hwcaps::Board *board = &drivelink::hwcaps::kBoardEsp32s3Devkit;
    bool crash_enabled = false, stopping = false;
    bool test_setting = false;
    // Opt-in, local test controls. No device wire operation is added.
    std::filesystem::path scenario_file;
    uint64_t scenario_sequence=0;
    int64_t scenario_poll=0;
    unsigned slow_ms=0;
    unsigned drop_config_reply=0,drop_set_reply=0;
    unsigned drop_disarm=0,drop_arm_reply=0,drop_reboot=0,drop_aux_update=0,drop_action_reply=0;
    unsigned drop_confirm=0,drop_confirm_reply=0;
    uint64_t disarm_requests=0,reboot_requests=0,action_requests=0,confirm_requests=0,set_requests=0;
    // --link-trial-ms: one length for every trial.
    uint32_t link_trial_ms=0;
    // The pins the simulated wires are on (the scenario "wires" moves them):
    // the board's factory UART pins, set with the board.
    unsigned wire_tx=0,wire_rx=0;
    bool link_stalled=false;
    uint64_t prefix_commands=0,value_commands=0;
    std::array<char,17> ota_build_id{};
    std::string ota_version;
    // GET_INFO's image name (--image; by default the board's base image) and
    // the PSRAM the simulated board has (--psram), which closes pin groups.
    std::string image;
    core_os::PsramMode psram = core_os::PsramMode::Octal;
    bool trace_tests = false;
    core::ArmStatus traced_arm = core::ArmStatus::Disarmed;
    int64_t traced_tick_us = 0, longest_tick_gap_us = 0;

    explicit Server(bool bench) : crash_enabled(bench) {}

    // One stderr line per event. `max_tick_gap_us` is the longest time since
    // the last line that this thread, which also reads requests, did not tick:
    // a request can have waited that long before its dispatch.
    void reportTestState(const char *event, int64_t save_us = -1)
    {
        const auto now = core_os::nowUs();
        std::ostringstream out;
        out << "vdev " << event << " t_us=" << now;
        if (save_us >= 0) { out << " dispatch_us=" << save_us; }
        out << " max_tick_gap_us=" << std::max(longest_tick_gap_us, now - traced_tick_us);
        longest_tick_gap_us = 0;
        out << " arm_state=" << static_cast<unsigned>(core->armStatus())
            << " disarm_reason=" << static_cast<unsigned>(core->lastDisarmReason()) << " overruns";
        for (size_t i = 0; i < core->loopCapacity(); ++i) {
            if (const auto *loop = core->loopAt(i)) {
                out << ' ' << unsigned(loop->id()) << '=' << loop->stats().overruns;
            }
        }
        out << '\n';
        std::cerr << out.str();
    }
    // Called from each tick and after each command, so a short ARM is seen too.
    void traceArmState()
    {
        if (!trace_tests) { return; }
        const auto status = core->armStatus();
        if (status == traced_arm) { return; }
        const auto previous = std::exchange(traced_arm, status);
        if (status == core::ArmStatus::Fault) { reportTestState("fault"); }
        else if (previous == core::ArmStatus::Armed) { reportTestState("disarm"); }
    }
    void traceTick()
    {
        if (!trace_tests) { return; }
        const auto now = core_os::nowUs();
        if (traced_tick_us != 0) { longest_tick_gap_us = std::max(longest_tick_gap_us, now - traced_tick_us); }
        traced_tick_us = now;
        traceArmState();
    }
    ~Server()
    {
        commands.reset();
        core.reset();
        core_os::native::setDiagSinks(nullptr, nullptr, nullptr);
    }
    void boot(bool first = false)
    {
        commands.reset();
        core.reset();
        vdev::models::newBoot();
        core_os::native::setDiagSinks(nullptr, nullptr, nullptr);
        if (!first)
        {
            core_os::native::setResetWasCrash(false);
        }
        core_os::native::resetBootClock();
        core_os::native::resetRecordedDiag();
        diag = std::make_unique<Diagnostics>();
        core_os::native::setDiagSinks(
            diag.get(), [](void *ctx, const auto &r) { static_cast<Diagnostics *>(ctx)->report(r); },
            [](void *ctx, core_os::DiagCode code, uint32_t n, uint8_t inst)
            {
                (void)ctx; (void)code; (void)n; (void)inst;
            });
        core::CoreConfig config;
        config.board = board;
        drivelink::vdev::resetPinDrive(*board->mcu);
        if (link_trial_ms) { config.link_trial = {link_trial_ms, link_trial_ms}; }
        static core::SystemTypeStorage system_type; // one board per run
        config.system_type = &core::systemTypeFor(*board, system_type);
        if (test_setting) { config.system_type = &testSystemType(*config.system_type); }
        // By default the bench S3 (N16R8): octal PSRAM, both pin groups closed.
        core_os::native::setPsramMode(psram);
        core = core::bringUp(store, config, vdev::models::moduleTypes()).core;
        if (!core || !core->start().ok())
        {
            throw std::runtime_error("core boot failed");
        }
        const auto &boot_info=core->ota().bootInfo();
        const auto build=drivelink::hex(boot_info.elf);
        std::copy_n(build.data(),16,ota_build_id.data());
        ota_version=boot_info.version.data();
        if (!ota_version.ends_with("-vdev")) { ota_version+="-vdev"; }
        commands = std::make_unique<core::CommandService>(
            *core, core::DeviceInfo{ota_version.c_str(), ota_build_id.data(), 1024, crash_enabled, p::kOtaWindow, device_id,
                                    false, image.c_str()});
        counter = 0;
        next_status = 0;
        scenario_poll = 0; // the boot clock restarted
        if (peer && !peer->closed)
        {
            dp::BootEvent event{0, static_cast<uint8_t>(core_os::resetWasCrash() ? 1 : 0),
                                static_cast<uint8_t>(core->instanceCount()),
                                static_cast<uint8_t>(core->instancesFailed()),
                                static_cast<uint8_t>(core->safeMode())};
            const auto n = dp::encodeBootEvent(diag->sequence++, 0, event, reply.data(), reply.size());
            peer->send(msg::kDiagEvent, reply.data(), n);
        }
    }
    // Whether a core command is `family`'s `op` (its payload's bytes 2 and 3).
    static bool isCommand(const p::Scanner::Frame &frame, p::defs::Family family, auto op)
    {
        return frame.len>=4 && frame.payload[2]==static_cast<uint8_t>(family) &&
            frame.payload[3]==static_cast<uint8_t>(op);
    }
    // `arrival`, set when the scenario "slow" held the frame back: the disarm generation
    // when it arrived, as CoreLink takes it before its queue.
    void receive(Peer &from, const p::Scanner::Frame &frame,std::optional<uint32_t> arrival={})
    {
        if(link_stalled) {return;}
        // Like CoreLink, run a DISARM at once, also one sent as an ordinary command.
        const bool delayed=(frame.msg_type==msg::kCoreCommand && !isCommand(frame,p::defs::Family::System,p::defs::SystemOp::Disarm)) ||
            frame.msg_type==msg::kDiagQuery;
        if(!arrival && slow_ms && delayed) {
            if(from.delayed>=4) {from.close();return;}
            ++from.delayed;
            auto owner=from.shared_from_this();auto delay_timer=std::make_shared<asio::steady_timer>(io);
            delay_timer->expires_after(std::chrono::milliseconds(slow_ms));
            Bytes payload(frame.payload,frame.payload+frame.len);const auto type=frame.msg_type;
            const auto generation=from.generation;const auto disarms=core->disarmGeneration();
            delay_timer->async_wait([this,owner,delay_timer,payload=std::move(payload),type,generation,disarms](auto ec) {
                --owner->delayed;
                // A closed connection's command executes nothing. No other connection guard is
                // needed: this thread also closes connections, so none closes during handle().
                if(!ec && !owner->closed && owner->generation==generation && !stopping) {
                    receive(*owner,{type,payload.size(),payload.data()},disarms);
                }
            });
            return;
        }
        if (frame.msg_type == msg::kTimeRequest) {
            const auto rx=static_cast<uint64_t>(core_os::nowUs());uint16_t id=0;
            if(!p::time_wire::decodeRequest(frame.payload,frame.len,id)) {
                core_os::countDiag(p::defs::diag::codes::core::kBadTimeRequest,1);return;
            }
            const auto n=p::time_wire::response(reply.data(),reply.size(),{id,rx,0});
            from.send(msg::kTimeResponse,reply.data(),n);
        }
        else if (frame.msg_type == msg::kDisarm)
        {
            if(!scenario_file.empty()) {++disarm_requests;}
            if(drop_disarm) {--drop_disarm;return;}
            const auto n = core::fastDisarm(*core, {frame.payload, frame.len}, reply);
            from.send(msg::kCoreResponse, reply.data(), n);
            traceArmState();
        }
        else if (frame.msg_type == msg::kCoreCommand)
        {
            if (from.reset_pending) {
                // Match the firmware's config fence while its after-reply
                // action drains/commits. Later commands cannot change Ready.
                p::core_wire::Header h;p::wire::Reader r(frame.payload,frame.len);
                (void)p::core_wire::decodeHeader(r,h);p::wire::Writer w(reply.data(),reply.size());
                p::core_wire::response(w,h,core::Result::Busy,core::Detail::StagingBusy);
                from.send(msg::kCoreResponse,reply.data(),w.size());return;
            }
            const auto is=[&](p::defs::Family family, auto op) {return isCommand(frame,family,op);};
            // Counts a scenario's request, and loses it (neither applied nor answered) while its drops last.
            const auto requestLost=[](bool matches, uint64_t &requests, unsigned &drops) {
                if(!matches) {return false;}
                ++requests;
                if(!drops) {return false;}
                --drops;return true;
            };
            if(requestLost(!scenario_file.empty() && is(p::defs::Family::System, p::defs::SystemOp::Reboot),
                           reboot_requests, drop_reboot)) {return;}
            if(drop_aux_update && frame.len>=4 && frame.payload[2]==static_cast<uint8_t>(p::defs::Family::AuxUpdate)) {--drop_aux_update;return;}
            // Whether it is `family`'s `op`, counted in `requests` when a scenario runs.
            const auto counted=[&](p::defs::Family family, auto op, uint64_t &requests) {
                const bool match=is(family, op);
                if(match && !scenario_file.empty()) {++requests;}
                return match;
            };
            const bool run=counted(p::defs::Family::Action, p::defs::ActionOp::Run, action_requests);
            const bool confirm=!scenario_file.empty() && is(p::defs::Family::System, p::defs::SystemOp::LinkConfirm);
            if(requestLost(confirm, confirm_requests, drop_confirm)) {return;}
            const bool set=counted(p::defs::Family::Param, p::defs::ParamOp::Set, set_requests);
            const bool trace_save = trace_tests && is(p::defs::Family::System, p::defs::SystemOp::Save);
            // Reported before the dispatch too: a test that times out kills vdev,
            // and a SAVE still running then has no end line.
            if (trace_save) { reportTestState("SAVE start"); }
            const auto started = trace_save ? core_os::nowUs() : 0;
            const auto n = commands->handle({frame.payload, frame.len}, reply, {}, arrival);
            const auto save_us = trace_save ? core_os::nowUs() - started : 0;
            const bool arm=is(p::defs::Family::System, p::defs::SystemOp::Arm) && n>4 &&
                reply[4]==static_cast<uint8_t>(core::Result::Ok);
            // A command that was applied, with its reply lost: the countdown of its kind reaches zero.
            const auto replyLost=[](bool matches, auto &countdown) {return matches && countdown && --countdown==0;};
            if(replyLost(set, drop_set_reply) ||
               replyLost(confirm, drop_confirm_reply) || // a trial that was confirmed
               replyLost(run, drop_action_reply) ||      // an action that ran
               replyLost(arm, drop_arm_reply) ||         // an ARM that was accepted
               replyLost(is(p::defs::Family::Group, p::defs::GroupOp::CmdConfig), drop_config_reply)) {
                (void)commands->takeAfterReply();return;
            }
            from.send(msg::kCoreResponse, reply.data(), n, commands->takeAfterReply());
            if (trace_save) { reportTestState("SAVE end", save_us); }
            traceArmState();
        }
        else if (frame.msg_type >= p::defs::kCmdGroupChannelFirst &&
                 frame.msg_type < p::defs::kCmdGroupChannelFirst + p::defs::kCmdGroupChannelCount)
        {
            if(!scenario_file.empty()) {if(frame.len==4) {++prefix_commands;}else {++value_commands;}}
            core->groups().receiveCommand(frame.msg_type - p::defs::kCmdGroupChannelFirst,
                {frame.payload, frame.len}, core_os::nowUs());
        }
        else if (frame.msg_type == msg::kDiagQuery)
        {
            query(from, frame);
        }
    }
    void query(Peer &from, const p::Scanner::Frame &f)
    {
        dp::QueryHeader h;
        const uint8_t *body = nullptr;
        size_t length = 0, n = 0;
        std::array<uint8_t, 1024> bytes{};
        auto result = dp::ResultCode::InvalidArgument;
        if (dp::decodeQueryHeader(f.payload, f.len, h, body, length))
        {
            if (h.subcommand == 1 && dp::decodeGetInfo(body, length))
            {
                dp::InfoBody info;
                info.uptime_us = core_os::nowUs();
                info.reset_reason = core_os::resetWasCrash() ? 1 : 0;
                info.instances_ok = static_cast<uint8_t>(core->instanceCount());
                info.instances_failed = static_cast<uint8_t>(core->instancesFailed());
                info.safe_mode = core->safeMode();
                info.records_dropped = diag->dropped;
                info.events_tx_dropped = diag->tx_dropped;
                info.version = drivelink::vdev::version();
                info.version_len = std::string_view(info.version).size();
                n = dp::encodeInfoBody(info, bytes.data(), bytes.size());
                result = dp::ResultCode::Ok;
            }
            else if (h.subcommand == 2)
            {
                uint8_t start = 0;
                if (dp::decodeGetEntries(body, length, start))
                {
                    std::array<diag::detail::SlotSnapshot, 254> snapshots{};
                    for (size_t i = 0; i < 254; ++i)
                    {
                        snapshots[i] = diag->slots.read(i);
                    }
                    std::array<dp::EntryState, 112> entries{};
                    uint8_t total = 0, next = 255;
                    const auto count = diag::detail::collectEntries(
                        diag::kCodeTable.data(), snapshots.data(), snapshots.size(), start, entries.data(),
                        entries.size(), total, next, &diag->slots);
                    n = dp::encodeEntriesBody(total, next, entries.data(), count, bytes.data(), bytes.size());
                    result = dp::ResultCode::Ok;
                }
            }
            else if (h.subcommand == 3)
            {
                uint8_t what = 0;
                if (dp::decodeClear(body, length, what))
                {
                    if (what & 1)
                    {
                        diag->slots.clearOccurred();
                    }
                    if (what & 2)
                    {
                        diag->slots.resetCounts();
                        diag->last.fill(0);
                    }
                    result = dp::ResultCode::Ok;
                }
            }
            else
            {
                result = dp::ResultCode::NotSupported;
            }
        }
        n = dp::encodeQueryResponse(h, result, bytes.data(), n, reply.data(), reply.size());
        from.send(msg::kDiagQueryResponse, reply.data(), n);
    }
    // A scenario number: decimal, or hex with 0x (an I2C address).
    static bool number(std::istream &in, unsigned &out)
    {
        std::string token;
        if(!(in>>token)) {return false;}
        char *end=nullptr;
        const bool hex=token.starts_with("0x") || token.starts_with("0X");
        const unsigned long value=std::strtoul(token.c_str(),&end,hex?16:10); // base 0 would read 010 as octal
        if(end==token.c_str() || *end!='\0' || value>0xFFFFUL) {return false;}
        out=static_cast<unsigned>(value);
        return true;
    }
    // Whether no text is left. An action checks it before it runs, so one that vdev read only partly is refused.
    static bool atEnd(std::istream &in) {std::string rest;return !(in>>rest);}
    // The last number of an action, which may be left out: `out` then keeps its value.
    static bool lastNumber(std::istream &in, unsigned &out) {return (in>>std::ws).eof() || (number(in,out) && atEnd(in));}
    void scenario()
    {
        const auto now=core_os::nowUs();
        if(scenario_file.empty() || now<scenario_poll) {return;}
        scenario_poll=now+100000;
        std::ifstream input(scenario_file);std::array<char,129> line{};
        input.getline(line.data(),line.size());
        const bool whole=input && input.gcount()<=128;
        input.close(); // an action can take long, and Windows keeps an open file from being removed
        if(!whole) {return;}
        std::istringstream command(line.data());uint64_t sequence=0;std::string action;
        if(!(command>>sequence>>action) || sequence<=scenario_sequence) {return;}
        scenario_sequence=sequence;
        auto outcome=setDrops(action,command);
        if(outcome==Outcome::Unknown) {outcome=i2cAction(action,command);}
        if(outcome==Outcome::Unknown) {outcome=wiringAction(action,command);}
        if(outcome==Outcome::Unknown) {outcome=runAction(action,command);}
        std::ostringstream answer;
        answer<<(outcome==Outcome::Ran?"SCENARIO ":"REFUSED ")<<sequence<<' '<<action
              <<(outcome==Outcome::Ran?"":outcome==Outcome::Unknown?": unknown action":": bad arguments");
        // For a sender that doesn't own this process (host/test/bench/scenario.py), before the printed line.
        if(auto file=besideScenario(".answer"); !(file<<answer.str()<<std::endl)) {
            std::cerr<<"vdev: cannot write the answer beside "<<scenario_file<<'\n';
        }
        std::cout<<answer.str()<<std::endl;
    }
    // What became of a scenario action. Only one that ran is confirmed with SCENARIO.
    enum class Outcome {Unknown,Refused,Ran};
    static Outcome ranIf(bool valid) {return valid?Outcome::Ran:Outcome::Refused;}
    // drop-*: how many of the next requests or replies of one kind get lost.
    Outcome setDrops(std::string_view action, std::istream &command)
    {
        struct Drops {std::string_view action;unsigned &left;unsigned max=32;};
        const Drops all[]={
            {"drop-config-reply",drop_config_reply},
            {"drop-set-reply",drop_set_reply},
            {"drop-disarm",drop_disarm},
            {"drop-arm-reply",drop_arm_reply},
            {"drop-action-reply",drop_action_reply},
            {"drop-reboot",drop_reboot},
            {"drop-aux-update",drop_aux_update,1000},
            {"drop-confirm",drop_confirm},
            {"drop-confirm-reply",drop_confirm_reply},
        };
        const auto drops=std::ranges::find(all,action,&Drops::action);
        if(drops==std::end(all)) {return Outcome::Unknown;}
        unsigned n=0;
        if(!number(command,n) || !atEnd(command) || n>drops->max) {return Outcome::Refused;}
        drops->left=n;
        return Outcome::Ran;
    }
    // The simulated I2C buses and the sensors on them.
    static Outcome i2cAction(std::string_view action, std::istream &command)
    {
        if(action=="imu-motion") {
            float rate=0;
            return ranIf(command>>rate && atEnd(command) && std::isfinite(rate) && std::fabs(rate)<=20.F && vdev::i2c::setMotionRate(rate));
        }
        if(action=="imu-noise") {
            float scale=0;unsigned seed=1;
            return ranIf(command>>scale && lastNumber(command,seed) && vdev::i2c::setNoise(scale,static_cast<uint16_t>(seed)));
        }
        if(action=="i2c-fail") {
            unsigned unit=0,address=0,count=0;std::string kind;
            return ranIf(number(command,unit) && number(command,address) && command>>kind && (kind=="nack" || kind=="timeout") &&
                         number(command,count) && atEnd(command) && vdev::i2c::fail(unit,address,kind=="timeout",count));
        }
        if(action=="i2c-unplug" || action=="i2c-replug" || action=="imu-reset") {
            using vdev::i2c::Sensor;
            const auto hook=action=="i2c-unplug"?Sensor::Unplug:action=="i2c-replug"?Sensor::Replug:Sensor::Reset;
            unsigned unit=0,address=0;
            return ranIf(number(command,unit) && number(command,address) && atEnd(command) && vdev::i2c::sensor(hook,unit,address));
        }
        if(action=="i2c-hold") {
            unsigned unit=0;std::string state;
            return ranIf(number(command,unit) && command>>state && atEnd(command) && (state=="on" || state=="off") && vdev::i2c::hold(unit,state=="on"));
        }
        return Outcome::Unknown;
    }
    // What is wired to the main: motors with encoders, by the order in which they opened, and SPI auxes.
    static Outcome wiringAction(std::string_view action, std::istream &command)
    {
        if(action=="motor-noise") {
            unsigned counts=0,seed=1;
            const bool valid=number(command,counts) && lastNumber(command,seed);
            return ranIf(valid && vdev::models::setEncoderNoise(counts,static_cast<uint16_t>(seed)));
        }
        if(action=="spi-unplug" || action=="spi-replug") {
            unsigned unit=0,slot=0;
            return ranIf(number(command,unit) && number(command,slot) && atEnd(command) && vdev::spi::plugAux(unit,slot,action=="spi-replug"));
        }
        if(action!="motor-unplug" && action!="motor-replug") {return Outcome::Unknown;}
        std::string which;
        if(!(command>>which) || !atEnd(command)) {return Outcome::Refused;}
        std::optional<size_t> k;
        std::istringstream digits(which);
        if(unsigned value=0;which!="all") {
            if(!number(digits,value)) {return Outcome::Refused;}
            k=value;
        }
        return ranIf(vdev::models::attachMotor(k,action=="motor-replug"));
    }
    Outcome runAction(std::string_view action, std::istream &command)
    {
        if(action=="slow") {
            unsigned ms=0;
            if(!number(command,ms) || !atEnd(command) || ms>1000) {return Outcome::Refused;}
            slow_ms=ms;return Outcome::Ran;
        }
        if(action=="loop-stall") {
            // Busy-wait one tick of a running loop (the bench stall, without its
            // wire gate): its sources age and its subscriptions pause.
            unsigned loop=0,ms=0;
            const bool valid=number(command,loop) && number(command,ms) && atEnd(command) && loop<=255 && ms>=1 && ms<=10000;
            auto *target=valid?core->findLoop(uint8_t(loop)):nullptr;
            if(!target) {return Outcome::Refused;}
            target->benchStall(ms*1000U);return Outcome::Ran;
        }
        if(action=="wires") {
            unsigned tx=0,rx=0;
            if(!number(command,tx) || !number(command,rx) || !atEnd(command) || tx>=64 || rx>=64) {return Outcome::Refused;}
            wire_tx=tx;wire_rx=rx;return Outcome::Ran;
        }
        if(action=="aux-outputs") {return ranIf(writeAuxOutputs(command));}
        // The others take no arguments.
        struct Plain {std::string_view action;void (*run)(Server &);};
        static constexpr Plain all[]={
            {"fault",[](Server &) {core_os::raiseDiag(p::defs::diag::codes::core::kLoopStalled,0);}},
            {"fault-clear",[](Server &) {core_os::clearDiag(p::defs::diag::codes::core::kLoopStalled,0);}},
            {"stall",[](Server &s) {s.link_stalled=true;}},
            {"resume",[](Server &s) {s.link_stalled=false;}},
            {"stats",[](Server &s) {s.writeStats();}},
            {"reboot",[](Server &s) {if(s.peer) {s.peer->recoverPty();}s.boot();}},
        };
        const auto plain=std::ranges::find(all,action,&Plain::action);
        if(plain==std::end(all)) {return Outcome::Unknown;}
        if(!atEnd(command)) {return Outcome::Refused;}
        plain->run(*this);
        return Outcome::Ran;
    }
    // A file beside the scenario file, emptied: `.answer`, or `.stats` for what `aux-outputs NODE` and `stats` report.
    std::ofstream besideScenario(const char *suffix) const {return std::ofstream(scenario_file.string()+suffix,std::ios::trunc);}
    // False without such a simulated aux.
    bool writeAuxOutputs(std::istream &command) const
    {
        unsigned node = 0;
        if (!number(command, node) || !atEnd(command) || node > 255U) { return false; }
        bool found = false;
        std::ostringstream lines;
        for (uint8_t channel = 0; channel < 2; ++channel) {
            mod_bus::sim::SimChannelState state;
            if (!mod_bus::sim::simChannel(static_cast<uint8_t>(node), channel, state)) { continue; }
            found = true;
            if (state.open) { lines << state.motor_magnitude << ' ' << state.driver_enabled << '\n'; }
        }
        if (found) { besideScenario(".stats") << lines.str(); }
        return found;
    }
    void writeStats() const
    {
        auto output=besideScenario(".stats");
        output<<"prefix "<<prefix_commands<<"\nvalues "<<value_commands<<'\n';
        output<<"disarms "<<disarm_requests<<'\n';
        output<<"reboots "<<reboot_requests<<'\n';
        output<<"actions "<<action_requests<<'\n';
        output<<"confirms "<<confirm_requests<<'\n';
        output<<"sets "<<set_requests<<'\n';
        for(size_t i=0;i<core->groups().capacity(core::GroupKind::Command);++i) {
            const auto &g=*core->groups().info(core::GroupKind::Command,uint8_t(i));
            if(g.configured) {output<<"group "<<i<<' '<<unsigned(g.loop)<<' '<<unsigned(g.count)<<'\n';}
        }
    }
    // What tick() sends to the connected client, in this order.
    void sendEvents()
    {
        if (const auto n = core::captureDoneEvent(*core, reply); n) { peer->send(msg::kCoreEvent, reply.data(), n); }
        for (size_t i=0; i<core->loopCapacity(); ++i) {
            const auto n=core::testgenDoneEvent(*core, reply); if (!n) { break; }
            peer->send(msg::kCoreEvent, reply.data(), n);
        }
        for (size_t i=0;i<core->groups().capacity(core::GroupKind::Subscription);++i) {
            const auto n=core->groups().takeStream(static_cast<uint8_t>(i),reply);
            if (n) { peer->send(static_cast<uint8_t>(p::defs::kSubGroupChannelFirst+i),reply.data(),n,core::AfterReply::None,true); }
        }
    }
    void sendStatus(int64_t now)
    {
        const core::Ref ref{0, 0, 3};
        uint32_t hz = 10;
        (void)core->params().get({&ref, 1}, {&hz, 1});
        next_status = now + 1000000 / hz;
        p::wire::Writer w(reply.data(), reply.size());
        w.appendU8(p::core_wire::kVersion);
        w.appendU8(0);
        w.appendU16Le(counter++);
        w.appendU64Le(now);
        w.appendU8(static_cast<uint8_t>(core->armStatus()));
        w.appendU8((core->armStatus() == core::ArmStatus::Fault ? 1 : 0) | (core->blocksArm() ? 2 : 0) |
                   (core->pendingReboot() ? 4 : 0) | (core->nvsDirty() ? 8 : 0) |
                   (core->safeMode() ? 32 : 0) | core::captureStatusBits(*core) | core::testgenStatusBits(*core));
        w.appendU8(diag->activeErrors());
        w.appendU8(255);
        w.appendU8(255);
        w.appendU8(static_cast<uint8_t>(core->loopCount()));
        for (size_t i = 0; i < core->loopCapacity(); ++i) {
            const auto *loop = core->loopAt(i); if (!loop) { continue; }
            w.appendU8(loop->id()); w.appendU32Le(loop->stats().overruns);
        }
        w.appendU8(static_cast<uint8_t>(core->lastDisarmReason()));
        peer->send(msg::kStatusStream, reply.data(), w.size(), core::AfterReply::None, true);
    }
    void sendLatchedDiag(int64_t now)
    {
        // Records remain pending until queued. No unbounded recording vector.
        for (size_t slot = 0; slot < diag::detail::kRuntimeSlots; ++slot) {
            auto dirty = diag->slots.takeDirty(slot);
            if (!dirty) { continue; }
            const auto &code = diag::kCodeTable[diag->slots.codeSlot(slot)];
            const bool active = diag->slots.read(slot).state & dp::kStateActive;
            for (const auto bit : {active ? 2U : 1U, active ? 1U : 2U}) {
                if (!(dirty & bit)) { continue; }
                size_t n = 0;
                if (bit == 1) {
                    dp::RecordEvent ev{static_cast<uint64_t>(now), static_cast<uint8_t>(code.severity),
                        static_cast<uint8_t>(code.source), diag->slots.instance(slot), code.code, 0, 0, 0};
                    n = dp::encodeRecordEvent(diag->sequence, 0, ev, reply.data(), reply.size());
                } else {
                    dp::ClearedEvent ev{static_cast<uint64_t>(now), static_cast<uint8_t>(code.source), diag->slots.instance(slot), code.code};
                    n = dp::encodeClearedEvent(diag->sequence, 0, ev, reply.data(), reply.size());
                }
                if (!peer->send(msg::kDiagEvent, reply.data(), n)) { diag->slots.markDirty(slot, dirty); break; }
                ++diag->sequence; dirty &= ~bit;
            }
        }
    }
    // The next recorded event. Called with diag->mutex held.
    void sendRecordedDiag()
    {
        if (diag->count)
        {
            const auto &r = diag->records[diag->head];
            const auto &v = r.report;
            dp::RecordEvent ev{r.timestamp,
                               static_cast<uint8_t>(v.code.severity),
                               static_cast<uint8_t>(v.code.source),
                               v.instance,
                               v.code.code,
                               v.err,
                               v.arg0,
                               v.arg1,
                               v.err ? dp::ErrorCategory::Fail : dp::ErrorCategory::Ok};
            const auto n = dp::encodeRecordEvent(diag->sequence, 0, ev, reply.data(), reply.size());
            if (peer->send(msg::kDiagEvent, reply.data(), n))
            {
                ++diag->sequence;
                diag->head = (diag->head + 1) % 128;
                --diag->count;
            }
        }
    }
    // What the counters gained since the last report. Called with diag->mutex held.
    void sendCounterDeltas(int64_t now)
    {
        std::array<uint32_t, 254> counts{};
        for (size_t i = 0; i < 254; ++i)
        {
            counts[i] = diag->slots.read(i).count;
        }
        std::array<dp::CounterEntry, 64> entries{};
        std::array<uint8_t, 64> slots{};
        size_t cursor = 0;
        const auto n = diag::detail::collectCounterDeltas(diag::kCodeTable.data(), counts.data(),
                                                          diag->last.data(), 254, cursor, entries.data(),
                                                          slots.data(), entries.size(), &diag->slots);
        if (n)
        {
            const auto len = dp::encodeCounterDeltaEvent(diag->sequence, 0, now, entries.data(), n,
                                                         reply.data(), reply.size());
            if (peer->send(msg::kDiagEvent, reply.data(), len))
            {
                ++diag->sequence;
                for (size_t i = 0; i < n; ++i)
                {
                    diag->last[slots[i]] = counts[slots[i]];
                }
            }
        }
    }
    void tick()
    {
        if (stopping)
        {
            return;
        }
        scenario();
        // The end of a trial nobody confirmed (firmware: core_link.cpp).
        if (core->serviceLink(core_os::nowUs()))
        {
            if (peer) { peer->recoverPty(); }
            boot();
        }
        if (!core_os::native::bootFileHealthy())
        {
            throw std::runtime_error("crash state persistence failed");
        }
        traceTick();
        if (peer && !peer->closed)
        {
            sendEvents();
            const auto now = core_os::nowUs();
            if (now >= next_status) { sendStatus(now); }
            const auto violations = core_os::realtimeViolations();
            if (violations != last_rt_violations) {
                std::cerr << "real-time guard violations: " << violations << '\n';
                last_rt_violations = violations;
            }
            sendLatchedDiag(now);
            std::lock_guard lock(diag->mutex);
            sendRecordedDiag();
            sendCounterDeltas(now);
        }
        timer.expires_after(std::chrono::milliseconds(5));
        timer.async_wait(
            [this](auto ec)
            {
                if (!ec)
                {
                    tick();
                }
            });
    }
    void promotePending()
    {
        if (stopping || !pending_peer || (peer && !peer->closed))
        {
            return;
        }
        pending_timer.cancel();
        peer = std::move(pending_peer);
        peer->read();
    }
    void accept()
    {
        auto next = std::make_shared<Peer>(*this, io);
        acceptor.async_accept(next->socket,
                              [this, next](auto ec)
                              {
                                  if (ec)
                                  {
                                      return;
                                  }
                                  if (!peer || peer->closed)
                                  {
                                      pending_timer.cancel();
                                      if (pending_peer)
                                      {
                                          pending_peer->close();
                                          pending_peer.reset();
                                      }
                                      peer = next;
                                      peer->read();
                                  }
                                  else if (!pending_peer)
                                  {
                                      // A sequential client may connect before the OS delivers the
                                      // previous client's EOF; hold it briefly and adopt it once
                                      // the old peer closes, or reject it if the old peer stays active.
                                      pending_peer = next;
                                      pending_timer.expires_after(std::chrono::milliseconds(250));
                                      pending_timer.async_wait(
                                          [this, next](auto timer_ec)
                                          {
                                              if (!timer_ec && pending_peer == next)
                                              {
                                                  pending_peer.reset();
                                                  next->close();
                                              }
                                          });
                                  }
                                  else
                                  {
                                      next->close();
                                  }
                                  accept();
                              });
    }
    void stop()
    {
        stopping = true;
        pending_timer.cancel();
        if (pending_peer)
        {
            pending_peer->close();
            pending_peer.reset();
        }
        if (peer)
        {
            peer->close();
        }
        asio::error_code ec;
        (void)acceptor.close(ec);
        timer.cancel();
        signals.cancel();
        commands.reset();
        core.reset();
        core_os::native::setDiagSinks(nullptr, nullptr, nullptr);
        if (core_os::native::cleanBootFile() != 0)
        {
            throw std::runtime_error("failed to persist clean shutdown");
        }
    }
};
void Peer::close()
{
    if (closed)
    {
        if (draining)
        {
            finishDrain();
        }
        return;
    }
    closed = true;
    asio::error_code ec;
    (void)socket.close(ec);
    stale.cancel();
    write_deadline.cancel();
#ifndef _WIN32
    if (pty)
    {
        (void)pty->close(ec);
    }
#endif
    if (server.peer.get() == this && server.pending_peer)
    {
        asio::post(server.io, [s = &server] { s->promotePending(); });
    }
}
// A device that reboots after its reply leaves that reply readable. Closing a
// TCP socket with unread input (a frame pipelined behind REBOOT) makes the OS
// send RST, and on Windows an RST discards the client's unread reply. So send
// FIN after the reply, discard input like a rebooting device, and close once
// the client closes or after a bound. The peer is closed for accept() at once.
void Peer::closeAfterReply()
{
    if (closed)
    {
        return;
    }
    closed = true;
    draining = true;
    stale.cancel();
    write_deadline.cancel();
    if (server.peer.get() == this && server.pending_peer)
    {
        asio::post(server.io, [s = &server] { s->promotePending(); });
    }
    asio::error_code ec;
    (void)socket.shutdown(asio::ip::tcp::socket::shutdown_send, ec);
    if (ec)
    {
        finishDrain();
        return;
    }
    (void)socket.cancel(ec); // the read loop's pending read completes as closed
    auto self = shared_from_this();
    drain.expires_after(std::chrono::seconds(1));
    drain.async_wait([self](auto) { self->finishDrain(); });
    drainRead();
}
void Peer::drainRead()
{
    auto self = shared_from_this();
    socket.async_read_some(asio::buffer(discard),
                           [self](auto ec, size_t)
                           {
                               if (!self->draining)
                               {
                                   return;
                               }
                               if (ec)
                               {
                                   self->finishDrain();
                                   return;
                               }
                               self->drainRead();
                           });
}
void Peer::finishDrain()
{
    if (!draining)
    {
        return;
    }
    draining = false;
    drain.cancel();
    asio::error_code ec;
    (void)socket.close(ec);
}
bool Peer::send(uint8_t type, const uint8_t *data, size_t n, core::AfterReply after, bool stream)
{
    if (closed || !n || server.link_stalled)
    {
        return false;
    }
    if (stream) {
        // The front buffer may be in flight. Replace only a pending sample
        // of this channel; interleaved groups retain independent latest slots.
        for (size_t i = 1; i < output.size(); ++i) {
            if (output[i].stream && output[i].bytes->at(3) == type) {
                auto bytes = std::make_shared<Bytes>(p::frameSize(n));
                p::encodeFrame(bytes->data(), bytes->size(), type, data, n);
                output[i].bytes = std::move(bytes);
                return true;
            }
        }
    }
    if (output.size() >= 64)
    {
        if (!stream && type != msg::kDiagEvent)
        {
            recoverPty();
        }
        return false;
    }
    auto bytes = std::make_shared<Bytes>(p::frameSize(n));
    p::encodeFrame(bytes->data(), bytes->size(), type, data, n);
    output.push_back({bytes, after, stream, type == msg::kCoreResponse || type == msg::kDiagQueryResponse || type == msg::kTimeResponse,
                      std::chrono::steady_clock::now() + std::chrono::seconds(2)});
    if (after!=core::AfterReply::None) { reset_pending=true; }
    armDeadline();
    if (output.size() == 1)
    {
        write();
    }
    return true;
}
void Peer::recoverPty()
{
#ifndef _WIN32
    if (pty)
    {
        // Cancel pending operations but retain the master/slave path. Old
        // handlers own their buffers and cannot touch the new generation.
        ++generation;
        asio::error_code ec;
        (void)pty->cancel(ec);
        stale.cancel();
        write_deadline.cancel();
        output.clear();
        reset_pending=false;
        scanner = p::Scanner(1024);
        read();
        return;
    }
#endif
    close();
}
// A PTY passes bytes whatever the rate and has no pins. On a UART link pass
// them only while the host's rate is the running one and the simulated wires
// are on the running pins; on a USB link (the PTY as its CDC port) and on TCP
// they always pass.
bool Peer::linkPasses() const
{
#ifndef _WIN32
    if (pty)
    {
        static constexpr std::pair<speed_t, uint32_t> kRates[] = {
            {B115200, 115200},   {B230400, 230400},   {B460800, 460800},   {B921600, 921600},
            {B1000000, 1000000}, {B1500000, 1500000}, {B2000000, 2000000}, {B3000000, 3000000}};
        const auto &link = server.core->link().running();
        if (!link.uart())
        {
            return true;
        }
        if (link.tx_pin != server.wire_tx || link.rx_pin != server.wire_rx)
        {
            return false;
        }
        termios mode{};
        if (tcgetattr(slave, &mode) != 0)
        {
            return false;
        }
        const auto speed = cfgetospeed(&mode);
        return std::any_of(std::begin(kRates), std::end(kRates), [&](const auto &rate)
                           { return rate.first == speed && rate.second == link.rate(); });
    }
#endif
    return true;
}
void Peer::armDeadline()
{
    write_deadline.cancel();
    auto deadline = std::chrono::steady_clock::time_point::max();
    for (const auto &item : output)
    {
#ifndef _WIN32
        // A PTY can legitimately have no external reader between CLI calls.
        // Only command replies need a drain deadline; idle streams stay bounded
        // by the latest-wins queue and one in-flight buffer.
        if (pty && !item.critical)
        {
            continue;
        }
#endif
        deadline = std::min(deadline, item.expires);
    }
    if (deadline == std::chrono::steady_clock::time_point::max())
    {
        return;
    }
    write_deadline.expires_at(deadline);
    auto self = shared_from_this();
    const auto epoch = generation;
    write_deadline.async_wait(
        [self, epoch](auto ec)
        {
            if (!ec && self->generation == epoch)
            {
                self->recoverPty();
            }
        });
}
void Peer::write()
{
    auto self = shared_from_this();
    const auto item = output.front();
    if(item.bytes->at(3)==msg::kTimeResponse &&
       !p::time_wire::stampFrame(item.bytes->data(),item.bytes->size(),static_cast<uint64_t>(core_os::nowUs()))) {
        close();return;
    }
    const auto epoch = generation;
    auto handler = [self, item, epoch](auto ec, size_t sent)
    {
        if (self->generation != epoch || self->server.stopping)
        {
            return;
        }
        // The client can read the reply and close before this runs. A reply
        // that got out whole takes effect all the same, as on a device.
        if (self->closed && (ec || sent != item.bytes->size() || item.after == core::AfterReply::None))
        {
            return;
        }
        if (ec)
        {
            self->close();
            return;
        }
        self->output.pop_front();
        if (item.after != core::AfterReply::None) { self->reset_pending=false; }
        if (item.after != core::AfterReply::None &&
            (item.after != core::AfterReply::CommitAndReboot || self->server.core->ota().commit().ok()))
        {
            if (item.after == core::AfterReply::Crash)
            {
                std::_Exit(86);
            }
#ifndef _WIN32
            if (self->pty)
            {
                self->output.clear();
                self->write_deadline.cancel();
                self->stale.cancel();
                self->scanner = p::Scanner(1024);
                self->server.boot();
                return;
            }
            else
#endif
            {
                self->closeAfterReply();
                self->server.boot();
                return;
            }
        }
        self->armDeadline();
        if (!self->output.empty())
        {
            self->write();
        }
    };
    // The completion condition runs before every low-level write in Asio's
    // composed operation. A canceled generation must not reissue a partial
    // write whose successful completion had already been queued at cancel().
    auto progress = [self, epoch](const asio::error_code &ec, size_t transferred) -> size_t
    { return !self->closed && self->generation == epoch ? asio::transfer_all()(ec, transferred) : 0; };
#ifndef _WIN32
    if (pty)
    {
        if (!linkPasses())
        {
            // Sent, but nobody can read it.
            asio::post(server.io, [handler, n = item.bytes->size()]() mutable { handler(asio::error_code{}, n); });
            return;
        }
        asio::async_write(*pty, asio::buffer(*item.bytes), progress, handler);
        return;
    }
#endif
    asio::async_write(socket, asio::buffer(*item.bytes), progress, handler);
}
void Peer::read()
{
    auto self = shared_from_this();
    const auto epoch = generation;
    auto handler = [self, epoch](auto ec, size_t n)
    {
        if (self->closed || self->generation != epoch)
        {
            return;
        }
        if (ec)
        {
            self->close();
            return;
        }
        size_t offset = self->linkPasses() ? 0 : n;
        while (offset < n && !self->closed)
        {
            size_t space = 0;
            auto *dst = self->scanner.writable(space);
            const auto count = std::min(space, n - offset);
            if (!count)
            {
                self->close();
                return;
            }
            std::copy_n(self->input.data() + offset, count, dst);
            self->scanner.commit(count);
            offset += count;
            p::Scanner::Frame f;
            while (self->scanner.next(f) && !self->closed)
            {
                self->server.receive(*self, f);
                if (self->generation != epoch)
                {
                    return;
                }
            }
        }
        self->stale.expires_after(std::chrono::milliseconds(250));
        self->stale.async_wait(
            [self, epoch](auto error)
            {
                if (!error && !self->closed && self->generation == epoch)
                {
                    self->scanner.dropStale();
                    p::Scanner::Frame f;
                    while (self->scanner.next(f))
                    {
                        self->server.receive(*self, f);
                    }
                }
            });
        if (!self->closed)
        {
            self->read();
        }
    };
#ifndef _WIN32
    if (pty)
    {
        pty->async_read_some(asio::buffer(input), handler);
        return;
    }
#endif
    socket.async_read_some(asio::buffer(input), handler);
}
} // namespace
int main(int argc, char **argv)
{
    try
    {
        std::filesystem::path state = "vdev-state";
        unsigned port = 8765;
        namespace hw = drivelink::hwcaps;
        p::DeviceId device_id;
        const hw::Board *board = &hw::kBoardEsp32s3Devkit;
        bool pty = false, bench = false;
        bool safe_mode=false, test_setting = false;
        uint32_t link_trial_ms = 0;
        std::filesystem::path scenario_file;
        int64_t fail_after = -1;
        std::optional<std::string> image;
        std::optional<core_os::PsramMode> psram;
        for (int i = 1; i < argc; ++i)
        {
            std::string arg = argv[i];
            auto value = [&]()
            {
                if (++i >= argc)
                {
                    throw std::runtime_error("missing option value");
                }
                return std::string(argv[i]);
            };
            if (arg == "--state")
            {
                state = value();
            }
            else if (arg == "--port")
            {
                port = drivelink::parseUnsigned(value(), 65535);
            }
            else if (arg == "--device-id")
            {
                const auto bytes = drivelink::parseHex(value());
                if (bytes.empty() || !device_id.assign(bytes)) { throw std::runtime_error("device id needs 1–16 bytes of hex"); }
            }
            else if (arg == "--board")
            {
                const auto key = value();
                const auto found = std::ranges::find_if(hw::kAllBoards, [&](const hw::Board *entry) {
                    return key == hw::nameOf(entry->id);
                });
                if (found == hw::kAllBoards.end()) { throw std::runtime_error("unknown board " + key); }
                board = *found;
            }
            else if (arg == "--pty")
            {
                pty = true;
            }
            else if (arg == "--allow-crash")
            {
                bench = true;
            }
            else if(arg=="--scenario-file") {scenario_file=value();}
            else if(arg=="--safe-mode") {safe_mode=true;}
            else if(arg=="--test-setting") {test_setting=true;}
            else if(arg=="--link-trial-ms") {link_trial_ms=drivelink::parseUnsigned(value(),120000);}
            else if (arg == "--image")
            {
                image = value();
                if (!p::validImageName(*image)) { throw std::runtime_error("image name needs 1 to 16 printable ASCII bytes"); }
            }
            else if (arg == "--psram")
            {
                const auto mode = value();
                if (mode == "none") { psram = core_os::PsramMode::None; }
                else if (mode == "quad") { psram = core_os::PsramMode::Quad; }
                else if (mode == "octal") { psram = core_os::PsramMode::Octal; }
                else if (mode == "not-found") { psram = core_os::PsramMode::NotFound; }
                else { throw std::runtime_error("--psram takes none, quad, octal or not-found"); }
            }
            else if (arg == "--fail-writes-after")
            {
                fail_after = drivelink::parseUnsigned(value());
            }
            else if (arg == "--help")
            {
                std::cout << "drivelink-vdev [--state DIR] [--port PORT | --pty] [--allow-crash] "
                             "[--board ID] [--device-id HEX] [--fail-writes-after N] [--scenario-file PATH] [--safe-mode] [--test-setting] "
                             "[--link-trial-ms N] [--image NAME] [--psram none|quad|octal|not-found]\n";
                return 0;
            }
            else
            {
                throw std::runtime_error("unknown option: " + arg);
            }
        }
        // Test runs set DRIVELINK_VDEV_NO_SYNC=1: a flush per blob made SAVE
        // outlast the host's 1.5 s request deadline on Windows CI runners.
        if (environmentFlag("DRIVELINK_VDEV_NO_SYNC"))
        {
            core_os::native::setDurableWrites(false);
        }
        std::filesystem::create_directories(state);
        DirectoryLock lock(state / "process.lock");
        p::Sha256Digest baseline_elf{};
        const auto source_id=drivelink::parseHex(drivelink::vdev::buildId());
        std::copy_n(source_id.begin(),std::min(source_id.size(),baseline_elf.size()),baseline_elf.begin());
        core_os::native::setOtaBaseline(baseline_elf,drivelink::vdev::version());
        // The aux link compares it with each aux's. A simulated OTA leaves it: vdev itself still runs.
        drivelink::aux_common::Version own;
        if (!drivelink::aux_common::parseVersion(drivelink::vdev::version(),own)) { throw std::runtime_error("vdev version"); }
        core_os::native::setFirmwareVersion({own.major,own.minor,own.patch});
        core_os::native::setOtaDirectory(state);
#ifdef _WIN32
        TimerResolution timer_resolution;
        // Keep the simulated device responsive among normal-priority test work.
        if (environmentFlag("DRIVELINK_VDEV_TEST_PRIORITY") &&
            GetPriorityClass(GetCurrentProcess()) == NORMAL_PRIORITY_CLASS &&
            !SetPriorityClass(GetCurrentProcess(), ABOVE_NORMAL_PRIORITY_CLASS))
        {
            throw std::runtime_error("cannot set Windows vdev test priority: " + std::to_string(GetLastError()));
        }
#endif
        Server s(bench);
        s.trace_tests = environmentFlag("DRIVELINK_VDEV_TEST_TRACE");
        s.scenario_file=scenario_file;
        s.test_setting=test_setting;
        s.link_trial_ms=link_trial_ms;
        s.board = board;
        vdev::models::setBoard(*board);
        s.wire_tx = core::factoryLink(*board).tx_pin;
        s.wire_rx = core::factoryLink(*board).rx_pin;
        // The board's base image: the generic S3 image, the one H723 image.
        s.image = image ? *image : board->mcu->kind == hw::McuKind::Esp32s3 ? "esp32s3"
                                 : board->mcu->kind == hw::McuKind::Stm32h723 ? "stm32h723" : "";
        // The bench S3 has octal PSRAM; the H723 has none.
        s.psram = psram ? *psram : board->mcu->kind == hw::McuKind::Esp32s3 ? core_os::PsramMode::Octal
                                                                             : core_os::PsramMode::None;
        if (device_id.empty()) {
            const auto board_id = static_cast<uint8_t>(board->id);
            const std::array<uint8_t, 12> simulated_id{0x02, 0x44, 0x4C, 0, 0, board_id};
            const size_t size = board->mcu->kind == hw::McuKind::Esp32s3 ? 6U : simulated_id.size();
            device_id.assign(std::span{simulated_id}.first(size));
        }
        s.device_id = device_id;
        if (core_os::native::openFileStore(s.store, state / "kv") != 0 ||
            core_os::native::openBootFile(state / "boot.state") != 0)
        {
            throw std::runtime_error("cannot load persistent state");
        }
        if (fail_after >= 0)
        {
            core_os::native::failWritesAfter(s.store, static_cast<uint32_t>(fail_after));
        }
        if(safe_mode) {core_os::storeCrashCount(3);core_os::native::setResetWasCrash(true);}
        s.boot(true);
        if (pty)
        {
#ifdef _WIN32
            throw std::runtime_error("--pty is Linux-only");
#else
            auto peer = std::make_shared<Peer>(s, s.io);
            const int master = posix_openpt(O_RDWR | O_NOCTTY);
            if (master < 0 || grantpt(master) != 0 || unlockpt(master) != 0)
            {
                throw std::runtime_error("cannot open pty");
            }
            const char *name = ptsname(master);
            if (!name)
            {
                throw std::runtime_error("cannot name pty");
            }
            peer->slave = ::open(name, O_RDWR | O_NOCTTY);
            termios mode{};
            if (peer->slave < 0 || tcgetattr(peer->slave, &mode) != 0)
            {
                throw std::runtime_error("cannot configure pty");
            }
            cfmakeraw(&mode);
            if (tcsetattr(peer->slave, TCSANOW, &mode) != 0)
            {
                throw std::runtime_error("cannot set raw pty");
            }
            peer->pty = std::make_unique<asio::posix::stream_descriptor>(s.io, master);
            s.peer = peer;
            peer->read();
            std::cout << "READY serial://" << name << std::endl;
#endif
        }
        else
        {
            s.acceptor.open(asio::ip::tcp::v4());
            s.acceptor.set_option(asio::socket_base::reuse_address(true));
            s.acceptor.bind({asio::ip::address_v4::loopback(), static_cast<uint16_t>(port)});
            s.acceptor.listen();
            s.accept();
            std::cout << "READY tcp://127.0.0.1:" << s.acceptor.local_endpoint().port() << std::endl;
        }
        // Moves the encoders with their motors: the main's own and the simulated auxes'.
        vdev::models::MotorPlant plant;
        s.signals.async_wait(
            [&](auto ec, int)
            {
                if (!ec)
                {
                    s.stop();
                }
            });
        s.tick();
        s.io.run();
        return 0;
    }
    catch (const std::exception &e)
    {
        std::cerr << "vdev: " << e.what() << '\n';
        return 1;
    }
}
