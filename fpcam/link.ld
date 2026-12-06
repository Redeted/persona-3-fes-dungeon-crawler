/* First-person camera module (0x01F00000; cfg page fixed at 0x01F13000) */
ENTRY(fp_begin)
SECTIONS
{
    . = 0x01F00000;
    .text   : { *(.text.entry) *(.text .text.*) }
    .rodata : { *(.rodata .rodata.* .srodata .srodata.*) }
    /* cfg/data on their own page (the keeper writes cfg unpaused: no code page writes). Fixed at 0x01F13000 since
       2026-11-29 (gridb module, HEAL_LOG / EVT_HOLD and savestate-era tools use that address): code may grow to it */
    ASSERT(. <= 0x01F13000, "fpcam code + rodata run into the cfg page 0x01F13000")
    . = 0x01F13000;
    .cfg    : { *(.cfg) }
    .data   : { *(.data .data.* .sdata .sdata.*) }
    .bss    : { *(.bss .bss.* .sbss .sbss.* COMMON) }
    /DISCARD/ : { *(.comment) *(.note*) *(.MIPS.*) *(.reginfo) *(.pdr) *(.eh_frame*) *(.gnu.attributes) }
}
