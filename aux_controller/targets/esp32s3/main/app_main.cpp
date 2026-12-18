// The ESP32-S3 aux controller (README.md): the board file picked in Kconfig,
// the runtime's seam Hal over the S3 BoardIo, aux_common's LinkSlave, the
// board's slave driver, and the runtime's link and stats tasks. At boot every channel pin is as at reset and the driver enable low;
// nothing drives an output before DriveLink's CONFIGURE, START and a command.

#include <algorithm>
#include <cinttypes>
#include <cstdint>
#include <cstring>

#include "drivelink/aux_common/identity.hpp"
#include "boards/devkit.hpp"
#include "core_os/types.hpp"
#include "drivelink/aux_runtime/idf_adapters.hpp"
#include "drivelink/aux_runtime/link_runner.hpp"
#include "drivelink/aux_runtime/seam_hal.hpp"
#include "drivelink/aux_runtime/stats_task.hpp"
#include "driver/gpio.h"
#include "esp_app_desc.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "i2c_slave.hpp"
#include "s3_board_io.hpp"
#include "sdkconfig.h"
#include "spi_slave.hpp"

namespace {

const char *const TAG = "aux";
namespace ac = drivelink::aux_common;
namespace ar = drivelink::aux_runtime;
namespace link = drivelink::protocol::aux_link;

// The last boot's session id, kept across a software or watchdog reset by
// RTC memory (garbage after power-on: the magic tells).
constexpr uint32_t kSessionMagic = 0xA5E55101U;
RTC_NOINIT_ATTR uint32_t s_session_magic;
RTC_NOINIT_ATTR uint16_t s_last_session;

const aux_s3::S3Board &board()
{
#if CONFIG_AUX_S3_BOARD_DEVKIT_I2C
    static_assert(CONFIG_AUX_S3_I2C_CLOCK_HZ >= aux_s3::devkit::kI2cMinClockHz &&
                  CONFIG_AUX_S3_I2C_CLOCK_HZ <= aux_s3::devkit::kI2cMaxClockHz);
    static const aux_s3::S3Board b = aux_s3::devkit::devkitI2c(CONFIG_AUX_S3_I2C_CLOCK_HZ);
#else
    static const aux_s3::S3Board b = aux_s3::devkit::devkitSpi();
#endif
    return b;
}

ac::SlaveIdentity makeIdentity()
{
    ac::SlaveIdentity id;
    const esp_app_desc_t *app = esp_app_get_description();
    ac::Version v;
    if (!ac::parseVersion(app->version, v)) {
        ESP_LOGW(TAG, "app version '%s' is not MAJOR.MINOR.PATCH", app->version);
    }
    id.fw_major = v.major;
    id.fw_minor = v.minor;
    id.fw_patch = v.patch;
    id.build_id = (static_cast<uint32_t>(app->app_elf_sha256[0]) << 24U) |
                  (static_cast<uint32_t>(app->app_elf_sha256[1]) << 16U) |
                  (static_cast<uint32_t>(app->app_elf_sha256[2]) << 8U) | app->app_elf_sha256[3];
    id.mcu = link::McuKind::Esp32s3;
    uint8_t mac[6] = {};
    if (esp_efuse_mac_get_default(mac) == ESP_OK) {
        std::memcpy(id.unique_id.data(), mac, sizeof(mac));
        id.unique_id_len = sizeof(mac);
    }
    const uint16_t previous = s_session_magic == kSessionMagic ? s_last_session : 0;
    id.session_id = ac::nextSessionId(previous, esp_random());
    s_last_session = id.session_id;
    s_session_magic = kSessionMagic;
    // I2C also needs room in each direction for an announced mailbox frame.
    constexpr size_t i2c_limit = aux_s3::I2cSlave::kBufferBytes - link::kMailboxFrameBytes;
    const bool spi = board().board.transport == link::Transport::Spi;
    id.max_command_bytes = static_cast<uint16_t>(spi ? link::kMaxCommandFrameBytes :
        std::min(link::kMaxCommandFrameBytes, i2c_limit));
    id.max_state_bytes = static_cast<uint16_t>(spi ? link::kMaxStateFrameBytes :
        std::min(link::kMaxStateFrameBytes, i2c_limit));
    return id;
}

} // namespace

extern "C" void app_main(void)
{
    const aux_s3::S3Board &b = board();
    const bool spi = b.board.transport == link::Transport::Spi;

    // The GPIO interrupt service (SPI's NSS edges), its handlers in IRAM.
    esp_err_t err = gpio_install_isr_service(ESP_INTR_FLAG_IRAM);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "GPIO interrupt service: %s", esp_err_to_name(err));
        return;
    }

    static aux_s3::S3BoardIo board_io(b);
    err = board_io.init();
    if (err != ESP_OK) {
        return;
    }
    static ar::SeamHal hal(board_io);
    static const ac::SlaveIdentity identity = makeIdentity();
    static ac::LinkSlave slave(b.board, identity, hal);
    const ac::BoardError board_error = slave.init(ar::linkTime(esp_timer_get_time()));
    ESP_LOGI(TAG, "board %s, %s, node id 0x%02x (straps 0x%x), session 0x%04x, fw %u.%u.%u (%s), build %08" PRIx32,
             b.name, spi ? "SPI" : "I2C", slave.nodeId(), hal.readStraps(), identity.session_id, identity.fw_major,
             identity.fw_minor, identity.fw_patch, esp_app_get_description()->version, identity.build_id);
    if (board_error != ac::BoardError::None) {
        // No link: every output stays off.
        ESP_LOGE(TAG, "board check failed (%u): the link does not start", static_cast<unsigned>(board_error));
        return;
    }

    static aux_s3::SpiSlave spi_slave(b.spi);
    static aux_s3::I2cSlave i2c_slave(b.i2c);
    ar::Transport &transport = spi ? static_cast<ar::Transport &>(spi_slave) : i2c_slave;
    if (spi) {
        ESP_LOGI(TAG, "SPI slave: CS %u MOSI %u SCLK %u MISO %u, mode %u", b.spi.cs, b.spi.mosi, b.spi.sclk,
                 b.spi.miso, b.spi.mode);
    } else {
        ESP_LOGI(TAG, "I2C slave: port %u SDA %u SCL %u, address 0x%02x, %" PRIu32 " Hz assumed", b.i2c.port,
                 b.i2c.sda, b.i2c.scl, slave.nodeId(), b.i2c.clock_hz);
    }

    // From here on only warnings and errors log. Channel opens and closes run
    // on the link task, and the firmware HALs log a line at INFO for each:
    // on the UART console that would stall the link ~10 ms a line and trip
    // the aux watchdog at START. The stats lines use printf.
    esp_log_level_set("*", ESP_LOG_WARN);

    static ar::idf::IdfWakeTimer poll_timer;
    static ar::idf::IdfWakeTimer control_timer;
    static ar::idf::IdfTaskWatchdog watchdog;
    static ar::idf::IdfRunnerLog runner_log("aux_link");
    static ar::LinkRunner runner(slave, transport,
                                 ar::LinkRunner::Config{.stack_bytes = CONFIG_AUX_S3_LINK_TASK_STACK,
                                                        .priority = CONFIG_AUX_S3_LINK_TASK_PRIORITY,
                                                        .poll_hz = CONFIG_AUX_S3_POLL_HZ,
                                                        .core_id = CONFIG_AUX_S3_LINK_TASK_CORE},
                                 ar::LinkRunner::Adapters{.poll_timer = poll_timer,
                                                          .control_timer = control_timer,
                                                          .watchdog = watchdog,
                                                          .log = runner_log});
    if (runner.start() != ESP_OK) {
        return;
    }
#if CONFIG_AUX_S3_STATS_LOG
    static ar::idf::StdoutLineSink stats_sink;
    static ar::StatsTask stats(runner, transport, ar::HalCounters{hal.writeErrors(), hal.openFailures()}, stats_sink,
                               ar::StatsTask::Config{.period_ms = CONFIG_AUX_S3_STATS_PERIOD_MS});
    err = stats.start();
    if (err != ESP_OK) {
        ESP_LOGE("aux_stats", "stats task: %s", esp_err_to_name(err));
    }
#endif
}
