// Updates of DriveLink itself. host/update decides and installs; this shows it.
#include "commands_app.hpp"
#include "interrupt.hpp"
#include "output.hpp"
#include "update_source.hpp"
#include "version.hpp"
#include "drivelink/update/app_update.hpp"
#include "drivelink/update/channel.hpp"
#include "drivelink/update/error.hpp"
#include "drivelink/update/package.hpp"
#include <algorithm>
#include <iostream>
#include <map>
namespace cli
{
namespace
{
namespace up = update;

bool stopped() { return interrupted != 0; }

struct AppOptions
{
    up::Channel channel = up::Channel::Main; // also for a development build, which belongs to none
    bool yes = false;
};
up::Channel channelNamed(const std::string &name)
{
    const auto channel = up::channelFromName(name);
    if (!channel || *channel == up::Channel::Dev) { usage("the channel is release or main"); }
    return *channel;
}
// The installed version. Only a build that isn't installed goes by its own.
std::string versionOf(const std::optional<up::AppCopy> &copy) { return copy ? copy->version : std::string(buildVersion()); }
AppOptions parse(const std::vector<std::string> &args)
{
    AppOptions options;
    if (const auto own = up::channelOf(versionOf(up::ownAppCopy())); own != up::Channel::Dev) { options.channel = own; }
    if (args[1] == "source")
    {
        if (args.size() != 3) { usage("app source release, or app source main"); }
        options.channel = channelNamed(args[2]);
        return options;
    }
    for (size_t i = 2; i < args.size(); ++i)
    {
        if (args[i] == "--yes" && args[1] != "check") { options.yes = true; }
        else if (args[i] == "--channel" && args[1] != "rollback" && i + 1 < args.size())
        {
            options.channel = channelNamed(args[++i]);
        }
        else { usage("app " + args[1] + " doesn't take " + args[i]); }
    }
    return options;
}
up::System system()
{
    if (const auto here = up::appSystem()) { return *here; }
    throw up::UpdateError(up::Code::Setup, "DriveLink has no updates of its own for this system");
}
// The installed copy that this program belongs to. What changes the installation needs one.
up::AppCopy ownCopy()
{
    system();
    auto copy = up::ownAppCopy();
    if (!copy)
    {
        throw up::UpdateError(up::Code::Setup, system().os == "windows" ? "this copy of DriveLink wasn't installed by its Windows setup, so it can't update itself"
                                                                             : "this copy of DriveLink isn't from its Ubuntu packages, so it can't update itself");
    }
    if (up::AppWindowMark::anyOpen())
    {
        throw up::UpdateError(up::Code::InUse, "DriveLink is open: disarm the device, close every window and try again");
    }
    return *copy;
}
// What the command would do, without --yes.
struct NeedsYes
{
    std::string plan;
};
void needYes(const AppOptions &options, const std::string &plan)
{
    if (!options.yes) { throw NeedsYes{plan}; }
}

// What apt does besides, on Ubuntu. Empty elsewhere.
std::string aptPlan(const std::string &version)
{
    return up::aptSource() ? std::string(", and set DriveLink's apt source to the channel ") + up::channelName(up::channelOf(version)) : "";
}

std::optional<up::AppOffer> find(up::Channel channel, const std::optional<up::AppCopy> &copy)
{
    const auto [source, folders] = updatePlaces();
    const up::Installed installed{{versionOf(copy), up::ownSpeaks(), system()}, {}, {}, {}};
    const up::ChannelStore store(folders.state, source.keys, source.http);
    return up::newestApp(store.refresh(channel, source.address(channel), stopped), installed, copy ? copy->packages : std::vector<std::string>());
}
Json offerJson(const std::optional<up::AppOffer> &offer)
{
    if (!offer) { return nullptr; }
    Json notes = Json::array();
    for (const auto &finding : offer->assessment.findings)
    {
        notes.push_back({{"reason", up::reasonName(finding.reason)}, {"text", finding.text}});
    }
    return {{"version", offer->version}, {"published", offer->published}, {"changelog", offer->changelog},
            {"size", offer->size()}, {"older", offer->older}, {"notes", notes}};
}

// The channel that apt uses, and the file that keeps DriveLink from setting it.
Json aptJson()
{
    const auto apt = up::aptSource();
    if (!apt) { return nullptr; }
    return {{"channel", apt->channel ? Json(up::channelName(*apt->channel)) : Json()},
            {"in_the_way", apt->in_the_way.empty() ? Json() : Json(apt->in_the_way)}};
}
// On Windows a setup was started and waits for this program to end. On Ubuntu everything is done.
Json runJson(const std::string &from, const std::string &to, const up::AppRun &run, const up::AppInstaller &installer)
{
    Json result{{"from", from}, {"to", to}, {"started", true}, {"done", run.done}, {"log", installer.log().string()}};
    if (run.restart_agent)
    {
        result["next"] = "drivelink-agent still runs the version before, because a restart disarms every device. When that is safe: "
                         "sudo systemctl restart drivelink-agent";
    }
    return result;
}

Json check(const AppOptions &options)
{
    const auto copy = up::ownAppCopy();
    return {{"version", versionOf(copy)}, {"channel", up::channelName(options.channel)},
            {"can_update", copy.has_value()}, {"previous", copy && !copy->previous.empty() ? Json(copy->previous) : Json()},
            {"apt_source", aptJson()}, {"available", offerJson(find(options.channel, copy))}};
}
Json install(const AppOptions &options, bool json)
{
    const auto copy = ownCopy();
    const auto offer = find(options.channel, copy);
    if (!offer) { return {{"version", copy.version}, {"started", false}, {"available", nullptr}}; }
    needYes(options, copy.version + " with " + offer->version + (offer->older ? ", which is older" : "") + aptPlan(offer->version));
    const auto [source, folders] = updatePlaces();
    const up::AppInstaller installer(copy, folders, source);
    uint64_t shown = 0;
    const auto files = installer.fetch(*offer, [&](uint64_t done, uint64_t size) {
        if (const auto tenth = 10 * done / std::max<uint64_t>(size, 1); tenth != shown)
        {
            shown = tenth;
            if (json) { emit({{"progress", {{"phase", "download"}, {"done", done}, {"size", size}}}}, true); }
            else { std::cerr << "download " << 10 * tenth << "%\n"; }
        }
    }, stopped);
    return runJson(copy.version, offer->version, installer.install(*offer, files, false, stopped), installer);
}
Json rollback(const AppOptions &options)
{
    const auto copy = ownCopy();
    if (copy.previous.empty()) { throw up::UpdateError(up::Code::Setup, "there is no version before this one to go back to"); }
    needYes(options, copy.version + " with " + copy.previous + aptPlan(copy.previous));
    const auto [source, folders] = updatePlaces();
    const up::AppInstaller installer(copy, folders, source);
    return runJson(copy.version, copy.previous, installer.goBack(false, stopped), installer);
}
Json setSource(const AppOptions &options)
{
    if (!up::aptSource()) { throw up::UpdateError(up::Code::Setup, "apt doesn't update this copy of DriveLink"); }
    up::setAptSource(options.channel, updatePlaces().source, stopped);
    return {{"apt_source", aptJson()}};
}

int exitCode(up::Code code)
{
    switch (code)
    {
    case up::Code::Network:
    case up::Code::Server: return 3;
    case up::Code::Apt:
    case up::Code::Storage: return 1;
    case up::Code::Denied:
    case up::Code::AptSource:
    case up::Code::InUse:
    case up::Code::Setup: return 5;
    default: return 6; // a list or a file that isn't right, or a cancel
    }
}
} // namespace

int runApp(const std::vector<std::string> &args, bool json)
{
    using Command = Json (*)(const AppOptions &options, bool json);
    static const std::map<std::string, Command, std::less<>> commands{
        {"check", [](const AppOptions &options, bool) { return check(options); }},
        {"update", install},
        {"rollback", [](const AppOptions &options, bool) { return rollback(options); }},
        {"source", [](const AppOptions &options, bool) { return setSource(options); }}};
    const auto command = args.size() < 2 ? commands.end() : commands.find(args[1]);
    if (command == commands.end())
    {
        usage("app check, app update, app rollback or app source");
    }
    const auto options = parse(args);
    const InterruptScope scope;
    const auto fail = [json](const std::string &text, const char *code, const std::string &next, int exit)
    {
        if (json)
        {
            std::cout << Json{{"ok", false}, {"error", text}, {"code", code}, {"next", next}, {"exit_code", exit}}.dump() << '\n';
        }
        else { std::cerr << "error: " << text << '\n' << "next: " << next << '\n'; }
        return exit;
    };
    try
    {
        emit(command->second(options, json), json);
        return 0;
    }
    catch (const NeedsYes &needed)
    {
        return fail("nothing was changed: this would replace DriveLink " + needed.plan, "needs_yes", "Add --yes to do it.", 2);
    }
    catch (const up::UpdateError &error)
    {
        const auto next = up::nextStep(error.code);
        return fail(error.what(), up::codeName(error.code), next.empty() ? "Nothing was changed. Run the command again." : next,
                    exitCode(error.code));
    }
}
} // namespace cli
