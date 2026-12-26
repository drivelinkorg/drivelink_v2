// The F411 aux controller (README.md): the board file of the link the image
// is built for (aux_controller/D-20: SPI2, or I2C2 at 400 or 100 kHz), the runtime's seam
// Hal over the F411 BoardIo, aux_common's LinkSlave with the app's program
// handler (ENTER_BOOTLOADER resets into the bootloader, aux_controller/D-26), the SPI2
// slave or I2C2 target transport, and the runtime's link and stats tasks,
// beside the 9a console (identity and heartbeat lines on the USB CDC, the
// PC13 LED). The bootloader starts it at 0x0800C000 (aux_controller/D-25) and leaves a
// handoff the boot line prints.
//
// At boot every channel pin is as at reset and the driver enable (PA10) is
// driven low; nothing drives an output before DriveLink's CONFIGURE, START
// and a command. The link task feeds the IWDG once it runs; until then (and
// in an image whose link does not start) the console task does, so a hung
// link task resets the board within about a second.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <span>

#include "FreeRTOS.h"
#include "task.h"

#include "aux_f411/clock_plan.hpp"
#include "aux_f411/dfu_serial.hpp"
#include "aux_f411/session_seed.hpp"
#include "boards/blackpill.hpp"
#include "clocks.hpp"
#include "core_os/clock.hpp"
#include "core_os/device_identity.hpp"
#include "drivelink/aux_bootloader/shared_block.hpp"
#include "drivelink/aux_common/identity.hpp"
#include "drivelink/aux_common/program_handler.hpp"
#include "drivelink/aux_runtime/link_runner.hpp"
#include "drivelink/aux_runtime/seam_hal.hpp"
#include "drivelink/aux_runtime/stats_task.hpp"
#include "drivelink/aux_runtime/stm32_adapters.hpp"
#include "drivelink/link.hpp"
#include "board_pins.hpp"
#include "f411_board_io.hpp"
#include "runtime_transport.hpp"
#include "session_noise.hpp"
#include "shared_region.hpp"
#if !defined(DRIVELINK_F411_LINK_IMAGE)
#error "DRIVELINK_F411_LINK_IMAGE names the image's link (CMakeLists.txt, DRIVELINK_F411_LINK)"
#elif DRIVELINK_F411_LINK_IMAGE == 0
#include "spi_transport.hpp"
#else
#include "i2c_transport.hpp"
#endif
#include "stm32_core_os/clock.hpp"
#include "stm32_core_os/priorities.hpp"
#include "stm32_core_os/timer_service.hpp"
#include "stm32_device.h"
#include "stm32_gpio/gpio.hpp"
#include "stm32_iwdg/iwdg.hpp"
#include "stm32_module_adapters/adapters.hpp"
#include "stm32_tim/timer.hpp"
#include "stm32_usb/usb_cdc.hpp"
#include "stoppable_task.hpp"
#include "tick_util.hpp"
#include "tusb.h"

extern "C" {
// The FreeRTOS heap (configAPPLICATION_ALLOCATED_HEAP); malloc and free wrap to it.
alignas(8) uint8_t ucHeap[configTOTAL_HEAP_SIZE];
[[noreturn]] void auxF411Fault();
}

namespace {

namespace ac = drivelink::aux_common;
namespace ar = drivelink::aux_runtime;
namespace link = drivelink::protocol::aux_link;
namespace hw = drivelink::hwcaps;
namespace boot = drivelink::aux_bootloader;

using aux_f411::kLed;
using aux_f411::kLedOn;

/// The link this image runs (aux_controller/D-20), from the CMake cache variable
/// DRIVELINK_F411_LINK.
constexpr auto kLinkImage = static_cast<aux_f411::blackpill::LinkImage>(DRIVELINK_F411_LINK_IMAGE);

/// The IWDG's timeout at the fastest LSI the datasheet allows (DS10314 fLSI
/// max 47 kHz): the real timeout is 1 s or longer (about 2.8 s at the
/// slowest, 17 kHz). The link task feeds it on every wake (1 kHz); the
/// console task every 250 ms while the link task doesn't.
constexpr uint32_t kIwdgTimeoutMs = 1000u;
constexpr uint32_t kLsiMaxHz = 47'000u;
constexpr auto kIwdgSetting = stm32_iwdg::settingFor(kIwdgTimeoutMs, kLsiMaxHz);
static_assert(kIwdgSetting.has_value());

constexpr uint32_t kTickMs = 250u;
constexpr uint32_t kTicksPerHeartbeat = 4u; // one line a second
/// snprintf for the boot line (with the bootloader's handoff) and the 9a
/// lines; 3 KiB left 924 B free in 10a B1 (below the 1 KiB floor).
constexpr uint32_t kConsoleStackBytes = 4096u;
/// The bench `hang` image stops feeding the IWDG after this many heartbeats
/// and starts no link.
[[maybe_unused]] constexpr uint32_t kHangAfterHeartbeats = 3u;

/// The link task (aux_runtime::LinkRunner):
/// - stack: LinkSlave's frame handling and the Hal's channel opens at START
///   run on it; 6 KiB as on the S3 (where 4 KiB closed-loop START left
///   about 1.5 KiB), checked in the stats line (`stack_free link=`).
/// - priority: the H723's link priority (25), below USB (26) and the timer
///   service (30), above everything else here, so an exchange is serviced
///   before the next one.
/// - poll: 1 kHz, the watchdog and reversal resolution between exchanges;
///   the TIM5 timer service's periodic floor is 500 µs.
constexpr ar::LinkRunner::Config kLinkConfig{
    .stack_bytes = 6144, .priority = stm32_core_os::priority::kLink, .poll_hz = 1000, .core_id = 0};
/// The stats task: every 5 s, vsnprintf with many arguments (4 KiB as on
/// the S3), at the console's priority.
constexpr ar::StatsTask::Config kStatsConfig{
    .period_ms = 5000, .stack_bytes = 4096, .priority = stm32_core_os::priority::kMain, .core_id = 0};
/// ADC conversions hashed into the session id (aux_controller/D-13).
constexpr size_t kNoiseSamples = 16;

/// DWT cycles from reset through the crystal and PLL start-up.
uint32_t s_clock_cycles = 0;
/// The bootloader's handoff for the boot line, taken at boot (valid: it
/// checked out).
boot::Handoff s_handoff;
bool s_have_handoff = false;

/// ENTER_BOOTLOADER (aux_controller/D-26): once its answer is acked, the request word in
/// the shared block and a reset (every output to its reset state); the
/// bootloader then holds (Requested).
class F411BootloaderEntry final : public ac::BootloaderEntry {
public:
    void enterBootloader() override
    {
        boot::setRequest(aux_f411::sharedBlock(), boot::Request::Enter);
        __DSB();
        NVIC_SystemReset();
    }
};

const aux_f411::F411Board &board()
{
    static const aux_f411::F411Board b = aux_f411::blackpill::boardFor(kLinkImage);
    return b;
}

ar::stm32::CdcLineSink &sink()
{
    static ar::stm32::CdcLineSink s;
    return s;
}

aux_f411::F411BoardIo &boardIo()
{
    static aux_f411::F411BoardIo io(board(), sink());
    return io;
}

ar::stm32::IwdgTaskWatchdog &watchdog()
{
    static ar::stm32::IwdgTaskWatchdog w;
    return w;
}

ar::stm32::Stm32RunnerLog &runnerLog()
{
    static ar::stm32::Stm32RunnerLog log(sink());
    return log;
}

template <std::size_t N>
class Line {
public:
    void text(const char* s) noexcept
    {
        while (*s != '\0') {
            put(*s++);
        }
    }

    void decimal(uint32_t value) noexcept
    {
        std::array<char, 10> digits{};
        std::size_t count = 0;
        do {
            digits[count++] = static_cast<char>('0' + value % 10u);
            value /= 10u;
        } while (value != 0u);
        while (count > 0) {
            put(digits[--count]);
        }
    }

    std::span<const uint8_t> end() noexcept
    {
        put('\r');
        put('\n');
        return {m_buf.data(), m_len};
    }

private:
    void put(char c) noexcept
    {
        if (m_len < N) {
            m_buf[m_len++] = static_cast<uint8_t>(c);
        }
    }

    std::array<uint8_t, N> m_buf{};
    std::size_t m_len = 0;
};

std::array<uint8_t, aux_f411::kUidBytes> uidBytes()
{
    const auto& id = core_os::deviceIdentity();
    std::array<uint8_t, aux_f411::kUidBytes> uid{};
    for (std::size_t i = 0; i < uid.size(); ++i) {
        uid[i] = id.id[i];
    }
    return uid;
}

std::span<const uint8_t> identityLine(Line<160>& line) noexcept
{
    const auto& id = core_os::deviceIdentity();
    const auto uid = uidBytes();
    std::array<char, 2 * aux_f411::kUidBytes + 1> uid_hex{};
    constexpr char hex[] = "0123456789abcdef";
    for (std::size_t i = 0; i < uid.size(); ++i) {
        uid_hex[2 * i] = hex[uid[i] >> 4];
        uid_hex[2 * i + 1] = hex[uid[i] & 15];
    }
    const auto serial = aux_f411::dfuSerial(uid);
    line.text("DriveLink aux F411 version=");
    line.text(id.firmware_version);
    line.text(" build=");
    line.text(id.build_id.data());
    line.text(" uid=");
    line.text(uid_hex.data());
    line.text(" dfu_serial=");
    line.text(serial.data());
    return line.end();
}

std::span<const uint8_t> heartbeatLine(Line<160>& line) noexcept
{
    const auto now_ms = static_cast<uint32_t>(core_os::nowUs() / 1000);
    line.text("heartbeat up_ms=");
    line.decimal(now_ms);
    line.text(" heap_free=");
    line.decimal(static_cast<uint32_t>(xPortGetFreeHeapSize()));
    line.text(" stack_free console=");
    line.decimal(static_cast<uint32_t>(uxTaskGetStackHighWaterMark(nullptr) * sizeof(StackType_t)));
    line.text(" usb_cdc=");
    line.decimal(stm32_usb::usbStackFreeBytes());
    line.text(" timer_service=");
    line.decimal(stm32_core_os::timerServiceStackFreeBytes());
    line.text(" idle=");
    line.decimal(static_cast<uint32_t>(uxTaskGetStackHighWaterMark(xTaskGetIdleTaskHandle()) * sizeof(StackType_t)));
    return line.end();
}

/// What the boot line prints (set once the link is up, or why not).
struct BootState {
    bool link_started = false;
    const char *link_note = "not started";
    uint8_t node_id = 0;
    uint8_t straps = 0;
    uint16_t session_id = 0;
    ac::SlaveIdentity identity;
};

BootState &bootState()
{
    static BootState s;
    return s;
}

/// The bootloader's handoff, after the boot line's own fields: the raw
/// RCC_CSR of the boot that checked the app, whether the reset window or a
/// hold led to this start and whether it installed the image, the SHA-256
/// check's time and the bootloader's version.
void handoffText(std::array<char, 160> &text)
{
    if (!s_have_handoff) {
        (void)std::snprintf(text.data(), text.size(), " bootloader=none");
        return;
    }
    const boot::Handoff &h = s_handoff;
    (void)std::snprintf(text.data(), text.size(),
                        " boot_csr=0x%08lx window=%u requested=%u installed=%u sha_us=%lu image_bytes=%lu "
                        "bootloader=%lu.%lu.%lu",
                        static_cast<unsigned long>(h.rcc_csr), (h.flags & boot::handoff_flag::kWindow) != 0U ? 1U : 0U,
                        (h.flags & boot::handoff_flag::kRequested) != 0U ? 1U : 0U,
                        (h.flags & boot::handoff_flag::kInstalled) != 0U ? 1U : 0U,
                        static_cast<unsigned long>(h.sha_us), static_cast<unsigned long>(h.image_size),
                        static_cast<unsigned long>(h.version >> 16), static_cast<unsigned long>((h.version >> 8) & 0xFFU),
                        static_cast<unsigned long>(h.version & 0xFFU));
}

std::span<const uint8_t> bootLine(std::array<char, 360> &buf)
{
    const BootState &s = bootState();
    const aux_f411::F411Board &b = board();
    const bool spi = b.board.transport == link::Transport::Spi;
    // The I2C images add the clock they assume (DriveLink's `bus.i2c`
    // clock_hz); the SPI image's line is as in 9c.
    std::array<char, 24> clock{};
    if (!spi) {
        (void)std::snprintf(clock.data(), clock.size(), " i2c_hz=%lu", static_cast<unsigned long>(b.i2c.clock_hz));
    }
    std::array<char, 160> handoff{};
    handoffText(handoff);
    const int n = std::snprintf(buf.data(), buf.size() - 2U,
                                "aux boot board=%s transport=%s node_id=0x%02x straps=0x%x%s session=0x%04x "
                                "version=%u.%u.%u build_id=%08lx link=%s%s",
                                b.name, spi ? "spi" : "i2c", s.node_id, s.straps, clock.data(), s.session_id,
                                s.identity.fw_major, s.identity.fw_minor, s.identity.fw_patch,
                                static_cast<unsigned long>(s.identity.build_id), s.link_note, handoff.data());
    std::size_t len = n < 0 ? 0U : std::min(static_cast<std::size_t>(n), buf.size() - 3U);
    buf[len++] = '\r';
    buf[len++] = '\n';
    return {reinterpret_cast<const uint8_t *>(buf.data()), len};
}

/// The build id's first four bytes (the GNU build ID note, 9a's `build=`).
uint32_t buildId32()
{
    const auto &id = core_os::deviceIdentity();
    uint32_t value = 0;
    for (std::size_t i = 0; i < 8; ++i) {
        const char c = id.build_id[i];
        const uint32_t digit = c >= '0' && c <= '9' ? static_cast<uint32_t>(c - '0')
                               : c >= 'a' && c <= 'f' ? static_cast<uint32_t>(c - 'a' + 10)
                                                      : 0U;
        value = (value << 4U) | digit;
    }
    return value;
}

ac::SlaveIdentity makeIdentity(uint32_t usb_start_us)
{
    ac::SlaveIdentity id;
    const auto &device = core_os::deviceIdentity();
    ac::Version v;
    if (!ac::parseVersion(device.firmware_version, v)) {
        runnerLog().warning("firmware version is not MAJOR.MINOR.PATCH");
    }
    id.fw_major = v.major;
    id.fw_minor = v.minor;
    id.fw_patch = v.patch;
    id.build_id = buildId32();
    id.mcu = link::McuKind::Stm32f411;
    const auto uid = uidBytes();
    std::copy(uid.begin(), uid.end(), id.unique_id.begin());
    id.unique_id_len = static_cast<uint8_t>(uid.size());

    std::array<uint16_t, kNoiseSamples> noise{};
    const std::size_t sampled = aux_f411::sampleAdcNoise(noise);
    id.session_id =
        aux_f411::takeSessionId({std::span<const uint16_t>(noise.data(), sampled), s_clock_cycles, usb_start_us, uid});
    // Both transports' buffers hold the link's longest frames.
    id.max_command_bytes = static_cast<uint16_t>(link::kMaxCommandFrameBytes);
    id.max_state_bytes = static_cast<uint16_t>(link::kMaxStateFrameBytes);
    return id;
}

/// The Hal, LinkSlave, the transport, the link and stats tasks. Called once
/// from the console task after USB started (its start time is noise for
/// the session id). Returns false when the link does not run.
[[maybe_unused]] bool startLink(uint32_t usb_start_us)
{
    BootState &state = bootState();
    const aux_f411::F411Board &b = board();
    stm32_tim::setClocks(aux_f411::kClocks.apb1_tim_hz, aux_f411::kClocks.apb2_tim_hz);
    stm32_module_adapters::setMcu(*b.board.hardware->mcu);
    for (const auto &reserved : b.board.hardware->reserved_units) {
        if (reserved.peripheral == hw::PeripheralKind::Timer) {
            stm32_tim::reserve(reserved.unit); // TIM5, the system clock
        }
    }

    static ar::SeamHal hal(boardIo());
    state.identity = makeIdentity(usb_start_us);
    static F411BootloaderEntry entry;
    static ac::AppProgramHandler program(entry);
    static ac::LinkSlave slave(b.board, state.identity, hal, &program);
    const ac::BoardError board_error = slave.init(ar::linkTime(core_os::nowUs()));
    state.node_id = slave.nodeId();
    state.straps = hal.readStraps();
    state.session_id = state.identity.session_id;
    if (board_error != ac::BoardError::None) {
        // No link: every output stays off, the console keeps the IWDG fed.
        state.link_note = "board_check_failed";
        runnerLog().error("board check failed: the link does not start", static_cast<core_os::Err>(board_error));
        return false;
    }

#if DRIVELINK_F411_LINK_IMAGE == 0
    static aux_f411::RuntimeTransport<aux_f411::SpiTransport> transport(b.spi);
#else
    static aux_f411::RuntimeTransport<aux_f411::I2cTransport> transport(b.i2c, aux_f411::kClocks.pclk1_hz);
#endif
    static ar::stm32::Stm32WakeTimer poll_timer;
    static ar::stm32::Stm32WakeTimer control_timer;
    static ar::LinkRunner runner(slave, transport, kLinkConfig,
                                 ar::LinkRunner::Adapters{.poll_timer = poll_timer,
                                                          .control_timer = control_timer,
                                                          .watchdog = watchdog(),
                                                          .log = runnerLog()});
    if (runner.start() != core_os::kOk) {
        state.link_note = "runner_failed";
        return false;
    }
    // The STM32 TaskTimer binds its task once it runs (runtime README).
    if (poll_timer.startDeferred() != core_os::kOk) {
        runnerLog().error("poll timer", -1);
    }
    state.link_started = true;
    state.link_note = "started";
    static ar::StatsTask stats(runner, transport, ar::HalCounters{hal.writeErrors(), hal.openFailures()}, sink(),
                               kStatsConfig);
    const core_os::Err err = stats.start();
    if (err != core_os::kOk) {
        runnerLog().error("stats task", err);
    }
    return true;
}

rtos_util::StoppableTask s_console;

/// The console task's body. It never returns.
void consoleTask()
{
    const auto transport = stm32_usb::startUsbCdc();
    if (!transport) {
        auxF411Fault();
    }
    sink().attach(*transport);
#if !defined(DRIVELINK_F411_BENCH_HANG)
    (void)startLink(static_cast<uint32_t>(core_os::nowUs()));
#endif
    // An identity line on each new USB connection and whenever a host opens
    // the CDC port (DTR rising), because Windows' usbser.sys drains CDC IN
    // frames sent before a terminal opens the port; the boot line and any
    // start-up error follow it.
    bool identity_sent = false;
    bool last_dtr = false;
    drivelink::link::Connection identity_connection = 0;
    bool led = true;
    uint32_t heartbeats = 0;
    TickType_t wake = xTaskGetTickCount();
    for (uint32_t tick = 0;; ++tick) {
        vTaskDelayUntil(&wake, rtos_util::msToTicksCeil(kTickMs));
#if defined(DRIVELINK_F411_BENCH_HANG)
        if (heartbeats < kHangAfterHeartbeats) {
            stm32_iwdg::feed();
        }
#else
        watchdog().feedFallback();
#endif
        if (tick % 2u == 0u) {
            led = !led;
            stm32_gpio::write(kLed, led ? kLedOn : !kLedOn);
        }
        const auto connection = transport->connection();
        const bool dtr = tud_cdc_connected();
        if (transport->isOpen(connection) &&
            (!identity_sent || connection != identity_connection || (dtr && !last_dtr))) {
            Line<160> line;
            identity_sent = sink().writeRaw(connection, identityLine(line)) == drivelink::link::WriteStatus::Accepted;
            identity_connection = connection;
            if (identity_sent) {
                std::array<char, 360> boot{};
                (void)sink().writeRaw(connection, bootLine(boot));
                runnerLog().replay();
            }
        }
        last_dtr = dtr;
        if (tick % kTicksPerHeartbeat == kTicksPerHeartbeat - 1u) {
            Line<160> line;
            (void)sink().writeRaw(connection, heartbeatLine(line));
            ++heartbeats;
        }
    }
}

/// The bootloader starts the app straight after a reset, but a start by ROM
/// DFU's Go (AN2606) would leave its interrupts, SysTick and priority
/// grouping as it set them; start from a known state.
void quietCore()
{
    __disable_irq();
    SysTick->CTRL = 0u;
    for (std::size_t i = 0; i < std::size(NVIC->ICER); ++i) {
        NVIC->ICER[i] = 0xFFFF'FFFFu;
        NVIC->ICPR[i] = 0xFFFF'FFFFu;
    }
    NVIC_SetPriorityGrouping(0u); // every priority bit preempts (FreeRTOS)
    __enable_irq();
}

/// The cycle counter from here through initClocks(): the crystal's and the
/// PLL's start-up times vary from boot to boot (aux_controller/D-13).
void startCycleCount()
{
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CYCCNT = 0;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
}

} // namespace

int main()
{
    quietCore();
    boot::SharedBlock &shared = aux_f411::sharedBlock();
    s_have_handoff = boot::readHandoff(shared, s_handoff);
    boot::clearHandoff(shared);
    startCycleCount();
    if (!aux_f411::initClocks()) {
        aux_f411::clockFailureLoop();
    }
    s_clock_cycles = DWT->CYCCNT;
    // The driver enable low and the straps read before anything else runs.
    boardIo().init();
    (void)core_os::deviceIdentity(); // before USB asks for its serial string
    stm32_gpio::setOutput(kLed, !kLedOn);
    // NOLINTNEXTLINE(bugprone-unchecked-optional-access): the static_assert at its definition checks it
    if (!stm32_iwdg::start(*kIwdgSetting) ||
        !stm32_core_os::startClock(aux_f411::kClocks.apb1_tim_hz) ||
        !stm32_core_os::startTimerService() ||
        s_console.start("console", kConsoleStackBytes, stm32_core_os::priority::kMain, consoleTask) != 0) {
        auxF411Fault();
    }
    vTaskStartScheduler();
    auxF411Fault();
}
