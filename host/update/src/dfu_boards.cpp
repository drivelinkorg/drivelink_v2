// The boards that run their firmware, for the check after a flash: an H723 over its link, an F411 by its USB console.
#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <poll.h>
#include <termios.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <array>
#include <charconv>
#include <string_view>

#include "dfu_method.hpp"
#include "drivelink/client.hpp"
#include "drivelink/ports.hpp"
#include "drivelink/protocol/gen/registry.hpp"

namespace drivelink::update {
namespace {
constexpr auto kLine = std::chrono::milliseconds(1500); // the console says who it is at once when a program opens it
constexpr size_t kMostText = 4096;

// A serial port of USB with DTR on, which tells the F411's console that somebody listens. Errors are an invalid port:
// the board may be just restarting.
class Console
{
  public:
#ifdef _WIN32
    explicit Console(const std::string &name)
        : m_port(CreateFileA(("\\\\.\\" + name).c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr))
    {
        DCB line{};
        line.DCBlength = sizeof(line);
        COMMTIMEOUTS limits{MAXDWORD, MAXDWORD, 50, 0, 1000};
        m_good = m_port != INVALID_HANDLE_VALUE && GetCommState(m_port, &line) != 0;
        line.fDtrControl = DTR_CONTROL_ENABLE;
        m_good = m_good && SetCommState(m_port, &line) != 0 && SetCommTimeouts(m_port, &limits) != 0;
    }
    ~Console()
    {
        if (m_port != INVALID_HANDLE_VALUE) {
            CloseHandle(m_port);
        }
    }
    // What came within about 50 ms. False for a port that is gone.
    bool read(std::string &text)
    {
        std::array<char, 256> bytes{};
        DWORD size = 0;
        if (!m_good || ReadFile(m_port, bytes.data(), static_cast<DWORD>(bytes.size()), &size, nullptr) == 0) {
            return false;
        }
        text.append(bytes.data(), size);
        return true;
    }

  private:
    HANDLE m_port;
    bool m_good = false;
#else
    explicit Console(const std::string &name) : m_port(::open(name.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC)) // turns DTR on
    {
        termios line{};
        if (m_port >= 0 && ::tcgetattr(m_port, &line) == 0) {
            ::cfmakeraw(&line);
            m_good = ::tcsetattr(m_port, TCSANOW, &line) == 0;
        }
    }
    ~Console()
    {
        if (m_port >= 0) {
            ::close(m_port);
        }
    }
    bool read(std::string &text)
    {
        pollfd wait{m_port, POLLIN, 0};
        if (!m_good || ::poll(&wait, 1, 50) < 0) {
            return false;
        }
        if (wait.revents == 0) {
            return true;
        }
        std::array<char, 256> bytes{};
        const auto size = ::read(m_port, bytes.data(), bytes.size());
        if (size <= 0) {
            return false;
        }
        text.append(bytes.data(), static_cast<size_t>(size));
        return true;
    }

  private:
    int m_port;
    bool m_good = false;
#endif
  public:
    Console(const Console &) = delete;
    Console &operator=(const Console &) = delete;
};

// The port of the board with this loader serial. Its USB serial number is the whole unique ID in hex. No other port is opened.
std::optional<SerialPortInfo> portOf(const std::string &serial)
{
    for (auto &port : listSerialPorts()) {
        std::array<uint8_t, 12> id{};
        const auto &text = port.serial_number;
        bool good = text.size() == 2 * id.size();
        for (size_t i = 0; good && i < id.size(); ++i) {
            const auto *const at = text.data() + 2 * i;
            good = std::from_chars(at, at + 2, id[i], 16).ptr == at + 2;
        }
        if (good && dfuSerial(id) == serial) {
            return std::move(port);
        }
    }
    return std::nullopt;
}

class Connected final : public RunningBoards
{
  public:
    std::optional<std::string> build(const DfuChip &chip, const std::string &serial, const Link &link) const override
    {
        if (chip.mcu == hwcaps::McuKind::Stm32f411) {
            const auto port = portOf(serial);
            return port ? consoleBuild(port->name, serial) : std::nullopt;
        }
        try {
            Board board(serial, link);
            return board.serial == serial ? std::optional(board.info.build_id) : std::nullopt;
        } catch (const Error &) {
            return std::nullopt; // not yet
        }
    }

    std::string enterLoader(const std::string &serial, const Link &link) const override
    {
        Board board(serial, link);
        if (board.info.platform.mcu_kind != static_cast<uint8_t>(hwcaps::McuKind::Stm32h723)) {
            throw Error(ErrorKind::Rejected, "another board answers there");
        }
        if (!serial.empty()) {
            board.mustBe(serial);
        }
        (void)board.client.system(static_cast<uint8_t>(protocol::defs::SystemOp::RebootToLoader));
        return board.serial;
    }

    void confirm(const std::string &serial, const Link &link) const override
    {
        Board board(serial, link);
        board.mustBe(serial);
        if (!board.client.otaStatus().pending_confirm) {
            return;
        }
        (void)board.client.otaConfirm();
        if (board.client.otaStatus().pending_confirm) {
            throw Error(ErrorKind::Protocol, "the board still waits for the confirmation");
        }
    }

  private:
    // An H723 over its link: the job's, or else its own USB port.
    struct Board
    {
        Session session;
        Client client;
        DeviceInfo info;
        std::string serial;
        Board(const std::string &wanted, const Link &link)
            : session(endpointOf(wanted, link), optionsOf(link)), client(session), info(client.info()), serial(dfuSerial(info.device_id))
        {
        }
        void mustBe(const std::string &wanted) const
        {
            if (serial != wanted) {
                throw Error(ErrorKind::Rejected, "another board answers there");
            }
        }
    };
    static std::string endpointOf(const std::string &serial, const Link &link)
    {
        if (!link.endpoint.starts_with(kDfuScheme)) {
            return link.endpoint;
        }
        const auto port = portOf(serial);
        if (!port) {
            throw Error(ErrorKind::Connection, "the board isn't on USB");
        }
        return port->endpoint;
    }
    static SessionOptions optionsOf(const Link &link)
    {
        auto options = link.options;
        options.update_mode = true; // what it runs may be older
        return options;
    }

    // "DriveLink aux F411 version=... build=<16 hex> uid=<24 hex> dfu_serial=<12 hex>"
    static std::optional<std::string> consoleBuild(const std::string &name, const std::string &serial)
    {
        Console console(name);
        std::string text;
        const auto until = std::chrono::steady_clock::now() + kLine;
        while (std::chrono::steady_clock::now() < until && text.size() < kMostText && console.read(text)) {
            if (auto build = consoleLineBuild(text, serial)) {
                return build;
            }
        }
        return std::nullopt;
    }
};
} // namespace

std::optional<std::string> consoleLineBuild(std::string_view text, std::string_view serial)
{
    constexpr std::string_view kStart = "DriveLink aux F411 ", kBuild = " build=", kSerial = " dfu_serial=";
    for (auto at = text.find(kStart); at != std::string_view::npos; at = text.find(kStart, at + 1)) {
        const auto end = text.find_first_of("\r\n", at);
        if (end == std::string_view::npos) {
            return std::nullopt; // not all of it yet
        }
        const auto line = text.substr(at, end - at);
        const auto value = [&line](std::string_view name) {
            const auto from = line.find(name);
            const auto rest = from == std::string_view::npos ? std::string_view() : line.substr(from + name.size());
            return rest.substr(0, rest.find(' '));
        };
        if (value(kSerial) == serial && value(kBuild).size() == 16) {
            return std::string(value(kBuild));
        }
    }
    return std::nullopt;
}

const RunningBoards &connectedBoards()
{
    static const Connected boards;
    return boards;
}
} // namespace drivelink::update
