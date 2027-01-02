// Linux: Ubuntu's libcurl. It takes the proxy from the environment (https_proxy, no_proxy).
#include <curl/curl.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <exception>
#include <memory>

#include "drivelink/update/error.hpp"
#include "http_exchange.hpp"

namespace drivelink::update {
namespace {

// What one transfer keeps. libcurl is C: nothing may be thrown through it, so an exception waits here.
struct Transfer
{
    CURL *curl;
    const HttpHandler &handler;
    HttpResponse response{};
    std::exception_ptr error{};
    bool head_done = false;
    bool stopped = false; // the body isn't wanted
    bool cancelled = false;
    bool stalled = false;
    std::chrono::steady_clock::time_point deadline{}; // for the next byte
    std::chrono::milliseconds stall{0};

    template <typename Work> bool guarded(Work &&work)
    {
        try {
            return work();
        } catch (...) {
            error = std::current_exception();
            return false;
        }
    }
    void received() { deadline = std::chrono::steady_clock::now() + stall; }
    bool head()
    {
        if (!head_done) {
            head_done = true;
            long status = 0;
            curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
            response.status = static_cast<int>(status);
            stopped = !handler.head(response);
        }
        return !stopped;
    }
};

std::string_view trimmed(std::string_view text)
{
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front())) != 0) {
        text.remove_prefix(1);
    }
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())) != 0) {
        text.remove_suffix(1);
    }
    return text;
}

bool isHeader(std::string_view line, std::string_view name)
{
    return line.size() > name.size() && line[name.size()] == ':' &&
           std::ranges::equal(line.substr(0, name.size()), name, [](char a, char b) {
               return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
           });
}

size_t onHeader(char *bytes, size_t size, size_t count, void *context)
{
    auto &transfer = *static_cast<Transfer *>(context);
    const std::string_view line(bytes, size * count);
    transfer.received();
    const bool good = transfer.guarded([&transfer, line] {
        auto &response = transfer.response;
        const auto value = [line] { return trimmed(line.substr(line.find(':') + 1)); };
        if (line.starts_with("HTTP/")) {
            response = {}; // an interim answer came before this one
        } else if (isHeader(line, "location")) {
            response.location = value();
        } else if (isHeader(line, "content-range")) {
            response.content_range = value();
        } else if (isHeader(line, "content-length")) {
            response.content_length = parseLength(value());
        }
        return true;
    });
    return good ? size * count : 0;
}

size_t onBody(char *bytes, size_t size, size_t count, void *context)
{
    auto &transfer = *static_cast<Transfer *>(context);
    transfer.received();
    const bool good = transfer.guarded([&transfer, bytes, size, count] {
        if (!transfer.head()) {
            return false;
        }
        transfer.handler.data({reinterpret_cast<const uint8_t *>(bytes), size * count});
        return true;
    });
    return good ? size * count : 0;
}

int onProgress(void *context, curl_off_t, curl_off_t, curl_off_t, curl_off_t)
{
    auto &transfer = *static_cast<Transfer *>(context);
    const bool go_on = transfer.guarded([&transfer] {
        transfer.cancelled = transfer.handler.stop();
        // libcurl's own limit is an average speed, which notices a stall many seconds later.
        transfer.stalled = std::chrono::steady_clock::now() >= transfer.deadline;
        return !transfer.cancelled && !transfer.stalled;
    });
    return go_on ? 0 : 1;
}

void configure(CURL *curl, const Url &url, uint64_t offset, const HttpOptions &options, Transfer &transfer)
{
    const auto set = [curl](CURLoption option, auto value) {
        if (curl_easy_setopt(curl, option, value) != CURLE_OK) {
            throw UpdateError(Code::Network, "libcurl doesn't support an option that the download needs");
        }
    };
    set(CURLOPT_URL, url.text().c_str());
    set(CURLOPT_PROTOCOLS_STR, url.https ? "https" : "http");
    set(CURLOPT_SSLVERSION, static_cast<long>(CURL_SSLVERSION_TLSv1_2));
    set(CURLOPT_USERAGENT, kUserAgent);
    set(CURLOPT_FOLLOWLOCATION, 0L);
    set(CURLOPT_NOSIGNAL, 1L);
    set(CURLOPT_SUPPRESS_CONNECT_HEADERS, 1L);
    set(CURLOPT_CONNECTTIMEOUT_MS, static_cast<long>(options.connect.count()));
    if (url.thisPc()) {
        set(CURLOPT_NOPROXY, "*");
    }
    if (offset != 0) {
        set(CURLOPT_RANGE, (std::to_string(offset) + "-").c_str());
    }
    set(CURLOPT_HEADERFUNCTION, onHeader);
    set(CURLOPT_HEADERDATA, static_cast<void *>(&transfer));
    set(CURLOPT_WRITEFUNCTION, onBody);
    set(CURLOPT_WRITEDATA, static_cast<void *>(&transfer));
    set(CURLOPT_XFERINFOFUNCTION, onProgress);
    set(CURLOPT_XFERINFODATA, static_cast<void *>(&transfer));
    set(CURLOPT_NOPROGRESS, 0L);
}

} // namespace

void httpExchange(const Url &url, uint64_t offset, const HttpOptions &options, const HttpHandler &handler)
{
    static const CURLcode ready = curl_global_init(CURL_GLOBAL_DEFAULT);
    const std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> curl(ready == CURLE_OK ? curl_easy_init() : nullptr,
                                                                 curl_easy_cleanup);
    if (!curl) {
        throw UpdateError(Code::Network, "libcurl doesn't start");
    }
    Transfer transfer{curl.get(), handler};
    configure(curl.get(), url, offset, options, transfer);
    transfer.stall = options.stall;
    transfer.deadline = std::chrono::steady_clock::now() + options.connect + options.stall;
    const auto result = curl_easy_perform(curl.get());
    if (transfer.error) {
        std::rethrow_exception(transfer.error);
    }
    if (transfer.cancelled) {
        throw UpdateError(Code::Cancelled, "cancelled");
    }
    if (transfer.stopped) {
        return;
    }
    if (transfer.stalled) {
        throw UpdateError(Code::Network, "can't download from " + url.host + ": the server doesn't answer");
    }
    if (result != CURLE_OK) {
        throw UpdateError(Code::Network, "can't download from " + url.host + ": " + curl_easy_strerror(result));
    }
    (void)transfer.head(); // an answer without a body
}
} // namespace drivelink::update
