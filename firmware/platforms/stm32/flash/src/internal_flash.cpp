#include "stm32_flash/internal_flash.hpp"

#include <array>
#include <cstring>

#include "fw_update/crc32.hpp"
#include "stm32h7xx.h"

// Register sequences follow RM0468 section 4 and the STM32CubeH7 HAL
// (FLASH_Erase_Sector, HAL_FLASH_Program, FLASH_WaitForLastOperation).
#define DL_RAMFUNC __attribute__((section(".ramfunc"), long_call, noinline))

namespace stm32_flash {
namespace {

constexpr uint32_t kKey1 = 0x45670123u;
constexpr uint32_t kKey2 = 0xCDEF89ABu;
constexpr uint32_t kIwdgRefresh = 0xAAAAu;
constexpr uint32_t kWriteErrors =
    FLASH_SR_WRPERR | FLASH_SR_PGSERR | FLASH_SR_STRBERR | FLASH_SR_INCERR | FLASH_SR_OPERR;
constexpr uint32_t kAllFlags = FLASH_SR_EOP | kWriteErrors | FLASH_SR_RDPERR | FLASH_SR_RDSERR |
                               FLASH_SR_SNECCERR | FLASH_SR_DBECCERR | FLASH_SR_CRCRDERR;
// waitQueue() sets this reserved SR1 bit when the queue never drains. The
// bound is far past the datasheet's longest sector erase at any clock this
// code runs at (64 MHz in the loader, up to 550 MHz in the app); it turns a
// wedged flash interface into an error instead of a hang that the IWDG kicks
// below would hide.
constexpr uint32_t kTimedOut = 1u << 31;
constexpr uint32_t kWaitLimit = 1u << 30;
constexpr uint32_t kFailed = kWriteErrors | kTimedOut;
constexpr uint32_t kWordsPerFlashWord = kH723.flash_word / 4u;
constexpr uint32_t kCrcChunk = 4096u;

// Everything below that runs while the bank is busy lives in ITCM and calls
// nothing outside it, so the core never fetches from the bank being erased.
DL_RAMFUNC uint32_t waitQueue(uint32_t kick) {
    for (uint32_t spins = 0; (FLASH->SR1 & FLASH_SR_QW) != 0u; ++spins) {
        if (spins == kWaitLimit) {
            return FLASH->SR1 | kTimedOut;
        }
        if (kick != 0u) {
            IWDG1->KR = kIwdgRefresh;
        }
    }
    return FLASH->SR1;
}

DL_RAMFUNC uint32_t eraseInRam(uint32_t sector, uint32_t kick) {
    if ((waitQueue(kick) & kTimedOut) != 0u) {
        return kTimedOut;
    }
    FLASH->CR1 = FLASH->CR1 & ~(FLASH_CR_PSIZE | FLASH_CR_SNB);
    // x32 parallelism is the HAL's FLASH_VOLTAGE_RANGE_3 (VOS0 to VOS3).
    FLASH->CR1 = FLASH->CR1 | FLASH_CR_SER | FLASH_CR_PSIZE_1 | (sector << FLASH_CR_SNB_Pos) |
                 FLASH_CR_START;
    __DSB();
    const uint32_t sr = waitQueue(kick);
    FLASH->CR1 = FLASH->CR1 & ~(FLASH_CR_SER | FLASH_CR_SNB);
    return sr;
}

DL_RAMFUNC uint32_t programInRam(volatile uint32_t* dst, const uint32_t* src, uint32_t kick) {
    if ((waitQueue(kick) & kTimedOut) != 0u) {
        return kTimedOut;
    }
    FLASH->CR1 = FLASH->CR1 | FLASH_CR_PG;
    __ISB();
    __DSB();
    for (uint32_t i = 0; i < kWordsPerFlashWord; ++i) {
        dst[i] = src[i];
    }
    __ISB();
    __DSB();
    const uint32_t sr = waitQueue(kick);
    FLASH->CR1 = FLASH->CR1 & ~FLASH_CR_PG;
    return sr;
}

bool unlock() {
    if ((FLASH->CR1 & FLASH_CR_LOCK) != 0u) {
        FLASH->KEYR1 = kKey1;
        FLASH->KEYR1 = kKey2;
    }
    return (FLASH->CR1 & FLASH_CR_LOCK) == 0u;
}

void lock() { FLASH->CR1 = FLASH->CR1 | FLASH_CR_LOCK; }

void invalidateCache(uint32_t address, uint32_t size) {
    if ((SCB->CCR & SCB_CCR_DC_Msk) != 0u) {
        SCB_InvalidateDCache_by_Addr(reinterpret_cast<void*>(address), static_cast<int32_t>(size));
    }
}

/// Reads flash with precise bus faults ignored (FAULTMASK plus BFHFNMIGN), so
/// a double ECC error sets DBECCERR1 instead of faulting.
class EccGuard {
public:
    EccGuard() : m_faultmask(__get_FAULTMASK()), m_ccr(SCB->CCR) {
        __set_FAULTMASK(1u);
        FLASH->CCR1 = FLASH_SR_SNECCERR | FLASH_SR_DBECCERR;
        SCB->CCR = m_ccr | SCB_CCR_BFHFNMIGN_Msk;
        __DSB();
        __ISB();
    }
    ~EccGuard() {
        __DSB();
        SCB->CCR = m_ccr;
        __DSB();
        __ISB();
        __set_FAULTMASK(m_faultmask);
    }
    EccGuard(const EccGuard&) = delete;
    EccGuard& operator=(const EccGuard&) = delete;

    bool clean() {
        __DSB();
        if ((FLASH->SR1 & FLASH_SR_DBECCERR) == 0u) {
            return true;
        }
        // Drop the ignored bus fault's status so a later fault report is not misread.
        SCB->CFSR = SCB->CFSR & 0x0000FF00u;
        FLASH->CCR1 = FLASH_SR_SNECCERR | FLASH_SR_DBECCERR;
        return false;
    }

private:
    uint32_t m_faultmask;
    uint32_t m_ccr;
};

bool guardedRead(uint32_t address, uint8_t* out, uint32_t size) {
    EccGuard guard;
    uint32_t i = 0;
    for (; i < size && ((address + i) & 3u) != 0u; ++i) {
        out[i] = *reinterpret_cast<const volatile uint8_t*>(address + i);
    }
    for (; size - i >= 4u; i += 4u) {
        const uint32_t word = *reinterpret_cast<const volatile uint32_t*>(address + i);
        std::memcpy(out + i, &word, 4u);
    }
    for (; i < size; ++i) {
        out[i] = *reinterpret_cast<const volatile uint8_t*>(address + i);
    }
    return guard.clean();
}

class IrqMask {
public:
    IrqMask() : m_primask(__get_PRIMASK()) { __disable_irq(); }
    ~IrqMask() { __set_PRIMASK(m_primask); }
    IrqMask(const IrqMask&) = delete;
    IrqMask& operator=(const IrqMask&) = delete;

private:
    uint32_t m_primask;
};

void crcStart() {
    RCC->AHB4ENR = RCC->AHB4ENR | RCC_AHB4ENR_CRCEN;
    (void)RCC->AHB4ENR;
    CRC->INIT = 0xFFFFFFFFu;
    CRC->POL = 0x04C11DB7u;
    // 32-bit polynomial, input bit-reversed by word, output reversed: DR then
    // holds the reflected CRC-32 register, the same running value as
    // fw_update::crc32Update() before its final XOR.
    CRC->CR = CRC_CR_REV_IN | CRC_CR_REV_OUT | CRC_CR_RESET;
}

void crcStop() { RCC->AHB4ENR = RCC->AHB4ENR & ~RCC_AHB4ENR_CRCEN; }

}  // namespace

bool hardwareIwdg() { return (FLASH->OPTSR_CUR & FLASH_OPTSR_IWDG1_SW) == 0u; }

uint32_t InternalFlash::capacity() const {
    return validRegion(kH723, m_region) ? regionBytes(kH723, m_region) : 0u;
}

bool InternalFlash::read(uint32_t offset, std::span<uint8_t> out) {
    const auto size = static_cast<uint32_t>(out.size());
    if (!validRegion(kH723, m_region) || out.size() > UINT32_MAX || !inRegion(kH723, m_region, offset, size)) {
        return false;
    }
    return guardedRead(regionAddress(kH723, m_region, offset), out.data(), size);
}

bool InternalFlash::eraseSector(uint32_t index) {
    if (!validRegion(kH723, m_region) || index >= m_region.sector_count) {
        return false;
    }
    uint32_t sr = 0u;
    {
        IrqMask irq;
        if (!unlock()) {
            return false;
        }
        FLASH->CCR1 = kAllFlags;
        sr = eraseInRam(bankSector(m_region, index), m_kick ? 1u : 0u);
        FLASH->CCR1 = kAllFlags;
        lock();
    }
    invalidateCache(regionAddress(kH723, m_region, index * kH723.sector_size), kH723.sector_size);
    return (sr & kFailed) == 0u;
}

bool InternalFlash::program(uint32_t offset, std::span<const uint8_t> data) {
    const auto size = static_cast<uint32_t>(data.size());
    if (!validRegion(kH723, m_region) || data.size() > UINT32_MAX ||
        !programmable(kH723, m_region, offset, size)) {
        return false;
    }
    std::array<uint32_t, kWordsPerFlashWord> words{};
    std::array<uint8_t, kH723.flash_word> check{};
    for (uint32_t done = 0; done < size; done += kH723.flash_word) {
        const uint32_t address = regionAddress(kH723, m_region, offset + done);
        // A flash word is programmed once after an erase; anything else is a caller bug.
        if (!guardedRead(address, check.data(), kH723.flash_word)) {
            return false;
        }
        for (const uint8_t b : check) {
            if (b != 0xFFu) {
                return false;
            }
        }
        std::memcpy(words.data(), data.data() + done, kH723.flash_word);
        uint32_t sr = 0u;
        {
            IrqMask irq;
            if (!unlock()) {
                return false;
            }
            FLASH->CCR1 = kAllFlags;
            sr = programInRam(reinterpret_cast<volatile uint32_t*>(address), words.data(),
                              m_kick ? 1u : 0u);
            FLASH->CCR1 = kAllFlags;
            lock();
        }
        invalidateCache(address, kH723.flash_word);
        if ((sr & kFailed) != 0u || !guardedRead(address, check.data(), kH723.flash_word) ||
            std::memcmp(check.data(), data.data() + done, kH723.flash_word) != 0) {
            return false;
        }
    }
    return true;
}

bool InternalFlash::hardwareCrcUsable() {
    if (m_hw_crc < 0) {
        static constexpr std::array<uint8_t, 8> kProbe = {'1', '2', '3', '4', '5', '6', '7', '8'};
        std::array<uint32_t, 2> words{};
        std::memcpy(words.data(), kProbe.data(), kProbe.size());
        crcStart();
        CRC->DR = words[0];
        CRC->DR = words[1];
        const uint32_t hw = CRC->DR;
        crcStop();
        m_hw_crc = hw == fw_update::crc32Update(fw_update::kCrc32Init, kProbe) ? 1 : 0;
    }
    return m_hw_crc == 1;
}

bool InternalFlash::crc32(uint32_t size, uint32_t& out) {
    if (size > capacity()) {
        return false;
    }
    if (!hardwareCrcUsable()) {
        return AppFlash::crc32(size, out);
    }
    const uint32_t base = regionAddress(kH723, m_region, 0u);
    const uint32_t words = size / 4u;
    crcStart();
    bool ok = true;
    for (uint32_t w = 0; ok && w < words;) {
        const uint32_t end = (words - w > kCrcChunk / 4u) ? w + kCrcChunk / 4u : words;
        EccGuard guard;
        for (; w < end; ++w) {
            CRC->DR = *reinterpret_cast<const volatile uint32_t*>(base + 4u * w);
        }
        ok = guard.clean();
        if (m_kick) {
            IWDG1->KR = kIwdgRefresh;
        }
    }
    uint32_t state = CRC->DR;
    crcStop();
    if (!ok) {
        return false;
    }
    std::array<uint8_t, 4> tail{};
    const uint32_t rest = size % 4u;
    if (rest != 0u) {
        if (!guardedRead(base + 4u * words, tail.data(), rest)) {
            return false;
        }
        state = fw_update::crc32Update(state, std::span(tail).first(rest));
    }
    out = fw_update::crc32Final(state);
    return true;
}

}  // namespace stm32_flash
