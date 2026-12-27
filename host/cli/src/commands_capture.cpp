// The capture: its setup, its trigger and the recorded samples.
#include "commands.hpp"
#include "drivelink/protocol/gen/registry.hpp"
#include <algorithm>
#include <iostream>
namespace cli
{
namespace
{
// TRIGGER with its arguments, from argument `next` on, which moves past them.
CaptureTrigger parseTrigger(const Invocation &in, size_t &next)
{
    const auto &args = in.args;
    CaptureTrigger trigger;
    trigger.kind = parseCaptureTrigger(args[next++]);
    if (trigger.kind == 2 || trigger.kind == 3)
    {
        if (args.size() < next + (trigger.kind == 3 ? 4U : 2U)) { usage("missing trigger arguments"); }
        trigger.ref = parseRef(args[next++]);
        if (trigger.kind == 3)
        {
            const auto &edge = args[next++];
            if (edge != "rising" && edge != "falling") { usage("edge must be rising or falling"); }
            trigger.edge = edge == "falling" ? 1 : 0;
            const auto d = in.client.item(trigger.ref);
            trigger.value = parseItemValue(in.client, trigger.ref, d, args[next++]);
        }
    }
    return trigger;
}
Json config(const Invocation &in)
{
    const auto &args = in.args;
    if (args.size() < 7) { usage("capture-config LOOP DIVIDER SAMPLES PRE_TRIGGER TRIGGER REF..."); }
    const auto loop = static_cast<uint8_t>(in.id(1, 254));
    const auto divider = static_cast<uint16_t>(in.id(2, 65535));
    const auto samples = in.id(3, UINT32_MAX), pre = in.id(4, UINT32_MAX);
    size_t next = 5;
    const auto trigger = parseTrigger(in, next);
    std::vector<Ref> refs;
    for (; next < args.size(); ++next) { refs.push_back(parseRef(args[next])); }
    if (refs.empty()) { usage("capture-config needs at least one REF"); }
    return toJson(in.client.captureConfig(loop, divider, samples, pre, trigger, refs));
}
Json arm(const Invocation &in) { in.count(0); return toJson(in.client.captureArm()); }
Json trigger(const Invocation &in) { in.count(0); return toJson(in.client.captureTrigger()); }
Json abort(const Invocation &in) { in.count(0); return toJson(in.client.captureAbort()); }
Json status(const Invocation &in) { in.count(0); return toJson(in.client.captureStatus()); }

Json wait(const Invocation &in)
{
    auto &client = in.client;
    if (in.args.size() > 2) { usage("capture-wait [TIMEOUT_MS]"); }
    const auto timeout = std::chrono::milliseconds(in.args.size() == 2 ? in.id(1, 3600000) : 10000);
    // Events queue from connect, so one after this STATUS is never missed.
    auto current = client.captureStatus();
    Json event = nullptr;
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    auto next_poll = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
    while (current.state != CaptureState::Done)
    {
        if (current.state == CaptureState::Idle) { usage("capture is idle"); }
        const auto remaining = timeLeft(deadline);
        if (remaining.count() <= 0) { throw Error(ErrorKind::Timeout, "capture did not complete"); }
        // Re-read STATUS on the event, or every 500 ms so a lost event never
        // stalls the wait; other stream frames (status at 10 Hz) are skipped.
        Frame frame;
        const auto slice = std::max(std::chrono::milliseconds(1), std::min(remaining, timeLeft(next_poll)));
        const bool got = in.session.nextEvent(frame, slice);
        if (got && frame.type == protocol::defs::msg::kCoreEvent) { event = toJson(client.event(frame)); }
        else if (std::chrono::steady_clock::now() < next_poll) { continue; }
        current = client.captureStatus();
        next_poll = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
    }
    // STATUS can report done just before the device sends the event.
    const auto grace = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
    while (event.is_null())
    {
        const auto left = timeLeft(grace);
        Frame frame;
        if (left.count() <= 0 || !in.session.nextEvent(frame, left)) { break; }
        if (frame.type == protocol::defs::msg::kCoreEvent) { event = toJson(client.event(frame)); }
    }
    return {{"event", event}, {"status", toJson(current)}};
}

// The samples with their time from the trigger and their typed values.
Json rowsJson(const CaptureData &data, const std::vector<ItemDescriptor> &descriptors)
{
    const auto trigger_index = static_cast<int64_t>(data.status.trigger_index.value_or(0));
    const auto period = static_cast<int64_t>(data.status.sample_period_us);
    Json rows = Json::array();
    for (size_t i = 0; i < data.data.size(); ++i)
    {
        Json typed = Json::array();
        for (size_t k = 0; k < descriptors.size(); ++k)
        {
            typed.push_back(valueJson(descriptors[k].value_type, data.data[i][k]));
        }
        rows.push_back({{"index", i}, {"time_us", (static_cast<int64_t>(i) - trigger_index) * period},
                        {"typed_values", typed}});
    }
    return rows;
}
Json read(const Invocation &in)
{
    if (in.args.size() > 2 || (in.args.size() == 2 && in.args[1] != "--csv")) { usage("capture-read [--csv]"); }
    in.client.info(); // learn the payload limit for paging
    auto data = in.client.captureData();
    const Json rows = rowsJson(data, descriptorsOf(in.client, data.status.refs));
    if (in.args.size() == 2)
    {
        printCsvHeader("index,time_us", data.status.refs);
        for (const auto &row : rows)
        {
            std::cout << row["index"] << ',' << row["time_us"];
            for (const auto &value : row["typed_values"]) { std::cout << ',' << value; }
            std::cout << '\n';
        }
        return nullptr;
    }
    auto output=toJson(data);output["rows"] = rows;
    return output;
}

constexpr Command kCommands[] = {
    {"capture-config", config},
    {"capture-arm", arm},
    {"capture-trigger", trigger},
    {"capture-abort", abort},
    {"capture-status", status},
    {"capture-wait", wait},
    {"capture-read", read},
};
} // namespace
std::span<const Command> captureCommands() { return kCommands; }
} // namespace cli
