#include "build_info.hpp"
#include "config_task.hpp"
#include "core/core_link.hpp"
#include "core/link_settings.hpp"
#include "core_os/boot_info.hpp"
#include "core_os/clock.hpp"
#include "core_os/diag_sink.hpp"
#include "core_os/realtime.hpp"
#include "core_os/native_boot.hpp"
#include "core_os/native_file.hpp"
#include "core_os/native_kv.hpp"
#include "core_link_platform_config.hpp"
#include "core_link_platform_vdev.hpp"
#include "diag_reporter.hpp"
#include "diag_restart.hpp"
#include "drivelink/client.hpp"
#include "drivelink/hwcaps/gen/boards.hpp"
#include "core_os/native_ota.hpp"
#include "core_os/native_task.hpp"
#include "drivelink/aux_common/identity.hpp"
#include "drivelink/link.hpp" // the device's, not libdrivelink's
#include "drivelink/protocol/framing.hpp"
#include "drivelink/protocol/identity_codec.hpp"
#include "core/persistence.hpp"
#include "frame_faults.hpp"
#include "link_port.hpp"
#include "board_models.hpp"
#include "motor_axes.hpp"
#include "motor_plant.hpp"
#include "older_core.hpp"
#include "pin_drive_sim.hpp"
#include "bus_sim.hpp"
#include "i2c_master_sim.hpp"
#include "spi_master_sim.hpp"
#include "rtos_native/device_clock.hpp"
#include <algorithm>
#include <array>
#include <asio.hpp>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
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
namespace link = drivelink::link;
namespace msg = p::defs::msg;
using drivelink::Bytes;

bool environmentFlag(const char *name)
{
    const auto *value = std::getenv(name);
    return value != nullptr && std::string_view(value) == "1";
}
#ifdef _WIN32
// Native loops wait on deadlines of the PC's clock. Request process-local 1 ms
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
// The socket of a TCP client, or the PTY. It moves bytes between that and Server::port.
struct Peer : std::enable_shared_from_this<Peer>
{
    Server &server;
    asio::ip::tcp::socket socket;
#ifndef _WIN32
    std::unique_ptr<asio::posix::stream_descriptor> pty;
    int slave = -1;
#endif
    asio::steady_timer stale;
    asio::steady_timer drain;
    std::array<uint8_t, 2048> input{};
    std::array<uint8_t, 256> discard{};
    bool closed = false, draining = false;
    bool writing = false, paused = false;
    bool detached = false; // the device rebooted: Server::port no longer belongs to this client
    uint64_t generation = 0;
    explicit Peer(Server &s, asio::io_context &io) : server(s), socket(io), stale(io), drain(io) {}
    ~Peer()
    {
#ifndef _WIN32
        if (slave >= 0)
        {
            ::close(slave);
        }
#endif
    }
    // A PTY is one link for good; a TCP client comes and goes.
    bool permanent() const
    {
#ifndef _WIN32
        return pty != nullptr;
#else
        return false;
#endif
    }
    void read();
    void resumeRead();
    void write();
    void close();
    void endForReboot(bool after_reply);
    void closeAfterReply();
    void drainRead();
    void finishDrain();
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
    // The way from the peer to the device's link and back. Its threads ask for this one with attention().
    std::atomic<bool> attention_posted{false};
    vdev::FrameFaults faults;
    vdev::LinkPort port{{[this] { attention(); }, [this](std::span<const uint8_t> frame) { return fromDevice(frame); },
                         [this](std::span<const uint8_t> frame) { return translated(frame); }}};
    vdev::ConfigTask config;
    // Between a lost client and the next one: the device still works on what the lost one sent.
    bool releasing = false, fencing = false;
    uint64_t releases = 0;
    // The device, made anew at each boot.
    uint64_t boots = 0;
    core_os::KvStore store;
    std::unique_ptr<core::Core> core;
    core::LinkSettings running_link;
    std::unique_ptr<link::Link> device_link;
    std::unique_ptr<core::CoreLink> core_link;
    std::unique_ptr<diag::Reporter> reporter;
    uint64_t last_rt_violations = 0;
    p::DeviceId device_id{};
    const drivelink::hwcaps::Board *board = &drivelink::hwcaps::kBoardEsp32s3Devkit;
    bool stopping = false;
    bool test_setting = false;
    // Opt-in, local test controls. No device wire operation is added.
    std::filesystem::path scenario_file;
    uint64_t scenario_sequence=0;
    int64_t scenario_poll=0;
    std::string scenario_action;
    bool scenario_waiting=false; // for the answer of an action that runs on the command task
    // --link-trial-ms: one length for every trial.
    uint32_t link_trial_ms=0;
    // The pins the simulated wires are on (the scenario "wires" moves them):
    // the board's factory UART pins, set with the board.
    unsigned wire_tx=0,wire_rx=0;
    // GET_INFO's image name (--image; by default the board's base image) and
    // the PSRAM the simulated board has (--psram), which closes pin groups.
    std::string image;
    core_os::PsramMode psram = core_os::PsramMode::Octal;
    // --core-version: what the image that vdev starts with speaks. An uploaded one speaks the current version.
    std::optional<vdev::OlderCore> older;
    bool speaks_older = false; // the running image; changes only while no Link runs
    // --update-loses-config: an uploaded image can't read the saved layout.
    bool update_loses_config = false;
    p::Sha256Digest baseline_elf{};

    explicit Server(bool trace)
        : config([this] { deviceReboots(); }, [this] { return faults.savesAnswered(); }, trace)
    {
    }
    ~Server() { shutDown(); }

    // From any thread: something for service() to do.
    void attention()
    {
        if (!attention_posted.exchange(true)) { asio::post(io, [this] { attention_posted = false; service(); }); }
    }
    void service()
    {
        if (peer)
        {
            peer->write();
            peer->resumeRead();
        }
        // The next client waits until the device has taken in all of the last one's bytes and the pass of
        // the command task that ran then has ended: a REBOOT that was answered still takes effect.
        if (releasing && !fencing && port.settled())
        {
            fencing = true;
            config.post([this, release = releases] {
                asio::post(io, [this, release] {
                    if (release != releases) { return; }
                    releasing = false;
                    promotePending();
                });
            });
        }
    }
    void toDevice(const vdev::FrameFaults::Passed &frames, const Bytes &bytes)
    {
        config.arrived(frames.commands, frames.saves);
        // A jump of the time between the two stamps of a ping would make the device take longer than the whole
        // round trip (simulation/D-109). fromDevice() ends it.
        if (frames.pings != 0) { rtos_util::native::beginSteady(); }
        port.received(bytes);
    }
    // A frame that the device's Link puts out. @return whether it gets lost
    bool fromDevice(std::span<const uint8_t> frame)
    {
        if (vdev::FrameFaults::isTimeReply(frame)) { rtos_util::native::endSteady(); }
        return faults.loses(frame);
    }
    std::vector<uint8_t> translated(std::span<const uint8_t> frame) const
    {
        if (speaks_older && older) { return older->fromDevice(frame); }
        return {frame.begin(), frame.end()};
    }
    // Before the first boot, with the board and the device ID set.
    void playOlder(unsigned version)
    {
        // Every release with an older core version was for the S3.
        if (board->mcu->kind != drivelink::hwcaps::McuKind::Esp32s3) { throw std::runtime_error("--core-version needs the ESP32-S3 board"); }
        if (device_id.size() != 6) { throw std::runtime_error("--core-version needs a device id of 6 bytes"); }
        older.emplace(version);
        faults.setRewrite([this](std::span<uint8_t> frame) { if (speaks_older && older) { older->toDevice(frame); } });
    }
    // Before the core boots. A layout in a format that the firmware doesn't know is one with another first byte: the
    // core refuses it and keeps it, and the image that wrote it finds it again after a rollback.
    void hideLayout(bool hide)
    {
        constexpr uint8_t kUnknownFormat = 0x40;
        for (const auto *key : core::persist::kLayoutKeys)
        {
            size_t size = 0;
            if (store.get(core::persist::kLayoutNamespace, key, nullptr, size) != core_os::kOk || size == 0) { continue; }
            Bytes blob(size);
            const bool read = store.get(core::persist::kLayoutNamespace, key, blob.data(), size) == core_os::kOk;
            if (!read || ((blob[0] & kUnknownFormat) != 0) == hide) { continue; }
            blob[0] ^= kUnknownFormat;
            if (store.set(core::persist::kLayoutNamespace, key, blob.data(), size) != core_os::kOk) { throw std::runtime_error("cannot change the saved layout"); }
        }
    }
    void received(std::span<const uint8_t> bytes)
    {
        Bytes passed;
        const auto frames = faults.receive(bytes, passed);
        toDevice(frames, passed);
    }
    void releaseHeld()
    {
        Bytes passed;
        const auto frames = faults.release(passed);
        toDevice(frames, passed);
    }
    // The connection of `peer`, a new client or the PTY of a device that has booted.
    void openPort()
    {
        faults.clear();
        port.open(!peer->permanent());
        peer->read();
    }
    void clientLost()
    {
        port.lose();
        // As the H723 on its USB link (multi_controller/D-114): the connection closes, then the core disarms.
        if (!running_link.uart() && core->disarm(core::DisarmReason::Watchdog))
        {
            core_os::reportDiag(p::defs::diag::codes::core::kUsbLinkLost, 0, 0, 0);
        }
        config.forgetWaiting();
        pending_timer.cancel();
        releasing = true;
        fencing = false;
        ++releases;
        service();
    }
    // core_os::reboot(), from the command task.
    void deviceReboots()
    {
        asio::post(io, [this, boot_number = boots] {
            if (!stopping && boot_number == boots) { reboot(true); }
        });
    }
    // `after_reply`: by request or at the end of a link trial, not by the scenario.
    void reboot(bool after_reply)
    {
        if (peer) { peer->endForReboot(after_reply); }
        port.lose();
        boot();
    }
    void shutDown()
    {
        config.end();
        port.interrupt(true);
        reporter.reset();
        core_link.reset();
        device_link.reset();
        config.finish();
        core.reset();
    }
    void boot(bool first = false)
    {
        const bool rolls_back = core && core->ota().bootInfo().pending;
        shutDown();
        if (update_loses_config && core_os::otaImageUnconfirmed()) { hideLayout(true); }
        else if (update_loses_config && rolls_back) { hideLayout(false); }
        vdev::models::newBoot();
        if (!first)
        {
            core_os::native::setResetWasCrash(false);
        }
        core_os::native::resetBootClock();
        diag::native::restart();
        ++boots;
        core::CoreConfig config_values;
        config_values.board = board;
        drivelink::vdev::resetPinDrive(*board->mcu);
        if (link_trial_ms) { config_values.link_trial = {link_trial_ms, link_trial_ms}; }
        static core::SystemTypeStorage system_type; // one board per run
        config_values.system_type = &core::systemTypeFor(*board, system_type);
        if (test_setting) { config_values.system_type = &testSystemType(*config_values.system_type); }
        // By default the bench S3 (N16R8): octal PSRAM, both pin groups closed.
        core_os::native::setPsramMode(psram);
        core = core::bringUp(store, config_values, vdev::models::moduleTypes()).core;
        if (!core || !core->start().ok())
        {
            throw std::runtime_error("core boot failed");
        }
        running_link = core->link().running();
        const auto &boot_info=core->ota().bootInfo();
        speaks_older = older && boot_info.elf == baseline_elf;
        std::string version=boot_info.version.data();
        if (!version.ends_with("-vdev")) { version+="-vdev"; }
        vdev::setIdentity(device_id, version, drivelink::hex(boot_info.elf).substr(0, 16), image);
        startLink();
        scenario_poll = 0; // the boot clock restarted
        releasing = false; // the last client's work ended with the last boot
        ++releases;
        // As on a PTY at vdev's own start, a client that connects after the boot doesn't see its Boot event:
        // it would take it for a reboot and give up its open requests (simulation/D-75).
        const bool client_stayed = peer && peer->permanent();
        faults.setBootEventLost(!client_stayed);
        // Before the reporter starts. Its first try would fail otherwise, and the next one comes 100 ms later.
        if (client_stayed) { openPort(); }
        startReporter();
        promotePending();
    }
    void startLink()
    {
        port.interrupt(false);
        device_link = std::make_unique<link::Link>(
            port.transport(), link::Config{core::platform::kMaxPayload, 8, 8, {"link_rx", 8192, 5}, {"link_tx", 8192, 5}});
        config.begin(*core);
        core_link = std::make_unique<core::CoreLink>(*core, *device_link);
        if (!core_link->isValid()) { throw std::runtime_error("command link failed to start"); }
    }
    void startReporter()
    {
        const auto summary = core::bootSummary(core.get());
        diag::ReporterConfig reporter_config;
        reporter_config.setBoot(summary.instances_ok, summary.instances_failed, summary.safe_mode);
        reporter = std::make_unique<diag::Reporter>(*device_link, reporter_config);
        if (!reporter->isValid()) { throw std::runtime_error("diagnostics reporter failed to start"); }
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
        if(scenario_file.empty() || scenario_waiting || now<scenario_poll) {return;}
        scenario_poll=now+100000;
        std::ifstream input(scenario_file);std::array<char,129> line{};
        input.getline(line.data(),line.size());
        const bool whole=input && input.gcount()<=128;
        input.close(); // an action can take long, and Windows keeps an open file from being removed
        if(!whole) {return;}
        std::istringstream command(line.data());uint64_t sequence=0;std::string action;
        if(!(command>>sequence>>action) || sequence<=scenario_sequence) {return;}
        scenario_sequence=sequence;scenario_action=action;
        auto outcome=setDrops(action,command);
        if(outcome==Outcome::Unknown) {outcome=i2cAction(action,command);}
        if(outcome==Outcome::Unknown) {outcome=wiringAction(action,command);}
        if(outcome==Outcome::Unknown) {outcome=runAction(action,command);}
        scenario_waiting=outcome==Outcome::Later;
        if(!scenario_waiting) {answerScenario(outcome);}
    }
    // What became of a scenario action. Only one that ran is confirmed with SCENARIO. Later: it
    // calls answerScenario() itself.
    enum class Outcome {Unknown,Refused,Ran,Later};
    static Outcome ranIf(bool valid) {return valid?Outcome::Ran:Outcome::Refused;}
    void answerScenario(Outcome outcome)
    {
        scenario_waiting=false;
        std::ostringstream answer;
        answer<<(outcome==Outcome::Ran?"SCENARIO ":"REFUSED ")<<scenario_sequence<<' '<<scenario_action
              <<(outcome==Outcome::Ran?"":outcome==Outcome::Unknown?": unknown action":": bad arguments");
        // For a sender that doesn't own this process (host/test/bench/scenario.py), before the printed line.
        if(auto file=besideScenario(".answer"); !(file<<answer.str()<<std::endl)) {
            std::cerr<<"vdev: cannot write the answer beside "<<scenario_file<<'\n';
        }
        std::cout<<answer.str()<<std::endl;
    }
    // drop-*: how many of the next requests or replies of one kind get lost.
    Outcome setDrops(std::string_view action, std::istream &command)
    {
        const auto limit=vdev::FrameFaults::dropLimit(action);
        if(!limit) {return Outcome::Unknown;}
        unsigned n=0;
        if(!number(command,n) || !atEnd(command) || n>*limit) {return Outcome::Refused;}
        faults.setDrops(action,n);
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
            const bool plugged=action=="spi-replug";
            std::string first;
            if(!(command>>first)) {return Outcome::Refused;}
            if(first=="all") {
                if(!atEnd(command)) {return Outcome::Refused;}
                vdev::spi::plugEveryAux(plugged);return Outcome::Ran;
            }
            std::istringstream digits(first);
            unsigned unit=0,slot=0;
            return ranIf(number(digits,unit) && number(command,slot) && atEnd(command) && vdev::spi::plugAux(unit,slot,plugged));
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
            config.setSlow(ms);return Outcome::Ran;
        }
        if(action=="slow-writes") {
            unsigned ms=0;
            if(!number(command,ms) || !atEnd(command) || ms>3000) {return Outcome::Refused;}
            config.setSlowWrites(ms);return Outcome::Ran;
        }
        if(action=="loop-stall") {
            // Busy-wait one tick of a running loop (the bench stall, without its
            // wire gate): its sources age and its subscriptions pause.
            unsigned loop=0,ms=0;
            const bool valid=number(command,loop) && number(command,ms) && atEnd(command) && loop<=255 && ms>=1 && ms<=10000;
            if(!valid) {return Outcome::Refused;}
            // On the command task, which adds and removes loops.
            config.post([this,loop,ms] {
                auto *target=core->findLoop(uint8_t(loop));
                if(target) {target->benchStall(ms*1000U);}
                asio::post(io,[this,ran=target!=nullptr] {answerScenario(ranIf(ran));});
            });
            return Outcome::Later;
        }
        if(action=="wires") {
            unsigned tx=0,rx=0;
            if(!number(command,tx) || !number(command,rx) || !atEnd(command) || tx>=64 || rx>=64) {return Outcome::Refused;}
            wire_tx=tx;wire_rx=rx;return Outcome::Ran;
        }
        if(action=="aux-outputs") {return ranIf(writeAuxOutputs(command));}
        if(action=="stats") {
            if(!atEnd(command)) {return Outcome::Refused;}
            // The command groups belong to the command task.
            config.post([this] {asio::post(io,[this,groups=commandGroups()] {writeStats(groups);answerScenario(Outcome::Ran);});});
            return Outcome::Later;
        }
        // The others take no arguments.
        struct Plain {std::string_view action;void (*run)(Server &);};
        static constexpr Plain all[]={
            {"fault",[](Server &) {core_os::raiseDiag(p::defs::diag::codes::core::kLoopStalled,0);}},
            {"fault-clear",[](Server &) {core_os::clearDiag(p::defs::diag::codes::core::kLoopStalled,0);}},
            {"stall",[](Server &s) {s.faults.setStalled(true);}},
            {"resume",[](Server &s) {s.faults.setStalled(false);}},
            {"reboot",[](Server &s) {s.reboot(false);}},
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
    // The lines of `stats` on the configured command groups. From the command task.
    std::string commandGroups() const
    {
        std::ostringstream lines;
        for(size_t i=0;i<core->groups().capacity(core::GroupKind::Command);++i) {
            const auto &g=*core->groups().info(core::GroupKind::Command,uint8_t(i));
            if(g.configured) {lines<<"group "<<i<<' '<<unsigned(g.loop)<<' '<<unsigned(g.count)<<'\n';}
        }
        return lines.str();
    }
    void writeStats(const std::string &groups) const
    {
        const auto counts=faults.counts();
        auto output=besideScenario(".stats");
        output<<"prefix "<<counts.prefixes<<"\nvalues "<<counts.values<<'\n';
        output<<"disarms "<<counts.disarms<<'\n';
        output<<"reboots "<<counts.reboots<<'\n';
        output<<"actions "<<counts.actions<<'\n';
        output<<"confirms "<<counts.confirms<<'\n';
        output<<"sets "<<counts.sets<<'\n';
        output<<groups;
    }
    void tick()
    {
        if (stopping)
        {
            return;
        }
        scenario();
        if (!core_os::native::bootFileHealthy())
        {
            throw std::runtime_error("crash state persistence failed");
        }
        if (port.isOpen())
        {
            const auto violations = core_os::realtimeViolations();
            if (violations != last_rt_violations) {
                std::cerr << "real-time guard violations: " << violations << '\n';
                last_rt_violations = violations;
            }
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
        if (stopping || releasing || !pending_peer || (peer && !peer->closed))
        {
            return;
        }
        pending_timer.cancel();
        peer = std::move(pending_peer);
        openPort();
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
                                  if (releasing && pending_peer)
                                  {
                                      next->close(); // one waits already for the device to end the last one's work
                                  }
                                  else if (!peer || peer->closed)
                                  {
                                      pending_timer.cancel();
                                      if (pending_peer)
                                      {
                                          pending_peer->close();
                                      }
                                      pending_peer = next;
                                      promotePending();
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
                                              if (!timer_ec && pending_peer == next && !peer->closed)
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
        shutDown();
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
#ifndef _WIN32
    if (pty)
    {
        (void)pty->close(ec);
    }
#endif
    if (server.peer.get() == this && !detached && !server.stopping)
    {
        server.clientLost();
    }
}
// The device reboots. A TCP client loses its connection, a PTY loses what is under way.
void Peer::endForReboot(bool after_reply)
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
        writing = paused = false;
        return;
    }
#endif
    detached = true;
    if (after_reply) { closeAfterReply(); }
    else { close(); }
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
        const auto &running = server.running_link;
        if (!running.uart())
        {
            return true;
        }
        if (running.tx_pin != server.wire_tx || running.rx_pin != server.wire_rx)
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
                           { return rate.first == speed && rate.second == running.rate(); });
    }
#endif
    return true;
}
// Write what the device's link has put out, one write at a time.
void Peer::write()
{
    if (closed || writing)
    {
        return;
    }
    const auto bytes = std::make_shared<const Bytes>(server.port.take());
    if (bytes->empty())
    {
        return;
    }
    if (!linkPasses())
    {
        server.port.sent(bytes->size()); // but nobody can read it
        return;
    }
    writing = true;
    auto self = shared_from_this();
    const auto epoch = generation;
    auto handler = [self, bytes, epoch](auto ec, size_t sent)
    {
        if (self->detached || self->generation != epoch || self->server.stopping)
        {
            return;
        }
        self->writing = false;
        // The client can read the reply and close before this runs. A reply
        // that got out whole takes effect all the same, as on a device.
        self->server.port.sent(sent);
        if (ec)
        {
            self->close();
        }
        self->server.service();
    };
    // The completion condition runs before every low-level write in Asio's
    // composed operation. A canceled generation must not reissue a partial
    // write whose successful completion had already been queued at cancel().
    auto progress = [self, epoch](const asio::error_code &ec, size_t transferred) -> size_t
    { return !self->closed && self->generation == epoch ? asio::transfer_all()(ec, transferred) : 0; };
#ifndef _WIN32
    if (pty)
    {
        asio::async_write(*pty, asio::buffer(*bytes), progress, handler);
        return;
    }
#endif
    asio::async_write(socket, asio::buffer(*bytes), progress, handler);
}
void Peer::resumeRead()
{
    if (paused)
    {
        paused = false;
        read();
    }
}
void Peer::read()
{
    if (closed)
    {
        return;
    }
    if (!server.port.hasRoom(input.size()))
    {
        paused = true; // until the device has taken some in
        return;
    }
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
        if (self->linkPasses())
        {
            self->server.received(std::span<const uint8_t>(self->input).first(n));
        }
        self->stale.cancel();
        if (self->server.faults.holding())
        {
            self->stale.expires_after(std::chrono::milliseconds(100));
            self->stale.async_wait(
                [self, epoch](auto error)
                {
                    if (!error && !self->closed && self->generation == epoch)
                    {
                        self->server.releaseHeld();
                    }
                });
        }
        self->read();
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
        bool safe_mode=false, test_setting = false, pc_clock = false;
        uint32_t link_trial_ms = 0;
        std::filesystem::path scenario_file;
        int64_t fail_after = -1;
        std::optional<std::string> image;
        std::optional<core_os::PsramMode> psram;
        std::optional<unsigned> core_version;
        bool update_loses_config = false;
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
            else if(arg=="--pc-clock") {pc_clock=true;}
            else if(arg=="--core-version") {core_version=drivelink::parseUnsigned(value(),255);}
            else if(arg=="--update-loses-config") {update_loses_config=true;}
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
                             "[--link-trial-ms N] [--image NAME] [--psram none|quad|octal|not-found] [--pc-clock] "
                             "[--core-version 12] [--update-loses-config]\n";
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
        core::platform::kBenchCrash = bench;
        core_os::native::setClockWaits(!pc_clock);
        Server s(environmentFlag("DRIVELINK_VDEV_TEST_TRACE"));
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
        if (core_version) { s.playOlder(*core_version); }
        s.update_loses_config = update_loses_config;
        s.baseline_elf = baseline_elf;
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
            s.openPort();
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
