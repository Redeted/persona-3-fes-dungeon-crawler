/* Shared by fpcam (fpcam.c) and the grid builder module (gridb/, 2026-11-29: gridb moved out of fpcam, which was
 * full). Types, memory macros, the fpcam Cfg layout (lives at 0x01F13000), and the grid / heights / chest point /
 * cell offset tables both read or write. Moved verbatim from fpcam.c. */
#ifndef FP_COMMON_H
#define FP_COMMON_H

typedef unsigned int u32;
typedef int s32;

#define RD32(a)  (*(volatile u32 *)(a))
#define RDF(a)   (*(volatile float *)(a))
#define RD16(a) (*(volatile unsigned short *)(a))
#define WRF(a,v) (*(volatile float *)(a) = (v))
#define WR32(a,v) (*(volatile u32 *)(a) = (v))

#define FLD_MGR_PTR 0x007CD540u
/* 1 = the last real field was The Answer's Abyss (41-47); fpcam gate_tick writes it (cfg page tail) */
#define ABYSS_ON    (*(volatile u32 *)0x01F13F14u)

typedef struct {
    u32   enable;       /* 0 = pass through (original camera)                  */
    u32   orig_begin;   /* original RwCamera beginUpdate (written by fpcam.py) */
    float eye_h;        /* eye height above the player's feet                  */
    float sin_p, cos_p; /* downward pitch                                      */
    float fwd;          /* eye offset along facing (avoid seeing own shoulders) */
    float vw_x, vw_y;   /* perspective view window = tan(half fov)            */
    float near_clip;    /* written to RwCamera+0x80 when > 0                    */
    u32   frames;       /* debug: frames applied                               */
    u32   last_model;   /* debug: player model used                            */
    /* input injection (tools/fpcam.py press/stick): held while inj_frames > 0 */
    u32   inj_mask;     /* buttons, active-high, game layout: (~byte2 << 8) | ~byte3 */
    u32   inj_stick;    /* 0 = none, else 0x100 | (lx << 16) | (ly << 24)          */
    u32   inj_frames;   /* frames left to inject (decremented per pad read)         */
    u32   pad_reads;    /* debug: pad reads seen                                    */
    /* grid movement (Persona 1 style) */
    u32   grid_on;      /* 1 = D-pad/stick drive grid steps and 90-degree turns           */
    u32   step_frames;  /* frames per step                                                */
    u32   turn_frames;  /* frames per turn                                                */
    u32   cooldown;     /* frames after a stop before the next step is accepted           */
    u32   turn_repeat;  /* held left/right: frames between consecutive turns              */
    u32   exit_frames;  /* exit gap: frames the game walks forward before giving up       */
    /* free-control detection: the "player pad proc" task's function is wrapped by fp_ctl */
    u32   ctl_node;     /* task record found by name (cached)                             */
    u32   ctl_seen;     /* game frame of the last fp_ctl call (= player had control)       */
    u32   x_block;      /* 1 = Cross ignored during free control (attack swing, ally talk) */
    u32   shadows_off;  /* 1 = field Shadows (category 1, id >= 0x460) moved off the map   */
    float ally_scale;   /* drawn ally distance from the hero x this (1 = game's own)       */
    u32   orig_end;     /* original RwCamera endUpdate (written by fpcam.py)               */
    float reach;        /* X facing an object cell: lean this far toward it, press, come back */
    /* random encounters, Persona 1 rule (DNG.BIN 0x8007099C): per grid step, while the cooldown (7 after a
       battle) counts down no roll, else a battle when rand() % div == 0 (P1 divisors 8/4/2 by cell danger) */
    u32   enc_on;       /* 1 = step encounters (a parked Shadow is put in front of the player)              */
    u32   enc_div;      /* 1 / chance per step                                                             */
    u32   enc_cool;     /* steps without a roll after a battle                                             */
    /* EE gate (release route A, 2026-11-18): fp_padread stays hooked everywhere and decides itself */
    u32   gate_ee;      /* 1 = the EE gates (code words, task hooks); 0 = the keeper does (old behaviour)   */
    u32   gate_state;   /* bit 0 = active (Tartarus floor in the Dark Hour), bit 1 = battle in the Dark Hour */
    u32   gate_off;     /* consecutive pad reads with a known field outside the gate (hysteresis)           */
    u32   gate_field;   /* debug: last field id seen (major << 16 | minor)                                  */
    /* EE install (release step 2, 2026-11-18) */
    u32   hook_cam;     /* field camera whose begin/endUpdate this module hooked (0 = none)                    */
    u32   nr_pass;      /* 1 = fp_norender hands atomics to RW's default render (outside the gate). Read by the
                           asm fp_norender at cfg + 0x90: keep this offset (checked below)                    */
    /* EE grid builder (release step 5, 2026-11-18, gridb.c) */
    u32   gb_on;        /* 1 = the EE builds each floor's grid (keeper without --ee-grid writes 0)            */
    u32   gb_budget;    /* EE cycles per pad read while the floor has no grid (hero held, screen black)       */
    u32   gb_budget_live; /* EE cycles per pad read for a rebuild on a floor with its grid (chest opened)     */
    u32   bd_ee;        /* 1 = the EE drives bdrop (mailbox + task hook, bd_tick); keeper without --ee-bdrop: 0 */
    /* optional draw distance (2026-11-21), default 0 = game's far (3000 in Tartarus). Lowered in apply() only while
       the far is still the game's (bdrop's raised far is left alone). The Arqa 18F 15 fps case that prompted it was
       a chest's glow part (bug report in the respective notes file), not draw distance */
    float far_clip;     /* > 0: camera far plane in first person (not below the fog plane); 0 = game value  */
    /* Golden Hand (2026-11-22, user): step encounters never pick the rare kind-3 field Shadow, so on moon phases in
       hand_moon (bit p = phase p, 0..15) a step encounter becomes the floor's Hand encounter with hand_pct % */
    u32   hand_moon;    /* phase mask; default HUD labels 2/8 and 7/8, waxing (p 2, 7) and waning (p 14, 9)     */
    u32   hand_pct;     /* chance per step encounter on those phases                                         */
    u32   hand_rec;     /* encounter record we rewrote (0 = none), restored once the battle is over          */
    u32   hand_orig;    /* (slot index << 16) | original encounter id                                        */
    u32   hand_count;   /* debug: Hand battles started                                                       */
    /* Red Shadows (2026-11-29, user): the floor's kind-2 band ("surrounded by a red glow", Elizabeth's Snake Scales
       request) was only reachable once every kind-1 Shadow was gone. On red_moon phases a step encounter takes a red
       Shadow with red_pct % (a real one, else the picked Shadow becomes the floor's red encounter); pturn then lets
       the party open and makes escape certain (RED_KEY handshake, pturn.c "Red Shadows") */
    u32   red_moon;     /* phase mask; default HUD labels 3/8 and 5/8 both ways (p 3, 5, 11, 13)             */
    u32   red_pct;      /* chance per step encounter on those phases                                         */
    u32   red_count;    /* debug: red battles armed                                                          */
} Cfg;
_Static_assert(__builtin_offsetof(Cfg, nr_pass) == 0x90, "fp_norender reads cfg+0x90");

static inline int ptr_ok(u32 p) { return p >= 0x00100000u && p < 0x02000000u && !(p & 3); }

/* EE SQRT.S fd=f0, ft=f12 (EE encodes the source in the ft field) */
static float ee_sqrt(float x) {
    register float in __asm__("$f12") = x;
    register float out __asm__("$f0");
    __asm__ volatile(".word 0x460C0004" : "=f"(out) : "f"(in));
    return out;
}

static u32 player_model(void) {
    u32 mgr = RD32(FLD_MGR_PTR);
    if (!ptr_ok(mgr)) return 0;
    u32 tbl = RD32(mgr + 8);
    if (!ptr_ok(tbl)) return 0;
    u32 obj = RD32(tbl + 4);                 /* category 1 = player */
    /* the field player is id 0x400; battles reuse the list (0x401... with the hero's model) and the
       field camera object, so anything else = not in the field: camera, trails and grid stay off */
    if (!ptr_ok(obj) || RD32(obj) != 0x400u) return 0;
    u32 model = RD32(obj + 0x128);
    return ptr_ok(model) ? model : 0;
}

#define GRID_ADDR 0x01F14000u
#define GMAX 64
typedef struct {
    u32 magic; s32 nx, nz; float ox, oz, cell; u32 sig; u32 pad;
    unsigned short f[GMAX * GMAX];
    /* runtime state */
    u32 smagic; s32 cx, cz, dir; s32 phase, t, dur, cool;
    float ax, az, bx, bz;          /* step from/to (world) */
    s32 dir_from, dir_to;
    u32 prev;                      /* direction bits held last frame */
    u32 steps, turns, bumps, exits;
    u32 live_sig;                  /* debug: signature of the current map */
    u32 xprev;                     /* Cross held last idle frame (edge detection) */
    u32 r3prev;                    /* R3 held last frame                                   */
    s32 talk_inj;                  /* frames left: Cross sent to the game for an ally talk */
    float ex, ez;                  /* exit: facing while the game walks in */
    u32 pend;                      /* buffered turn (4 = left, 8 = right) pressed during a step / cooldown */
    u32 lock;                      /* 1 = camera eye held at (lx, lz) while the hero reaches into a Terminal */
    float lx, lz;
    u32 wait;                      /* frames the hero has been held on a map without its grid (grid_wait) */
    u32 cov;                       /* frames the screen has been covered on a map without its grid (hud_cover) */
    u32 cova;                      /* cover alpha (fades out once the grid lands) */
} Grid;
#define GR ((Grid *)GRID_ADDR)

enum { G_IDLE, G_STEP, G_TURN, G_EXIT, G_BACK, G_REACH, G_PRESS, G_HOLD };

#define GMAGIC 0x32495247u  /* 'GRI2' */

static inline s32 f2i(float x) {                 /* EE cvt.w.s truncates toward zero */
    s32 r;
    __asm__ volatile("cvt.w.s %1, %1\n\tmfc1 %0, %1" : "=r"(r), "+f"(x));
    return r;
}

/* same hash as tools/fpcam.py map_sig() */
static u32 map_sig(void) {
    u32 mgr = RD32(FLD_MGR_PTR);
    if (!ptr_ok(mgr)) return 0;
    u32 tbl = RD32(mgr + 8);
    if (!ptr_ok(tbl)) return 0;
    u32 h = 0x811C9DC5u, n = 0;
    for (u32 cat = 10; cat <= 12; cat += 2) {       /* doors/exits + objects: ids and positions */
        u32 o = RD32(tbl + cat * 4);
        for (u32 k = 0; ptr_ok(o) && k < 64; o = RD32(o + 0xF8), k++) {
            if ((RD32(o) & 0xFF00u) == 0x2B00u) continue;   /* chest/check points: removed when opened */
            n++;
            s32 x = f2i(RDF(o + 4)), z = f2i(RDF(o + 0xC));
            h = (h ^ RD32(o)) * 0x01000193u;
            h = (h ^ (u32)x) * 0x01000193u;
            h = (h ^ (u32)z) * 0x01000193u;
        }
    }
    return h ^ n;
}

#define HGT_ADDR 0x01F18000u
#define HMAGIC 0x31544748u  /* 'HGT1' */
#define HNONE (-32768)
typedef struct { u32 magic, sig; s32 nx, nz; short h[GMAX * GMAX * 16]; } Heights;
#define HG ((Heights *)HGT_ADDR)

#define CHPT_ADDR 0x01F17800u
#define CHPT_MAGIC 0x54504843u
typedef struct { u32 magic, sig, n; float p[16][5]; } ChestPts;

#define OFS_ADDR  0x01F16800u
#define OFS_MAGIC 0x3153464Fu                       /* 'OFS1' */
typedef struct { short i, j; float dx, dz; } CellOfsE;
typedef struct { u32 magic, sig, n; CellOfsE e[64]; } CellOfs;

#define SCRIPT_RUN_PTR 0x007CE580u

#endif
