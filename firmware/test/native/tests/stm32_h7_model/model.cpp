// What the STM32H723's units do on a register access, and the rules that a
// driver has to keep (rules.hpp). The bits are RM0468's, named here apart from the
// drivers' own constants.
#include <string>

#include "../stm32_model/units.hpp"
#include "rules.hpp"
#include "stm32h7xx.h"

namespace h7_model {

Chip chip;

namespace {

using hw_rules::breach;
using namespace stm32_model;

Outside nothing_connected;
Outside *outside = &nothing_connected;

constexpr DmaRules kDmaRules{rules::kDmaConfig, rules::kDmaFlags};
constexpr TimRules kTimRules{rules::kTimSelect, rules::kTimUpdate, rules::kTimEncoder, bit(0) | bit(7)};
constexpr uint32_t kAlternate = 2; // MODER's field
constexpr uint32_t kAnalog = 3;

constexpr uint64_t kNever = UINT64_MAX;

/// What the registers don't show.
struct Hidden {
    std::array<std::array<uint32_t, 6>, 11> gpio{}; ///< the plain registers as last seen
    std::array<uint32_t, 1> syscfg{};
    std::array<StreamState, 16> stream{};
    std::array<bool, 5> i2c_pe_unread{};       ///< PE went low, and nobody has read CR1 since
    std::array<TimState, 17> tim{};
    uint64_t now = 0;                            ///< in ticks of kTimerHz
    std::array<std::array<uint64_t, 16>, 11> high_at{}; ///< when a pin's level reads high
    std::array<uint16_t, 11> driven{};           ///< pins that something outside holds
};
Hidden hidden;

bool clocked(uint32_t enable_register, unsigned enable_bit, const std::string &name)
{
    return stm32_model::clocked(enable_register, enable_bit, rules::kClock, name);
}

bool gpioClocked(size_t port)
{
    return clocked(chip.rcc.AHB4ENR, static_cast<unsigned>(port), std::string("GPIO") + static_cast<char>('A' + port));
}

bool spiClocked(size_t i)
{
    return stm32_model::spiClocked(i, chip.rcc.APB1LENR, chip.rcc.APB2ENR, rules::kClock);
}

bool dmaClocked(size_t controller)
{
    return clocked(chip.rcc.AHB1ENR, static_cast<unsigned>(controller), unitName("DMA", controller));
}

/// The multiplexer has no enable bit of its own in RM0468 and serves both controllers: one of them must be on.
bool muxClocked()
{
    return clocked((chip.rcc.AHB1ENR & 3U) != 0U ? 1U : 0U, 0, "DMAMUX1");
}

bool i2cClocked(size_t i)
{
    constexpr std::array<uint8_t, 5> kBit{21, 22, 23, 7, 25};
    return clocked(i == 3U ? chip.rcc.APB4ENR : chip.rcc.APB1LENR, kBit[i], unitName("I2C", i));
}

bool timClocked(size_t i)
{
    // TIM1 to TIM17; 9 to 11 don't exist on this chip.
    constexpr std::array<uint8_t, 17> kBit{0, 0, 1, 2, 3, 4, 5, 1, 0, 0, 0, 6, 7, 8, 16, 17, 18};
    const bool apb2 = i == 0U || i == 7U || i >= 14U;
    return clocked(apb2 ? chip.rcc.APB2ENR : chip.rcc.APB1LENR, kBit[i], unitName("TIM", i));
}

bool usartClocked(size_t i)
{
    constexpr std::array<uint8_t, 10> kBit{4, 17, 18, 19, 20, 5, 30, 31, 6, 7};
    const bool apb2 = i == 0U || i == 5U || i >= 8U;
    return clocked(apb2 ? chip.rcc.APB2ENR : chip.rcc.APB1LENR, kBit[i], unitName("USART", i));
}

// -- plain registers -------------------------------------------------------------

std::array<uint32_t *, 6> plainOf(GPIO_TypeDef &gpio)
{
    return {&gpio.MODER, &gpio.OTYPER, &gpio.OSPEEDR, &gpio.PUPDR, &gpio.AFR[0], &gpio.AFR[1]};
}

void syncGpio()
{
    for (size_t port = 0; port < chip.gpio.size(); ++port) {
        const GPIO_TypeDef &now = chip.gpio[port];
        const auto plain = plainOf(chip.gpio[port]);
        dropUnclocked(plain, hidden.gpio[port], [&] { return gpioClocked(port); });
        store(plain, hidden.gpio[port]);
        for (unsigned pin = 0; pin < 16U; ++pin) {
            const uint32_t mode = (now.MODER >> (2U * pin)) & 3U;
            const bool pulled_up = mode != kAnalog && ((now.PUPDR >> (2U * pin)) & 3U) == 1U;
            uint64_t &high_at = hidden.high_at[port][pin];
            if ((hidden.driven[port] & bit(pin)) != 0U) { continue; } // drive() keeps high_at
            if (!pulled_up) {
                high_at = kNever; // an analog pin reads 0 (RM0468 §11.3.13), and nothing else drives one here
            } else if (high_at == kNever) {
                high_at = hidden.now + uint64_t{kPullUpRiseUs} * kTimerHz / 1'000'000U;
            }
        }
    }
}

/// The input filter's delay in timer ticks (RM0468 §43.4.7, ICxF: N samples at a divided clock).
uint64_t filterTicks(const TIM_TypeDef &tim, unsigned channel)
{
    struct Filter {
        uint8_t divider;
        uint8_t samples;
    };
    constexpr std::array<Filter, 16> kFilter{{{1, 0}, {1, 2}, {1, 4}, {1, 8}, {2, 6}, {2, 8}, {4, 6}, {4, 8},
                                              {8, 6}, {8, 8}, {16, 5}, {16, 6}, {16, 8}, {32, 5}, {32, 6}, {32, 8}}};
    const unsigned code = (tim.CCMR1 >> (4U + 8U * channel)) & 0xFU;
    const uint64_t dts = code < 4U ? 1U : uint64_t{1} << ((tim.CR1.value >> 8U) & 3U); // CKD
    return dts * kFilter[code].divider * kFilter[code].samples;
}

/// One edge of an encoder in x4 mode (RM0468 table 349).
void countEdge(TIM_TypeDef &tim, bool first_input, bool rising, bool other)
{
    if ((tim.CR1.value & 1U) == 0U || (tim.SMCR.value & (bit(16) | 7U)) != 3U) { return; }
    const bool up = first_input ? rising != other : rising == other;
    uint32_t &count = tim.CNT.value;
    if (up) {
        count = count == tim.ARR.value ? 0U : count + 1U;
    } else {
        count = count == 0U ? tim.ARR.value : count - 1U;
    }
}

/// The timer inputs that the tests use: a pin with its alternate function.
struct TimerInput {
    uint8_t port;
    uint8_t pin;
    uint8_t af;
    uint8_t tim; ///< unit less one
    uint8_t channel;
};
constexpr std::array<TimerInput, 6> kTimerInputs{{{0, 0, 1, 1, 0}, {0, 1, 1, 1, 1},   // PA0, PA1: TIM2
                                                  {0, 6, 2, 2, 0}, {0, 7, 2, 2, 1},   // PA6, PA7: TIM3
                                                  {1, 4, 2, 2, 0}, {1, 5, 2, 2, 1}}}; // PB4, PB5: TIM3

void syncTimerInputs()
{
    std::array<std::array<bool, 2>, 17> level{};
    for (const TimerInput &in : kTimerInputs) {
        const GPIO_TypeDef &gpio = chip.gpio[in.port];
        const bool connected = ((gpio.MODER >> (2U * in.pin)) & 3U) == kAlternate &&
                               ((gpio.AFR[in.pin / 8U] >> (4U * (in.pin % 8U))) & 0xFU) == in.af;
        const uint64_t high_at = hidden.high_at[in.port][in.pin];
        if (connected && high_at != kNever && hidden.now >= high_at + filterTicks(chip.tim[in.tim], in.channel)) {
            level[in.tim][in.channel] = true;
        }
    }
    for (size_t i = 0; i < chip.tim.size(); ++i) {
        std::array<bool, 2> &input = hidden.tim[i].input;
        for (unsigned channel = 0; channel < 2U; ++channel) {
            if (level[i][channel] == input[channel]) { continue; }
            input[channel] = level[i][channel];
            countEdge(chip.tim[i], channel == 0U, input[channel], input[1U - channel]);
        }
    }
}

} // namespace

void sync()
{
    syncGpio();
    const std::array<uint32_t *, 1> syscfg{&chip.syscfg.CCCSR};
    dropUnclocked(syscfg, hidden.syscfg, [] { return clocked(chip.rcc.APB4ENR, 1, "SYSCFG"); });
    store(syscfg, hidden.syscfg);
    for (size_t i = 0; i < chip.tim.size(); ++i) {
        lookAtTim(chip.tim[i], hidden.tim[i], i, kTimRules, timClocked);
    }
    syncTimerInputs();
}

void drive(uint8_t code, bool level)
{
    const size_t port = code >> 4U;
    const unsigned pin = code & 0xFU;
    sync();
    hidden.driven[port] = static_cast<uint16_t>(hidden.driven[port] | bit(pin));
    uint64_t &high_at = hidden.high_at[port][pin];
    if (!level) {
        high_at = kNever;
    } else if (high_at == kNever) {
        high_at = hidden.now;
    }
    uint32_t &idr = chip.gpio[port].IDR;
    idr = level ? idr | bit(pin) : idr & ~bit(pin);
    sync();
}

void advance(uint32_t us)
{
    sync(); // a pin that has just changed starts from now
    hidden.now += uint64_t{us} * kTimerHz / 1'000'000U;
    sync();
}

Session::Session(Outside *connected)
{
    hw_rules::expectNone(); // of an earlier session in the same case
    chip = Chip{};
    hidden = Hidden{};
    irq_shim::state = {};
    outside = connected != nullptr ? connected : &nothing_connected;
    // The registers whose reset value isn't 0 and matters to a rule or a driver.
    for (GPIO_TypeDef &gpio : chip.gpio) { gpio.MODER = 0xFFFF'FFFFU; } // analog
    chip.gpio[0].MODER = 0xABFF'FFFFU;                                   // but for the debug pins
    chip.gpio[1].MODER = 0xFFFF'FEBFU;
    for (size_t port = 0; port < chip.gpio.size(); ++port) { store(plainOf(chip.gpio[port]), hidden.gpio[port]); }
    for (auto &port : hidden.high_at) { port.fill(kNever); }
    for (I2C_TypeDef &i2c : chip.i2c) { i2c.ISR.value = bit(0); } // TXE
    resetTims(chip.tim, hidden.tim);
}

Session::~Session()
{
    sync();
    hw_rules::expectNone();
    outside = &nothing_connected;
}

// -- GPIO ------------------------------------------------------------------------

void onRead(const void *, GpioReg) { sync(); }

void onWrite(void *reg, GpioReg, uint32_t value)
{
    sync();
    const size_t port = indexOf(chip.gpio, reg);
    GPIO_TypeDef &gpio = chip.gpio[port];
    if (!gpioClocked(port)) { return; }
    gpio.BSRR.value = value;
    for (unsigned pin = 0; pin < 16U; ++pin) {
        const bool set = (value & bit(pin)) != 0U; // BSx has priority over BRx (RM0468 §11.4.7)
        if (!set && (value & bit(pin + 16U)) == 0U) { continue; }
        gpio.ODR = set ? gpio.ODR | bit(pin) : gpio.ODR & ~bit(pin);
        outside->pin(static_cast<uint8_t>((port << 4U) | pin), set);
    }
}

// -- DMA -------------------------------------------------------------------------

namespace {

/// The SPI and direction that a stream serves, from its DMAMUX1 request.
struct Route {
    size_t spi = SIZE_MAX;
    bool rx = false;
};

Route routeOf(size_t stream)
{
    constexpr std::array<uint8_t, 5> kRxRequest{37, 39, 61, 83, 85}; // the TX request follows each
    const uint32_t request = chip.dmamux[stream].CCR.value & 0x7FU;
    for (size_t i = 0; i < kRxRequest.size(); ++i) {
        if (request == kRxRequest[i] || request == kRxRequest[i] + 1U) { return {i, request == kRxRequest[i]}; }
    }
    return {};
}

/// Whether a stream that serves this SPI and direction is on.
bool streamRuns(size_t spi, bool rx)
{
    for (size_t s = 0; s < chip.stream.size(); ++s) {
        const Route route = routeOf(s);
        if (route.spi == spi && route.rx == rx && (chip.stream[s].CR.value & kDmaEn) != 0U) { return true; }
    }
    return false;
}

bool streamsRun(size_t spi) { return streamRuns(spi, true) || streamRuns(spi, false); }

constexpr uint32_t kSpe = bit(0);
constexpr uint32_t kRxDmaEn = bit(14);
constexpr uint32_t kTxDmaEn = bit(15);

/// The order of RM0468 §55.4.14, at a stream that has just been turned on.
void checkStartOrder(size_t s)
{
    const Route route = routeOf(s);
    if (route.spi == SIZE_MAX) { return; }
    const uint32_t cfg1 = chip.spi[route.spi].CFG1.value;
    if (route.rx && (cfg1 & kRxDmaEn) == 0U) {
        breach(rules::kSpiDmaStart, unitName("SPI", route.spi) + " RX stream on before RXDMAEN.");
    }
    if ((cfg1 & kTxDmaEn) != 0U || (chip.spi[route.spi].CR1.value & kSpe) != 0U) {
        breach(rules::kSpiDmaStart,
               unitName("SPI", route.spi) + (route.rx ? " RX" : " TX") + " stream on after TXDMAEN or SPE.");
    }
}

/// The same order, at SPE=1: a direction with its DMA request on has its stream on.
void checkStreamsAtSpe(size_t spi)
{
    const uint32_t cfg1 = chip.spi[spi].CFG1.value;
    if (((cfg1 & kRxDmaEn) != 0U && !streamRuns(spi, true)) || ((cfg1 & kTxDmaEn) != 0U && !streamRuns(spi, false))) {
        breach(rules::kSpiDmaStart, unitName("SPI", spi) + " SPE on before a stream.");
    }
}

} // namespace
} // namespace h7_model

void stm32_model::onRead(const void *reg, StreamReg which)
{
    h7_model::sync();
    const size_t s = indexOf(h7_model::chip.stream, reg);
    if (h7_model::dmaClocked(s / 8U)) { readStream(h7_model::chip.stream[s], h7_model::hidden.stream[s], which); }
}

void stm32_model::onWrite(void *reg, StreamReg which, uint32_t value)
{
    h7_model::sync();
    const size_t s = indexOf(h7_model::chip.stream, reg);
    if (!h7_model::dmaClocked(s / 8U)) { return; }
    if (writeStream(h7_model::chip.stream[s], h7_model::hidden.stream[s], which, value, h7_model::chip.dma[s / 8U],
                    static_cast<unsigned>(s % 8U), h7_model::kDmaRules)) {
        h7_model::checkStartOrder(s);
    }
}

void stm32_model::onRead(const void *, DmaReg) {}

void stm32_model::onWrite(void *reg, DmaReg which, uint32_t value)
{
    h7_model::sync();
    const size_t i = indexOf(h7_model::chip.dma, reg);
    if (h7_model::dmaClocked(i)) { writeDma(h7_model::chip.dma[i], which, value); }
}

namespace h7_model {

void onRead(const void *, MuxReg)
{
    sync();
    (void)muxClocked();
}

void onWrite(void *reg, MuxReg, uint32_t value)
{
    sync();
    if (muxClocked()) { chip.dmamux[indexOf(chip.dmamux, reg)].CCR.value = value; }
}

// -- SPI -------------------------------------------------------------------------

void onRead(const void *reg, SpiReg)
{
    sync();
    (void)spiClocked(indexOf(chip.spi, reg));
}

void onWrite(void *reg, SpiReg which, uint32_t value)
{
    constexpr uint32_t kCstart = bit(9);
    sync();
    const size_t i = indexOf(chip.spi, reg);
    SPI_TypeDef &spi = chip.spi[i];
    if (!spiClocked(i)) { return; }
    const std::string name = unitName("SPI", i);
    const bool on = (spi.CR1.value & kSpe) != 0U;
    const uint32_t dma = kRxDmaEn | kTxDmaEn;
    switch (which) {
    case SpiReg::Cr1: {
        const uint32_t before = spi.CR1.value;
        if (on && (value & kSpe) == 0U && streamsRun(i)) {
            breach(rules::kSpiDmaClose, name + " SPE off with a stream on.");
        }
        if (!on && (value & kSpe) != 0U) { checkStreamsAtSpe(i); }
        spi.CR1.value = value & ~kCstart; // the transfer clears CSTART at its end
        outside->spiCr1(spi, before, value);
        return;
    }
    case SpiReg::Cr2:
        if (on) {
            breach(rules::kSpiTsize, name + ".");
            return;
        }
        spi.CR2.value = value;
        return;
    case SpiReg::Cfg1: {
        const uint32_t changed = spi.CFG1.value ^ value;
        if (on && (changed & ~dma) != 0U) {
            breach(rules::kSpiConfig, name + " CFG1.");
            value = (spi.CFG1.value & ~dma) | (value & dma);
        }
        if (on && (changed & value & dma) != 0U) {
            breach(rules::kSpiDmaStart, name + " RXDMAEN or TXDMAEN set after SPE.");
        }
        if ((changed & ~value & dma) != 0U && (on || streamsRun(i))) {
            breach(rules::kSpiDmaClose, name + " RXDMAEN or TXDMAEN off before the streams and SPE.");
        }
        spi.CFG1.value = value;
        return;
    }
    case SpiReg::Cfg2:
        if (on) {
            breach(rules::kSpiConfig, name + " CFG2.");
            return;
        }
        spi.CFG2.value = value;
        return;
    case SpiReg::Ier:
        spi.IER.value = value;
        outside->spiIer(spi);
        return;
    case SpiReg::Ifcr: spi.SR &= ~(value & 0xFF8U); return; // EOTC to SUSPC
    }
}

// -- I2C ------------------------------------------------------------------------

namespace {

constexpr uint32_t kPe = bit(0);
constexpr uint32_t kI2cStart = bit(13);
constexpr uint32_t kI2cStop = bit(14);
constexpr uint32_t kTxe = bit(0);
constexpr uint32_t kTxis = bit(1);
constexpr uint32_t kRxne = bit(2);

/// PE has been low long enough: the software reset of RM0468 §52.4.6.
void finishReset(size_t i)
{
    if (!hidden.i2c_pe_unread[i]) { return; }
    hidden.i2c_pe_unread[i] = false;
    I2C_TypeDef &i2c = chip.i2c[i];
    i2c.CR2.value &= ~(kI2cStart | kI2cStop | bit(15)); // and NACK
    i2c.ISR.value = kTxe;
    outside->i2cReset(i2c);
}

void writeI2cCr1(size_t i, uint32_t value)
{
    I2C_TypeDef &i2c = chip.i2c[i];
    const std::string name = unitName("I2C", i);
    const uint32_t before = i2c.CR1.value;
    if ((before & kPe) != 0U) {
        constexpr uint32_t kProtected = bit(17) | bit(12) | (0xFU << 8U); // NOSTRETCH, ANFOFF, DNF
        if (((before ^ value) & kProtected) != 0U) {
            breach(rules::kI2cConfig, name + " CR1.");
            value = (value & ~kProtected) | (before & kProtected);
        }
        hidden.i2c_pe_unread[i] = (value & kPe) == 0U;
    } else if ((value & kPe) != 0U && hidden.i2c_pe_unread[i]) {
        breach(rules::kI2cReset, name + " PE=1 with no read of CR1 since PE=0; the unit wasn't reset.");
        hidden.i2c_pe_unread[i] = false;
    }
    i2c.CR1.value = value;
}

} // namespace

void onRead(const void *reg, I2cReg which)
{
    sync();
    const size_t i = indexOf(chip.i2c, reg);
    if (!i2cClocked(i)) { return; }
    if (which == I2cReg::Cr1) { finishReset(i); }
    if (which == I2cReg::Rxdr) { chip.i2c[i].ISR.value &= ~kRxne; }
}

void onWrite(void *reg, I2cReg which, uint32_t value)
{
    sync();
    const size_t i = indexOf(chip.i2c, reg);
    I2C_TypeDef &i2c = chip.i2c[i];
    if (!i2cClocked(i)) { return; }
    const std::string name = unitName("I2C", i);
    switch (which) {
    case I2cReg::Cr1: writeI2cCr1(i, value); return;
    case I2cReg::Cr2: {
        constexpr uint32_t kFixed = 0x00FF'1FFFU; // NBYTES, HEAD10R, ADD10, RD_WRN, SADD
        if ((i2c.CR2.value & kI2cStart) != 0U && ((i2c.CR2.value ^ value) & kFixed) != 0U) {
            breach(rules::kI2cStart, name + ".");
            value = (value & ~kFixed) | (i2c.CR2.value & kFixed);
        }
        // Writing 0 to START has no effect; the bus clears it.
        i2c.CR2.value = (value & ~kI2cStop) | (i2c.CR2.value & kI2cStart);
        outside->i2cCr2(i2c, value);
        return;
    }
    case I2cReg::Timingr:
        if ((i2c.CR1.value & kPe) != 0U) {
            breach(rules::kI2cConfig, name + " TIMINGR.");
            return;
        }
        i2c.TIMINGR.value = value;
        return;
    case I2cReg::Isr: // only TXE and TXIS can be written; TXE=1 flushes TXDR
        if ((value & kTxe) != 0U) {
            i2c.ISR.value |= kTxe;
            outside->i2cFlushed(i2c);
        }
        return;
    case I2cReg::Icr: i2c.ISR.value &= ~(value & 0x3F38U); return; // ADDRCF to ALERTCF
    case I2cReg::Rxdr: return;
    case I2cReg::Txdr:
        if ((i2c.ISR.value & kTxe) == 0U) {
            breach(rules::kI2cTxdr, name + ".");
            return;
        }
        i2c.TXDR.value = value & 0xFFU;
        i2c.ISR.value &= ~(kTxe | kTxis);
        outside->i2cTxdr(i2c, static_cast<uint8_t>(value));
        return;
    }
}

// -- TIM ------------------------------------------------------------------------

} // namespace h7_model

void stm32_model::onRead(const void *reg, TimReg which)
{
    const size_t i = indexOf(h7_model::chip.tim, reg);
    if (!h7_model::timClocked(i)) { return; }
    h7_model::sync();
    const uint32_t ticks = readTim(h7_model::chip.tim[i], h7_model::hidden.tim[i], which);
    if (ticks == 0U) { return; }
    h7_model::hidden.now += ticks;
    h7_model::sync();
}

void stm32_model::onWrite(void *reg, TimReg which, uint32_t value)
{
    const size_t i = indexOf(h7_model::chip.tim, reg);
    if (!h7_model::timClocked(i)) { return; }
    h7_model::sync();
    writeTim(h7_model::chip.tim[i], h7_model::hidden.tim[i], which, value, i, h7_model::kTimRules);
}

namespace h7_model {

// -- USART ----------------------------------------------------------------------

void onRead(const void *reg, UsartReg which)
{
    sync();
    const size_t i = indexOf(chip.usart, reg);
    USART_TypeDef &usart = chip.usart[i];
    if (!usartClocked(i)) { return; }
    if (which == UsartReg::Isr) { usart.ISR.value = outside->usartIsr(usart); }
    if (which == UsartReg::Rdr) { usart.RDR.value = outside->usartRdr(usart); }
}

void onWrite(void *reg, UsartReg which, uint32_t value)
{
    sync();
    const size_t i = indexOf(chip.usart, reg);
    USART_TypeDef &usart = chip.usart[i];
    if (!usartClocked(i)) { return; }
    // A write that clears UE may change the rest too: RM0468 doesn't say, and the unit is off then.
    const bool clears_ue = which == UsartReg::Cr1 && (value & bit(0)) == 0U;
    const bool on = (usart.CR1.value & bit(0)) != 0U && !clears_ue;
    // The bits that RM0468 lets change only with UE=0 stay as they are.
    const auto configure = [&](uint32_t &stored, uint32_t protected_bits, const char *name) {
        if (on && ((stored ^ value) & protected_bits) != 0U) {
            breach(rules::kUsartConfig, unitName("USART", i) + " " + name + ".");
            value = (value & ~protected_bits) | (stored & protected_bits);
        }
        stored = value;
    };
    switch (which) {
    case UsartReg::Cr1: configure(usart.CR1.value, 0x33FF'9E00U, "CR1"); return; // FIFOEN, M, DEAT, DEDT, OVER8, WAKE, PCE, PS
    case UsartReg::Cr2: configure(usart.CR2.value, 0x000F'FF30U, "CR2"); return; // MSBFIRST to LBCL, LBDL, ADDM7
    case UsartReg::Cr3: {
        constexpr uint32_t kScarcnt = 7U << 17U; // may be written to 0 with UE=1
        const uint32_t scarcnt = (value & kScarcnt) != 0U ? kScarcnt : 0U;
        configure(usart.CR3.value, 0x0030'FB3EU | scarcnt, "CR3"); // WUS, DEP to ONEBIT, CTSE, RTSE, SCEN to IREN
        return;
    }
    case UsartReg::Brr: configure(usart.BRR.value, 0xFFFFU, "BRR"); return;
    case UsartReg::Presc: configure(usart.PRESC.value, 0xFU, "PRESC"); return;
    case UsartReg::Rtor: usart.RTOR.value = value; return;
    case UsartReg::Rqr: outside->usartRqr(usart, value); return;
    case UsartReg::Isr:
    case UsartReg::Rdr: return;
    case UsartReg::Icr: outside->usartIcr(usart, value); return;
    case UsartReg::Tdr: outside->usartTdr(usart, static_cast<uint8_t>(value)); return;
    }
}

} // namespace h7_model
