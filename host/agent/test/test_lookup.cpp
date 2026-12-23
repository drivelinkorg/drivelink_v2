#include "doctest.h"
#include "lookup.hpp"

using namespace drivelink::agent;
using Result = DeviceLookup::Result;

namespace
{
const drivelink::protocol::DeviceId kFirst{0x02, 0x44, 0x4c, 0, 0, 1}, kSecond{0x02, 0x44, 0x4c, 0, 0, 2};
constexpr const char *kFirstText = "02444c000001";
} // namespace

TEST_CASE("lookup: an alias names its entry, online or not")
{
    const std::vector<DeviceEntry> devices{{"base", kFirst, true}, {"arm", kFirst, false}, {"new", {}, false}};
    CHECK(lookupDevice(devices, "base").index == 0);
    const auto arm = lookupDevice(devices, "arm"); // its ID is online elsewhere: the alias still wins
    CHECK(arm.result == Result::Found);
    CHECK(arm.index == 1);
    CHECK(lookupDevice(devices, "new").result == Result::Found);
    CHECK(lookupDevice(devices, "other").result == Result::Unknown);
    CHECK(lookupDevice({}, "base").result == Result::Unknown);
}

TEST_CASE("lookup: an ID finds the online port after a move (issue 126, finding 3)")
{
    const std::vector<DeviceEntry> moved{{"old", kFirst, false}, {"new", kFirst, true}, {"arm", kSecond, true}};
    const auto found = lookupDevice(moved, kFirstText);
    CHECK(found.result == Result::Found);
    CHECK(found.index == 1);
}

TEST_CASE("lookup: an ID with no online port finds the first offline one")
{
    const std::vector<DeviceEntry> devices{{"arm", kSecond, true}, {"old", kFirst, false}, {"older", kFirst, false}};
    const auto found = lookupDevice(devices, kFirstText);
    CHECK(found.result == Result::Found);
    CHECK(found.index == 1);
}

TEST_CASE("lookup: an ID online on two ports is ambiguous")
{
    const std::vector<DeviceEntry> devices{{"a", kFirst, true}, {"b", kFirst, false}, {"c", kFirst, true}};
    const auto found = lookupDevice(devices, kFirstText);
    CHECK(found.result == Result::Ambiguous);
    CHECK(found.matches == std::vector<size_t>{0, 2});
}

TEST_CASE("lookup: an unknown ID, and entries whose ID was never read")
{
    const std::vector<DeviceEntry> devices{{"new", {}, false}, {"arm", kSecond, true}};
    CHECK(lookupDevice(devices, kFirstText).result == Result::Unknown);
    CHECK(lookupDevice(devices, "00").result == Result::Unknown);
    CHECK(lookupDevice(devices, "").result == Result::Unknown);
}
