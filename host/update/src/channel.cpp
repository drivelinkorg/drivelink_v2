#include "drivelink/update/channel.hpp"

#include "drivelink/update/error.hpp"
#include "files.hpp"
#include "json.hpp"

namespace drivelink::update {
namespace fs = std::filesystem;

std::string indexAddress(Channel channel)
{
    return std::string("https://drivelinkorg.github.io/drivelink_v2/channels/") + channelName(channel) + ".json";
}

ChannelStore::ChannelStore(fs::path folder, Keys keys, HttpOptions http)
    : m_folder(std::move(folder)), m_keys(std::move(keys)), m_http(http)
{
}

fs::path ChannelStore::pathOf(Channel channel) const
{
    return m_folder / (std::string(channelName(channel)) + ".json");
}

// What is remembered and the index lie in one file, so that they always fit. A damaged one counts as none: whoever
// can damage the user's files doesn't need an old index. One that can't be read now is an error, because
// accept() would write over what it holds.
ChannelStore::Saved ChannelStore::load(Channel channel) const
{
    const auto text = readText(pathOf(channel), 4 * kMaxIndexBytes);
    const auto json = text ? parseJson(*text) : std::nullopt;
    if (!json || !json->is_object()) {
        return {};
    }
    const auto sequence = json->find("sequence");
    const auto spare = json->find("spare_seen");
    const auto file = json->find("index");
    if (sequence == json->end() || !sequence->is_number_unsigned() || spare == json->end() || !spare->is_string() ||
        file == json->end() || !file->is_string()) {
        return {};
    }
    return {{sequence->get<uint64_t>(), spare->get<std::string>()}, file->get<std::string>()};
}

ReaderMemory ChannelStore::memory(Channel channel) const { return load(channel).memory; }

std::optional<Index> ChannelStore::last(Channel channel) const
{
    const auto saved = load(channel);
    if (saved.file.empty()) {
        return std::nullopt;
    }
    try {
        return readIndex(saved.file, channel, m_keys, saved.memory);
    } catch (const UpdateError &) {
        return std::nullopt;
    }
}

Index ChannelStore::accept(Channel channel, std::string_view file, const CancelCheck &cancelled) const
{
    makeFolder(m_folder);
    // Another program may be accepting a newer one right now.
    const FileLock lock(m_folder / (std::string(channelName(channel)) + ".lock"), cancelled);
    auto memory = load(channel).memory;
    auto index = readIndex(file, channel, m_keys, memory);
    memory.sequence = index.sequence;
    if (index.spare_key) {
        memory.spare_seen = index.key;
    }
    writeText(pathOf(channel), Json{{"sequence", memory.sequence}, {"spare_seen", memory.spare_seen}, {"index", file}}.dump());
    return index;
}

Index ChannelStore::refresh(Channel channel, const std::string &url, const CancelCheck &cancelled) const
{
    if (!m_keys.of(channel).any()) {
        throw UpdateError(Code::NoKey, std::string("this DriveLink has no key for the channel ") + channelName(channel));
    }
    std::string file;
    const HttpSink sink{[&file](uint64_t) { file.clear(); },
                        [&file](std::span<const uint8_t> bytes) { file.append(bytes.begin(), bytes.end()); }};
    httpGet({url, 0, kMaxIndexBytes}, sink, m_http, cancelled);
    return accept(channel, file, cancelled);
}
} // namespace drivelink::update
