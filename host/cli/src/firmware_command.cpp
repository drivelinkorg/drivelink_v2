#include "firmware_command.hpp"
#include "interrupt.hpp"
#include "update_source.hpp"
#include "version.hpp"
#include "drivelink/ports.hpp"
#include "drivelink/update/dfu.hpp"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <iostream>

namespace cli
{
namespace
{
using update::Code;
using update::UpdateError;

// Why a command ended early, in the words of its output: the fixed code, the exit code and the next step.
struct Failure
{
    std::string text, code, next;
    int exit = 1;
    Json more = Json::object(); // further fields of the envelope
};
struct Stop
{
    Failure failure;
};

int exitCodeOf(Code code)
{
    switch (code)
    {
    case Code::Network:
    case Code::Server:
    case Code::Port: return 3;
    case Code::NoBoard: return 4;
    case Code::NoVersion:
    case Code::Refused:
    case Code::NeedsFirst:
    case Code::Armed:
    case Code::OtherDevice:
    case Code::OtherChip:
    case Code::Driver:
    case Code::Secured:
    case Code::NoGroup: return 5;
    case Code::Storage:
    case Code::Backup: return 1;
    default: return 6; // a list, a package or an image that isn't right, and as for ota-upload a cancel
    }
}
Failure failureOf(const UpdateError &error)
{
    auto next = update::nextStep(error.code);
    if (error.code == Code::NoVersion) { next = "List the versions with the command versions, or install a file with --file."; }
    if (next.empty()) { next = "Nothing was changed. Run the command again."; }
    return {error.what(), update::codeName(error.code), next, exitCodeOf(error.code)};
}
Failure failureOf(const Error &error)
{
    const auto named = [&]() -> std::pair<const char *, const char *> {
        switch (error.kind)
        {
        case ErrorKind::Usage: return {"usage", "See --help."};
        case ErrorKind::Connection: return {"connection", "Check the cable and the endpoint, and that no other program uses the port."};
        case ErrorKind::Timeout: return {"timeout", "Check that the device runs, then run firmware find with its --endpoint."};
        case ErrorKind::Rejected: return {"rejected", "The device refused it. Check its state with status and diag-entries."};
        case ErrorKind::Protocol: return {"protocol", "Check the device with info, then run the command again."};
        case ErrorKind::Cancelled: break;
        }
        return {"cancelled", "Run the command again."};
    }();
    Failure failure{error.what(), named.first, named.second, exitCode(error)};
    failure.more = {{"result", error.result}, {"detail", error.detail}};
    if (error.outcome_unknown) { failure.more["outcome_unknown"] = true; }
    return failure;
}
Failure failureOf(const std::exception_ptr &error)
{
    try { std::rethrow_exception(error); }
    catch (const UpdateError &e) { return failureOf(e); }
    catch (const Error &e) { return failureOf(e); }
}

// --- Arguments ------------------------------------------------------------------

struct Choice
{
    std::optional<update::Channel> channel;
    std::string file, node, backup_file;
    std::string port, board; // of a board without a link: its endpoint, and the FoundBoard::id that it must have
    std::vector<std::pair<std::string, std::string>> aux_files; // label or TYPE:INSTANCE, file
    std::vector<std::string> images;
    update::Request request;
    bool trust_file = false, yes = false, no_prompt = false;
};

std::pair<std::string, std::string> auxFile(const std::string &spec)
{
    const auto split = spec.find('=');
    if (split == 0 || split == std::string::npos || split + 1 == spec.size()) { usage("--aux needs LABEL=FILE"); }
    return {spec.substr(0, split), spec.substr(split + 1)};
}
update::Channel channelOption(const std::string &name)
{
    const auto channel = update::channelFromName(name);
    if (!channel || *channel == update::Channel::Dev) { usage("--channel is release or main"); }
    return *channel;
}
constexpr std::string_view kDfu = "dfu://"; // and the serial, or nothing for the only board in its USB loader
bool isDfu(const std::string &port) { return port.starts_with(kDfu); }
// Of a FoundBoard::id, which has small letters.
std::string dfuPort(std::string id)
{
    std::ranges::transform(id, id.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return std::string(kDfu) + id;
}
std::string portOption(const std::string &name)
{
    if (name == "dfu" || name == kDfu) { return std::string(kDfu); }
    if (isDfu(name))
    {
        const auto id = update::boardId(name.substr(kDfu.size()));
        if (id.empty()) { usage("--port dfu://SERIAL needs the serial that firmware find shows"); }
        return dfuPort(id);
    }
    return name.find("://") == std::string::npos ? "serial://" + name : name;
}
std::string boardOption(const std::string &text)
{
    const auto id = update::boardId(text);
    if (id.empty()) { usage("--board is the MAC of a board, such as 34:85:18:AC:12:F0, or the serial of an STM32 in DFU"); }
    return id;
}
// Takes the options that `allowed` names, each at most once unless it makes a list.
Choice parse(const std::vector<std::string> &args, size_t from, const std::vector<std::string_view> &allowed)
{
    Choice choice;
    std::vector<std::string> seen;
    for (size_t i = from; i < args.size(); ++i)
    {
        const auto &name = args[i];
        if (std::ranges::find(allowed, name) == allowed.end()) { usage("unknown argument " + name + " of " + args[0]); }
        const bool list = name == "--aux" || name == "--image";
        if (!list && std::ranges::find(seen, name) != seen.end()) { usage("repeated " + name); }
        seen.push_back(name);
        const auto value = [&]
        {
            if (++i >= args.size() || args[i].empty()) { usage("missing value for " + name); }
            return args[i];
        };
        if (name == "--channel") { choice.channel = channelOption(value()); }
        else if (name == "--version") { choice.request.version = value(); }
        else if (name == "--file") { choice.file = value(); }
        else if (name == "--aux") { choice.aux_files.push_back(auxFile(value())); }
        else if (name == "--image") { choice.images.push_back(value()); }
        else if (name == "--backup") { choice.backup_file = value(); }
        else if (name == "--no-backup") { choice.request.backup = false; }
        else if (name == "--main-only") { choice.request.main_only = true; }
        else if (name == "--reinstall") { choice.request.reinstall = true; }
        else if (name == "--allow-core-mismatch") { choice.request.allow_core_mismatch = true; }
        else if (name == "--trust-file") { choice.trust_file = true; }
        else if (name == "--yes") { choice.yes = true; }
        else if (name == "--no-prompt") { choice.no_prompt = true; }
        else if (name == "--cable") { choice.request.cable = true; }
        else if (name == "--erase-all") { choice.request.erase_all = true; }
        else if (name == "--port") { choice.port = portOption(value()); }
        else if (name == "--board") { choice.board = boardOption(value()); }
    }
    if (!choice.backup_file.empty() && !choice.request.backup) { usage("--backup and --no-backup exclude each other"); }
    if (!choice.port.empty() && choice.images.size() > 1) { usage("a board takes one --image"); }
    if (!choice.file.empty() && !choice.request.version.empty()) { usage("--file and --version exclude each other"); }
    return choice;
}

// --- What is shown --------------------------------------------------------------

Json toJson(const update::AuxNode &node)
{
    Json out{{"node", "72:" + std::to_string(node.installed.instance)}, {"label", node.label},
             {"answers", !node.installed.version.empty()}};
    if (!node.installed.version.empty())
    {
        out["firmware_version"] = node.installed.version;
        out["board_id"] = node.installed.board;
        out["in_bootloader"] = node.bootloader;
    }
    return out;
}
Json toJson(const update::Plan &plan)
{
    auto items = Json::array(), findings = Json::array(), steps = Json::array();
    for (const auto &item : plan.items)
    {
        const auto &record = item.firmware.record;
        Json out{{"version", record.version}, {"image", record.target.image}, {"from_file", item.firmware.local}};
        if (item.aux) { out["aux"] = item.label; }
        if (item.download) { out["size"] = item.download->size; }
        items.push_back(out);
    }
    for (const auto &finding : plan.assessment.findings)
    {
        Json out{{"level", update::verdictName(finding.level)}, {"reason", update::reasonName(finding.reason)}, {"text", finding.text}};
        if (finding.aux) { out["aux_instance"] = *finding.aux; }
        if (!finding.version.empty()) { out["version"] = finding.version; }
        findings.push_back(out);
    }
    for (const auto &step : plan.steps)
    {
        Json out{{"kind", update::stepName(step.kind)}, {"by_user", step.byUser()}, {"text", step.text}};
        if (step.method) { out["method"] = update::methodName(*step.method); }
        if (step.aux) { out["aux_instance"] = *step.aux; }
        if (!step.erases.empty()) { out["erases"] = step.erases; }
        if (!step.command.empty()) { out["command"] = step.command; }
        steps.push_back(out);
    }
    return {{"version", plan.version}, {"verdict", update::verdictName(plan.assessment.verdict)}, {"up_to_date", plan.upToDate()},
            {"items", items}, {"findings", findings}, {"steps", steps}, {"notes", plan.notes}};
}
std::string textOf(const update::Plan &plan)
{
    std::string text = plan.version.empty() ? "" : "Version " + plan.version + "\n";
    if (plan.upToDate()) { text += plan.version.empty() ? "Nothing to install.\n" : "The device has it already.\n"; }
    for (const auto &finding : plan.assessment.findings)
    {
        // A step of the user has the same text.
        if (finding.level != update::Verdict::NeedsFirst)
        {
            text += (finding.level == update::Verdict::Refused ? "Refused: " : "Note: ") + finding.text + "\n";
        }
    }
    for (const auto &note : plan.notes) { text += "Note: " + note + "\n"; }
    for (size_t i = 0; i < plan.steps.size(); ++i)
    {
        const auto &step = plan.steps[i];
        text += std::to_string(i + 1) + ". " + (step.byUser() ? "First, by you: " : "") + step.text + "\n";
        if (!step.erases.empty()) { text += "   Erases: " + step.erases + "\n"; }
        if (!step.command.empty()) { text += "   On the robot: " + step.command + "\n"; }
    }
    return text;
}

Json toJson(const update::FoundBoard &board, const std::optional<update::KeptPlan> &kept)
{
    const auto &now = board.installed;
    Json out{{"method", update::methodName(board.method)}, {"port", board.port}, {"text", board.text}, {"board", board.id},
             {"blank", now.image.empty()}, {"image", now.image}, {"firmware_version", now.version}, {"aux", board.aux}, {"in_loader", board.in_loader},
             {"needs_driver", board.needs_driver}};
    if (now.flash_mb) { out["flash_mb"] = *now.flash_mb; }
    if (now.psram) { out["psram"] = *now.psram; }
    if (kept)
    {
        out["unfinished"] = {{"image", kept->image}, {"version", kept->version}, {"from_file", kept->from_file}, {"erase_all", kept->erase_all}};
    }
    return out;
}

constexpr std::string_view kInLoader = "It waits in its loader. Press RESET on it to start its firmware.";

// Each phase, and then every 5 %.
class ProgressLines
{
  public:
    ProgressLines(const update::Plan &plan, bool json) : m_plan(plan), m_json(json) {}
    // What the user has to do is no progress of a percentage: it is shown in full.
    static void ask(const std::string &text, bool json)
    {
        if (!json && !text.empty()) { std::cerr << text << '\n'; }
    }
    void operator()(size_t step, const update::MethodProgress &progress)
    {
        const auto percent = progress.size == 0 ? 0 : 100U * progress.done / progress.size;
        if (step == m_step && progress.phase == m_phase && percent / 5 == m_percent / 5) { return; }
        m_step = step;
        m_phase = progress.phase;
        m_percent = percent;
        const auto &now = m_plan.steps.at(step);
        if (m_json)
        {
            Json out{{"step", step}, {"kind", update::stepName(now.kind)}, {"phase", progress.phase},
                     {"done", progress.done}, {"size", progress.size}};
            if (now.method) { out["method"] = update::methodName(*now.method); }
            if (!progress.ask.empty()) { out["ask"] = progress.ask; }
            emit({{"progress", out}}, true);
            return;
        }
        std::cerr << step + 1 << ". " << (now.method ? update::methodName(*now.method) : update::stepName(now.kind)) << ' '
                  << progress.phase;
        if (progress.size != 0) { std::cerr << ' ' << percent << '%'; }
        std::cerr << '\n';
        ask(progress.ask, m_json);
    }

  private:
    const update::Plan &m_plan;
    bool m_json;
    size_t m_step = SIZE_MAX;
    std::string m_phase;
    uint64_t m_percent = 0;
};

// --- The commands ---------------------------------------------------------------

const std::vector<std::string_view> kCheckOptions{"--channel", "--version", "--file", "--aux", "--main-only",
                                                  "--reinstall", "--allow-core-mismatch", "--no-backup", "--cable"};
std::vector<std::string_view> with(std::vector<std::string_view> options, std::initializer_list<std::string_view> more)
{
    options.insert(options.end(), more);
    return options;
}

class Firmware
{
  public:
    Firmware(const std::vector<std::string> &args, const std::string &endpoint, const SessionOptions &session, bool lease, bool json)
        : m_args(args), m_link{endpoint, session}, m_lease(lease), m_json(json)
    {
        m_link.options.update_mode = true;
    }

    int run()
    {
        try
        {
            command();
            if (m_json) { emit(m_data, true); }
            return 0;
        }
        catch (const Stop &stop) { return fail(stop.failure); }
        catch (const UpdateError &error) { return fail(failureOf(error)); }
        catch (const Error &error) { return fail(failureOf(error)); }
        catch (const std::exception &error) { return fail({error.what(), "internal", "Report it with the whole output.", 1}); }
    }

  private:
    // Made when it is needed: a folder that can't be found is a failure like the others.
    const update::Updater &updater() const
    {
        if (!m_updater) { m_updater.emplace(makeUpdater(buildVersion())); }
        return *m_updater;
    }
    void command()
    {
        if (m_lease) { usage("--lease does not apply to " + m_args[0]); }
        if (m_args[0] == "versions") { return versions(); }
        const auto &name = m_args.size() > 1 ? m_args[1] : std::string();
        if (name == "find") { return find(); }
        if (name == "download") { return download(); }
        if (name == "check") { return check(); }
        if (name == "install") { return install(); }
        if (name == "recover") { return recover(); }
        if (name == "driver") { return driver(); }
        usage("firmware find|download|check|install|recover|driver; see --help");
    }

    int fail(const Failure &failure) const
    {
        if (m_json)
        {
            Json out{{"ok", false}, {"error", failure.text}, {"exit_code", failure.exit}, {"code", failure.code}, {"next", failure.next}};
            out.update(failure.more);
            if (!m_data.empty()) { out["data"] = m_data; }
            std::cout << out.dump() << std::endl;
        }
        else { std::cerr << "error: " << failure.text << '\n' << "next: " << failure.next << '\n'; }
        return failure.exit;
    }
    void say(const std::string &text) const
    {
        if (!m_json) { std::cout << text << std::flush; }
    }

    // --- Sources

    bool hasDevice() const { return !m_link.endpoint.empty(); }
    // False when an agent of another version refused the connection: `m_plan` then says what to do.
    bool readDevice()
    {
        if (!hasDevice()) { usage("this needs --endpoint"); }
        try
        {
            Session session(m_link.endpoint, m_link.options);
            Client client(session);
            m_device = update::readDevice(client);
            return true;
        }
        catch (const Error &error)
        {
            const auto agent = update::refusingAgent(error);
            if (!agent) { throw; }
            m_plan = update::planForAgent(updater().app(), *agent);
            showPlan();
            return false;
        }
    }
    // The channel that was named, or the one of the named version, or this program's own. A development build has none.
    update::Channel channelFor(const Choice &choice) const
    {
        const auto named = update::channelOf(choice.request.version);
        const auto own = named != update::Channel::Dev ? named : update::channelOf(buildVersion());
        return choice.channel.value_or(own == update::Channel::Dev ? update::Channel::Main : own);
    }
    const update::Index &readList(const Choice &choice)
    {
        m_list = updater().list(channelFor(choice), [] { return interrupted != 0; });
        m_data["channel"] = update::channelName(m_list->index.channel);
        m_data["published"] = m_list->index.published;
        if (!m_list->offline.empty())
        {
            m_data["offline"] = m_list->offline;
            say("Note: this is the list of " + m_list->index.published + ", because the newest can't be read: " + m_list->offline + "\n");
        }
        return m_list->index;
    }

    std::shared_ptr<const update::FirmwarePackage> open(const std::string &file) const
    {
        update::KnownBuilds known{{}, buildVersion(), update::ownSpeaks()};
        if (m_list) { known.indexes.push_back(&m_list->index); }
        return std::make_shared<const update::FirmwarePackage>(update::openFile(localPath(file), known));
    }
    const update::AuxNode &auxNamed(const std::string &name) const
    {
        const auto *const node = m_device.aux(name);
        if (!node) { usage("the device has no aux " + name); }
        return *node;
    }
    void openFiles(Choice &choice) const
    {
        auto &request = choice.request;
        if (!choice.node.empty())
        {
            request.recover = auxNamed(choice.node).installed.instance;
            if (!choice.file.empty()) { request.aux_files[*request.recover] = open(choice.file); }
            return;
        }
        if (!choice.file.empty()) { request.main_file = open(choice.file); }
        for (const auto &[name, file] : choice.aux_files)
        {
            const auto instance = auxNamed(name).installed.instance;
            request.aux_files[instance] = open(file);
        }
    }

    // --- Plans

    void showPlan()
    {
        m_data["plan"] = toJson(m_plan);
        say(textOf(m_plan));
    }
    void makePlan(Choice &choice)
    {
        // A file needs no list, which only says more about it.
        try { (void)readList(choice); }
        catch (const UpdateError &error)
        {
            if (choice.file.empty() || error.code == Code::Cancelled) { throw; }
        }
        openFiles(choice);
        choice.request.endpoint = m_link.endpoint;
        m_plan = updater().plan(m_device, choice.request, m_list ? &m_list->index : nullptr);
        showPlan();
    }
    // Ends the command when the plan can't run now.
    void requireRunnable(const Choice &choice = {}) const
    {
        if (m_plan.refused())
        {
            const auto &finding = m_plan.assessment.findings.front();
            const bool core = finding.reason == update::Reason::CoreNewer || finding.reason == update::Reason::CoreOlder;
            throw Stop{{finding.text, update::codeName(Code::Refused),
                        core ? "Update DriveLink or choose another version. --allow-core-mismatch installs it although this "
                               "DriveLink can't operate it."
                             : "Choose another version or file.",
                        exitCodeOf(Code::Refused)}};
        }
        if (const auto *const step = m_plan.usersStep())
        {
            const bool of_aux = step->kind == update::StepKind::UpdateAux || step->kind == update::StepKind::UseCable;
            const auto *const node = step->aux && of_aux ? m_device.aux(*step->aux) : nullptr;
            std::string next = "Do that, then run the command again.";
            if (!choice.node.empty())
            {
                next = "Name the main controller's version with --version, or a file of it with --file.";
            }
            else if (node)
            {
                next = (node->installed.version.empty() ? "Check its power and wiring, or bring it back with firmware recover " + node->label
                                                       : "Name its firmware with --aux " + node->label + "=FILE") +
                       ". Or leave the auxes with --main-only: ARM is blocked until they fit.";
            }
            else if (!step->command.empty()) { next = "On the robot: " + step->command; }
            if (step->kind == update::StepKind::UseCable && step->item) { next = cableNext(m_plan.items.at(*step->item)) + next; }
            throw Stop{{step->text, update::codeName(Code::NeedsFirst), next, exitCodeOf(Code::NeedsFirst)}};
        }
    }

    // How the firmware of a user's cable step gets onto its board. Empty for one that this program can't write.
    static std::string cableNext(const update::Item &item)
    {
        const auto &record = item.firmware.record;
        const auto has = [&record](update::Method method) { return std::ranges::find(record.methods, method) != record.methods.end(); };
        const bool dfu = has(update::Method::Dfu);
        if (!dfu && !has(update::Method::SerialRom)) { return {}; }
        return "On the computer with the cable: firmware recover --port " + std::string(dfu ? "dfu" : "PORT") +
               (item.firmware.local ? " --file FILE --trust-file" : " --image " + record.target.image + " --version " + record.version) + " --yes. ";
    }

    // Downloads and opens the firmware. An old list may name a build that is gone: then once more with the newest.
    std::vector<update::FirmwarePackage> load(const std::function<void()> &replan)
    {
        for (bool again = false;; again = true)
        {
            try
            {
                ProgressLines lines(m_plan, m_json);
                return updater().load(m_plan, {.backup_file = {}, .progress = std::ref(lines), .cancelled = [] { return interrupted != 0; }});
            }
            catch (const UpdateError &error)
            {
                if (again || !update::listIsOld(error)) { throw; }
                replan();
            }
        }
    }

    void versions()
    {
        const auto choice = parse(m_args, 1, {"--channel"});
        if (hasDevice() && !readDevice()) { return requireRunnable(); }
        const auto &index = readList(choice);
        auto list = Json::array();
        say("Channel " + std::string(update::channelName(index.channel)) + "\n");
        for (const auto &entry : index.versions)
        {
            Json out{{"version", entry.version}, {"published", entry.published}, {"changelog", entry.changelog}};
            auto line = entry.version + "  " + entry.published.substr(0, 10);
            auto images = Json::array();
            for (const auto &package : entry.packages) { images.push_back(package.name); }
            out["packages"] = images;
            if (entry.withdrawn)
            {
                const auto why = entry.withdrawn.value_or("");
                out["withdrawn"] = why;
                line += "  withdrawn: " + why;
            }
            else if (hasDevice())
            {
                const auto verdict = verdictOf(index, entry.version);
                out["verdict"] = verdict;
                line += "  " + verdict;
            }
            list.push_back(out);
            say(line + "\n" + (entry.changelog.empty() ? "" : indented(entry.changelog)));
        }
        m_data["versions"] = list;
    }
    std::string verdictOf(const update::Index &index, const std::string &version) const
    {
        try
        {
            const auto plan = updater().plan(m_device, {.version = version}, &index);
            return plan.upToDate() ? "installed" : update::verdictName(plan.assessment.verdict);
        }
        catch (const UpdateError &) { return "no_firmware"; }
    }
    static std::string indented(const std::string &text)
    {
        std::string out = "    ";
        for (size_t i = 0; i < text.size(); ++i)
        {
            out += text[i];
            if (text[i] == '\n' && i + 1 < text.size()) { out += "    "; }
        }
        return out.ends_with('\n') ? out : out + "\n";
    }

    void find()
    {
        auto choice = parse(m_args, 2, {"--port"});
        if (!choice.port.empty() && hasDevice()) { usage("firmware find takes --port or --endpoint, not both"); }
        const InterruptScope interrupt;
        auto ports = Json::array(), boards = Json::array();
        for (const auto &port : listSerialPorts())
        {
            ports.push_back({{"endpoint", port.endpoint}, {"description", port.description}, {"usb", port.vid.has_value()},
                             {"serial_number", port.serial_number}});
            say(port.endpoint + "  " + port.description + "\n");
        }
        const auto add = [&](const update::FoundBoard &board)
        {
            const auto kept = updater().kept(board.id);
            boards.push_back(toJson(board, kept));
            say(board.port + "  " + board.text + "\n");
            if (board.in_loader) { say("  " + std::string(kInLoader) + "\n"); }
            if (kept)
            {
                say("  An installation of " + kept->image + " " + kept->version + " didn't end well. firmware recover --port completes it.\n");
            }
        };
        std::optional<update::FoundBoard> named;
        if (!choice.port.empty())
        {
            named = shown(choice);
            if (!named || !named->needs_driver) { named = look(choice, false); }
        }
        for (const auto &method : updater().methods())
        {
            for (const auto &board : method->find())
            {
                if (!named || board.port != named->port) { add(read(board)); }
            }
        }
        if (named) { add(*named); }
        m_data = {{"ports", ports}, {"boards_in_loader", boards}};
        if (!hasDevice()) { return; }
        if (!readDevice()) { return requireRunnable(); }
        auto auxes = Json::array();
        const auto &info = m_device.info;
        say(m_link.endpoint + "  " + (info.name.empty() ? hex(info.device_id) : info.name) + "  " + info.image + " " +
            info.firmware_version + (m_device.armed ? "  armed" : "") + "\n");
        for (const auto &node : m_device.auxes)
        {
            auxes.push_back(toJson(node));
            say("  aux " + node.label + "  " + (node.installed.version.empty() ? "doesn't answer" : node.installed.version) +
                (node.bootloader ? "  in its bootloader" : "") + "\n");
        }
        m_data["device"] = {{"device_id", hex(info.device_id)}, {"name", info.name}, {"image", info.image},
                            {"firmware_version", info.firmware_version}, {"update_only", info.update_only},
                            {"armed", m_device.armed}, {"unsaved", m_device.unsaved}, {"auxes", auxes}};
    }

    void download()
    {
        auto choice = parse(m_args, 2, with(kCheckOptions, {"--image"}));
        const InterruptScope interrupt;
        const bool images = !choice.images.empty();
        if (images == hasDevice()) { usage("firmware download needs --endpoint or --image, not both"); }
        const auto plan = [&]
        {
            if (images)
            {
                m_plan = update::planDownload(readList(choice), choice.request.version, choice.images);
                return showPlan();
            }
            makePlan(choice);
            // What the user has to do first doesn't keep the files from being fetched.
            if (m_plan.refused()) { requireRunnable(); }
        };
        if (!images && !readDevice()) { return requireRunnable(); }
        plan();
        if (m_plan.items.empty()) { return; }
        (void)load(plan);
        say("The firmware is in the cache.\n");
    }

    void check()
    {
        auto choice = parse(m_args, 2, with(kCheckOptions, {"--trust-file", "--backup"}));
        const InterruptScope interrupt;
        if (readDevice()) { makePlan(choice); }
    }

    void install() { runPlan(parse(m_args, 2, with(kCheckOptions, {"--trust-file", "--backup", "--yes"}))); }
    void recover()
    {
        if (m_args.size() >= 3 && m_args[2].starts_with("--")) { return recoverBoard(); }
        if (m_args.size() < 3) { usage("firmware recover NODE, or firmware recover --port PORT; see --help"); }
        auto choice = parse(m_args, 3, {"--channel", "--version", "--file", "--trust-file", "--backup", "--no-backup", "--yes"});
        choice.node = m_args[2];
        runPlan(std::move(choice));
    }

    // --- A board on a cable, without a link

    // What a board that shows by itself has on it. That resets nothing.
    update::FoundBoard read(update::FoundBoard board) const
    {
        if (board.port.empty() || !board.problem.empty()) { return board; }
        // It was there just now, so nobody has to press its buttons.
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        const auto over = [until] { return std::chrono::steady_clock::now() > until; };
        try { return updater().look(board.port, false, {}, [over] { return interrupted != 0 || over(); }); }
        catch (const UpdateError &error)
        {
            if (interrupted != 0) { throw; }
            board.text += error.code == Code::Cancelled ? ", which is gone" : ": " + std::string(error.what());
        }
        return board;
    }
    // The board that shows at the named port by itself, which `choice` then names with its serial. Any other than --board names is
    // refused before something happens to it, and `choice` then waits for the named one.
    std::optional<update::FoundBoard> shown(Choice &choice) const
    {
        auto board = shownAs(choice);
        if (board && !board->port.empty()) { choice.port = board->port; }
        return board;
    }
    std::optional<update::FoundBoard> shownAs(Choice &choice) const
    {
        if (!isDfu(choice.port) || choice.board.empty()) { return updater().shown(choice.port); }
        const auto wanted = dfuPort(choice.board);
        if (choice.port != kDfu && choice.port != wanted)
        {
            throw UpdateError(Code::OtherDevice, "--board names " + choice.board + ", and that isn't the board on " + choice.port);
        }
        auto board = updater().shown(wanted);
        if (!board && choice.port == kDfu)
        {
            if (const auto other = updater().shown(choice.port))
            {
                throw UpdateError(Code::OtherDevice, "the board in its USB loader is " + other->id + ", not " + choice.board);
            }
        }
        choice.port = wanted;
        return board;
    }
    // Resets a board that isn't in its loader, which the user asked for by naming its port.
    update::FoundBoard look(const Choice &choice, bool give_driver) const
    {
        std::string phase;
        auto board = updater().look(choice.port, give_driver,
                                    [&](const update::MethodProgress &progress)
                                    {
                                        if (progress.phase == phase) { return; }
                                        phase = progress.phase;
                                        if (!m_json) { std::cerr << choice.port << ' ' << phase << '\n'; }
                                        else
                                        {
                                            Json out{{"kind", "look"}, {"phase", phase}, {"done", 0}, {"size", 0}};
                                            if (!progress.ask.empty()) { out["ask"] = progress.ask; }
                                            emit({{"progress", out}}, true);
                                        }
                                        ProgressLines::ask(progress.ask, m_json);
                                    },
                                    [] { return interrupted != 0; });
        if (!choice.board.empty() && board.id != choice.board)
        {
            throw UpdateError(Code::OtherDevice, "the board on " + choice.port + " is " + board.id + ", not " + choice.board);
        }
        return board;
    }
    // `board` is null before it was looked at.
    void planBoard(Choice &choice, const update::FoundBoard *board)
    {
        try { (void)readList(choice); }
        catch (const UpdateError &error)
        {
            if (choice.file.empty() || error.code == Code::Cancelled) { throw; }
        }
        auto &request = choice.request;
        if (!choice.file.empty()) { request.main_file = open(choice.file); }
        if (!choice.images.empty()) { request.image = choice.images.front(); }
        m_plan = updater().planBoard(choice.port, board, choice.board, request, m_list ? &m_list->index : nullptr);
        showPlan();
    }
    void recoverBoard()
    {
        auto choice = parse(m_args, 2, {"--port", "--image", "--erase-all", "--board", "--channel", "--version", "--file", "--trust-file", "--yes"});
        if (choice.port.empty()) { usage("firmware recover needs an aux's NODE, or --port PORT"); }
        if (isDfu(choice.port) && choice.request.erase_all) { usage("--erase-all is for an ESP32-S3: DFU doesn't reach the configuration of an STM32 board"); }
        if (hasDevice()) { usage("firmware recover --port takes no --endpoint: the board has no link"); }
        const InterruptScope interrupt;
        // Without --yes no board is reset, so the plan may say less (distribution/D-DU6-2). One in its USB loader can be read
        // (distribution/D-DU7b-4).
        if (!choice.yes)
        {
            auto board = shown(choice);
            if (board)
            {
                if (!board->needs_driver)
                {
                    board = look(choice, false);
                    showBoard(*board);
                }
            }
            planBoard(choice, board ? &*board : nullptr);
            requireRunnable(choice);
            requireYes(choice);
        }
        requireTrust(choice, !choice.file.empty());
        (void)shown(choice);
        const auto board = look(choice, true);
        choice.port = board.port;
        showBoard(board);
        const auto plan = [&]
        {
            planBoard(choice, &board);
            requireRunnable(choice);
        };
        std::vector<update::FirmwarePackage> firmware;
        try
        {
            plan();
            firmware = load(plan);
        }
        catch (...)
        {
            if (board.in_loader && !m_json) { std::cerr << kInLoader << '\n'; }
            throw;
        }
        runNow(choice, firmware, {choice.port, {}});
    }

    void showBoard(const update::FoundBoard &board)
    {
        m_data["board"] = toJson(board, updater().kept(board.id));
        say(board.port + "  " + board.text + "\n");
    }
    // The step that `recover` and `install` do by themselves when a board needs it, alone (distribution/D-DU7b-2).
    void driver()
    {
        auto choice = parse(m_args, 2, {"--port", "--yes", "--no-prompt"});
        if (!isDfu(choice.port)) { usage("firmware driver needs --port dfu, or --port dfu://SERIAL"); }
        const InterruptScope interrupt;
        if (choice.no_prompt && choice.yes)
        {
            // What the administrator prompt starts: nothing but the driver of this one board.
            const auto serial = choice.port.substr(kDfu.size());
            if (serial.empty()) { usage("--no-prompt needs --port dfu://SERIAL"); }
            update::assignDfuDriver(serial);
            return say("The board " + serial + " has its driver.\n");
        }
        if (!choice.yes)
        {
            const auto board = updater().shown(choice.port);
            if (!board) { throw UpdateError(Code::NoBoard, "no such board is in its USB loader"); }
            showBoard(*board);
            if (!board->needs_driver) { return say("It needs no driver.\n"); }
            throw Stop{{"nothing was changed: the board needs a driver", "needs_yes",
                        "Add --yes to give it the USB driver that Windows has. Windows asks for administrator rights.", 2}};
        }
        (void)shown(choice);
        try { showBoard(look(choice, true)); }
        catch (const UpdateError &error)
        {
            // Its driver works, which is all that was asked for.
            if (error.code != Code::OtherChip && error.code != Code::Secured) { throw; }
            say(std::string(error.what()) + "\n");
        }
        say("The board has its driver.\n");
    }

    void requireYes(const Choice &choice) const
    {
        throw Stop{{"nothing was changed: this is only the plan", "needs_yes",
                    m_plan.usesFiles() && !choice.trust_file ? "If you trust the source of the file, add --trust-file --yes to run it."
                                                             : "Add --yes to run it.", 2}};
    }
    static void requireTrust(const Choice &choice, bool files)
    {
        if (files && !choice.trust_file)
        {
            throw Stop{{"a file isn't from DriveLink's list of versions", "needs_trust",
                        "Nothing was changed. If you trust its source, add --trust-file.", 2}};
        }
    }
    void runNow(const Choice &choice, const std::vector<update::FirmwarePackage> &firmware, const update::Link &link)
    {
        ProgressLines lines(m_plan, m_json);
        show(updater().run(m_plan, firmware, link,
                           {.backup_file = localPath(choice.backup_file), .progress = std::ref(lines),
                            .cancelled = [] { return interrupted != 0; }}));
    }

    void runPlan(Choice choice)
    {
        const InterruptScope interrupt;
        if (!readDevice()) { return requireRunnable(); }
        if (!choice.backup_file.empty() && m_device.info.update_only)
        {
            usage("the configuration of this older device can't be read: leave out --backup");
        }
        makePlan(choice);
        if (m_plan.upToDate()) { return; }
        requireRunnable(choice);
        if (!choice.yes) { requireYes(choice); }
        // The library looks again right before it writes; this saves the download.
        if (m_device.armed) { throw UpdateError(Code::Armed, "the device is armed"); }
        requireTrust(choice, m_plan.usesFiles());
        const auto firmware = load([&]
        {
            makePlan(choice);
            requireRunnable(choice);
        });
        runNow(choice, firmware, m_link);
    }
    void show(const update::RunResult &result)
    {
        auto done = Json::array();
        for (const auto &step : result.done)
        {
            done.push_back({{"step", step.step}, {"verified", step.verified}});
            say(step.verified + "\n");
        }
        m_data["done"] = done;
        if (!result.backup.empty())
        {
            m_data["backup"] = shownPath(result.backup);
            say("Backup: " + shownPath(result.backup) + "\n");
        }
        if (!result.failure) { return; }
        auto failure = failureOf(result.failure->error);
        failure.next = result.failure->next;
        failure.more["step"] = result.failure->step;
        if (failure.code == update::codeName(Code::HeldBack))
        {
            failure.next += " ota-confirm keeps the new firmware, reboot goes back.";
        }
        if (!result.backup.empty())
        {
            failure.next += " The configuration from before is in " + shownPath(result.backup) + ": config apply restores it.";
        }
        throw Stop{failure};
    }

    const std::vector<std::string> &m_args;
    update::Link m_link;
    bool m_lease, m_json;
    mutable std::optional<update::Updater> m_updater;
    update::Device m_device;
    std::optional<update::Listing> m_list;
    update::Plan m_plan;
    Json m_data = Json::object();
};
} // namespace

int runFirmware(const std::vector<std::string> &args, const std::string &endpoint, const SessionOptions &session, bool lease,
                bool json)
{
    return Firmware(args, endpoint, session, lease, json).run();
}
} // namespace cli
