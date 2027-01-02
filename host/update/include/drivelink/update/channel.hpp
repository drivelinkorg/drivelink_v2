#pragma once
#include "drivelink/update/http.hpp"
#include "drivelink/update/index.hpp"
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

// The index of a channel: the newest one from the website, and the last good one for use without a network.
namespace drivelink::update {
std::string indexAddress(Channel channel); // on DriveLink's website

// Where lists and files come from.
struct Source
{
    Keys keys = builtInKeys();
    HttpOptions http{};
    std::function<std::string(Channel)> address = indexAddress;
    // Where a file is instead of at its address in the index, for a test's server without a certificate. No shipped
    // program sets it. The file's size and SHA-256 are checked all the same.
    std::function<std::string(const std::string &url)> moved{};
    // The command that stands for DriveLink's helper on Ubuntu, for a test. No shipped program sets it.
    std::vector<std::string> helper{};
    // Ubuntu: this program asks for the administrator's password in its terminal, if it has one. Otherwise the desktop does.
    bool terminal = false;

    Download at(Download download) const
    {
        download.url = moved ? moved(download.url) : download.url;
        return download;
    }
};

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
    // The bytes of the last index that was accepted, for another reader. Empty when there is none.
    std::string file(Channel channel) const { return load(channel).file; }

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
