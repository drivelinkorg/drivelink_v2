// Subscription and command groups: their setup, the samples of one and the frames to the other.
#include "commands.hpp"
#include "interrupt.hpp"
#include <iostream>
#include <thread>
namespace cli
{
namespace
{
Json groups(const Invocation &in) { in.count(0); return toJson(in.client.groups()); }
std::vector<Ref> parseRefs(const Invocation &in, size_t first)
{
    std::vector<Ref> refs;
    for (size_t i = first; i < in.args.size(); ++i) { refs.push_back(parseRef(in.args[i])); }
    return refs;
}
Json subConfig(const Invocation &in)
{
    if (in.args.size() < 4) { usage("missing group configuration arguments"); }
    const auto group = static_cast<uint8_t>(in.id(1, 255));
    const auto loop = static_cast<uint8_t>(in.id(2, 254));
    const auto refs = parseRefs(in, 4);
    return toJson(in.client.subConfigure(group, loop, static_cast<uint16_t>(in.id(3, 65535)), refs));
}
Json cmdConfig(const Invocation &in)
{
    if (in.args.size() < 3) { usage("missing group configuration arguments"); }
    const auto group = static_cast<uint8_t>(in.id(1, 255));
    const auto loop = static_cast<uint8_t>(in.id(2, 254));
    return toJson(in.client.cmdConfigure(group, loop, parseRefs(in, 3)));
}
Json subEnable(const Invocation &in)
{
    in.count(2);
    if (in.args[2] != "true" && in.args[2] != "false") { usage("sub-enable expects true or false"); }
    return toJson(in.client.subEnable(static_cast<uint8_t>(in.id(1, 255)), in.args[2] == "true"));
}
template <bool IsCommand> Json clear(const Invocation &in)
{
    in.count(1); return toJson(in.client.groupClear(static_cast<uint8_t>(in.id(1, 255)), IsCommand));
}

// --- Samples of a subscription --------------------------------------------------

constexpr const char *kNotConfigured = "group is not configured";
Json samples(const Invocation &in, bool csv)
{
    if (in.args.size() < 2 || in.args.size() > 3) { usage("sub-stream GROUP [COUNT]"); }
    const auto group = configuredGroup(in.client, in.id(1, 255), GroupKind::Subscription, kNotConfigured);
    const auto descriptors = descriptorsOf(in.client, group.refs);
    const auto n = in.args.size() == 3 ? in.id(2, 1000000) : 1;
    if (csv) {
        printCsvHeader("timestamp_us,counter", group.refs);
    }
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    for (uint32_t i = 0; i < n;) {
        const Frame frame = nextFrame(in.session, deadline, "no subscription sample received");
        if (frame.type != group.channel) { continue; }
        auto sample = decodeSubscription(frame, group, descriptors);
        if (!sample) { continue; }
        if (csv) {
            std::cout << sample->timestamp_us << ',' << sample->counter;
            for (const auto &value : sample->typed_values) { std::cout << ',' << toJson(value); }
            std::cout << '\n';
        } else { emit(toJson(*sample), in.json); }
        ++i;
        deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    }
    return nullptr;
}
Json subStream(const Invocation &in) { return samples(in, false); }
Json subCsv(const Invocation &in)
{
    if (in.json) { usage("sub-csv writes CSV; omit --json"); }
    return samples(in, true);
}

// --- Frames to a command group --------------------------------------------------

constexpr const char *kSendUsage = "cmd-send GROUP COUNTER [VALUE...]";
struct Outgoing
{
    Group group;
    std::vector<uint32_t> values; // none: a keepalive
};
// The group of argument 1 and its values from argument `first` on.
Outgoing parseOutgoing(const Invocation &in, size_t first)
{
    Outgoing out{configuredGroup(in.client, in.id(1, 255), GroupKind::Command, kNotConfigured), {}};
    const auto descriptors = descriptorsOf(in.client, out.group.refs);
    if (in.args.size() != first && in.args.size() - first != descriptors.size()) { usage("command values must match the configured refs"); }
    for (size_t i = first; i < in.args.size(); ++i) {
        out.values.push_back(parseItemValue(in.client, out.group.refs[i - first], descriptors[i - first], in.args[i]));
    }
    return out;
}
void send(Client &client, const Outgoing &out, uint32_t counter)
{
    if (!client.command(out.group.id, out.group.epoch, static_cast<uint16_t>(counter), out.values)) {
        throw Error(ErrorKind::Connection, "command stream queue full");
    }
}
Json cmdSend(const Invocation &in)
{
    if (in.args.size() < 3) { usage(kSendUsage); }
    const auto out = parseOutgoing(in, 3);
    send(in.client, out, in.id(2, 65535));
    // An ordered read drains the frame before this short-lived session
    // closes. The command stream itself has no acknowledgement.
    in.client.info(); return {{"sent", true}, {"epoch", out.group.epoch}};
}
// A frame every PERIOD_MS, COUNT times; with `arm` between ARM and DISARM.
Json repeat(const Invocation &in, bool arm)
{
    const auto out = parseOutgoing(in, 4);
    InterruptScope interrupt_scope;
    const auto period = in.id(2, 1000), n = in.id(3, 1000000);
    const auto limit = watchdogMs(in.client);
    if (!period || !n || period * 2 >= limit) { usage("period must be less than half watchdog_ms, and count must be positive"); }
    uint32_t sent = 0;
    const auto stream = [&] {
        auto next = std::chrono::steady_clock::now();
        while (sent < n && !interrupted) {
            send(in.client, out, sent);
            ++sent;
            next += std::chrono::milliseconds(period); std::this_thread::sleep_until(next);
        }
    };
    if (arm) { runArmed(in.client, stream); }
    else { stream(); in.client.info(); }
    return {{"sent", sent}, {"interrupted", interrupted != 0}};
}
Json cmdRun(const Invocation &in)
{
    if (in.args.size() < 4) { usage(kSendUsage); }
    return repeat(in, true);
}
Json keepalive(const Invocation &in)
{
    if (in.args.size() != 4) { usage(kSendUsage); }
    return repeat(in, false);
}

constexpr Command kCommands[] = {
    {"groups", groups},
    {"sub-config", subConfig},
    {"cmd-config", cmdConfig},
    {"sub-enable", subEnable},
    {"sub-clear", clear<false>},
    {"cmd-clear", clear<true>},
    {"sub-stream", subStream},
    {"sub-csv", subCsv},
    {"cmd-send", cmdSend},
    {"cmd-run", cmdRun},
    {"keepalive", keepalive},
};
} // namespace
std::span<const Command> groupCommands() { return kCommands; }
} // namespace cli
