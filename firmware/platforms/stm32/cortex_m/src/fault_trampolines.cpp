#include "stm32_cm/fault_trampolines.hpp"

// Each fault vector passes the stacked frame, its reason and EXC_RETURN to
// drivelinkStm32FaultHandler(), which the image defines (cortex_m7/ for the
// H723's handoff record).

namespace stm32_cm {

void linkFaultTrampolines() {}

}  // namespace stm32_cm

extern "C" {

__attribute__((naked)) void HardFault_Handler(void) {
    __asm volatile(
        "tst lr, #4              \n"
        "ite eq                  \n"
        "mrseq r0, msp           \n"
        "mrsne r0, psp           \n"
        "mov r1, #1              \n"
        "mov r2, lr              \n"
        "b drivelinkStm32FaultHandler \n");
}

__attribute__((naked)) void MemManage_Handler(void) {
    __asm volatile(
        "tst lr, #4              \n"
        "ite eq                  \n"
        "mrseq r0, msp           \n"
        "mrsne r0, psp           \n"
        "mov r1, #2              \n"
        "mov r2, lr              \n"
        "b drivelinkStm32FaultHandler \n");
}

__attribute__((naked)) void BusFault_Handler(void) {
    __asm volatile(
        "tst lr, #4              \n"
        "ite eq                  \n"
        "mrseq r0, msp           \n"
        "mrsne r0, psp           \n"
        "mov r1, #3              \n"
        "mov r2, lr              \n"
        "b drivelinkStm32FaultHandler \n");
}

__attribute__((naked)) void UsageFault_Handler(void) {
    __asm volatile(
        "tst lr, #4              \n"
        "ite eq                  \n"
        "mrseq r0, msp           \n"
        "mrsne r0, psp           \n"
        "mov r1, #4              \n"
        "mov r2, lr              \n"
        "b drivelinkStm32FaultHandler \n");
}

__attribute__((naked)) void NMI_Handler(void) {
    __asm volatile(
        "tst lr, #4              \n"
        "ite eq                  \n"
        "mrseq r0, msp           \n"
        "mrsne r0, psp           \n"
        "mov r1, #8              \n"
        "mov r2, lr              \n"
        "b drivelinkStm32FaultHandler \n");
}

__attribute__((naked)) void Default_Handler(void) {
    __asm volatile(
        "tst lr, #4              \n"
        "ite eq                  \n"
        "mrseq r0, msp           \n"
        "mrsne r0, psp           \n"
        "mov r1, #8              \n"
        "mov r2, lr              \n"
        "b drivelinkStm32FaultHandler \n");
}

}  // extern "C"
