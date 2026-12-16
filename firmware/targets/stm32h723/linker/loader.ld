ENTRY(Reset_Handler)

INCLUDE stm32h723_memory.ld

SECTIONS
{
  .isr_vector :
  {
    . = ALIGN(4);
    KEEP(*(.isr_vector))
    . = ALIGN(4);
  } >FLASH_LOADER

  /* The loader descriptor (boot ABI) at its fixed offset from memory_map.json,
     which the app and bench_fw.py read. */
  .loader_descriptor ORIGIN(FLASH_LOADER) + __LOADER_DESCRIPTOR_OFFSET :
  {
    KEEP(*(.loader_descriptor))
  } >FLASH_LOADER
  ASSERT(ADDR(.isr_vector) + SIZEOF(.isr_vector) <= ADDR(.loader_descriptor),
         "the loader vector table runs into the loader descriptor")
  ASSERT(SIZEOF(.loader_descriptor) == 12, "the loader descriptor must be linked once, 12 bytes")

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
  } >FLASH_LOADER

  .rodata :
  {
    . = ALIGN(4);
    *(.rodata)
    *(.rodata*)
    . = ALIGN(4);
  } >FLASH_LOADER

  .ARM.extab :
  {
    *(.ARM.extab* .gnu.linkonce.armextab.*)
  } >FLASH_LOADER

  .ARM :
  {
    __exidx_start = .;
    *(.ARM.exidx*)
    __exidx_end = .;
  } >FLASH_LOADER

  .preinit_array :
  {
    PROVIDE_HIDDEN(__preinit_array_start = .);
    KEEP(*(.preinit_array*))
    PROVIDE_HIDDEN(__preinit_array_end = .);
  } >FLASH_LOADER

  .init_array :
  {
    PROVIDE_HIDDEN(__init_array_start = .);
    KEEP(*(SORT(.init_array.*)))
    KEEP(*(.init_array*))
    PROVIDE_HIDDEN(__init_array_end = .);
  } >FLASH_LOADER

  .fini_array :
  {
    PROVIDE_HIDDEN(__fini_array_start = .);
    KEEP(*(SORT(.fini_array.*)))
    KEEP(*(.fini_array*))
    PROVIDE_HIDDEN(__fini_array_end = .);
    . = ALIGN(8); /* .ramfunc loads next and is copied in 64-bit words */
  } >FLASH_LOADER

  /* Main stack at the bottom of DTCM growing down toward 0x20000000. */
  .main_stack (NOLOAD) :
  {
    . = ALIGN(8);
    _sstack = .;
    . = . + __LOADER_STACK_SIZE;
    . = ALIGN(8);
    _estack = .;
  } >DTCM

  /* Flash erase and status polls run from ITCM (stm32_flash). Copied in
     64-bit words by loader_startup.s; ITCM ECC covers 64-bit words. The
     first 8 bytes stay unused so no function sits at address 0. */
  _siramfunc = LOADADDR(.ramfunc);
  .ramfunc ORIGIN(ITCM) + 8 :
  {
    . = ALIGN(8);
    _sramfunc = .;
    *(.ramfunc)
    *(.ramfunc*)
    . = ALIGN(8);
    _eramfunc = .;
  } >ITCM AT> FLASH_LOADER

  _sidata = LOADADDR(.data);
  .data :
  {
    . = ALIGN(4);
    _sdata = .;
    *(.data)
    *(.data*)
    . = ALIGN(4);
    _edata = .;
  } >DTCM AT> FLASH_LOADER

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
  } >DTCM

  .sram4_handoff (NOLOAD) :
  {
    _s_sram4_handoff = .;
    . = . + __SRAM4_RESERVED;
    _e_sram4_handoff = .;
  } >SRAM4_RET

  .sram4_retained (NOLOAD) :
  {
    . = ALIGN(8);
    _s_sram4_retained = .;
    *(.sram4_retained*)
    . = ALIGN(8);
    _e_sram4_retained = .;
  } >SRAM4_RET
  /* Leave a quarter of sector 0 free for later loader growth (M9a). */
  ASSERT(LOADADDR(.data) + SIZEOF(.data) <= ORIGIN(FLASH_LOADER) + 96K,
         "the loader image must stay under 96 KB")
  ASSERT(LOADADDR(.ramfunc) % 8 == 0, ".ramfunc must load from an 8-byte boundary")
  ASSERT(ADDR(.sram4_retained) >= ORIGIN(SRAM4_RET) + __SRAM4_RESERVED,
         ".sram4_retained overlaps the handoff or crash counter")
}
