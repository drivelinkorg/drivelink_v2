// Which waiting request goes to a device next.
#include "pacer.hpp"
#include <doctest.h>
#include <string>

using namespace drivelink::agent;

namespace
{
using Requests = Pacer<std::string>;

// Sends all that may go now.
std::vector<std::string> take(Requests &pacer)
{
    std::vector<std::string> out;
    while (auto item = pacer.next()) { out.push_back(*item); }
    return out;
}
using List = std::vector<std::string>;
} // namespace

TEST_CASE("pacer: no more than the window is at the device")
{
    Requests pacer(2);
    CHECK_FALSE(pacer.next());
    for (const auto *item : {"a1", "a2", "a3", "a4"}) { pacer.push(1, item); }
    CHECK(take(pacer) == List{"a1", "a2"});
    CHECK(pacer.atDevice() == 2);
    pacer.done();
    CHECK(take(pacer) == List{"a3"}); // one answer frees one place
    pacer.done();
    pacer.done();
    CHECK(take(pacer) == List{"a4"});
    pacer.done();
    CHECK(pacer.atDevice() == 0);
    pacer.done(); // nothing at the device: no place is won
    pacer.push(1, "a5");
    CHECK(take(pacer) == List{"a5"});
    CHECK(pacer.atDevice() == 1);
}

TEST_CASE("pacer: clients take turns and each keeps its order")
{
    Requests pacer(1);
    List sent;
    for (const auto *item : {"a1", "a2", "a3", "a4"}) { pacer.push(1, item); }
    pacer.push(2, "b1");
    pacer.push(2, "b2");
    pacer.push(3, "c1");
    while (auto item = pacer.next())
    {
        sent.push_back(*item);
        pacer.done();
    }
    CHECK(sent == List{"a1", "b1", "c1", "a2", "b2", "a3", "a4"});
}

TEST_CASE("pacer: a client that comes late waits for one round, not for a flood")
{
    Requests pacer(1);
    for (int i = 0; i < 32; ++i) { pacer.push(1, "flood"); }
    CHECK(take(pacer) == List{"flood"});
    pacer.push(2, "info");
    pacer.done();
    CHECK(take(pacer) == List{"flood"});
    pacer.done();
    CHECK(take(pacer) == List{"info"});
}

TEST_CASE("pacer: the agent's own requests go first")
{
    Requests pacer(1);
    pacer.push(1, "a1");
    pacer.push(2, "b1");
    pacer.push(Requests::kAgent, "clear1");
    pacer.push(Requests::kAgent, "clear2");
    List sent;
    while (auto item = pacer.next())
    {
        sent.push_back(*item);
        pacer.done();
    }
    CHECK(sent == List{"clear1", "clear2", "a1", "b1"});
}

TEST_CASE("pacer: withdraw takes out only what waits and matches")
{
    Requests pacer(1);
    for (const auto *item : {"a1", "arm", "a2"}) { pacer.push(1, item); }
    pacer.push(2, "b1");
    CHECK(take(pacer) == List{"a1"});
    CHECK(pacer.withdraw([](ClientId, const std::string &item) { return item == "arm"; }) == List{"arm"});
    CHECK(pacer.withdraw([](ClientId owner, const std::string &) { return owner == 2; }) == List{"b1"});
    CHECK(pacer.withdraw([](ClientId owner, const std::string &) { return owner == 2; }).empty());
    CHECK(pacer.atDevice() == 1); // what was sent stays at the device
    pacer.done();
    CHECK(take(pacer) == List{"a2"});
}

TEST_CASE("pacer: reset forgets the waiting requests and those at the device")
{
    Requests pacer(1);
    pacer.push(1, "a1");
    pacer.push(1, "a2");
    CHECK(take(pacer) == List{"a1"});
    pacer.reset();
    CHECK(pacer.atDevice() == 0);
    CHECK_FALSE(pacer.next());
    pacer.push(1, "a3");
    CHECK(take(pacer) == List{"a3"});
}
