#include "drivelink/update/http.hpp"

#include <charconv>

#include "drivelink/update/error.hpp"
#include "http_exchange.hpp"

namespace drivelink::update {
namespace {

constexpr int kMaxRedirects = 5;

bool isRedirect(int status)
{
    return status == 301 || status == 302 || status == 303 || status == 307 || status == 308;
}

// Where `bytes 100-199/200` begins.
std::optional<uint64_t> rangeStart(std::string_view text)
{
    constexpr std::string_view unit = "bytes ";
    if (!text.starts_with(unit)) {
        return std::nullopt;
    }
    text.remove_prefix(unit.size());
    return parseLength(text.substr(0, text.find('-')));
}

enum class Next
{
    Done,
    Redirect,
    FromTheStart // the server doesn't have the part that was asked for
};

// One answer: checks its head, then passes its body on.
class Answer
{
  public:
    Answer(const HttpGet &get, uint64_t offset, const HttpSink &sink) : m_get(get), m_asked(offset), m_sink(sink) {}

    bool head(const HttpResponse &response)
    {
        if (isRedirect(response.status)) {
            location = response.location;
            next = Next::Redirect;
            return false;
        }
        if (response.status == 416 && m_asked != 0) {
            next = Next::FromTheStart;
            return false;
        }
        if (response.status != 200 && (response.status != 206 || m_asked == 0)) {
            UpdateError error(Code::Server, "the server answered with status " + std::to_string(response.status));
            error.http_status = response.status;
            throw error;
        }
        if (response.status == 206) {
            if (rangeStart(response.content_range) != m_asked) {
                throw UpdateError(Code::Network, "the server sent another part of the file than asked for");
            }
            m_at = m_asked;
        }
        if (response.content_length) {
            m_end = m_at + *response.content_length;
            limit(*m_end);
        }
        m_sink.start(m_at);
        return true;
    }
    void data(std::span<const uint8_t> bytes)
    {
        limit(m_at + bytes.size());
        m_sink.data(bytes);
        m_at += bytes.size();
    }
    void finish() const
    {
        if (next == Next::Done && m_end && m_at != *m_end) {
            throw UpdateError(Code::Network, "the connection was cut");
        }
    }

    Next next = Next::Done;
    std::string location;

  private:
    void limit(uint64_t size) const
    {
        if (size > m_get.max_bytes) {
            throw UpdateError(Code::TooLarge, "the server sends more than the expected " +
                                                  std::to_string(m_get.max_bytes) + " bytes");
        }
    }

    const HttpGet &m_get;
    uint64_t m_asked;
    const HttpSink &m_sink;
    uint64_t m_at = 0;
    std::optional<uint64_t> m_end;
};

} // namespace

std::optional<uint64_t> parseLength(std::string_view text)
{
    uint64_t value = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    // Far above any file of ours, and no sum with an offset can overflow.
    constexpr uint64_t limit = uint64_t{1} << 48U;
    return error == std::errc{} && end == text.data() + text.size() && value < limit ? std::optional(value) : std::nullopt;
}

void httpGet(const HttpGet &get, const HttpSink &sink, const HttpOptions &options, const CancelCheck &cancelled)
{
    const bool plain = options.plain_http_to_this_pc;
    const auto first = parseUrl(get.url, plain);
    auto url = first;
    auto offset = get.offset;
    for (int redirects = 0;;) {
        Answer answer(get, offset, sink);
        httpExchange(url, offset, options,
                     {[&answer](const HttpResponse &response) { return answer.head(response); },
                      [&answer](std::span<const uint8_t> bytes) { answer.data(bytes); }, cancelled});
        answer.finish();
        switch (answer.next) {
        case Next::Done: return;
        case Next::FromTheStart:
            offset = 0;
            url = first;
            break;
        case Next::Redirect:
            if (++redirects > kMaxRedirects) {
                throw UpdateError(Code::Network, "the server redirects too often");
            }
            url = redirected(url, answer.location, plain);
            break;
        }
    }
}
} // namespace drivelink::update
