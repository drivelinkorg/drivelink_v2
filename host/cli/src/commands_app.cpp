// Updates of DriveLink itself. host/update decides and installs; this shows it.
#include "commands_app.hpp"
#include "interrupt.hpp"
#include "output.hpp"
#include "drivelink/update/app_update.hpp"
#include "drivelink/update/channel.hpp"
#include "drivelink/update/error.hpp"
#include "drivelink/update/package.hpp"
#include "drivelink_version.hpp"
#include <algorithm>
#include <iostream>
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
AppOptions parse(const std::vector<std::string> &args)
{
    AppOptions options;
    if (const auto own = up::channelOf(DRIVELINK_VERSION_FULL); own != up::Channel::Dev) { options.channel = own; }
    for (size_t i = 2; i < args.size(); ++i)
    {
        if (args[i] == "--yes" && args[1] != "check") { options.yes = true; }
        else if (args[i] == "--channel" && args[1] != "rollback" && i + 1 < args.size())
        {
            const auto channel = up::channelFromName(args[++i]);
            if (!channel || *channel == up::Channel::Dev) { usage("--channel is release or main"); }
            options.channel = *channel;
        }
        else { usage("app " + args[1] + " doesn't take " + args[i]); }
    }
    return options;
}
up::System system()
{
    if (const auto here = up::appSystem()) { return *here; }
    throw up::UpdateError(up::Code::Setup, "apt updates DriveLink on this system");
}
// The installed copy that this program belongs to. What changes the installation needs one.
up::AppCopy ownCopy()
{
    system();
    auto copy = up::ownAppCopy();
    if (!copy)
    {
        throw up::UpdateError(up::Code::Setup, "this copy of DriveLink wasn't installed by its Windows setup, so it can't update itself");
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

std::optional<up::AppOffer> find(up::Channel channel)
{
    const up::Installed installed{{DRIVELINK_VERSION_FULL, up::ownSpeaks(), system()}, {}, {}, {}};
    const up::ChannelStore store(up::userFolders().state);
    return up::newestApp(store.refresh(channel, stopped), installed);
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
            {"size", offer->setup.size}, {"older", offer->older}, {"notes", notes}};
}

Json check(const AppOptions &options)
{
    const auto copy = up::ownAppCopy();
    return {{"version", DRIVELINK_VERSION_FULL}, {"channel", up::channelName(options.channel)},
            {"can_update", copy.has_value()}, {"previous", copy && !copy->previous.empty() ? Json(copy->previous) : Json()},
            {"available", offerJson(find(options.channel))}};
}
Json install(const AppOptions &options, bool json)
{
    const auto copy = ownCopy();
    const auto offer = find(options.channel);
    if (!offer) { return {{"version", DRIVELINK_VERSION_FULL}, {"started", false}, {"available", nullptr}}; }
    needYes(options, std::string(DRIVELINK_VERSION_FULL) + " with " + offer->version + (offer->older ? ", which is older" : ""));
    const auto folders = up::userFolders();
    uint64_t shown = 0;
    const auto setup = up::Cache(folders.cache).fetch(offer->setup, [&](uint64_t done, uint64_t size) {
        if (const auto tenth = 10 * done / std::max<uint64_t>(size, 1); tenth != shown)
        {
            shown = tenth;
            if (json) { emit({{"progress", {{"phase", "download"}, {"done", done}, {"size", size}}}}, true); }
            else { std::cerr << "download " << 10 * tenth << "%\n"; }
        }
    }, stopped);
    const up::AppInstaller installer(copy, folders.state);
    installer.install(*offer, setup, false, stopped);
    return {{"from", DRIVELINK_VERSION_FULL}, {"to", offer->version}, {"started", true}, {"log", installer.log().string()}};
}
Json rollback(const AppOptions &options)
{
    const auto copy = ownCopy();
    if (copy.previous.empty()) { throw up::UpdateError(up::Code::Setup, "no version before this one is kept"); }
    needYes(options, copy.version + " with " + copy.previous);
    const up::AppInstaller installer(copy, up::userFolders().state);
    installer.goBack(false);
    return {{"from", copy.version}, {"to", copy.previous}, {"started", true}, {"log", installer.log().string()}};
}

const char *nextStep(up::Code code)
{
    switch (code)
    {
    case up::Code::Network:
    case up::Code::Server: return "Nothing was changed. Check the connection to the internet, then run the command again.";
    case up::Code::InUse: return "Nothing was changed. Do that, then run the command again.";
    case up::Code::Setup: return "Nothing was changed. The setup from DriveLink's website installs any copy by hand.";
    default: return "Nothing was changed. Run the command again.";
    }
}
int exitCode(up::Code code)
{
    switch (code)
    {
    case up::Code::Network:
    case up::Code::Server: return 3;
    case up::Code::Storage: return 1;
    case up::Code::InUse:
    case up::Code::Setup: return 5;
    default: return 6; // a list or a file that isn't right, or a cancel
    }
}
} // namespace

int runApp(const std::vector<std::string> &args, bool json)
{
    if (args.size() < 2 || (args[1] != "check" && args[1] != "update" && args[1] != "rollback"))
    {
        usage("app check, app update or app rollback");
    }
    const auto options = parse(args);
    const InterruptScope scope;
    const auto fail = [json](const std::string &text, const char *code, const char *next, int exit)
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
        emit(args[1] == "check" ? check(options) : args[1] == "update" ? install(options, json) : rollback(options), json);
        return 0;
    }
    catch (const NeedsYes &needed)
    {
        return fail("nothing was changed: this would replace DriveLink " + needed.plan, "needs_yes", "Add --yes to do it.", 2);
    }
    catch (const up::UpdateError &error)
    {
        return fail(error.what(), up::codeName(error.code), nextStep(error.code), exitCode(error.code));
    }
}
} // namespace cli
