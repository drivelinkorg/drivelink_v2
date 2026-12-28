// The signal generator (testgen).
#include "commands.hpp"
#include "interrupt.hpp"
#include "drivelink/protocol/defs.hpp"
#include "drivelink/protocol/gen/registry.hpp"
#include <algorithm>
#include <thread>
namespace cli
{
namespace
{
// LOOP REF WAVE OFFSET AMPLITUDE F0 F1 DURATION_MS REPEAT, the last nine arguments, from `first` on.
TestgenConfig parseConfig(const Invocation &in, size_t first)
{
    const auto &args = in.args;
    if (args.size() != first + 9) { usage("testgen expects LOOP REF WAVE OFFSET AMPLITUDE F0 F1 DURATION_MS REPEAT"); }
    TestgenConfig c;
    c.loop = static_cast<uint8_t>(in.id(first, 254)); c.target = parseRef(args[first+1]);
    c.waveform = parseTestgenWaveform(args[first+2]);
    const auto scalar=ValueType::F32; // f32; parseValue rejects nonfinite/overflow/trailing data
    c.offset = protocol::defs::f32FromBits(parseValue(scalar, args[first+3]));
    c.amplitude = protocol::defs::f32FromBits(parseValue(scalar, args[first+4]));
    c.frequency_start = protocol::defs::f32FromBits(parseValue(scalar, args[first+5]));
    c.frequency_end = protocol::defs::f32FromBits(parseValue(scalar, args[first+6]));
    c.duration_ms = in.id(first+7, UINT32_MAX); c.repeat = in.id(first+8, UINT32_MAX);
    return c;
}

// Some controllers must acknowledge their parameters before a test starts: their
// type has a readiness action to ask.
class Readiness
{
public:
    Readiness(Client &client, const Ref &target) : m_client(client), m_generation(client.session().generation())
    {
        const auto descriptors = client.items(target.type);
        const auto action = std::ranges::find_if(descriptors, isTestgenReadinessAction);
        if (action != descriptors.end()) { m_action = Ref{target.type, target.instance, action->id}; }
    }
    // Returns once the controller is ready, calling `keepalive` before each time it asks.
    void wait(const std::function<void()> &keepalive) const
    {
        if (!m_action) { return; }
        const auto deadline = std::chrono::steady_clock::now() + kTestgenParamsWait;
        for (;;) {
            checkCancelled();
            keepalive();
            bool ready = false;
            try {
                ready = m_client.testgenParamsReady(*m_action);
            } catch (const Error &) {
                checkCancelled();
                throw;
            }
            checkCancelled();
            if (ready) { return; }
            if (std::chrono::steady_clock::now() >= deadline) {
                throw Error(ErrorKind::Timeout, "the controller did not acknowledge its parameters");
            }
            std::this_thread::sleep_for(kTestgenParamsPoll);
        }
    }

private:
    void checkCancelled() const
    {
        if (interrupted || m_client.session().generation() != m_generation) {
            throw Error(ErrorKind::Cancelled, "testgen start cancelled while waiting for parameters");
        }
    }
    Client &m_client;
    uint64_t m_generation;
    std::optional<Ref> m_action;
};

Json start(const Invocation &in)
{
    const auto config = parseConfig(in, 1);
    InterruptScope interrupt_scope;
    Readiness(in.client, config.target).wait([] {});
    return toJson(in.client.testgenStart(config));
}

// The test's STATUS, or nothing while the device is too busy to tell: at most
// five times in a row, which `busy_polls` counts.
std::optional<TestgenStatus> pollStatus(Client &client, uint8_t loop, unsigned &busy_polls)
{
    try {
        auto status = client.testgenStatus(loop);
        busy_polls = 0;
        return status;
    } catch (const Error &e) {
        if (e.kind == ErrorKind::Rejected &&
            e.result == static_cast<uint8_t>(protocol::defs::Result::Busy) &&
            e.detail == static_cast<uint8_t>(protocol::defs::Detail::StagingBusy) &&
            ++busy_polls <= 5) {
            return std::nullopt;
        }
        throw;
    }
}
// Starts the test and feeds the watchdog until it is done, interrupted or past `timeout`.
std::optional<TestgenStatus> runTest(Client &client, const TestgenConfig &config, std::chrono::milliseconds period,
                                     std::chrono::milliseconds timeout, const std::function<void()> &feed)
{
    const auto started = client.testgenStart(config);
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    auto next = std::chrono::steady_clock::now();
    std::optional<TestgenStatus> status;
    unsigned busy_polls = 0;
    while (!interrupted) {
        feed();
        if (const auto polled = pollStatus(client, config.loop, busy_polls)) {
            status = polled;
            if (status->run != started.run) { throw Error(ErrorKind::Protocol, "testgen run changed"); }
            if (status->state == TestgenState::Done) { break; }
        }
        if (std::chrono::steady_clock::now() >= deadline) { throw Error(ErrorKind::Timeout, "testgen did not complete"); }
        next += period; std::this_thread::sleep_until(next);
    }
    return status;
}
Json runArmedTest(const Invocation &in)
{
    auto &client = in.client;
    const auto config = parseConfig(in, 4);
    InterruptScope interrupt_scope;
    const Readiness readiness(client, config.target);
    const auto group_id = static_cast<uint8_t>(in.id(1, 255));
    const auto period = in.id(2, 1000), timeout = in.id(3, 3600000);
    const auto limit = watchdogMs(client);
    if (!period || !timeout || period*2 >= limit) { usage("positive timeout/period required; period must be less than half watchdog_ms"); }
    const auto group = configuredGroup(client, group_id, GroupKind::Command, "command group is not configured");
    readiness.wait([] {});
    std::optional<TestgenStatus> status;
    runArmed(client, [&] {
        uint16_t counter = 0;
        const auto feed = [&] {
            if (!client.command(group_id, group.epoch, counter++)) { throw Error(ErrorKind::Connection, "keepalive queue full"); }
        };
        feed();
        readiness.wait(feed);
        status = runTest(client, config, std::chrono::milliseconds(period), std::chrono::milliseconds(timeout), feed);
    });
    return {{"status", toJson(status)}, {"interrupted", interrupted != 0}};
}
// A command whose one argument is the loop.
template <auto Call> Json onLoop(const Invocation &in)
{
    in.count(1);
    return toJson((in.client.*Call)(static_cast<uint8_t>(in.id(1, 254))));
}
Json wait(const Invocation &in)
{
    auto &client = in.client;
    if (in.args.size() < 2 || in.args.size() > 3) { usage("testgen-wait LOOP [TIMEOUT_MS]"); }
    const auto loop = static_cast<uint8_t>(in.id(1, 254));
    const auto timeout = in.args.size() == 3 ? in.id(2, 3600000) : 10000;
    auto current = client.testgenStatus(loop); const auto run = current.run;
    if (current.state == TestgenState::Idle) { usage("testgen is idle"); }
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout);
    const auto wanted = [&](const Event &event) {
        const auto *value = std::get_if<TestgenDone>(&event);
        return value && value->loop == loop && value->run == run;
    };
    Json done;
    while (current.state == TestgenState::Running) {
        const auto remaining = timeLeft(deadline);
        if (remaining.count() <= 0) { throw Error(ErrorKind::Timeout, "testgen did not complete"); }
        Frame frame;
        if (in.session.nextEvent(frame, std::min(remaining, std::chrono::milliseconds(500))) &&
            frame.type == protocol::defs::msg::kCoreEvent) {
            const auto event = client.event(frame);
            if (wanted(event)) { done = toJson(event); }
        }
        current = client.testgenStatus(loop);
        if (current.run != run) { throw Error(ErrorKind::Protocol, "testgen run changed"); }
    }
    if (done.is_null()) { done = lateEvent(in, wanted); }
    return {{"status", toJson(current)}, {"event", done}};
}

constexpr Command kCommands[] = {
    {"testgen-start", start},
    {"testgen-run", runArmedTest},
    {"testgen-stop", onLoop<&Client::testgenStop>},
    {"testgen-status", onLoop<&Client::testgenStatus>},
    {"testgen-wait", wait},
};
} // namespace
std::span<const Command> testgenCommands() { return kCommands; }
} // namespace cli
