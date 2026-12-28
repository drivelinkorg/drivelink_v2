#pragma once
#include "output.hpp"
#include <chrono>
#include <functional>
#include <span>
#include <string_view>
namespace cli
{
// One command that runs in a session with a device.
struct Invocation
{
    Client &client;
    Session &session;
    const std::vector<std::string> &args; // the command's name, then its arguments
    bool json;
    const std::string &endpoint, &device; // the global options, for a command line it prints

    // Refuses any other number of arguments than `n`.
    void count(size_t n) const;
    // Argument `i` as a number of at most `max`.
    uint32_t id(size_t i, uint32_t max) const;
};
struct Command
{
    std::string_view name;
    // Returns the result to print, or null when it printed its output itself.
    Json (*run)(const Invocation &in);
};
// The commands by topic, each from the source file of its name.
std::span<const Command> deviceCommands();
std::span<const Command> itemCommands();
std::span<const Command> groupCommands();
std::span<const Command> testgenCommands();
std::span<const Command> captureCommands();
std::span<const Command> updateCommands();

// A command without arguments that shows what one call of the client returns.
template <auto Call> Json show(const Invocation &in)
{
    in.count(0);
    return toJson((in.client.*Call)());
}

// Runs the command that `in.args` names.
Json runCommand(const Invocation &in);
// `ota-upload`, which opens its own sessions.
Json upload(const std::vector<std::string> &args, const std::string &endpoint, const SessionOptions &options);

// What several topics use.

// A value for `ref` as the user wrote it; an enum by its name.
uint32_t parseItemValue(Client &client, const Ref &ref, const ItemDescriptor &descriptor, const std::string &text);
std::vector<ItemDescriptor> descriptorsOf(Client &client, std::span<const Ref> refs);
// The configured group; a usage error saying `missing` when there is none.
Group configuredGroup(Client &client, uint32_t id, GroupKind kind, const char *missing);
uint32_t watchdogMs(Client &client);
// ARMs, runs `job` and DISARMs, also when `job` or the ARM fails: an ARM may
// apply even if its reply is lost.
void runArmed(Client &client, const std::function<void()> &job);
// The time left until `deadline`, negative after it.
std::chrono::milliseconds timeLeft(std::chrono::steady_clock::time_point deadline);
// The session's next frame, waiting until `deadline`; a Timeout error saying `what` when none comes.
Frame nextFrame(Session &session, std::chrono::steady_clock::time_point deadline, const char *what);
// STATUS can report an end just before the device sends its event. Reads core
// events for up to 500 ms more until `wanted` takes one; null when none came.
Json lateEvent(const Invocation &in, const std::function<bool(const Event &)> &wanted);
// The CSV header: `columns`, then one TYPE:INSTANCE:ITEM column per ref.
void printCsvHeader(const char *columns, std::span<const Ref> refs);
} // namespace cli
