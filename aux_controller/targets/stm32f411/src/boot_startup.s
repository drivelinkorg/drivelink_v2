/* The aux bootloader's reset entry (linker/boot.ld, aux_controller/D-29): the only code that
 * runs from flash. It copies the SRAM image (the full vector table from
 * startup.s, code, constants and data) out of the bootloader's flash region,
 * zeroes .bss, points VTOR at the SRAM vector table and calls main()
 * (src/boot_main.cpp) there. */
  .syntax unified
  .cpu cortex-m4
  .fpu fpv4-sp-d16
  .thumb

.global BootReset_Handler

  /* Until VTOR moves to SRAM a fault resets the MCU. */
  .section .boot_vectors,"a",%progbits
  .type boot_vectors, %object
boot_vectors:
  .word _estack
  .word BootReset_Handler
  .word BootEarlyFault
  .word BootEarlyFault
  .word BootEarlyFault
  .word BootEarlyFault
  .word BootEarlyFault
  .size boot_vectors, .-boot_vectors

  .section .boot_entry,"ax",%progbits
  .type BootReset_Handler, %function
BootReset_Handler:
  ldr   sp, =_estack

  /* Copy the SRAM image from flash. */
  ldr   r0, =_sram_image
  ldr   r1, =_esram_image
  ldr   r2, =_sram_image_load
1:
  cmp   r0, r1
  bcs   2f
  ldr   r3, [r2], #4
  str   r3, [r0], #4
  b     1b
2:
  /* Zero .bss. */
  ldr   r0, =_sbss
  ldr   r1, =_ebss
  movs  r3, #0
3:
  cmp   r0, r1
  bcs   4f
  str   r3, [r0], #4
  b     3b
4:
  /* FPU access first (SystemInit also writes SCB->VTOR to FLASH_BASE),
   * then point VTOR at the SRAM vector table (PM0214 §4.4.4). */
  ldr   r0, =SystemInit
  blx   r0
  ldr   r0, =g_pfnVectors
  ldr   r1, =0xE000ED08
  str   r0, [r1]
  dsb
  isb
  ldr   r0, =__libc_init_array
  blx   r0
  ldr   r0, =main
  blx   r0
5:
  b     5b
  .size BootReset_Handler, .-BootReset_Handler

  .type BootEarlyFault, %function
BootEarlyFault:
  /* SCB->AIRCR: VECTKEY and SYSRESETREQ. */
  ldr   r0, =0xE000ED0C
  ldr   r1, =0x05FA0004
  str   r1, [r0]
  dsb
6:
  b     6b
  .size BootEarlyFault, .-BootEarlyFault
