#include "stm32_octospi/indirect.hpp"

#include "stm32h7xx.h"

namespace stm32_octospi {
namespace {

using stm32_nor::Result;
constexpr uint32_t kClearFlags = OCTOSPI_FCR_CTEF | OCTOSPI_FCR_CTCF | OCTOSPI_FCR_CSMF | OCTOSPI_FCR_CTOF;
constexpr uint32_t kFaultFlags = OCTOSPI_SR_TEF | OCTOSPI_SR_TOF;
constexpr uint32_t kFifoSize = 32;
constexpr uint32_t kSetupTimeoutUs = 1000;

void setAf(Pin pin, bool pull_up)
{
    const uint32_t shift = 2u * pin.number;
    auto& gpio = *reinterpret_cast<GPIO_TypeDef*>(GPIOA_BASE + pin.port * (GPIOB_BASE - GPIOA_BASE));
    gpio.OTYPER = gpio.OTYPER & ~(1u << pin.number);
    gpio.OSPEEDR = (gpio.OSPEEDR & ~(3u << shift)) | (2u << shift);
    gpio.PUPDR = (gpio.PUPDR & ~(3u << shift)) | (static_cast<uint32_t>(pull_up) << shift);
    auto& afr = gpio.AFR[pin.number / 8u];
    const auto af_shift = 4u * (pin.number % 8u);
    afr = (afr & ~(15u << af_shift)) | (static_cast<uint32_t>(pin.af) << af_shift);
    gpio.MODER = (gpio.MODER & ~(3u << shift)) | (2u << shift);
}

}  // namespace

bool Indirect::start(const std::array<Pin, 6>& pins, uint8_t prescaler)
{
    if (m_running || !m_clock || !m_delay || (RCC->AHB3ENR & RCC_AHB3ENR_OSPI2EN) != 0u) {
        return false;
    }
    uint32_t gpio_clocks = 0;
    for (const auto pin : pins) {
        if (pin.port > 7 || pin.number > 15 || pin.af > 15) {
            return false;
        }
        gpio_clocks |= 1u << pin.port;
    }

    RCC->D1CCIPR = RCC->D1CCIPR & ~RCC_D1CCIPR_OCTOSPISEL;
    RCC->AHB3ENR = RCC->AHB3ENR | RCC_AHB3ENR_OSPI1EN | RCC_AHB3ENR_IOMNGREN;
    RCC->AHB4ENR = RCC->AHB4ENR | gpio_clocks;
    (void)RCC->AHB4ENR;
    RCC->AHB3RSTR = RCC->AHB3RSTR | RCC_AHB3RSTR_OSPI1RST;
    (void)RCC->AHB3RSTR;
    RCC->AHB3RSTR = RCC->AHB3RSTR & ~RCC_AHB3RSTR_OSPI1RST;
    (void)RCC->AHB3RSTR;

    OCTOSPIM->CR = 0u;
    OCTOSPIM->PCR[1] = 0u;
    OCTOSPIM->PCR[0] = OCTOSPIM_PCR_CLKEN | OCTOSPIM_PCR_NCSEN | OCTOSPIM_PCR_IOLEN;

    // Mode 0, regular SPI, 8 MiB, delay block bypassed, four idle SCK cycles.
    OCTOSPI1->DCR1 = OCTOSPI_DCR1_DLYBYP | (22u << OCTOSPI_DCR1_DEVSIZE_Pos) |
                     (3u << OCTOSPI_DCR1_CSHT_Pos);
    OCTOSPI1->DCR2 = prescaler;
    OCTOSPI1->CR = OCTOSPI_CR_EN;
    for (size_t i = 0; i < pins.size(); ++i) {
        setAf(pins[i], i == 1 || i >= 4);  // Keep NCS, WP# and HOLD# high when idle.
    }
    m_running = true;
    return true;
}

Result Indirect::recover(Result error)
{
    // Complete outstanding register/FIFO transactions before ABORT (RM0468).
    __DSB();
    OCTOSPI1->CR = OCTOSPI1->CR | OCTOSPI_CR_ABORT;
    const auto started = nowUs();
    while ((OCTOSPI1->SR & OCTOSPI_SR_BUSY) != 0 || (OCTOSPI1->CR & OCTOSPI_CR_ABORT) != 0) {
        if (nowUs() - started >= kSetupTimeoutUs) {
            RCC->AHB3RSTR = RCC->AHB3RSTR | RCC_AHB3RSTR_OSPI1RST;
            (void)RCC->AHB3RSTR;
            RCC->AHB3RSTR = RCC->AHB3RSTR & ~RCC_AHB3RSTR_OSPI1RST;
            (void)RCC->AHB3RSTR;
            m_running = false;
            return error;
        }
    }
    OCTOSPI1->FCR = kClearFlags;
    return error;
}

Result Indirect::transfer(const stm32_nor::Command& cmd, std::span<const uint8_t> tx,
                          std::span<uint8_t> rx)
{
    if (!m_running) {
        return Result::NotReady;
    }
    const auto bytes = rx.empty() ? tx.size() : rx.size();
    if ((!rx.empty() && !tx.empty()) || cmd.address > 0xffffffu || cmd.dummy_cycles > 31 ||
        bytes > stm32_nor::W25q64::kCapacity) {
        return Result::InvalidRange;
    }
    const auto started = nowUs();
    const uint64_t timeout_us = kSetupTimeoutUs + 16u * static_cast<uint64_t>(bytes);
    while ((OCTOSPI1->SR & OCTOSPI_SR_BUSY) != 0) {
        if (nowUs() - started >= kSetupTimeoutUs) {
            return recover(Result::Timeout);
        }
    }
    OCTOSPI1->FCR = kClearFlags;
    OCTOSPI1->CR = OCTOSPI_CR_EN | (rx.empty() ? 0u : OCTOSPI_CR_FMODE_0);
    OCTOSPI1->DLR = bytes ? static_cast<uint32_t>(bytes - 1u) : 0u;
    OCTOSPI1->TCR = cmd.dummy_cycles;
    const uint32_t address = cmd.has_address ? OCTOSPI_CCR_ADMODE_0 | OCTOSPI_CCR_ADSIZE_1 : 0u;
    const uint32_t data = bytes ? (cmd.quad_data ? 3u : 1u) << OCTOSPI_CCR_DMODE_Pos : 0u;
    OCTOSPI1->CCR = OCTOSPI_CCR_IMODE_0 | address | data;
    OCTOSPI1->IR = cmd.opcode;
    if (cmd.has_address) {
        OCTOSPI1->AR = cmd.address;
    }

    auto& dr = *reinterpret_cast<volatile uint8_t*>(&OCTOSPI1->DR);
    size_t done = 0;
    for (;;) {
        const uint32_t status = OCTOSPI1->SR;
        if ((status & kFaultFlags) != 0) {
            return recover(Result::Io);
        }
        if (done == bytes && (status & (OCTOSPI_SR_TCF | OCTOSPI_SR_BUSY)) == OCTOSPI_SR_TCF) {
            OCTOSPI1->FCR = OCTOSPI_FCR_CTCF;
            return Result::Ok;
        }
        if (nowUs() - started >= timeout_us) {
            return recover(Result::Timeout);
        }
        if (done < bytes) {
            const uint32_t fifo = (status & OCTOSPI_SR_FLEVEL) >> OCTOSPI_SR_FLEVEL_Pos;
            if (!rx.empty() && fifo > 0) {
                rx[done++] = dr;
            } else if (!tx.empty() && fifo < kFifoSize) {
                dr = tx[done++];
            }
        }
    }
}

}  // namespace stm32_octospi
