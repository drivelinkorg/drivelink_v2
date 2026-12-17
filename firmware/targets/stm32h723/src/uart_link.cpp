// The host link's UART transport (M14): a drivelink::link::ByteTransport over
// the stm32_usart driver. The driver's interrupt gives a binary semaphore the
// link's RX worker waits on; TX is nonblocking (WouldBlock while the ring is
// full), and drain() waits for the shift register in one-tick steps.

#include "uart_link.hpp"

#include <atomic>

#include "FreeRTOS.h"
#include "semphr.h"
#include "task.h"

#include "drivelink/hwcaps/gen/boards.hpp"
#include "drivelink/hwcaps/mcu.hpp"
#include "stm32_gpio/gpio.hpp"
#include "stm32_usart/usart.hpp"
#include "tick_util.hpp"

namespace target_stm32h723 {
namespace {

namespace link = drivelink::link;
namespace hw = drivelink::hwcaps;

struct Wiring {
    uint8_t unit = 0;
    uint8_t tx_af = 0;
    uint8_t rx_af = 0;
};

/// The unit both pins join, with each pin's alternate function.
bool findWiring(uint8_t tx_pin, uint8_t rx_pin, Wiring& out)
{
    const hw::Mcu& mcu = *hw::kBoardWeactMiniStm32h723.mcu;
    const hw::PinDesc* tx = hw::findPin(mcu, tx_pin);
    const hw::PinDesc* rx = hw::findPin(mcu, rx_pin);
    if (tx == nullptr || rx == nullptr) {
        return false;
    }
    for (const hw::PinAltFunc& t : tx->alt_funcs) {
        if (t.fn != hw::PinFunction::UartTx || t.peripheral != hw::PeripheralKind::Uart) {
            continue;
        }
        const hw::PinAltFunc* r = hw::findAltFunc(*rx, hw::PinFunction::UartRx, t.unit, hw::PeripheralKind::Uart);
        if (r != nullptr && stm32_usart::findUnit(t.unit) != nullptr) {
            out = {t.unit, t.alt_func, r->alt_func};
            return true;
        }
    }
    return false;
}

class UartLink;
std::atomic<UartLink*> g_open{nullptr};

class UartLink final : public link::ByteTransport {
public:
    UartLink(uint8_t tx_pin, uint8_t rx_pin, const Wiring& wiring)
        : m_tx(stm32_gpio::fromCode(tx_pin)), m_rx(stm32_gpio::fromCode(rx_pin)), m_wiring(wiring)
    {
    }

    ~UartLink() override
    {
        UartLink* self = this;
        (void)g_open.compare_exchange_strong(self, nullptr);
        m_usart.close();
        if (m_pins_set) {
            stm32_gpio::setAnalog(m_tx);
            stm32_gpio::setAnalog(m_rx);
        }
        vSemaphoreDelete(m_rx_event);
    }

    int32_t open(uint32_t baud)
    {
        if (m_rx_event == nullptr) {
            return stm32_usart::kErrInvalidArg;
        }
        const int32_t err = m_usart.open(m_wiring.unit, baud, &UartLink::configurePins, this, &UartLink::wake, this);
        if (err == stm32_usart::kOk) {
            g_open.store(this, std::memory_order_release);
        }
        return err;
    }

    link::ReceiveEvent waitForReceive(uint32_t timeout_ms) override
    {
        if (const auto event = takeEvent(); event != link::ReceiveEvent::Wake) {
            return event;
        }
        // Rounded up: a short wait must not become a zero-tick poll (10 ms ticks).
        (void)xSemaphoreTake(m_rx_event, rtos_util::msToTicksCeil(timeout_ms));
        return takeEvent();
    }

    size_t read(std::span<uint8_t> bytes) override { return m_usart.read(bytes); }

    bool write(std::span<const uint8_t> bytes) override { return m_usart.write(bytes); }

    link::WriteStatus writeFor(link::Connection token, std::span<const uint8_t> bytes) override
    {
        if (token != connection()) {
            return link::WriteStatus::Invalidated;
        }
        if (bytes.size() > stm32_usart::kTxRingBytes) {
            return link::WriteStatus::Failed;
        }
        return m_usart.write(bytes) ? link::WriteStatus::Accepted : link::WriteStatus::WouldBlock;
    }

    link::Result drain(uint32_t timeout_ms) override
    {
        const TickType_t start = xTaskGetTickCount();
        const TickType_t limit = rtos_util::msToTicksCeil(timeout_ms);
        while (!m_usart.txIdle()) {
            if (xTaskGetTickCount() - start >= limit) {
                return link::Result::Timeout;
            }
            vTaskDelay(1);
        }
        return link::Result::Ok;
    }

    UartLinkStats stats() const
    {
        const auto c = m_usart.counters();
        return {c.overruns, c.ring_overflows, c.line_errors};
    }

private:
    /// One error event per call; the other kind waits for the next call.
    link::ReceiveEvent takeEvent()
    {
        m_pending |= m_usart.takeErrors();
        if ((m_pending & stm32_usart::kErrorOverflow) != 0u) {
            m_pending &= ~stm32_usart::kErrorOverflow;
            return link::ReceiveEvent::Overflow;
        }
        if ((m_pending & stm32_usart::kErrorLine) != 0u) {
            m_pending &= ~stm32_usart::kErrorLine;
            return link::ReceiveEvent::LineError;
        }
        return link::ReceiveEvent::Wake;
    }

    static void configurePins(void* context) noexcept
    {
        auto* self = static_cast<UartLink*>(context);
        // TX already idles high (the unit is enabled); RX pulled up, so an
        // unconnected line reads idle rather than noise.
        stm32_gpio::setAlternate(self->m_tx, self->m_wiring.tx_af, stm32_gpio::Pull::None);
        stm32_gpio::setAlternate(self->m_rx, self->m_wiring.rx_af, stm32_gpio::Pull::Up);
        self->m_pins_set = true;
    }

    static void wake(void* context) noexcept
    {
        auto* self = static_cast<UartLink*>(context);
        BaseType_t woken = pdFALSE;
        (void)xSemaphoreGiveFromISR(self->m_rx_event, &woken);
        portYIELD_FROM_ISR(woken);
    }

    const stm32_gpio::Pin m_tx;
    const stm32_gpio::Pin m_rx;
    const Wiring m_wiring;
    bool m_pins_set = false;
    uint32_t m_pending = 0u; ///< the RX worker's error bits not yet returned
    StaticSemaphore_t m_rx_storage{};
    SemaphoreHandle_t m_rx_event = xSemaphoreCreateBinaryStatic(&m_rx_storage);
    stm32_usart::Usart m_usart;
};

} // namespace

std::unique_ptr<link::ByteTransport> startUartLink(uint8_t tx_pin, uint8_t rx_pin, uint32_t baud, int32_t& err)
{
    Wiring wiring;
    if (!findWiring(tx_pin, rx_pin, wiring)) {
        err = kUartLinkNoUnit;
        return nullptr;
    }
    auto uart = std::make_unique<UartLink>(tx_pin, rx_pin, wiring);
    err = uart->open(baud);
    if (err != stm32_usart::kOk) {
        return nullptr;
    }
    return uart;
}

UartLinkStats uartLinkStats()
{
    const UartLink* open = g_open.load(std::memory_order_acquire);
    return open != nullptr ? open->stats() : UartLinkStats{};
}

} // namespace target_stm32h723
