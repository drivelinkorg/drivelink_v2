#pragma once
#include <chrono>
#include <cstdint>
#include <functional>
#include <span>
#include <string>

namespace drivelink::update {
// Asked at least about once a second; true stops the operation with UpdateError(Cancelled).
using CancelCheck = std::function<bool()>;

struct HttpOptions
{
    std::chrono::milliseconds connect{15000}; // until the connection stands
    std::chrono::milliseconds stall{30000};   // without a single byte
    // Plain http to 127.0.0.1 and ::1, for a test's server. No shipped program sets it (distribution/D-51).
    bool plain_http_to_this_pc = false;
};

struct HttpGet
{
    std::string url;
    uint64_t offset = 0;    // ask for the rest of a file from here on
    uint64_t max_bytes = 0; // of the whole file; one more is an error
};
struct HttpSink
{
    // Before the first byte: where in the file the data begins. 0 when the server sends the whole file,
    // although a part was asked for.
    std::function<void(uint64_t offset)> start;
    std::function<void(std::span<const uint8_t> bytes)> data;
};

// Gets a file over HTTPS with the system's proxy, following up to five redirects that stay on HTTPS. It sends no
// cookie, name or version: every DriveLink looks the same to the server. Blocks; call it from a thread of
// its own. Throws UpdateError: Address, Network, Server, TooLarge or Cancelled, and what the sink throws.
void httpGet(const HttpGet &get, const HttpSink &sink, const HttpOptions &options = {}, const CancelCheck &cancelled = {});
} // namespace drivelink::update
