// Windows: WinHTTP in its asynchronous mode, so that a cancel and a stalled server end a wait at once.
#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <memory>

#include "drivelink/update/error.hpp"
#include "http_exchange.hpp"

namespace drivelink::update {
namespace {

using Clock = std::chrono::steady_clock;
constexpr DWORD kPollMs = 50;

std::wstring wide(std::string_view ascii) { return {ascii.begin(), ascii.end()}; }

struct CloseInternet
{
    void operator()(void *handle) const { WinHttpCloseHandle(handle); }
};
using Internet = std::unique_ptr<void, CloseInternet>;
struct CloseEvent
{
    void operator()(void *handle) const { CloseHandle(handle); }
};
using Event = std::unique_ptr<void, CloseEvent>;

Event makeEvent() { return Event(CreateEventW(nullptr, FALSE, FALSE, nullptr)); }

const char *reason(DWORD error)
{
    switch (error) {
    case ERROR_WINHTTP_NAME_NOT_RESOLVED: return "the server's name can't be resolved";
    case ERROR_WINHTTP_CANNOT_CONNECT: return "no connection to the server";
    case ERROR_WINHTTP_TIMEOUT: return "the server doesn't answer";
    case ERROR_WINHTTP_CONNECTION_ERROR: return "the connection was cut";
    case ERROR_WINHTTP_SECURE_FAILURE: return "the server's certificate isn't trusted";
    default: return nullptr;
    }
}

[[noreturn]] void fail(const Url &url, DWORD error)
{
    const char *const known = reason(error);
    throw UpdateError(Code::Network, "can't download from " + url.host + ": " +
                                         (known ? known : "WinHTTP error " + std::to_string(error)));
}

// What the callback, which runs on a thread of WinHTTP, leaves for the thread that waits.
struct Signals
{
    Event ready = makeEvent();
    Event closed = makeEvent(); // the last call of the callback
    std::atomic<DWORD> error{0};
    std::atomic<DWORD> bytes{0};
};

void CALLBACK onStatus(HINTERNET, DWORD_PTR context, DWORD status, void *info, DWORD size)
{
    if (context == 0) {
        return;
    }
    auto &signals = *reinterpret_cast<Signals *>(context);
    switch (status) {
    case WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING: SetEvent(signals.closed.get()); return;
    case WINHTTP_CALLBACK_STATUS_DATA_AVAILABLE: signals.bytes = *static_cast<const DWORD *>(info); break;
    case WINHTTP_CALLBACK_STATUS_READ_COMPLETE: signals.bytes = size; break;
    case WINHTTP_CALLBACK_STATUS_REQUEST_ERROR:
        signals.error = static_cast<const WINHTTP_ASYNC_RESULT *>(info)->dwError;
        break;
    case WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE:
    case WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE: break;
    default: return;
    }
    SetEvent(signals.ready.get());
}

class Request
{
  public:
    Request(const Url &url, const HttpOptions &options, const HttpHandler &handler)
        : m_url(url), m_options(options), m_handler(handler)
    {
    }
    Request(const Request &) = delete;
    Request &operator=(const Request &) = delete;
    // The callback uses m_signals and a read writes to m_buffer until the handle is closed.
    ~Request()
    {
        m_request.reset();
        if (m_watched) {
            WaitForSingleObject(m_signals.closed.get(), INFINITE);
        }
    }

    void run(uint64_t offset)
    {
        open(offset); // not in the constructor: if it fails, the destructor still has to wait for the callback
        need(WinHttpSendRequest(m_request.get(), WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0,
                                reinterpret_cast<DWORD_PTR>(&m_signals)));
        wait(m_options.connect + m_options.stall);
        need(WinHttpReceiveResponse(m_request.get(), nullptr));
        wait(m_options.stall);
        if (!m_handler.head(response())) {
            return;
        }
        for (;;) {
            // A read alone waits until its buffer is full: on a slow connection that looks like a stall.
            need(WinHttpQueryDataAvailable(m_request.get(), nullptr));
            wait(m_options.stall);
            const auto available = std::min<size_t>(m_signals.bytes, m_buffer.size());
            if (available == 0) {
                return;
            }
            need(WinHttpReadData(m_request.get(), m_buffer.data(), static_cast<DWORD>(available), nullptr));
            wait(m_options.stall);
            m_handler.data(std::span(m_buffer).first(m_signals.bytes));
        }
    }

  private:
    void need(BOOL good) const
    {
        if (good == FALSE) {
            fail(m_url, GetLastError());
        }
    }

    void open(uint64_t offset)
    {
        need(m_signals.ready && m_signals.closed);
        // The proxy of the system and the user, as the browsers use it. This PC needs none.
        m_session.reset(WinHttpOpen(wide(kUserAgent).c_str(),
                                    m_url.thisPc() ? WINHTTP_ACCESS_TYPE_NO_PROXY : WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                    WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, WINHTTP_FLAG_ASYNC));
        need(m_session != nullptr);
        DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
        if (WinHttpSetOption(m_session.get(), WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof protocols) == FALSE) {
            protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2; // an older Windows 10 knows no TLS 1.3
            need(WinHttpSetOption(m_session.get(), WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof protocols));
        }
        m_connection.reset(WinHttpConnect(m_session.get(), wide(m_url.host).c_str(), m_url.port, 0));
        need(m_connection != nullptr);
        m_request.reset(WinHttpOpenRequest(m_connection.get(), L"GET", wide(m_url.target).c_str(), nullptr,
                                           WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                           WINHTTP_FLAG_ESCAPE_DISABLE | (m_url.https ? WINHTTP_FLAG_SECURE : 0U)));
        need(m_request != nullptr);

        const auto context = reinterpret_cast<DWORD_PTR>(&m_signals);
        need(WinHttpSetOption(m_request.get(), WINHTTP_OPTION_CONTEXT_VALUE, const_cast<DWORD_PTR *>(&context),
                              sizeof context));
        need(WinHttpSetStatusCallback(m_request.get(), onStatus,
                                      WINHTTP_CALLBACK_FLAG_ALL_COMPLETIONS | WINHTTP_CALLBACK_FLAG_HANDLES,
                                      0) != WINHTTP_INVALID_STATUS_CALLBACK);
        m_watched = true;

        // Redirects are checked in http.cpp. No cookies, and no Windows login to any server.
        DWORD off = WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_REDIRECTS;
        need(WinHttpSetOption(m_request.get(), WINHTTP_OPTION_DISABLE_FEATURE, &off, sizeof off));
        DWORD login = WINHTTP_AUTOLOGON_SECURITY_LEVEL_HIGH;
        need(WinHttpSetOption(m_request.get(), WINHTTP_OPTION_AUTOLOGON_POLICY, &login, sizeof login));
        const auto connect = static_cast<int>(m_options.connect.count());
        const auto stall = static_cast<int>(m_options.stall.count());
        need(WinHttpSetTimeouts(m_request.get(), connect, connect, stall, stall));
        if (offset != 0) {
            const auto range = L"Range: bytes=" + std::to_wstring(offset) + L"-";
            need(WinHttpAddRequestHeaders(m_request.get(), range.c_str(), static_cast<DWORD>(-1), WINHTTP_ADDREQ_FLAG_ADD));
        }
    }

    // Until the running call has completed.
    void wait(std::chrono::milliseconds limit)
    {
        const auto deadline = Clock::now() + limit;
        while (WaitForSingleObject(m_signals.ready.get(), kPollMs) != WAIT_OBJECT_0) {
            if (m_handler.stop()) {
                throw UpdateError(Code::Cancelled, "cancelled");
            }
            if (Clock::now() >= deadline) {
                fail(m_url, ERROR_WINHTTP_TIMEOUT);
            }
        }
        if (m_handler.stop()) {
            throw UpdateError(Code::Cancelled, "cancelled");
        }
        if (const DWORD error = m_signals.error; error != 0) {
            fail(m_url, error);
        }
    }

    std::string header(DWORD name) const
    {
        DWORD size = 0;
        WinHttpQueryHeaders(m_request.get(), name, WINHTTP_HEADER_NAME_BY_INDEX, WINHTTP_NO_OUTPUT_BUFFER, &size,
                            WINHTTP_NO_HEADER_INDEX);
        if (GetLastError() != ERROR_INSUFFICIENT_BUFFER) {
            return {};
        }
        std::wstring value(size / sizeof(wchar_t), L'\0');
        need(WinHttpQueryHeaders(m_request.get(), name, WINHTTP_HEADER_NAME_BY_INDEX, value.data(), &size,
                                 WINHTTP_NO_HEADER_INDEX));
        value.resize(size / sizeof(wchar_t));
        std::string text;
        for (const wchar_t c : value) {
            text += c > L' ' - 1 && c <= L'~' ? static_cast<char>(c) : '?';
        }
        return text;
    }

    HttpResponse response() const
    {
        HttpResponse response;
        response.status = static_cast<int>(parseLength(header(WINHTTP_QUERY_STATUS_CODE)).value_or(0));
        response.location = header(WINHTTP_QUERY_LOCATION);
        response.content_range = header(WINHTTP_QUERY_CONTENT_RANGE);
        response.content_length = parseLength(header(WINHTTP_QUERY_CONTENT_LENGTH));
        return response;
    }

    const Url &m_url;
    const HttpOptions &m_options;
    const HttpHandler &m_handler;
    Signals m_signals;
    std::array<uint8_t, 65536> m_buffer{};
    Internet m_session, m_connection, m_request; // closed in the opposite order
    bool m_watched = false;
};

} // namespace

void httpExchange(const Url &url, uint64_t offset, const HttpOptions &options, const HttpHandler &handler)
{
    // On the heap: its buffer would take much of a small thread's stack.
    std::make_unique<Request>(url, options, handler)->run(offset);
}
} // namespace drivelink::update
