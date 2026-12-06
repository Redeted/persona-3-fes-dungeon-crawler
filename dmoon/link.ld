/* dmoon preview module (0x01F52000-0x01F54000, free tail of the gridb band; data page 0x01F54000) */
ENTRY(dm_head)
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
