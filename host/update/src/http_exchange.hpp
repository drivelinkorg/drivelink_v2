#pragma once
#include "drivelink/update/http.hpp"
#include "url.hpp"
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>

namespace drivelink::update {
inline constexpr char kUserAgent[] = "DriveLink"; // the same for every version

struct HttpResponse
{
    int status = 0;
    std::string location, content_range;
    std::optional<uint64_t> content_length;
};
struct HttpHandler
{
    std::function<bool(const HttpResponse &)> head; // false: the body isn't wanted
    std::function<void(std::span<const uint8_t>)> data;
    const CancelCheck &cancelled;
    bool stop() const { return cancelled && cancelled(); }
};
// One GET without following a redirect: WinHTTP (http_winhttp.cpp) or libcurl (http_curl.cpp).
// Throws UpdateError(Network) or UpdateError(Cancelled), and what the handler throws.
void httpExchange(const Url &url, uint64_t offset, const HttpOptions &options, const HttpHandler &handler);

std::optional<uint64_t> parseLength(std::string_view text);
} // namespace drivelink::update
