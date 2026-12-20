// The F411 skeleton's entry point: clocks, the TIM5 microsecond clock and
// timer service, the IWDG, the FreeRTOS scheduler and the shared USB CDC,
// with one console task that prints the identity line and a heartbeat and
// blinks the PC13 LED. The console task feeds the IWDG, so a task that hangs
// the scheduler (or the bench `hang` image) resets the board. No pin but the
// LED and USB (PA11, PA12) is touched.

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>

#include "FreeRTOS.h"
#include "task.h"

#include "aux_f411/clock_plan.hpp"
#include "aux_f411/dfu_serial.hpp"
#include "clocks.hpp"
#include "core_os/clock.hpp"
#include "core_os/device_identity.hpp"
#include "drivelink/link.hpp"
#include "stm32_core_os/clock.hpp"
#include "stm32_core_os/priorities.hpp"
#include "stm32_core_os/timer_service.hpp"
#include "stm32_device.h"
#include "stm32_gpio/gpio.hpp"
#include "stm32_iwdg/iwdg.hpp"
#include "stm32_usb/usb_cdc.hpp"
#include "tusb.h"

extern "C" {
// The FreeRTOS heap (configAPPLICATION_ALLOCATED_HEAP); malloc and free wrap to it.
alignas(8) uint8_t ucHeap[configTOTAL_HEAP_SIZE];
[[noreturn]] void auxF411Fault();
}

namespace {

/// The Black Pill's user LED: PC13, lit when driven low (WeAct schematic).
constexpr stm32_gpio::Pin kLed{2, 13};
constexpr bool kLedOn = false;

/// The IWDG's timeout at the fastest LSI the datasheet allows (DS10314 fLSI
/// max 47 kHz): the real timeout is 1 s or longer (about 2.8 s at the
/// slowest, 17 kHz). The console task feeds it every 250 ms.
constexpr uint32_t kIwdgTimeoutMs = 1000u;
constexpr uint32_t kLsiMaxHz = 47'000u;
constexpr auto kIwdgSetting = stm32_iwdg::settingFor(kIwdgTimeoutMs, kLsiMaxHz);
static_assert(kIwdgSetting.has_value());

constexpr uint32_t kTickMs = 250u;
constexpr uint32_t kTicksPerHeartbeat = 4u; // one line a second
constexpr uint32_t kConsoleStackBytes = 2048u;
/// The bench `hang` image stops feeding the IWDG after this many heartbeats.
[[maybe_unused]] constexpr uint32_t kHangAfterHeartbeats = 3u;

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

std::span<const uint8_t> identityLine(Line<160>& line) noexcept
{
    const auto& id = core_os::deviceIdentity();
    std::array<uint8_t, aux_f411::kUidBytes> uid{};
    std::array<char, 2 * aux_f411::kUidBytes + 1> uid_hex{};
    constexpr char hex[] = "0123456789abcdef";
    for (std::size_t i = 0; i < uid.size(); ++i) {
        uid[i] = id.id[i];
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

void consoleTask(void*)
{
    const auto transport = stm32_usb::startUsbCdc();
    if (!transport) {
        auxF411Fault();
    }
    // An identity line on each new USB connection and whenever a host opens
    // the CDC port (DTR rising), because Windows' usbser.sys drains CDC IN
    // frames sent before a terminal opens the port.
    bool identity_sent = false;
    bool last_dtr = false;
    drivelink::link::Connection identity_connection = 0;
    bool led = true;
    uint32_t heartbeats = 0;
    TickType_t wake = xTaskGetTickCount();
    for (uint32_t tick = 0;; ++tick) {
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(kTickMs));
#if defined(DRIVELINK_F411_BENCH_HANG)
        if (heartbeats < kHangAfterHeartbeats) {
            stm32_iwdg::feed();
        }
#else
        stm32_iwdg::feed();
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
            identity_sent = transport->writeFor(connection, identityLine(line)) ==
                            drivelink::link::WriteStatus::Accepted;
            identity_connection = connection;
        }
        last_dtr = dtr;
        if (tick % kTicksPerHeartbeat == kTicksPerHeartbeat - 1u) {
            Line<160> line;
            (void)transport->writeFor(connection, heartbeatLine(line));
            ++heartbeats;
        }
    }
}

/// No crystal, PLL or voltage scale, or rates other than the plan's (initClocks
/// has fallen back to the HSI): blink the LED fast on the HSI forever,
/// with no USB and no watchdog, so the board shows it is alive but stuck.
[[noreturn]] void clockFailureLoop()
{
    stm32_gpio::setOutput(kLed, !kLedOn);
    for (bool on = true;; on = !on) {
        stm32_gpio::write(kLed, on ? kLedOn : !kLedOn);
        for (uint32_t i = 0; i < 400'000u; ++i) {
            __NOP();
        }
    }
}

/// ROM DFU's Go leaves its interrupts, SysTick and priority grouping as it
/// set them (AN2606); start from a known state.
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

} // namespace

int main()
{
    quietCore();
    if (!aux_f411::initClocks()) {
        clockFailureLoop();
    }
    (void)core_os::deviceIdentity(); // before USB asks for its serial string
    stm32_gpio::setOutput(kLed, !kLedOn);
    if (!stm32_iwdg::start(*kIwdgSetting) ||
        !stm32_core_os::startClock(aux_f411::kClocks.apb1_tim_hz) ||
        !stm32_core_os::startTimerService() ||
        xTaskCreate(consoleTask, "console", kConsoleStackBytes / sizeof(StackType_t), nullptr,
                    stm32_core_os::priority::kMain, nullptr) != pdPASS) {
        auxF411Fault();
    }
    vTaskStartScheduler();
    auxF411Fault();
}
