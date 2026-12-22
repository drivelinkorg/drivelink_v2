ENTRY(Reset_Handler)

INCLUDE stm32f411_memory.ld

SECTIONS
{
  /* The vector table at the start of the app region (aux_controller/D-25), where the
     bootloader starts the app (SystemInit points VTOR here too). */
  .isr_vector :
  {
    . = ALIGN(4);
    KEEP(*(.isr_vector))
    . = ALIGN(4);
  } >FLASH_APP

  /* The DriveLink app descriptor (src/app_descriptor.cpp), inside the first
     4 KB the bootloader's check scans. */
  .app_descriptor :
  {
    . = ALIGN(4);
    KEEP(*(.app_descriptor))
    . = ALIGN(4);
  } >FLASH_APP
  ASSERT(ADDR(.app_descriptor) + SIZEOF(.app_descriptor) - ORIGIN(FLASH_APP) <= 4096,
         "the app descriptor must sit in the image's first 4 KB")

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

  /* The block the bootloader and the app share at the top of SRAM, kept
     across NRST, IWDG and software resets (neither image's startup touches
     it): the request word, the handoff and the session words (aux_controller/D-13). Past
     the 12 KB the ROM bootloader uses from 0x20000000 (AN2606). */
  .shared_block (NOLOAD) :
  {
    KEEP(*(.shared_block))
  } >SHARED
  ASSERT(SIZEOF(.shared_block) == LENGTH(SHARED), "the shared block fills its region")
}
