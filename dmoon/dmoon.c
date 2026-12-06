/* Live preview of the Death moon icon (fpcam/deathmoon.h) without a pnach reboot: tools/dmoon_preview.py writes
 * this module to the free tail of the gridb band, keeps the task's current function ("2D Draw Pre End" +0x34,
 * normally pturn's pt_draw) at DM_ORIG and points the task at dm_head. Not part of the release. */
#include "../fpcam/common.h"
#define DM_VBUF 0x01F54000u
#define DM_ST   0x01F54100u
#define DM_ORIG 0x01F54108u
#include "../fpcam/deathmoon.h"

u32 c_dmprev(u32 rec);
__asm__(".section .text.entry\n.globl dm_head\n.type dm_head, @function\n.set noreorder\ndm_head:\naddiu $sp, $sp, -0xA0\nsw $ra, 0x90($sp)\n.word 0x7FB00000\n.word 0x7FB10010\n.word 0x7FB20020\n.word 0x7FB30030\n.word 0x7FB40040\n.word 0x7FB50050\n.word 0x7FB60060\n.word 0x7FB70070\n.word 0x7FBE0080\njal c_dmprev\nnop\n.word 0x7BB00000\n.word 0x7BB10010\n.word 0x7BB20020\n.word 0x7BB30030\n.word 0x7BB40040\n.word 0x7BB50050\n.word 0x7BB60060\n.word 0x7BB70070\n.word 0x7BBE0080\nlw $ra, 0x90($sp)\njr $ra\naddiu $sp, $sp, 0xA0\n.set reorder\n.previous\n");

__attribute__((used)) u32 c_dmprev(u32 rec) {
    u32 fn = RD32(DM_ORIG);
    if (fn == 0x00198F90u) {               /* "etc Draw": after it, as fpcam.c c_hud */
        u32 r = ((u32 (*)(u32))fn)(rec);
        dm_draw();
        return r;
    }
    if (!((fn >= 0x01F35000u && fn < 0x01F40000u && !(fn & 3u)) || fn == 0x00198B10u)) fn = 0x00198B10u;
    dm_draw();                             /* before the task's own function: it closes the 2D pass (as c_draw) */
    return ((u32 (*)(u32))fn)(rec);
}
