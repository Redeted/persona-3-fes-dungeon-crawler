/* pturn module (0x01F35000-0x01F40000 since 2026-11-15: its own 4 KB pages. At 0x01F34400 it shared the page of the
   Pt state block (0x01F34000), which the keeper writes unpaused -> "[EE] Impossible block clearing failure" at a
   battle end. 2026-11-14: 0x01F34400; 0x01F30000-0x01F34000 before 2026-11-14, full at 16 KB)
    */
ENTRY(pt_pick)
SECTIONS
{
    . = 0x01F35000;
    .text   : { *(.text.entry) *(.text) KEEP(*(.text.tail)) *(.text.*) }   /* .text.tail: new code after the old (2026-11-26: savestates) */
    .rodata : { *(.rodata .rodata.* .srodata .srodata.*) }
    .cfg    : { *(.cfg) }
    .data   : { *(.data .data.* .sdata .sdata.*) }
    .bss    : { *(.bss .bss.* .sbss .sbss.* COMMON) }
    /DISCARD/ : { *(.comment) *(.note*) *(.MIPS.*) *(.reginfo) *(.pdr) *(.eh_frame*) *(.gnu.attributes) }
}
