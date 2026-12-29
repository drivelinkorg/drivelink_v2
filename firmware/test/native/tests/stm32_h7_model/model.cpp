// What the STM32H723's units do on a register access, and the rules that a
// driver has to keep (rules.hpp). The bits are RM0468's, named here apart from the
// drivers' own constants.
#include <algorithm>
#include <string>

#include "rules.hpp"
#include "stm32h7xx.h"

namespace h7_model {

Chip chip;

namespace {

using hw_rules::breach;

constexpr uint32_t bit(unsigned n) { return 1U << n; }

Outside nothing_connected;
Outside *outside = &nothing_connected;

constexpr uint32_t kDmaEn = bit(0);

struct TimState {
    std::array<uint32_t, 2> ccmr{}; ///< as last seen, for the CCxS bits
    uint32_t prescaler = 0;         ///< the active one; PSC is only its preload
    uint32_t reload = 0;            ///< the active one, behind ARR while ARPE=1
};

/// What the registers don't show.
struct Hidden {
    std::array<GPIO_TypeDef, 11> gpio; ///< the plain registers as last seen
    uint32_t cccsr = 0;
    std::array<uint8_t, 16> stream_stopping{}; ///< reads of CR until EN reads 0
    std::array<bool, 5> i2c_pe_unread{};       ///< PE went low, and nobody has read CR1 since
    std::array<TimState, 17> tim{};
};
Hidden hidden;

template <typename Block, size_t N>
size_t indexOf(const std::array<Block, N> &blocks, const void *reg)
{
    return static_cast<size_t>(static_cast<const char *>(reg) - reinterpret_cast<const char *>(blocks.data())) /
           sizeof(Block);
}

std::string unitName(const char *kind, size_t index) { return kind + std::to_string(index + 1U); }

/// Whether the clock is on; a breach if not.
bool clocked(uint32_t enable_register, unsigned enable_bit, const std::string &name)
{
    if ((enable_register & bit(enable_bit)) != 0U) { return true; }
    breach(rules::kClock, name + " accessed with its clock off.");
    return false;
}

bool gpioClocked(size_t port)
{
    return clocked(chip.rcc.AHB4ENR, static_cast<unsigned>(port), std::string("GPIO") + static_cast<char>('A' + port));
}

bool spiClocked(size_t i)
{
    constexpr std::array<uint8_t, 5> kBit{12, 14, 15, 13, 20};
    const bool apb1 = i == 1U || i == 2U;
    return clocked(apb1 ? chip.rcc.APB1LENR : chip.rcc.APB2ENR, kBit[i], unitName("SPI", i));
}

bool dmaClocked(size_t controller)
{
    return clocked(chip.rcc.AHB1ENR, static_cast<unsigned>(controller), unitName("DMA", controller));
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

void syncGpio()
{
    for (size_t port = 0; port < chip.gpio.size(); ++port) {
        const GPIO_TypeDef &now = chip.gpio[port];
        GPIO_TypeDef &seen = hidden.gpio[port];
        const bool same = now.MODER == seen.MODER && now.OTYPER == seen.OTYPER && now.OSPEEDR == seen.OSPEEDR &&
                          now.PUPDR == seen.PUPDR && now.AFR[0] == seen.AFR[0] && now.AFR[1] == seen.AFR[1];
        if (!same) { (void)gpioClocked(port); }
        seen = now;
    }
}

/// CCxS (two bits at the start of a channel's half) changed while the channel is on.
void syncCaptureSelect(size_t i)
{
    TIM_TypeDef &tim = chip.tim[i];
    const std::array<uint32_t *, 2> ccmr{&tim.CCMR1, &tim.CCMR2};
    for (unsigned channel = 0; channel < 4U; ++channel) {
        uint32_t &now = *ccmr[channel / 2U];
        const uint32_t before = hidden.tim[i].ccmr[channel / 2U];
        const uint32_t select = 3U << (8U * (channel % 2U));
        if (((now ^ before) & select) != 0U && (tim.CCER.value & bit(4U * channel)) != 0U) {
            breach(rules::kTimSelect, unitName("TIM", i) + " CC" + std::to_string(channel + 1U) + "S.");
            now = (now & ~select) | (before & select);
        }
    }
    hidden.tim[i].ccmr = {tim.CCMR1, tim.CCMR2};
}

} // namespace

void sync()
{
    syncGpio();
    if (chip.syscfg.CCCSR != hidden.cccsr) {
        (void)clocked(chip.rcc.APB4ENR, 1, "SYSCFG");
        hidden.cccsr = chip.syscfg.CCCSR;
    }
    for (size_t i = 0; i < chip.tim.size(); ++i) { syncCaptureSelect(i); }
}

Session::Session(Outside *connected)
{
    chip = Chip{};
    hidden = Hidden{};
    irq_shim::state = {};
    hw_rules::breaches.clear();
    outside = connected != nullptr ? connected : &nothing_connected;
    // The registers whose reset value isn't 0 and matters to a rule or a driver.
    for (I2C_TypeDef &i2c : chip.i2c) { i2c.ISR.value = bit(0); } // TXE
    for (size_t i = 0; i < chip.tim.size(); ++i) {
        const bool counter32 = i == 1U || i == 4U;
        chip.tim[i].ARR.value = counter32 ? 0xFFFF'FFFFU : 0xFFFFU;
        hidden.tim[i].reload = chip.tim[i].ARR.value;
    }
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
    const uint32_t request = chip.dmamux[stream].CCR & 0x7FU;
    for (size_t i = 0; i < kRxRequest.size(); ++i) {
        if (request == kRxRequest[i] || request == kRxRequest[i] + 1U) { return {i, request == kRxRequest[i]}; }
    }
    return {};
}

bool streamsRun(size_t spi)
{
    for (size_t s = 0; s < chip.stream.size(); ++s) {
        if (routeOf(s).spi == spi && (chip.stream[s].CR.value & kDmaEn) != 0U) { return true; }
    }
    return false;
}

constexpr uint32_t kRxDmaEn = bit(14);
constexpr uint32_t kTxDmaEn = bit(15);

void enableStream(size_t s)
{
    constexpr std::array<uint8_t, 4> kFlagShift{0, 6, 16, 22};
    const DMA_TypeDef &dma = chip.dma[s / 8U];
    const uint32_t flags = (s % 8U) < 4U ? dma.LISR : dma.HISR;
    if (((flags >> kFlagShift[s % 4U]) & 0x3DU) != 0U) {
        breach(rules::kDmaFlags, "stream " + std::to_string(s) + ".");
        return;
    }
    const Route route = routeOf(s);
    if (route.spi != SIZE_MAX) {
        const uint32_t cfg1 = chip.spi[route.spi].CFG1.value;
        if (route.rx && (cfg1 & kRxDmaEn) == 0U) {
            breach(rules::kSpiDmaStart, unitName("SPI", route.spi) + " RX stream on before RXDMAEN.");
        }
        if (!route.rx && (cfg1 & kTxDmaEn) != 0U) {
            breach(rules::kSpiDmaStart, unitName("SPI", route.spi) + " TX stream on after TXDMAEN.");
        }
    }
    chip.stream[s].CR.value |= kDmaEn;
}

} // namespace

void onRead(const void *reg, StreamReg which)
{
    const size_t s = indexOf(chip.stream, reg);
    (void)dmaClocked(s / 8U);
    // EN goes to 0 once the current single transfer has ended (RM0468 §15.3.19): one read later here.
    if (which == StreamReg::Cr && hidden.stream_stopping[s] != 0U && --hidden.stream_stopping[s] == 0U) {
        chip.stream[s].CR.value &= ~kDmaEn;
    }
}

void onWrite(void *reg, StreamReg which, uint32_t value)
{
    const size_t s = indexOf(chip.stream, reg);
    DMA_Stream_TypeDef &stream = chip.stream[s];
    if (!dmaClocked(s / 8U)) { return; }
    const bool on = (stream.CR.value & kDmaEn) != 0U;
    if (on && which != StreamReg::Cr) {
        breach(rules::kDmaConfig, "stream " + std::to_string(s) + ".");
        return;
    }
    switch (which) {
    case StreamReg::Cr: {
        constexpr uint32_t kFree = 0x1FU; // EN and the interrupt enables
        if (on && ((stream.CR.value ^ value) & ~kFree) != 0U) {
            breach(rules::kDmaConfig, "CR of stream " + std::to_string(s) + ".");
            value = (stream.CR.value & ~kFree) | (value & kFree);
        }
        stream.CR.value = on ? value | kDmaEn : value & ~kDmaEn;
        if (on && (value & kDmaEn) == 0U) { hidden.stream_stopping[s] = 2; }
        if (!on && (value & kDmaEn) != 0U) { enableStream(s); }
        return;
    }
    case StreamReg::Ndtr: stream.NDTR.value = value & 0xFFFFU; return;
    case StreamReg::Par: stream.PAR.value = value; return;
    case StreamReg::M0ar: stream.M0AR.value = value; return;
    case StreamReg::Fcr: stream.FCR.value = value; return;
    }
}

void onRead(const void *, DmaReg) {}

void onWrite(void *reg, DmaReg which, uint32_t value)
{
    const size_t i = indexOf(chip.dma, reg);
    if (!dmaClocked(i)) { return; }
    uint32_t &flags = which == DmaReg::Lifcr ? chip.dma[i].LISR : chip.dma[i].HISR;
    flags &= ~value;
}

// -- SPI -------------------------------------------------------------------------

void onRead(const void *reg, SpiReg) { (void)spiClocked(indexOf(chip.spi, reg)); }

void onWrite(void *reg, SpiReg which, uint32_t value)
{
    constexpr uint32_t kSpe = bit(0);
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
    const size_t i = indexOf(chip.i2c, reg);
    if (!i2cClocked(i)) { return; }
    finishReset(i);
    if (which == I2cReg::Rxdr) { chip.i2c[i].ISR.value &= ~kRxne; }
}

void onWrite(void *reg, I2cReg which, uint32_t value)
{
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

namespace {

constexpr uint32_t kCen = bit(0);
constexpr uint32_t kArpe = bit(7);

bool encoderMode(const TIM_TypeDef &tim) { return (tim.SMCR.value & 7U) >= 1U && (tim.SMCR.value & 7U) <= 3U; }

void writeTimCr1(size_t i, uint32_t value)
{
    TIM_TypeDef &tim = chip.tim[i];
    TimState &state = hidden.tim[i];
    if ((value & kArpe) == 0U) { state.reload = tim.ARR.value; }
    if ((tim.CR1.value & kCen) == 0U && (value & kCen) != 0U) {
        const std::string name = unitName("TIM", i);
        if (state.prescaler != tim.PSC.value) { breach(rules::kTimUpdate, name + " starts with an old prescaler."); }
        if (state.reload != tim.ARR.value) { breach(rules::kTimUpdate, name + " starts with an old period."); }
        if (encoderMode(tim) && tim.PSC.value != 0U) { breach(rules::kTimEncoder, name + " has a prescaler."); }
    }
    tim.CR1.value = value;
}

} // namespace

void onRead(const void *reg, TimReg)
{
    (void)timClocked(indexOf(chip.tim, reg));
    sync();
}

void onWrite(void *reg, TimReg which, uint32_t value)
{
    const size_t i = indexOf(chip.tim, reg);
    TIM_TypeDef &tim = chip.tim[i];
    if (!timClocked(i)) { return; }
    sync();
    TimState &state = hidden.tim[i];
    switch (which) {
    case TimReg::Cr1: writeTimCr1(i, value); return;
    case TimReg::Cr2: tim.CR2.value = value; return;
    case TimReg::Smcr: tim.SMCR.value = value; return;
    case TimReg::Sr: tim.SR.value &= value; return; // a flag clears with a 0
    case TimReg::Egr:
        if ((value & bit(0)) != 0U) { // UG
            state.prescaler = tim.PSC.value;
            state.reload = tim.ARR.value;
            tim.CNT.value = 0;
            tim.SR.value |= bit(0); // UIF
        }
        return;
    case TimReg::Ccer: tim.CCER.value = value; return;
    case TimReg::Cnt: tim.CNT.value = value; return;
    case TimReg::Psc: tim.PSC.value = value & 0xFFFFU; return;
    case TimReg::Arr:
        if ((tim.CR1.value & kCen) != 0U && encoderMode(tim)) {
            breach(rules::kTimEncoder, unitName("TIM", i) + " ARR written while it counts.");
        }
        tim.ARR.value = value;
        if ((tim.CR1.value & kArpe) == 0U) { state.reload = value; }
        return;
    case TimReg::Bdtr: tim.BDTR.value = value; return;
    }
}

// -- USART ----------------------------------------------------------------------

void onRead(const void *reg, UsartReg which)
{
    const size_t i = indexOf(chip.usart, reg);
    USART_TypeDef &usart = chip.usart[i];
    if (!usartClocked(i)) { return; }
    if (which == UsartReg::Isr) { usart.ISR.value = outside->usartIsr(usart); }
    if (which == UsartReg::Rdr) { usart.RDR.value = outside->usartRdr(usart); }
}

void onWrite(void *reg, UsartReg which, uint32_t value)
{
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
    case UsartReg::Cr3: configure(usart.CR3.value, 0x0030'FB3EU, "CR3"); return; // WUS, DEP to ONEBIT, CTSE, RTSE, SCEN to IREN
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
