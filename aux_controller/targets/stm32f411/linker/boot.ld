/* The aux bootloader images (boot_spi, boot_i2c; aux_controller/D-29). The reset entry and
   a minimal vector table stay in the bootloader's flash region; everything
   else (the full vector table, code, constants and data) is copied to SRAM
   by the entry and runs there, so the link keeps being served while the
   flash is erased or programmed (a flash read stalls then, RM0383 §3.5). */
ENTRY(BootReset_Handler)

INCLUDE stm32f411_memory.ld

SECTIONS
{
  /* What runs from flash: the reset vectors and the copy loop
     (src/boot_startup.s). The descriptor behind them says what the image is
     for, for the host and a recovery (aux_controller/D-49); nothing here
     reads it. */
  .boot_flash :
  {
    KEEP(*(.boot_vectors))
    KEEP(*(.boot_entry))
    . = ALIGN(4);
    KEEP(*(.app_descriptor))
    . = ALIGN(4);
  } >FLASH_BOOT

  /* The main stack at the bottom of SRAM, growing down toward 0x20000000. */
  .main_stack (NOLOAD) :
  {
    . = ALIGN(8);
    _sstack = .;
    . = . + __BOOT_STACK_SIZE;
    . = ALIGN(8);
    _estack = .;
  } >SRAM

  /* The SRAM image, copied from flash at reset: the vector table first, on
     the 512-byte boundary VTOR needs for the F411's 102 entries (PM0214
     §4.4.4). */
  .ram_image : ALIGN(512)
  {
    _sram_image = .;
    KEEP(*(.isr_vector))
    . = ALIGN(4);
    *(.text)
    *(.text*)
    *(.ramfunc)
    *(.ramfunc*)
    *(.glue_7)
    *(.glue_7t)
    *(.eh_frame)
    KEEP(*(.init))
    KEEP(*(.fini))
    . = ALIGN(4);
    *(.rodata)
    *(.rodata*)
    . = ALIGN(4);
    __exidx_start = .;
    *(.ARM.exidx*)
    __exidx_end = .;
    *(.ARM.extab* .gnu.linkonce.armextab.*)
    . = ALIGN(4);
    PROVIDE_HIDDEN(__preinit_array_start = .);
    KEEP(*(.preinit_array*))
    PROVIDE_HIDDEN(__preinit_array_end = .);
    PROVIDE_HIDDEN(__init_array_start = .);
    KEEP(*(SORT(.init_array.*)))
    KEEP(*(.init_array*))
    PROVIDE_HIDDEN(__init_array_end = .);
    PROVIDE_HIDDEN(__fini_array_start = .);
    KEEP(*(SORT(.fini_array.*)))
    KEEP(*(.fini_array*))
    PROVIDE_HIDDEN(__fini_array_end = .);
    . = ALIGN(4);
    *(.data)
    *(.data*)
    . = ALIGN(4);
    _esram_image = .;
  } >SRAM AT> FLASH_BOOT
  _sram_image_load = LOADADDR(.ram_image);
  /* startup.s's own Reset_Handler (in the SRAM table, never taken) names
     the app's .data symbols: the same copy. */
  _sidata = _sram_image_load;
  _sdata = _sram_image;
  _edata = _esram_image;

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

  /* The block shared with the app (app.ld). */
  .shared_block (NOLOAD) :
  {
    KEEP(*(.shared_block))
  } >SHARED
  ASSERT(SIZEOF(.shared_block) == LENGTH(SHARED), "the shared block fills its region")

  /DISCARD/ :
  {
    *(.note.gnu.build-id)
  }
}
