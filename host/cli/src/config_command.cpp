#include "config_command.hpp"
#include "config_plan_report.hpp"

#include "drivelink/config_yaml.hpp"
#include "drivelink/link.hpp"
#include "drivelink/planning_data.hpp"
#include "drivelink/protocol/gen/diag_codes.hpp"
#include "drivelink/protocol/gen/registry.hpp"
#include "drivelink/protocol/gen/type_system.hpp"
#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <random>
#include <thread>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace cli
{
namespace
{
namespace defs = protocol::defs;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
using std::chrono::milliseconds;
constexpr uint8_t kPendingReboot = 1, kSafeMode = 8, kDirty = 8, kDisarmed = 0;

enum class Command { Export, Schema, Validate, Diff, Apply, Plan };

struct Arguments
{
    Command command;
    std::string file;
    std::string schema_uri;
    ConfigOptions config;
    ConfigExportOptions export_options;
    ConfigApplyOptions apply;
    std::string baseline_file;
    std::string planning_data;
    std::string output;
    std::optional<std::string> board;
    std::map<std::string, std::string> aux_boards;
    std::optional<UartLinkPins> offline_link_pins;
    bool expand = false;
    bool reboot = false;
    bool wait = false;
    milliseconds wait_timeout{15000};
};

[[noreturn]] void usage(const std::string &message)
{
    throw Error(ErrorKind::Usage, message);
}

Arguments parseArguments(const std::vector<std::string> &args)
{
    constexpr std::array commands{std::pair{"export", Command::Export}, std::pair{"schema", Command::Schema},
                                  std::pair{"validate", Command::Validate}, std::pair{"diff", Command::Diff},
                                  std::pair{"apply", Command::Apply}, std::pair{"plan", Command::Plan}};
    if (args.size() < 2) { usage("config needs export, schema, validate, diff, apply or plan"); }
    const auto entry = std::ranges::find_if(commands, [&](const auto &command) { return command.first == args[1]; });
    if (entry == commands.end()) { usage("unknown config command: " + args[1]); }
    Arguments parsed{};
    parsed.command = entry->second;
    const bool writes_file = parsed.command == Command::Export || parsed.command == Command::Schema;
    const bool reconcile = parsed.command == Command::Diff || parsed.command == Command::Apply;
    bool has_wait_timeout = false;
    std::vector<std::string_view> seen;
    for (size_t i = 2; i < args.size(); ++i)
    {
        const auto &arg = args[i];
        if (!arg.starts_with('-'))
        {
            if (arg.empty() || !parsed.file.empty()) { usage("config " + args[1] + " takes one file path"); }
            parsed.file = arg;
            continue;
        }
        if (arg != "--aux-board" && std::ranges::find(seen, arg) != seen.end())
        {
            usage("duplicate config option: " + arg);
        }
        seen.push_back(arg);
        auto value = [&]() -> const std::string & {
            if (++i == args.size() || args[i].starts_with("--") ||
                (parsed.command == Command::Plan && args[i].empty()))
            {
                usage("missing value for " + arg);
            }
            return args[i];
        };
        if (arg == "--patch" && parsed.command != Command::Export) { parsed.config.patch = true; }
        else if (parsed.command == Command::Plan && arg == "--board") { parsed.board = value(); }
        else if (parsed.command == Command::Plan && arg == "--baseline") { parsed.baseline_file = value(); }
        else if (parsed.command == Command::Plan && arg == "--planning-data") { parsed.planning_data = value(); }
        else if (parsed.command == Command::Plan && arg == "--output") { parsed.output = value(); }
        else if (parsed.command == Command::Plan && arg == "--expand") { parsed.expand = true; }
        else if (parsed.command == Command::Plan && arg == "--aux-board")
        {
            const auto &spec = value();
            const auto split = spec.find('=');
            if (split == 0 || split == std::string::npos || split + 1 == spec.size() ||
                spec.find('=', split + 1) != std::string::npos)
            {
                usage("--aux-board needs LABEL=BOARD");
            }
            const auto label = spec.substr(0, split);
            if (!parsed.aux_boards.emplace(label, spec.substr(split + 1)).second)
            {
                usage("duplicate --aux-board for " + label);
            }
        }
        else if (parsed.command == Command::Plan && arg == "--uart-link-pins")
        {
            const auto &pins = value();
            const auto comma = pins.find(',');
            if (comma == 0 || comma == std::string::npos || comma + 1 == pins.size() ||
                pins.find(',', comma + 1) != std::string::npos)
            {
                usage("--uart-link-pins needs TX,RX");
            }
            parsed.offline_link_pins = UartLinkPins{
                static_cast<uint8_t>(parseUnsigned(pins.substr(0, comma), 254)),
                static_cast<uint8_t>(parseUnsigned(pins.substr(comma + 1), 254)),
            };
        }
        else if (arg == "--reset-defaults" && reconcile) { parsed.config.reset_defaults = true; }
        else if (arg == "--force-device" && reconcile) { parsed.config.force_device = true; }
        else if (parsed.command == Command::Export && arg == "--pending") { parsed.export_options.pending = true; }
        else if (parsed.command == Command::Export && arg == "--all-params") { parsed.export_options.all_params = true; }
        else if (parsed.command == Command::Export && arg == "--include-device-id") { parsed.export_options.include_device_id = true; }
        else if (parsed.command == Command::Export && arg == "--schema")
        {
            parsed.schema_uri = value();
            if (parsed.schema_uri.empty() || parsed.schema_uri.find_first_of("\r\n") != std::string::npos)
            {
                usage("--schema needs a nonempty one-line URI");
            }
        }
        else if (parsed.command == Command::Apply && arg == "--discard-pending") { parsed.apply.discard_pending = true; }
        else if (parsed.command == Command::Apply && arg == "--allow-safe-mode") { parsed.apply.allow_safe_mode = true; }
        else if (parsed.command == Command::Apply && arg == "--no-save") { parsed.apply.no_save = true; }
        else if (parsed.command == Command::Apply && arg == "--reboot") { parsed.reboot = true; }
        else if (parsed.command == Command::Apply && arg == "--wait") { parsed.wait = true; }
        else if (parsed.command == Command::Apply && arg == "--wait-timeout-ms")
        {
            parsed.wait_timeout = milliseconds(parseUnsigned(value(), 60000));
            if (parsed.wait_timeout.count() == 0) { usage("--wait-timeout-ms must be positive"); }
            has_wait_timeout = true;
        }
        else { usage("unknown option for config " + args[1] + ": " + arg); }
    }
    if (!writes_file && parsed.file.empty()) { usage("config " + args[1] + " needs a file path"); }
    if (parsed.expand && !parsed.config.patch) { usage("--expand needs --patch"); }
    if (parsed.reboot && parsed.apply.no_save) { usage("--no-save and --reboot cannot be combined"); }
    if (parsed.wait && !parsed.reboot) { usage("--wait needs --reboot"); }
    if (has_wait_timeout && !parsed.wait) { usage("--wait-timeout-ms needs --wait"); }
    return parsed;
}

std::filesystem::path localPath(const std::string &utf8)
{
    return std::filesystem::path(std::u8string(utf8.begin(), utf8.end()));
}

std::string readFile(const std::string &path)
{
    std::ifstream input(localPath(path), std::ios::binary);
    if (!input) { usage("cannot open config file: " + path); }
    std::string text;
    std::array<char, 8192> buffer{};
    while (input.read(buffer.data(), buffer.size()) || input.gcount()) { text.append(buffer.data(), input.gcount()); }
    if (input.bad() || !input.eof()) { usage("cannot read config file: " + path); }
    return text;
}

void writeFile(const std::string &path, const std::string &text)
{
    std::ofstream output(localPath(path), std::ios::binary | std::ios::trunc);
    if (!output) { usage("cannot open output file: " + path); }
    output << text;
    output.close();
    if (!output) { usage("cannot write output file: " + path); }
}

void writePlannedFile(const std::string &path, const std::string &text)
{
    const auto output = localPath(path);
    std::random_device random;
    const auto directory = output.parent_path() /
        (".drivelink-plan-" + std::to_string(random()) + '-' + std::to_string(random()));
    std::error_code error;
    if (!std::filesystem::create_directory(directory, error)) { usage("cannot stage output file: " + path); }
    const auto temporary = directory / "resolved.yaml";
    struct Cleanup
    {
        const std::filesystem::path &file;
        const std::filesystem::path &directory;
        ~Cleanup()
        {
            std::error_code ignored;
            std::filesystem::remove(file, ignored);
            std::filesystem::remove(directory, ignored);
        }
    } cleanup{temporary, directory};

    // Publish only a complete document, on the same volume as the destination.
    std::ofstream stream(temporary, std::ios::binary);
    stream << text;
    stream.close();
    if (!stream) { usage("cannot write output file: " + path); }
    std::filesystem::rename(temporary, output, error);
    if (error) { usage("cannot replace output file: " + path); }
}

ConfigCommandResult invalid(const ConfigIssues &issues, const char *message = "invalid configuration")
{
    return {{{"issues", toJson(issues)}}, configIssuesText(issues), Error(ErrorKind::Usage, message)};
}

std::filesystem::path executablePath()
{
#ifdef _WIN32
    std::wstring path(32768, L'\0');
    const auto size = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (size == 0 || size >= path.size()) { return {}; }
    path.resize(size);
    return path;
#else
    std::error_code error;
    return std::filesystem::read_symlink("/proc/self/exe", error);
#endif
}

ConfigIssues checkAuxDeclarations(const PlanningConfigInput &input, const DeviceConfig &effective)
{
    ConfigIssues issues;
    for (const auto &[label, instance] : *effective.instances)
    {
        if (instance.type == "link.aux" && !input.aux_boards.contains(label))
        {
            issues.push_back({"planning.aux_boards." + label, "declare the board of this auxiliary node"});
        }
    }
    for (const auto &[label, _] : input.aux_boards)
    {
        const auto instance = effective.instances->find(label);
        if (instance == effective.instances->end() || instance->second.type != "link.aux")
        {
            issues.push_back({"planning.aux_boards." + label, "expected an auxiliary node in the effective layout"});
        }
    }
    return issues;
}

ConfigIssues knownAuxMismatches(const DeviceSnapshot &snapshot, const DeviceConfig &effective)
{
    // A latched diagnostic can disprove compatibility without subscribing to
    // HELLO telemetry. Only use it when the same node and bus stay configured.
    constexpr auto mismatch = defs::diag::codes::link_aux::kBoardMismatch;
    constexpr uint8_t active = 1;
    const auto isMismatch = [&](const DiagEntry &diag) {
        return diag.source == static_cast<uint8_t>(mismatch.source) && diag.code == mismatch.code && (diag.state & active);
    };
    if (std::ranges::none_of(snapshot.diagnostics, isMismatch)) { return {}; }
    const auto live = exportConfig(snapshot, {.all_params = true});
    if (!live) { return live.error(); }

    const auto sameValue = [](const ConfigParams &params, const std::string &key, const ConfigValue &old) {
        const auto current = params.find(key);
        return current != params.end() && current->second.value == old.value;
    };
    const auto aux_type = std::ranges::find_if(snapshot.types, [](const auto &entry) {
        return entry.second.descriptor.name == "link.aux";
    });
    if (aux_type == snapshot.types.end()) { return {}; }

    ConfigIssues issues;
    for (const auto &diag : snapshot.diagnostics)
    {
        if (!isMismatch(diag)) { continue; }
        const auto running = snapshot.configured.find({aux_type->first, diag.instance});
        if (running == snapshot.configured.end()) { continue; }
        const auto &label = running->second.instance.label;
        const auto old_node = live->instances->find(label);
        const auto new_node = effective.instances->find(label);
        if (old_node == live->instances->end() || new_node == effective.instances->end() ||
            new_node->second.type != old_node->second.type) { continue; }

        const auto bus = old_node->second.params.find("bus");
        const auto address = old_node->second.params.find("node_id");
        if (bus == old_node->second.params.end() || address == old_node->second.params.end() ||
            !sameValue(new_node->second.params, bus->first, bus->second) ||
            !sameValue(new_node->second.params, address->first, address->second)) { continue; }
        const auto *bus_label = std::get_if<std::string>(&bus->second.value);
        if (!bus_label) { continue; }
        const auto old_bus = live->instances->find(*bus_label);
        const auto new_bus = effective.instances->find(*bus_label);
        if (old_bus == live->instances->end() || new_bus == effective.instances->end() ||
            old_bus->second.type != new_bus->second.type ||
            !std::ranges::all_of(old_bus->second.params, [&](const auto &param) {
                return sameValue(new_bus->second.params, param.first, param.second);
            })) { continue; }
        issues.push_back({"planning.aux_boards." + label, "the connected controller reports an auxiliary board mismatch"});
    }
    return issues;
}

ConfigCommandResult planAllocation(const Arguments &args, const std::string &endpoint, const SessionOptions &session_options)
{
    const bool connected = !endpoint.empty();
    if (connected && (!args.baseline_file.empty() || args.offline_link_pins))
    {
        usage("--baseline and --uart-link-pins apply only to offline planning");
    }
    if (!connected && args.config.patch && args.baseline_file.empty()) { usage("offline --patch needs --baseline FILE"); }

    auto input = parsePlanningConfigYaml(readFile(args.file));
    if (!input) { return invalid(input.error()); }
    std::optional<DeviceConfig> baseline;
    if (!args.baseline_file.empty())
    {
        auto parsed = parseConfigYaml(readFile(args.baseline_file));
        if (!parsed) { return invalid(parsed.error(), "invalid baseline configuration"); }
        baseline = std::move(*parsed);
    }

    AllocationOptions options;
    options.patch = args.config.patch;
    options.baseline = baseline ? &*baseline : nullptr;
    options.offline_link_pins = args.offline_link_pins;
    if (connected && args.board && input->board && *args.board != *input->board)
    {
        return invalid({{"planning.board", "--board differs from the input declaration"}});
    }
    const auto &board = args.board ? args.board : input->board;
    if (board)
    {
        options.board = planningBoard(*board);
        if (!options.board) { return invalid({{"planning.board", "unknown board " + *board}}); }
    }
    else if (!connected) { return invalid({{"planning.board", "supply a board offline using --board or planning.board"}}); }

    for (const auto &[label, name] : args.aux_boards)
    {
        const auto declared = input->aux_boards.find(label);
        if (connected && declared != input->aux_boards.end() && declared->second != name)
        {
            return invalid({{"planning.aux_boards." + label, "--aux-board differs from the input declaration"}});
        }
        input->aux_boards.insert_or_assign(label, name);
    }
    for (const auto &[label, name] : input->aux_boards)
    {
        const auto *aux = planningBoard(name);
        if (!aux) { return invalid({{"planning.aux_boards." + label, "unknown board " + name}}); }
        const auto resolved = resolvePlanningAuxBoard(label, std::nullopt, aux->id);
        if (!resolved) { return invalid({resolved.error()}); }
        options.aux_boards.emplace(label, *resolved);
    }

    const auto catalogue_path = localPath(args.planning_data);
    const auto catalogue = loadPlanningCatalogue(catalogue_path.empty() ? executablePath() : std::filesystem::path{},
                                                  catalogue_path);
    if (!catalogue) { return invalid({catalogue.error()}, "cannot load planning catalogue"); }

    const auto solve = [&]() -> std::expected<AllocationResult, ConfigIssues> {
        if (!connected) { return allocateConfig(*catalogue, input->config, options); }
        Session session(endpoint, session_options);
        Client client(session);
        const auto snapshot = DeviceModel(client).snapshotShared();
        if (input->config.id && *input->config.id != hex(snapshot->info.device_id))
        {
            return std::unexpected(ConfigIssues{{"device.id", "device ID differs from the connected controller"}});
        }
        auto connected_options = options;
        connected_options.snapshot = snapshot.get();
        auto allocation = allocateConfig(*catalogue, input->config, connected_options);
        if (allocation && allocation->layouts)
        {
            auto issues = knownAuxMismatches(*snapshot, allocation->layouts->effective);
            if (!issues.empty()) { return std::unexpected(std::move(issues)); }
        }
        if (session.generation() != snapshot->generation)
        {
            throw Error(ErrorKind::Protocol, "device rebooted while planning the configuration");
        }
        return allocation;
    };
    const auto allocation = solve();
    if (!allocation) { return invalid(allocation.error()); }
    if (allocation->layouts)
    {
        const auto issues = checkAuxDeclarations(*input, allocation->layouts->effective);
        if (!issues.empty()) { return invalid(issues); }
    }
    auto report = configPlanReport(input->config, *allocation);
    if (allocation->layouts && !args.output.empty())
    {
        for (const auto &source : {args.file, args.baseline_file, args.planning_data})
        {
            std::error_code error;
            if (!source.empty() && std::filesystem::equivalent(localPath(source), localPath(args.output), error))
            {
                usage("--output must differ from the input, baseline and planning catalogue files");
            }
        }
        const auto &config = args.expand ? allocation->layouts->effective : allocation->layouts->resolved;
        const auto yaml = emitConfigYaml(config);
        if (!yaml) { return invalid(yaml.error(), "cannot emit resolved configuration"); }
        writePlannedFile(args.output, *yaml);
        report.data["output"] = args.output;
        report.text += "Wrote " + args.output + '\n';
    }
    return report;
}

std::string fileMessage(const std::string &path, std::string text)
{
    if (path.empty()) { return text; }
    writeFile(path, text);
    return "Wrote " + path + '\n';
}

ConfigCommandResult exportFile(const Arguments &args, const DeviceSnapshot &snapshot, bool json)
{
    if (args.command == Command::Schema)
    {
        auto schema = emitConfigSchema(snapshot, args.config.patch);
        if (!schema.ends_with('\n')) { schema += '\n'; }
        Json data = json ? Json{{"schema", Json::parse(schema)}} : Json::object();
        return {std::move(data), fileMessage(args.file, std::move(schema)), {}};
    }
    const auto config = exportConfig(snapshot, args.export_options);
    if (!config) { return invalid(config.error(), "cannot export configuration"); }
    auto yaml = emitConfigYaml(*config, args.schema_uri);
    if (!yaml) { return invalid(yaml.error(), "cannot emit configuration"); }
    Json data = Json::object();
    if (json)
    {
        const auto encoded = emitConfigJson(*config);
        if (!encoded) { return invalid(encoded.error(), "cannot emit configuration as JSON"); }
        data = {{"yaml", *yaml}, {"config", Json::parse(*encoded)}};
    }
    return {std::move(data), fileMessage(args.file, std::move(*yaml)), {}};
}

std::optional<std::string> otherLeaseHolder(Session &session)
{
    const auto hello = session.agentHello();
    if (!hello) { return std::nullopt; }
    const auto clients = agentClients(session);
    for (const auto &record : clients)
    {
        if (record.holder && record.client_id != hello->client_id) { return clientLine(record); }
    }
    return std::nullopt;
}

std::string leaseMessage(const std::string &holder)
{
    return "another agent client holds the lease (" + holder + "). Use --lease to take it";
}

ConfigCommandResult diffFile(Client &client, const DeviceSnapshot &snapshot, const DeviceConfig &config,
                             const Arguments &args)
{
    const auto plan = planConfig(snapshot, config, args.config);
    if (!plan) { return invalid(plan.error()); }
    const auto info = client.info();
    const auto status = client.waitForFreshStatusAtDeviceRate();
    std::vector<std::string> guards;
    if (status.arm_state != kDisarmed) { guards.emplace_back("device must be disarmed"); }
    if (info.flags & kSafeMode) { guards.emplace_back("device is in safe mode. Use --allow-safe-mode to override"); }
    if (status.flags & kDirty) { guards.emplace_back("device has unsaved edits. Use --discard-pending to discard them"); }
    if (info.link_trial_ms) { guards.emplace_back("a link trial is active. Confirm it or let it revert"); }
    if (const auto holder = otherLeaseHolder(client.session())) { guards.push_back(leaseMessage(*holder)); }
    if (client.session().generation() != snapshot.generation)
    {
        throw Error(ErrorKind::Protocol, "device rebooted while computing the config diff");
    }
    auto data = toJson(*plan);
    data["guards"] = guards;
    auto text = configDiffText(plan->diff);
    if (plan->reboot_required) { text += "Changes require a reboot.\n"; }
    for (const auto &guard : guards) { text += "Apply guard: " + guard + '\n'; }
    return {std::move(data), std::move(text), {}};
}

void requireStableLink(Client &client)
{
    const auto link = linkState(client);
    if (link.trial() || link.changed())
    {
        throw Error(ErrorKind::Rejected, "serial link change pending or in trial. Complete the link workflow with reboot and link-confirm");
    }
}

void requireSameDevice(const DeviceInfo &info, const protocol::DeviceId &id)
{
    if (info.device_id != id) { throw Error(ErrorKind::Rejected, "a different device answered after reboot"); }
}

bool retryBootRead(const Error &error)
{
    return error.kind == ErrorKind::Timeout || error.kind == ErrorKind::Connection || error.boot_changed ||
           (error.kind == ErrorKind::Rejected && error.detail == static_cast<uint8_t>(defs::Detail::DeviceOffline));
}

std::shared_ptr<const DeviceSnapshot> waitForBoot(Session &session, uint64_t generation,
                                                  const std::string &endpoint, const SessionOptions &options,
                                                  const protocol::DeviceId &id, milliseconds timeout)
{
    const auto deadline = Clock::now() + timeout;
    auto remaining = [&] { return std::chrono::duration_cast<milliseconds>(deadline - Clock::now()); };
    // A serial adapter or agent connection can survive the reboot. In that
    // case keep it, particularly if the agent lease is still attached to it.
    if (options.agent || endpoint.starts_with("serial://"))
    {
        const auto serial_reconnect = Clock::now() + 2s;
        while (remaining() > 0ms)
        {
            try
            {
                Client client(session);
                if (session.generation() != generation)
                {
                    const auto info = client.info();
                    requireSameDevice(info, id);
                    return DeviceModel(client).snapshotShared();
                }
                client.waitForFreshStatus(std::clamp(remaining(), 1ms, 100ms));
            }
            catch (const Error &error)
            {
                if (!retryBootRead(error)) { throw; }
                if (error.kind == ErrorKind::Connection) { break; }
            }
            if (!options.agent && Clock::now() >= serial_reconnect) { break; }
        }
    }
    session.close();
    for (;;)
    {
        const auto budget = remaining();
        if (budget <= 0ms) { break; }
        auto reconnect = options;
        reconnect.read_retries = 0;
        // Opening TCP, the agent handshake, and GET_INFO each have their own
        // timeout. Reserve a share of the remaining wait for each operation.
        const auto attempt = std::max(1ms, budget / 3);
        reconnect.timeout = std::min({options.timeout, attempt, 500ms});
        reconnect.detect_timeout = std::min(options.detect_timeout, attempt);
        try
        {
            Session next(endpoint, reconnect);
            Client client(next);
            const auto info = client.info();
            requireSameDevice(info, id);
            if (!(info.flags & kPendingReboot)) { return DeviceModel(client).snapshotShared(); }
        }
        catch (const Error &error)
        {
            if (!retryBootRead(error)) { throw; }
        }
        if (remaining() > 0ms) { std::this_thread::sleep_for(std::min(remaining(), 50ms)); }
    }
    throw Error(ErrorKind::Timeout, "timed out waiting for the device to reboot. Check config diff before retrying");
}

ConfigCommandResult applyFile(Client &client, const DeviceSnapshot &snapshot, const DeviceConfig &config,
                              const Arguments &args, const std::string &endpoint, const SessionOptions &options)
{
    auto result = applyConfig(client, snapshot, config, args.config, args.apply);
    auto error = result.error;
    if (!error && !result.ok()) { error.emplace(ErrorKind::Usage, "invalid configuration"); }
    std::optional<ConfigVerifyResult> reboot_verification;
    bool rebooted = false;
    if (result.ok() && result.saved && result.reboot_required && args.reboot)
    {
        try
        {
            requireStableLink(client);
            if (client.session().generation() != snapshot.generation)
            {
                throw Error(ErrorKind::Rejected, "device rebooted before the requested reboot. Check config diff");
            }
            // REBOOT is a mutation. A missing or malformed reply never warrants
            // resending it, and SAVE has already finished.
            std::optional<Error> uncertain_reboot;
            try
            {
                client.system(static_cast<uint8_t>(defs::SystemOp::Reboot));
                rebooted = true;
            }
            catch (const Error &failure)
            {
                if (!args.wait || !failure.outcome_unknown) { throw; }
                uncertain_reboot = failure;
            }
            result.pending_reboot.reset();
            if (args.wait)
            {
                std::shared_ptr<const DeviceSnapshot> after;
                try
                {
                    after = waitForBoot(client.session(), snapshot.generation, endpoint, options,
                                        snapshot.info.device_id, args.wait_timeout);
                }
                catch (Error &failure)
                {
                    if (uncertain_reboot)
                    {
                        failure.outcome_unknown = true;
                        failure.setMessage(std::string(uncertain_reboot->what()) + ". " + failure.what());
                    }
                    throw;
                }
                requireSameDevice(after->info, snapshot.info.device_id);
                rebooted = true;
                result.pending_reboot = (after->info.flags & kPendingReboot) != 0;
                reboot_verification = verifyConfig(*after, config, args.config, true, snapshot.diagnostics);
                if (*result.pending_reboot || !reboot_verification->ok())
                {
                    error.emplace(ErrorKind::Rejected, "configuration verification after reboot failed");
                }
            }
        }
        catch (const Error &failure)
        {
            error = failure;
            if (failure.outcome_unknown || failure.boot_changed) { result.pending_reboot.reset(); }
        }
    }

    auto data = toJson(result);
    data["rebooted"] = rebooted;
    data["post_reboot_verification"] = toJson(reboot_verification);
    auto text = result.diff ? configDiffText(*result.diff) : std::string{};
    text += configIssuesText(result.issues);
    text += "Completed operations: " + std::to_string(result.completed_operations) + '\n';
    text += std::string("Saved: ") + (result.saved ? "yes\n" : "no\n");
    text += std::string("Pending reboot: ") + (!result.pending_reboot ? "unknown\n" : *result.pending_reboot ? "yes\n" : "no\n");
    text += std::string("Reboot accepted: ") + (rebooted ? "yes\n" : "no\n");
    if (result.rollback != ConfigRollbackState::NotNeeded)
    {
        text += "Rollback: " + data["rollback"].get<std::string>() + '\n';
    }
    if (result.rollback_error) { text += "Rollback error: " + std::string(result.rollback_error->what()) + '\n'; }
    if (const auto &verify = reboot_verification ? reboot_verification : result.verification)
    {
        text += configVerifyText(*verify);
    }
    for (const auto &warning : result.warnings) { text += "Warning: " + warning + '\n'; }
    if (error && error->outcome_unknown)
    {
        const auto notice = "The outcome is unknown. Run config diff before retrying.";
        text += std::string(notice) + '\n';
        data["warnings"].push_back(notice);
    }
    if (!error && result.pending_reboot.value_or(false) && !rebooted)
    {
        const auto reminder = !result.saved && result.reboot_required
            ? "Run save before rebooting to activate the staged configuration."
            : "Run reboot to activate the saved configuration.";
        text += std::string(reminder) + '\n';
        data["reboot_hint"] = reminder;
    }
    return {std::move(data), std::move(text), std::move(error)};
}
} // namespace

ConfigCommandResult runConfig(const std::vector<std::string> &command, const std::string &endpoint,
                              const SessionOptions &options, bool take_lease, bool json)
{
    const auto args = parseArguments(command);
    if (take_lease && args.command != Command::Apply) { usage("--lease only applies to config apply"); }
    if (args.command == Command::Plan) { return planAllocation(args, endpoint, options); }
    DeviceConfig config;
    if (args.command != Command::Export && args.command != Command::Schema)
    {
        auto input = parseConfigYaml(readFile(args.file));
        if (!input) { return invalid(input.error()); }
        config = std::move(*input);
    }
    Session session(endpoint, options);
    Client client(session);
    if (args.command == Command::Apply)
    {
        if (args.reboot) { requireStableLink(client); }
        if (take_lease) { agentLeaseTake(session); }
    }
    const auto snapshot = DeviceModel(client).snapshotShared();
    if (args.command == Command::Export || args.command == Command::Schema) { return exportFile(args, *snapshot, json); }
    if (args.command == Command::Validate)
    {
        const auto issues = validateConfig(*snapshot, config, args.config);
        if (!issues.empty()) { return invalid(issues); }
        return {{{"valid", true}}, "Configuration is valid.\n", {}};
    }
    if (args.command == Command::Diff) { return diffFile(client, *snapshot, config, args); }
    if (const auto holder = otherLeaseHolder(session))
    {
        throw Error(ErrorKind::Rejected, leaseMessage(*holder), static_cast<uint8_t>(defs::Result::Busy),
                    static_cast<uint8_t>(defs::Detail::LeaseRequired));
    }
    return applyFile(client, *snapshot, config, args, endpoint, options);
}
} // namespace cli
