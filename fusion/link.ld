/* fusion module (0x01F52000-0x01F5A000, the free tail of our band above gridb; data page 0x01F5A000) */
ENTRY(fu_head)
SECTIONS
{
    . = 0x01F52000;
    .text   : { *(.text.entry) *(.text .text.*) }
    .rodata : { *(.rodata .rodata.* .srodata .srodata.*) }
    .cfg    : { *(.cfg) }
    .data   : { *(.data .data.* .sdata .sdata.*) }
    .bss    : { *(.bss .bss.* .sbss .sbss.* COMMON) }
    /DISCARD/ : { *(.comment) *(.note*) *(.MIPS.*) *(.reginfo) *(.pdr) *(.eh_frame*) *(.gnu.attributes) }
}
