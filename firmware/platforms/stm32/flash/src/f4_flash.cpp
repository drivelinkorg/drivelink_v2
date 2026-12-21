#include "stm32_flash/f4_flash.hpp"

#include <algorithm>
#include <cstring>

#include "stm32_device.h"

// Register sequences: RM0383 Rev 4 §3.5 (unlock, x32 sector erase, word
// program, caches) and §3.8 (FLASH_SR, FLASH_CR). PR #338 lists each fact.
#define DL_RAMFUNC __attribute__((section(".ramfunc"), long_call, noinline))

namespace stm32_flash::f4 {
namespace {

constexpr uint32_t kKey1 = 0x45670123u;
constexpr uint32_t kKey2 = 0xCDEF89ABu;
constexpr uint32_t kIwdgReload = 0xAAAAu;
/// The error flags (rc_w1) an erase or program can set.
constexpr uint32_t kErrors = FLASH_SR_PGSERR | FLASH_SR_PGPERR | FLASH_SR_PGAERR | FLASH_SR_WRPERR | FLASH_SR_OPERR;
/// A set but reserved FLASH_SR bit marks a wait that never ended.
constexpr uint32_t kTimedOut = 1u << 31;
/// A reserved FLASH_SR bit marks a word that read back other than written.
constexpr uint32_t kVerifyFailed = 1u << 30;
constexpr uint32_t kWaitLimit = 1u << 28;
constexpr uint32_t kPsizeX32 = FLASH_CR_PSIZE_1;

DL_RAMFUNC uint32_t waitIdle(uint32_t kick) {
    for (uint32_t spins = 0; (FLASH->SR & FLASH_SR_BSY) != 0u; ++spins) {
        if (spins == kWaitLimit) {
            return FLASH->SR | kTimedOut;
        }
        if (kick != 0u) {
            IWDG->KR = kIwdgReload;
        }
    }
    return FLASH->SR;
}

DL_RAMFUNC uint32_t programWord(volatile uint32_t* dst, uint32_t word, uint32_t kick) {
    if ((waitIdle(kick) & kTimedOut) != 0u) {
        return kTimedOut;
    }
    FLASH->CR = (FLASH->CR & ~(FLASH_CR_PSIZE | FLASH_CR_SER | FLASH_CR_MER | FLASH_CR_SNB)) | kPsizeX32 |
                FLASH_CR_PG;
    __DSB();
    *dst = word;
    __DSB();
    const uint32_t sr = waitIdle(kick);
    FLASH->CR = FLASH->CR & ~FLASH_CR_PG;
    return sr;
}

bool unlock() {
    if ((FLASH->CR & FLASH_CR_LOCK) != 0u) {
        FLASH->KEYR = kKey1;
        FLASH->KEYR = kKey2;
    }
    return (FLASH->CR & FLASH_CR_LOCK) == 0u;
}

void lock() { FLASH->CR = FLASH->CR | FLASH_CR_LOCK; }

/// Flush the ART caches with them off (RM0383 §3.5.4), then turn them back on as they were.
void flushCaches() {
    const uint32_t acr = FLASH->ACR;
    FLASH->ACR = acr & ~(FLASH_ACR_ICEN | FLASH_ACR_DCEN);
    FLASH->ACR = (acr & ~(FLASH_ACR_ICEN | FLASH_ACR_DCEN)) | FLASH_ACR_ICRST | FLASH_ACR_DCRST;
    FLASH->ACR = acr & ~(FLASH_ACR_ICRST | FLASH_ACR_DCRST);
}

}  // namespace

uint32_t F4Flash::capacity() const { return validRange(kF411, m_range) ? rangeBytes(kF411, m_range) : 0u; }

bool F4Flash::read(uint32_t offset, std::span<uint8_t> out) {
    // capacity() is 0 for an invalid range, so the bounds check covers it.
    if (out.size() > capacity() || !inRange(kF411, m_range, offset, static_cast<uint32_t>(out.size()))) {
        return false;
    }
    const auto* flash = reinterpret_cast<const uint8_t*>(rangeAddress(kF411, m_range, offset));
    std::copy(flash, flash + out.size(), out.begin());
    return true;
}

bool F4Flash::startErase(uint32_t index) {
    if (!validRange(kF411, m_range) || index >= m_range.count || m_erasing || (FLASH->SR & FLASH_SR_BSY) != 0u ||
        !unlock()) {
        return false;
    }
    FLASH->SR = kErrors | FLASH_SR_EOP;
    FLASH->CR = (FLASH->CR & ~(FLASH_CR_PSIZE | FLASH_CR_SNB | FLASH_CR_MER | FLASH_CR_PG)) | kPsizeX32 |
                FLASH_CR_SER | (bankSector(m_range, index) << FLASH_CR_SNB_Pos);
    FLASH->CR = FLASH->CR | FLASH_CR_STRT;
    __DSB();
    m_erasing = true;
    return true;
}

fw_update::SectoredFlash::EraseState F4Flash::pollErase() {
    if (!m_erasing) {
        return EraseState::Idle;
    }
    if ((FLASH->SR & FLASH_SR_BSY) != 0u) {
        if (m_kick) {
            IWDG->KR = kIwdgReload;
        }
        return EraseState::Busy;
    }
    const uint32_t sr = FLASH->SR;
    FLASH->CR = FLASH->CR & ~(FLASH_CR_SER | FLASH_CR_SNB);
    FLASH->SR = kErrors | FLASH_SR_EOP;
    lock();
    flushCaches();
    m_erasing = false;
    if ((sr & kErrors) != 0u) {
        m_errors = sr & kErrors;
        return EraseState::Failed;
    }
    return EraseState::Done;
}

bool F4Flash::program(uint32_t offset, std::span<const uint8_t> data) {
    // capacity() is 0 for an invalid range; no erase may run meanwhile.
    if (m_erasing || data.size() > capacity()) {
        return false;
    }
    const auto size = static_cast<uint32_t>(data.size());
    if (!programmable(kF411, m_range, offset, size) || !unlock()) {
        return false;
    }
    FLASH->SR = kErrors | FLASH_SR_EOP;
    bool ok = true;
    for (uint32_t done = 0; ok && done < size; done += 4u) {
        auto* dst = reinterpret_cast<volatile uint32_t*>(rangeAddress(kF411, m_range, offset + done));
        uint32_t word = 0u;
        std::memcpy(&word, data.data() + done, 4u);
        // A word is programmed once after an erase; anything else is a caller bug.
        if (*dst != 0xFFFF'FFFFu) {
            ok = false;
            break;
        }
        const uint32_t sr = programWord(dst, word, m_kick ? 1u : 0u);
        if ((sr & (kErrors | kTimedOut)) != 0u || *dst != word) {
            m_errors = (sr & (kErrors | kTimedOut)) != 0u ? sr & (kErrors | kTimedOut) : kVerifyFailed;
            FLASH->SR = kErrors | FLASH_SR_EOP;
            ok = false;
        }
    }
    lock();
    return ok;
}

bool hardwareIwdg() {
    // WDG_SW clear: the hardware watchdog (RM0383 §3.6.1).
    return (FLASH->OPTCR & FLASH_OPTCR_WDG_SW) == 0u;
}

}  // namespace stm32_flash::f4
