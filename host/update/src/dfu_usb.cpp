#include <libusb.h>

#include <algorithm>
#include <array>

#include "dfu_driver.hpp"
#include "drivelink/error.hpp"
#include "drivelink/update/dfu.hpp"

// The ROM loaders on this PC's USB, over libusb.
namespace drivelink::update {
namespace {
constexpr uint16_t kVendor = 0x0483, kProduct = 0xDF11;
constexpr unsigned kTimeoutMs = 10'000; // a loader that erases may answer only when it is done
constexpr uint8_t kToBoard = 0x21, kFromBoard = 0xA1, kFunctional = 0x21;
constexpr int kInterface = 0;
constexpr uint8_t kStringBytes = 255;
enum Request : uint8_t
{
    Download = 1,
    Upload = 2,
    GetStatus = 3,
    ClearStatus = 4,
    Abort = 6,
};

[[noreturn]] void fail(int code, const std::string &what)
{
    const auto kind = code == LIBUSB_ERROR_TIMEOUT                              ? ErrorKind::Timeout
                      : code == LIBUSB_ERROR_PIPE || code == LIBUSB_ERROR_OVERFLOW ? ErrorKind::Protocol
                                                                                   : ErrorKind::Connection;
    throw Error(kind, what + ": " + libusb_strerror(code));
}

class Context
{
  public:
    Context()
    {
        if (const int code = libusb_init_context(&m_context, nullptr, 0); code != 0) {
            fail(code, "USB can't be used");
        }
    }
    ~Context() { libusb_exit(m_context); }
    Context(const Context &) = delete;
    Context &operator=(const Context &) = delete;
    libusb_context *get() const { return m_context; }

  private:
    libusb_context *m_context = nullptr;
};

using Handle = std::unique_ptr<libusb_device_handle, decltype(&libusb_close)>;

std::string text(libusb_device_handle *handle, uint8_t index)
{
    std::array<unsigned char, kStringBytes> bytes{};
    const int size = index == 0 ? 0 : libusb_get_string_descriptor_ascii(handle, index, bytes.data(), static_cast<int>(bytes.size()));
    return size > 0 ? std::string(bytes.begin(), bytes.begin() + size) : std::string();
}

// The DFU functional descriptor (DFU 1.1, 4.1.3) is among the extra bytes of the interface.
uint16_t blockOf(const libusb_interface_descriptor &face)
{
    const std::span<const unsigned char> extra(face.extra, static_cast<size_t>(std::max(face.extra_length, 0)));
    for (size_t at = 0; at + 2 <= extra.size() && extra[at] >= 2; at += extra[at]) {
        if (extra[at + 1] == kFunctional && extra[at] >= 7 && at + 7 <= extra.size()) {
            return static_cast<uint16_t>(extra[at + 5] | extra[at + 6] << 8U);
        }
    }
    return 0;
}

constexpr char kInUse[] = "another program uses it, or this user may not open it", kNoDriver[] = "it has no driver that DriveLink can use";
std::string problemOf(int code)
{
    if (code == LIBUSB_ERROR_ACCESS) {
        return kInUse;
    }
    if (code == LIBUSB_ERROR_NOT_SUPPORTED || code == LIBUSB_ERROR_NOT_FOUND) {
        return kNoDriver;
    }
    return libusb_strerror(code);
}

// Calls `each` with every board that is in its loader: the board, and its handle or nullptr with the problem said. It ends with true.
template <typename Each> void boards(const Context &context, const Each &each)
{
    libusb_device **list = nullptr;
    const auto count = libusb_get_device_list(context.get(), &list);
    if (count < 0) {
        fail(static_cast<int>(count), "the USB devices can't be listed");
    }
    const std::unique_ptr<libusb_device *, void (*)(libusb_device **)> owner(list, [](libusb_device **old) { libusb_free_device_list(old, 1); });
    for (auto *const device : std::span(list, static_cast<size_t>(count))) {
        libusb_device_descriptor about{};
        if (libusb_get_device_descriptor(device, &about) != 0 || about.idVendor != kVendor || about.idProduct != kProduct) {
            continue;
        }
        DfuBoard board;
        libusb_device_handle *raw = nullptr;
        if (const int code = libusb_open(device, &raw); code != 0) {
            board.problem = problemOf(code);
            raw = nullptr;
        }
        Handle handle(raw, libusb_close);
        libusb_config_descriptor *config = nullptr;
        if (handle && libusb_get_active_config_descriptor(device, &config) == 0) {
            board.serial = text(raw, about.iSerialNumber);
            // The first alternate setting is the internal flash. The others, the option bytes among them, are never selected.
            if (config->bNumInterfaces > 0 && config->interface[kInterface].num_altsetting > 0) {
                const auto faces = std::span(config->interface[kInterface].altsetting,
                                             static_cast<size_t>(config->interface[kInterface].num_altsetting));
                board.memory = text(raw, faces.front().iInterface);
                for (const auto &face : faces) {
                    board.block = std::max(board.block, blockOf(face));
                }
            }
            libusb_free_config_descriptor(config);
        }
        if (each(std::move(board), std::move(handle))) {
            return;
        }
    }
}

class UsbPort final : public DfuPort
{
  public:
    UsbPort(std::unique_ptr<Context> context, Handle handle) : m_context(std::move(context)), m_handle(std::move(handle))
    {
        if (const int code = libusb_claim_interface(m_handle.get(), kInterface); code != 0) {
            fail(code, "the board can't be used");
        }
        if (const int code = libusb_set_interface_alt_setting(m_handle.get(), kInterface, 0); code != 0) {
            fail(code, "the board's flash can't be selected");
        }
    }
    ~UsbPort() override { (void)libusb_release_interface(m_handle.get(), kInterface); }

    void download(uint16_t block, std::span<const uint8_t> data) override
    {
        // libusb doesn't change what it sends.
        (void)request(kToBoard, Download, block, {const_cast<uint8_t *>(data.data()), data.size()}); // NOLINT(cppcoreguidelines-pro-type-const-cast): its API has one pointer for both directions
    }
    void upload(uint16_t block, std::span<uint8_t> into) override { (void)request(kFromBoard, Upload, block, into); }
    DfuStatus status() override
    {
        std::array<uint8_t, 6> bytes{};
        (void)request(kFromBoard, GetStatus, 0, bytes);
        return {bytes[0], bytes[1] | static_cast<uint32_t>(bytes[2]) << 8U | static_cast<uint32_t>(bytes[3]) << 16U, bytes[4]};
    }
    void clearStatus() override { (void)request(kToBoard, ClearStatus, 0, {}); }
    void abort() override { (void)request(kToBoard, Abort, 0, {}); }

  private:
    int request(uint8_t type, Request code, uint16_t value, std::span<uint8_t> data)
    {
        const int size = libusb_control_transfer(m_handle.get(), type, code, value, kInterface, data.data(),
                                                 static_cast<uint16_t>(data.size()), kTimeoutMs);
        if (size < 0) {
            fail(size, "the board's loader doesn't answer");
        }
        if (static_cast<size_t>(size) != data.size()) {
            throw Error(ErrorKind::Protocol, "the board's loader cut its answer");
        }
        return size;
    }

    std::unique_ptr<Context> m_context; // outlives the handle
    Handle m_handle;
};

class UsbBus final : public DfuBus
{
  public:
    std::vector<DfuBoard> list() const override
    {
        std::vector<DfuBoard> found;
        const Context context;
        boards(context, [&found](DfuBoard board, const Handle &) {
            found.push_back(std::move(board));
            return false;
        });
#ifdef _WIN32
        // libusb can't tell the serial of a board without a driver, and may not list it at all.
        std::erase_if(found, [](const DfuBoard &board) { return !board.problem.empty(); });
        for (const auto &device : windowsDfuDevices()) {
            if (std::ranges::find(found, device.serial, &DfuBoard::serial) == found.end()) {
                found.push_back({device.serial, {}, 0, device.has_driver ? kInUse : kNoDriver, !device.has_driver});
            }
        }
#endif
        return found;
    }
    std::unique_ptr<DfuPort> open(const std::string &serial) const override
    {
        auto context = std::make_unique<Context>();
        Handle wanted(nullptr, libusb_close);
        boards(*context, [&](const DfuBoard &board, Handle handle) {
            if (!handle || serial.empty() || board.serial != serial) {
                return false;
            }
            wanted = std::move(handle);
            return true;
        });
        if (!wanted) {
            throw Error(ErrorKind::Connection, "no board with the serial " + serial + " is in its USB loader");
        }
        return std::make_unique<UsbPort>(std::move(context), std::move(wanted));
    }
};
} // namespace

const DfuBus &usbDfuBus()
{
    static const UsbBus bus;
    return bus;
}
} // namespace drivelink::update
