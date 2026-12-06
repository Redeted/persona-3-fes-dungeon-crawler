/* Grid builder module (2026-11-29): fpcam/gridb.c built on its own at 0x01F46000 (old bdrop arena band, unused since
 * the per-block heap loads of 2026-11-23; below the main thread stack 0x01F60000-0x02000000, above gridb's own heap
 * cap GB_BRK_MAX 0x01E80000). fpcam calls gb_entry through the header (fpcam.c gb_tick). Shared layouts: common.h.
 * cfg is fpcam's (0x01F13000, the .cfg section of fpcam). */
#include "../fpcam/common.h"
#define cfg (*(volatile Cfg *)0x01F13000u)
#include "../fpcam/gridb.c"

void gb_entry(int active);
__asm__(".section .text.entry\n.globl gb_head\n.type gb_head, @function\n.set noreorder\ngb_head:\n"
        ".word 0x314D4247\n.word 1\nj gb_entry\nnop\n.set reorder\n.previous\n");
__attribute__((used)) void gb_entry(int active) { gb_tick(active); }
