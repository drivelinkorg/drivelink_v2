#pragma once
#include "drivelink/update/record.hpp"
#include <array>
#include <chrono>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The signed list of a channel's versions (packaging/channels/README.md).
namespace drivelink::update {
using PublicKey = std::array<uint8_t, 32>;

struct ChannelKeys
{
    std::optional<PublicKey> current, spare;
    bool any() const { return current || spare; } // a channel without a key isn't offered
};
struct Keys
{
    ChannelKeys release, main;
    const ChannelKeys &of(Channel channel) const; // none for Dev
};
Keys parseKeys(std::string_view json); // a keys.json; throws std::logic_error for a wrong one
const Keys &builtInKeys();             // packaging/channels/keys.json of this build
std::string keyId(const PublicKey &key); // as an index names it

// What a reader remembers of a channel.
struct ReaderMemory
{
    uint64_t sequence = 0;  // of the last index it accepted
    std::string spare_seen; // the ID of a spare key it has seen in use
};

struct Download
{
    std::string name, url;
    uint32_t size = 0;
    protocol::Sha256Digest sha256{};
};
struct IndexPackage
{
    std::string name;
    std::optional<PackageRecord> record; // none when it needs a newer DriveLink
    std::vector<Download> downloads;
};
struct IndexVersion
{
    std::string version, commit, published, changelog;
    std::optional<std::string> withdrawn; // the reason; a withdrawn version isn't offered
    std::vector<IndexPackage> packages;
    std::vector<Download> ros; // the ROS packages of every Ubuntu release; empty in a list of schema 1.0
    const IndexPackage *package(std::string_view name) const; // or nullptr
};
struct Index
{
    Channel channel = Channel::Dev;
    uint64_t sequence = 0;
    std::string published;
    std::vector<IndexVersion> versions; // newest first
    std::string key;                    // the ID of the key that signed it
    bool spare_key = false;             // it is the channel's spare key: remember it

    const IndexVersion *version(std::string_view name) const; // or nullptr
    std::chrono::sys_seconds publishedAt() const;
};

inline constexpr size_t kMaxIndexBytes = size_t{8} * 1024 * 1024;

// Checks the bytes of an index file in the order of the README, and reads it. Throws UpdateError with
// one of the first ten codes. Nothing in the list is looked at before its signature is right.
Index readIndex(std::string_view file, Channel channel, const Keys &keys, const ReaderMemory &memory = {});
} // namespace drivelink::update
