/* Live preview of the Abyss eclipse moon (fpcam/eclipse.h) without a pnach reboot: tools/emoon_preview.py writes
 * this module to the free tail of the gridb band, keeps the "etc Draw" task's current function (fpcam's fp_hud on a
 * floor) at EM_ORIG and points the task at em_head. Draws a copy of the moon plate below the real one, cycling the
 * 16 phases (1.5 s each) or holding EM_FIX (0x100 | phase). Not part of the release. */
#include "../fpcam/common.h"
#define EC_VBUF  0x01F54000u
#define EM_ORIG  0x01F54108u
#define EM_FIX   0x01F54110u
#define EM_MODE  0x01F54114u          /* bit 0: replace the real plate (opaque backing at its place), bit 1: partial = n/8 ECLIPSE */
#define EM_ARGS  0x01F54200u          /* text call args (fpcam.c Hud layout: x y col font t0 str size t3 scale) */
#define EM_TXT   0x01F54240u
#define EM_HUD   0x01F17C00u          /* fpcam Hud: +120 tscale, +124 tbig, +128 tsize, +140 t0v, +144 fontv */
#include "../fpcam/eclipse.h"

u32 c_emprev(u32 rec);
__asm__(".section .text.entry\n.globl em_head\n.type em_head, @function\n.set noreorder\nem_head:\naddiu $sp, $sp, -0xA0\nsw $ra, 0x90($sp)\n.word 0x7FB00000\n.word 0x7FB10010\n.word 0x7FB20020\n.word 0x7FB30030\n.word 0x7FB40040\n.word 0x7FB50050\n.word 0x7FB60060\n.word 0x7FB70070\n.word 0x7FBE0080\njal c_emprev\nnop\n.word 0x7BB00000\n.word 0x7BB10010\n.word 0x7BB20020\n.word 0x7BB30030\n.word 0x7BB40040\n.word 0x7BB50050\n.word 0x7BB60060\n.word 0x7BB70070\n.word 0x7BBE0080\nlw $ra, 0x90($sp)\njr $ra\naddiu $sp, $sp, 0xA0\n.set reorder\n.previous\n");

__asm__(".section .text\n.globl em_text_call\n.type em_text_call, @function\n.set noreorder\nem_text_call:\n"
        "addiu $sp, $sp, -0x20\nsw $ra, 0x10($sp)\nmove $v1, $a0\nlw $a0, 0($v1)\nlw $a1, 4($v1)\nlw $a2, 8($v1)\n"
        "lw $a3, 12($v1)\nlw $t0, 16($v1)\nlw $t1, 20($v1)\nlw $t2, 24($v1)\nlw $t3, 28($v1)\nlwc1 $f12, 32($v1)\n"
        "jal 0x003B2CB0\nnop\nlw $ra, 0x10($sp)\njr $ra\naddiu $sp, $sp, 0x20\n.set reorder\n.previous\n");
void em_text_call(u32 args);

static void em_text(s32 x, s32 y, u32 sz, u32 align, const char *s) {
    volatile char *d = (volatile char *)EM_TXT; u32 k = 0;
    while (s[k] && k < 31u) { d[k] = s[k]; k++; }
    d[k] = 0;
    volatile u32 *a = (volatile u32 *)EM_ARGS;
    a[0] = (u32)x; a[1] = (u32)y; a[2] = 0xFFFFFFFFu; a[3] = 5u; a[4] = sz; a[5] = EM_TXT; a[6] = align; a[7] = 0;
    *(volatile float *)(EM_ARGS + 32u) = 1.0f;
    em_text_call(EM_ARGS);
}

static void em_draw(void) {
    if (!ptr_ok(RD32(EC_RWG)) || !ptr_ok(RD32(EC_RWG + 0x30))) return;
    static const u32 STATES[6] = { 1u, 6u, 8u, 10u, 11u, 12u };
    u32 save[6];
    for (int i = 0; i < 6; i++) ((void (*)(u32, u32 *))RD32(EC_RWG + 0x24))(STATES[i], &save[i]);
    void (*rs)(u32, u32) = (void (*)(u32, u32))RD32(EC_RWG + 0x20);
    rs(1u, 0u); rs(6u, 0u); rs(8u, 0u); rs(10u, 5u); rs(11u, 6u); rs(12u, 1u);
    u32 fix = RD32(EM_FIX);
    u32 p = (fix & 0x100u) ? (fix & 15u) : (RD32(EC_FRAME) / 45u) & 15u;
    u32 mode = RD32(EM_MODE);
    float X = 30.0f, Y = (mode & 1u) ? 22.0f : 150.0f, PH = 64.0f;
    if (mode & 1u) ec_quad(X - 2.0f, Y - 2.0f, X - 2.0f, Y + PH + 2.0f, X + 194.0f, Y - 2.0f, X + 182.0f, Y + PH + 2.0f, 0xFF0A1430u);
    ec_quad(X, Y, X, Y + PH, X + 190.0f, Y, X + 178.0f, Y + PH, 0xE0102050u);
    ec_quad(X + 64.0f, Y + 2.0f, X + 64.0f, Y + PH - 2.0f, X + 188.0f, Y + 2.0f, X + 177.0f, Y + PH - 2.0f, 0xF03C78DCu);
    ec_moon(X + 32.0f, Y + PH * 0.5f, 22.0f, p);
    for (int i = 0; i < 6; i++) rs(STATES[i], save[i]);

    u32 t0v = RD32(EM_HUD + 140u), fontv = RD32(EM_HUD + 144u);
    u32 big = t0v ? t0v : 1u, lsz = fontv ? fontv : 4u;
    float tscale = RDF(EM_HUD + 120u), tbig = RDF(EM_HUD + 124u);
    if (!(tscale > -50.0f && tscale < 50.0f)) tscale = 0.0f;
    if (!(tbig > -50.0f && tbig < 50.0f)) tbig = 0.0f;
    float mx = X + 126.0f;
    char num[4];
    if (p == 8u) { em_text(f2i(mx), f2i(Y + 3.0f + tscale), lsz, 8u, "FULL"); em_text(f2i(mx), f2i(Y + 28.0f + tbig), big, 8u, "MOON"); }
    else if (p == 0u) { em_text(f2i(mx), f2i(Y + 3.0f + tscale), lsz, 8u, "TOTAL"); em_text(f2i(mx), f2i(Y + 28.0f + tbig), big, 8u, "ECLIPSE"); }
    else {
        num[0] = (char)('0' + (p < 8u ? p : 16u - p)); num[1] = '/'; num[2] = '8'; num[3] = 0;
        em_text(f2i(X + 176.0f), f2i(Y + 3.0f + tscale), lsz, 2u, num);
        em_text(f2i(mx), f2i(Y + 28.0f + tbig), big, 8u, (mode & 2u) ? "ECLIPSE" : "MOON");
    }
}

__attribute__((used)) u32 c_emprev(u32 rec) {
    u32 fn = RD32(EM_ORIG);
    if (!((fn >= 0x01F00000u && fn < 0x01F14000u && !(fn & 3u)) || fn == 0x00198F90u)) fn = 0x00198F90u;
    u32 r = ((u32 (*)(u32))fn)(rec);
    em_draw();
    return r;
}
