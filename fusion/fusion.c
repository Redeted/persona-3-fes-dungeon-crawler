/* Chosen skill inheritance for fusion (2026-12-11): modelled on the Manual Inheritance Mod
 * (https://gamebanana.com/mods/531295), written from scratch as a pnach module.
 *
 * Game side (FES, read from the code):
 *   0x003D6BB0 -> 0x003D7A30(res, parents, n) -> `jal 0x003D74F0` (0x003D7A8C) = the inheritance. res = the result
 *   persona (0x34 B: +2 id, +4 level, +0xC skills u16[8]) inside a result record (res - 4); parents = n pointers to
 *   the material personas. It lists the parents' skills that res does not have (no duplicates) with a weight =
 *   compat[inherit type][element] x 10 / rarity[skill] (0 = cannot be inherited), takes the count from table
 *   0x006A48D0 by the number of parent skills (capped by res's free slots) and picks that many at random.
 *   Back in 0x003D6BB0 the record's "new skill" marks (res + 0x3A, u16[8]: the skill id of every slot that differs
 *   from before the call, else 0) are filled. The preview then copies the record: res + 0x6C (persona res + 0x70,
 *   marks res + 0xAA), persona res + 0xC0 (the one the preview's skill rows READ EVERY FRAME), and the psStatus task
 *   data (+0x20 persona, +0x5A marks). A row is green when its mark is non-zero and its slot holds a skill.
 *
 * Flow (user 2026-12-11):
 *   - the inheritance pass runs as usual, then its random picks are taken back out: the preview opens with the
 *     inherited slots empty;
 *   - Cross on the preview opens the list of the candidates (the game's own rule, its own help texts on the right);
 *     Up / Down move, Cross picks / unpicks a skill, which shows in the preview at once (every copy + its mark);
 *   - when every slot is chosen the list closes; Cross on the preview is the game's again (fusion question);
 *   - Circle in the list, or on the preview while something is picked, clears the picks (the list is mandatory
 *     again); Circle on the preview with nothing picked = the game's Back.
 * Hooks: 0x003D7A8C jal fu_head (inheritance), 0x003D0440 jal fu_draw (fclCombineDraw's `jal 0x003E0680`, sorted
 * after psStatusDrawHigh), 0x001035B8 jal fu_pad (pad update per port 0x00103110: port 0 +0xC buttons, active-high,
 * cleared before the game derives its edges). Data page FU_DATA (never data in a code page). */
#include "../fpcam/common.h"

#define FU_DATA     0x01F5A000u
#define FU_MAGIC    0x33535546u          /* 'FUS3' */
#define INHERIT     0x003D74F0u
#define ELEM_PTR    0x007CE3F4u          /* gp-0x48FC: skill element table, 2 B per skill, +0 s8 (-1 -> 0x12) */
#define PERS_PTR    0x007CE420u          /* gp-0x48D0: persona table, 14 B per id, +0xA u16 inheritance type */
#define COMPAT      0x006A48F0u          /* s16 [type][19] */
#define RARITY_A    0x006A4E10u          /* s8 per skill when 0x0017D800() != 0 */
#define RARITY_B    0x006A4BA0u
#define RARITY_SEL  0x0017D800u
#define SKILL_NAMES 0x007CE4ECu          /* gp-0x4804: skill names, 19 B each */
#define HELP_FILE   0x007D8B34u          /* battle message file (MSG1); message k = "skill_%03X" (help text) */
#define SE_PLAY     0x0010A4E0u          /* (0, 0, 0, id): 0 cursor, 1 confirm, 2 cancel, 3 open, 4 close */
#define NCAND       32u

typedef struct {
    u32 magic, calls, res, id, lv;
    unsigned short base[8], after[8];
    u32 nbase, nadd, ncand;
    unsigned short cand[NCAND];
    short weight[NCAND];
    u32 sess;                            /* an inheritance pass whose picks are ours to make */
    u32 npick;
    unsigned short pick[8];              /* in the order chosen */
    u32 nparents;
    unsigned short pid[8];
    u32 strips, commits;
    u32 tabpos, B, sessions, last_res;
} Fu;
#define FU ((Fu *)FU_DATA)
_Static_assert(sizeof(Fu) <= 0x200u, "Fu");

typedef struct {
    u32 magic, open, cur, top, rprev, hold, shown, drawn, psd, eat, help_for, opens, applied;
    u32 t_open, t_close;                 /* frames: list opened / closed (slide + fade, as the talk menu) */
    float amul;                          /* alpha factor for quad() */
} Ui;
#define UI ((Ui *)(FU_DATA + 0x200u))
#define UI_MAGIC 0x32495546u             /* 'FUI2' */
#define TXT_ARGS (FU_DATA + 0x300u)      /* x, y, col, font, style, str, align, t3, scale */
#define TBUF     (FU_DATA + 0x340u)      /* 96 B */
#define VBUF     (FU_DATA + 0x400u)      /* 4 Im2D vertices x 0x40 */
#define HELP_BUF (FU_DATA + 0x500u)      /* 192 B: the cursor skill's help text, lines split by '\n' */
/* recipe table: every inheritance pass (the result list computes one per row) -> how many skills it inherits */
#define NMAT 6u                          /* materials: up to 6 (Susano-o, 2026-12-11) */
typedef struct { unsigned short id; unsigned char lv, nadd; unsigned short pid[NMAT]; } Rec;   /* pid sorted */
#define TAB      ((volatile Rec *)(FU_DATA + 0x800u))   /* 128 x 16 B, to the page end */
#define NTAB     128u
#define FU_HANDLE 0x007CE684u            /* gp-0x466C: the fusion screen's handle */

#define PAD0    0x007E09B0u
#define B_L2    0x0001u
#define B_R2    0x0002u
#define B_L1    0x0004u
#define B_R1    0x0008u
#define B_TRI   0x0010u
#define B_CIR   0x0020u
#define B_CRO   0x0040u
#define B_UP    0x1000u
#define B_DOWN  0x4000u
#define FRAME   0x007B2638u
#define MSGWIN  0x00959ECCu               /* open message windows (2 with Igor's box / Yes-No, 0 on the preview; 2026-12-11) */
#define TASKS   0x007CE07Cu
#define RWG     0x00960070u
#define VIS     6u

static void se(u32 id) { ((void (*)(u32, u32, u32, u32))SE_PLAY)(0u, 0u, 0u, id); }

static s32 weight_of(u32 res, u32 skill)
{
    u32 et = RD32(ELEM_PTR), pt = RD32(PERS_PTR);
    if (!ptr_ok(et) || !ptr_ok(pt)) return 0;
    s32 e = (s32)(signed char)*(volatile unsigned char *)(et + skill * 2u);
    if (e == -1) e = 0x12;
    u32 type = RD16(pt + RD16(res + 2u) * 14u + 0xAu);
    s32 c = (s32)*(volatile short *)(COMPAT + type * 38u + (u32)e * 2u);
    u32 rt = ((u32 (*)(void))RARITY_SEL)() ? RARITY_A : RARITY_B;
    s32 r = (s32)(signed char)*(volatile unsigned char *)(rt + skill);
    return r ? c * 10 / r : 0;
}

static int in_list(const volatile unsigned short *l, u32 n, u32 s)
{
    for (u32 i = 0; i < n; i++) if (l[i] == s) return 1;
    return 0;
}

static void fu_init(Fu *f)
{
    if (f->magic == FU_MAGIC) return;
    for (u32 i = 0; i < 0x200u / 4u; i++) ((volatile u32 *)FU_DATA)[i] = 0;
    f->magic = FU_MAGIC;
}

static void sort_pids(unsigned short *k, u32 parents, u32 n)
{
    for (u32 p = 0; p < NMAT; p++) { u32 q = p < n ? RD32(parents + 4u * p) : 0u; k[p] = ptr_ok(q) ? RD16(q + 2u) : 0; }
    for (u32 i = 1; i < NMAT; i++)
        for (u32 j = i; j > 0 && k[j - 1] > k[j]; j--) { unsigned short t = k[j]; k[j] = k[j - 1]; k[j - 1] = t; }
}
static volatile Rec *tab_find(u32 id, u32 lv, const unsigned short *k)
{
    for (u32 i = 0; i < NTAB; i++) {
        volatile Rec *r = &TAB[i];
        if (r->id != id || r->lv != lv) continue;
        u32 same = 1;
        for (u32 j = 0; j < NMAT; j++) if (r->pid[j] != k[j]) same = 0;
        if (same) return r;
    }
    return 0;
}

/* candidates for res from its parents, in the game's order (parent by parent, slot by slot); base = res's skills */
static void collect(Fu *f, u32 res, u32 parents, u32 n)
{
    u32 nb = 0;
    for (u32 i = 0; i < 8u; i++) { f->base[i] = RD16(res + 0xCu + 2u * i); if (f->base[i]) nb = i + 1u; }
    f->nbase = nb;
    u32 nc = 0;
    for (u32 p = 0; p < n; p++) {
        u32 q = RD32(parents + 4u * p);
        if (!ptr_ok(q)) continue;
        for (u32 k = 0; k < 8u; k++) {
            u32 s = RD16(q + 0xCu + 2u * k);
            if (!s || s >= 0x400u || in_list(f->base, 8u, s) || in_list(f->cand, nc, s)) continue;
            s32 w = weight_of(res, s);
            if (!w || nc >= NCAND) continue;
            f->cand[nc] = (unsigned short)s; f->weight[nc] = (short)w; nc++;
        }
    }
    for (u32 i = nc; i < NCAND; i++) { f->cand[i] = 0; f->weight[i] = 0; }
    f->ncand = nc;
}

/* The inheritance pass. Every pass's random picks are taken back out (the result list's rows and the special
   fusions' preview alike) and recorded in the recipe table. Exception: the pass the game runs again when the fusion
   is confirmed ("Is this Persona acceptable?", seen on Black Frost 2026-12-11) while our preview is up for the same
   result: it gets the player's picks. */
__attribute__((used)) u32 c_inh(u32 res, u32 parents, u32 n)
{
    Fu *f = FU;
    fu_init(f);
    if (!ptr_ok(res) || !ptr_ok(parents) || n > 8u) return ((u32 (*)(u32, u32, u32))INHERIT)(res, parents, n);
    f->calls++; f->last_res = res;
    u32 id = RD16(res + 2u), lv = *(volatile unsigned char *)(res + 4u);
    unsigned short k[NMAT];
    sort_pids(k, parents, n);
    if (f->sess && f->nadd && f->npick == f->nadd && UI->magic == UI_MAGIC && UI->shown && res == f->res &&
        id == f->id && lv == f->lv) {
        u32 r = ((u32 (*)(u32, u32, u32))INHERIT)(res, parents, n);
        for (u32 i = 0; i < 8u; i++) {
            u32 j = i - f->nbase;
            *(volatile unsigned short *)(res + 0xCu + 2u * i) = i < f->nbase ? f->base[i] : (j < f->npick ? f->pick[j] : 0u);
        }
        f->commits++;
        return r;
    }
    unsigned short base[8];
    for (u32 i = 0; i < 8u; i++) base[i] = RD16(res + 0xCu + 2u * i);
    u32 r = ((u32 (*)(u32, u32, u32))INHERIT)(res, parents, n);
    u32 na = 0;
    for (u32 i = 0; i < 8u; i++) {
        u32 v = RD16(res + 0xCu + 2u * i);
        if (v && !in_list(base, 8u, v)) na++;
    }
    if (na) {                                 /* the slots start empty, the player fills them on the preview */
        for (u32 i = 0; i < 8u; i++) *(volatile unsigned short *)(res + 0xCu + 2u * i) = base[i];
        f->strips++;
    }
    volatile Rec *e = tab_find(id, lv, k);
    if (!e) { e = &TAB[f->tabpos % NTAB]; f->tabpos++; }
    e->id = (unsigned short)id; e->lv = (unsigned char)lv; e->nadd = (unsigned char)na;
    for (u32 i = 0; i < NMAT; i++) e->pid[i] = k[i];
    return r;
}

/* the record the preview shows: B (+0x10 material count, +0x18 materials array = B + 0x1B0, result persona B + 0x20
   with its copies at +0x70 / +0xC0). Found as *(*(handle + 4) + 0x3E4) (normal + triple fusion), else the last
   pass's result (special fusions run the pass at preview time), else a word / list node's +4 in the handle; every candidate is checked against that layout and the status page's persona. */
static int b_ok(u32 B, u32 id, u32 lv)
{
    if (!ptr_ok(B) || B >= 0x01F00000u) return 0;
    u32 n = RD32(B + 0x10u);
    return n >= 1u && n <= NMAT && RD32(B + 0x18u) == B + 0x1B0u && RD16(B + 0x22u) == id &&
           *(volatile unsigned char *)(B + 0x24u) == lv && RD16(B + 0xE2u) == id && *(volatile unsigned char *)(B + 0xE4u) == lv;
}
static u32 find_B(u32 id, u32 lv)
{
    Fu *f = FU;
    u32 h = RD32(FU_HANDLE);
    if (ptr_ok(h) && ptr_ok(RD32(h + 4u))) {          /* *(*(handle + 4) + 0x3E4): normal, triple (2026-12-11) */
        u32 B = RD32(RD32(h + 4u) + 0x3E4u);
        if (b_ok(B, id, lv)) return B;
    }
    if (b_ok(f->last_res - 0x20u, id, lv)) return f->last_res - 0x20u;
    if (!ptr_ok(h)) return 0;
    for (u32 o = 0; o < 0x200u; o += 4u) {
        u32 w = RD32(h + o);
        if (b_ok(w, id, lv)) return w;
        if (ptr_ok(w) && w < 0x01F00000u && b_ok(RD32(w + 4u), id, lv)) return RD32(w + 4u);
    }
    return 0;
}
/* a session for the preview of record B: base = its skills (stripped), candidates from its materials, count from the
   recipe table */
static void sess_start(Fu *f, u32 B)
{
    u32 res = B + 0x20u, parents = RD32(B + 0x18u), n = RD32(B + 0x10u);
    f->B = B; f->res = res; f->id = RD16(res + 2u); f->lv = *(volatile unsigned char *)(res + 4u);
    f->nparents = n; f->npick = 0; f->sess = 0;
    unsigned short k[NMAT];
    sort_pids(k, parents, n);
    for (u32 i = 0; i < 8u; i++) f->pid[i] = i < NMAT ? k[i] : 0;
    volatile Rec *e = tab_find(f->id, f->lv, k);
    f->nadd = e ? e->nadd : 0u;
    collect(f, res, parents, n);
    if (f->nadd && f->ncand >= f->nadd && f->nbase + f->nadd <= 8u) f->sess = 1;
    f->sessions++;
}

/* ---- the copies the preview uses (see the header) ---------------------------------------------------------- */
static u32 ps_data(void)                       /* psStatus task data, 0 if none */
{
    u32 n = RD32(TASKS);
    for (u32 k = 0; ptr_ok(n) && k < 400u; k++, n = RD32(n + 0x40u))
        if (RD32(n) == 0x74537370u && RD32(n + 4u) == 0x73757461u && !*(volatile unsigned char *)(n + 8u)) {
            u32 d = RD32(n + 0x3Cu);
            return ptr_ok(d) ? d : 0;
        }
    return 0;
}
static int same_persona(u32 p, const Fu *f)
{
    return ptr_ok(p) && RD16(p + 2u) == f->id && *(volatile unsigned char *)(p + 4u) == f->lv;
}
static void put_slots(u32 p, const Fu *f)
{
    for (u32 i = f->nbase; i < 8u; i++) {
        u32 j = i - f->nbase;
        *(volatile unsigned short *)(p + 0xCu + 2u * i) = j < f->npick ? f->pick[j] : 0;
    }
}
static void put_marks(u32 m, const Fu *f)
{
    for (u32 i = 0; i < 8u; i++) {
        u32 j = i - f->nbase;
        *(volatile unsigned short *)(m + 2u * i) = (i >= f->nbase && j < f->npick) ? f->pick[j] : 0;
    }
}
static void apply(Fu *f, u32 psd)
{
    u32 res = f->res;
    if (!same_persona(res, f)) return;
    put_slots(res, f); put_marks(res + 0x3Au, f);
    if (same_persona(res + 0x70u, f)) { put_slots(res + 0x70u, f); put_marks(res + 0xAAu, f); }
    if (same_persona(res + 0xC0u, f)) put_slots(res + 0xC0u, f);
    if (psd && same_persona(psd + 0x20u, f)) { put_slots(psd + 0x20u, f); put_marks(psd + 0x5Au, f); }
    UI->applied++;
}

/* ---- help text: message k of the battle message file, control codes dropped ----------------------------------- */
static void load_help(u32 skill)
{
    char *o = (char *)HELP_BUF;
    u32 k = 0;
    o[0] = 0;
    u32 bf = RD32(HELP_FILE);
    if (!ptr_ok(bf) || RD32(bf + 8u) != 0x3147534Du || skill >= RD32(bf + 0x18u)) return;   /* 'MSG1' */
    u32 msg = RD32(bf + 0x20u + 8u * skill + 4u);
    if (!ptr_ok(msg) || RD32(msg) != 0x6C696B73u || !RD16(msg + 24u)) return;               /* "skil" */
    u32 t = RD32(msg + 28u);
    if (!ptr_ok(t)) return;
    for (u32 i = 0; i < 400u && k < 188u; ) {
        u32 b = *(volatile unsigned char *)(t + i);
        if (!b) break;
        if (b >= 0xF0u) { u32 l = (b & 0xFu) * 2u; i += l ? l : 1u; continue; }
        if (b >= 0x80u) { o[k++] = (char)b; o[k++] = (char)*(volatile unsigned char *)(t + i + 1u); i += 2u; continue; }
        o[k++] = (char)b; i++;
    }
    while (k && (o[k - 1] == '\n' || o[k - 1] == ' ')) k--;
    o[k] = 0;
}

/* ---- drawing (Im2D + the game's text call 0x003B2CB0, as fpcam.c's talk menu; that font draws navy) ----------- */
typedef struct { s32 x, y; u32 col, font, t0, str, align, t3; float scale; } TxtArgs;
#define TA ((TxtArgs *)TXT_ARGS)
__asm__(".section .text\n.globl fu_text_call\n.type fu_text_call, @function\n.set noreorder\nfu_text_call:\n"
        "addiu $sp, $sp, -0x20\nsw $ra, 0x10($sp)\nmove $v1, $a0\nlw $a0, 0($v1)\nlw $a1, 4($v1)\nlw $a2, 8($v1)\n"
        "lw $a3, 12($v1)\nlw $t0, 16($v1)\nlw $t1, 20($v1)\nlw $t2, 24($v1)\nlw $t3, 28($v1)\nlwc1 $f12, 32($v1)\n"
        "jal 0x003B2CB0\nnop\nlw $ra, 0x10($sp)\njr $ra\naddiu $sp, $sp, 0x20\n.set reorder\n.previous\n");
void fu_text_call(u32 args);

/* plain text only (control codes in this call corrupted memory, 2026-12-11); stops at '\n' */
static void text(s32 x, s32 y, u32 align, const char *s, u32 a)
{
    char *d = (char *)TBUF; u32 k = 0;
    while (s[k] && s[k] != '\n' && k < 94u) {
        unsigned char c = (unsigned char)s[k];
        if (c >= 0xF0u) break;
        d[k] = s[k]; k++;
    }
    d[k] = 0;
    TxtArgs *t = TA;
    t->x = x; t->y = y; t->col = 0xFFFFFF00u | (a & 0xFFu); t->font = 5u; t->t0 = 4u; t->str = (u32)d;
    t->align = align; t->t3 = 0; t->scale = 1.0f;
    fu_text_call(TXT_ARGS);
}

static void quad(float x0, float y0, float x1, float y1, float x2, float y2, float x3, float y3, u32 c0, u32 c1)
{
    u32 cam = RD32(RWG);
    float z = RDF(RWG + 0x18), rz = 1.0f;
    if (ptr_ok(cam)) { float np = RDF(cam + 0x80); if (np > 0.0f) rz = 1.0f / np; }
    float P[8] = { x0, y0, x1, y1, x2, y2, x3, y3 };
    for (int i = 0; i < 4; i++) {
        volatile float *v = (volatile float *)(VBUF + 0x40u * i);
        for (int k = 0; k < 16; k++) v[k] = 0.0f;
        u32 c = i < 2 ? c0 : c1;
        float am = UI->amul;
        v[0] = P[2 * i]; v[1] = P[2 * i + 1]; v[2] = z; v[6] = rz;
        v[8] = (float)((c >> 16) & 0xFFu); v[9] = (float)((c >> 8) & 0xFFu); v[10] = (float)(c & 0xFFu);
        v[11] = (float)(c >> 24) * (am >= 0.0f && am <= 1.0f ? am : 1.0f);
    }
    ((void (*)(u32, u32, u32))RD32(RWG + 0x30))(4u, VBUF, 4u);
}
static void rect(float x0, float y0, float x1, float y1, u32 c0, u32 c1) { quad(x0, y0, x0, y1, x1, y0, x1, y1, c0, c1); }
static void bar(float x0, float y0, float x1, float h, u32 c0, u32 c1) { quad(x0, y0, x0, y0 + h, x1, y0, x1 - 4.0f, y0 + h, c0, c1); }
static void line(float x0, float y0, float x1, float y1, float w, u32 c)
{
    float dx = x1 - x0, dy = y1 - y0, l = ee_sqrt(dx * dx + dy * dy);
    if (!(l > 0.01f)) return;
    float nx = -dy / l * 0.5f * w, ny = dx / l * 0.5f * w, ex = dx / l * 0.5f * w, ey = dy / l * 0.5f * w;
    x0 -= ex; y0 -= ey; x1 += ex; y1 += ey;
    quad(x0 + nx, y0 + ny, x0 - nx, y0 - ny, x1 + nx, y1 + ny, x1 - nx, y1 - ny, c, c);
}

static const char *skill_name(u32 s)
{
    u32 t = RD32(SKILL_NAMES);
    return (const char *)((ptr_ok(t) ? t : 0x00885060u) + 19u * s);
}
static char *put_u(char *d, u32 v)
{
    char t[10]; u32 n = 0;
    do { t[n++] = (char)('0' + v % 10u); v /= 10u; } while (v && n < 10u);
    while (n) *d++ = t[--n];
    return d;
}
static s32 pick_pos(const Fu *f, u32 s)
{
    for (u32 i = 0; i < f->npick; i++) if (f->pick[i] == s) return (s32)i;
    return -1;
}
static void ui_init(Ui *u)
{
    if (u->magic == UI_MAGIC) return;
    for (u32 i = 0; i < sizeof(Ui) / 4u; i++) ((volatile u32 *)u)[i] = 0;
    u->magic = UI_MAGIC;
}

/* layout: list on the left of the centre, help panel to its right (as Manual Inheritance's screen) */
#define ANIM_IN  8u                     /* frames (30 / s): slide in from the right, fading in (as the talk menu) */
#define ANIM_OUT 6u                     /* frames: back out to the right, fading out */
#define SLIDE    90.0f
static float ease(u32 dt, u32 n)        /* 0..1, ease-out (quadratic) */
{
    if (dt >= n) return 1.0f;
    float v = 1.0f - (float)dt / (float)n;
    return 1.0f - v * v;
}
#define LX0 150.0f
#define LW 228.0f
#define LY 104.0f
#define RH 24.0f
#define RG 4.0f
#define HX0 386.0f
#define HW 240.0f

__attribute__((used)) void c_draw(void)
{
    Fu *f = FU; Ui *u = UI;
    if (f->magic != FU_MAGIC) return;
    ui_init(u);
    u->drawn = RD32(FRAME);
    u32 psd = ps_data();
    u->psd = psd;
    u32 up = psd && (RD32(psd + 8u) & 1u) && *(volatile unsigned char *)(psd + 0x12u) == 0xFFu;
    if (up) {                                         /* preview (status page) up: its session, made once */
        u32 id = RD16(psd + 0x22u), lv = *(volatile unsigned char *)(psd + 0x24u);
        if (!(f->B && f->id == id && f->lv == lv && b_ok(f->B, id, lv))) {
            u32 B = find_B(id, lv);
            if (B) sess_start(f, B); else { f->B = 0; f->sess = 0; }
        }
    }
    u->shown = up && f->B && f->sess && same_persona(psd + 0x20u, f) && same_persona(f->res + 0xC0u, f);
    if (!u->shown || !ptr_ok(RD32(RWG)) || !ptr_ok(RD32(RWG + 0x30))) return;
    u32 n = f->ncand, need = f->npick < f->nadd;
    u32 now = RD32(FRAME);
    float e;                                          /* menu slide / fade: 0 = off to the right, 1 = in place */
    if (u->open) e = ease(now - u->t_open, ANIM_IN);
    else if (u->t_close && (u32)(now - u->t_close) < ANIM_OUT) e = 1.0f - ease(now - u->t_close, ANIM_OUT);
    else e = 0.0f;
    u32 menu = e > 0.01f;
    if (!menu && !(need && !u->open)) return;
    float dx = SLIDE * (1.0f - e), LX = LX0 + dx, HX = HX0 + dx;
    u32 ta = (u32)f2i(255.0f * e * e);
    static const u32 ST[6] = { 1u, 6u, 8u, 10u, 11u, 12u };
    u32 save[6];
    for (int i = 0; i < 6; i++) ((void (*)(u32, u32 *))RD32(RWG + 0x24))(ST[i], &save[i]);
    void (*rs)(u32, u32) = (void (*)(u32, u32))RD32(RWG + 0x20);
    rs(1u, 0u); rs(6u, 0u); rs(8u, 0u); rs(10u, 5u); rs(11u, 6u); rs(12u, 1u);
    u32 fr = RD32(FRAME) % 60u;
    float pulse = fr < 30u ? (float)fr / 30.0f : (float)(60u - fr) / 30.0f;
    u32 vis = n < VIS ? n : VIS;
    float LH = 12.0f + (float)vis * (RH + RG) + 8.0f;
    u->amul = 1.0f;
    u32 talk = RD32(MSGWIN) != 0u;
    if (need && !u->open && !talk)                    /* reminder beside OK / Back: the list comes first */
        bar(330.0f, 413.0f, 456.0f, 24.0f, 0xE83C78DCu, 0xE86AAAF5u);
    if (menu) {
        u->amul = e;
        /* list plate */
        quad(LX, LY, LX, LY + LH, LX + LW + 10.0f, LY, LX + LW, LY + LH, 0xEC102050u, 0xEC1A3A7Cu);
        for (u32 r = 0; r < vis; r++) {
            u32 i = u->top + r;
            if (i >= n) break;
            float ry = LY + 10.0f + (float)r * (RH + RG), x0 = LX + 10.0f, x1 = LX + LW - 6.0f;
            u32 on = pick_pos(f, f->cand[i]) >= 0;
            u32 c0 = 0xD83C78DCu, c1 = 0xD86AAAF5u;
            if (i == u->cur) {
                u32 gc = 0x00F0C878u | ((u32)f2i(60.0f + 80.0f * pulse) << 24);     /* gold glow, as MI's cursor */
                rect(x0 - 4.0f, ry - 3.0f, x1 + 4.0f, ry + RH + 3.0f, gc, gc);
                c0 = 0xF8A0D2FFu; c1 = 0xF8E6F6FFu;
            }
            bar(x0, ry, x1, RH, c0, c1);
            if (on) rect(x0 + 2.0f, ry + RH - 5.0f, x1 - 8.0f, ry + RH - 1.0f, 0xFF30B050u, 0xFF8CF0A0u);  /* green line */
            if (i == u->cur) {
                float px = x0 + 5.0f, py = ry + RH * 0.5f;
                quad(px, py - 6.0f, px, py + 6.0f, px + 8.0f, py, px + 8.0f, py, 0xFF102050u, 0xFF102050u);
            }
        }
        /* scroll bar */
        if (n > vis) {
            float sx = LX + LW + 0.0f, sy0 = LY + 10.0f, sh = (float)vis * (RH + RG) - RG;
            rect(sx, sy0, sx + 4.0f, sy0 + sh, 0xC0102050u, 0xC0102050u);
            float t0 = sh * (float)u->top / (float)n, t1 = sh * (float)(u->top + vis) / (float)n;
            rect(sx, sy0 + t0, sx + 4.0f, sy0 + t1, 0xFFB4E6FFu, 0xFFB4E6FFu);
        }
        /* help panel: title, HELP tab, text */
        quad(HX, LY, HX, LY + LH, HX + HW, LY, HX + HW, LY + LH, 0xEC102050u, 0xEC1A3A7Cu);
        rect(HX + 8.0f, LY + 8.0f, HX + HW - 8.0f, LY + 34.0f, 0xF03C78DCu, 0xF06AAAF5u);
        bar(HX + 8.0f, LY + 44.0f, HX + 90.0f, 22.0f, 0xF06AAAF5u, 0xF0A0D2FFu);
        rect(HX + 8.0f, LY + 70.0f, HX + HW - 8.0f, LY + LH - 8.0f, 0xF0A0D2FFu, 0xF0D2ECFFu);
    }
    u->amul = 1.0f;
    for (int i = 0; i < 6; i++) rs(ST[i], save[i]);
    char hb[24], *d = hb;
    d = put_u(d, f->npick); *d++ = ' '; *d++ = '/'; *d++ = ' '; d = put_u(d, f->nadd); *d = 0;
    if (need && !u->open && !talk) {
        text(338, 415, 0u, "Skills", 0xFFu);
        text(446, 415, 2u, hb, 0xFFu);
    }
    if (!menu || ta < 8u) return;
    for (u32 r = 0; r < vis; r++) {
        u32 i = u->top + r;
        if (i >= n) break;
        float ry = LY + 10.0f + (float)r * (RH + RG);
        text(f2i(LX + 28.0f), f2i(ry + 1.0f), 0u, skill_name(f->cand[i]), ta);
        s32 pp = pick_pos(f, f->cand[i]);
        if (pp >= 0) { char nb[4]; nb[0] = (char)('1' + pp); nb[1] = 0; text(f2i(LX + LW - 18.0f), f2i(ry + 1.0f), 2u, nb, ta); }
    }
    text(f2i(HX + 16.0f), f2i(LY + 10.0f), 0u, "Inherit skills", ta);
    text(f2i(HX + HW - 16.0f), f2i(LY + 10.0f), 2u, hb, ta);
    text(f2i(HX + 18.0f), f2i(LY + 45.0f), 0u, "HELP", ta);
    if (n && u->help_for != f->cand[u->cur] + 1u) { load_help(f->cand[u->cur]); u->help_for = f->cand[u->cur] + 1u; }
    const char *h = (const char *)HELP_BUF;
    float ty = LY + 76.0f;
    for (u32 l = 0; l < 4u && *h; l++) {
        text(f2i(HX + 16.0f), f2i(ty), 0u, h, ta);
        while (*h && *h != '\n') h++;
        if (*h == '\n') h++;
        ty += 24.0f;
    }
}

/* ---- input (after the pad update of each port) -------------------------------------------------------------- */
__attribute__((used)) void c_pad(u32 port)
{
    Fu *f = FU; Ui *u = UI;
    if (port != PAD0 || f->magic != FU_MAGIC) return;
    ui_init(u);
    volatile unsigned short *btn = (volatile unsigned short *)(PAD0 + 0xCu);
    u32 raw = *btn, edge = raw & ~u->rprev;
    u->rprev = raw;
    u32 now = RD32(FRAME);
    if ((u32)(now - u->drawn) > 8u) {               /* left the fusion screen */
        f->sess = 0; f->npick = 0; f->B = 0;
        u->open = 0; u->t_close = 0;
        return;
    }
    if (u->eat) {                                     /* buttons that worked our list stay ours until released */
        u->eat &= raw;
        *btn = (unsigned short)(raw & ~u->eat);
    }
    if (!u->shown) { u->open = 0; u->t_close = 0; return; }
    if (!u->open && RD32(MSGWIN)) return;            /* Igor is talking (fusion question): the game's buttons */
    u32 n = f->ncand;
    if (!u->open) {
        if (f->npick < f->nadd) {                     /* the list is mandatory: Cross opens it */
            if (edge & B_CRO) {
                u->open = 1; u->cur = 0; u->top = 0; u->hold = 0; u->opens++; u->help_for = 0;
                u->t_open = now; u->t_close = 0;
                se(3u);
            }
            if (raw & B_CRO) *btn = (unsigned short)(*btn & ~B_CRO);
        }
        if (!f->npick && (edge & B_CIR)) f->B = 0;   /* the game's Back: this preview is over */
        if (f->npick && (edge & B_CIR)) {             /* Circle with picks: clear them (not Back) */
            f->npick = 0; apply(f, u->psd); se(2u);
            u->eat |= B_CIR; *btn = (unsigned short)(*btn & ~B_CIR);
        }
        return;
    }
    *btn = 0;                                         /* the game sees nothing while the list is open */
    u->eat = raw;
    for (u32 k = 0x1Cu; k < 0x20u; k++) *(volatile unsigned char *)(PAD0 + k) = 0x7Fu;
    if (!n) { u->open = 0; return; }
    u32 mv = 0;
    if (raw & (B_UP | B_DOWN)) {
        u->hold++;
        if ((edge & (B_UP | B_DOWN)) || (u->hold > 10u && !(u->hold & 1u))) mv = raw & (B_UP | B_DOWN);
    } else u->hold = 0;
    if (mv & B_UP) { u->cur = u->cur ? u->cur - 1u : n - 1u; se(0u); }
    else if (mv & B_DOWN) { u->cur = u->cur + 1u < n ? u->cur + 1u : 0u; se(0u); }
    if (u->cur < u->top) u->top = u->cur;
    if (u->cur >= u->top + VIS) u->top = u->cur + 1u - VIS;
    if (edge & B_CRO) {
        u32 s = f->cand[u->cur];
        s32 pp = pick_pos(f, s);
        if (pp >= 0) {                                /* unpick: the later picks move up */
            for (u32 i = (u32)pp; i + 1u < f->npick; i++) f->pick[i] = f->pick[i + 1u];
            f->npick--; se(2u);
        } else if (f->npick < f->nadd && f->npick < 8u) {
            f->pick[f->npick++] = (unsigned short)s; se(1u);
        }
        apply(f, u->psd);
        if (f->npick >= f->nadd) { u->open = 0; u->t_close = now; se(4u); }
        return;
    }
    if (edge & B_CIR) {                               /* clear and close: the list must be filled again */
        f->npick = 0; apply(f, u->psd);
        u->open = 0; u->t_close = now; se(2u); se(4u);
    }
}

/* draw stub: replaces fclCombineDraw's `jal 0x003E0680` (a0-a2 pass through) */
__asm__(".section .text\n.globl fu_draw\n.type fu_draw, @function\n.set noreorder\nfu_draw:\naddiu $sp, $sp, -0xA0\nsw $ra, 0x90($sp)\n.word 0x7FB00000\n.word 0x7FB10010\n.word 0x7FB20020\n.word 0x7FB30030\n.word 0x7FB40040\n.word 0x7FB50050\n.word 0x7FB60060\n.word 0x7FB70070\n.word 0x7FBE0080\njal 0x003E0680\nnop\njal c_draw\nnop\n.word 0x7BB00000\n.word 0x7BB10010\n.word 0x7BB20020\n.word 0x7BB30030\n.word 0x7BB40040\n.word 0x7BB50050\n.word 0x7BB60060\n.word 0x7BB70070\n.word 0x7BBE0080\nlw $ra, 0x90($sp)\nmove $v0, $zero\njr $ra\naddiu $sp, $sp, 0xA0\n.set reorder\n.previous\n");
/* pad stub: replaces `jal 0x00103110` in the per-port loop (0x001035B8); a0 = the port's pad record */
__asm__(".section .text\n.globl fu_pad\n.type fu_pad, @function\n.set noreorder\nfu_pad:\naddiu $sp, $sp, -0xA0\nsw $ra, 0x90($sp)\n.word 0x7FB00000\n.word 0x7FB10010\n.word 0x7FB20020\n.word 0x7FB30030\n.word 0x7FB40040\n.word 0x7FB50050\n.word 0x7FB60060\n.word 0x7FB70070\n.word 0x7FBE0080\nmove $s0, $a0\njal 0x00103110\nnop\njal c_pad\nmove $a0, $s0\n.word 0x7BB00000\n.word 0x7BB10010\n.word 0x7BB20020\n.word 0x7BB30030\n.word 0x7BB40040\n.word 0x7BB50050\n.word 0x7BB60060\n.word 0x7BB70070\n.word 0x7BBE0080\nlw $ra, 0x90($sp)\njr $ra\naddiu $sp, $sp, 0xA0\n.set reorder\n.previous\n");
/* entry stub: the game calls this in place of 0x003D74F0 */
__asm__(".section .text.entry\n.globl fu_head\n.type fu_head, @function\n.set noreorder\nfu_head:\naddiu $sp, $sp, -0xA0\nsw $ra, 0x90($sp)\n.word 0x7FB00000\n.word 0x7FB10010\n.word 0x7FB20020\n.word 0x7FB30030\n.word 0x7FB40040\n.word 0x7FB50050\n.word 0x7FB60060\n.word 0x7FB70070\n.word 0x7FBE0080\njal c_inh\nnop\n.word 0x7BB00000\n.word 0x7BB10010\n.word 0x7BB20020\n.word 0x7BB30030\n.word 0x7BB40040\n.word 0x7BB50050\n.word 0x7BB60060\n.word 0x7BB70070\n.word 0x7BBE0080\nlw $ra, 0x90($sp)\njr $ra\naddiu $sp, $sp, 0xA0\n.set reorder\n.previous\n");
