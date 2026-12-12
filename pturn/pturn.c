/* Press Turn battles for P3 FES (user design 2026-11-07, Nocturne-style rules, our own code).
 *
 * Hook: the battle main task's call to the next-actor pick (0x0027CC7C `jal 0x0029AE40`) -> pt_pick (entry stub,
 * s0-s7/fp saved 128-bit) -> c_pick. When a pick is due (battle +0x248 bits 1|8, battle +0xC without 0x80000) we
 *   1. score the previous action from its targets (unit +0xC8 hits landed, +0xC9 hits tried, +0xCC affinity,
 *      +0xCE hit type; written per target by the damage function 0x002D6620, cleared here after reading),
 *   2. spend the acting side's icons (Nocturne): normal -> -1 icon (pulsing first); weakness / critical -> a full
 *      icon becomes pulsing (or a pulsing one goes if none is full); miss / null -> -2; repel / drain -> all,
 *   3. pick the next actor: the next living member of the same side in agility order (cycling), or, with no icon
 *      left, the other side (icons = its living members, fastest first),
 *   4. put that unit at the head of the turn queue (battle +0x254) and let the game's pick run.
 * The first side (Tartarus): a roll weighted by avg Ag + Lu / 2 (party_opens, 2026-11-26), except in battles listed in
 * PT.first (Tartarus guardians: the party always opens). Battles listed in the
 * exception table (encounter id, battle +0xBA8 block +0x18) or with enable = 0 keep the vanilla order.
 * Codes (verified by forcing them, see the respective notes file): affinity 1 normal, 2/4 MISS, 0x100 BLOCK (null),
 * 0x200 repel, 0x400 drain; hit type 2 critical, 4 weakness.
 * EE rules: no writable globals (state in PT), no doubles, 16-aligned stack, $gp untouched.
 */
typedef unsigned int u32;
typedef int s32;
typedef unsigned short u16;
typedef unsigned char u8;

#define RD32(a) (*(volatile u32 *)(a))
#define RD16(a) (*(volatile u16 *)(a))
#define RD8(a)  (*(volatile u8 *)(a))
#define WR32(a, v) (*(volatile u32 *)(a) = (u32)(v))
#define WR16(a, v) (*(volatile u16 *)(a) = (u16)(v))
#define WR8(a, v)  (*(volatile u8 *)(a) = (u8)(v))

#define BATTLE_PTR   0x007CE3ECu
#define ORIG_PICK    0x0029AE40u
#define AGI_GET      0x00300C90u      /* (stats, 3) -> agility */
#define PT_ADDR      0x01F34000u
#define PMAGIC       0x31545450u      /* 'PTT1' */
#define NU 12

enum { R_NONE = 0, R_NORMAL, R_HALF, R_TWO, R_ALL };

typedef struct {
    u32 magic;
    u32 enable;            /* python: 1 = Press Turn on (0 on 4/20) */
    u32 battle;            /* battle object the state belongs to */
    u32 vanilla;           /* this battle keeps the vanilla order (exception list) */
    u32 started;           /* first pick done */
    s32 side;              /* acting side: 0 party, 1 enemies */
    s32 full, half;        /* icons of the acting side */
    s32 icons_max;         /* icons at the start of this phase (HUD) */
    u32 last;              /* unit that took the previous turn */
    s32 idx;               /* index of `last` in order[] */
    u32 order[NU];         /* acting side, fastest first (living members at phase start) */
    s32 norder;
    u32 all[NU];           /* every unit seen in this battle (dead ones leave the queue) */
    s32 nall;
    u32 picks;             /* debug counters */
    u32 last_result;
    u32 phases;
    u32 except_n;
    u32 except[16];        /* encounter ids that stay vanilla */
    u32 dbg[8];
    float scale;           /* HUD: icon scale (0 = 1), top-left position of the first icon (screen units) */
    float hud_x, hud_y;
    u32 draws;             /* frames with icons drawn (debug) */
    u32 navi_on;           /* 1 = navigator battle lines allowed everywhere */
    u32 navi_cut;          /* lines suppressed (debug) */
    u32 key;               /* battle key id of the current battle (exception list matches it) */
    u32 sounds;            /* Press Turn sounds played (debug) */
    u32 pfirst;            /* this battle: the party always takes the first phase (GUARDIANS) */
    float s_atk, s_def, s_hit;   /* buffs: multiplier step per stack (python; 0 = vanilla 25 % / 10 %) */
    float s_eva;           /* Cadenza-type evasion (k 0xA): enemy hit chance x 1 / (1 + s x stacks); 3/7 = vanilla 0.7 */
    u32 buf_ticks;         /* debug: phase ticks done / buffs expired by them */
    u32 buf_exp;
    u32 eva_calls;         /* debug: Cadenza evasion checks */
    u32 hit[NU][3];        /* +0x144: per-frame copy of each live unit's hit record {unit, tried | landed << 8 |
                              repel << 16, affinity | hit type << 16} (killed units: see score_action) */
    u32 hit_used;          /* +0x1D4: debug: scores taken from the copy */
    /* moon phases (fpcam HUD, user 2026-11-13): written by tools/pturn.py keep() while roaming a Tartarus floor */
    u32 moon;              /* +0x1D8: 0x100 | phase (0 DIM .. 8 BRIGHT .. 15); 0 = no moon effects */
    u32 ail_n;             /* +0x1DC: DIM MOON ailment bits to pick from (stats +0xC) */
    u32 ail[8];            /* +0x1E0 .. +0x1FF (VBUF starts at +0x200) */
} Pt;
#define P ((Pt *)PT_ADDR)

static inline int ptr_ok(u32 p) { return p >= 0x00100000u && p < 0x02000000u && !(p & 3); }

static u32 stats_of(u32 u) { u32 a = RD32(u + 0x30); return ptr_ok(a) ? RD32(a + 0xA2C) : 0; }
static int side_of(u32 u) { u32 a = RD32(u + 0x30); return ptr_ok(a) && RD8(a + 0xA2) ? 1 : 0; }
static u32 agility(u32 u)
{
    u32 s = stats_of(u);
    if (!ptr_ok(s)) return 0;
    return ((u32(*)(u32, u32))AGI_GET)(s, 3) & 0xFFu;
}

static int in_queue(u32 B, u32 u)
{
    for (int i = 0; i < NU; i++) if (RD32(B + 0x254 + 4 * i) == u) return 1;
    return 0;
}

/* Revive bug (user 2026-11-25): a KO'd unit leaves the game's turn queue (B +0x254) and stays out after a revive,
 * so alive() (queue only) kept a revived ally out of every phase. The battle's unit list (B +0x14C, next +0x4A8;
 * walked by the AI condition 0x002C1BF0, in battle = +0x1A flags 1 and 8) still holds KO'd members: a PARTY unit on
 * it that is not dead counts as alive (put_first puts it back in the queue when it is picked). Enemies keep the
 * queue-only rule (escaped / removed enemies). */
static int in_btl_list(u32 B, u32 u)
{
    u32 x = RD32(B + 0x14C);
    for (int n = 0; n < 16 && ptr_ok(x); n++, x = RD32(x + 0x4A8))
        if (x == u) return (RD16(u + 0x1A) & 9u) == 9u;
    return 0;
}

static int alive(u32 B, u32 u)
{
    u32 s = stats_of(u);
    if (!ptr_ok(s) || (RD32(s + 0xC) & 0x00080000u)) return 0;   /* dead state */
    return in_queue(B, u) || (side_of(u) == 0 && in_btl_list(B, u));
}

static void note_one(u32 u)
{
    for (int k = 0; k < P->nall; k++) if (P->all[k] == u) return;
    if (P->nall < NU) P->all[P->nall++] = u;
}

static void note_units(u32 B)
{
    for (int i = 0; i < NU; i++) {
        u32 u = RD32(B + 0x254 + 4 * i);
        if (ptr_ok(u)) note_one(u);
    }
    u32 x = RD32(B + 0x14C);                      /* party members KO'd before we saw them in the queue */
    for (int n = 0; n < 16 && ptr_ok(x); n++, x = RD32(x + 0x4A8))
        if (side_of(x) == 0 && (RD16(x + 0x1A) & 9u) == 9u) note_one(x);
}

/* living members of a side, fastest first */
static s32 build_order(u32 B, s32 side, u32 *out)
{
    s32 n = 0;
    for (int k = 0; k < P->nall; k++) {
        u32 u = P->all[k];
        if (side_of(u) == side && alive(B, u)) out[n++] = u;
    }
    for (int i = 1; i < n; i++) {                 /* insertion sort, agility descending, stable */
        u32 x = out[i]; u32 ax = agility(x); int j = i - 1;
        while (j >= 0 && agility(out[j]) < ax) { out[j + 1] = out[j]; j--; }
        out[j + 1] = x;
    }
    return n;
}

/* ---- first phase of a random Tartarus battle (user 2026-11-26) --------------------------------------------------
 * Was: higher average Agility opens, always -> enemies won every battle by a point or two (party Personas Ag 6-10 vs
 * Arqa-depth foes 9-17). Now a roll: score = avg Ag + avg Lu / 2 over the living members (0x00300C90 k 3 / 4: base
 * Persona / enemy table stats), party opens with chance clamp(base + per x (party - enemy), lo, hi) %, defaults
 * 60 + 3 per point (5 felt harsh vs Ag 15 foes, user 2026-11-26), 10..95. Tunables (0 = default) + last roll at 0x01F34C80. Guardians / Bright Moon / outside
 * Tartarus keep their rules (caller). */
typedef struct { s32 base, per, lo, hi; s32 chance, ps16, es16, roll, pfirst, rolls; } Init;
#define INIT ((Init *)0x01F34C80u)

/* ---- Red Shadows (user 2026-11-29) -------------------------------------------------------------------------------
 * The floor's kind-2 band ("surrounded by a red glow": 2 x Lustful Snake 0x2C9, 2 x Steel Gigas 0x2C8, ...) is far
 * more punishing, so in those battles the party always opens and escape always works. fpcam.c (enc_frame, moon
 * phases 3/8 + 5/8 at 50 %, or a natural kind-2 pick) writes the encounter id to key before the battle; c_pick takes
 * it at the battle start (on = key matches this battle's key id) and clears it. Escape: unit state 0x1B "ESCAPE"
 * (tick 0x00296890) rolls a party escape with 0x0030C2A0(stats) (formula 7 (+10 skill 0x218), 50..90 %, 5..90 % under
 * flag 0x1319, rand(100) < chance) at 0x002969B8; that jal -> pt_esc: on -> 1, else the game's roll. */
typedef struct { u32 key, on, escapes, battles; } RedSt;
#define RED ((RedSt *)0x01F34CE0u)
_Static_assert(0x01F34CE0u + sizeof(RedSt) <= PT_ADDR + 0xD00u, "RedSt runs into SKC");
__asm__(".section .text.tail\n.globl pt_esc\n.type pt_esc, @function\n.set noreorder\n.set noat\npt_esc:\n"
        "lui $1, 0x01F3\nlw $2, 0x4CE4($1)\nbnez $2, 1f\nnop\nj 0x0030C2A0\nnop\n"
        "1:\nlw $2, 0x4CE8($1)\naddiu $2, $2, 1\nsw $2, 0x4CE8($1)\njr $31\nori $2, $0, 1\n"
        ".set at\n.set reorder\n.previous\n");

/* ---- Getsu-ei / Zan-ei follow the Tartarus moon (user 2026-12-03) --------------------------------------------------
 * The only moon skills (skill +0x24 = 2 / 3, cases of the switch at 0x003041AC): damage x table[age] / 100, age =
 * the calendar moon 0x00181B10 (0..29; u16 tables *(gp-0x485C) Getsu-ei 10..170 % peak at 13 = full moon,
 * *(gp-0x4858) Zan-ei the mirror, peak at 28 = new moon). In Tartarus the calendar never matched the HUD moon.
 * Both `jal 0x00181B10` (0x003041D8, 0x0030427C) -> pt_moon: a Tartarus battle (Pt moon word 0x100 | phase, kept
 * from the floor) maps our 16 phases onto the 30 ages: age = (28 + (15 p + 4) / 8) mod 30 (DIM 0 -> 28, BRIGHT 8
 * -> 13); otherwise the calendar (full moon bosses etc.). Power 120 -> 200 in SK_WORDS (user: curve + power 200). */
__asm__(".section .text.tail\n.globl pt_moon\n.type pt_moon, @function\n.set noreorder\n.set noat\npt_moon:\n"
        "lui $1, 0x01F3\nlw $2, 0x41D8($1)\nandi $1, $2, 0x100\nbnez $1, 1f\nandi $2, $2, 15\n"
        "j 0x00181B10\nnop\n"
        "1:\nsll $1, $2, 4\nsubu $2, $1, $2\naddiu $2, $2, 228\nsrl $2, $2, 3\nsltiu $1, $2, 30\n"
        "bnez $1, 2f\nnop\naddiu $2, $2, -30\n2:\njr $31\nnop\n"
        ".set at\n.set reorder\n.previous\n");

/* ---- Nurse's office vs No More Tired (user 2026-11-29: Elizabeth's request 16 "Bring me strong medicine") -------
 * School field script f006.bf `comu_health_room`: CHECK_FATIGUE(1) >= 3 (native 0xC9 0x001C3460 -> getter
 * 0x0016C920, condition 0 normal / 3 Tired / 5 Sick) -> event 862/2 "unwell" (Edogawa's concoction, "Obtained ...")
 * then CALL_FIELD(6, 7, 3) = the corridor outside. Not tired: Sep 1 - Jan 31 (game days 149..301) the lesson menu,
 * otherwise the same event's "you seem healthy, back to class". No More Tired keeps the hero at 0, so the request
 * could not be done. The getter's first word jumps to pt_cond (delay slot = its own first instruction): for the hero
 * (id 1), while the running field script (*0x007CE580, ENTRY proc name at +0) is "health_room" (the nurse's office door\n * in field 6/9; it reaches comu_health_room through FUNCTION_0019(CMN_FUNCTION_0017(118, 0)), same context, and the\n * event 862/2 runs under it too: live 2026-11-29) or "comu_health_room" and the day is outside the
 * lesson window, it returns 3 (Tired); everything else goes back to 0x0016C928. Read-only: the condition word stays
 * 0 (pnach + SetCondition patch untouched). Debug: hits at 0x01F34CF0. */
_Static_assert(0x01F34CF0u + 4u <= PT_ADDR + 0xD00u, "nurse hits counter runs into SKC");
__asm__(".section .text.tail\n.globl pt_cond\n.type pt_cond, @function\n.set noreorder\n.set noat\npt_cond:\n"
        ".word 0x00031C3F\nori $2, $0, 1\nbne $3, $2, 9f\nlui $2, 0x007D\nlw $2, -0x1A80($2)\n"
        "beqz $2, 9f\nnop\n"
        "lw $1, 0($2)\nlui $4, 0x756D\nori $4, $4, 0x6F63\nbne $1, $4, 2f\nlw $1, 4($2)\n"     /* "comu" */
        "lui $4, 0x6165\nori $4, $4, 0x685F\nbne $1, $4, 9f\nlw $1, 8($2)\n"                    /* "_hea" */
        "lui $4, 0x5F68\nori $4, $4, 0x746C\nbne $1, $4, 9f\nlw $1, 12($2)\n"                   /* "lth_" */
        "lui $4, 0x6D6F\nori $4, $4, 0x6F72\nbne $1, $4, 9f\nlbu $1, 16($2)\n"                  /* "room" */
        "bnez $1, 9f\nnop\nb 3f\nnop\n"
        "2:\nlw $1, 0($2)\nlui $4, 0x6C61\nori $4, $4, 0x6568\nbne $1, $4, 9f\nlw $1, 4($2)\n"               /* "heal" */
        "lui $4, 0x725F\nori $4, $4, 0x6874\nbne $1, $4, 9f\nlw $1, 8($2)\n"                    /* "th_r" */
        "lui $4, 0x006D\nori $4, $4, 0x6F6F\nbne $1, $4, 9f\nnop\n"                             /* "oom\0" */
        "3:\nlui $2, 0x0083\nlhu $2, 0x679C($2)\n"                                              /* game day */
        "sltiu $1, $2, 149\nbnez $1, 1f\nsltiu $1, $2, 302\nbnez $1, 9f\nnop\n"
        "1:\nlui $1, 0x01F3\nlw $2, 0x4CF0($1)\naddiu $2, $2, 1\nsw $2, 0x4CF0($1)\njr $31\nori $2, $0, 3\n"
        "9:\nj 0x0016C928\nnop\n"
        ".set at\n.set reorder\n.previous\n");
static s32 side_score16(u32 B, s32 side)
{
    u32 ag = 0, lu = 0, n = 0;
    for (int k = 0; k < P->nall; k++) {
        u32 u = P->all[k], s = stats_of(u);
        if (side_of(u) != side || !alive(B, u) || !ptr_ok(s)) continue;
        ag += ((u32 (*)(u32, u32))AGI_GET)(s, 3) & 0xFFu;
        lu += ((u32 (*)(u32, u32))AGI_GET)(s, 4) & 0xFFu;
        n++;
    }
    return n ? (s32)((ag * 16u + lu * 8u) / n) : 0;     /* x16: Ag + Lu / 2 */
}
__attribute__((minsize)) static int party_opens(u32 B)
{
    s32 base = INIT->base ? INIT->base : 60, per = INIT->per ? INIT->per : 3;   /* 5 -> 3 (user 2026-11-26) */
    s32 lo = INIT->lo ? INIT->lo : 10, hi = INIT->hi ? INIT->hi : 95;
    s32 ps = side_score16(B, 0), es = side_score16(B, 1);
    s32 d = (ps - es) * per, c = base + (d >= 0 ? d / 16 : -((-d) / 16));
    /* Alertness (skill 0x230, also granted by the accessory Shadow Sensor through has_skill 0x003005E0: Persona
       skills + equipped accessory +0x1C) only halved the vanilla ambush roll 0x002D50C0, dead with every battle
       a normal start. Now (user 2026-12-05): +25 % to the party's opening chance if any living member has it
       (no stacking; Bright Moon still forces the enemies, caller). Debug: INIT->pfirst bit 8. */
    int alert = 0;
    for (int k = 0; k < P->nall && !alert; k++) {
        u32 u = P->all[k], s = stats_of(u);
        if (side_of(u) == 0 && alive(B, u) && ptr_ok(s) && ((u32 (*)(u32, u32))0x003005E0u)(s, 0x230u)) alert = 1;
    }
    if (alert) c += 25;
    if (c < lo) c = lo;
    if (c > hi) c = hi;
    s32 r = (s32)((u32 (*)(u32))0x002FFBC0u)(100u);   /* RAND_N, defined below */
    int pf = r < c;
    INIT->chance = c; INIT->ps16 = ps; INIT->es16 = es; INIT->roll = r; INIT->pfirst = pf | (alert << 8); INIT->rolls++;
    return pf;
}

/* worst outcome of the previous action over all units, then clear the per-target fields */
/* A unit that left the turn queue (killed) may already be freed and its memory reused: NEVER write to it
   (zeroing such a "unit" hung a battle at 0x0048EEA0, 2026-11-08). It is read once if it still looks like an
   intact dead unit (actor -> stats with the dead state), so a killing blow still scores, then forgotten. */
static int dead_intact(u32 u)
{
    u32 a = RD32(u + 0x30);
    if (!ptr_ok(a)) return 0;
    u32 s = RD32(a + 0xA2C);
    return ptr_ok(s) && (RD32(s + 0xC) & 0x00080000u) && RD8(u + 0xC9) <= 8u && RD8(u + 0xC8) <= 8u;
}

/* Killing blows (2026-11-13, user: a critical that KILLS cost a full icon): by the time the action is scored the
   killed unit has left the queue and its memory is often no longer an intact dead unit, so its critical was never
   read. c_draw (every battle frame) copies each live unit's non-empty hit record into P->hit; a unit that left
   the queue is scored from that copy. */
static u32 *hit_slot(u32 u, int make)
{
    u32 *free_ = 0;
    for (int i = 0; i < NU; i++) {
        if (P->hit[i][0] == u) return P->hit[i];
        if (!P->hit[i][0] && !free_) free_ = P->hit[i];
    }
    if (make && free_) { free_[0] = u; return free_; }
    return 0;
}

static void hit_snapshot(u32 B)
{
    if (!ptr_ok(B) || B != P->battle) return;
    for (int k = 0; k < P->nall; k++) {
        u32 u = P->all[k];
        if (!in_queue(B, u)) continue;
        u32 tried = RD8(u + 0xC9), landed = RD8(u + 0xC8);
        u32 aff = RD16(u + 0xCC), ht = RD16(u + 0xCE), refl = RD32(u + 0xD4);
        if (!tried && !aff && !ht && !refl) continue;
        u32 *h = hit_slot(u, 1);
        if (!h) continue;
        h[1] = tried | (landed << 8) | ((refl == 1u) << 16);
        h[2] = aff | (ht << 16);
    }
}

/* pure ailment skill (user 2026-11-25, SMT rule): a skill that only tries to inflict an ailment (skill record +0x11 == 0
   = no damage, ailment bits 0x01-0x80 in the +0x1C mask: Charm..Poison incl. Freeze/Shock) costs ONE icon whether it
   lands or misses (miss codes 2/4 or tried-not-landed). Null still -2, repel/drain still end the phase. Damage skills
   with a side ailment (Bufudyne) and instakills (mask 0x80000, Hama/Mudo) keep the normal miss rule. */
/* + 2 = pure instakill skill (2026-12-07, user, slot 7 Mahama vs a Light-weak Shadow): no damage, +0x1C mask 0x80000
   (Hama/Mudo family). A failed instakill leaves the target's record as a plain hit (+0xCC 1, +0xCE 4 when weak,
   tried/landed 1/1; only a kill sets +0xD0 = 1), so it scored R_HALF. A target still alive after one, or an evaded
   one = 1 icon (Nocturne rule, user). */
static int ail_only(u32 u)
{
    if (!ptr_ok(u) || RD16(u + 0x6C) != 2u) return 0;
    u32 s = RD16(u + 0x6E);
    if (s >= 0x400u) return 0;
    u32 r = 0x008761E0u + s * 0x2Cu;   /* SKILL_TBL (defined below) */
    if (RD8(r + 0x11u)) return 0;
    if (RD32(r + 0x1Cu) & 0x80000u) return 2;
    return RD8(r + 0x18u) != 0u && RD8(r + 0x1Cu) != 0u;
}

__attribute__((minsize)) static u32 score_action(u32 B, int ail)
{
    u32 r = R_NORMAL;
    for (int k = 0; k < P->nall; k++) {
        u32 u = P->all[k];
        int live = in_queue(B, u);
        u32 tried, landed, aff, ht, refl;
        u32 *h = hit_slot(u, 0);
        if (!live) {                              /* gone from the battle: read-only, then drop it */
            int ok = dead_intact(u);
            P->all[k] = P->all[--P->nall]; k--;
            if (h) {                              /* last copy taken while it was still in the queue */
                tried = h[1] & 0xFFu; landed = (h[1] >> 8) & 0xFFu; refl = (h[1] >> 16) & 1u;
                aff = h[2] & 0xFFFFu; ht = h[2] >> 16;
                h[0] = h[1] = h[2] = 0;
                P->hit_used++;
                goto scored;
            }
            if (!ok) continue;
        }
        if (h) h[0] = h[1] = h[2] = 0;
        tried = RD8(u + 0xC9); landed = RD8(u + 0xC8);
        aff = RD16(u + 0xCC); ht = RD16(u + 0xCE); refl = RD32(u + 0xD4);
    scored:;
        if (!tried && !aff && !ht && !refl) continue;   /* not a target */
        u32 t = R_NORMAL;
        /* repel: the damage fn re-rolls the affinity against the attacker (0x002D69B4) and marks the target
           +0xD4 = 1, so +0xCC no longer says 0x200 */
        if (aff == 0x200u || aff == 0x400u || refl == 1u) t = R_ALL;
        else if (aff == 0x100u) t = R_TWO;
        else if (aff == 2u || aff == 4u || (tried && !landed)) t = ail ? R_NORMAL : R_TWO;   /* miss */
        /* instakill failed (the target lives): 1 icon like Nocturne (user 2026-12-07; SMT V's 2 come from its
           non-instant Hama/Mudo skills) - not the weakness half the record would give */
        else if (ail == 2 && live && alive(B, u)) t = R_NORMAL;
        else if (ht == 2u || ht == 4u) t = R_HALF;
        if (t == R_ALL || (t == R_TWO && r != R_ALL) || (t == R_HALF && r == R_NORMAL)) r = t;
        P->dbg[0] = u; P->dbg[1] = (landed << 8) | tried; P->dbg[2] = aff; P->dbg[3] = ht; P->dbg[4] = t;
        /* KO'd party members stay on the battle list and note_units re-adds them at every pick (revive fix): their
           killing blow's record (crit / weak) must be cleared too, or every later action of BOTH sides scored half
           (2026-12-04, Aigis crit + Akihiko weak KO'd -> hero's attacks cost a Press Turn) */
        if (live || (side_of(u) == 0 && in_btl_list(B, u))) {
            WR8(u + 0xC8, 0); WR8(u + 0xC9, 0); WR16(u + 0xCC, 0); WR16(u + 0xCE, 0); WR32(u + 0xD4, 0);
        }
    }
    return r;
}

/* P3's own "1 MORE" banner sound (0x00252010: 0x0010A4E0(1, 0xF, 2, 0xF), found 2026-11-08 by logging the sound
   call during a vanilla One More on slot 6) - played when a new Press Turn appears (user choice) */
#define SE_PLAY 0x0010A4E0u
static void press_turn_sound(void) { ((void (*)(u32, u32, u32, u32))SE_PLAY)(1u, 0xFu, 2u, 0xFu); P->sounds++; }

/* spent icons fade out (user 2026-11-13): each removed icon spins half a turn, shrinks to nothing and fades over
   ANIM_FRAMES, drawn by draw_icons at its old slot. The removed icon is always the rightmost one. */
#define ANIM_ADDR   (PT_ADDR + 0x300u)
#define ANIM_N      8
#define ANIM_FRAMES 24u
typedef struct { u32 start; s32 slot; u32 half; u32 side; } Anim;
#define AN ((Anim *)ANIM_ADDR)
#define FRAME_CTR_A 0x007B2638u

static void anim_spawn(s32 slot, u32 half)
{
    u32 now = RD32(FRAME_CTR_A), best = 0, age = 0;
    for (u32 i = 0; i < ANIM_N; i++) {               /* a free (finished) slot, else the oldest */
        u32 a = now - AN[i].start;
        if (AN[i].start == 0u || a >= ANIM_FRAMES) { best = i; break; }
        if (a > age) { age = a; best = i; }
    }
    AN[best].start = now ? now : 1u; AN[best].slot = slot; AN[best].half = half; AN[best].side = (u32)P->side;
}

static void spend(u32 r)
{
    if (r == R_ALL) {
        for (s32 i = P->full + P->half - 1; i >= 0; i--) anim_spawn(i, i >= P->full);
        P->full = 0; P->half = 0; return;
    }
    if (r == R_HALF) {
        if (P->full > 0) { P->full--; P->half++; press_turn_sound(); }
        else if (P->half > 0) { P->half--; anim_spawn(P->full + P->half, 1u); }
        return;
    }
    s32 n = (r == R_TWO) ? 2 : 1;
    while (n-- > 0) {
        if (P->half > 0) { P->half--; anim_spawn(P->full + P->half, 1u); }
        else if (P->full > 0) { P->full--; anim_spawn(P->full, 0u); }
    }
}

/* ---- failed escape (user 2026-12-05) ------------------------------------------------------------------------------
 * Vanilla punishes a failed party escape (unit state 0x1B ESCAPE, tick 0x00296890: party attempts counted at battle
 * +0xB9E, 0x00296940) by setting unit +0x18 |= 0x8000 on every OTHER living party member (0x00296A50); START init
 * 0x0028AA44 sends such a unit straight to END. Under Press Turn the flags outlived the phase: Aigis' failed escape
 * flagged the other three, an enemy phase KO'd her, and the next party phase burned its 3 icons in 3 frames (Pt anim
 * ring) = "enemies got a new 4-icon turn". Now: an action during which +0xB9E rose ends the party phase (R_ALL, the
 * party loses its turn as in vanilla / SMT), and every party phase starts with the skip flags cleared.
 * State: ESC_LAST = +0xB9E seen at the last pick, ESC_FAILS = failed escapes scored (debug). */
#define ESC_LAST  (*(volatile u32 *)0x01F34CDCu)
#define ESC_FAILS (*(volatile u32 *)0x01F34CF4u)
_Static_assert(0x01F34CD0u + 12u <= 0x01F34CDCu, "ESC_LAST overlaps HF");
static void clear_skip(u32 B)
{
    u32 x = RD32(B + 0x14C);
    for (int n = 0; n < 16 && ptr_ok(x); n++, x = RD32(x + 0x4A8))
        if (side_of(x) == 0 && (RD16(x + 0x18) & 0x8000u)) WR16(x + 0x18, RD16(x + 0x18) & ~0x8000u);
}

static void de_phase(void);
__attribute__((minsize)) static void start_phase(u32 B, s32 side)
{
    if (side == 0) clear_skip(B);                 /* failed-escape skip flags never reach a new party phase */
    P->side = side;
    P->norder = build_order(B, side, P->order);
    P->full = P->norder; P->half = 0; P->icons_max = P->norder;
    P->idx = -1;
    P->phases++;
    de_phase();                                   /* Dragon Eye due for a lone boss (pturn.c below) */
}

/* a member of the acting side revived during its phase (not in order[]): inserted at its agility slot, so it acts
   when the rotation reaches that slot (user 2026-11-25: Akihiko revived by the hero was skipped). Icons unchanged. */
static void sync_order(u32 B)
{
    for (int k = 0; k < P->nall; k++) {
        u32 u = P->all[k];
        if (side_of(u) != P->side || !alive(B, u) || P->norder >= NU) continue;
        int found = 0;
        for (int i = 0; i < P->norder; i++) if (P->order[i] == u) found = 1;
        if (found) continue;
        u32 au = agility(u);
        s32 pos = 0;
        while (pos < P->norder && agility(P->order[pos]) >= au) pos++;
        for (s32 i = P->norder; i > pos; i--) P->order[i] = P->order[i - 1];
        P->order[pos] = u; P->norder++;
        if (pos <= P->idx) P->idx++;
        (*(volatile u32 *)(PT_ADDR + 0x3DCu))++;          /* debug: revived members inserted */
    }
}

/* next living member of the acting side after idx (cycling); 0 if none */
__attribute__((minsize)) static u32 next_member(u32 B)
{
    sync_order(B);
    for (int step = 1; step <= P->norder; step++) {
        s32 i = (P->idx + step) % (P->norder ? P->norder : 1);
        if (alive(B, P->order[i])) { P->idx = i; return P->order[i]; }
    }
    return 0;
}

static void put_first(u32 B, u32 u)
{
    u32 q[NU]; int n = 0;
    q[n++] = u;
    for (int i = 0; i < NU; i++) {
        u32 x = RD32(B + 0x254 + 4 * i);
        if (x && x != u && n < NU) q[n++] = x;
    }
    for (int i = 0; i < NU; i++) WR32(B + 0x254 + 4 * i, i < n ? q[i] : 0);
}

/* Battle camera: set-mode 0x002A38F0(mode, unit, 1); battle +0xF0 u16 current mode, +0x100 target unit.
 * Mode 0x1C = the command-menu camera behind the acting party member. At the battle intro the game issues it for
 * the vanilla queue head (the protagonist) BEFORE the first pick, so when we put another member first (Junpei,
 * fastest; guardian fights, slot 2 2026-11-13) the menu was his but the camera stayed on the protagonist.
 * Re-issue it for our pick (mode cleared first: the setter ignores a request for the mode already active). */
#define CAM_SET   0x002A38F0u
#define CAM_CMD   0x1Cu
static void retarget_cam(u32 B, u32 u)
{
    u32 a = RD32(u + 0x30);
    if (!ptr_ok(a) || RD16(a + 0xA2) != 0u) return;          /* party members only */
    if (RD16(B + 0xF0) != CAM_CMD || RD32(B + 0x100) == u) return;
    WR16(B + 0xF0, 0);
    ((void (*)(u32, u32, u32))CAM_SET)(CAM_CMD, u, 1);
    P->dbg[7]++;
}

static u32 battle_key(u32 B)
{
    u32 e = RD32(B + 0xBBC);                      /* the game's own special-battle checks use this (+8 == 0x1A5) */
    return ptr_ok(e) ? RD16(e + 8) : 0xFFFFu;
}

static int listed(u32 id, const u32 *list, u32 n, u32 cap)
{
    for (u32 i = 0; i < n && i < cap; i++) if (list[i] == id) return 1;
    return 0;
}

/* Tartarus guardians (user 2026-11-09: the party always opens these fights, Press Turn otherwise unchanged).
 * BTL ENCOUNT_F.TBL 0x1CE-0x1EA with flags 0x118A, minus 0x1D2-0x1D5 (Cowardly Maya groups); floors from f051
 * `tartaros_battle_check` (5 10 14 25 36 47 59 72 85 98 110 122 135 146 160 171 180 190 201 211 220 228 236 244
 * 252, in this order). Key id = battle +0xBBC -> +8 (0x1EA verified live on Thebel 5F, slot 5). */
static const unsigned short GUARDIANS[] = {
    0x1EA, 0x1CE, 0x1CF, 0x1D0, 0x1D1, 0x1D6, 0x1D7, 0x1D8, 0x1D9, 0x1DA, 0x1DB, 0x1DC, 0x1DD,
    0x1DE, 0x1DF, 0x1E0, 0x1E1, 0x1E2, 0x1E3, 0x1E4, 0x1E5, 0x1E6, 0x1E7, 0x1E8, 0x1E9 };

/* ---- moon effects (user 2026-11-13; fpcam.c HUD has the moon) ------------------------------------------------
 * BRIGHT MOON (phase 8): the enemies take the first Press Turn phase. DIM MOON (phase 0): every enemy starts with a
 * random ailment from ail[] (set like the vanilla overlevel Fear at 0x0029B720: 0x003004F0(stats, bits); enemy list
 * battle +0x158, next +0xA34, stats +0xA2C; that Fear roll only runs on a PLAYER ADVANTAGE start, which the keeper's
 * every-battle-normal patch never gives). Guardians, the Reaper (0x1FA) and vanilla-listed battles are untouched. */
#define SET_STATUS 0x003004F0u    /* (stats, bits) */
#define RAND_N     0x002FFBC0u    /* (n) -> 0..n-1 */
#define REAPER_ID  0x1FAu

static void moon_ailments(u32 B)
{
    u32 n = P->ail_n;
    if (n == 0u || n > 8u) return;
    u32 u = RD32(B + 0x158);
    for (int k = 0; ptr_ok(u) && k < 16; k++, u = RD32(u + 0xA34)) {
        u32 st = RD32(u + 0xA2C);
        if (!ptr_ok(st) || (RD32(st + 0xC) & 0x00080000u)) continue;     /* dead */
        u32 r = ((u32 (*)(u32))RAND_N)(n);
        if (r >= n) r = 0;
        ((void (*)(u32, u32))SET_STATUS)(st, P->ail[r]);
        P->dbg[5]++;
    }
}

static int guardian(u32 id)
{
    for (u32 i = 0; i < sizeof GUARDIANS / sizeof GUARDIANS[0]; i++) if (GUARDIANS[i] == id) return 1;
    return 0;
}

/* ---- Dragon Eye (user 2026-11-24, see the respective notes file) ----------------------------------------------
 * A boss / guardian fighting ALONE (one living enemy when its phase opens: single bosses from the start, the last
 * survivor of a multi-boss fight) first casts "Dragon Eye" every enemy phase: a real action (its one icon is spent),
 * after which the phase has 4 icons and the boss acts as usual. Elizabeth (0x1AE) is excluded.
 * - Encounter flags (ENCOUNT_F, table at *0x007CE4A8, 0x1C per key, +0 u16): 0x11A2 story bosses, 0x118A guardians,
 *   0x17B2 Nyx.
 * - The swap: the AI's target strategies (flowscript natives 0x002C3xxx-0x002C47xx, table 0x006975E0: AI, HPMIN, ...)
 *   all resolve the chosen skill's targets with 0x002BFF60(unit, buf, skill, flag). Its entry jumps to pt_tres; for
 *   the pending boss called from a strategy, the action becomes type 2 / DE_SKILL (unit +0x6C / +0x6E) and the
 *   targets are resolved for that skill.
 * - The skill: unused slot 0x008 ("0x008" in the name table 0x00885060, 19 bytes per id) gets Power Charge's record
 *   (0x2C bytes at 0x008761E0 + 0x2C x id: self-targeted support) with SP cost 0 and no effect flags (+0x20), named
 *   "Dragon Eye". Written at every battle start (idempotent).
 * State at Pt +0x380 (outside the python Pt layout / boot block). */
/* The table is a loaded file: 0x0089B4D0 in the Journey, 0x0089B300 in The Answer (2026-12-06). Read the game's own
   pointer (gp-0x4848, fpcam HAND_COMP); the Journey address is only a fallback. */
#define ENC_PTR      0x007CE4A8u
#define ENC_TABLE_J  0x0089B4D0u
__attribute__((noinline, minsize)) static u32 enc_flags(u32 key)
{
    u32 t = RD32(ENC_PTR);
    if (!ptr_ok(t)) t = ENC_TABLE_J;
    return key < 1024u ? RD16(t + key * 0x1Cu) : 0u;
}
/* The Answer's story bosses (0x1AF Metis, 0x1B0, 0x1B1-0x1B3 the SEES pairs, 0x1B4 Erebus): normal turns, no Dragon
   Eye, until the user has fought them (2026-12-06). Ailment / buff / Press Turn rules still apply. */
#define ANSWER_BOSS_LO 0x1AFu
#define ANSWER_BOSS_HI 0x1B4u
#define SKILL_TBL    0x008761E0u
#define SKILL_NAMES  0x00885060u
#define DE_SKILL     0x008u
#define DE_SRC       0x0DCu        /* Power Charge */
#define DE_CHARGE_K  0x13u         /* Power Charge's buff slot (see the respective notes file) */
#define ELIZABETH_ID 0x1AEu
#define RESOLVE      0x002BFF60u
#define DE_MAGIC     0x45594544u   /* 'DEYE' */
typedef struct { u32 magic, boss, pending, cast, ra, anim, casts, off, battle_ok, swaps; } DragonEye;
#define DE ((DragonEye *)(PT_ADDR + 0x380u))
#define DE_ANIM_FRAMES 40u

/* only after the Hermit full moon (9/5), which opens the 4th block (Tziah): user 2026-11-25, from 9/6 on. The Hermit
   itself (0x1A5) never gets it (it already charges a big Elec skill over 3 turns). Game day u16 0x0083679C = days
   since 4/5 (4/20 = 15, fpcam.py DAY_ADDR): 5/1 = 26, 6/1 = 57, 7/1 = 87, 8/1 = 118, 9/1 = 149, 9/6 = 154 */
#define DE_DAY_ADDR  0x0083679Cu
#define DE_FROM_DAY  154u
#define HERMIT_ID    0x1A5u
/* every Tartarus guardian (user 2026-11-28): the GUARDIANS list OR flags 0x118A. 0x1D6 (Arqa 36F) is the one guardian
   with flags 0x1192 (dumped 0x1C0-0x1FF live), so flag-only checks missed it (Charm Null blocked Marin Karin). */
static int guard_key(u32 key)
{
    return key < 1024u && (guardian(key) || enc_flags(key) == 0x118Au);
}

/* Beast Eye (user 2026-11-29): the Reaper (0x1FA, AI_KILLER) gets the same mechanism with 2 half icons instead of 4,
   every enemy phase, no date gate. Same skill slot (DE_SKILL), named per battle. AI_KILLER only uses AI_ACT_SKILL +
   AI_TAR_RND / WEAK / REFLECT / NULL / ABSORB / SELF (its AI_ACT_WAIT branches need RND(100) >= 100: dead). */
#define BE_ICONS     2u
#define DE_ICONS     4u
/* the Hermit (0x1A5, 9/5 full moon) gets Beast Eye too (user 2026-12-01, trial: other bosses later if balanced);
   still no Dragon Eye for it */
static int beast_key(u32 key) { return key == REAPER_ID || key == HERMIT_ID; }
/* Tartarus guardians (guard_key) cast Beast Eye instead of Dragon Eye (user 2026-12-02): same gate as before (from
   9/6, DE_FROM_DAY, last enemy standing), Beast Eye's name + 2 half icons. Story bosses keep Dragon Eye. */
/* Fortune (user 2026-12-03): left alone in the Fortune + Strength fight (0x1A6, 10/4 full moon) it casts Beast Eye
   (2 half icons), a lone Strength keeps Dragon Eye. Enemy id = unit info +0xA4 (enemy name table 0x00887EB0, 19 B:
   0x107 Hermit, 0x109 Fortune, 0x10A Strength). The name is rewritten when the lone boss is known (de_phase). */
#define FORTUNE_KEY  0x1A6u
#define FORTUNE_ID   0x109u
__attribute__((noinline, minsize)) static int fortune_alone(void)
{
    u32 inf = P->key == FORTUNE_KEY && ptr_ok(DE->boss) ? RD32(DE->boss + 0x30) : 0u;
    return ptr_ok(inf) && RD16(inf + 0xA4) == FORTUNE_ID;
}
static int beast_name(u32 key) { return beast_key(key) || guard_key(key) || fortune_alone(); }
static u32 de_icons(void) { return beast_name(P->key) ? BE_ICONS : DE_ICONS; }

static int de_battle(u32 key)
{
    if (beast_key(key)) return 1;
    if (key >= 1024u || key == ELIZABETH_ID || key == HERMIT_ID || RD16(DE_DAY_ADDR) < DE_FROM_DAY) return 0;
    if (key - ANSWER_BOSS_LO <= ANSWER_BOSS_HI - ANSWER_BOSS_LO) return 0;
    u32 fl = enc_flags(key);
    return fl == 0x11A2u || fl == 0x17B2u || guard_key(key);
}

/* boss / guardian battles never get moon effects (user 2026-11-25): story bosses 0x11A2, guardians 0x118A, 0x17B2
   (the GUARDIANS list only covers the party-opens rule; a story boss on a gated Tartarus floor had moon effects) */
static int boss_battle(u32 key)
{
    if (key >= 1024u) return 0;
    u32 fl = enc_flags(key);
    return fl == 0x11A2u || fl == 0x17B2u || guard_key(key);
}

/* ---- boss AI script patches (user 2026-11-25, see the respective notes file) ---------------------------------------
 * Enemy AI = one flowscript in RAM, pointer at 0x007CE4D0 (base 0x008F7190 seen). Data only (the interpreter reads it),
 * written at each battle start after checking every word holds its retail or patched value (else nothing is written).
 * AI_Jin2 (solo Jin): (1) HP > 50 % used group skills on random targets -> jump label _1139 now points at the HP <= 50 %
 * branch: always the single-target -dyne skill on the weak unit (AI_TAR_WEAK). (2) ailment mode (AI flag 480 = nobody
 * alive is weak) was only ever set: the BIT_ON(480) block becomes "ON(480)" on the no-weakness path and "OFF(480)" on
 * the other one (via label _1127, only referenced by dead GOTOs), so a revived weak ally brings the -dyne mode back.
 * PUSHIS 5600 = 5120 + 480 (the script builds it as 0 + 1024 + 2048 + 1024 + 1024 + 480). */
#define AIBF_PTR   0x007CE4D0u
#define AIP_OK     (*(volatile u32 *)(PT_ADDR + 0x3B0u))   /* battles where the patch was verified / written */
#define AIP_FAIL   (*(volatile u32 *)(PT_ADDR + 0x3B4u))   /* script found but a word did not match */
typedef struct { u32 off, old, neu; } AiPatch;
static const AiPatch JIN2_PATCH[] = {
    { 0x8FA8u,  25681u,      25479u },          /* label _1139 -> instr after the HP<=50 % IF (25478) */
    { 0x8F68u,  25873u,      25284u },          /* label _1127 -> the OFF(480) path below */
    { 0x34F50u, 0x0366001Cu, 0x0386001Cu },     /* 25280 IF _1101 -> IF _1127 (weak unit present) */
    { 0x34F54u, 0x01E0001Du, 0x15E0001Du },     /* 25281 PUSHIS 5600 */
    { 0x34F58u, 0x0400001Du, 0x00080008u },     /* 25282 COMM BIT_ON */
    { 0x34F5Cu, 0x0400001Du, 0x0366000Du },     /* 25283 GOTO _1101 */
    { 0x34F60u, 0x0800001Du, 0x15E0001Du },     /* 25284 PUSHIS 5600   (_1127) */
    { 0x34F64u, 0x0400001Du, 0x00090008u },     /* 25285 COMM BIT_OFF */
    { 0x34F68u, 0x0000001Du, 0x0366000Du },     /* 25286 GOTO _1101 */
};
/* AI_Takaya2 (solo Takaya 0x1AB, user 2026-11-25): the HP <= 75 % check turned ON flag 480 instead of 448 (Atlus
 * typo), so his low-HP tables never ran. Fixed to 448, and that check's threshold 75 -> 50 (both PUSHIS 75 of the
 * ON / OFF pair): with 448 set and 449 (<= 50 %) clear the script Waits, so 448 must mean <= 50 % too. Now: > 50 % =
 * the old table, <= 50 % = Pierce 5, the four -dynes 8 each, Megidola 10, Mind Charge 15, Mahamaon 15, Mamudoon 23. */
static const AiPatch TAKAYA2_PATCH[] = {
    { 0x358A4u, 0x004B001Du, 0x0032001Du },     /* 25877 PUSHIS 75 -> 50 (ON check) */
    { 0x358BCu, 0x01E0001Du, 0x01C0001Du },     /* 25883 PUSHIS 480 -> 448 */
    { 0x358F4u, 0x004B001Du, 0x0032001Du },     /* 25897 PUSHIS 75 -> 50 (OFF check) */
    /* 2nd Atlus bug (live 2026-11-25): every HP check reads unit 267 (Takaya's id in the Takaya + Jin fight); solo
       Takaya is 272 (unit info +0xA4, matched by 0x002C0E30; the cut-ins already use 272), so all checks were false */
    { 0x358A8u, 0x010B001Du, 0x0110001Du },     /* 25878 PUSHIS 267 -> 272 (75 % ON, now 50) */
    { 0x358F8u, 0x010B001Du, 0x0110001Du },     /* 25898 (75 % OFF, now 50) */
    { 0x35948u, 0x010B001Du, 0x0110001Du },     /* 25918 (50 % ON) */
    { 0x35998u, 0x010B001Du, 0x0110001Du },     /* 25938 (50 % OFF) */
    { 0x359E8u, 0x010B001Du, 0x0110001Du },     /* 25958 (25 % ON) */
    { 0x35A38u, 0x010B001Du, 0x0110001Du },     /* 25978 (25 % OFF) */
};
/* AI_Nyx_LOVERS (user 2026-11-25, after the AI_CHK_TURN fix): "first action of the phase -> ailments, else Almighty"
 * becomes the opposite: the first action is Almighty, the rest of the phase ailments (Marin Karin / Pulinpa /
 * Tentarafoo / Holy Arrow 25 each). Instr 31471 `PUSHIS 1` of `AI_CHK_TURN() == 1` -> `PUSHIS 0`. */
static const AiPatch LOVERS_PATCH[] = {
    { 0x3B00Cu, 0x0001001Du, 0x0000001Du },
};
/* AI_TheHermit (user 2026-12-01): the per-action 40 % charge at HP <= 75 % moves to the turn start (pturn.c
 * hermit_turn). lI29 = AI_RND(100) -> AI_RND(60) and the charge band 40 -> 0: Mudo-type 30 = 20, 32 = 10, 221 = 10,
 * weapon = 20 out of 60 (same proportions without the charge). Offsets from the BF base, proc label at +0xD50. */
static const AiPatch HERMIT_PATCH[] = {
    { 0x2CF7Cu, 0x0064001Du, 0x003C001Du },     /* 17099 PUSHIS 100 -> 60 (lI29) */
    { 0x2D580u, 0x0028001Du, 0x0000001Du },     /* 17484 PUSHIS 40 -> 0 (charge: lI29 < 40 + 40) */
    { 0x2D5F0u, 0x0028001Du, 0x0000001Du },     /* 17512 PUSHIS 40 -> 0 (weapon: lI29 < 80 + 20) */
};
__attribute__((minsize)) static void ai_apply(u32 b, u32 lab, u32 w0, u32 w1, u32 w2, const AiPatch *pt, u32 n)
{
    if (RD32(b + lab) != w0 || RD32(b + lab + 4u) != w1 || RD32(b + lab + 8u) != w2) return;  /* proc label */
    for (u32 i = 0; i < n; i++) {
        u32 w = RD32(b + pt[i].off);
        if (w != pt[i].old && w != pt[i].neu) { AIP_FAIL++; return; }
    }
    for (u32 i = 0; i < n; i++) WR32(b + pt[i].off, pt[i].neu);
    AIP_OK++;
}
__attribute__((noinline, minsize)) static void boss_ai_patch(void)
{
    u32 b = RD32(AIBF_PTR);
    if (!ptr_ok(b) || RD32(b + 8u) != 0x30574C46u) return;                       /* 'FLW0' */
    ai_apply(b, 0xEF0u, 0x4A5F4941u, 0x00326E69u, 0u, JIN2_PATCH, sizeof JIN2_PATCH / sizeof JIN2_PATCH[0]);
    ai_apply(b, 0xF10u, 0x545F4941u, 0x79616B61u, 0x00003261u, TAKAYA2_PATCH, sizeof TAKAYA2_PATCH / sizeof TAKAYA2_PATCH[0]);
    ai_apply(b, 0xFF0u, 0x4E5F4941u, 0x4C5F7879u, 0x5245564Fu, LOVERS_PATCH, sizeof LOVERS_PATCH / sizeof LOVERS_PATCH[0]);
    ai_apply(b, 0xD50u, 0x545F4941u, 0x65486568u, 0x74696D72u, HERMIT_PATCH, sizeof HERMIT_PATCH / sizeof HERMIT_PATCH[0]);
}

__attribute__((noinline, minsize)) static void de_setup(void)
{
    static const char DNAME[19] = "Dragon Eye", BNAME[19] = "Beast Eye";
    const char *NAME = beast_name(P->key) ? BNAME : DNAME;
    u32 src = SKILL_TBL + DE_SRC * 0x2Cu, dst = SKILL_TBL + DE_SKILL * 0x2Cu;
    for (u32 k = 0; k < 0x2Cu; k += 4) WR32(dst + k, RD32(src + k));
    WR16(dst + 0x04u, 0);          /* SP cost */
    /* effect +0x20 kept = Power Charge's 0x400: with 0 the cast showed "MISS" on the boss (2026-11-25); the charge
       it sets (k 0x13) is cleared again when the cast is scored (c_pick, unless the boss was charged before) */
    for (u32 k = 0; k < 19u; k++) WR8(SKILL_NAMES + DE_SKILL * 19u + k, (u8)NAME[k]);
}

/* ---- knock-down skills (user 2026-11-29) ------------------------------------------------------------------------
 * Our no-knock-down rule (tools/combat.py) left five skills with nothing to do; all are rewritten:
 * - Cruel Attack 0x092 / Vile Assault 0x093 (skill +0x24 == 8: damage x2 vs a DOWN target, case 8 of the switch at
 *   0x003041AC, table 0x007B8ED0) -> x2 vs a target with any ailment: code word 0x00304454 `lui v0,0x10` ->
 *   `li v0,0xFF` (tools/pturn.py AILBONUS_WORDS, release pnach); here only their help texts. Re Patra SP 3 -> 6.
 * - Jack Brothers 0x110 "Knocks Down all foes (med odds)" (type 1, base 50, mask DOWN 0x100000) -> the DIM MOON effect:
 *   type 3 (one random bit of the mask, like Trickster 0x112), base 100 (always lands; nulls / an ailment already on
 *   still block), mask 0xFF = the 8 ailments of pturn.AILMENTS. +0x11 == 0 = pure ailment skill (ail_only: 1 icon).
 * - Raktapaksha 0x120 "Knocks Down all foes +Dekaja" (type 1, base 30, mask DOWN, effect +0x20 0x1000 = Dekaja) ->
 *   same as Jack Brothers, Dekaja kept.
 * - Re Patra 0x0C9 "Assists 1 ally who's been Knocked Down" (cure type 2, mask DOWN; +0x0A 8 / +0x0C 0xFFFF target
 *   filter) -> cures all ailments of 1 ally: Patra's layout (+0x0A 0, +0x0C low u16 = ~cure mask, as Patra 0xFF91 /
 *   Charmdi 0xFFFE / Amrita 0xFF00) with mask 0xFF. Amrita does the same for the party; no single-ally one existed.
 * Records: words written only while they hold the retail values. Help texts: the battle message file (*0x007D8B34,
 * 'MSG1' at +8, size at +4) holds them as plain text; rewritten in place, NUL-padded (the game's own texts are).
 * Cache at Pt +0xD00 {file, text addr x3, writes}. Called every battle frame from c_draw. */
#define HELP_FILE    0x007D8B34u
typedef struct { u16 skill, off; u32 old, now; } SkWord;
static const SkWord SK_WORDS[] = {
    { 0x110u, 0x18u, 0x00003201u, 0x00006403u },     /* Jack Brothers: type 3, base 100 */
    { 0x110u, 0x1Cu, 0x00100000u, 0x000000FFu },     /*   Charm..Poison */
    { 0x120u, 0x18u, 0x00001E01u, 0x00006403u },     /* Raktapaksha: type 3, base 100 (+0x20 Dekaja kept) */
    { 0x120u, 0x1Cu, 0x00100000u, 0x000000FFu },
    { 0x0C9u, 0x08u, 0x00080100u, 0x00000100u },     /* Re Patra: no DOWN target group */
    { 0x0C9u, 0x0Cu, 0x0164FFFFu, 0x0164FF00u },     /*   target filter = ~0xFF */
    { 0x0C9u, 0x1Cu, 0x00100000u, 0x000000FFu },     /*   cures Charm..Poison */
    { 0x0C9u, 0x04u, 0x00000003u, 0x00000006u },     /*   SP 3 -> 6 (user) */
    { 0x07Bu, 0x10u, 0x00780101u, 0x00C80101u },     /* Getsu-ei: power 120 -> 200 (+0x12 u16; moon curve: pt_moon) */
    { 0x07Cu, 0x10u, 0x00780101u, 0x00C80101u },     /* Zan-ei: power 120 -> 200 */
};
#define NTXT 7
static const char *const TXT_OLD[NTXT] = {
    "Knocks Down all foes\n(med odds).\n",
    "Knocks Down all foes\n+Dekaja (med odds).\n",
    "Assists 1 ally who's\nbeen Knocked Down.\n",
    "Med Pierce dmg, 1 foe.\nKnocked Down bonus.\n",
    "Hvy Pierce dmg, 1 foe.\nKnocked Down bonus\n",
    "Deals med Slash dmg to\n1 foe. Full moon bonus.\n",
    "Deals med Slash dmg to\n1 foe. New moon bonus.\n",
};
static const char *const TXT_NEW[NTXT] = {     /* each no longer than its old text */
    "Random ailment\nto all foes.\n",
    "Random ailment to\nall foes + Dekaja.\n",
    "Cures all ailments\n(1 ally).\n",
    "Med Pierce dmg, 1 foe.\nAiling foe bonus.\n",
    "Hvy Pierce dmg, 1 foe.\nAiling foe bonus.\n",
    "Med Slash dmg, 1 foe.\nBright Moon bonus.\n",
    "Med Slash dmg, 1 foe.\nDim Moon bonus.\n",
};
typedef struct { u32 file, text[NTXT], writes; } SkCache;
#define SKC ((SkCache *)(PT_ADDR + 0xD00u))

static u32 slen(const char *t) { u32 n = 0; while (t[n]) n++; return n; }

static int txt_match(u32 a, const char *t)
{
    for (u32 k = 0; t[k]; k++) if (RD8(a + k) != (u8)t[k]) return 0;
    return 1;
}

static void txt_write(u32 a, int i)
{
    u32 n = slen(TXT_OLD[i]), m = slen(TXT_NEW[i]);
    for (u32 k = 0; k < n; k++) WR8(a + k, k < m ? (u8)TXT_NEW[i][k] : 0u);
    SKC->writes++;
}

static void skill_mods(void)
{
    for (u32 i = 0; i < sizeof SK_WORDS / sizeof SK_WORDS[0]; i++) {
        u32 a = SKILL_TBL + SK_WORDS[i].skill * 0x2Cu + SK_WORDS[i].off;
        if (RD32(a) == SK_WORDS[i].old) WR32(a, SK_WORDS[i].now);
    }
    u32 f = RD32(HELP_FILE);
    if (!ptr_ok(f) || RD32(f + 8u) != 0x3147534Du) return;                      /* 'MSG1' */
    if (f == SKC->file) {                       /* same file: re-check the known spots (a reload at the same address) */
        for (int i = 0; i < NTXT; i++) if (SKC->text[i] && txt_match(SKC->text[i], TXT_OLD[i])) txt_write(SKC->text[i], i);
        return;
    }
    SKC->file = f;
    for (int i = 0; i < NTXT; i++) SKC->text[i] = 0;
    u32 n = RD32(f + 4u);
    if (n > 0x40000u) n = 0x40000u;
    for (u32 a = f; a + 48u < f + n; a++) {
        u32 c = RD8(a);
        for (int i = 0; i < NTXT; i++)
            if (!SKC->text[i] && c == (u8)TXT_OLD[i][0] && txt_match(a, TXT_OLD[i])) { SKC->text[i] = a; txt_write(a, i); break; }
    }
}

/* a new phase: Dragon Eye is due when the enemies open it with one living member in a boss / guardian battle */
/* ---- Jin extras (user 2026-11-25, see the respective notes file) -----------------------------------
 * Swapped at the AI's action setter like Dragon Eye (c_act) and fixed at the target resolver (c_tres), so the
 * animation, effect copy (+0x72) and targets follow the new skill:
 * - first action of each enemy phase after Dragon Eye: Dekunda if Jin has a -nda on him, Dekaja if a living party
 *   member has a -kaja (both: 50/50), else his normal action (vanilla Shadows: AI_ZAKO_DEKAJYA_DEKNDA, any target).
 * - every action while ALL living party members have an ailment (stats +0xC & 0xFF): Megido. */
#define JIN_KEY     0x1AAu
#define SK_DEKAJA   0xDFu
#define SK_DEKUNDA  0xD4u
#define SK_MEGIDO   0x25u
#define DK_PENDING  (*(volatile u32 *)(PT_ADDR + 0x3B8u))
#define DK_BOSS     (*(volatile u32 *)(PT_ADDR + 0x3BCu))
#define SW_UNIT     (*(volatile u32 *)(PT_ADDR + 0x3C0u))
#define SW_SKILL    (*(volatile u32 *)(PT_ADDR + 0x3C4u))
#define DK_CASTS    (*(volatile u32 *)(PT_ADDR + 0x3C8u))
#define MEG_SWAPS   (*(volatile u32 *)(PT_ADDR + 0x3CCu))

static int any_lv(u32 st, int up)
{
    if (!ptr_ok(st)) return 0;
    for (u32 k = 0; k <= 4u; k++) {
        s32 lv = (s32)(signed char)((u32 (*)(u32, u32))0x00300F60u)(st, k);
        if (up ? lv > 0 : lv < 0) return 1;
    }
    return 0;
}

__attribute__((minsize)) static u32 jin_pick(u32 unit, int first)
{
    u32 B = RD32(BATTLE_PTR);
    int n = 0, ailing = 0, buffed = 0;
    for (int i = 0; i < P->nall; i++) {
        u32 u = P->all[i];
        if (side_of(u) != 0 || !alive(B, u)) continue;
        u32 st = stats_of(u);
        n++;
        if (any_lv(st, 1)) buffed = 1;
        if (st && (RD32(st + 0xC) & 0xFFu)) ailing++;
    }
    if (first) {
        int deb = any_lv(stats_of(unit), 0);
        if (deb && buffed) return ((u32 (*)(u32))RAND_N)(2u) ? SK_DEKAJA : SK_DEKUNDA;
        if (deb) return SK_DEKUNDA;
        if (buffed) return SK_DEKAJA;
    }
    if (n > 0 && ailing == n) return SK_MEGIDO;
    return 0;
}

/* ---- Jin vs reflect shields (user 2026-11-25; see the respective notes file) ------------------
 * Makarakarn (skill 0xE1, item Magic Mirror) = stats +0x14 bit 0x40000, Tetrakarn (0xE0) = 0x20000 (vanilla
 * "has effect" 0x00301CA0 masks 0x20000 / 0x10000). Hit resolver 0x00309490: element e (table *(gp-0x48FC) =
 * *0x007CE3F4, 2 bytes per skill, signed byte +0) 0-2 -> Tetrakarn repels, 7 (Almighty) / 16-18 / -1 -> nothing,
 * the rest (incl. ailment elements 10-15) -> Makarakarn repels (0x200). A repel ends Jin's phase (Press Turn).
 * Elizabeth answers karns with Megidolaon forever (AI_ELIZABETH, AI_CHK_ENEMIES_EFFECT 0x10000/0x20000). Jin: while a
 * living party member holds the karn that would bounce his chosen action, the action becomes Megido (Almighty) or one
 * of his ailment spells (50/50); no living un-ailing party member -> Megido. Re-checked every action. The items are
 * PARTY-wide ("Barrier that reflects magic 1x (party)", item_4024; Attack Mirror = phys): a first build cut the
 * Makarakarn holders from the ailment's targets, leaving nobody after a Magic Mirror = Megido only (user test
 * 2026-11-25). Static read says the ailment elements are Makarakarn-checked too; the user has never seen one bounce:
 * the ailments now go at the whole party and MIR_AIL / the battle's Reflect pop-up tell. */
#define ELEM_TBL_P  0x007CE3F4u
#define K_TETRA     0x20000u
#define K_MAKARA    0x40000u
#define MIR_SWAPS   (*(volatile u32 *)(PT_ADDR + 0x3D0u))   /* debug: actions swapped for a karn */
#define MIR_AIL     (*(volatile u32 *)(PT_ADDR + 0x3D4u))   /* debug: of those, ailment spells */
#define MIR_LAST    (*(volatile u32 *)(PT_ADDR + 0x3D8u))   /* debug: last swap: skill | open << 16 | karn holders << 24 */
static const u16 JIN_AIL[3] = { 0x45u, 0x3Au, 0x43u };     /* Poison Mist, Sexy Dance, Infuriate */

/* karn bit that repels action code c (skill id or 0x8000 Attack), 0 = cannot be reflected */
static u32 karn_for(u32 c)
{
    if (c == 0x8000u) return K_TETRA;
    if (c >= 0x400u) return 0;
    u32 t = RD32(ELEM_TBL_P);
    if (!ptr_ok(t & ~3u)) return 0;
    s32 e = (s32)(signed char)RD8(t + 2u * c);
    if (e >= 0 && e <= 2) return K_TETRA;
    if (e < 0 || e == 7 || e >= 16) return 0;
    return K_MAKARA;
}

static u32 jin_mirror(u32 c)
{
    u32 k = karn_for(c);
    if (!k) return 0;
    u32 B = RD32(BATTLE_PTR);
    u32 held = 0, open = 0;
    for (int i = 0; i < P->nall; i++) {
        u32 u = P->all[i];
        if (side_of(u) != 0 || !alive(B, u)) continue;
        u32 st = stats_of(u);
        if (!st) continue;
        u32 f = RD32(st + 0x14);
        if (f & k) held++;
        if (!(RD32(st + 0xC) & 0xFFu)) open++;
    }
    if (!held) return 0;
    MIR_SWAPS++;
    u32 sk = SK_MEGIDO;
    if (open && !((u32 (*)(u32))RAND_N)(2u)) { sk = JIN_AIL[((u32 (*)(u32))RAND_N)(3u)]; MIR_AIL++; }
    MIR_LAST = sk | open << 16 | held << 24;
    return sk;
}

/* ---- Takaya (solo fight 0x1AB, AI_Takaya2; user 2026-11-25, see the respective notes file) -----------------
 * Vanilla kept (user: balanced): every action a random roll, 15 % each Pierce Attack / Agidyne / Garudyne / Bufudyne /
 * Ziodyne / Megidola, 10 % Mind Charge (the script's <= 75 % HP tables are dead: it sets flag 480 instead of 448).
 * Only change, the Magic Mirror punish: when a living party member holds Makarakarn, his next action is Mind Charge
 * (skipped if he is already charged, stats +0x14 bit 0x14) and the one after Megidola (Almighty); then he acts as
 * usual (his spells bounce and break the mirror) until no Makarakarn is left, which re-arms the punish. */
#define TAKAYA_KEY     0x1ABu
/* Takaya + Jin (fight 0x1A7, 11/3 Moonlight Bridge; user 2026-12-04): AI_Takaya1 / AI_Jin1. Both immune to every
 * ailment (c_ailapp; vanilla already nulls the mental ones + Poison, Freeze / Shock were open). The one left alone
 * (Dragon Eye as a 0x11A2 boss) gets the end-game turn rules: Jin's Dekaja / Dekunda after Dragon Eye, Megido
 * finisher and karn swap; Takaya's Magic Mirror punish (Mind Charge, then his own Megido) and 5 % Dekaja / Dekunda.
 * Jin1's Tarukaja roll (AI_DONT_TAR_EFFECT, strategy 36) is never swapped. Enemy ids: unit info +0xA4. */
#define STREGA_KEY     0x1A7u
#define TAKAYA1_ID     0x10Bu
#define JIN1_ID        0x10Cu
#define SK_TARUKAJA    0xD6u
#define STREGA_BLOCKS  (*(volatile u32 *)0x01F34CCCu)   /* debug: ailments dropped on Takaya / Jin (after SelSt) */
__attribute__((noinline, minsize)) static int strega_lone(u32 unit, u32 id)
{
    u32 inf = ptr_ok(unit) ? RD32(unit + 0x30) : 0u;
    return P->key == STREGA_KEY && P->side == 1 && P->norder == 1 && ptr_ok(inf) && RD16(inf + 0xA4) == id;
}
#define SK_MIND_CHARGE 0xDDu
#define SK_MEGIDOLA    0x26u
#define TK_STAGE   (*(volatile u32 *)(PT_ADDR + 0x3E0u))   /* 0 armed, 1 Megidola next, 2 done for this mirror */
#define TK_PUNISH  (*(volatile u32 *)(PT_ADDR + 0x3E4u))   /* debug: punish actions swapped */
static u32 tk_pick(u32 unit)
{
    u32 B = RD32(BATTLE_PTR);
    int mir = 0;
    for (int i = 0; i < P->nall; i++) {
        u32 u = P->all[i], st;
        if (side_of(u) != 0 || !alive(B, u) || !(st = stats_of(u))) continue;
        if (RD32(st + 0x14) & K_MAKARA) mir = 1;
    }
    if (!mir) { TK_STAGE = 0; return 0; }
    u32 st = stats_of(unit);
    if (TK_STAGE == 0u) {
        TK_PUNISH++;
        TK_STAGE = 1;
        if (!(st && (RD32(st + 0x14) & (1u << 0x14)))) return SK_MIND_CHARGE;
    }
    if (TK_STAGE == 1u) { TK_STAGE = 2; TK_PUNISH++; return P->key == STREGA_KEY ? SK_MEGIDO : SK_MEGIDOLA; }
    return 0;
}

/* Takaya's Dekaja / Dekunda (user 2026-11-25): 5 % per action when there is something to clean (a living party
   member with a -kaja -> Dekaja, a -nda on him -> Dekunda, both -> 50/50). Unlike Jin, no fixed first action. */
#define TK_DEK     (*(volatile u32 *)(PT_ADDR + 0x3E8u))   /* debug: Takaya Dekaja/Dekunda casts */
__attribute__((minsize)) static u32 tk_dek(u32 unit)
{
    u32 B = RD32(BATTLE_PTR);
    int buffed = 0;
    for (int i = 0; i < P->nall; i++) {
        u32 u = P->all[i];
        if (side_of(u) == 0 && alive(B, u) && any_lv(stats_of(u), 1)) buffed = 1;
    }
    int deb = any_lv(stats_of(unit), 0);
    if (!(buffed || deb) || ((u32 (*)(u32))RAND_N)(100u) >= 5u) return 0;
    TK_DEK++;
    if (deb && buffed) return ((u32 (*)(u32))RAND_N)(2u) ? SK_DEKAJA : SK_DEKUNDA;
    return deb ? SK_DEKUNDA : SK_DEKAJA;
}

/* Nyx Avatar's Death form (unit info +0xA4 = 296, fight 0x1AC) keeps its normal turns, no Dragon Eye (user
   2026-11-25: with 4 icons it chained Moonless Gown, every attack reflected, near immortal). Checked at the phase start
   and again at the swap (the arcana change may land between the two). */
#define NYXAV_KEY    0x1ACu
#define NYX_DEATH_ID 296u
#define NYX_FINAL_KEY 0x1ADu
static int de_skip(u32 unit)
{
    u32 inf = ptr_ok(unit) ? RD32(unit + 0x30) : 0u;
    return P->key == NYXAV_KEY && ptr_ok(inf) && RD16(inf + 0xA4) == NYX_DEATH_ID;
}
/* Panic (ailment bit 0x04, stats +0xC) seals skills: a panicked boss/guardian casts no Dragon / Beast Eye (user
   2026-12-02: the swap turned its panic action into the cast). Rage (0x10) = plain attacks in vanilla, Charm (0x01)
   already blocked it live but is listed too. Checked when the action is set, not at the phase start (an ailment can
   wear off at the unit's turn start). */
#define AIL_PANIC 0x15u   /* Charm | Panic | Rage */
#define DE_PANIC (*(volatile u32 *)0x01F34CFCu)   /* debug: Eyes dropped for Panic / Rage / Charm */
_Static_assert(0x01F34CFCu + 4u <= PT_ADDR + 0xD00u, "DE_PANIC runs into SKC");
__attribute__((noinline, minsize)) static void de_panic(u32 unit)
{
    u32 st = stats_of(unit);
    if (DE->magic == DE_MAGIC && DE->pending && unit == DE->boss && st && (RD32(st + 0xC) & AIL_PANIC)) {
        DE->pending = 0; DE_PANIC++;
    }
}

/* Hermit charge (user 2026-12-01, live: Beast Eye swapped the release every time, so the charge never ended): native
 * 0x175 (0x002D0760) sets the action to skill 0x16B (charge start) and battle +0xB44 = 1 (0x002EC560, Hermit battle
 * only); native 0x176 = that word. AI_TheHermitJuden then Waits 2 or 3 times ("emitting an odd light", no swap) and
 * releases skill 0x16C, clearing its step bits first, which always came as the phase's first action -> Beast Eye ->
 * a new charge. Rule (user): no Beast Eye while charging (phase start with +0xB44 set) or on the charge start.
 * Charge decided at the TURN START (user, same day; a charge rolled after Beast Eye gave Beast Eye + charge + odd
 * light in one turn). AI_TheHermit (decompiled in the respective notes file) starts a charge (a) the first time HP <= 90 %
 * (AI bit 459 clear, no self effect 2048), (b) at HP <= 75 % with 40 % per ACTION (lI29 in 40..79), (c) 50 % after a
 * One More (never under Press Turn). (b) is patched out of the script (HERMIT_PATCH: lI29 = RND(60), charge band 0,
 * same odds for the rest) and rolled here once per enemy turn instead: a hit clears bit 459 so (a) fires on the first
 * action; unused (ailment, ...) -> bit 459 back at the next enemy turn. A charge turn gets no Beast Eye.
 * Charge break (user): HP lost since the charge started >= HM->brk (0 = 800, was 400 = ~4 party actions under Rakunda -3, no
 * crits) -> +0xB44 = 0 (as the game's own hit breaks: 0x002EC1D8 / 0x002EC218, Hermit enemy 0x107, flags our
 * no-DOWN rule never gives) + Juden step bits 449-451 / 460-462 off. Game flags: AI bit n = flag 5120 + n, set
 * 0x0016F1F0(flag, on), get 0x003951D0(flag) (BIT_ON / BIT_CHK natives 8 / 7). Max HP 0x002FFDF0(stats), self
 * effect 0x00301CA0(stats, bits) (AI condition table 0x006971B0 entries 1 / 0x47). State at 0x01F34CA8. */
#define HERMIT_CHARGE 0xB44u
#define HERMIT_SK_START 0x16Bu
#define HERMIT_SK_FIRE  0x16Cu
#define HM_SKIPS (*(volatile u32 *)0x01F34CF8u)   /* debug: lo 16 = phases skipped charging, hi 16 = start/fire unswapped */
_Static_assert(0x01F34CF8u + 4u <= PT_ADDR + 0xD00u, "HM_SKIPS runs into SKC");
typedef struct { u32 forced, hp0, brk, breaks, rolls, hits; } HermitSt;   /* brk: tunable, 0 = HM_BREAK_DEF */
#define HM ((HermitSt *)0x01F34CA8u)
_Static_assert(0x01F34CA8u + sizeof(HermitSt) <= 0x01F34CC0u, "HermitSt runs into SelSt");
#define HM_BREAK_DEF 800u   /* 400 -> 800 (user 2026-12-01: 400 was easy) */
#define HM_ROLL_PCT  40u
#define HM_FLAG(n)   (5120u + (n))
static u32 gflag(u32 n) { return ((u32 (*)(u32))0x003951D0u)(HM_FLAG(n)); }
static void gflag_set(u32 n, u32 on) { ((void (*)(u32, u32))0x0016F1F0u)(HM_FLAG(n), on); }
static int hermit_charging(void)
{
    u32 B = RD32(BATTLE_PTR);
    return P->key == HERMIT_ID && ptr_ok(B) && RD32(B + HERMIT_CHARGE) != 0u;
}
/* enemy turn start, the Hermit alone: 1 = this turn is a charge turn (already charging, or starting one now) */
static int hermit_turn(u32 unit)
{
    if (HM->forced) { if (!gflag(459u)) gflag_set(459u, 1u); HM->forced = 0; }
    if (hermit_charging()) return 1;
    u32 st = stats_of(unit);
    if (!st) return 0;
    u32 hp = RD16(st + 8u), mx = ((u32 (*)(u32))0x002FFDF0u)(st) & 0xFFFFu;
    if (!mx || ((u32 (*)(u32, u32))0x00301CA0u)(st, 2048u)) return 0;
    if (!gflag(459u)) return hp * 100u <= mx * 90u;            /* (a): the script charges on its own */
    if (hp * 100u > mx * 75u) return 0;
    HM->rolls++;
    if (((u32 (*)(u32))RAND_N)(100u) >= HM_ROLL_PCT) return 0;
    gflag_set(459u, 0u); HM->forced = 1; HM->hits++;
    return 1;
}
/* every pick: break a charge after enough damage */
static void hermit_break(u32 B)
{
    if (P->key != HERMIT_ID) return;
    u32 e = RD32(B + 0x158), st = ptr_ok(e) ? RD32(e + 0xA2C) : 0u;
    if (!ptr_ok(st)) return;
    u32 hp = RD16(st + 8u);
    if (!RD32(B + HERMIT_CHARGE)) { HM->hp0 = 0; return; }
    if (!HM->hp0) { HM->hp0 = 0x10000u | hp; return; }        /* charge seen: HP at its start */
    u32 h0 = HM->hp0 & 0xFFFFu, lim = HM->brk ? HM->brk : HM_BREAK_DEF;
    if (h0 > hp && h0 - hp >= lim) {
        WR32(B + HERMIT_CHARGE, 0u);
        static const u16 STEPS[6] = { 449, 450, 451, 460, 461, 462 };
        for (u32 i = 0; i < 6u; i++) gflag_set(STEPS[i], 0u);
        HM->breaks++; HM->hp0 = 0;
    }
}

static void de_phase(void)
{
    DK_PENDING = (P->key == JIN_KEY && P->side == 1 && P->norder == 1) || strega_lone(P->order[0], JIN1_ID);
    DK_BOSS = P->order[0];
    DE->pending = 0; DE->cast = 0;
    int hc = P->key == HERMIT_ID && P->side == 1 && P->norder == 1 && hermit_turn(P->order[0]);
    if (DE->off || !DE->battle_ok || P->side != 1 || P->norder != 1) return;
    if (de_skip(P->order[0])) return;
    if (hc) { HM_SKIPS += 1u; return; }
    DE->boss = P->order[0]; DE->pending = 1;
    if (P->key == FORTUNE_KEY) de_setup();        /* "Beast Eye" for Fortune, "Dragon Eye" for Strength */
}

/* The AI's action setter 0x002C6A00(unit, unit + 0x38, code) writes unit +0x6C type / +0x6E skill from the AI
 * natives (AI_ACT_* 0x002C7340...: code = skill id, 0x8000 Attack, 0x8002 Wait, ...). The skill's animation
 * (battle/effect/s%03X.BED, 0x002BB6F0) and sound are chosen from copies made after this point, so the Dragon Eye
 * swap starts HERE (the resolver swap alone kept Mazionga's animation, 2026-11-24): an Attack or a skill of the
 * pending boss becomes DE_SKILL. Entry stub pt_act (sq/lq saves), orig = pt_act_orig. */
void pt_act_orig(u32 unit, u32 buf, u32 code);
__attribute__((minsize)) void c_act(u32 unit, u32 buf, u32 code)
{
    u32 c = code & 0xFFFFu;
    if (DE->magic == DE_MAGIC && DE->pending && unit == DE->boss && de_skip(unit)) DE->pending = 0;
    de_panic(unit);
    if (DE->magic == DE_MAGIC && DE->pending && unit == DE->boss && P->key == HERMIT_ID &&
        (c == HERMIT_SK_START || c == HERMIT_SK_FIRE)) { DE->pending = 0; HM_SKIPS += 0x10000u; }
    if (DE->magic == DE_MAGIC && DE->pending && unit == DE->boss && buf == unit + 0x38u &&
        ((c & 0xF000u) == 0u || c == 0x8000u) && P->magic == PMAGIC && P->enable && !P->vanilla)
        code = DE_SKILL;
    else if (P->magic == PMAGIC && P->enable && !P->vanilla && (P->key == JIN_KEY || (strega_lone(unit, JIN1_ID) && c != SK_TARUKAJA)) && buf == unit + 0x38u &&
             side_of(unit) == 1 && ((c & 0xF000u) == 0u || c == 0x8000u)) {
        int first = DK_PENDING && unit == DK_BOSS;
        if (first) DK_PENDING = 0;
        u32 sk = jin_pick(unit, first);
        if (!sk) sk = jin_mirror(c);
        if (sk) {
            code = sk; SW_UNIT = unit; SW_SKILL = sk;
            if (sk == SK_MEGIDO) MEG_SWAPS++; else if (sk == SK_DEKAJA || sk == SK_DEKUNDA) DK_CASTS++;
        }
    } else if (P->magic == PMAGIC && P->enable && !P->vanilla && (P->key == TAKAYA_KEY || strega_lone(unit, TAKAYA1_ID)) && buf == unit + 0x38u &&
               side_of(unit) == 1 && ((c & 0xF000u) == 0u || c == 0x8000u)) {
        u32 sk = tk_pick(unit);
        if (!sk) sk = tk_dek(unit);
        if (sk) { code = sk; SW_UNIT = unit; SW_SKILL = sk; }
    }
    pt_act_orig(unit, buf, code);
}

/* The Dragon Eye action is decided: +0x72 is a second copy of the skill id that drives the effect (with only +0x6E
   swapped, Jin's "Dragon Eye" ran Mazionga's effect on himself and missed, slot 3, 2026-11-24). Charges (k >= 0x11)
   are only the active bit 1 << k at stats +0x14 (0x00301230 / clear 0x00301540; the level getter 0x00300F60 reads a
   nibble that charges never use, so the old "pre" check was always false). A boss that already holds its own Power
   Charge (Nyx Strength / Chariot / Death) made the Power-Charge-based cast say "Already in effect" (user 2026-11-25):
   the bit is dropped for the cast and cast bit 1 puts it back when the cast is scored. */
#define DE_TSELF (*(volatile u32 *)(PT_ADDR + 0x3ECu))   /* debug: lo 16 = DE commits via MINE/MYAI, hi 16 = swaps rerouted */
static void de_commit(u32 unit)
{
    WR16(unit + 0x6C, 2u); WR16(unit + 0x6E, DE_SKILL); WR16(unit + 0x72, DE_SKILL);
    u32 st = stats_of(unit), bit = 1u << DE_CHARGE_K;
    u32 pre = st && (RD32(st + 0x14) & bit);
    if (pre) WR32(st + 0x14, RD32(st + 0x14) & ~bit);
    DE->pending = 0; DE->cast = pre ? 3u : 1u; DE->swaps++;
}

u32 pt_tres_orig(u32 unit, u32 buf, u32 skill, u32 flag);
u32 c_tres(u32 unit, u32 buf, u32 skill, u32 flag)
{
    u32 ra = DE->ra;
    de_panic(unit);
    if (DE->magic == DE_MAGIC && DE->pending && unit == DE->boss && ra >= 0x002C3000u && ra < 0x002C4800u &&
        P->magic == PMAGIC && P->enable && !P->vanilla) {
        de_commit(unit);
        skill = DE_SKILL;
    } else if (SW_UNIT && unit == SW_UNIT && ra >= 0x002C3000u && ra < 0x002C4800u &&
               P->magic == PMAGIC && P->enable && !P->vanilla) {
        WR16(unit + 0x6C, 2u); WR16(unit + 0x6E, SW_SKILL); WR16(unit + 0x72, SW_SKILL);
        skill = SW_SKILL; SW_UNIT = 0;
    }
    return pt_tres_orig(unit, buf, skill, flag);
}

/* ---- target strategies that skip the resolver (user 2026-11-25: Nyx "Dragon Eye" showed MISS / "Already in effect"
 * and gave no 4 icons) ---------------------------------------------------------------------------------------------
 * Strategy table 0x006975E0 ({fn, name} x 35, called by the AI_TAR_* natives): every entry resolves its targets
 * through 0x002BFF60 (c_tres) except MINE (#7, 0x002C3EE0: target = self, count 1; AI_TAR_SELF) and MYAI (#8,
 * 0x002C3F00: own side). So when the boss rolled a self skill (Power / Mind Charge, -karns, ...) c_act still renamed
 * it Dragon Eye but nothing committed the cast: +0x72 kept the PREVIOUS action's effect (MISS on itself), no 4 icons,
 * and a stale charge then made the next Dragon Eye fail with "Already in effect". Both entries now point to
 * pt_tmine / pt_tmyai: a pending Dragon Eye commits here (self is its target anyway); a Jin / Takaya swap (SW_UNIT)
 * from a self roll to a party skill goes through strategy #0 "AI" (AI_TAR_RND's) and so through c_tres. */
#define STRAT_TBL   0x006975E0u
u32 c_tself(u32 unit, u32 a1, u32 orig)
{
    if (P->magic == PMAGIC && P->enable && !P->vanilla) {
        de_panic(unit);
        if (DE->magic == DE_MAGIC && DE->pending && unit == DE->boss && RD16(unit + 0x6E) == DE_SKILL) {
            de_commit(unit); DE_TSELF += 1u;
        } else if (SW_UNIT && unit == SW_UNIT) {
            DE_TSELF += 0x10000u;
            return ((u32 (*)(u32, u32))RD32(STRAT_TBL))(unit, a1);
        }
    }
    return ((u32 (*)(u32, u32))orig)(unit, a1);
}

/* ---- Fortune's Wheel of Fortune (user 2026-12-03: lone Fortune showed Wheel of Fortune, no effect, then 2 icons) ----
 * AI_WheelofFortune (decompiled in the respective notes file) picks the Wheel (skills 365-370) with FUNCTION_017C, native
 * 0x002D0AF0: 0x002ECB30(unit, skill) sets the action up (not the action setter 0x002C6A00, so c_act never swapped
 * it), +0x6C = 8, then strategy MYAI / AI: the Eye was committed late in c_tres with the Wheel's name + animation
 * already chosen. Table entry 0x007B92B0 + 8 x 0x17C -> pt_wheel: a pending Eye for the caller = AI_ACT_SKILL(8) +
 * AI_TAR_SELF instead (the Wheel is skipped; the native's arg 0x0035ED20(0) is only read, never popped). */
#define WHEEL_NATIVE 0x002D0AF0u
__attribute__((minsize)) u32 c_wheel(void)
{
    u32 self = ((u32 (*)(void))0x0035F160u)();
    de_panic(self);
    if (P->magic == PMAGIC && P->enable && !P->vanilla && DE->magic == DE_MAGIC && DE->pending && self == DE->boss) {
        ((void (*)(u32, u32, u32))0x002C6A00u)(self, self + 0x38u, DE_SKILL);     /* via pt_act */
        typedef u32 (*Strat)(u32, u32);
        if (!((Strat)RD32(STRAT_TBL + 0x38u))(self, 0u)) ((Strat)RD32(STRAT_TBL))(self, 0u);  /* MINE, else AI */
        return 1u;
    }
    return ((u32 (*)(void))WHEEL_NATIVE)();
}

/* ---- AI_CHK_TURN under Press Turn (user 2026-11-25: Nyx Avatar's Lovers phase never cast its ailments) -----------
 * Native 0x1DE (table 0x007B92B0 + 8 x 0x1DE -> 0x002CC330) walks the turn queue (0x0029AD60(i)) and is true when the
 * caller appears BEFORE the current actor (battle +0x148): "this is my first turn of the round" for multi-turn
 * enemies. Press Turn puts the actor at the queue head (put_first), so it was always false: AI_Nyx_LOVERS (first turn
 * -> Marin Karin / Pulinpa / Tentarafoo / Holy Arrow, else Almighty) never cast an ailment, and AI_ELIZABETH's
 * per-round counter / element rotation (both gated on it) never moved. The table entry now points to pt_chkturn:
 * during Press Turn, true on the caller's first action of its side's phase (Dragon Eye's action does not count;
 * repeated calls within one action give the same answer: Elizabeth calls it twice); otherwise the vanilla native. */
typedef struct { u32 phase, unit, pick, calls, trues; } ChkTurn;
#define CT ((ChkTurn *)0x01F34C60u)
u32 c_chkturn(void)
{
    if (P->magic != PMAGIC || !P->enable || P->vanilla || !P->started) return ((u32 (*)(void))0x002CC330u)();
    u32 self = ((u32 (*)(void))0x0035F160u)(), r;
    CT->calls++;
    if (DE->magic == DE_MAGIC && DE->pending && self == DE->boss) r = 0;           /* the Dragon Eye action */
    else if (CT->phase == P->phases && CT->unit == self) r = CT->pick == P->picks;
    else { CT->phase = P->phases; CT->unit = self; CT->pick = P->picks; r = 1; }
    if (r) CT->trues++;
    ((void (*)(u32))0x0035F060u)(r ? 1u : 0u);
    return 1u;
}

/* ---- ailments, SMT V formula (user 2026-11-25, P3 rates + an SMT V guide; see the respective
 * notes files) ------------------------------------------------------------------------------
 * Vanilla roll 0x00305970(skill, att stats, tgt stats): f20 = affinity A x P3 extras (Tired x2, status 7 x1.5, boost
 * passives x1.25), then chance = int(formula 0x10 x f20) clamped 0..99, rand(100) < chance. Formula 0x10 (tables
 * 0x0069AA90 / AAE0 / AB30 [0x10], dispatcher 0x0030FC40, only caller 0x00305F6C) was base x A x (100+Lu_a)/(100+Lu_d)
 * x 0.8 for enemies (A counted twice).
 * Now (pt_f10 in all three tables): Root(Lu_a / Lu_d) x base x Res / A x Why, returned as FLOAT bits (0x00305F7C
 * cvt.s.w -> nop), so chance = floor(Root x base x Res x extras x Why), cap 100 (0x00305F90 / 9C).
 * - Root: < 0.5: 0.25 - sqrt(0.5 - r)/20 + r/2; 0.5..1.5: r; > 1.5: sqrt(r) + 0.275 (r = attacker Lu / target Lu).
 * - Res = A - n x (2A + 1) / 10 (>= 0), n = earlier landed afflictions of that ailment on that target this battle
 *   (counted at the 3 calls of the apply step 0x00306020: 0x002D6CA8, 0x003066E8, 0x003069B0; reset per battle).
 * - Why 0.9: enemy all-foes skill (record +8 == 1, +9 == 2) on a party member. No P3 0.8 enemy factor.
 * - Kept: P3 skill rates, P3 extras, Null/Repel/Drain immunity, "already afflicted = no new ailment" (0x00306020),
 *   base >= 100 always lands. Not ported (user 2026-11-25: no plans): Guard x0.5 (P3 has no guard), Potential/Mask.
 * - Count reset (user 2026-11-25): a target's counts are cleared when it dies (seen dead at a Press Turn pick,
 *   ail_dead_reset) and when Dekaja / Dekunda hits it (pt_dekx: the jal 0x00300F60 at the start of each branch of
 *   the effect apply, 0x00302584 Dekaja / 0x00302748 Dekunda, a0 = target stats). Both skills already zero every
 *   buff / debuff level at once (0x00301030(stats, k, 0)), so +-3 stacks clear in one cast (vanilla, checked).
 * - Guardian battles (guard_key: GUARDIANS list or flags 0x118A; 0x1D6 has 0x1192): an enemy's Null/Repel/Drain on Charm, Poison, Distress, Panic, Rage
 *   counts as neutral (100 %); Fear stays (Ghastly Wail instakills feared targets). Affinity read 0x00305B18
 *   (jal 0x00306E80 -> pt_aff). */
#define AIL_ADDR     0x01F34800u   /* upper Pt page (free since the code moved to 0x01F35000) */
#define AIL_MAGIC    0x4C494153u   /* 'SAIL' */
#define AIL_N        16u
typedef struct { u32 stats; u8 cnt[8]; } AilEnt;
typedef struct { u32 magic, battle, a_pct, f10_calls, lands, last_x_bits, last_root_bits; AilEnt e[AIL_N];
                 u32 dead_resets, dek_resets; } Ail;
#define AIL ((Ail *)AIL_ADDR)
#define F_ATT     0x00957190u      /* formula globals set by 0x0030FC40 */
#define F_TGT     0x00957194u
#define F_SKILL   0x0095719Cu
#define F_MASK    0x009571A0u
#define F_GET     0x0030FDF0u      /* (id, arg) -> float: 0x12 base, 0xD/0xE stat (4 = Lu) of attacker/target */
#define F_SET     0x00311190u      /* (result) */
#define AFF_GET   0x00306E80u      /* (target stats, element) -> flags << 24 | percent */
#define APPLY     0x00306020u      /* (skill, att stats, tgt stats, hit) -> status add */

static void ail_sync(void)
{
    u32 B = RD32(BATTLE_PTR);
    if (AIL->magic != AIL_MAGIC || AIL->battle != B) {
        for (u32 i = 0; i < sizeof(Ail) / 4u; i++) ((volatile u32 *)AIL_ADDR)[i] = 0;
        AIL->magic = AIL_MAGIC; AIL->battle = B;
    }
}

__attribute__((noinline, minsize)) static AilEnt *ail_ent(u32 stats, int make)
{
    for (u32 i = 0; i < AIL_N; i++) if (AIL->e[i].stats == stats) return &AIL->e[i];
    if (!make) return 0;
    for (u32 i = 0; i < AIL_N; i++) if (!AIL->e[i].stats) { AIL->e[i].stats = stats; return &AIL->e[i]; }
    return 0;
}

static u32 fbits(float f) { union { float f; u32 u; } v; v.f = f; return v.u; }
static s32 low_bit8(u32 m) { for (s32 i = 0; i < 8; i++) if (m & (1u << i)) return i; return -1; }

static float sqrt_nr(float x)
{
    if (!(x > 0.0f)) return 0.0f;                 /* NaN-safe, bounded */
    float g = x > 1.0f ? x : 1.0f;
    for (int i = 0; i < 24; i++) g = 0.5f * (g + x / g);
    return g;
}

/* Ailment-free fights (user 2026-12-09): no knock-downs / All-out here, so in these battles the SMT V repeat
 * resistance (Res, c_f10) is off and enemy Poison is fully vanilla (psn_unit: lasts until cured, damage after each
 * action, Beast Eye's extra actions included). Per boss, added as the user meets them. 0x1EF = Abyss guardian
 * (Cocytus, enemies 0x67 / 0xA7 / 0x87); 0x1F5 = Abyss guardian (enemies 0x14C / 0x90 / 0x90, user 2026-12-10).
 * Guardian Null/Repel/Drain on ailments still counts as neutral (c_aff). */
static const unsigned short AIL_FREE[] = { 0x1EF, 0x1F5 };
__attribute__((noinline)) static int ail_free(u32 key)
{
    for (u32 i = 0; i < sizeof AIL_FREE / sizeof AIL_FREE[0]; i++) if (AIL_FREE[i] == key) return 1;
    return 0;
}

u32 c_aff(u32 tgt, u32 elem)
{
    u32 e = ((u32 (*)(u32, u32))AFF_GET)(tgt, elem);
    if ((e & 0x27000000u) && elem >= 10u && elem <= 15u && elem != 14u && ptr_ok(tgt) && (RD16(tgt) & 4u)) {
        u32 B = RD32(BATTLE_PTR), key = ptr_ok(B) ? battle_key(B) : 0xFFFFu;
        if (guard_key(key)) e = 100u;
    }
    ail_sync();
    AIL->a_pct = e & 0xFFFFu;
    return e;
}

typedef float (*fget_t)(u32, u32);
__attribute__((minsize)) void c_f10(void)
{
    ail_sync();
    AIL->f10_calls++;
    u32 att = RD32(F_ATT), tgt = RD32(F_TGT), skill = RD16(F_SKILL);
    float base = ((fget_t)F_GET)(0x12u, 0u);
    float lua = ((fget_t)F_GET)(0xDu, 4u), lud = ((fget_t)F_GET)(0xEu, 4u);
    float A = (float)AIL->a_pct / 100.0f, x = 0.0f;
    if (A > 0.0f && base > 0.0f) {
        float r = lua / (lud > 1.0f ? lud : 1.0f), root;
        if (!(r >= 0.0f)) r = 0.0f;
        if (r < 0.5f) root = 0.25f - sqrt_nr(0.5f - r) / 20.0f + r / 2.0f;
        else if (r <= 1.5f) root = r;
        else root = sqrt_nr(r) + 0.275f;
        float res = A;
        s32 b = low_bit8(RD32(F_MASK));
        u32 B = RD32(BATTLE_PTR);
        AilEnt *en = (b >= 0 && ptr_ok(tgt) && !(ptr_ok(B) && ail_free(battle_key(B)))) ? ail_ent(tgt, 0) : 0;
        if (en) { res = A - (float)en->cnt[b] * (2.0f * A + 1.0f) / 10.0f; if (res < 0.0f) res = 0.0f; }
        float why = 1.0f;
        if (skill < 0x1D0u && ptr_ok(att) && ptr_ok(tgt) && (RD16(att) & 4u) && !(RD16(tgt) & 4u) &&
            RD8(SKILL_TBL + skill * 0x2Cu + 8u) == 1u && RD8(SKILL_TBL + skill * 0x2Cu + 9u) == 2u) why = 0.9f;
        x = root * base * (res / A) * why;
        AIL->last_root_bits = fbits(root);
    }
    AIL->last_x_bits = fbits(x);
    ((void (*)(u32))F_SET)(fbits(x));             /* float bits: 0x00305F7C no longer converts */
}

/* death: called at each Press Turn pick; a dead target's entry is freed (its stats block may be reused later) */
static void ail_dead_reset(u32 B)
{
    if (AIL->magic != AIL_MAGIC || AIL->battle != B) return;
    for (u32 i = 0; i < AIL_N; i++) {
        u32 st = AIL->e[i].stats;
        if (!st || !ptr_ok(st) || !(RD32(st + 0xC) & 0x00080000u)) continue;
        AIL->e[i].stats = 0;
        for (u32 b = 0; b < 8u; b++) AIL->e[i].cnt[b] = 0;
        AIL->dead_resets++;
    }
}

/* Dekaja / Dekunda on a target: clear its counts, then the level read the game wanted */
u32 c_dekx(u32 st, u32 k)
{
    if (ptr_ok(st)) {
        ail_sync();
        AilEnt *en = ail_ent(st, 0);
        if (en) { for (u32 b = 0; b < 8u; b++) en->cnt[b] = 0; AIL->dek_resets++; }
    }
    return ((u32 (*)(u32, u32))0x00300F60u)(st, k);   /* BUF_GET (defined below) */
}

/* ---- guardian Poison lasts two turns (user 2026-11-30) ------------------------------------------------------------
 * Vanilla: Poison (stats +0xC bit 0x80) never wears off (the turn-start recovery roll 0x002DC180 has no case for it:
 * chance 0), and a poisoned unit takes the damage after each of its actions (unit state 0x19, chosen by 0x002DC130 at
 * 0x00290B18 / 0x00294C60 / 0x00295968 / 0x00295E54 / 0x0029648C). Guardians no longer null it (c_aff).
 * The recovery roll only runs in unit state 0xB "BAD", which the START / START HOME states (0x0028B1CC / 0x0028B7A4,
 * `jal 0x002DC070`) pick only for turn-disabling ailments (mask 0x10037F: not Poison), and BAD ends the unit's turn
 * (-> 0x19 / 0x1E PACKET): a first build that hooked the roll (0x0028D90C) never ran for a poisoned guardian.
 * Now, in guardian battles (guard_key) only, for ENEMY units:
 * - turn start (both `jal 0x002DC070` -> pt_psnst -> c_psnst): the first enemy phase in which a poisoned guardian
 *   starts a turn is remembered; at its turn start in any LATER phase Poison is cleared (0x00300560, the bubbles
 *   follow the bit) and it acts normally;
 * - damage (the five `jal 0x002DC130` after an action -> pt_psndmg -> c_psndmg): only after its first action of a
 *   phase (user 2026-11-30: a Dragon Eye cast counts as that action).
 * So: poisoned on the party's turn, enemy acts + poison damage once, party's turn, enemy's next turn = Poison gone.
 * A fresh infliction (c_ailapp) or a turn start that finds it unpoisoned forgets the unit. Party members keep vanilla
 * Poison. State + debug at 0x01F34A00.
 * Rage (bit 0x10, user 2026-12-09: an enraged guardian took far too much damage) gets the same one-turn rule with its
 * own phase memory (rph): kept for its first acting phase, cleared at its turn start in a later phase, BEFORE the
 * BAD check (Rage is in its mask 0x10037F), so that turn is a normal one. Rage damage-taken / plain attacks stay
 * vanilla while it lasts. AIL_FREE keys keep vanilla Poison AND Rage (psn_unit). */
#define PSN_ADDR   0x01F34A00u
#define PSN_MAGIC  0x334E5350u   /* 'PSN3' (rph added) */
#define PSN_N      8u
#define AIL_RAGE   0x10u
#define AIL_PSN    0x80u
typedef struct { u32 magic, battle, st[PSN_N], ph[PSN_N], dph[PSN_N], starts, cures, last, dmg_ok, dmg_skip, calls;
                 u32 rph[PSN_N], rcures, rlast; } PsnSt;
#define PSN ((PsnSt *)PSN_ADDR)
_Static_assert(AIL_ADDR + sizeof(Ail) <= PSN_ADDR, "Ail runs into PSN");
_Static_assert(PSN_ADDR + sizeof(PsnSt) <= 0x01F34C00u, "PSN runs into Arrows");
#define BAD_CHECK  0x002DC070u   /* (unit) -> 1 = this turn goes to state BAD */
#define PSN_CHECK  0x002DC130u   /* (unit) -> 1 = poison damage after this action */
#define ST_CLEAR   0x00300560u   /* (stats, bits) */

static void psn_sync(u32 B)
{
    if (PSN->magic != PSN_MAGIC || PSN->battle != B) {
        for (u32 i = 0; i < sizeof(PsnSt) / 4u; i++) ((volatile u32 *)PSN_ADDR)[i] = 0;
        PSN->magic = PSN_MAGIC; PSN->battle = B;
    }
}

/* forget one ailment's turn memory for a unit (bits: AIL_PSN and / or AIL_RAGE); the slot frees when both are gone */
__attribute__((noinline, minsize)) static void psn_forget(u32 st, u32 bits)
{
    if (PSN->magic != PSN_MAGIC) return;
    for (u32 i = 0; i < PSN_N; i++) if (PSN->st[i] == st) {
        if (bits & AIL_PSN) { PSN->ph[i] = 0; PSN->dph[i] = 0; }
        if (bits & AIL_RAGE) PSN->rph[i] = 0;
        if (!PSN->ph[i] && !PSN->dph[i] && !PSN->rph[i]) PSN->st[i] = 0;
    }
}

__attribute__((minsize)) u32 c_ailapp(u32 skill, u32 att, u32 tgt, u32 hit)
{
    u32 r = ((u32 (*)(u32, u32, u32, u32))APPLY)(skill, att, tgt, hit);
    u32 B = RD32(BATTLE_PTR);
    if ((r & 0xFFu) && ptr_ok(tgt) && (RD16(tgt) & 4u) && ptr_ok(B) && battle_key(B) == STREGA_KEY) {
        r &= ~0xFFu; STREGA_BLOCKS++;                      /* Takaya + Jin: no ailment lands (any skill, any base) */
    }
    if ((r & (AIL_PSN | AIL_RAGE)) && ptr_ok(tgt)) psn_forget(tgt, r);   /* fresh Poison / Rage: its turns start over */
    s32 b = low_bit8(r);
    if (b >= 0 && ptr_ok(tgt)) {
        ail_sync();
        AilEnt *en = ail_ent(tgt, 1);
        if (en && en->cnt[b] < 15u) en->cnt[b]++;
        AIL->lands++;
    }
    return r;
}

/* ---- buffs, SMT V style (user 2026-11-13, see the respective notes file) -----------------------------------------
 * Levels (stats +0x1C nibbles, k0 phys atk, k1 mag atk, k2 hit, k3 defense, k4 evasion) stack to +-3: tools/pturn.py
 * widens the clamp in the apply routine 0x00301230 (4 words). A "turn" = a side's Press Turn phase: when a side's
 * phase ends, the k0-k4 turn counters (stats +0x29 nibbles) of that side's units go +1, and at 3 the buff is cleared
 * (0x00301540). So a buff cast on the party counts its cast phase and ends with the party's 3rd phase; a debuff on
 * enemies lasts their next 3 phases. Re-applying resets the counter (vanilla apply). The vanilla per-unit-turn tick
 * (0x0029939C `jal 0x00302D40`, at each unit's own turn) is routed through c_tick, which keeps k0-k4 counters as they
 * were while Press Turn runs this battle (the other k - charges, shields, Rebellion - stay vanilla). */
#define BUF_GET   0x00300F60u     /* (stats, k) -> signed level */
#define BUF_CLEAR 0x00301540u     /* (stats, k) */
#define BUF_TICK  0x00302D40u     /* (stats): vanilla tick */

static int pt_live(u32 B) { return P->magic == PMAGIC && P->enable && ptr_ok(B) && B == P->battle && P->started && !P->vanilla; }

/* guardian Poison (see psn_sync above): stats of a guardian-battle enemy acting in its own phase, else 0 */
__attribute__((section(".text.tail"))) static u32 psn_unit(u32 unit)
{
    u32 B = RD32(BATTLE_PTR);
    PSN->calls++;                                         /* debug only (valid once psn_sync ran this battle) */
    if (!ptr_ok(unit) || !pt_live(B) || P->side != 1 || side_of(unit) != 1 || !guard_key(P->key) || ail_free(P->key))
        return 0;                                         /* ail_free: vanilla Poison */
    u32 st = stats_of(unit);
    if (!ptr_ok(st)) return 0;
    psn_sync(B);
    return st;
}

__attribute__((section(".text.tail"))) static s32 psn_slot(u32 st, int make)
{
    for (u32 i = 0; i < PSN_N; i++) if (PSN->st[i] == st) return (s32)i;
    if (!make) return -1;
    for (u32 i = 0; i < PSN_N; i++) if (!PSN->st[i]) {
        PSN->st[i] = st; PSN->ph[i] = 0; PSN->dph[i] = 0; PSN->rph[i] = 0; return (s32)i;
    }
    return -1;                                            /* table full (max 5 enemies): vanilla */
}

/* turn start (START / START HOME): BAD-state check of `unit` */
__attribute__((section(".text.tail"), minsize)) u32 c_psnst(u32 unit)
{
    u32 st = psn_unit(unit);
    if (st) {
        PSN->starts++;
        u32 s = RD32(st + 0xC);
        if (!(s & AIL_PSN)) psn_forget(st, AIL_PSN);
        if (!(s & AIL_RAGE)) psn_forget(st, AIL_RAGE);
        s32 k = (s & (AIL_PSN | AIL_RAGE)) ? psn_slot(st, 1) : -1;
        if (k >= 0 && (s & AIL_PSN)) {
            if (!PSN->ph[k]) PSN->ph[k] = P->phases;      /* first acting phase: keeps it */
            else if (PSN->ph[k] != P->phases) {           /* a later phase: Poison gone before it acts */
                ((void (*)(u32, u32))ST_CLEAR)(st, AIL_PSN);
                psn_forget(st, AIL_PSN);
                PSN->cures++; PSN->last = st;
            }
        }
        if (k >= 0 && (s & AIL_RAGE)) {
            if (!PSN->rph[k]) PSN->rph[k] = P->phases;    /* first acting phase: one enraged turn */
            else if (PSN->rph[k] != P->phases) {          /* a later phase: Rage gone before the BAD check */
                ((void (*)(u32, u32))ST_CLEAR)(st, AIL_RAGE);
                psn_forget(st, AIL_RAGE);
                PSN->rcures++; PSN->rlast = st;
            }
        }
    }
    return ((u32 (*)(u32))BAD_CHECK)(unit);
}

/* after an action: poison damage due? (once per enemy phase for a guardian) */
__attribute__((section(".text.tail"))) u32 c_psndmg(u32 unit)
{
    u32 r = ((u32 (*)(u32))PSN_CHECK)(unit);
    u32 st = r ? psn_unit(unit) : 0;
    if (!st) return r;
    s32 k = psn_slot(st, 1);
    if (k < 0) return r;
    if (PSN->dph[k] == P->phases) { PSN->dmg_skip++; return 0; }
    PSN->dph[k] = P->phases; PSN->dmg_ok++;
    return r;
}

/* Guardian Rage damage taken (user 2026-12-11: several allies hit the enraged guardian in one phase, too much):
 * the damage calc 0x00303130 multiplies damage by 3.0 when the TARGET's stats +0xC has Rage (0x10) (0x00303E7C ..
 * 0x00303E9C: lui v0,0x4040 / mtc1 / nop / mul.s f21,f21,f0). Those words become `jal pt_rage / daddu a0,s2,zero /
 * lw v1,0xC(s2)` (v1 is read again at 0x00303EA0) and the mul.s takes $f0 from here: x1.5 for an enemy target in a
 * guardian battle (guard_key, AIL_FREE keys too), else the vanilla x3. The attacker's own Rage (x1.5) stays. */
__attribute__((section(".text.tail"), minsize)) float c_rage(u32 st)
{
    u32 B = RD32(BATTLE_PTR);
    if (ptr_ok(st) && (RD16(st) & 4u) && P->magic == PMAGIC && P->enable && ptr_ok(B) && B == P->battle &&
        guard_key(P->key)) return 1.5f;
    return 3.f;
}

static u32 cnt_get(u32 st, u32 k) { u32 b = RD8(st + 0x29 + (k >> 1)); return (k & 1) ? b >> 4 : b & 0xFu; }
static void cnt_set(u32 st, u32 k, u32 v)
{
    u32 a = st + 0x29 + (k >> 1), b = RD8(a);
    WR8(a, (k & 1) ? ((b & 0x0Fu) | (v << 4)) : ((b & 0xF0u) | (v & 0xFu)));
}

static void buff_phase_end(u32 B, s32 side)
{
    for (int i = 0; i < P->nall; i++) {
        u32 u = P->all[i];
        if (side_of(u) != side || !alive(B, u)) continue;
        u32 st = stats_of(u);
        if (!ptr_ok(st)) continue;
        for (u32 k = 0; k <= 0xAu; k = (k == 4u) ? 0xAu : k + 1u) {     /* k0-k4 + Cadenza evasion k 0xA */
            if (!(RD32(st + 0x14) & (1u << k))) continue;
            u32 c = cnt_get(st, k) + 1;
            if (c >= 3) { ((void (*)(u32, u32))BUF_CLEAR)(st, k); P->buf_exp++; }
            else cnt_set(st, k, c);
        }
    }
    P->buf_ticks++;
}

void c_tick(u32 st)
{
    u32 B = RD32(BATTLE_PTR);
    if (!ptr_ok(st) || !pt_live(B)) { ((void (*)(u32))BUF_TICK)(st); return; }
    u32 b0 = RD8(st + 0x29), b1 = RD8(st + 0x2A), b2 = RD8(st + 0x2B), b5 = RD8(st + 0x2E);
    ((void (*)(u32))BUF_TICK)(st);
    WR8(st + 0x29, b0); WR8(st + 0x2A, b1); WR8(st + 0x2B, (RD8(st + 0x2B) & 0xF0u) | (b2 & 0x0Fu));
    WR8(st + 0x2E, (RD8(st + 0x2E) & 0xF0u) | (b5 & 0x0Fu));
}

/* Cadenza's "Evasion up" is not Sukukaja: own state k 0xA, read only in the hit roll (0x00309F68 getter, > 0 ->
   target's hit chance x 0.7 at gp-0x7F20). tools/pturn.py: 0x00309F68 `jal pt_eva`, the byte sign-extend at
   0x00309F70/74 -> nop, 0x00309F80 `lwc1 f0, -0x7F20(gp)` -> `mtc1 v0, f0`: c_eva returns the multiplier's float
   bits (0 = no evasion, the game's `blez v0` skips). */
u32 c_eva(u32 st, u32 k)
{
    s32 lv = (s32)(signed char)((u32 (*)(u32, u32))BUF_GET)(st, k);
    union { float f; u32 u; } r;
    P->eva_calls++;
    if (lv <= 0) return 0;
    if (lv > 3) lv = 3;
    float s = P->magic == PMAGIC && P->enable && P->s_eva > 0.f ? P->s_eva : 0.f;
    r.f = s > 0.f ? 1.f / (1.f + s * (float)lv) : 0.7f;
    return r.u;
}

/* ---- buff arrows on the target panel (user 2026-11-25; SMT V shows one small icon per stack) ------------------
 * The At / Df / Hit panel: states at ctx +0x6CC4/C8/CC (0 none, 1 up, 2 down; ctx = *(gp-0x49D0) = *0x007CE320,
 * set by 0x00244E80 from the vanilla "has" answers, AR->st recorded there by c_has), layout 0x00245EA0, drawn by
 * 0x00243150: per stat i it binds the sprite's texture (set 3 #0x11 up / #0x12 down, set 1 #0x41 dash) and draws the
 * 4-vertex quad at ctx +0x6FD0 + 0x100 i (Im2D vertices 0x40 bytes: x y z, +0x10 u v, +0x18 recipZ, +0x20 rgba
 * floats) as 2 triangles through *0x0096009C (verts, 4, i0, i1, i2; 5th arg in t0). The 1st call (0x002440B4) is
 * `jal pt_arrow`, the 2nd (0x002440D4) a nop: c_arrow draws the vanilla quad, or for an up / down state n = stacks
 * (1-3, from the levels: At k0/k1, Df k3, Hit k2/k4) copies scaled down and stepped along the arrow's diagonal;
 * they blink when that buff has 1 phase left (turn counter 2, expiry at 3: buff_phase_end). Tunables (0 = default)
 * in AR: scale (0.62), step (8 px; 4.5 overlapped, user 2026-11-25), blink period (32 frames), x offset (+5 px:
 * the 3-arrow trail touched the label on its left). */
typedef struct { u32 st; float scale, step; u32 period, draws, last; float xoff; } Arrows;
#define AR ((Arrows *)0x01F34C00u)
#define ARVB (PT_ADDR + 0x200u)                 /* VBUF: 4 vertices (pt_draw uses it later in the frame) */
void pt_tri(u32 verts, u32 i0, u32 i1, u32 i2);
static void quad_tris(u32 v) { pt_tri(v, 0u, 1u, 2u); pt_tri(v, 0u, 2u, 3u); }
__attribute__((minsize)) void c_arrow(u32 obj, u32 idx)
{
    u32 ctx = obj - 0x6FD0u - 0x100u * idx;
    u32 state = idx < 3u ? RD32(ctx + 0x6CC4u + 4u * idx) : 0u;
    u32 st = AR->st;
    if (P->magic != PMAGIC || !P->enable || !state || state > 2u || !ptr_ok(st)) { quad_tris(obj); return; }
    static const u8 KS[3][2] = { { 0u, 1u }, { 3u, 3u }, { 2u, 4u } };
    s32 dir = state == 1u ? 1 : -1, mag = 0;
    u32 cnt = 0;
    for (u32 j = 0; j < 2u; j++) {
        u32 k = KS[idx][j];
        s32 lv = (s32)(signed char)((u32 (*)(u32, u32))0x00300F60u)(st, k) * dir;
        if (lv > mag) { mag = lv; cnt = RD8(st + 0x29 + (k >> 1)); cnt = (k & 1u) ? cnt >> 4 : cnt & 0xFu; }
    }
    if (mag < 1) mag = 1;
    if (mag > 3) mag = 3;
    float sc = AR->scale > 0.f ? AR->scale : 0.62f, step = AR->step > 0.f ? AR->step : 8.f;
    float xo = RD32((u32)&AR->xoff) ? AR->xoff : 5.f;   /* bit test: a float != compare is not on the EE */
    u32 per = AR->period ? AR->period : 32u;
    float alpha = 1.f;
    if (cnt >= 2u) {                                 /* last phase: fade 1 -> 0.25 -> 1 */
        u32 t = RD32(FRAME_CTR_A) % per;
        float h = (float)per * 0.5f, k = (float)t < h ? (float)t / h : ((float)per - (float)t) / h;
        alpha = 1.f - 0.75f * k;
    }
    float cx = 0.f, cy = 0.f;
    for (u32 i = 0; i < 4u; i++) { cx += *(volatile float *)(obj + 0x40u * i); cy += *(volatile float *)(obj + 0x40u * i + 4u); }
    cx *= 0.25f; cy *= 0.25f; cx += xo;
    float dy = state == 1u ? -step : step;           /* up arrow points up-right, down arrow down-right */
    for (s32 n = 0; n < mag; n++) {
        float o = (float)n - 0.5f * (float)(mag - 1);
        for (u32 i = 0; i < 4u; i++) {
            u32 src = obj + 0x40u * i, dst = ARVB + 0x40u * i;
            for (u32 w = 0; w < 0x40u; w += 4u) WR32(dst + w, RD32(src + w));
            float x = *(volatile float *)src, y = *(volatile float *)(src + 4u);
            *(volatile float *)dst = cx + (x - cx) * sc + o * step;
            *(volatile float *)(dst + 4u) = cy + (y - cy) * sc + o * dy;
            *(volatile float *)(dst + 0x2Cu) = *(volatile float *)(src + 0x2Cu) * alpha;
        }
        quad_tris(ARVB);
    }
    AR->draws++; AR->last = idx | state << 4 | (u32)mag << 8 | cnt << 12;
}

/* "Already affected" check 0x00301CA0(stats, effect mask) (user 2026-11-17: Sukunda on a boss stayed at -1).
 * Vanilla tests the mask bits in ascending order and returns for the first set one; bits 0x1..0x200 = k0-k4 (even bit
 * = -kaja: level > 0, odd = -nda: level < 0). The skill result / AI / script checks (0x002E4604 "all targets
 * already have it" -> no effect, 0x002DA5xx AI, 0x002C9D4C...) thus refused a 2nd cast although the apply cap is +-3.
 * Hooked at its entry (`j pt_has`): for those bits "affected" now means the cap (+-3). The battle status icons
 * (callers 0x00244F3C..0x00245090: icon shown at any level) keep the vanilla answer. Other masks -> pt_has_orig. */
#define HAS_ICON_LO 0x00244F00u
#define HAS_ICON_HI 0x002450A0u
/* Refresh at the cap (user 2026-11-25: Masukunda at -3 showed "Already in effect"): the skill result checks
 * 0x002E4520 (action start, called from 0x0028C590: every target affected -> code 3 / 5 = the message), 0x002E47A0
 * and 0x002E4910 (per target in the damage fn 0x002D6620: affected -> the effect mask is not applied, 0x002D6DA0) now
 * never see a k0-k4 level as "affected": the cast goes through, the apply 0x00301230 clamps the level at +-3 and resets
 * the turn counter (= all stacks back to 3 turns). The AI checks (0x002DA5xx, 0x002C...) keep the +-3 answer, so
 * enemies do not burn turns refreshing a maxed buff. */
#define HAS_RES_LO  0x002E4520u
#define HAS_RES_HI  0x002E4A20u
/* Dekaja / Dekunda with nothing to remove (user 2026-12-10: "Not necessary" on screen, the count reset never ran):
 * vanilla has(st, 0x1000 / 0x2000) = 1 when no buff (Dekaja) / debuff (Dekunda) level is set, so the action start
 * (0x002E4604 -> code 5 "Not necessary") refused the cast and the per-target checks (0x002E4874 / 0x002E49C0) skipped
 * the effect, i.e. pt_dekx in its apply branch never ran. In those skill-result checks a target with SMT V ailment
 * counts now counts as "something to remove" (AI script checks keep the vanilla answer: enemies do not cast it for
 * this). Ailment-free fights keep vanilla (their counts do nothing). ail_ent is noinline now (5 callers: inlined
 * it pushed pturn past the heal shadow). */
__attribute__((noinline, minsize)) static int ail_has_cnt(u32 st)
{
    u32 B = RD32(BATTLE_PTR);
    if (AIL->magic != AIL_MAGIC || AIL->battle != B || !ptr_ok(B) || ail_free(battle_key(B))) return 0;
    AilEnt *en = ail_ent(st, 0);
    if (en) for (u32 b = 0; b < 8u; b++) if (en->cnt[b]) return 1;
    return 0;
}

u32 pt_has_orig(u32 st, u32 mask);
__attribute__((minsize)) u32 c_has(u32 st, u32 mask, u32 ra)
{
    u32 low = mask & 0x3FFu;
    if (ra >= HAS_ICON_LO && ra < HAS_ICON_HI) AR->st = st;          /* the unit the At/Df/Hit panel shows */
    if (!(mask & 0xFFFu) && (mask & 0x3000u) && ra >= HAS_RES_LO && ra < HAS_RES_HI && ptr_ok(st) &&
        P->magic == PMAGIC && P->enable && ail_has_cnt(st)) return 0;
    if (!low || !ptr_ok(st) || P->magic != PMAGIC || !P->enable || (ra >= HAS_ICON_LO && ra < HAS_ICON_HI))
        return pt_has_orig(st, mask);
    if (ra >= HAS_RES_LO && ra < HAS_RES_HI) return 0;
    u32 b = 0;
    while (!(low & (1u << b))) b++;
    s32 lv = (s32)(signed char)((u32 (*)(u32, u32))BUF_GET)(st, b >> 1);
    (*(volatile u32 *)(PT_ADDR + 0x3F4u))++;          /* debug: has_calls (after TFLOOR +0x3F0) */
    return (b & 1u) ? (lv <= -3) : (lv >= 3);
}

/* 1 + step x level for a good level, 1 / (1 + step x |level|) for a bad one (a debuff on one side = the same buff
   on the other side) */
static float gain(s32 lv, float s) { return lv >= 0 ? 1.f + s * (float)lv : 1.f / (1.f - s * (float)lv); }

/* replaces 0x00301880(stats, k) -> float (vanilla: byte table 0x008D3B60, levels -1..1 only, x1.9 charges) */
float c_mult(u32 st, u32 k)
{
    k &= 0xFFu;
    if (k >= 0x11u) return (k == 0x13u || k == 0x14u) && (RD32(st + 0x14) & (1u << k)) ? 1.9f : 1.f;
    s32 lv = (s32)(signed char)((u32 (*)(u32, u32))BUF_GET)(st, k);
    if (lv > 3) lv = 3;
    if (lv < -3) lv = -3;
    int on = P->magic == PMAGIC && P->enable;
    float sa = on && P->s_atk > 0.f ? P->s_atk : 0.25f, sd = on && P->s_def > 0.f ? P->s_def : 0.25f;
    float sh = on && P->s_hit > 0.f ? P->s_hit : 0.10f;
    switch (k) {
    case 0: return gain(lv, sa) * ((RD32(st + 0x14) & 0x80000u) ? 1.9f : 1.f);    /* + Power Charge */
    case 1: return gain(lv, sa) * ((RD32(st + 0x14) & 0x100000u) ? 1.9f : 1.f);   /* + Mind Charge */
    case 2: return 1.f / gain(lv, sh);          /* hit: vanilla table read backwards (+1 -> 0.9) */
    case 3: return 1.f / gain(lv, sd);          /* defense: damage taken */
    case 4: return gain(lv, sh);                /* evasion */
    }
    return 1.f;
}

/* A pick that did not start a turn (2026-11-24, Dragon Eye on Jin): the game's pick (0x0029AE40) starts the head
   unit's turn only when its state word +0xC is 1; the SAME unit just after its own action is not ready yet, so the
   pick returns with the "pick due" bit (battle +0x248 bit 8) still set and is called again next frame. That repeat
   was scored as an action with no target (R_NORMAL) and spent an icon (Jin: 4 icons -> 3 at once, and his last icon
   thrown away). Now: after the game's pick, bit 8 still set = no turn started -> the next call re-picks the same
   unit, nothing scored. Party phases never hit it (a different member each pick). */
#define PICK_RETRY   (*(volatile u32 *)(PT_ADDR + 0x3A8u))
#define PICK_RETRIES (*(volatile u32 *)(PT_ADDR + 0x3ACu))
static int unit_ok(u32 u) { u32 s = stats_of(u); return ptr_ok(s) && !(RD32(s + 0xC) & 0x00080000u); }

__attribute__((minsize)) void c_pick(void)
{
    u32 B = RD32(BATTLE_PTR);
    int picked = 0;
    if (P->magic == PMAGIC && P->enable && ptr_ok(B)) {
        if (B != P->battle) {           /* tools/pturn.py zeroes P->battle in free roam: B repeats */
            P->battle = B; P->started = 0; P->nall = 0; P->last = 0;
            for (int i = 0; i < NU; i++) P->hit[i][0] = P->hit[i][1] = P->hit[i][2] = 0;
            P->key = battle_key(B);
            /* the final Nyx (0x1AD, scripted: AI_Nyx2's fixed Death cycle, the sequence after its 2nd action, Great
               Seal ends it) keeps vanilla turns (user 2026-11-25); in code, so savestates' old Pt lists follow too */
            P->vanilla = listed(P->key, P->except, P->except_n, 16) || P->key == NYX_FINAL_KEY;
            /* every guardian (guard_key: the list OR flags 0x118A): The Answer's Abyss guardians 0x1EB-0x1F6 carry
               0x118A but are not in the Journey list, so the list alone let them win the roll (0x1EC, 2026-12-08) */
            P->pfirst = guard_key(P->key);
            RED->on = RED->key && RED->key == P->key;     /* Red Shadow armed by fpcam for this encounter */
            if (RED->on) RED->battles++;
            RED->key = 0;
            u32 off = DE->magic == DE_MAGIC ? DE->off : 0u, casts = DE->magic == DE_MAGIC ? DE->casts : 0u;
            DE->magic = DE_MAGIC; DE->boss = 0; DE->pending = 0; DE->cast = 0; DE->anim = 0;
            DE->off = off; DE->casts = casts; DE->battle_ok = de_battle(P->key);
            if (DE->battle_ok) de_setup();
            boss_ai_patch();
            HM->forced = 0; HM->hp0 = 0;
            SW_UNIT = 0; DK_PENDING = 0; TK_STAGE = 0;
            PICK_RETRY = 0;
            ESC_LAST = RD16(B + 0xB9Eu);
        }
        ail_dead_reset(B);                /* SMT V ailments: a dead target's counts start over */
        hermit_break(B);                  /* Hermit: enough damage breaks its charge */
        u16 f = RD16(B + 0x248);
        if (!P->vanilla && (f & 1u) && (f & 8u) && !(RD32(B + 0xC) & 0x00080000u) && RD32(B + 0x284) == 0u) {
            note_units(B);
            u32 next = 0;
            if (!P->started) {
                P->started = 1;
                score_action(B, 0);               /* clear stale per-target fields */
                u32 mo = P->moon;
                P->dbg[6] = mo;
                int moon = (mo & 0x100u) && !P->pfirst && P->key != REAPER_ID && !boss_battle(P->key);
                if (moon && (mo & 15u) == 0u) moon_ailments(B);              /* DIM MOON */
                int efirst = moon && (mo & 15u) == 8u;                       /* BRIGHT MOON */
                /* outside Tartarus (no moon word: tools/pturn.py writes it only while roaming a Tartarus floor) the
                   party always opens: full moon bosses etc. (user 2026-11-17). Tartarus: agility, guardians, moon. */
                int tart = (mo & 0x100u) != 0u;
                start_phase(B, !RED->on && (efirst || (tart && !P->pfirst && !party_opens(B))) ? 1 : 0);
                if (!P->norder) start_phase(B, P->side ^ 1);
            } else if (PICK_RETRY && ptr_ok(P->last) && unit_ok(P->last)) {
                next = P->last;                   /* last pick started no turn: same unit again, nothing scored */
                PICK_RETRIES++;
            } else {
                u32 r = score_action(B, ail_only(P->last));
                /* Wait (unit +0x6C == 7, kept after the action; 1 = Attack) costs half: a full icon becomes a Press
                   Turn, or a Press Turn is spent when no full one is left (user rule 2026-11-08) */
                if (r == R_NORMAL && ptr_ok(P->last) && RD16(P->last + 0x6C) == 7u) r = R_HALF;
                if (P->side == 0 && RD16(B + 0xB9Eu) != (u16)ESC_LAST) { r = R_ALL; ESC_FAILS++; }  /* failed escape */
                P->last_result = r;
                spend(r);
                /* a Dragon Eye that no strategy committed (+0x6C/+0x6E still say it after the action): icons anyway */
                if (DE->magic == DE_MAGIC && !DE->cast && DE->pending && P->last == DE->boss && ptr_ok(P->last) &&
                    RD16(P->last + 0x6C) == 2u && RD16(P->last + 0x6E) == DE_SKILL) { DE->cast = 4u; DE->pending = 0; }
                if (DE->magic == DE_MAGIC && DE->cast) {        /* Dragon Eye cast: the phase now has 4 icons */
                    u32 st = stats_of(DE->boss);
                    if (st && (DE->cast & 2u)) WR32(st + 0x14, RD32(st + 0x14) | (1u << DE_CHARGE_K));  /* its own */
                    else if (st && (DE->cast & 1u)) ((void (*)(u32, u32))0x00301540u)(st, DE_CHARGE_K);
                    DE->cast = 0; DE->casts++;
                    /* 4 HALF icons (user 2026-11-25): at most 4 actions, weakness hits add nothing (Jin acted 8
                       times on Aigis with 4 full ones); misses / Nulls / repels still cost as usual */
                    P->full = 0; P->half = (s32)de_icons(); P->icons_max = (s32)de_icons();   /* Beast Eye: 2 */
                    DE->anim = RD32(FRAME_CTR_A) | 1u;
                    press_turn_sound();
                } else if (DE->magic == DE_MAGIC && DE->pending && P->last == DE->boss) {
                    DE->pending = 0;                  /* acted without the swap (no strategy call): as usual */
                }
            }
            ESC_LAST = RD16(B + 0xB9Eu);
            if (!next && P->full + P->half > 0) next = next_member(B);
            if (!next) {                          /* icons gone or side wiped: other side's phase */
                buff_phase_end(B, P->side);
                start_phase(B, P->side ^ 1);
                next = next_member(B);
                if (!next) { start_phase(B, P->side ^ 1); next = next_member(B); }
            }
            if (next) {
                put_first(B, next);
                retarget_cam(B, next);
                WR16(B + 0x248, RD16(B + 0x248) & ~2u);   /* no per-round re-roll of the order */
                P->last = next;
                P->picks++;
                picked = 1;
            }
        }
    }
    ((void (*)(void))ORIG_PICK)();
    if (picked) PICK_RETRY = (RD16(B + 0x248) & 8u) ? 1u : 0u;   /* still due: the turn did not start */
}

/* ---- HUD: press turn icons ------------------------------------------------------------------------------
 * Drawn from the "2D Draw Pre End" task (fn 0x00198B10, hooked by tools/pturn.py: task record +0x34 -> pt_draw),
 * i.e. after the battle panels / command menus, with RenderWare Im2D (RwGlobals 0x00960070: +0 current camera,
 * +0x18 near screen z, +0x20 RenderStateSet, +0x24 RenderStateGet, +0x30 Im2DRenderPrimitive). Vertex = 0x40 bytes:
 * +0 x, +4 y, +8 z, +0x18 recipZ, +0x20..+0x2C r g b a (floats 0..255) (layout copied from the game's own 2D code
 * at 0x00100230). Our own shape: a pistol silhouette (4 quads) with a coloured glow (8 offset copies), blue for
 * the party and red for enemies; a Press Turn (half) icon pulses. */
#define RWG            0x00960070u
#define FRAME_CTR      0x007B2638u
#define PRE_END_FN     0x00198B10u
#define VBUF           (PT_ADDR + 0x200u)

typedef struct { float x0, y0, x1, y1, x2, y2, x3, y3; } Quad;   /* tristrip order: 0 1 2 3 */
/* pistol, 43 x 27 design units, muzzle to the right (tristrip quads: top-left, bottom-left, top-right, bottom-right) */
#define NQ 7
static const Quad GUN[NQ] = {
    { 4.f, 0.f, 4.f, 7.f, 40.f, 0.f, 40.f, 7.f },      /* slide */
    { 40.f, 1.f, 40.f, 5.f, 43.f, 1.f, 43.f, 5.f },    /* muzzle */
    { 2.f, -3.f, 2.f, 0.f, 8.f, -3.f, 8.f, 0.f },      /* hammer */
    { 4.f, 7.f, 0.f, 24.f, 14.f, 7.f, 10.f, 24.f },    /* grip, slanted back */
    { 14.f, 13.f, 14.f, 15.f, 25.f, 13.f, 25.f, 15.f },/* trigger guard, bottom */
    { 23.f, 7.f, 23.f, 15.f, 25.f, 7.f, 25.f, 15.f },  /* trigger guard, front */
    { 17.f, 7.f, 16.f, 12.f, 19.f, 7.f, 18.f, 12.f },  /* trigger */
};

static void quad(const Quad *q, float ox, float oy, float sc, float r, float g, float b, float a, float cs, float sn)
{
    u32 cam = RD32(RWG);
    float z = *(volatile float *)(RWG + 0x18);
    float rz = 1.0f;
    if (ptr_ok(cam)) { float nearp = *(volatile float *)(cam + 0x80); if (nearp > 0.0f) rz = 1.0f / nearp; }
    const float *p = &q->x0;
    for (int i = 0; i < 4; i++) {
        volatile float *v = (volatile float *)(VBUF + 0x40u * i);
        for (int k = 0; k < 16; k++) v[k] = 0.0f;
        float dx = (p[2 * i] - 21.5f) * sc, dy = (p[2 * i + 1] - 10.5f) * sc;   /* about the icon centre */
        v[0] = ox + 21.5f * sc + dx * cs + dy * sn; v[1] = oy + 10.5f * sc - dx * sn + dy * cs; v[2] = z; v[6] = rz;
        v[8] = r; v[9] = g; v[10] = b; v[11] = a;
    }
    ((void (*)(u32, u32, u32))RD32(RWG + 0x30))(4u, VBUF, 4u);   /* rwPRIMTYPETRISTRIP */
}

static void gun_a(float x, float y, float sc, float gr, float gg, float gb, float ga, float w, float cs, float sn, float sa);
static void gun(float x, float y, float sc, float gr, float gg, float gb, float ga, float w, float cs, float sn)
{
    gun_a(x, y, sc, gr, gg, gb, ga, w, cs, sn, 255.f);
}
static void gun_a(float x, float y, float sc, float gr, float gg, float gb, float ga, float w, float cs, float sn, float sa)
{
    static const float D[8][2] = { {-1.f, 0.f}, {1.f, 0.f}, {0.f, -1.f}, {0.f, 1.f},
                                   {-0.7f, -0.7f}, {0.7f, -0.7f}, {-0.7f, 0.7f}, {0.7f, 0.7f} };
    for (int d = 0; d < 8; d++)
        for (int q = 0; q < NQ; q++) quad(&GUN[q], x + D[d][0] * w, y + D[d][1] * w, sc, gr, gg, gb, ga, cs, sn);
    for (int q = 0; q < NQ; q++) quad(&GUN[q], x, y, sc, 18.f, 18.f, 26.f, sa, cs, sn);      /* dark silhouette */
}

static void rs_set(u32 st, u32 v) { ((void (*)(u32, u32))RD32(RWG + 0x20))(st, v); }
static u32 rs_get(u32 st) { u32 v = 0; ((void (*)(u32, u32 *))RD32(RWG + 0x24))(st, &v); return v; }

/* ---- buff stacks next to the party portraits (user 2026-11-25; buff skills on allies have no target panel) --------
 * Party HUD: two contexts with the same member blocks, the one on screen has ctx +0 bit 1 set: *0x007CE2F4 (blocks
 * from +0x20; the one seen live) or *0x007CE2EC (= gp-0x4A04, drawn by 0x002095A0; blocks from +0x4780). Member k
 * (HUD order, top to bottom): block + 0x1690 k: -0xC u16 character id (= unit info +0xA4), +0 HP, +4 SP shown; its
 * portrait quad at +0x20 (vertex 0 = top-left, x 506 / y 19 for member 0; the acting member slides 30 px left). Per stat
 * with a level (At k0/k1, Df k3, Hit k2/k4; the largest |level| gives the direction) one row left of the portrait:
 * the panel's lit label (texture set 1: #0x3B At, #0x3D Df, #0x3F Hit) and n arrows (set 3: #0x11 up, #0x12 down),
 * same stepping / blink rule as the target panel (c_arrow). Sprites through the game's helpers: 0x0021C3F0 set,
 * 0x0021CCA0 sprite (+0xC w, +0x10 h), 0x0021D3B0 init quad (uv, z, recipZ, colour), 0x0021D8E0 place {x,y,w,h},
 * 0x0021CCE0 raster. Tunables (0 = default) at 0x01F34C40. */
typedef struct { float ox, oy, rowh, lsc, asc, step; u32 draws, last; } PBuf;
#define PB ((PBuf *)0x01F34C40u)
static float fdef(volatile float *p, float d) { return RD32((u32)p) ? *p : d; }
static void spr_draw(u32 set, u32 idx, float x, float y, float sc, float alpha)
{
    u32 sp = ((u32 (*)(u32, u32))0x0021CCA0u)(set, idx);
    if (!ptr_ok(sp)) return;
    ((void (*)(u32, u32))0x0021D3B0u)(ARVB, sp);
    volatile float rc[4];
    rc[0] = x; rc[1] = y; rc[2] = (float)(s32)RD32(sp + 0xC) * sc; rc[3] = (float)(s32)RD32(sp + 0x10) * sc;
    ((void (*)(u32, u32))0x0021D8E0u)(ARVB, (u32)rc);
    for (u32 i = 0; i < 4u; i++) *(volatile float *)(ARVB + 0x40u * i + 0x2Cu) = 255.f * alpha;
    rs_set(1u, ((u32 (*)(u32))0x0021CCE0u)(sp));
    quad_tris(ARVB);
}
__attribute__((minsize)) static void draw_party_buffs(void)
{
    u32 B = RD32(BATTLE_PTR), ctx = RD32(0x007CE2F4u), base = 0x20u;
    if (!ptr_ok(ctx) || !(RD32(ctx) & 1u)) { ctx = RD32(0x007CE2ECu); base = 0x4780u; }
    if (!ptr_ok(ctx) || !(RD32(ctx) & 1u) || !ptr_ok(B)) return;
    u32 hA = ((u32 (*)(u32))0x0021C3F0u)(1u), hB = ((u32 (*)(u32))0x0021C3F0u)(3u);
    if (!ptr_ok(hA) || !ptr_ok(hB)) return;
    float ox = fdef(&PB->ox, -50.f), oy = fdef(&PB->oy, 20.f), rowh = fdef(&PB->rowh, 18.f);
    float lsc = fdef(&PB->lsc, 0.55f), asc = fdef(&PB->asc, 0.55f), step = fdef(&PB->step, 6.f);
    u32 per = AR->period ? AR->period : 32u, t = RD32(FRAME_CTR_A) % per;
    float h = (float)per * 0.5f, kb = (float)t < h ? (float)t / h : ((float)per - (float)t) / h;
    static const u8 KS[3][2] = { { 0u, 1u }, { 3u, 3u }, { 2u, 4u } };
    for (u32 m = 0; m < 4u; m++) {
        u32 blk = ctx + base + 0x1690u * m, id = RD16(blk - 0xCu), st = 0;
        if (!id) continue;
        for (int i = 0; i < P->nall; i++) {
            u32 u = P->all[i], a = RD32(u + 0x30);
            if (side_of(u) == 0 && ptr_ok(a) && RD16(a + 0xA4) == id) { st = RD32(a + 0xA2C); break; }
        }
        if (!ptr_ok(st)) continue;
        float px = *(volatile float *)(blk + 0x20u), py = *(volatile float *)(blk + 0x24u);
        for (u32 s = 0; s < 3u; s++) {
            s32 best = 0; u32 cnt = 0;
            for (u32 j = 0; j < 2u; j++) {
                u32 k = KS[s][j];
                s32 lv = (s32)(signed char)((u32 (*)(u32, u32))0x00300F60u)(st, k);
                if ((lv < 0 ? -lv : lv) > (best < 0 ? -best : best)) {
                    best = lv; cnt = RD8(st + 0x29 + (k >> 1)); cnt = (k & 1u) ? cnt >> 4 : cnt & 0xFu;
                }
            }
            if (!best) continue;
            s32 n = best < 0 ? -best : best;
            if (n > 3) n = 3;
            float al = cnt >= 2u ? 1.f - 0.75f * kb : 1.f;
            float x = px + ox, y = py + oy + rowh * (float)s;
            spr_draw(hA, 0x3Bu + 2u * s, x, y, lsc, al);
            float ax = x + 17.f, dy = best > 0 ? -step : step;
            for (s32 i = 0; i < n; i++)
                spr_draw(hB, best > 0 ? 0x11u : 0x12u, ax + step * (float)i, y + dy * ((float)i - 0.5f * (float)(n - 1)), asc, al);
            PB->last = m | s << 4 | (u32)n << 8 | cnt << 12;
        }
    }
    PB->draws++;
}

static void draw_icons(void)
{
    u32 B = RD32(BATTLE_PTR);
    if (P->magic != PMAGIC || !P->enable || P->vanilla || !P->started || B != P->battle || !ptr_ok(B)) return;
    if (!(RD16(B + 0x248) & 1u)) return;          /* battle running (0 on the result screens) */
    if (!ptr_ok(RD32(RWG)) || !ptr_ok(RD32(RWG + 0x30))) return;
    s32 full = P->full, half = P->half;
    if (full < 0) full = 0;
    if (half < 0) half = 0;
    u32 now = RD32(FRAME_CTR), anims = 0;
    for (u32 i = 0; i < ANIM_N; i++) if (AN[i].start && now - AN[i].start < ANIM_FRAMES) anims++;
    static const u32 STATES[6] = { 1u, 6u, 8u, 10u, 11u, 12u };   /* raster, ztest, zwrite, src, dst, valpha */
    u32 save[6];
    for (int i = 0; i < 6; i++) save[i] = rs_get(STATES[i]);
    rs_set(6u, 0u); rs_set(8u, 0u); rs_set(10u, 5u); rs_set(11u, 6u); rs_set(12u, 1u);
    draw_party_buffs();                              /* textured: sets the raster itself */
    rs_set(1u, 0u);
    if (full + half <= 0 && !anims) { for (int i = 0; i < 6; i++) rs_set(STATES[i], save[i]); return; }
    float sc = P->scale > 0.0f ? P->scale : 1.0f;
    float step = 52.0f * sc;
    float x = P->hud_x, y = P->hud_y;
    if (x < 0.0f) x = 320.0f - 0.5f * (step * (float)(full + half) - 9.0f * sc);   /* < 0: centred row */
    for (u32 i = 0; i < ANIM_N; i++) {               /* spent icons: spin half a turn, shrink, fade */
        u32 a = now - AN[i].start;
        if (!AN[i].start || a >= ANIM_FRAMES) continue;
        float k = (float)a / (float)ANIM_FRAMES, inv = 1.0f - k;
        float s2 = sc * inv;
        if (s2 < 0.02f) continue;
        /* rotation k * pi: cos/sin by a 4th-order fit on [0, pi] */
        float th = 3.14159265f * k, t2 = th * th;
        float sn = th * (1.0f - t2 / 6.0f + t2 * t2 / 120.0f - t2 * t2 * t2 / 5040.0f);
        float cs = 1.0f - t2 / 2.0f + t2 * t2 / 24.0f - t2 * t2 * t2 / 720.0f + t2 * t2 * t2 * t2 / 40320.0f;
        int en = AN[i].side & 1u;
        float ar = en ? 255.f : 40.f, ag = en ? 40.f : 140.f, ab = en ? 40.f : 255.f;
        float px = x + step * (float)AN[i].slot + (sc - s2) * 21.5f, py = y + (sc - s2) * 10.5f;
        gun_a(px, py, s2, ar, ag, ab, 170.f * inv, 2.2f * inv, cs, sn, 255.f * inv);
    }
    /* heartbeat (user's Nocturne reference, pressturnexample.gif): sharp swell over 5 frames, slower fade over 20,
       rest; every 40 frames */
    u32 t = RD32(FRAME_CTR) % 40u;
    float pulse = t < 5u ? (float)t / 5.0f : (t < 25u ? 1.0f - (float)(t - 5u) / 20.0f : 0.0f);
    int enemy = P->side & 1;
    float gr = enemy ? 255.f : 40.f, gg = enemy ? 40.f : 140.f, gb = enemy ? 40.f : 255.f;
    s32 n = 0;
    /* Dragon Eye: the 4 new icons pop in one by one (7 frames apart), each from 1.8x to 1x with a fading gold halo */
    u32 dea = (DE->magic == DE_MAGIC && DE->anim && enemy) ? now - DE->anim : 0xFFFFFFFFu;
    for (s32 i = 0; i < full; i++, n++) {
        if (dea < DE_ANIM_FRAMES) {
            s32 tt = (s32)dea - 7 * i;
            if (tt < 0) continue;                                    /* not popped in yet */
            if (tt < 10) {
                float p = (float)tt / 10.0f, s1 = sc * (1.8f - 0.8f * p);
                float px = x + step * n - (s1 - sc) * 21.5f, py = y - (s1 - sc) * 10.5f;
                gun(px, py, s1, 255.f, 200.f, 80.f, 200.f * (1.0f - p), 6.0f + 8.0f * (1.0f - p), 1.0f, 0.0f);
                gun(px, py, s1, gr, gg, gb, 170.f, 2.2f, 1.0f, 0.0f);
                continue;
            }
        }
        gun(x + step * n, y, sc, gr, gg, gb, 170.f, 2.2f, 1.0f, 0.0f);
    }
    for (s32 i = 0; i < half; i++, n++) {                         /* Press Turns: tilted 20 deg up, palpitating */
        if (dea < DE_ANIM_FRAMES) {                               /* Dragon Eye pop-in (its icons are half ones) */
            s32 tt = (s32)dea - 7 * n;
            if (tt < 0) continue;
            if (tt < 10) {
                float p = (float)tt / 10.0f, s1 = sc * (1.8f - 0.8f * p);
                float px = x + step * n - (s1 - sc) * 21.5f, py = y - (s1 - sc) * 10.5f;
                gun(px, py, s1, 255.f, 200.f, 80.f, 200.f * (1.0f - p), 6.0f + 8.0f * (1.0f - p), 0.9397f, 0.3420f);
                gun(px, py, s1, gr, gg, gb, 170.f, 2.2f, 0.9397f, 0.3420f);
                continue;
            }
        }
        float s2 = sc * (1.0f + 0.15f * pulse);
        float px = x + step * n - (s2 - sc) * 21.5f, py = y - (s2 - sc) * 10.5f;   /* grow about the centre */
        gun(px, py, s2, gr, gg, gb, 25.f * pulse, 4.0f + 5.0f * pulse, 0.9397f, 0.3420f);      /* soft halo */
        gun(px, py, s2, gr, gg, gb, 90.f + 165.f * pulse, 1.8f + 2.7f * pulse, 0.9397f, 0.3420f);
    }
    for (int i = 0; i < 6; i++) rs_set(STATES[i], save[i]);
    P->draws++;
}

/* ---- top right day panel off in Tartarus (user 2026-11-13) -------------------------------------------------
 * fpcam hides the "H_DayPartsDraw" task only once it is installed, so after every battle / teleporter load the old
 * panel showed for a moment. tools/pturn.py patches the function entry 0x00183410 (addiu sp,-0x50 / sd ra,0x30(sp))
 * with `j pt_day; nop`: return 0 (nothing drawn) in the Dark Hour on a Tartarus floor (field major 21..26, or 0 =
 * the stairs case of fpcam.field_id) except 4/20 (day 15) and the block dead ends (21/50); else replay the two
 * entry words and continue at 0x00183418. Pure asm: only t0/t1 (the task loop keeps nothing there). */
__asm__(".section .text\n.globl pt_day\n.type pt_day, @function\n.set noreorder\n.set noat\npt_day:\n"
        "lui $t0, 0x0084\nlhu $t1, -0x9864($t0)\n"          /* day  0x0083679C */
        "addiu $t1, $t1, -15\nbeqz $t1, 1f\nnop\n"
        "lhu $t1, -0x9862($t0)\n"                             /* time 0x0083679E */
        "addiu $t1, $t1, -8\nbnez $t1, 1f\nnop\n"
        "lui $t0, 0x0087\nlhu $t1, -0x5040($t0)\n"          /* field major 0x0086AFC0 */
        "beqz $t1, 3f\nnop\n"
        "addiu $t1, $t1, -21\nsltiu $t1, $t1, 6\nbeqz $t1, 1f\nnop\n"
        "lhu $t1, -0x5040($t0)\naddiu $t1, $t1, -21\nbnez $t1, 2f\nnop\n"
        "lhu $t1, -0x503E($t0)\naddiu $t1, $t1, -50\nbeqz $t1, 1f\nnop\n"   /* 21/50 Thebel dead end: vanilla */
        "b 2f\nnop\n"
        /* field major 0: a Tartarus stairs change, OR a memory-card load / any field load in the Dark Hour.
           Hide only when the keeper saw a Tartarus floor (TFLOOR = Pt +0x3F0, tools/pturn.py keep): a memory-card
           load into Tartarus waits for this task, and returning 0 there hung it on a black screen (2026-11-17). */
        "3:\nlui $t0, 0x01F3\nlw $t1, 0x43F0($t0)\nbeqz $t1, 1f\nnop\n"
        "2:\njr $ra\nmove $v0, $zero\n"
        "1:\naddiu $sp, $sp, -0x50\nsw $ra, 0x30($sp)\nsw $zero, 0x34($sp)\nj 0x00183418\nnop\n"   /* = sd ra (ra < 2 GB) */
        ".set at\n.set reorder\n.previous\n");
void pt_day(void);

/* ---- the Hanged Man's fall (fight 0x1A8, 11/3; user 2026-12-04) ------------------------------------------------
 * Vanilla: the last Hanged Statue's death sequence (0x002F0EA0, queued by the death handler 0x002FA870 for enemies
 * 0x116-0x118) queues the boss's fall 0x002F12F0.. `la a0, 0x002EFDB0` + 0x0027F410 (battle +0xB54 = 1, unit +0x1A |=
 * 8, stats |= DOWN through 0x003004F0) -> the scripted "enemy's down" All-out prompt; rise = 0x002EFD20 (+0xB54 = 0).
 * Now that `la` points to pt_hfall: the game's fall without DOWN, one stack of -1 on k0-k4 (attack, magic, hit, defense, evasion) through the buff
 * apply 0x00301230 (cap -3, re-apply resets the duration), a banner "All stats dropped!" ~2 s, no DOWN; each fall
 * adds a stack. The once-per-battle navigator line after the fall (0x002F13A4 `beqz fp` -> `b`) is skipped. */
#define HF ((volatile u32 *)0x01F34CD0u)   /* {banner start frame | 1, falls, last stats} (after the Strega counter) */
_Static_assert(0x01F34CD0u + 12u <= 0x01F34CE0u, "HF runs into RedSt");
#define HF_FRAMES 110u
/* the game's fall is still needed (user 2026-12-04, live: without it the boss stayed up, untargetable): c_hfall runs
   it, then clears only DOWN (0x00300560, as the rise does). He rises again when his grounded AI rolls Summon 307
   (FUNCTION_0143 -> 0x002EFCD0 -> sequence 0x002F05F0, which queues the rise 0x002EFD20), as in vanilla. */
#define HF_FALL 0x002EFDB0u
__attribute__((minsize)) u32 c_hfall(u32 info)
{
    u32 st = ptr_ok(info) ? RD32(info + 0xA2Cu) : 0u;
    if (!ptr_ok(st)) return 1u;
    ((u32 (*)(u32))HF_FALL)(info);                                   /* grounded + targetable (+0xB54, +0x1A |= 8) */
    ((void (*)(u32, u32))0x00300560u)(st, 0x00100000u);              /* ...but not DOWN: no All-out prompt */
    for (u32 k = 0; k <= 4u; k++) ((void (*)(u32, u32, s32))0x00301230u)(st, k, -1);
    HF[0] = RD32(FRAME_CTR) | 1u; HF[1]++; HF[2] = st;
    return 1u;
}
__asm__(".section .text\n.globl pt_hfall\n.type pt_hfall, @function\n.set noreorder\npt_hfall:\naddiu $sp, $sp, -0xA0\nsw $ra, 0x90($sp)\n.word 0x7FB00000\n.word 0x7FB10010\n.word 0x7FB20020\n.word 0x7FB30030\n.word 0x7FB40040\n.word 0x7FB50050\n.word 0x7FB60060\n.word 0x7FB70070\n.word 0x7FBE0080\njal c_hfall\nnop\n.word 0x7BB00000\n.word 0x7BB10010\n.word 0x7BB20020\n.word 0x7BB30030\n.word 0x7BB40040\n.word 0x7BB50050\n.word 0x7BB60060\n.word 0x7BB70070\n.word 0x7BBE0080\nlw $ra, 0x90($sp)\njr $ra\naddiu $sp, $sp, 0xA0\n.set reorder\n.previous\n");

/* game text call 0x003B2CB0 (as fpcam.c hud_text): a0 x, a1 y, a2 colour, a3 font, t0 size, t1 string, t2 align
   (8 = centred), t3 0, f12 scale */
__asm__(".section .text\n.globl pt_text\n.type pt_text, @function\n.set noreorder\npt_text:\n"
        "addiu $sp, $sp, -0x20\nsw $ra, 0x10($sp)\nmove $t1, $a2\nli $a2, -1\nli $a3, 5\nli $t0, 1\nli $t2, 8\n"
        "move $t3, $zero\nlui $v0, 0x3F80\nmtc1 $v0, $f12\njal 0x003B2CB0\nnop\nlw $ra, 0x10($sp)\njr $ra\n"
        "addiu $sp, $sp, 0x20\n.set reorder\n.previous\n");
void pt_text(s32 x, s32 y, const char *str);

__attribute__((noinline, minsize)) static void draw_hfall(void)
{
    u32 t = RD32(FRAME_CTR) - HF[0];
    if (!HF[0] || t >= HF_FRAMES) return;
    float a = t + 20u > HF_FRAMES ? (float)(HF_FRAMES - t) / 20.0f : 1.0f;
    static const u32 STATES[6] = { 1u, 6u, 8u, 10u, 11u, 12u };
    u32 save[6];
    for (int i = 0; i < 6; i++) save[i] = rs_get(STATES[i]);
    rs_set(1u, 0u); rs_set(6u, 0u); rs_set(8u, 0u); rs_set(10u, 5u); rs_set(11u, 6u); rs_set(12u, 1u);
    static const Quad BOX = { 150.f, 96.f, 150.f, 130.f, 490.f, 96.f, 490.f, 130.f };
    quad(&BOX, 0.0f, 0.0f, 1.0f, 70.f, 10.f, 20.f, 190.f * a, 1.0f, 0.0f);
    for (int i = 0; i < 6; i++) rs_set(STATES[i], save[i]);
    if (a > 0.5f) pt_text(320, 101, "All stats dropped!");
}

__attribute__((minsize)) u32 c_draw(u32 rec)   /* -Os-like: pturn hit the heal shadow (2026-12-01) */
{
    skill_mods();
    if (P->magic == PMAGIC && P->enable && !P->vanilla) hit_snapshot(RD32(BATTLE_PTR));
    draw_icons();
    draw_hfall();
    return ((u32 (*)(u32))PRE_END_FN)(rec);
}

__asm__(".section .text\n.globl pt_draw\n.type pt_draw, @function\n.set noreorder\npt_draw:\naddiu $sp, $sp, -0xA0\nsw $ra, 0x90($sp)\n.word 0x7FB00000\n.word 0x7FB10010\n.word 0x7FB20020\n.word 0x7FB30030\n.word 0x7FB40040\n.word 0x7FB50050\n.word 0x7FB60060\n.word 0x7FB70070\n.word 0x7FBE0080\njal c_draw\nnop\n.word 0x7BB00000\n.word 0x7BB10010\n.word 0x7BB20020\n.word 0x7BB30030\n.word 0x7BB40040\n.word 0x7BB50050\n.word 0x7BB60060\n.word 0x7BB70070\n.word 0x7BBE0080\nlw $ra, 0x90($sp)\njr $ra\naddiu $sp, $sp, 0xA0\n.set reorder\n.previous\n");

/* ---- navigator battle lines (Mitsuru / Fuuka bust-up + text) --------------------------------------------------
 * The line dispatcher 0x002DAA.. calls the event's handler through `jalr v0` at 0x002DABA4 (table 0x006978F0,
 * returns a line id, < 0 = nothing). tools/pturn.py patches 0x002DABA0 `dmove a3,zero` -> `dmove a3,v0` and
 * 0x002DABA4 -> `jal pt_navi`: c_navi returns -1 (no line, no box) unless navi_on is set or the battle is in the
 * exception list (bosses / scripted fights keep their navigator). */
s32 c_navi(u32 a0, u32 a1, u32 a2, u32 handler)
{
    u32 B = RD32(BATTLE_PTR);
    int allow = P->magic != PMAGIC || P->navi_on || !P->enable || (ptr_ok(B) && listed(battle_key(B), P->except, P->except_n, 16));
    if (!allow || !ptr_ok(handler) || handler >= 0x01000000u) { P->navi_cut++; return -1; }
    return ((s32 (*)(u32, u32, u32, u32))handler)(a0, a1, a2, 0u);
}

__asm__(".section .text\n.globl pt_navi\n.type pt_navi, @function\n.set noreorder\npt_navi:\naddiu $sp, $sp, -0xA0\nsw $ra, 0x90($sp)\n.word 0x7FB00000\n.word 0x7FB10010\n.word 0x7FB20020\n.word 0x7FB30030\n.word 0x7FB40040\n.word 0x7FB50050\n.word 0x7FB60060\n.word 0x7FB70070\n.word 0x7FBE0080\njal c_navi\nnop\n.word 0x7BB00000\n.word 0x7BB10010\n.word 0x7BB20020\n.word 0x7BB30030\n.word 0x7BB40040\n.word 0x7BB50050\n.word 0x7BB60060\n.word 0x7BB70070\n.word 0x7BBE0080\nlw $ra, 0x90($sp)\njr $ra\naddiu $sp, $sp, 0xA0\n.set reorder\n.previous\n");

/* ---- fusion spells only for the protagonist ------------------------------------------------------------------
 * The battle skill menu builder (0x00202010) puts the available fusion spell first via `jal 0x0030C0C0` at
 * 0x002020CC; that lookup takes no unit (it checks the PROTAGONIST's Personas). Vanilla only ever built the
 * protagonist's list; with TGE's controllable-party patch every member's list showed it (Junpei had Cadenza,
 * slot 1, 2026-11-08). tools/pturn.py points that jal at pt_fusion: no fusion unless the acting unit (queue head
 * battle +0x254, the unit TGE's patch lists) is the protagonist (battle +0x148). */
#define FUSION_GET 0x0030C0C0u
u32 c_fusion(void)
{
    u32 B = RD32(BATTLE_PTR);
    if (ptr_ok(B) && RD32(B + 0x254) != RD32(B + 0x148)) return 0;
    return ((u32 (*)(void))FUSION_GET)();
}

__asm__(".section .text\n.globl pt_fusion\n.type pt_fusion, @function\n.set noreorder\npt_fusion:\naddiu $sp, $sp, -0xA0\nsw $ra, 0x90($sp)\n.word 0x7FB00000\n.word 0x7FB10010\n.word 0x7FB20020\n.word 0x7FB30030\n.word 0x7FB40040\n.word 0x7FB50050\n.word 0x7FB60060\n.word 0x7FB70070\n.word 0x7FBE0080\njal c_fusion\nnop\n.word 0x7BB00000\n.word 0x7BB10010\n.word 0x7BB20020\n.word 0x7BB30030\n.word 0x7BB40040\n.word 0x7BB50050\n.word 0x7BB60060\n.word 0x7BB70070\n.word 0x7BBE0080\nlw $ra, 0x90($sp)\njr $ra\naddiu $sp, $sp, 0xA0\n.set reorder\n.previous\n");

/* entry stub: the game calls this in place of 0x0029AE40; s0-s7/fp are 128-bit in the game (sq/lq) */
__asm__(".section .text.entry\n.globl pt_pick\n.type pt_pick, @function\n.set noreorder\npt_pick:\naddiu $sp, $sp, -0xA0\nsw $ra, 0x90($sp)\n.word 0x7FB00000\n.word 0x7FB10010\n.word 0x7FB20020\n.word 0x7FB30030\n.word 0x7FB40040\n.word 0x7FB50050\n.word 0x7FB60060\n.word 0x7FB70070\n.word 0x7FBE0080\njal c_pick\nnop\n.word 0x7BB00000\n.word 0x7BB10010\n.word 0x7BB20020\n.word 0x7BB30030\n.word 0x7BB40040\n.word 0x7BB50050\n.word 0x7BB60060\n.word 0x7BB70070\n.word 0x7BBE0080\nlw $ra, 0x90($sp)\njr $ra\naddiu $sp, $sp, 0xA0\n.set reorder\n.previous\n");

/* buff stubs: 0x00301880 starts with `j pt_mult` (result in $f0), 0x0029939C `jal pt_tick` (tools/pturn.py) */
__asm__(".section .text\n.globl pt_mult\n.type pt_mult, @function\n.set noreorder\npt_mult:\naddiu $sp, $sp, -0xA0\nsw $ra, 0x90($sp)\n.word 0x7FB00000\n.word 0x7FB10010\n.word 0x7FB20020\n.word 0x7FB30030\n.word 0x7FB40040\n.word 0x7FB50050\n.word 0x7FB60060\n.word 0x7FB70070\n.word 0x7FBE0080\njal c_mult\nnop\n.word 0x7BB00000\n.word 0x7BB10010\n.word 0x7BB20020\n.word 0x7BB30030\n.word 0x7BB40040\n.word 0x7BB50050\n.word 0x7BB60060\n.word 0x7BB70070\n.word 0x7BBE0080\nlw $ra, 0x90($sp)\njr $ra\naddiu $sp, $sp, 0xA0\n.set reorder\n.previous\n");
__asm__(".section .text\n.globl pt_eva\n.type pt_eva, @function\n.set noreorder\npt_eva:\naddiu $sp, $sp, -0xA0\nsw $ra, 0x90($sp)\n.word 0x7FB00000\n.word 0x7FB10010\n.word 0x7FB20020\n.word 0x7FB30030\n.word 0x7FB40040\n.word 0x7FB50050\n.word 0x7FB60060\n.word 0x7FB70070\n.word 0x7FBE0080\njal c_eva\nnop\n.word 0x7BB00000\n.word 0x7BB10010\n.word 0x7BB20020\n.word 0x7BB30030\n.word 0x7BB40040\n.word 0x7BB50050\n.word 0x7BB60060\n.word 0x7BB70070\n.word 0x7BBE0080\nlw $ra, 0x90($sp)\njr $ra\naddiu $sp, $sp, 0xA0\n.set reorder\n.previous\n");
__asm__(".section .text\n.globl pt_tick\n.type pt_tick, @function\n.set noreorder\npt_tick:\naddiu $sp, $sp, -0xA0\nsw $ra, 0x90($sp)\n.word 0x7FB00000\n.word 0x7FB10010\n.word 0x7FB20020\n.word 0x7FB30030\n.word 0x7FB40040\n.word 0x7FB50050\n.word 0x7FB60060\n.word 0x7FB70070\n.word 0x7FBE0080\njal c_tick\nnop\n.word 0x7BB00000\n.word 0x7BB10010\n.word 0x7BB20020\n.word 0x7BB30030\n.word 0x7BB40040\n.word 0x7BB50050\n.word 0x7BB60060\n.word 0x7BB70070\n.word 0x7BBE0080\nlw $ra, 0x90($sp)\njr $ra\naddiu $sp, $sp, 0xA0\n.set reorder\n.previous\n");
__asm__(".section .text\n.globl pt_has\n.type pt_has, @function\n.set noreorder\npt_has:\naddiu $sp, $sp, -0xA0\nsw $ra, 0x90($sp)\n.word 0x7FB00000\n.word 0x7FB10010\n.word 0x7FB20020\n.word 0x7FB30030\n.word 0x7FB40040\n.word 0x7FB50050\n.word 0x7FB60060\n.word 0x7FB70070\n.word 0x7FBE0080\nmove $a2, $ra\njal c_has\nnop\n.word 0x7BB00000\n.word 0x7BB10010\n.word 0x7BB20020\n.word 0x7BB30030\n.word 0x7BB40040\n.word 0x7BB50050\n.word 0x7BB60060\n.word 0x7BB70070\n.word 0x7BBE0080\nlw $ra, 0x90($sp)\njr $ra\naddiu $sp, $sp, 0xA0\n.set reorder\n.previous\n");
/* Dragon Eye: 0x002BFF60 (target resolver) starts with `j pt_tres; nop`. The caller's ra goes to DE->ra (Pt +0x390)
   for c_tres's "called from an AI strategy" test; pt_tres_orig replays the entry words and continues at 0x002BFF68. */
/* buff arrows: 0x002440B4 `jalr v0` -> `jal pt_arrow` (a0 = the quad, s3 = the stat index of the panel's loop);
   pt_tri(verts, i0, i1, i2) tail-calls the Im2D triangle fn *0x0096009C with (verts, 4, i0, i1, i2), i2 in t0 */
__asm__(".section .text\n.globl pt_arrow\n.type pt_arrow, @function\n.set noreorder\npt_arrow:\naddiu $sp, $sp, -0xA0\nsw $ra, 0x90($sp)\n.word 0x7FB00000\n.word 0x7FB10010\n.word 0x7FB20020\n.word 0x7FB30030\n.word 0x7FB40040\n.word 0x7FB50050\n.word 0x7FB60060\n.word 0x7FB70070\n.word 0x7FBE0080\nmove $a1, $s3\njal c_arrow\nnop\n.word 0x7BB00000\n.word 0x7BB10010\n.word 0x7BB20020\n.word 0x7BB30030\n.word 0x7BB40040\n.word 0x7BB50050\n.word 0x7BB60060\n.word 0x7BB70070\n.word 0x7BBE0080\nlw $ra, 0x90($sp)\njr $ra\naddiu $sp, $sp, 0xA0\n.set reorder\n.previous\n");
__asm__(".section .text\n.globl pt_tri\n.type pt_tri, @function\n.set noreorder\npt_tri:\nmove $t0, $a3\nmove $a3, $a2\nmove $a2, $a1\nli $a1, 4\nlui $t9, 0x0096\nlw $t9, 0x009C($t9)\njr $t9\nnop\n.set reorder\n.previous\n");
/* target strategies MINE / MYAI: table entries 0x00697618 / 0x00697620 -> pt_tmine / pt_tmyai (sq/lq saves);
   a0 unit, a1 kept, a2 = the original strategy */
#define TSELF_STUB(NAME, HI, LO) __asm__(".section .text\n.globl " NAME "\n.type " NAME ", @function\n.set noreorder\n" NAME ":\naddiu $sp, $sp, -0xA0\nsw $ra, 0x90($sp)\n.word 0x7FB00000\n.word 0x7FB10010\n.word 0x7FB20020\n.word 0x7FB30030\n.word 0x7FB40040\n.word 0x7FB50050\n.word 0x7FB60060\n.word 0x7FB70070\n.word 0x7FBE0080\nlui $a2, " HI "\njal c_tself\nori $a2, $a2, " LO "\n.word 0x7BB00000\n.word 0x7BB10010\n.word 0x7BB20020\n.word 0x7BB30030\n.word 0x7BB40040\n.word 0x7BB50050\n.word 0x7BB60060\n.word 0x7BB70070\n.word 0x7BBE0080\nlw $ra, 0x90($sp)\njr $ra\naddiu $sp, $sp, 0xA0\n.set reorder\n.previous\n")
TSELF_STUB("pt_tmine", "0x002C", "0x3EE0");
TSELF_STUB("pt_tmyai", "0x002C", "0x3F00");
/* AI_CHK_TURN: native table entry 0x007B92B0 + 8 x 0x1DE -> pt_chkturn (sq/lq saves, the interpreter calls it) */
__asm__(".section .text\n.globl pt_chkturn\n.type pt_chkturn, @function\n.set noreorder\npt_chkturn:\naddiu $sp, $sp, -0xA0\nsw $ra, 0x90($sp)\n.word 0x7FB00000\n.word 0x7FB10010\n.word 0x7FB20020\n.word 0x7FB30030\n.word 0x7FB40040\n.word 0x7FB50050\n.word 0x7FB60060\n.word 0x7FB70070\n.word 0x7FBE0080\njal c_chkturn\nnop\n.word 0x7BB00000\n.word 0x7BB10010\n.word 0x7BB20020\n.word 0x7BB30030\n.word 0x7BB40040\n.word 0x7BB50050\n.word 0x7BB60060\n.word 0x7BB70070\n.word 0x7BBE0080\nlw $ra, 0x90($sp)\njr $ra\naddiu $sp, $sp, 0xA0\n.set reorder\n.previous\n");
/* Wheel of Fortune: native table entry 0x007B92B0 + 8 x 0x17C -> pt_wheel (sq/lq saves) */
__asm__(".section .text\n.globl pt_wheel\n.type pt_wheel, @function\n.set noreorder\npt_wheel:\naddiu $sp, $sp, -0xA0\nsw $ra, 0x90($sp)\n.word 0x7FB00000\n.word 0x7FB10010\n.word 0x7FB20020\n.word 0x7FB30030\n.word 0x7FB40040\n.word 0x7FB50050\n.word 0x7FB60060\n.word 0x7FB70070\n.word 0x7FBE0080\njal c_wheel\nnop\n.word 0x7BB00000\n.word 0x7BB10010\n.word 0x7BB20020\n.word 0x7BB30030\n.word 0x7BB40040\n.word 0x7BB50050\n.word 0x7BB60060\n.word 0x7BB70070\n.word 0x7BBE0080\nlw $ra, 0x90($sp)\njr $ra\naddiu $sp, $sp, 0xA0\n.set reorder\n.previous\n");
__asm__(".section .text\n.globl pt_tres\n.type pt_tres, @function\n.set noreorder\npt_tres:\nlui $t9, 0x01F3\nsw $ra, 0x4390($t9)\naddiu $sp, $sp, -0xA0\nsw $ra, 0x90($sp)\n.word 0x7FB00000\n.word 0x7FB10010\n.word 0x7FB20020\n.word 0x7FB30030\n.word 0x7FB40040\n.word 0x7FB50050\n.word 0x7FB60060\n.word 0x7FB70070\n.word 0x7FBE0080\njal c_tres\nnop\n.word 0x7BB00000\n.word 0x7BB10010\n.word 0x7BB20020\n.word 0x7BB30030\n.word 0x7BB40040\n.word 0x7BB50050\n.word 0x7BB60060\n.word 0x7BB70070\n.word 0x7BBE0080\nlw $ra, 0x90($sp)\njr $ra\naddiu $sp, $sp, 0xA0\n.set reorder\n.previous\n");
__asm__(".section .text\n.globl pt_tres_orig\n.type pt_tres_orig, @function\n.set noreorder\npt_tres_orig:\n.word 0x27BDFFE0\n.word 0x7FBF0010\n.word 0x080AFFDA\nnop\n.set reorder\n.previous\n");
_Static_assert(PT_ADDR + 0x380u + 0x10u == 0x01F34390u, "pt_tres stores ra at DE->ra");
/* Dragon Eye: 0x002C6A00 (AI action setter) starts with `j pt_act; nop`; pt_act_orig replays addiu sp,-0x20 /
   sd ra,0x10(sp) (as sq: same 16-aligned slot, the game's ld reads its low 64 bits) and continues at 0x002C6A08 (j 0x002C6A08 = 0x080B1A82) */
__asm__(".section .text\n.globl pt_act\n.type pt_act, @function\n.set noreorder\npt_act:\naddiu $sp, $sp, -0xA0\nsw $ra, 0x90($sp)\n.word 0x7FB00000\n.word 0x7FB10010\n.word 0x7FB20020\n.word 0x7FB30030\n.word 0x7FB40040\n.word 0x7FB50050\n.word 0x7FB60060\n.word 0x7FB70070\n.word 0x7FBE0080\njal c_act\nnop\n.word 0x7BB00000\n.word 0x7BB10010\n.word 0x7BB20020\n.word 0x7BB30030\n.word 0x7BB40040\n.word 0x7BB50050\n.word 0x7BB60060\n.word 0x7BB70070\n.word 0x7BBE0080\nlw $ra, 0x90($sp)\njr $ra\naddiu $sp, $sp, 0xA0\n.set reorder\n.previous\n");
__asm__(".section .text\n.globl pt_act_orig\n.type pt_act_orig, @function\n.set noreorder\npt_act_orig:\n.word 0x27BDFFE0\n.word 0x7FBF0010\n.word 0x080B1A82\nnop\n.set reorder\n.previous\n");
/* Dragon Eye animation: the skill effect name builder 0x002BB6F0 (sprintf "%s%03X.BED") has `andi a3,a0,0xFFFF /
   dmove a0,a1` at 0x002BB728; they become `j pt_bed; nop`. Id DE_SKILL (no s008.BED on the disc) loads Power
   Charge's s0DC.BED; then back at 0x002BB730 (j = 0x080AEDCC). Only a3 / t0 touched (sprintf follows). */
__asm__(".section .text\n.globl pt_bed\n.type pt_bed, @function\n.set noreorder\npt_bed:\nandi $a3, $a0, 0xFFFF\nxori $t0, $a3, 0x0008\nbnez $t0, 1f\nnop\nli $a3, 0x00DC\n1:\n.word 0x080AEDCC\n.word 0x00A0202D\n.set reorder\n.previous\n");
/* SMT V ailments: pt_f10 = formula table entry 0x10 (called by the dispatcher 0x0030FC40), pt_aff = jal at 0x00305B18
   (affinity read in the roll), pt_ailapp = jal at 0x002D6CA8 / 0x003066E8 / 0x003069B0 (apply step), pt_dekx = jal at 0x00302584 / 0x00302748 (Dekaja / Dekunda count reset). sq/lq saves. */
__asm__(".section .text\n.globl pt_f10\n.type pt_f10, @function\n.set noreorder\npt_f10:\naddiu $sp, $sp, -0xA0\nsw $ra, 0x90($sp)\n.word 0x7FB00000\n.word 0x7FB10010\n.word 0x7FB20020\n.word 0x7FB30030\n.word 0x7FB40040\n.word 0x7FB50050\n.word 0x7FB60060\n.word 0x7FB70070\n.word 0x7FBE0080\njal c_f10\nnop\n.word 0x7BB00000\n.word 0x7BB10010\n.word 0x7BB20020\n.word 0x7BB30030\n.word 0x7BB40040\n.word 0x7BB50050\n.word 0x7BB60060\n.word 0x7BB70070\n.word 0x7BBE0080\nlw $ra, 0x90($sp)\njr $ra\naddiu $sp, $sp, 0xA0\n.set reorder\n.previous\n");
__asm__(".section .text\n.globl pt_aff\n.type pt_aff, @function\n.set noreorder\npt_aff:\naddiu $sp, $sp, -0xA0\nsw $ra, 0x90($sp)\n.word 0x7FB00000\n.word 0x7FB10010\n.word 0x7FB20020\n.word 0x7FB30030\n.word 0x7FB40040\n.word 0x7FB50050\n.word 0x7FB60060\n.word 0x7FB70070\n.word 0x7FBE0080\njal c_aff\nnop\n.word 0x7BB00000\n.word 0x7BB10010\n.word 0x7BB20020\n.word 0x7BB30030\n.word 0x7BB40040\n.word 0x7BB50050\n.word 0x7BB60060\n.word 0x7BB70070\n.word 0x7BBE0080\nlw $ra, 0x90($sp)\njr $ra\naddiu $sp, $sp, 0xA0\n.set reorder\n.previous\n");
__asm__(".section .text\n.globl pt_ailapp\n.type pt_ailapp, @function\n.set noreorder\npt_ailapp:\naddiu $sp, $sp, -0xA0\nsw $ra, 0x90($sp)\n.word 0x7FB00000\n.word 0x7FB10010\n.word 0x7FB20020\n.word 0x7FB30030\n.word 0x7FB40040\n.word 0x7FB50050\n.word 0x7FB60060\n.word 0x7FB70070\n.word 0x7FBE0080\njal c_ailapp\nnop\n.word 0x7BB00000\n.word 0x7BB10010\n.word 0x7BB20020\n.word 0x7BB30030\n.word 0x7BB40040\n.word 0x7BB50050\n.word 0x7BB60060\n.word 0x7BB70070\n.word 0x7BBE0080\nlw $ra, 0x90($sp)\njr $ra\naddiu $sp, $sp, 0xA0\n.set reorder\n.previous\n");
__asm__(".section .text\n.globl pt_dekx\n.type pt_dekx, @function\n.set noreorder\npt_dekx:\naddiu $sp, $sp, -0xA0\nsw $ra, 0x90($sp)\n.word 0x7FB00000\n.word 0x7FB10010\n.word 0x7FB20020\n.word 0x7FB30030\n.word 0x7FB40040\n.word 0x7FB50050\n.word 0x7FB60060\n.word 0x7FB70070\n.word 0x7FBE0080\njal c_dekx\nnop\n.word 0x7BB00000\n.word 0x7BB10010\n.word 0x7BB20020\n.word 0x7BB30030\n.word 0x7BB40040\n.word 0x7BB50050\n.word 0x7BB60060\n.word 0x7BB70070\n.word 0x7BBE0080\nlw $ra, 0x90($sp)\njr $ra\naddiu $sp, $sp, 0xA0\n.set reorder\n.previous\n");
/* guardian Poison: pt_psnst = jal at 0x0028B1CC / 0x0028B7A4 (BAD check 0x002DC070), pt_psndmg = jal at the five
   poison checks 0x002DC130 after an action. sq/lq saves. */
__asm__(".section .text.tail\n.globl pt_psndmg\n.type pt_psndmg, @function\n.set noreorder\npt_psndmg:\naddiu $sp, $sp, -0xA0\nsw $ra, 0x90($sp)\n.word 0x7FB00000\n.word 0x7FB10010\n.word 0x7FB20020\n.word 0x7FB30030\n.word 0x7FB40040\n.word 0x7FB50050\n.word 0x7FB60060\n.word 0x7FB70070\n.word 0x7FBE0080\njal c_psndmg\nnop\n.word 0x7BB00000\n.word 0x7BB10010\n.word 0x7BB20020\n.word 0x7BB30030\n.word 0x7BB40040\n.word 0x7BB50050\n.word 0x7BB60060\n.word 0x7BB70070\n.word 0x7BBE0080\nlw $ra, 0x90($sp)\njr $ra\naddiu $sp, $sp, 0xA0\n.set reorder\n.previous\n");
__asm__(".section .text.tail\n.globl pt_psnst\n.type pt_psnst, @function\n.set noreorder\npt_psnst:\naddiu $sp, $sp, -0xA0\nsw $ra, 0x90($sp)\n.word 0x7FB00000\n.word 0x7FB10010\n.word 0x7FB20020\n.word 0x7FB30030\n.word 0x7FB40040\n.word 0x7FB50050\n.word 0x7FB60060\n.word 0x7FB70070\n.word 0x7FBE0080\njal c_psnst\nnop\n.word 0x7BB00000\n.word 0x7BB10010\n.word 0x7BB20020\n.word 0x7BB30030\n.word 0x7BB40040\n.word 0x7BB50050\n.word 0x7BB60060\n.word 0x7BB70070\n.word 0x7BBE0080\nlw $ra, 0x90($sp)\njr $ra\naddiu $sp, $sp, 0xA0\n.set reorder\n.previous\n");
/* guardian Rage damage taken: pt_rage = jal at 0x00303E90 (damage calc, target Rage x3), result in $f0. sq/lq saves. */
__asm__(".section .text.tail\n.globl pt_rage\n.type pt_rage, @function\n.set noreorder\npt_rage:\naddiu $sp, $sp, -0xA0\nsw $ra, 0x90($sp)\n.word 0x7FB00000\n.word 0x7FB10010\n.word 0x7FB20020\n.word 0x7FB30030\n.word 0x7FB40040\n.word 0x7FB50050\n.word 0x7FB60060\n.word 0x7FB70070\n.word 0x7FBE0080\njal c_rage\nnop\n.word 0x7BB00000\n.word 0x7BB10010\n.word 0x7BB20020\n.word 0x7BB30030\n.word 0x7BB40040\n.word 0x7BB50050\n.word 0x7BB60060\n.word 0x7BB70070\n.word 0x7BBE0080\nlw $ra, 0x90($sp)\njr $ra\naddiu $sp, $sp, 0xA0\n.set reorder\n.previous\n");
/* the two entry words of 0x00301CA0 (addiu sp,-0x20 / sd ra,0x10(sp); here sq: same slot, 16-aligned, ld reads its low 64 bits), then on at 0x00301CA8 */
__asm__(".section .text\n.globl pt_has_orig\n.type pt_has_orig, @function\n.set noreorder\npt_has_orig:\n.word 0x27BDFFE0\n.word 0x7FBF0010\n.word 0x080C072A\nnop\n.set reorder\n.previous\n");

/* ---- New Game / New Game Plus difficulty: HARD only (user 2026-11-26) ---------------------------------------
 * Event e401_001 asks "Select a difficulty level." with SEL_001 = NORMAL / EASY / HARD. Flowscript SEL (native 3,
 * 0x003A2660) starts a selection with 0x003A37C0(win, msg idx); that reads the window's option mask (W + 0x50, set
 * by native SET_MASK 0x003A28A0 -> 0x003A3BA0): bit i = option i hidden. Hook = that jal (0x003A26F4): when the
 * selection's options are exactly NORMAL, EASY, HARD, bits 0-1 are set; they are taken back at the next selection
 * start (the Yes/No confirm), only the bits we added. Window table 0x00959EEC (0x34 per window), message entry
 * {type 1 = selection, ptr} at *(W+4) + idx*8 + 0x20, selection +0x1A count, +0x20 option text ptrs (text +6). */
#define SEL_WINS  0x00959EECu
#define SEL_START 0x003A37C0u
typedef struct { u32 win, bits, hits; } SelSt;
#define SELST ((SelSt *)0x01F34CC0u)
__attribute__((section(".text.tail"))) static int sel_txt(u32 p, u32 a, u32 b)          /* option text (after its 6-byte colour code) == a,b (LE chars, 0-padded) */
{
    if (p < 0x00100000u || p >= 0x02000000u) return 0;
    for (u32 i = 0; i < 8u; i++) {
        u32 c = (i < 4u ? a >> (8u * i) : b >> (8u * (i - 4u))) & 0xFFu;
        if (RD8(p + 6u + i) != c) return 0;
        if (!c) return 1;
    }
    return RD8(p + 14u) == 0u;
}
__attribute__((section(".text.tail"), minsize)) u32 c_sel(u32 win, u32 idx)
{
    if (SELST->bits && ptr_ok(SELST->win)) RD32(SELST->win + 0x50u) &= ~SELST->bits;
    SELST->bits = 0;
    u32 W = win < 16u ? RD32(SEL_WINS + win * 0x34u) : 0;
    u32 F = ptr_ok(W) ? RD32(W + 4u) : 0;
    if (ptr_ok(F) && idx < 0x400u && RD32(F + idx * 8u + 0x20u) == 1u) {
        u32 s = RD32(F + idx * 8u + 0x24u);
        if (ptr_ok(s) && RD16(s + 0x1Au) == 3u &&
            sel_txt(RD32(s + 0x20u), 0x4D524F4Eu, 0x00004C41u) &&       /* "NORMAL" */
            sel_txt(RD32(s + 0x24u), 0x59534145u, 0u) &&                /* "EASY"   */
            sel_txt(RD32(s + 0x28u), 0x44524148u, 0u)) {                /* "HARD"   */
            SELST->bits = 3u & ~RD32(W + 0x50u);
            SELST->win = W;
            RD32(W + 0x50u) |= 3u;
            SELST->hits++;
        }
    }
    return ((u32 (*)(u32, u32))SEL_START)(win, idx);
}
/* Weakness damage (user 2026-11-28, option 1): enemy affinity entries with the Weak flag but a reduced percent (trio
   guardians 0x133 Elec 25 %, 0x134 Wind 25 %, 0x135 Fire 50 %, 0x136 Ice 50 %, Wk100 0x132, Cowardly Maya 0xE1 Fire 75 %)
   were All-Out-Attack bait; without knock-downs they take normal weakness damage. Affinity getter 0x00306E80, enemy
   branch: 0x00306FD8 `or s3,a0,v0` (s3 = flags << 24 | pct) becomes `jal pt_wk` with the `or` in its delay slot, and
   0x00306FDC `andi v0,s3,0xFFFF` the delay-slot `or`. pt_wk: Weak (0x08000000) and pct <= 125 -> pct cleared, so the
   game's own default runs right after (125 %, 150 % under flag 0x1319); returns v0 = s3 & 0xFFFF like the old andi.
   Leaf, touches only v0/at/s3 (the getter saved ra at entry, ld ra in its epilogue 0x00308090). */
__asm__(".section .text.tail\n.globl pt_wk\n.type pt_wk, @function\n.set noreorder\n.set noat\npt_wk:\nlui $1, 0x0800\nand $2, $19, $1\nbeqz $2, 1f\nandi $2, $19, 0xFFFF\nsltiu $1, $2, 126\nbeqz $1, 1f\nnop\nlui $1, 0xFFFF\nand $19, $19, $1\nori $2, $0, 0\n1:\njr $31\nnop\n.set at\n.set reorder\n.previous\n");
__asm__(".section .text.tail\n.globl pt_sel\n.type pt_sel, @function\n.set noreorder\npt_sel:\naddiu $sp, $sp, -0xA0\nsw $ra, 0x90($sp)\n.word 0x7FB00000\n.word 0x7FB10010\n.word 0x7FB20020\n.word 0x7FB30030\n.word 0x7FB40040\n.word 0x7FB50050\n.word 0x7FB60060\n.word 0x7FB70070\n.word 0x7FBE0080\njal c_sel\nnop\n.word 0x7BB00000\n.word 0x7BB10010\n.word 0x7BB20020\n.word 0x7BB30030\n.word 0x7BB40040\n.word 0x7BB50050\n.word 0x7BB60060\n.word 0x7BB70070\n.word 0x7BBE0080\nlw $ra, 0x90($sp)\njr $ra\naddiu $sp, $sp, 0xA0\n.set reorder\n.previous\n");
