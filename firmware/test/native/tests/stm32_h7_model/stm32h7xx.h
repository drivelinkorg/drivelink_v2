#pragma once
// The STM32H723 as its drivers see it: the registers of GPIO, RCC, SYSCFG, SPI,
// DMA, DMAMUX, I2C, TIM and USART in host memory. A HookedReg calls the model
// (model.cpp) on every read and write, which acts as the chip would and records a
// broken hardware rule. The other registers are plain words, because the drivers
// take references to them; the model looks at those on the next hooked access.
// README.md lists the rules and what the model can't see.
#include <array>
#include <cstddef>
#include <cstdint>

#include "../stm32_irq_shim.hpp"

namespace h7_model {
enum class GpioReg : uint8_t { Bsrr };
enum class SpiReg : uint8_t { Cr1, Cr2, Cfg1, Cfg2, Ier, Ifcr };
enum class StreamReg : uint8_t { Cr, Ndtr, Par, M0ar, Fcr };
enum class DmaReg : uint8_t { Lifcr, Hifcr };
enum class I2cReg : uint8_t { Cr1, Cr2, Timingr, Isr, Icr, Rxdr, Txdr };
enum class TimReg : uint8_t { Cr1, Cr2, Smcr, Sr, Egr, Ccer, Cnt, Psc, Arr, Bdtr };
enum class UsartReg : uint8_t { Cr1, Cr2, Cr3, Brr, Rtor, Rqr, Isr, Icr, Rdr, Tdr, Presc };

void onRead(const void *reg, GpioReg which);
void onRead(const void *reg, SpiReg which);
void onRead(const void *reg, StreamReg which);
void onRead(const void *reg, DmaReg which);
void onRead(const void *reg, I2cReg which);
void onRead(const void *reg, TimReg which);
void onRead(const void *reg, UsartReg which);
void onWrite(void *reg, GpioReg which, uint32_t value);
void onWrite(void *reg, SpiReg which, uint32_t value);
void onWrite(void *reg, StreamReg which, uint32_t value);
void onWrite(void *reg, DmaReg which, uint32_t value);
void onWrite(void *reg, I2cReg which, uint32_t value);
void onWrite(void *reg, TimReg which, uint32_t value);
void onWrite(void *reg, UsartReg which, uint32_t value);
} // namespace h7_model

struct GPIO_TypeDef {
    uint32_t MODER = 0;
    uint32_t OTYPER = 0;
    uint32_t OSPEEDR = 0;
    uint32_t PUPDR = 0;
    uint32_t IDR = 0;
    uint32_t ODR = 0;
    HookedReg<h7_model::GpioReg::Bsrr> BSRR;
    uint32_t LCKR = 0;
    uint32_t AFR[2] = {0, 0};
};

struct RCC_TypeDef {
    uint32_t CR = 0;
    uint32_t AHB1ENR = 0;
    uint32_t AHB4ENR = 0;
    uint32_t APB4ENR = 0;
    uint32_t APB1LENR = 0;
    uint32_t APB2ENR = 0;
    uint32_t APB4RSTR = 0;
    uint32_t APB1LRSTR = 0;
    uint32_t APB2RSTR = 0;
};

struct SYSCFG_TypeDef {
    uint32_t CCCSR = 0;
};

struct SPI_TypeDef {
    HookedReg<h7_model::SpiReg::Cr1> CR1;
    HookedReg<h7_model::SpiReg::Cr2> CR2;
    HookedReg<h7_model::SpiReg::Cfg1> CFG1;
    HookedReg<h7_model::SpiReg::Cfg2> CFG2;
    HookedReg<h7_model::SpiReg::Ier> IER;
    uint32_t SR = 0;
    HookedReg<h7_model::SpiReg::Ifcr> IFCR;
    uint32_t RESERVED0 = 0;
    uint32_t TXDR = 0;
    uint32_t RESERVED1[3] = {0, 0, 0};
    uint32_t RXDR = 0;
};

struct DMA_Stream_TypeDef {
    HookedReg<h7_model::StreamReg::Cr> CR;
    HookedReg<h7_model::StreamReg::Ndtr> NDTR;
    HookedReg<h7_model::StreamReg::Par> PAR;
    HookedReg<h7_model::StreamReg::M0ar> M0AR;
    uint32_t M1AR = 0;
    HookedReg<h7_model::StreamReg::Fcr> FCR;
};

struct DMA_TypeDef {
    uint32_t LISR = 0;
    uint32_t HISR = 0;
    HookedReg<h7_model::DmaReg::Lifcr> LIFCR;
    HookedReg<h7_model::DmaReg::Hifcr> HIFCR;
};

struct DMAMUX_Channel_TypeDef {
    uint32_t CCR = 0;
};

struct I2C_TypeDef {
    HookedReg<h7_model::I2cReg::Cr1> CR1;
    HookedReg<h7_model::I2cReg::Cr2> CR2;
    uint32_t OAR1 = 0;
    uint32_t OAR2 = 0;
    HookedReg<h7_model::I2cReg::Timingr> TIMINGR;
    uint32_t TIMEOUTR = 0;
    HookedReg<h7_model::I2cReg::Isr> ISR;
    HookedReg<h7_model::I2cReg::Icr> ICR;
    uint32_t PECR = 0;
    HookedReg<h7_model::I2cReg::Rxdr> RXDR;
    HookedReg<h7_model::I2cReg::Txdr> TXDR;
};

struct TIM_TypeDef {
    HookedReg<h7_model::TimReg::Cr1> CR1;
    HookedReg<h7_model::TimReg::Cr2> CR2;
    HookedReg<h7_model::TimReg::Smcr> SMCR;
    uint32_t DIER = 0;
    HookedReg<h7_model::TimReg::Sr> SR;
    HookedReg<h7_model::TimReg::Egr> EGR;
    uint32_t CCMR1 = 0;
    uint32_t CCMR2 = 0;
    HookedReg<h7_model::TimReg::Ccer> CCER;
    HookedReg<h7_model::TimReg::Cnt> CNT;
    HookedReg<h7_model::TimReg::Psc> PSC;
    HookedReg<h7_model::TimReg::Arr> ARR;
    uint32_t RCR = 0;
    uint32_t CCR1 = 0;
    uint32_t CCR2 = 0;
    uint32_t CCR3 = 0;
    uint32_t CCR4 = 0;
    HookedReg<h7_model::TimReg::Bdtr> BDTR;
};

struct USART_TypeDef {
    HookedReg<h7_model::UsartReg::Cr1> CR1;
    HookedReg<h7_model::UsartReg::Cr2> CR2;
    HookedReg<h7_model::UsartReg::Cr3> CR3;
    HookedReg<h7_model::UsartReg::Brr> BRR;
    uint32_t GTPR = 0;
    HookedReg<h7_model::UsartReg::Rtor> RTOR;
    HookedReg<h7_model::UsartReg::Rqr> RQR;
    HookedReg<h7_model::UsartReg::Isr> ISR;
    HookedReg<h7_model::UsartReg::Icr> ICR;
    HookedReg<h7_model::UsartReg::Rdr> RDR;
    HookedReg<h7_model::UsartReg::Tdr> TDR;
    HookedReg<h7_model::UsartReg::Presc> PRESC;
};

namespace h7_model {

/// Every block at its unit number less one: `spi[1]` is SPI2, `tim[2]` TIM3.
/// DMA1's streams and DMAMUX1 channels are 0 to 7, DMA2's 8 to 15.
struct Chip {
    std::array<GPIO_TypeDef, 11> gpio;
    RCC_TypeDef rcc;
    SYSCFG_TypeDef syscfg;
    std::array<SPI_TypeDef, 5> spi;
    std::array<DMA_TypeDef, 2> dma;
    std::array<DMA_Stream_TypeDef, 16> stream;
    std::array<DMAMUX_Channel_TypeDef, 16> dmamux;
    std::array<I2C_TypeDef, 5> i2c;
    std::array<TIM_TypeDef, 17> tim;
    std::array<USART_TypeDef, 10> usart;
};
extern Chip chip;

/// What a test connects to the chip: a bus, a line, a log. The model calls it
/// after an access has passed the rules and changed the registers.
struct Outside {
    virtual ~Outside() = default;
    virtual void pin(uint8_t /*code*/, bool /*level*/) {}
    virtual void spiCr1(SPI_TypeDef &, uint32_t /*before*/, uint32_t /*written*/) {}
    virtual void spiIer(SPI_TypeDef &) {}
    /// PE went low for long enough: the transfer stopped and the flags are at reset.
    virtual void i2cReset(I2C_TypeDef &) {}
    /// CR2 as written; START stays set in the register until the bus clears it.
    virtual void i2cCr2(I2C_TypeDef &, uint32_t /*written*/) {}
    virtual void i2cFlushed(I2C_TypeDef &) {}
    virtual void i2cTxdr(I2C_TypeDef &, uint8_t /*byte*/) {}
    virtual uint32_t usartIsr(USART_TypeDef &usart) { return usart.ISR.value; }
    virtual uint32_t usartRdr(USART_TypeDef &usart) { return usart.RDR.value; }
    virtual void usartIcr(USART_TypeDef &, uint32_t /*written*/) {}
    virtual void usartRqr(USART_TypeDef &, uint32_t /*written*/) {}
    virtual void usartTdr(USART_TypeDef &, uint8_t /*byte*/) {}
};

/// A fixture's chip: at reset with `outside` connected, and at the end of the
/// case checked for broken rules. Declare it before the drivers under test, so
/// that their destructors run first.
class Session {
public:
    explicit Session(Outside *outside = nullptr);
    ~Session();
    Session(const Session &) = delete;
    Session &operator=(const Session &) = delete;
};

/// Looks at the plain registers now; a case that takes a breach of one calls it first.
void sync();

/// Model time, which also passes with each read of a timer's CNT. Only a timer's
/// inputs use it: a pin given to a timer with its pull-up goes high after
/// `kPullUpRiseUs`, passes the input filter, and counts if the encoder runs by then.
void advance(uint32_t us);
inline constexpr uint32_t kPullUpRiseUs = 5; ///< about 40 kOhm into the pin and a cable
inline constexpr uint32_t kTimerHz = 240'000'000;

} // namespace h7_model

#define RCC (&h7_model::chip.rcc)
#define SYSCFG (&h7_model::chip.syscfg)
#define GPIOA_BASE (reinterpret_cast<uintptr_t>(&h7_model::chip.gpio[0]))
#define GPIOB_BASE (reinterpret_cast<uintptr_t>(&h7_model::chip.gpio[1]))
// Bits as in ST's stm32h723xx.h.
#define RCC_CR_CSION (1U << 7)
#define RCC_APB4ENR_SYSCFGEN (1U << 1)
#define SYSCFG_CCCSR_EN (1U << 0)
#define SYSCFG_CCCSR_CS (1U << 1)
#define SYSCFG_CCCSR_READY (1U << 8)
#define SYSCFG_CCCSR_HSLV (1U << 16)
