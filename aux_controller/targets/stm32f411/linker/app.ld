ENTRY(Reset_Handler)

INCLUDE stm32f411_memory.ld

SECTIONS
{
  /* The vector table at the start of flash, where ROM DFU's Go and a reset
     with BOOT0 low both enter (SystemInit points VTOR here too). */
  .isr_vector :
  {
    . = ALIGN(4);
    KEEP(*(.isr_vector))
    . = ALIGN(4);
  } >FLASH_APP

  /* The GNU build ID (-Wl,--build-id): the console's build id. */
  .note.gnu.build-id :
  {
    . = ALIGN(4);
    __build_id_note_start = .;
    KEEP(*(.note.gnu.build-id))
    __build_id_note_end = .;
  } >FLASH_APP

  .text :
  {
    . = ALIGN(4);
    *(.text)
    *(.text*)
    *(.glue_7)
    *(.glue_7t)
    *(.eh_frame)
    KEEP(*(.init))
    KEEP(*(.fini))
    . = ALIGN(4);
    _etext = .;
  } >FLASH_APP

  .rodata :
  {
    . = ALIGN(4);
    *(.rodata)
    *(.rodata*)
    . = ALIGN(4);
  } >FLASH_APP

  .ARM.extab :
  {
    *(.ARM.extab* .gnu.linkonce.armextab.*)
  } >FLASH_APP

  .ARM :
  {
    __exidx_start = .;
    *(.ARM.exidx*)
    __exidx_end = .;
  } >FLASH_APP

  .preinit_array :
  {
    PROVIDE_HIDDEN(__preinit_array_start = .);
    KEEP(*(.preinit_array*))
    PROVIDE_HIDDEN(__preinit_array_end = .);
  } >FLASH_APP

  .init_array :
  {
    PROVIDE_HIDDEN(__init_array_start = .);
    KEEP(*(SORT(.init_array.*)))
    KEEP(*(.init_array*))
    PROVIDE_HIDDEN(__init_array_end = .);
  } >FLASH_APP

  .fini_array :
  {
    PROVIDE_HIDDEN(__fini_array_start = .);
    KEEP(*(SORT(.fini_array.*)))
    KEEP(*(.fini_array*))
    PROVIDE_HIDDEN(__fini_array_end = .);
  } >FLASH_APP

  /* The main stack at the bottom of SRAM, growing down toward 0x20000000,
     so an overflow faults below RAM instead of corrupting .data or .bss. */
  .main_stack (NOLOAD) :
  {
    . = ALIGN(8);
    _sstack = .;
    . = . + __APP_STACK_SIZE;
    . = ALIGN(8);
    _estack = .;
  } >SRAM

  _sidata = LOADADDR(.data);
  .data :
  {
    . = ALIGN(4);
    _sdata = .;
    *(.data)
    *(.data*)
    . = ALIGN(4);
    _edata = .;
  } >SRAM AT> FLASH_APP

  .bss (NOLOAD) :
  {
    . = ALIGN(4);
    _sbss = .;
    __bss_start__ = _sbss;
    *(.bss)
    *(.bss*)
    *(COMMON)
    . = ALIGN(4);
    _ebss = .;
    __bss_end__ = _ebss;
    PROVIDE(end = .);
    PROVIDE(_end = .);
  } >SRAM

  /* Kept across NRST, IWDG and software resets: the startup code clears
     only .bss (the aux's last session id, aux_controller/D-13). Past the 12 KB the ROM
     bootloader uses from 0x20000000 (AN2606). */
  .noinit (NOLOAD) :
  {
    . = ALIGN(4);
    *(.noinit)
    *(.noinit*)
    . = ALIGN(4);
  } >SRAM
}
