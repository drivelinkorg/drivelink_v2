#pragma once
// drivelink-gui's command line. Everything a start can refuse is refused here, before the
// window opens (static_analysis/D-74); tests/options.py has the messages.
#include <QStringList>
#include <expected>
#include <optional>
#include <vector>

class QCoreApplication;

namespace drivelink::gui {
// The screens that are pages: their index is the nav index plus one.
const QStringList &pageNames();
// What --screen names: which page it is on and what it needs.
struct ScreenKind {
    bool layout=false,monitor=false,tune=false;
    // Firmware and aux updates. A picker screen only chooses --image; one that installs
    // changes the device.
    bool update=false,auxUpdate=false,picker=false,installs=false;
    // Remote screens, through --agent. `lobby` is the Agent tab's listing, `agentTab` that and
    // the failed connect; the live edit renders on Tune with --tune, else on Layout.
    bool remote=false,lobby=false,agentTab=false,liveEdit=false;
    // Needs no device.
    bool standalone=false;
};
// One input of --command: a value holds its slider there, or latches it.
struct CommandedInput { QString key,limit; std::optional<double> value; bool latch=false; };

struct Options {
    bool render=false; // --out: render the screen and end
    std::optional<QString> endpoint,settings,clientName;
    int baud=0; // 0: auto
    // Through an agent, as an observer.
    bool agentLink=false,takeLease=false;
    QString agentAddress,agentToken;
    std::optional<QString> agentDevice;
    // Screenshots.
    QString screen,expected,out,liveEdit;
    ScreenKind kind;
    int settle=0;
    QString plot,rate,image,action;
    int window=0;
    std::optional<QString> select;
    bool panel=false;
    std::vector<CommandedInput> commanded;
    std::optional<QString> tune,identifyResponse;
    QString tuneSet,signal,tuneRuns;
    bool identify=false;

    bool linked() const {return endpoint.has_value() || (agentLink && !kind.lobby);}
    bool vdev() const {return endpoint && endpoint->startsWith("tcp://");}
    // A command with a value arms the device.
    bool armsForCommand() const;
    // tune-running and tune-disarm start one run more than --tune-runs.
    bool extraRun() const {return screen=="tune-running" || screen=="tune-disarm";}
    QStringList runValues() const;
};
// The options of `app`, or the message of what is refused (empty for a bad --expect-state).
// --help and an unknown option end the program here.
std::expected<Options,QString> readOptions(const QCoreApplication &app,bool render);
} // namespace drivelink::gui
