#include "stm32_cm7/sram_retention.hpp"

#include "stm32h7xx.h"

namespace stm32_cm7 {

void writeRetainedWords(
    volatile uint32_t* dst,
    const uint32_t* src,
    size_t word_count,
    volatile uint32_t* ecc_flush_word) {
    for (size_t i = 0; i < word_count; ++i) {
        dst[i] = src[i];
    }
    __DSB();
    for (size_t i = 0; i < word_count; ++i) {
        const volatile uint32_t readback = dst[i];
        (void)readback;
    }
    if (ecc_flush_word != nullptr) {
        // Write-only (never read before writing on POR/BOR uninitialized ECC).
        *ecc_flush_word = 0x5A5AA5A5u;
        __DSB();
        const volatile uint32_t flush_rb = *ecc_flush_word;
        (void)flush_rb;
    }
    __DSB();
    __ISB();
}

namespace {

volatile stm32_boot::HandoffBlock& backupAt(volatile uint32_t* marker) {
    return *reinterpret_cast<volatile stm32_boot::HandoffBlock*>(
        reinterpret_cast<uintptr_t>(marker) + stm32_boot::kHandoffBackupOffset);
}

}  // namespace

void initializeHandoffBlock(
    volatile stm32_boot::HandoffBlock& dst,
    const stm32_boot::HandoffBlock& src,
    volatile uint32_t* ecc_flush_word) {
    const auto* src_words = reinterpret_cast<const uint32_t*>(&src);
    auto* dst_words = reinterpret_cast<volatile uint32_t*>(&dst);
    constexpr size_t total_words = sizeof(stm32_boot::HandoffBlock) / sizeof(uint32_t);
    writeRetainedWords(dst_words, src_words, total_words, ecc_flush_word);
}

bool readHandoffBlock(
    const volatile stm32_boot::HandoffBlock& src,
    stm32_boot::HandoffBlock& out,
    volatile uint32_t* ecc_flush_word) {
    return stm32_boot::recoverHandoff(src, backupAt(ecc_flush_word), *ecc_flush_word, out);
}

void writeHandoffBlock(
    volatile stm32_boot::HandoffBlock& dst,
    const stm32_boot::HandoffBlock& src,
    volatile uint32_t* ecc_flush_word) {
    stm32_boot::publishHandoff(dst, backupAt(ecc_flush_word), ecc_flush_word, src,
        [ecc_flush_word](volatile uint32_t* dest, const uint32_t* source, size_t words) {
            // Use a distinct flush word to preserve the backup marker.
            writeRetainedWords(dest, source, words, ecc_flush_word + 1);
        });
}

}  // namespace stm32_cm7
