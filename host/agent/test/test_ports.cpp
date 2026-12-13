// drivelink-agent --list-ports: aliases, device lines and the port scan over a
// temporary /dev and /sys tree.
#include "config.hpp"
#include "ports.hpp"
#include <doctest.h>
#include <filesystem>
#include <fstream>
#include <unistd.h>

using namespace drivelink::agent;
namespace fs = std::filesystem;

namespace
{
struct Tree
{
    fs::path root = fs::temp_directory_path() / ("drivelink-ports-" + std::to_string(::getpid()));
    Tree() { fs::remove_all(root); fs::create_directories(root); }
    ~Tree() { std::error_code ec; fs::remove_all(root, ec); }
    fs::path dev() const { return root / "dev"; }
    fs::path sys() const { return root / "sys"; }
    void file(const fs::path &p, const std::string &content = "") const
    {
        fs::create_directories(p.parent_path());
        std::ofstream(p) << content;
    }
    void link(const fs::path &at, const fs::path &target) const
    {
        fs::create_directories(at.parent_path());
        fs::create_directory_symlink(target, at);
    }
    // A USB tty as the kernel shows it: /sys/class/tty/<tty>/device -> the
    // interface directory, whose parent has idVendor and idProduct.
    void usbTty(const std::string &tty, const std::string &vendor, const std::string &product,
                const std::string &manufacturer = "", const std::string &product_name = "",
                const std::string &interface_class = "", const std::string &serial = "") const
    {
        const auto usb = sys() / "devices/usb1" / tty;
        file(usb / "idVendor", vendor + "\n");
        file(usb / "idProduct", product + "\n");
        if (!manufacturer.empty())
            file(usb / "manufacturer", manufacturer + "\n");
        if (!product_name.empty())
            file(usb / "product", product_name + "\n");
        fs::create_directories(usb / "1-1:1.0");
        if (!serial.empty())
            file(usb / "serial", serial + "\n");
        if (!interface_class.empty())
            file(usb / "1-1:1.0/bInterfaceClass", interface_class + "\n");
        link(sys() / "class/tty" / tty / "device", usb / "1-1:1.0");
        file(dev() / tty);
    }
    void named(const std::string &tty, const std::string &serial) const
    {
        fs::create_directories(dev() / "drivelink");
        fs::create_symlink("../" + tty, dev() / "drivelink" / serial);
    }
};

std::string configWith(const std::string &line) { return "{\"token\":\"abcdefgh\",\"devices\":[" + line + "]}"; }
} // namespace

TEST_CASE("ports: aliases are valid, short and unique")
{
    CHECK(aliasFor("/dev/drivelink/5A7B012345", {}) == "esp-7b012345");
    CHECK(aliasFor("/dev/drivelink/AB:CD", {}) == "esp-abcd");
    CHECK(aliasFor("/dev/drivelink/---", {}) == "esp");
    CHECK(aliasFor("/dev/serial0", {}) == "esp-uart");
    CHECK(aliasFor("/dev/ttyAMA0", {}) == "esp-ttyama0");
    CHECK(aliasFor("/dev/serial0", {"esp-uart"}) == "esp-uart-2");
    CHECK(aliasFor("/dev/serial0", {"esp-uart", "esp-uart-2"}) == "esp-uart-3");
    // Every alias the helper makes passes the config's alias rule.
    for (const auto *path : {"/dev/drivelink/0123456789ABCDEF", "/dev/drivelink/x", "/dev/serial0", "/dev/ttyAMA10"})
    {
        const auto alias = aliasFor(path, {});
        CHECK_NOTHROW(validate(parseConfig(configWith(deviceLine(alias, path)))));
    }
}

TEST_CASE("ports: the device line parses as a config entry")
{
    const auto line = deviceLine("esp-uart", "/dev/serial0");
    CHECK(line == R"({"alias":"esp-uart","endpoint":"serial:///dev/serial0","baud":"auto"})");
    const auto config = parseConfig(configWith(line));
    REQUIRE(config.devices.size() == 1);
    CHECK(config.devices[0].endpoint == "serial:///dev/serial0");
    CHECK(config.devices[0].baud == drivelink::kBaudAuto);
    const auto fixed = deviceLine("esp-uart", "/dev/serial0", 115200);
    CHECK(fixed == R"({"alias":"esp-uart","endpoint":"serial:///dev/serial0","baud":115200})");
    CHECK(parseConfig(configWith(fixed)).devices[0].baud == 115200);
    // A serial number with JSON's special characters stays valid JSON.
    CHECK_NOTHROW(parseConfig(configWith(deviceLine("esp-x", "/dev/drivelink/a\"b\\c"))));
}

TEST_CASE("ports: adapter kinds")
{
    CHECK(usbKind("1a86", "55d3").starts_with("CH343"));
    CHECK(usbKind("303a", "1001").find("JTAG") != std::string::npos);
    CHECK(usbKind("0403", "6001") == "USB serial (0403:6001)");
}

TEST_CASE("ports: an empty host has no ports")
{
    Tree t;
    CHECK(findPorts(t.dev(), t.sys()).empty());
}

TEST_CASE("ports: udev names, serial0 and the other UARTs, in order")
{
    Tree t;
    t.usbTty("ttyACM0", "1a86", "55d3");
    t.usbTty("ttyACM1", "303a", "1001");
    fs::create_directories(t.dev() / "drivelink");
    fs::create_symlink("../ttyACM1", t.dev() / "drivelink/F4122EB0");
    fs::create_symlink("../ttyACM0", t.dev() / "drivelink/5A7B012345");
    t.file(t.dev() / "ttyAMA0");
    t.file(t.dev() / "ttyAMA10");
    fs::create_symlink("ttyAMA0", t.dev() / "serial0");
    t.file(t.dev() / "ttyACM2"); // not named by udev: not listed

    const auto ports = findPorts(t.dev(), t.sys());
    REQUIRE(ports.size() == 4);
    CHECK(ports[0].path == "/dev/drivelink/5A7B012345");
    CHECK(ports[0].kind.starts_with("CH343"));
    CHECK(ports[1].path == "/dev/drivelink/F4122EB0");
    CHECK(ports[1].kind.find("JTAG") != std::string::npos);
    CHECK(ports[2].path == "/dev/serial0");
    CHECK(ports[2].kind == "GPIO UART (ttyAMA0)");
    CHECK(ports[3].path == "/dev/ttyAMA10"); // ttyAMA0 is serial0 already

    const auto text = portListing(ports);
    CHECK(text.find(R"({"alias":"esp-7b012345","endpoint":"serial:///dev/drivelink/5A7B012345","baud":"auto"})") !=
          std::string::npos);
    CHECK(text.find(R"("alias":"esp-uart")") != std::string::npos);
    CHECK(text.find("systemctl restart drivelink-agent") != std::string::npos);
}

TEST_CASE("ports: a tty without USB parents is a plain serial port")
{
    Tree t;
    t.file(t.dev() / "ttyS0");
    fs::create_directories(t.dev() / "drivelink");
    fs::create_symlink("../ttyS0", t.dev() / "drivelink/abc");
    const auto ports = findPorts(t.dev(), t.sys());
    REQUIRE(ports.size() == 1);
    CHECK(ports[0].kind == "serial port");
}

TEST_CASE("ports: the H723's CDC port needs its manufacturer, product and CDC interface")
{
    const UsbIdentity h723{"1209", "0010", "DriveLink", "DriveLink WeAct MiniSTM32H723", "02", "ABC"};
    CHECK(isDriveLinkH723(h723));
    auto no_serial = h723;
    no_serial.serial.clear();
    CHECK_FALSE(isDriveLinkH723(no_serial));
    auto other = h723;
    other.manufacturer = "Someone";
    CHECK_FALSE(isDriveLinkH723(other)); // an unrelated device on the shared test PID
    other = h723;
    other.product_name = "DriveLink Something Else";
    CHECK_FALSE(isDriveLinkH723(other));
    other = h723;
    other.interface_class = "0a"; // CDC data, not the tty's control interface
    CHECK_FALSE(isDriveLinkH723(other));
    other = h723;
    other.product = "0011";
    CHECK_FALSE(isDriveLinkH723(other));
}

TEST_CASE("ports: H723 boards get h723 aliases; others on the test PID stay generic")
{
    Tree t;
    t.usbTty("ttyACM0", "1209", "0010", "DriveLink", "DriveLink WeAct MiniSTM32H723", "02", "1F0041000851333037363634");
    t.usbTty("ttyACM1", "1209", "0010", "DriveLink", "DriveLink WeAct MiniSTM32H723", "02", "2A0041000851333037363634");
    t.usbTty("ttyACM2", "1209", "0010", "Hobbyist", "Gadget", "02");
    t.usbTty("ttyACM3", "1209", "0010", "DriveLink", "DriveLink WeAct MiniSTM32H723", "0a");
    // Two boards whose UIDs end alike, one unrelated test-PID device, and a
    // match on the wrong interface (udev would not name it; listed generically).
    t.named("ttyACM0", "1F0041000851333037363634");
    t.named("ttyACM1", "2A0041000851333037363634");
    t.named("ttyACM2", "ABCDEF01");
    t.named("ttyACM3", "3B0041000851333037363699");
    const auto ports = findPorts(t.dev(), t.sys());
    REQUIRE(ports.size() == 4);
    CHECK(ports[0].alias_base == "h723");
    CHECK(ports[0].kind == "DriveLink WeAct MiniSTM32H723 (USB CDC)");
    CHECK(ports[1].alias_base == "h723");
    CHECK(ports[2].path == "/dev/drivelink/3B0041000851333037363699");
    CHECK(ports[2].alias_base == "esp");
    CHECK(ports[2].kind == "USB serial (1209:0010)");
    CHECK(ports[3].path == "/dev/drivelink/ABCDEF01");
    CHECK(ports[3].alias_base == "esp");
    const auto text = portListing(ports);
    CHECK(text.find(R"({"alias":"h723-37363634","endpoint":"serial:///dev/drivelink/1F0041000851333037363634")") !=
          std::string::npos);
    CHECK(text.find(R"({"alias":"h723-37363634-2","endpoint":"serial:///dev/drivelink/2A0041000851333037363634")") !=
          std::string::npos);
    CHECK(text.find(R"({"alias":"esp-abcdef01","endpoint":"serial:///dev/drivelink/ABCDEF01")") != std::string::npos);
    CHECK(ports[3].kind == "USB serial (1209:0010)");
    // A board without a serial (udev names nothing) would still get a valid alias.
    CHECK(aliasFor("/dev/drivelink/", {}, "h723") == "h723");
    CHECK_NOTHROW(validate(parseConfig(configWith(deviceLine(aliasFor("/dev/drivelink/x", {}, "h723"), "/dev/drivelink/x")))));
}
