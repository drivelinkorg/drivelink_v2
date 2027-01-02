#include "rom_loader.hpp"

#include <algorithm>
#include <array>
#include <exception>
#include <thread>
#include <utility>

#include "board_port.hpp"
#include "drivelink/client.hpp"
#include "drivelink/update/error.hpp"
#include "esp_loader.h"
#include "md5_hash.h"

namespace drivelink::update {
namespace {
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

constexpr uint32_t kBlock = 1024; // the largest that the ROM loader takes
constexpr unsigned kFastRate = 921600;
constexpr auto kCancelPoll = 100ms; // how long a cancel can wait for an answer of the board
constexpr int kResets = 3;
constexpr uint32_t kSyncTime = 100; // for one try, in ms
constexpr int32_t kSyncTries = 7;
constexpr int kAsks = 3; // what the chip is: the library waits only 100 ms for that, and a missed answer must not refuse a board

// The eFuse controller of the S3, of which this only reads. Block 1 says what PSRAM the chip has inside (esptool 5.1.0,
// targets/esp32s3.py, get_psram_cap).
constexpr uint32_t kEfuseBlock1 = 0x60007044;

const char *chipName(target_chip_t chip)
{
    switch (chip) {
    case ESP8266_CHIP: return "ESP8266";
    case ESP32_CHIP: return "ESP32";
    case ESP32S2_CHIP: return "ESP32-S2";
    case ESP32S3_CHIP: return "ESP32-S3";
    case ESP32C2_CHIP: return "ESP32-C2";
    case ESP32C3_CHIP: return "ESP32-C3";
    case ESP32C5_CHIP: return "ESP32-C5";
    case ESP32C6_CHIP: return "ESP32-C6";
    case ESP32C61_CHIP: return "ESP32-C61";
    case ESP32H2_CHIP: return "ESP32-H2";
    case ESP32H21_CHIP: return "ESP32-H21";
    case ESP32H4_CHIP: return "ESP32-H4";
    case ESP32P4_CHIP: return "ESP32-P4";
    case ESP32S31_CHIP: return "ESP32-S31";
    default: return "an unknown chip";
    }
}

std::array<uint8_t, 32> md5Hex(std::span<const uint8_t> content, uint32_t size)
{
    MD5Context context{};
    MD5Init(&context);
    MD5Update(&context, content.data(), static_cast<unsigned>(content.size()));
    constexpr uint8_t kErased = 0xFF;
    for (size_t i = content.size(); i < size; ++i) {
        MD5Update(&context, &kErased, 1);
    }
    std::array<uint8_t, 16> digest{};
    MD5Final(digest.data(), &context);
    std::array<uint8_t, 32> text{};
    for (size_t i = 0; i < text.size(); ++i) {
        const auto digit = static_cast<unsigned>(digest[i / 2]) >> (i % 2 == 0 ? 4U : 0U) & 0xFU;
        text[i] = static_cast<uint8_t>(digit < 10 ? '0' + digit : 'a' + digit - 10);
    }
    return text;
}
uint32_t padded(size_t size) { return (static_cast<uint32_t>(size) + 3U) & ~3U; }
} // namespace

// The library is C: no exception may pass through it, so a callback keeps its exception here and returns an error.
struct RomLoader::State
{
    esp_loader_port_t base{}; // first, so that the library's pointer is ours
    std::string endpoint;
    CancelCheck cancelled;
    std::unique_ptr<BoardPort> port;
    std::exception_ptr error;
    Clock::time_point deadline{};
    std::vector<uint8_t> out, in;
    size_t used = 0; // of `in`
    bool reset_now = false, automatic = false;
    bool moved = false; // the reset lines, so the board may be in its loader because of this
    esp_loader_t loader{};

    State(std::string where, CancelCheck stop) : endpoint(std::move(where)), cancelled(std::move(stop))
    {
        static const esp_loader_port_ops_t operations = [] {
            esp_loader_port_ops_t ops{};
            ops.enter_bootloader = [](esp_loader_port_t *p) { of(p).enter(); };
            ops.reset_target = [](esp_loader_port_t *) {}; // restart() does it
            ops.start_timer = [](esp_loader_port_t *p, uint32_t ms) { of(p).deadline = Clock::now() + std::chrono::milliseconds(ms); };
            ops.remaining_time = [](esp_loader_port_t *p) { return static_cast<uint32_t>(of(p).left().count()); };
            ops.delay_ms = [](esp_loader_port_t *, uint32_t ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); };
            ops.change_transmission_rate = [](esp_loader_port_t *p, uint32_t rate) {
                return of(p).guarded([&] {
                    of(p).port->setRate(rate);
                    return ESP_LOADER_SUCCESS;
                });
            };
            ops.write = [](esp_loader_port_t *p, const uint8_t *data, uint16_t size, uint32_t) { return of(p).send({data, size}); };
            ops.read = [](esp_loader_port_t *p, uint8_t *data, uint16_t size, uint32_t) { return of(p).receive({data, size}); };
            return ops;
        }();
        base.ops = &operations;
    }
    static State &of(esp_loader_port_t *p) { return *reinterpret_cast<State *>(p); }

    std::chrono::milliseconds left() const
    {
        return std::max(0ms, std::chrono::ceil<std::chrono::milliseconds>(deadline - Clock::now()));
    }
    template <typename Work> esp_loader_error_t guarded(const Work &work) noexcept
    {
        if (error) {
            return ESP_LOADER_ERROR_FAIL;
        }
        try {
            return work();
        } catch (...) {
            error = std::current_exception();
            return ESP_LOADER_ERROR_FAIL;
        }
    }
    void checkCancel() const
    {
        if (cancelled && cancelled()) {
            throw UpdateError(Code::Cancelled, "cancelled");
        }
    }

    void enter()
    {
        out.clear();
        (void)guarded([this] {
            if (reset_now) {
                moved = true;
                port->reset(true);
            }
            // What the board said before isn't an answer.
            std::array<uint8_t, 4096> old{};
            for (int i = 0; i < 16 && port->read(old, 1ms) != 0; ++i) {}
            return ESP_LOADER_SUCCESS;
        });
        in.clear();
        used = 0;
    }
    // The library sends a command in many small pieces. They go out together before it reads the answer.
    esp_loader_error_t send(std::span<const uint8_t> bytes)
    {
        return guarded([&] {
            out.insert(out.end(), bytes.begin(), bytes.end());
            return ESP_LOADER_SUCCESS;
        });
    }
    esp_loader_error_t receive(std::span<uint8_t> into)
    {
        return guarded([&] {
            if (!out.empty()) {
                const auto now = std::exchange(out, {});
                if (!port->write(now, std::max(left(), 1ms))) {
                    return ESP_LOADER_ERROR_TIMEOUT;
                }
            }
            for (auto &byte : into) {
                while (used == in.size()) {
                    checkCancel();
                    const auto wait = std::min<std::chrono::milliseconds>(left(), kCancelPoll);
                    if (wait == 0ms) {
                        return ESP_LOADER_ERROR_TIMEOUT;
                    }
                    in.resize(4096);
                    in.resize(port->read(in, wait));
                    used = 0;
                }
                byte = in[used++];
            }
            // A board that talks all the time never lets a wait run out.
            return left() == 0ms ? ESP_LOADER_ERROR_TIMEOUT : ESP_LOADER_SUCCESS;
        });
    }

    void rethrow()
    {
        if (error) {
            std::rethrow_exception(std::exchange(error, nullptr));
        }
    }
    void need(esp_loader_error_t result, const std::string &what)
    {
        rethrow();
        if (result == ESP_LOADER_SUCCESS) {
            return;
        }
        throw UpdateError(Code::Flash, what + (result == ESP_LOADER_ERROR_TIMEOUT       ? ": the board doesn't answer any more"
                                               : result == ESP_LOADER_ERROR_INVALID_MD5 ? ": the board has something else there now"
                                               : result == ESP_LOADER_ERROR_IMAGE_SIZE  ? ": the flash of the board is too small"
                                                                                        : ": the board refused it"));
    }
    bool sync(bool reset, int32_t tries)
    {
        auto result = ESP_LOADER_ERROR_INVALID_TARGET;
        for (int i = 0; i < kAsks && result == ESP_LOADER_ERROR_INVALID_TARGET; ++i) {
            reset_now = reset && i == 0;
            (void)esp_loader_init_serial(&loader, &base);
            esp_loader_connect_args_t args{kSyncTime, tries};
            result = esp_loader_connect(&loader, &args);
            rethrow();
        }
        // It answers, and the library doesn't know it: chip() says so.
        return result == ESP_LOADER_SUCCESS || result == ESP_LOADER_ERROR_INVALID_TARGET;
    }
    // The board is in its loader already, and the reset circuit can't get it out: then it has none that works.
    bool stuck()
    {
        constexpr int32_t kLook = 2;
        if (!sync(false, kLook)) {
            return false;
        }
        moved = true;
        port->reset(false);
        return sync(false, kLook);
    }
    void connect(bool reset, const std::function<void()> &ask_user, std::chrono::milliseconds patience);
};

RomLoader::RomLoader(std::string endpoint, CancelCheck cancelled)
    : m(std::make_unique<State>(std::move(endpoint), std::move(cancelled)))
{
}
RomLoader::~RomLoader() = default;

bool RomLoader::automatic() const { return m->automatic; }

void RomLoader::connect(bool reset, const std::function<void()> &ask_user, std::chrono::milliseconds patience)
{
    try {
        m->connect(reset, ask_user, patience);
    } catch (...) {
        restart(); // a reset may have worked without an answer
        throw;
    }
}

void RomLoader::State::connect(bool reset, const std::function<void()> &ask_user, std::chrono::milliseconds patience)
{
    port = openBoardPort(endpoint);
    const bool can = reset && port->hasLines();
    if (can && stuck()) {
        return;
    }
    for (int i = 0; i < (can ? kResets : 1); ++i) {
        checkCancel();
        if (sync(can, kSyncTries)) {
            automatic = can;
            return;
        }
    }
    ask_user();
    const auto end = Clock::now() + patience;
    while (Clock::now() < end) {
        checkCancel();
        try {
            if (!port) {
                port = openBoardPort(endpoint);
            }
            if (sync(false, kSyncTries)) {
                return;
            }
        } catch (const UpdateError &lost) {
            if (lost.code != Code::Port) {
                throw;
            }
            port.reset();
            std::this_thread::sleep_for(kCancelPoll);
        }
    }
    throw UpdateError(Code::NoBoard, "no board in its loader answers on " + endpoint);
}

RomChip RomLoader::chip()
{
    RomChip chip;
    chip.name = chipName(esp_loader_get_target(&m->loader));
    if (!chip.isS3()) {
        return chip;
    }
    esp_loader_security_state_t state{};
    auto read_state = ESP_LOADER_ERROR_TIMEOUT;
    for (int i = 0; i < kAsks && read_state == ESP_LOADER_ERROR_TIMEOUT; ++i) {
        read_state = esp_loader_get_security_state(&m->loader, &state);
        m->rethrow();
    }
    m->need(read_state, "reading the security state");
    chip.secured = state.flash_encryption || state.secure_boot_v1 || state.secure_boot_v2 || state.secure_download_mode;
    if (chip.secured) {
        return chip;
    }
    std::array<uint8_t, 6> mac{};
    m->need(esp_loader_read_mac(&m->loader, mac.data()), "reading the MAC");
    chip.id = hex(mac);

    // Reading anything attaches the flash, which its size needs.
    (void)read(0, 4);
    uint32_t size = 0;
    if (esp_loader_flash_detect_size(&m->loader, &size) == ESP_LOADER_SUCCESS) {
        chip.flash_mb = static_cast<uint8_t>(std::min(size >> 20U, 255U));
    }
    m->rethrow();
    std::array<uint32_t, 2> words{};
    for (uint32_t i = 0; i < words.size(); ++i) {
        m->need(esp_loader_read_register(&m->loader, kEfuseBlock1 + 4 * (4 + i), &words[i]), "reading what PSRAM the chip has");
    }
    switch ((words[0] >> 3U & 3U) | (words[1] >> 19U & 1U) << 2U) {
    case 0: chip.psram = ""; break;
    case 1:
    case 3: chip.psram = "octal"; break; // 8 and 16 MB
    case 2: chip.psram = "quad"; break;  // 2 MB
    default: break;
    }
    return chip;
}

std::vector<uint8_t> RomLoader::read(uint32_t address, uint32_t size)
{
    std::vector<uint8_t> bytes(size);
    m->need(esp_loader_flash_read(&m->loader, bytes.data(), address, size), "reading the flash");
    return bytes;
}

void RomLoader::fast() { m->need(esp_loader_change_transmission_rate(&m->loader, kFastRate), "changing the rate"); }

bool RomLoader::holds(uint32_t address, std::span<const uint8_t> content)
{
    const auto size = padded(content.size());
    const auto md5 = md5Hex(content, size);
    const auto result = esp_loader_flash_verify_known_md5(&m->loader, address, size, md5.data());
    if (result == ESP_LOADER_ERROR_INVALID_MD5) {
        return false;
    }
    m->need(result, "comparing the flash");
    return true;
}

void RomLoader::write(uint32_t address, std::span<const uint8_t> content, const Progress &progress)
{
    esp_loader_flash_cfg_t job{};
    job.offset = address;
    job.image_size = padded(content.size());
    job.block_size = kBlock;
    m->need(esp_loader_flash_start(&m->loader, &job), "erasing the flash");
    for (size_t at = 0; at < job.image_size; at += kBlock) {
        m->checkCancel();
        std::array<uint8_t, kBlock> block{};
        block.fill(0xFF);
        const auto part = content.subspan(at, std::min<size_t>(kBlock, content.size() - at));
        std::ranges::copy(part, block.begin());
        m->need(esp_loader_flash_write(&m->loader, &job, block.data(), std::min<uint32_t>(kBlock, job.image_size - static_cast<uint32_t>(at))),
                "writing the flash");
        progress(at + part.size());
    }
    m->need(esp_loader_flash_finish(&m->loader, &job), "checking the flash");
}

void RomLoader::erase(uint32_t address, uint32_t size)
{
    m->checkCancel();
    m->need(esp_loader_flash_erase_region(&m->loader, address, size), "erasing the flash");
}

void RomLoader::restart() noexcept
{
    if (m->moved && m->port) {
        m->error = nullptr;
        (void)m->guarded([this] {
            m->port->reset(false);
            return ESP_LOADER_SUCCESS;
        });
    }
}
} // namespace drivelink::update
