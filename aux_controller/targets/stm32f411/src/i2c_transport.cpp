#include "i2c_transport.hpp"

#include "core_os/clock.hpp"
#include "drivelink/aux_common/exchange_start.hpp"
#include "drivelink/aux_runtime/schedule.hpp"

namespace aux_f411 {
namespace {

namespace ac = drivelink::aux_common;

/// The driver's buffers: static, owned by it for the image's life.
std::array<std::array<uint8_t, I2cTransport::kBufferBytes>, 2> s_tx{};
std::array<std::array<uint8_t, I2cTransport::kBufferBytes>, 2> s_rx{};

/// The one transport the vector handlers serve (set by start()).
std::atomic<I2cTransport *> s_active{nullptr};
stm32_i2c_slave::Slave *s_driver = nullptr;

int64_t nowUs() { return core_os::nowUs(); }

} // namespace

std::array<drivelink::aux_runtime::NamedCounter, I2cTransport::kCounters> I2cTransport::namedCounters() const
{
    using stm32_i2c_slave::Counter;
    std::array<drivelink::aux_runtime::NamedCounter, kCounters> named{};
    for (size_t i = 0; i < kDriverCounters; ++i) {
        named[i] = {stm32_i2c_slave::kCounterNames[i], &m_driver.counter(static_cast<Counter>(i))};
    }
    named[kDriverCounters] = {"start_fallback", &m_start_fallback};
    named[kDriverCounters + 1U] = {"reply_busy", &m_reply_busy};
    return named;
}

void I2cTransport::requestReady(void *ctx)
{
    static_cast<I2cTransport *>(ctx)->m_wake->fromIsr();
}

core_os::Err I2cTransport::start(ac::LinkSlave &slave, drivelink::aux_runtime::Wake &wake)
{
    const stm32_i2c_slave::UnitInfo *unit = stm32_i2c_slave::findUnit(m_pins.unit);
    if (unit == nullptr || s_active.load(std::memory_order_acquire) != nullptr) {
        return stm32_i2c_slave::kErrInvalidArg;
    }
    m_slave = &slave;
    m_wake = &wake;
    stm32_i2c_slave::Config config;
    config.unit = unit;
    config.scl = stm32_gpio::fromCode(m_pins.scl);
    config.sda = stm32_gpio::fromCode(m_pins.sda);
    config.scl_af = m_pins.scl_af;
    config.sda_af = m_pins.sda_af;
    config.address = slave.nodeId();
    config.pclk_hz = m_pclk_hz;
    config.tx = {std::span<uint8_t>(s_tx[0]), std::span<uint8_t>(s_tx[1])};
    config.rx = {std::span<uint8_t>(s_rx[0]), std::span<uint8_t>(s_rx[1])};
    config.now_us = nowUs;
    config.on_request = requestReady;
    config.ctx = this;
    s_driver = &m_driver;
    s_active.store(this, std::memory_order_release);
    const int err = m_driver.open(config);
    if (err != 0) {
        s_active.store(nullptr, std::memory_order_release);
        s_driver = nullptr;
        return err;
    }
    loadReply(); // the first reply turns I2C2 on
    return core_os::kOk;
}

void I2cTransport::loadReply()
{
    const ac::PreparedReply reply = m_slave->preparedReply();
    const std::span<uint8_t> buffer = m_driver.beginReply();
    if (buffer.empty()) {
        m_reply_busy.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    (void)stm32_i2c_slave::fillTx(buffer, reply.tx, 0); // the reply, zeros after it
    m_driver.commitReply(reply.tx.size());
}

void I2cTransport::service(int64_t now_us)
{
    stm32_i2c_slave::Request request;
    bool any = false;
    while (m_driver.takeRequest(request)) {
        any = true;
        ac::I2cStartInput in;
        in.first_byte_us = request.first_byte_us;
        in.have_first_byte = request.have_first_byte;
        in.match_us = request.match_us;
        in.request_bytes = request.data.size();
        in.clock_hz = m_pins.clock_hz;
        const ac::I2cStart start = ac::i2cExchangeStart(in);
        if (!start.from_first_byte) {
            m_start_fallback.fetch_add(1, std::memory_order_relaxed);
        }
        m_slave->onTransfer(request.data, drivelink::aux_runtime::linkTime(start.start_us), true,
                            drivelink::aux_runtime::linkTime(now_us));
        m_driver.releaseRequest();
    }
    if (any) {
        loadReply();
    }
    (void)m_driver.checkBus(now_us);
}

void I2cTransport::replyChanged(int64_t /*now_us*/) { loadReply(); }

void I2cTransport::onIrq(void (stm32_i2c_slave::Slave::*entry)())
{
    if (s_driver != nullptr) {
        (s_driver->*entry)();
    }
}

} // namespace aux_f411

// I2C2's vectors (startup.s names them weak).
using aux_f411::I2cTransport;
using stm32_i2c_slave::Slave;
extern "C" void I2C2_EV_IRQHandler() { I2cTransport::onIrq(&Slave::onEventInterrupt); }
extern "C" void I2C2_ER_IRQHandler() { I2cTransport::onIrq(&Slave::onErrorInterrupt); }
