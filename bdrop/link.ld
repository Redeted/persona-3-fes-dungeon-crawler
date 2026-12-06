/* bdrop module (0x01F40000-0x01F44000)
    */
ENTRY(bd_opac)
SECTIONS
{
    . = 0x01F40000;
    .text   : { *(.text.entry) *(.text .text.*) }
    .rodata : { *(.rodata .rodata.* .srodata .srodata.*) }
    .cfg    : { *(.cfg) }
    .data   : { *(.data .data.* .sdata .sdata.*) }
    .bss    : { *(.bss .bss.* .sbss .sbss.* COMMON) }
    /DISCARD/ : { *(.comment) *(.note*) *(.MIPS.*) *(.reginfo) *(.pdr) *(.eh_frame*) *(.gnu.attributes) }
}
