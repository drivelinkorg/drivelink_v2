#pragma once
#include "drivelink/update/http.hpp"
#include "drivelink/update/index.hpp"
#include <filesystem>
#include <optional>
#include <string>

// The index of a channel: the newest one from the website, and the last good one for use without a network.
namespace drivelink::update {
std::string indexAddress(Channel channel); // on DriveLink's website

class ChannelStore
{
  public:
    // `folder` is userFolders().state.
    explicit ChannelStore(std::filesystem::path folder, Keys keys = builtInKeys(), HttpOptions http = {});

    // The last index that was accepted, checked again. Nothing when there is none, or when this build has other
    // keys. Throws UpdateError(Storage) when its file can't be read, as the others do.
    std::optional<Index> last(Channel channel) const;
    // Downloads the index, checks it against what is remembered and keeps it. A refused index changes
    // nothing. Throws UpdateError; for a channel without a key NoKey, before any download.
    Index refresh(Channel channel, const std::string &url, const CancelCheck &cancelled = {}) const;
    Index refresh(Channel channel, const CancelCheck &cancelled = {}) const { return refresh(channel, indexAddress(channel), cancelled); }
    // The same with the bytes of an index that came another way.
    Index accept(Channel channel, std::string_view file, const CancelCheck &cancelled = {}) const;
    ReaderMemory memory(Channel channel) const;

  private:
    struct Saved
    {
        ReaderMemory memory;
        std::string file;
    };
    Saved load(Channel channel) const;
    std::filesystem::path pathOf(Channel channel) const;

    std::filesystem::path m_folder;
    Keys m_keys;
    HttpOptions m_http;
};
} // namespace drivelink::update
