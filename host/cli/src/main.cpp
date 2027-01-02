#include "commands.hpp"
#include "commands_app.hpp"
#include "config_command.hpp"
#include "firmware_command.hpp"
#include "drivelink/protocol/defs.hpp"
#include "drivelink/protocol/gen/registry.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <mutex>
#include <string_view>
#include <thread>
#include <utility>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#endif

namespace cli
{
namespace
{
constexpr const char *kHelp = R"(drivelink-cli --endpoint tcp://127.0.0.1:8765|serial://COM3 [--json]
  [--baud auto|RATE] [--timeout-ms 1500] COMMAND [ARGS]
  [--device ALIAS|ID --token TOKEN [--client-name NAME]]   (through drivelink-agent)
  [--lease]                    Through an agent: take the control lease first (needs --device)
  agent-devices                Through an agent: list its devices and lease holders (needs --token, no --device)
  agent-clients                Through an agent: list the device's clients and the lease holder (needs --device)
  agent-browse                 Find agents on the local network (mDNS); --timeout-ms N (default 1500)
  time-ping | time-sync [DURATION_S]
  versions [--channel release|main]     Published versions, and with --endpoint what each means for this device
  firmware find [--port PORT]           The serial ports, and with --endpoint the device with its auxes.
                                        --port says what the board there is: an ESP32-S3, which it resets, or an STM32 in DFU
  firmware download [CHOICE] [--image NAME]...   Fill the cache for this device, or for the named images
  firmware check [CHOICE]               What an install would do; changes nothing
  firmware install [CHOICE] --yes       Download, check, back up the configuration, install, main and auxes as a set
  firmware recover NODE [CHOICE] --yes  Rewrite an aux's lost bootloader, then its app
  firmware recover --port PORT [--image NAME] [--erase-all] [--board ID] [CHOICE] --yes
                                        Install on a board on a cable, main or aux: blank, broken, or cut before. PORT is the
                                        serial port of an ESP32-S3, or dfu://SERIAL or dfu (the only one) for an STM32 in its USB
                                        loader. Without --image, the image it has. A blank ESP32-S3 gets esp32s3, and a blank STM32
                                        needs --image. With --file it makes another board of it, such as an F411 on the other bus.
                                        --erase-all also clears the saved configuration of an ESP32-S3. --board refuses any other
                                        board
  firmware driver --port dfu[://SERIAL] --yes   Windows: give an STM32 in DFU the USB driver that it needs, as install and
                                        recover do by themselves. --no-prompt fails without administrator rights
    CHOICE: [--channel release|main] [--version VERSION]   (default: the newest that fits)
            [--file PACKAGE|IMAGE] [--aux LABEL=FILE]... [--trust-file]   files that aren't from DriveLink's list
            [--main-only] [--reinstall] [--allow-core-mismatch] [--backup FILE | --no-backup]
            [--cable]   install: write the main over its cable (serial port or DFU), also when its link would do
    Without --yes the plan is printed, nothing changes, and the exit code is 2.
  ota-status | ota-abort | ota-confirm
  ota-upload IMAGE [--upload-only | --no-confirm] [--window 1..4]
  ota-begin SIZE SHA256_HEX | ota-write OFFSET CHUNK_HEX | ota-finish
  aux-update NODE IMAGE [--allow-version-mismatch]   Update an aux controller's firmware
  aux-recover NODE BOOT_IMAGE [APP_IMAGE] [--allow-version-mismatch]
                               Rewrite an aux's lost bootloader (STM32F411), then update its app
  aux-update-status | aux-update-abort
                               NODE is a link.aux instance: its label or TYPE:INSTANCE
  app check [--channel release|main]
                               Look for a newer version of DriveLink itself (without --endpoint)
  app update [--channel release|main] [--yes] | app rollback [--yes]
                               Install it, or go back to the version before. On Ubuntu this changes
                               all DriveLink packages and asks for an administrator's password
  app source release|main      Ubuntu: the channel that apt gets DriveLink from
  info | types | items TYPE | enums TYPE ITEM | codes
  instances [pending] | add TYPE LABEL [LOOP] | remove TYPE INSTANCE
  label TYPE INSTANCE LABEL | discard
  name [TEXT]                  Read or rename device (empty TEXT clears)
  get REF... | get-pending REF... | set REF=VALUE...
  config export [FILE] [--pending] [--all-params] [--include-device-id] [--schema URI]
  config schema [FILE] [--patch]
  config plan FILE [--output FILE] [--patch [--expand]] [--planning-data FILE]
                   [--board BOARD] [--aux-board LABEL=BOARD] [--baseline FILE]
                   [--uart-link-pins TX,RX] [--reassign]
                   (offline without --endpoint)
  config validate FILE [--patch]
  config diff FILE [--patch] [--reset-defaults] [--force-device]
  config apply FILE [--patch] [--reset-defaults] [--force-device] [--discard-pending]
                    [--allow-safe-mode] [--no-save | --reboot [--wait [--wait-timeout-ms N]]]
  action REF [ARG...] [--blob HEX]
  save | revert | factory-reset | reboot | reboot-to-loader | exit-safe-mode | link-confirm
  arm | disarm | ack-fault
  status [COUNT] | events [COUNT] | diag-info | diag-entries | diag-clear
  groups | sub-config GROUP LOOP DIVIDER [REF...] | cmd-config GROUP LOOP [REF...]
  sub-enable GROUP true|false | sub-clear GROUP | cmd-clear GROUP
  sub-stream GROUP [COUNT] | cmd-send GROUP COUNTER [VALUE...]
  sub-csv GROUP COUNT | cmd-run GROUP PERIOD_MS COUNT [VALUE...]
  keepalive GROUP PERIOD_MS COUNT
  bench-stall LOOP DURATION_MS (bench-enabled firmware only)
  task-stats | heap-stats | crash-record
  capture-config LOOP DIVIDER SAMPLES PRE_TRIGGER TRIGGER REF...
    TRIGGER: manual | value_change REF | threshold REF rising|falling VALUE
  capture-arm | capture-trigger | capture-abort | capture-status
  capture-wait [TIMEOUT_MS]   (until done: the CaptureDone event, if seen, and STATUS)
  capture-read [--csv]   (a done capture; CSV time is relative to the trigger)
  testgen-start LOOP REF WAVE OFFSET AMPLITUDE F0 F1 DURATION_MS REPEAT
  testgen-stop LOOP | testgen-status LOOP | testgen-wait LOOP [TIMEOUT_MS]
  testgen-run GROUP PERIOD_MS TIMEOUT_MS LOOP REF WAVE OFFSET AMPLITUDE F0 F1 DURATION_MS REPEAT
    WAVE: step | square | ramp | sine | chirp_linear | chirp_log
    Use zero for unused frequencies. REPEAT=0 runs until stopped/disarmed.
    testgen-run arms, feeds keepalives, runs the test, and disarms on exit.
REF is TYPE:INSTANCE:ITEM; IDs accept decimal or 0xHEX.
--baud defaults to auto (finds the serial rate; give a number for a fixed rate).
Values use device descriptors: true/false, integers, floats, enum names.
disarm is sent at once, without reading the device first; with --baud auto it also finds the rate.
Writes are never retried, except ota-upload, aux-update and aux-recover resending identical chunks after STATUS,
and disarm while it finds the rate.
A write timeout has an unknown outcome (JSON: "outcome_unknown": true).
A device of an older core version (v12, firmware v0.2.0 to v0.3.2) takes only info, the ota- commands, disarm
and reboot: ota-upload brings it up to date.
JSON is one envelope per command or one per watched event (NDJSON). A command's
envelope adds "diag", the device's diag records that arrived while it ran; a failed
command waits 250 ms for them. The firmware commands print {"progress": ...} envelopes before
the last one, and a failure has a fixed "code" and the "next" step.
Through an agent: --endpoint tcp://HOST:47620 --device ALIAS|ID --token TOKEN.
The token may come from DRIVELINK_AGENT_TOKEN; --client-name defaults to drivelink-cli.
--lease takes the device's control lease (preempting a holder) before the command; it
ends when this process exits, and the agent then disarms the device and clears this
client's command groups. Exclusive operations (arm, save, reboot, ...) need the lease.
Among config commands, only config apply accepts --lease.
Exit: 0 success, 1 internal, 2 usage, 3 connection, 4 timeout, 5 rejection, 6 protocol.
)";

// The device's diag records that arrived while one command ran (at most
// kDiagCaptureLimit), for its envelope's "diag" array. A Session observer
// fills it from the callback thread, apart from the commands' own event reads.
constexpr size_t kDiagCaptureLimit = 32;
// A record that a failing command raises may leave after its reply: the
// reporter sends within diag.poll_ms (20 ms by default). A failed command
// waits this long for it.
constexpr std::chrono::milliseconds kDiagGrace{250};
struct DiagCapture
{
    std::mutex mutex;
    Json records = Json::array();
    void add(const Frame &frame)
    {
        if (frame.type != protocol::defs::msg::kDiagEvent) { return; }
        Event event;
        try { event = Client::decodeEvent(frame); } catch (const Error &) { return; }
        if (const auto *record = std::get_if<DiagRecord>(&event))
        {
            std::lock_guard lock(mutex);
            if (records.size() < kDiagCaptureLimit) { records.push_back(toJson(*record)); }
        }
    }
    Json take()
    {
        std::lock_guard lock(mutex);
        return std::exchange(records, Json::array());
    }
};
// What a failed `disarm` means for the device: whether DISARM went out and what
// became of it. `found_rate`: the rate search's DISARM was answered.
void explainDisarm(Error &e, bool found_rate)
{
    if (e.kind == ErrorKind::Usage) { return; }
    const std::string what = e.what();
    const bool request = e.has_request_context && e.family == static_cast<uint8_t>(protocol::defs::Family::System) &&
                         e.op == static_cast<uint8_t>(protocol::defs::SystemOp::Disarm);
    if (found_rate) { e.setMessage(what + "; the device answered a first DISARM, but not the one that repeats it"); }
    else if (request && e.outcome_unknown)
    {
        e.setMessage(e.kind == ErrorKind::Timeout ? "DISARM was sent but not answered; the device may still be armed"
                                                  : what + "; DISARM was sent, and the device may still be armed");
    }
    else if (request && e.peer_version) { e.setMessage(what + "; the device refused DISARM"); }
    else if (e.kind != ErrorKind::Rejected || !request) { e.setMessage(what + "; this command sent no DISARM"); }
}

int emitConfig(const ConfigCommandResult &result, bool json)
{
    if (!result.error)
    {
        if (json) { emit(result.data, true); }
        else { std::cout << result.text; }
        return 0;
    }
    const auto &error = *result.error;
    const int code = exitCode(error);
    if (json)
    {
        auto out = errorJson(error, code);
        out["outcome_unknown"] = error.outcome_unknown;
        out["data"] = result.data;
        std::cout << out.dump() << '\n';
    }
    else { std::cerr << "error: " << error.what() << '\n' << result.text; }
    return code;
}

#ifdef _WIN32
// main's narrow argv follows the Windows ANSI code page. Device names
// are UTF-8 even on machines whose system code page is not UTF-8.
std::vector<std::string> arguments(int, char **)
{
    int count = 0;
    const auto wide = CommandLineToArgvW(GetCommandLineW(), &count);
    if (!wide) { throw std::runtime_error("cannot decode Windows command line"); }
    const auto release = [](wchar_t **p) { LocalFree(p); };
    const std::unique_ptr<wchar_t *, decltype(release)> owned(wide, release);
    std::vector<std::string> utf8;
    utf8.reserve(count);
    for (int i = 0; i < count; ++i) {
        const int size = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide[i], -1,
                                            nullptr, 0, nullptr, nullptr);
        if (!size) { usage("invalid Unicode command-line argument"); }
        std::string value(static_cast<size_t>(size), '\0');
        if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide[i], -1,
                                 value.data(), size, nullptr, nullptr)) {
            usage("invalid Unicode command-line argument");
        }
        value.pop_back(); utf8.push_back(std::move(value));
    }
    return utf8;
}
#else
std::vector<std::string> arguments(int argc, char **argv) { return {argv, argv + argc}; }
#endif

struct Options
{
    std::string endpoint, token, device, client_name = "drivelink-cli";
    bool have_token = false, lease = false, help = false;
    SessionOptions session;
    std::vector<std::string> args; // the command and its arguments

    bool tcp() const { return endpoint.rfind("tcp://", 0) == 0; }
};
// The options before the command; what follows the command is its own. `--help`
// ends the parsing.
Options parseOptions(const std::vector<std::string> &argv)
{
    Options options;
    options.session.baud = kBaudAuto;
    // Short CLI commands own their explicit time measurement; background
    // pings would alter recorded/replayed wire conversations.
    options.session.periodic_time = false;
    for (size_t i = 1; i < argv.size(); ++i)
    {
        const auto &arg = argv[i];
        const auto value = [&]
        {
            if (++i >= argv.size()) { usage("missing value for " + arg); }
            return argv[i];
        };
        if (arg == "--json") { continue; } // read before anything else, in main
        if (arg == "--endpoint") { options.endpoint = value(); }
        else if (arg == "--baud")
        {
            const auto v = value();
            options.session.baud = v == "auto" ? kBaudAuto : parseUnsigned(v, 4000000);
        }
        else if (arg == "--token")
        {
            options.token = value();
            options.have_token = true;
        }
        else if (arg == "--device")
        {
            options.device = value();
            if (options.device.empty()) { usage("--device needs an alias or device id"); }
        }
        else if (arg == "--lease") { options.lease = true; }
        else if (arg == "--client-name") { options.client_name = value(); }
        else if (arg == "--timeout-ms") { options.session.timeout = std::chrono::milliseconds(parseUnsigned(value(), 60000)); }
        else if (arg == "--help")
        {
            options.help = true;
            return options;
        }
        else
        {
            options.args.assign(argv.begin() + static_cast<std::ptrdiff_t>(i), argv.end());
            return options;
        }
    }
    return options;
}

// --- Commands about agents ------------------------------------------------------

// An agent's records: in JSON a list under `name`, else a line for each.
template <class Record>
void emitRecords(const char *name, const std::vector<Record> &records, std::string (*line)(const Record &), bool json)
{
    if (json)
    {
        Json list = Json::array();
        for (const auto &record : records) { list.push_back(toJson(record)); }
        emit({{name, list}}, true);
        return;
    }
    for (const auto &record : records) { std::cout << line(record) << '\n'; }
}
void browse(Options &options, bool json)
{
    const auto &args = options.args;
    // --timeout-ms may also follow the command.
    if (args.size() == 3 && args[1] == "--timeout-ms")
    {
        options.session.timeout = std::chrono::milliseconds(parseUnsigned(args[2], 60000));
    }
    else if (args.size() != 1) { usage("agent-browse [--timeout-ms N] takes no other arguments"); }
    if (!options.endpoint.empty()) { usage("agent-browse finds agents; omit --endpoint"); }
    if (!options.device.empty()) { usage("agent-browse finds agents; omit --device"); }
    if (options.have_token) { usage("agent-browse finds agents; omit --token"); }
    if (options.lease) { usage("--lease does not apply to agent-browse"); }
    const auto found = discovery::browseAgents(options.session.timeout);
    if (found.empty() && !json) { std::cout << "No agents found.\n"; }
    else { emitRecords("agents", found, browseLine, json); }
}
constexpr auto kClientKind = static_cast<uint8_t>(protocol::defs::AgentClientKind::Cli);
void listDevices(const Options &options, bool json)
{
    if (options.args.size() != 1) { usage("agent-devices takes no arguments"); }
    if (!options.device.empty()) { usage("agent-devices lists devices; omit --device"); }
    if (!options.tcp()) { usage("agent-devices needs a tcp:// agent endpoint"); }
    if (options.token.empty()) { usage("agent-devices needs --token or DRIVELINK_AGENT_TOKEN"); }
    emitRecords("devices",
                listAgentDevices(options.endpoint, options.token, options.session.timeout, options.client_name, kClientKind),
                deviceLine, json);
}
void listClients(const Options &options, Session &session, bool json)
{
    if (options.args.size() != 1) { usage("agent-clients takes no arguments"); }
    emitRecords("clients", agentClients(session), clientLine, json);
}

// --- Running the command --------------------------------------------------------

// What the report of a failed run needs to know about it.
struct Attempt
{
    const std::shared_ptr<DiagCapture> diag = std::make_shared<DiagCapture>();
    bool disarm = false;     // the command is `disarm`
    bool found_rate = false; // its rate search was answered
};
// The GET_INFO that opens a session. A Boot event fails it, and the records of that boot follow at once. `events`
// asks again on the session that is receiving them: another process would open the port too late to see them.
void readInfo(Client &client, bool across_boot)
{
    constexpr unsigned kBoots = 3;
    for (unsigned boots = 0;; ++boots)
    {
        try
        {
            client.info();
            return;
        }
        catch (const Error &e)
        {
            if (!across_boot || !e.boot_changed || boots == kBoots) { throw; }
        }
    }
}
// What also works on a device of an older core version that can be updated (distribution/D-52).
bool inUpdateMode(const std::string &command)
{
    constexpr std::array<std::string_view, 4> others{"info", "disarm", "reboot", "reboot-to-loader"};
    return command.starts_with("ota-") || std::ranges::find(others, command) != others.end();
}
// Runs a command that needs a session with the device.
void runInSession(Options &options, bool json, Attempt &attempt)
{
    const auto &args = options.args;
    // DISARM must reach a device that can't answer GET_INFO: a stall on the
    // config task's core starves it, while link RX still serves DISARM. Its
    // own reply shows another core version, so nothing is read first, and
    // the arguments are checked before the rate search can send it.
    attempt.disarm = args[0] == "disarm";
    if (attempt.disarm && args.size() != 1) { usage("disarm takes no arguments"); }
    options.session.detect_with_disarm = attempt.disarm;
    options.session.update_mode = inUpdateMode(args[0]);
    Session session(options.endpoint, options.session);
    attempt.found_rate = !options.tcp() && options.session.baud == kBaudAuto;
    Client client(session);
    if (!attempt.disarm) { readInfo(client, args[0] == "events"); }
    if (options.lease) { agentLeaseTake(session); }
    const auto observer = session.observe([diag = attempt.diag](const Frame &frame) { diag->add(frame); });
    if (args[0] == "agent-clients")
    {
        listClients(options, session, json);
        return;
    }
    Json result;
    try
    {
        result = runCommand({client, session, args, json, options.endpoint, options.device});
    }
    catch (const Error &e)
    {
        if (e.kind == ErrorKind::Rejected || e.kind == ErrorKind::Timeout)
        {
            std::this_thread::sleep_for(kDiagGrace);
        }
        session.unobserve(observer);
        throw;
    }
    session.unobserve(observer);
    if (!result.is_null()) { emit(result, json, attempt.diag->take()); }
}
int run(Options options, bool json, Attempt &attempt)
{
    const auto &args = options.args;
    if (options.help)
    {
        if (json) { emit({{"help", kHelp}}, true); }
        else { std::cout << kHelp; }
        return 0;
    }
    if (!args.empty() && args[0] == "agent-browse")
    {
        browse(options, json);
        return 0;
    }
    if (!args.empty() && args[0] == "app")
    {
        if (!options.endpoint.empty() || !options.device.empty() || options.lease)
        {
            usage("app works without a device; omit --endpoint, --device and --lease");
        }
        return runApp(args, json);
    }
    const bool config_plan = args.size() >= 2 && args[0] == "config" && args[1] == "plan";
    const bool firmware = !args.empty() && (args[0] == "versions" || args[0] == "firmware");
    if (args.empty() || (options.endpoint.empty() && !config_plan && !firmware)) { usage("--endpoint and COMMAND required; use --help"); }
    if (!options.have_token)
    {
        // The environment is only a fallback for an absent option.
        if (const char *env = std::getenv("DRIVELINK_AGENT_TOKEN")) { options.token = env; }
    }
    if (options.lease && options.device.empty()) { usage("--lease needs --device"); }
    if (args[0] == "agent-clients" && options.device.empty()) { usage("agent-clients needs --device"); }
    if (args[0] == "agent-devices")
    {
        listDevices(options, json);
        return 0;
    }
    if (!options.device.empty())
    {
        if (!options.tcp()) { usage("--device needs a tcp:// agent endpoint"); }
        if (options.token.empty()) { usage("--device needs --token or DRIVELINK_AGENT_TOKEN"); }
        options.session.agent = AgentHello{options.token, options.device, options.client_name, kClientKind};
    }
    if (firmware)
    {
        return runFirmware(args, options.endpoint, options.session, options.lease, json);
    }
    if (args[0] == "ota-upload")
    {
        if (options.lease) { usage("--lease does not apply to ota-upload"); }
        emit(upload(args, options.endpoint, options.session), json);
        return 0;
    }
    if (args[0] == "config")
    {
        return emitConfig(runConfig(args, options.endpoint, options.session, options.lease, json), json);
    }
    runInSession(options, json, attempt);
    return 0;
}

// Prints what failed, with the device's diag records; returns the exit code.
int report(Error &e, bool json, const Attempt &attempt)
{
    if (attempt.disarm) { explainDisarm(e, attempt.found_rate); }
    const int code = exitCode(e);
    const auto records = attempt.diag->take();
    if (json)
    {
        auto envelope = errorJson(e, code);
        if (!records.empty()) { envelope["diag"] = records; }
        std::cout << envelope.dump() << '\n';
    }
    else
    {
        std::cerr << "error: " << e.what() << '\n';
        for (const auto &record : records) { std::cerr << "diag: " << record.dump() << '\n'; }
    }
    return code;
}
} // namespace
} // namespace cli
int main(int argc, char **argv)
{
    using namespace cli;
    bool json = false;
    // Recognize JSON even when another argument is invalid.
    for (int i = 1; i < argc; ++i)
    {
        if (std::string(argv[i]) == "--json")
        {
            json = true;
        }
    }
    Attempt attempt;
    try
    {
        return run(parseOptions(arguments(argc, argv)), json, attempt);
    }
    catch (Error &e)
    {
        return report(e, json, attempt);
    }
    catch (const std::exception &e)
    {
        if (json)
        {
            std::cout << Json{{"ok", false}, {"error", e.what()}, {"exit_code", 1}}.dump() << '\n';
        }
        else
        {
            std::cerr << "error: " << e.what() << '\n';
        }
        return 1;
    }
}
