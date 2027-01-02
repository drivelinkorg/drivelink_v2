#pragma once
#include "drivelink/update/record.hpp"
#include "json.hpp"
#include <algorithm>

namespace drivelink::update {
// A record after the checks of packaging/channels/README.md, "What makes a record right".
struct ReadRecord
{
    std::optional<PackageRecord> record; // none when it needs a newer DriveLink, or has problems
    std::vector<std::string> problems;
};
ReadRecord readRecord(const Json &json);

uint8_t byteOf(const Json &number);
protocol::Sha256Digest digestOf(const Json &hex);
// The first item whose `member` is `value`, or nullptr.
template <typename Item, typename Value, typename Member>
const Item *findBy(const std::vector<Item> &items, const Value &value, Member member)
{
    const auto found = std::ranges::find(items, value, member);
    return found == items.end() ? nullptr : &*found;
}
std::string joined(const std::vector<std::string> &lines);
} // namespace drivelink::update
