#pragma once
// Which waiting request goes to a device next (docs/protocol/agent.md,
// "Requests to the device"): pure state, no I/O and no clocks. The server in
// agent.cpp drives it on the agent thread, one per device.
//
// A device queues few commands and refuses the next one, whoever sent it. So
// only `window` requests are at the device at a time; the others wait here,
// each client's in its own order, and the clients take turns.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <utility>
#include <vector>

namespace drivelink::agent
{
using ClientId = uint64_t;

template <class Item> class Pacer
{
  public:
    // The agent's own requests (it is no client): they go before every client's.
    static constexpr ClientId kAgent = 0;

    explicit Pacer(size_t window) : m_window(window) {}

    void push(ClientId owner, Item item)
    {
        auto lane = std::find_if(m_lanes.begin(), m_lanes.end(), [owner](const Lane &l) { return l.owner == owner; });
        if (lane == m_lanes.end())
        {
            lane = m_lanes.insert(owner == kAgent ? m_lanes.begin() : m_lanes.end(), Lane{owner, {}});
        }
        lane->items.push_back(std::move(item));
    }

    // The next request to send, which counts as at the device until done().
    // nullopt: nothing waits, or the window is full.
    std::optional<Item> next()
    {
        if (m_at_device >= m_window || m_lanes.empty()) { return std::nullopt; }
        auto lane = std::move(m_lanes.front());
        m_lanes.pop_front();
        std::optional<Item> item{std::move(lane.items.front())};
        lane.items.pop_front();
        if (!lane.items.empty())
        {
            // This client's turn is over; the agent keeps its place.
            m_lanes.insert(lane.owner == kAgent ? m_lanes.begin() : m_lanes.end(), std::move(lane));
        }
        ++m_at_device;
        return item;
    }

    // A request that next() returned is no longer at the device.
    void done() { if (m_at_device) { --m_at_device; } }

    // Takes out the waiting requests that match(owner, item), in order per client.
    template <class Match> std::vector<Item> withdraw(Match match)
    {
        std::vector<Item> out;
        for (auto &lane : m_lanes)
        {
            std::deque<Item> kept;
            for (auto &item : lane.items)
            {
                if (match(lane.owner, std::as_const(item))) { out.push_back(std::move(item)); }
                else { kept.push_back(std::move(item)); }
            }
            lane.items = std::move(kept);
        }
        std::erase_if(m_lanes, [](const Lane &l) { return l.items.empty(); });
        return out;
    }

    // The link opened or closed: nothing waits and nothing is at the device.
    void reset()
    {
        m_lanes.clear();
        m_at_device = 0;
    }

    size_t atDevice() const { return m_at_device; }

  private:
    struct Lane
    {
        ClientId owner;
        std::deque<Item> items; // never empty between calls
    };
    size_t m_window;
    size_t m_at_device = 0;
    std::deque<Lane> m_lanes; // the front one is next
};
} // namespace drivelink::agent
