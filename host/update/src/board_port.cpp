#include "board_port.hpp"

#include <array>
#include <asio.hpp>
#include <thread>

#ifndef _WIN32
#include <sys/file.h>
#include <sys/ioctl.h>
#endif

#include "drivelink/update/error.hpp"

namespace drivelink::update {
namespace {
using namespace std::chrono_literals;
constexpr std::string_view kSerial = "serial://";
constexpr std::string_view kTcp = "tcp://";
constexpr auto kResetTime = 100ms; // long enough for the capacitor at the reset pin
constexpr auto kBootTime = 50ms;   // the chip reads its boot pin meanwhile
constexpr auto kHeldPortWait = 1500ms; // for a port that another program, or this one, just closed
#ifdef _WIN32
constexpr int kHeld = ERROR_ACCESS_DENIED;
#else
constexpr int kHeld = EBUSY;
#endif

[[noreturn]] void fail(const std::string &name, const std::string &what, const asio::error_code &error)
{
    throw UpdateError(Code::Port, name + ": " + what + " (" + error.message() + ")");
}

// Reads and writes with a time limit, one after another.
template <typename Stream> class StreamPort : public BoardPort
{
  public:
    size_t read(std::span<uint8_t> into, Limit limit) final
    {
        return finish([&](const auto &done) { m_stream.async_read_some(asio::buffer(into.data(), into.size()), done); }, limit);
    }
    bool write(std::span<const uint8_t> bytes, Limit limit) final
    {
        return finish([&](const auto &done) { asio::async_write(m_stream, asio::buffer(bytes.data(), bytes.size()), done); }, limit) ==
               bytes.size();
    }

  protected:
    explicit StreamPort(std::string name) : m_name(std::move(name)) {}
    void need(const asio::error_code &error, const char *what) const
    {
        if (error) {
            fail(m_name, what, error);
        }
    }

    asio::io_context m_io;
    Stream m_stream{m_io};
    std::string m_name;

  private:
    template <typename Start> size_t finish(const Start &start, Limit limit)
    {
        bool done = false;
        asio::error_code error;
        size_t count = 0;
        m_io.restart();
        start([&](const asio::error_code &result, size_t bytes) {
            done = true;
            error = result;
            count = bytes;
        });
        m_io.run_for(limit);
        if (!done) {
            asio::error_code ignored;
            (void)m_stream.cancel(ignored);
            m_io.restart();
            m_io.run();
            if (error == asio::error::operation_aborted) {
                error.clear();
            }
        }
        need(error, "the connection to the board is lost");
        return count;
    }
};

class SerialPort final : public StreamPort<asio::serial_port>
{
  public:
    explicit SerialPort(const std::string &device) : StreamPort(device)
    {
        const auto start = std::chrono::steady_clock::now();
        asio::error_code error;
        do {
            if (error) {
                std::this_thread::sleep_for(25ms);
                error.clear();
            }
            open(device, error);
        } while (error.value() == kHeld && std::chrono::steady_clock::now() - start < kHeldPortWait);
        if (error.value() == kHeld) {
            throw UpdateError(Code::Port, device + " is used by another program");
        }
        need(error, "the port can't be opened");
        setRate(kLoaderRate);
    }

    void setRate(unsigned baud) override
    {
        asio::error_code error;
        (void)m_stream.set_option(asio::serial_port::baud_rate(baud), error);
        need(error, "the port refuses its rate");
    }
    bool hasLines() const override { return m_lines; }
    void reset(bool into_loader) override
    {
        // Two transistors: RTS alone pulls the reset pin down, DTR alone the boot pin, and both together neither.
        lines(false, true);
        std::this_thread::sleep_for(kResetTime);
        if (into_loader) {
            lines(true, false);
            std::this_thread::sleep_for(kBootTime);
        }
        lines(false, false);
    }

  private:
    void open(const std::string &device, asio::error_code &error)
    {
        (void)m_stream.open(device, error);
        if (error) {
            return;
        }
#ifdef _WIN32
        // Asio leaves DTR and RTS off, and its flow_control option would turn both on. Reads return with the first byte.
        COMMTIMEOUTS limits{MAXDWORD, MAXDWORD, 1000, 0, 0};
        if (!::SetCommTimeouts(m_stream.native_handle(), &limits)) {
            error.assign(static_cast<int>(::GetLastError()), asio::error::get_system_category());
        }
#else
        (void)m_stream.set_option(asio::serial_port::flow_control(asio::serial_port::flow_control::none), error);
        // Linux lets several programs open a port. The lock is what other flashing tools take too.
        if (!error && ::flock(m_stream.native_handle(), LOCK_EX | LOCK_NB) != 0) {
            error.assign(EBUSY, asio::error::get_system_category());
        }
        int state = 0; // a pseudo-terminal has no lines
        m_lines = !error && ::ioctl(m_stream.native_handle(), TIOCMGET, &state) == 0;
#endif
        if (error) {
            asio::error_code ignored;
            (void)m_stream.close(ignored);
        }
    }
    void lines(bool dtr, bool rts)
    {
#ifdef _WIN32
        auto *const port = m_stream.native_handle();
        // DTR once more: the driver usbser.sys passes RTS on only together with DTR.
        const DWORD set_dtr = dtr ? SETDTR : CLRDTR;
        const bool good = ::EscapeCommFunction(port, set_dtr) && ::EscapeCommFunction(port, rts ? SETRTS : CLRRTS) &&
                          ::EscapeCommFunction(port, set_dtr);
        const auto code = static_cast<int>(::GetLastError());
#else
        // In one step: one after the other can reset the board on the way.
        int state = 0;
        const int port = m_stream.native_handle();
        bool good = ::ioctl(port, TIOCMGET, &state) == 0;
        state = (state & ~(TIOCM_DTR | TIOCM_RTS)) | (dtr ? TIOCM_DTR : 0) | (rts ? TIOCM_RTS : 0);
        good = good && ::ioctl(port, TIOCMSET, &state) == 0;
        const int code = errno;
#endif
        if (!good) {
            fail(m_name, "the port can't reset the board", {code, asio::error::get_system_category()});
        }
    }

    bool m_lines = true;
};

class TcpPort final : public StreamPort<asio::ip::tcp::socket>
{
  public:
    explicit TcpPort(const std::string &address) : StreamPort(address)
    {
        const auto colon = address.rfind(':');
        asio::error_code error;
        const auto ip = asio::ip::make_address(address.substr(0, colon), error);
        need(error, "not an IP address and a port");
        unsigned port = 0;
        for (const char c : address.substr(colon + 1)) {
            port = c >= '0' && c <= '9' && port <= 65535 ? 10 * port + static_cast<unsigned>(c - '0') : 65536;
        }
        if (colon == std::string::npos || port == 0 || port > 65535) {
            throw UpdateError(Code::Port, address + ": not an IP address and a port");
        }
        (void)m_stream.connect({ip, static_cast<uint16_t>(port)}, error);
        need(error, "nothing answers there");
        (void)m_stream.set_option(asio::ip::tcp::no_delay(true), error);
    }
    void setRate(unsigned) override {}
    bool hasLines() const override { return false; }
    void reset(bool) override {}
};
} // namespace

std::unique_ptr<BoardPort> openBoardPort(const std::string &endpoint)
{
    if (endpoint.starts_with(kSerial)) {
        return std::make_unique<SerialPort>(endpoint.substr(kSerial.size()));
    }
    if (endpoint.starts_with(kTcp)) {
        return std::make_unique<TcpPort>(endpoint.substr(kTcp.size()));
    }
    throw UpdateError(Code::Port, endpoint + " isn't a serial port");
}
} // namespace drivelink::update
