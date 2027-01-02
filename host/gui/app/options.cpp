#include "options.hpp"
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QStringList>
#include <algorithm>

namespace drivelink::gui {
static void addOptions(QCommandLineParser &parser) {
    parser.addHelpOption();
    parser.addOption({"endpoint","Connect to a serial or TCP endpoint.","url"});
    parser.addOption({"baud","Serial baud rate: auto (default) or a fixed rate.","rate","auto"});
    // Remote mode (H3b-1): connect through drivelink-agent as an observer.
    parser.addOption({"agent","Connect through drivelink-agent at host[:port] (port 47620 by default).","address"});
    parser.addOption({"token","The agent's token (default: DRIVELINK_AGENT_TOKEN).","token"});
    parser.addOption({"device","The agent's device: an alias or a device id in hex.","device"});
    parser.addOption({"client-name","The name other agent clients see (default drivelink-gui@<host>).","name"});
    parser.addOption({"take-lease","Screenshots through an agent: take the control lease once ready (prints GUI LEASE MINE when it is this window's)."});
    parser.addOption({"live-edit","live-edit screen: change this live param (KEY=VALUE, KEY as type:instance:item) and capture the held confirmation.","edit"});
    parser.addOption({"settings","Keep recent devices in this INI file instead of the user's.","file"});
    parser.addOption({"out","Render the shell in both sizes and themes, then disconnect.","directory"});
    parser.addOption({"screen","connect, settings (both also without --endpoint), device, layout, tune, monitor, drawer, dialog, rename, reset, unsaved, notice, "
                      "update-picker, update (both only choose --image), update-writing, update-confirmed, update-rolledback (unsaved, notice and these three change a tcp:// vdev), "
                      "aux-controllers, aux-update-picker, aux-update, aux-update-writing or aux-update-failed (the first aux controller; the last two update it, on a tcp:// vdev), "
                      "device-settings (Device, scrolled to the Device settings card; this window changes status.rate_hz live), "
                      "layout-review, layout-add-instance, layout-add-loop, layout-auto-assign, layout-assign-all, layout-assign-all-review, monitor-paused, monitor-budget, tune-running, tune-disarm, tune-ab or tune-identify (a vdev; --identify does the same on tune). "
                      "Remote screens (through --agent): agent-connect (the Agent tab's listing; --agent/--token optional, no --device), agent-failure (the failed connect), "
                      "lease-take, lease-release (needs --take-lease), live-edit (needs --live-edit; on Tune with --tune, else Layout) and revoked "
                      "(needs --take-lease; prints GUI LEASE MINE, then waits for another client to take the lease); "
                      "the lease screens sit on Device, or on Tune with --tune.","name","device"});
    parser.addOption({"plot","Monitor screens: plot these signals in order (comma-separated item keys, type:instance:item).","keys"});
    parser.addOption({"rate","Monitor screens: plot rates before plotting (comma-separated loop:divider).","rates"});
    parser.addOption({"window","Monitor screens: the plot window in seconds.","seconds","10"});
    parser.addOption({"command","Monitor screens: put these inputs on the Manual command card (comma-separated "
                      "KEY[@LIMIT][=VALUE[:latch]]); with a value the device is armed first and the slider is held there, "
                      "or latched (a vdev only).","inputs"});
    parser.addOption({"tune","Tune screens: the controller (type:instance).","key"});
    parser.addOption({"tune-set","Tune screens: set these live params first (comma-separated KEY=VALUE; an enum by its name).","params"});
    parser.addOption({"signal","Tune screens: test signal fields (comma-separated FIELD=VALUE: target (an item key), waveform "
                      "(0-5), offset, amplitude, f0, f1, duration, repeat).","fields"});
    parser.addOption({"tune-runs","Tune screens: arm, then one step run per value of this gain (KEY=V1:V2:...; a vdev only). "
                      "tune-running starts one more and captures it running; tune-disarm cuts one more with DISARM.","runs"});
    parser.addOption({"identify","Tune screens: arm, show Plant identification, confirm, run the step and wait for the fit (a vdev only; the tune-identify screen implies it)."});
    parser.addOption({"identify-response","Plant identification screens: show the response whose name starts with this text.","text"});
    parser.addOption({"select","Layout screens: select this node (type:instance, e.g. 5:0).","key"});
    parser.addOption({"image","Image that the update and aux-update screens choose in the file picker (vdev fixtures).","file"});
    parser.addOption({"expect-state","Capture when ready, fault, safe or lost.","state","ready"});
    parser.addOption({"settle","Wait this long (ms) after the screen is ready before capturing.","ms","0"});
    parser.addOption({"action","Layout screens: run this action of the selected instance once (an item key, no arguments).","key"});
    parser.addOption({"panel","Layout screens: show the selected instance's custom panel tab (after its first live sample)."});
}

// Pages first (their index is the nav index plus one; Firmware and Settings are the last,
// the rail's footer items), then shell states.
const QStringList &pageNames() {
    static const QStringList pages={"connect","device","layout","tune","monitor","aux-controllers","firmware","settings"};
    return pages;
}
namespace {
bool knownScreen(const QString &screen) {
    static const QStringList states={"device-settings","drawer","dialog","rename","reset","unsaved","notice","update-picker","update","update-writing","update-confirmed","update-rolledback",
                              "aux-update-picker","aux-update","aux-update-writing","aux-update-failed",
                              "layout-review","layout-add-instance","layout-add-loop","layout-auto-assign","layout-assign-all","layout-assign-all-review","monitor-paused","monitor-budget",
                              "tune-running","tune-disarm","tune-ab","tune-identify",
                              "agent-connect","agent-failure","lease-take","lease-release","live-edit","revoked"};
    return pageNames().contains(screen) || states.contains(screen);
}
ScreenKind screenKind(const QString &screen,bool onTune) {
    ScreenKind k;
    k.liveEdit=screen=="live-edit";
    k.lobby=screen=="agent-connect";
    k.agentTab=k.lobby || screen=="agent-failure";
    // The lease dialogs render over the Device page, or over Tune with --tune.
    const bool leaseDialog=screen=="lease-take" || screen=="lease-release" || screen=="revoked";
    k.remote=k.agentTab || leaseDialog || k.liveEdit;
    k.layout=screen.startsWith("layout") || (k.liveEdit && !onTune);
    k.monitor=screen.startsWith("monitor");
    k.tune=screen.startsWith("tune") || ((k.liveEdit || leaseDialog) && onTune);
    k.update=screen.startsWith("update");
    k.auxUpdate=screen.startsWith("aux-update");
    // Choosing an image changes nothing; its other screens start the update.
    k.picker=screen=="update-picker" || screen=="aux-update-picker";
    k.installs=(k.update || k.auxUpdate) && !k.picker && screen!="update" && screen!="aux-update";
    k.standalone=screen=="connect" || screen=="firmware" || screen=="settings" || k.lobby;
    return k;
}

using Refusal=std::optional<QString>;
Refusal refuseScreen(const QCommandLineParser &parser,const Options &o) {
    if(!QStringList{"ready","fault","safe","lost"}.contains(o.expected)) {return QString();}
    const auto needs=[&](const char *option) {return QStringLiteral("--screen %1 needs %2").arg(o.screen,QLatin1String(option));};
    if((o.kind.update || o.kind.auxUpdate) && !parser.isSet("image")) {return needs("--image");}
    if(o.kind.remote && !o.kind.lobby && !o.agentLink) {return needs("--agent");}
    if((o.screen=="lease-release" || o.screen=="revoked") && !o.takeLease) {return needs("--take-lease");}
    if(o.kind.liveEdit && !o.liveEdit.contains(QLatin1Char('='))) {return needs("--live-edit KEY=VALUE");}
    if(!knownScreen(o.screen)) {return QStringLiteral("Unknown screen");}
    return {};
}
// Reads --baud and --settle.
Refusal readNumbers(const QCommandLineParser &parser,Options &o) {
    const QString baudText=parser.value("baud").trimmed();
    bool numeric=false;
    const bool isAuto=baudText.compare(QLatin1String("auto"),Qt::CaseInsensitive)==0;
    o.baud=isAuto?0:baudText.toInt(&numeric);
    o.settle=parser.value("settle").toInt();
    if((!isAuto && (!numeric || o.baud<0 || o.baud>4000000)) || o.settle<0) {return QStringLiteral("Invalid --baud or --settle");}
    return {};
}
Refusal refuseAgent(const Options &o) {
    if(!o.agentLink) {return {};}
    // The Agent tab's own screens may show an empty or wrong token (the listing refuses it); every other one needs a device.
    if(o.endpoint || (o.agentToken.isEmpty() && !o.kind.agentTab) || (!o.agentDevice && !o.kind.lobby)) {
        return QStringLiteral("--agent needs --device and --token (or DRIVELINK_AGENT_TOKEN), and no --endpoint");
    }
    return {};
}
// Reads --command: KEY[@LIMIT][=VALUE[:latch]], comma-separated.
Refusal readCommands(const QString &text,std::vector<CommandedInput> &commanded) {
    for(const auto &entry:text.split(',',Qt::SkipEmptyParts)) {
        CommandedInput c;const auto parts=entry.split(QLatin1Char('='));c.key=parts[0].section(QLatin1Char('@'),0,0);c.limit=parts[0].section(QLatin1Char('@'),1);
        if(parts.size()>1) {
            auto value=parts[1];
            if(value.endsWith(":latch")) {c.latch=true;value.chop(6);}
            bool ok=false;const double v=value.toDouble(&ok);
            if(!ok) {return QStringLiteral("Invalid --command value");}
            c.value=v;
        }
        commanded.push_back(c);
    }
    return {};
}
// What a screenshot needs, and what it may do only to a vdev, never to a board.
Refusal refuseScreenshot(const QCommandLineParser &parser,Options &o) {
    if(!o.kind.standalone && !o.linked()) {
        return QStringLiteral("This screen needs --endpoint or --agent; use host/gui/tests/scenarios.py for isolated vdev fixtures");
    }
    // These screens rename (and reboot) or update the device.
    if((o.screen=="unsaved" || o.screen=="notice" || o.kind.installs) && (o.agentLink || !o.vdev())) {
        return QStringLiteral("--screen %1 changes the device; use a vdev tcp:// endpoint").arg(o.screen);
    }
    if(auto refused=readCommands(parser.value("command"),o.commanded)) {return refused;}
    // Commanding arms and drives inputs.
    if(o.armsForCommand() && !o.vdev()) {
        return QStringLiteral("--command with a value arms the device; use a vdev tcp:// endpoint");
    }
    if((!o.runValues().isEmpty() || o.extraRun() || o.identify) && !o.vdev()) {
        return QStringLiteral("--tune-runs, --identify and the tune-running/tune-disarm/tune-identify screens arm the device; use a vdev tcp:// endpoint");
    }
    return {};
}
std::optional<QString> given(const QCommandLineParser &parser,const QString &name) {
    return parser.isSet(name)?std::optional<QString>(parser.value(name)):std::nullopt;
}
Options readValues(const QCommandLineParser &parser) {
    Options o;
    o.endpoint=given(parser,"endpoint");o.settings=given(parser,"settings");
    o.agentLink=parser.isSet("agent");o.agentAddress=parser.value("agent");
    if(o.agentLink) {o.agentToken=parser.isSet("token")?parser.value("token"):qEnvironmentVariable("DRIVELINK_AGENT_TOKEN");}
    o.agentDevice=given(parser,"device");o.clientName=given(parser,"client-name");
    o.takeLease=parser.isSet("take-lease");o.liveEdit=parser.value("live-edit");
    o.screen=parser.value("screen");o.expected=parser.value("expect-state");o.out=parser.value("out");
    o.plot=parser.value("plot");o.rate=parser.value("rate");o.window=parser.value("window").toInt();
    o.image=parser.value("image");o.action=parser.value("action");
    o.select=given(parser,"select");o.panel=parser.isSet("panel");
    o.tune=given(parser,"tune");o.tuneSet=parser.value("tune-set");o.signal=parser.value("signal");o.tuneRuns=parser.value("tune-runs");
    o.identify=parser.isSet("identify") || o.screen=="tune-identify";o.identifyResponse=given(parser,"identify-response");
    o.kind=screenKind(o.screen,o.tune.has_value());
    return o;
}
} // namespace

bool Options::armsForCommand() const {
    return std::any_of(commanded.begin(),commanded.end(),[](const CommandedInput &c){return c.value.has_value();});
}
QStringList Options::runValues() const {return tuneRuns.section(QLatin1Char('='),1).split(QLatin1Char(':'),Qt::SkipEmptyParts);}

std::expected<Options,QString> readOptions(const QCoreApplication &app,bool render) {
    QCommandLineParser parser;addOptions(parser);
    parser.process(app);
    Options o=readValues(parser);o.render=render;
    // In this order: the first one that is refused is shown.
    if(const auto refused=refuseScreen(parser,o)) {return std::unexpected(*refused);}
    if(const auto refused=readNumbers(parser,o)) {return std::unexpected(*refused);}
    if(const auto refused=refuseAgent(o)) {return std::unexpected(*refused);}
    if(render) {
        if(const auto refused=refuseScreenshot(parser,o)) {return std::unexpected(*refused);}
    }
    return o;
}
} // namespace drivelink::gui
