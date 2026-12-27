SECTIONS {
  .text 0x94000000 : {
    KEEP(out/mailbox.o(.text))
    . = 512;
    *(.text .text.* .rodata .rodata.*)
    . = 98272;
    FILL(0xa5a5a5a5)
    BYTE(0xa5)
    . = 131072;
  }
  .state : { *(.data* .bss* COMMON .got*) }
  ASSERT(SIZEOF(.state) == 0, "RT worker must have no global state")
}
