#include "drivelink/update/channel.hpp"
#include "drivelink/update/error.hpp"

// What needs a network, in a file of its own: the helper for Ubuntu runs as administrator and links no HTTP code.
namespace drivelink::update {
std::string indexAddress(Channel channel)
{
    return std::string("https://drivelinkorg.github.io/drivelink_v2/channels/") + channelName(channel) + ".json";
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
