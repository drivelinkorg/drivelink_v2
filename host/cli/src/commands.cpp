#include "commands.hpp"
#include <algorithm>
#include <array>
#include <iostream>
namespace cli
{
// Planted for the gate of static_analysis Q7a: above the complexity limit. The next commit removes it.
[[maybe_unused]] static int planted(int n)
{
    int sum = 0;
    if (n > 0) {
        if (n > 1) {
            if (n > 2) {
                if (n > 3) {
                    if (n > 4) {
                        if (n > 5) {
                            if (n > 6) {
                                if (n > 7) {
                                    if (n > 8) {
                                        if (n > 9) {
                                            if (n > 10) {
                                                if (n > 11) {
                                                    if (n > 12) {
                                                        ++sum;
                                                    }
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }
    return sum;
}
void Invocation::count(size_t n) const
{
    if (args.size() != n + 1)
    {
        usage("wrong argument count for " + args[0]);
    }
}
uint32_t Invocation::id(size_t i, uint32_t max) const
{
    if (i >= args.size())
    {
        usage("missing argument");
    }
    return parseUnsigned(args[i], max);
}

Json runCommand(const Invocation &in)
{
    for (const auto commands : {deviceCommands(), itemCommands(), groupCommands(), testgenCommands(), captureCommands(),
                                updateCommands()})
    {
        const auto command = std::ranges::find(commands, in.args[0], &Command::name);
        if (command != commands.end()) { return command->run(in); }
    }
    usage("unknown command: " + in.args[0]);
}

uint32_t parseItemValue(Client &client, const Ref &ref, const ItemDescriptor &descriptor, const std::string &text)
{
    const auto enums = descriptor.value_type == ValueType::Enum ? client.enums(ref.type, ref.item) : std::vector<EnumEntry>{};
    return parseValue(descriptor, text, enums);
}
std::vector<ItemDescriptor> descriptorsOf(Client &client, std::span<const Ref> refs)
{
    std::vector<ItemDescriptor> descriptors;
    for (const auto &ref : refs) { descriptors.push_back(client.item(ref)); }
    return descriptors;
}
Group configuredGroup(Client &client, uint32_t id, GroupKind kind, const char *missing)
{
    const auto listing = client.groups();
    const auto group = std::ranges::find_if(listing.groups, [&](const Group &g) { return g.id == id && g.kind == kind; });
    if (group == listing.groups.end() || !group->configured) { usage(missing); }
    return *group;
}
uint32_t watchdogMs(Client &client)
{
    const Ref watchdog{0, 0, 4};
    return client.get({&watchdog, 1}).values[0];
}
void runArmed(Client &client, const std::function<void()> &job)
{
    try
    {
        client.arm();
        job();
        client.disarm();
    }
    catch (...)
    {
        // NOLINTNEXTLINE(bugprone-empty-catch): the first error is rethrown, not that of the DISARM
        try { client.disarm(); } catch (...) {}
        throw;
    }
}
std::chrono::milliseconds timeLeft(std::chrono::steady_clock::time_point deadline)
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now());
}
Frame nextFrame(Session &session, std::chrono::steady_clock::time_point deadline, const char *what)
{
    Frame frame;
    const auto remaining = timeLeft(deadline);
    if (remaining.count() <= 0 || !session.nextEvent(frame, remaining)) { throw Error(ErrorKind::Timeout, what); }
    return frame;
}
void printCsvHeader(const char *columns, std::span<const Ref> refs)
{
    std::cout << columns;
    for (const auto &ref : refs) {
        std::cout << ',' << unsigned(ref.type) << ':' << unsigned(ref.instance) << ':' << unsigned(ref.item);
    }
    std::cout << '\n';
}
} // namespace cli
