/* Battle-stage backdrop for first-person Tartarus (2026-11-07).
 *
 * The checkered cubes / green ring of example1.jpg are the Tartarus BATTLE stage (field F251 for Thebel:
 * FIELD/PACK/F251_001.FPC = f251_001.rws texdict + m251_004 ring, m251_031 cubes, m251_013 red, m251_001 light).
 * tools/bdrop.py writes the texdict chunk and the RMDs into BD_BLOB and sets ctl->state = 1. This module wraps the
 * "draw opac field" task (fn 0x0019D410, record found by name, hooked from Python): on the first call it loads
 * everything with the game's own RenderWare readers into a private bump arena (RwMalloc table swapped only during
 * the load), then every frame places each clump's root frame around the current camera and renders its atomics.
 *
 * Game functions (found 2026-11-07 from the RMD loader 0x0034D990):
 *   RwStreamOpen 0x004C58A0 (type 3 = memory, access 1 = read, RwMemory*), RwStreamClose 0x004C5780,
 *   chunk header read 0x004C1970 (stream, hdr: +0 type, +4 size), RwStreamSkip 0x004C5620,
 *   RwStreamFindChunk 0x004C1600, RwTexDictionaryStreamRead 0x004C8680, RpClumpStreamRead 0x004920A0,
 *   RwTexDictionarySetCurrent 0x004D11D0 / GetCurrent 0x004D11F0, RwFrameTransform 0x004CB7F0,
 *   RwEngine memory funcs at 0x00960178: malloc(size,hint) free(p) realloc(p,size,hint) calloc(n,size,hint),
 *   RwGlobals 0x00960070: +0 current camera (valid while drawing).
 * EE rules: no writable globals (state lives in CTL), no doubles/libm, 16-aligned stack, $gp untouched.
 */
typedef unsigned int u32;
typedef int s32;

#define RD32(a)  (*(volatile u32 *)(a))
#define RDF(a)   (*(volatile float *)(a))

#define BD_CTL   0x01F44000u
#define BD_BLOB  0x01F46000u
#define ARENA_LO 0x01F46000u   /* 2026-11-22: EE loads (game file buffers, no blob) also use the blob band: 616 KB.
                                  Arqa-first boot 122 KB + Thebel 4 + 3 props ran out of the old 448 KB (err 0x100,
                                  M221_005 not loaded, no props on Thebel 2F) */
#define ARENA_LO_BLOB 0x01F70000u   /* keeper (python) loads read the blob: their arena starts after it */
#define ARENA_HI 0x01FE0000u   /* 2026-11-18: band extended for Arqa (appended after Thebel) */

#define RW_MEMFUNCS      0x00960178u
#define RW_CURCAM        0x00960070u
#define RW_STREAM_OPEN   0x004C58A0u
#define RW_STREAM_CLOSE  0x004C5780u
#define RW_READ_HDR      0x004C1970u
#define RW_STREAM_SKIP   0x004C5620u
#define RW_TEXDICT_READ  0x004C8680u
#define RW_CLUMP_READ    0x004920A0u
#define RW_TEXDICT_SET   0x004D11D0u
#define RW_TEXDICT_GET   0x004D11F0u
#define RW_FRAME_TRANSFORM 0x004CB7F0u
#define OPAC_FIELD_PROC  0x0019D410u
#define FIELD_CAMERA     0x00198590u   /* returns the field RwCamera (gp-0x4C30) */
#define RW_CAMERA_BEGIN  0x004C9D10u
#define RW_CAMERA_END    0x004C9D00u
#define RW_CAMERA_RECALC 0x004C89A0u   /* frustum/projection update after a clip plane change */
#define RW_RENDERSTATE_SET 0x00960090u  /* RwRenderStateSet function pointer */

#define NCL 8
#define NPROP 16
typedef struct {
    u32   clump;          /* clump index */
    u32   mask;           /* bit k = k-th atomic of the clump's atomic list (RAM order) */
    float cx, cy, cz;     /* centre of those atomics in root-frame space (python, from the RMD) */
    float ang, dist, h;   /* placement around the camera: angle (rad, + drift yaw), distance, height */
    float spin, scale;    /* own yaw (rad, + drift yaw) and scale */
} Prop;
typedef struct {
    u32   magic;          /* 'BDR1' */
    u32   state;          /* 0 none, 1 blob ready (python), 2 loaded, 3 failed (see err) */
    u32   enable;         /* bit i = draw clump i */
    u32   tex_off, tex_len;            /* texdict file (chunk 0x16 first) inside the blob */
    u32   nrmd;
    u32   rmd_off[NCL], rmd_len[NCL];
    u32   clump[NCL];
    u32   dict;
    u32   arena_cur;
    u32   err;
    u32   frames;
    u32   mallocs, frees_kept;
    float scale;          /* whole backdrop scale */
    float yoff;           /* added to camera y */
    float yaw_speed;      /* radians per frame (slow drift) */
    float yaw;            /* current yaw (radians, runtime) */
    u32   follow;         /* 1 = centred on the camera (sky-box), 0 = at (wx, wy, wz) */
    float wx, wy, wz;
    float rot[NCL][12];   /* per clump base matrix rows right/up/at/pos (battle root frames) */
    float cscale[NCL];    /* per clump extra scale (0 = 1) */
    u32   orig_malloc, orig_free, orig_realloc, orig_calloc;   /* saved during the load */
    u32   draws;
    u32   dbg[4];
    float cysc[NCL];      /* per clump extra y scale (0 = 1) */
    float cyoff[NCL];     /* per clump extra y offset */
    u32   nofog;          /* 1 = fog off while drawing the backdrop */
    u32   copies[NCL];    /* per clump: drawn this many times around the camera (0 = 1) */
    u32   skybox;         /* 1 = z test/write off (drawn first: every field surface covers it), cull back */
    u32   task_fn;        /* original function of the hooked task (python fills; 0 = draw opac field) */
    u32   after;          /* 1 = draw after the task's own function (e.g. after "3D Draw Begin") */
    float far;            /* > 0: camera far clip for the rest of the frame (fpcam's fp_end restores the lens) */
    u32   bright[NCL];    /* per clump material colour RGB 1..255 (0 = leave); geometry flag 0x40 modulates */
    /* ---- 2026-11-13: scattered props (single atomics of the stage clumps, each drawn once) ---- */
    u32   nprops;         /* props drawn each frame (0 = none) */
    u32   pbright;        /* material colour for props (0 = leave) */
    u32   seed;           /* python: layout id (floor) the props were rolled for */
    u32   dict2[NCL];     /* per clump: the RMD's own texdict (M221_* carry one), 0 = stage dict */
    Prop  props[NPROP];
    /* ---- 2026-11-23: one block at a time (loads in the game heap, unloads with RW's own destroys) ---- */
    u32   heapmask;       /* bit i = clump i + dict2 i were read with the game's allocator (destroyable) */
    u32   idle;           /* hooked frames since the last backdrop draw (an unload waits for 4) */
    u32   unloads;        /* debug: block sets unloaded */
    u32   loads;          /* debug: clumps read into the heap */
    /* ---- 2026-12-06: fog on the backdrop (Malebolge, user: "the fog does not reach the 3D object") ---- */
    float fogp;           /* != 0 and fog on (nofog 0): camera fog start plane for our draw only (put back after) */
    /* ---- 2026-12-06: backdrop always behind the map (Malebolge 3F, user: a block clipped through a long corridor) ---- */
    float zsh;            /* > 1.5: backdrop depth band top: z = (zsh - 1) * ZB_D / w + 1 for our draw only (put back after) */
} Ctl;
typedef char ctl_fits[sizeof(Ctl) <= 0x800u ? 1 : -1];   /* Job at CTL + 0x800 */
#define C ((Ctl *)BD_CTL)
#define BMAGIC 0x31524442u

static inline int ptr_ok(u32 p) { return p >= 0x00100000u && p < 0x02000000u && !(p & 3); }
static inline int in_arena(u32 p) { return p >= ARENA_LO && p < ARENA_HI; }
/* a file inside the blob (offset) or anywhere in RAM (absolute address >= 0x00100000: a game file buffer) */


/* ---- entry stubs --------------------------------------------------------------------------
 * This module is built as 32-bit MIPS: the compiler saves callee-saved registers with sw/lw, which keeps only
 * their low 32 bits. The EE game keeps 64/128-bit values in s0-s7/fp across calls (sq/lq), so every function
 * the GAME calls (task fn, RW memory table) goes through a stub that saves s0-s7, fp with sq/lq (raw .word,
 * the mips2 assembler has no sq). Found 2026-11-07: bd_realloc_perm clobbered s0/s1 of RW realloc callers and
 * the game died reloading the dungeon after a battle. */
__asm__(".section .text\n.globl bd_free_perm\n.type bd_free_perm, @function\n.set noreorder\nbd_free_perm:\naddiu $sp, $sp, -0xA0\nsw $ra, 0x90($sp)\n.word 0x7FB00000\n.word 0x7FB10010\n.word 0x7FB20020\n.word 0x7FB30030\n.word 0x7FB40040\n.word 0x7FB50050\n.word 0x7FB60060\n.word 0x7FB70070\n.word 0x7FBE0080\njal c_free_perm\nnop\n.word 0x7BB00000\n.word 0x7BB10010\n.word 0x7BB20020\n.word 0x7BB30030\n.word 0x7BB40040\n.word 0x7BB50050\n.word 0x7BB60060\n.word 0x7BB70070\n.word 0x7BBE0080\nlw $ra, 0x90($sp)\njr $ra\naddiu $sp, $sp, 0xA0\n.set reorder\n.previous\n");
__asm__(".section .text\n.globl bd_realloc_perm\n.type bd_realloc_perm, @function\n.set noreorder\nbd_realloc_perm:\naddiu $sp, $sp, -0xA0\nsw $ra, 0x90($sp)\n.word 0x7FB00000\n.word 0x7FB10010\n.word 0x7FB20020\n.word 0x7FB30030\n.word 0x7FB40040\n.word 0x7FB50050\n.word 0x7FB60060\n.word 0x7FB70070\n.word 0x7FBE0080\njal c_realloc_perm\nnop\n.word 0x7BB00000\n.word 0x7BB10010\n.word 0x7BB20020\n.word 0x7BB30030\n.word 0x7BB40040\n.word 0x7BB50050\n.word 0x7BB60060\n.word 0x7BB70070\n.word 0x7BBE0080\nlw $ra, 0x90($sp)\njr $ra\naddiu $sp, $sp, 0xA0\n.set reorder\n.previous\n");
__asm__(".section .text.entry\n.globl bd_opac\n.type bd_opac, @function\n.set noreorder\nbd_opac:\naddiu $sp, $sp, -0xA0\nsw $ra, 0x90($sp)\n.word 0x7FB00000\n.word 0x7FB10010\n.word 0x7FB20020\n.word 0x7FB30030\n.word 0x7FB40040\n.word 0x7FB50050\n.word 0x7FB60060\n.word 0x7FB70070\n.word 0x7FBE0080\njal c_opac\nnop\n.word 0x7BB00000\n.word 0x7BB10010\n.word 0x7BB20020\n.word 0x7BB30030\n.word 0x7BB40040\n.word 0x7BB50050\n.word 0x7BB60060\n.word 0x7BB70070\n.word 0x7BBE0080\nlw $ra, 0x90($sp)\njr $ra\naddiu $sp, $sp, 0xA0\n.set reorder\n.previous\n");
void bd_free_perm(void); void bd_realloc_perm(void); u32 bd_opac(u32 rec);

/* ---- legacy arena (keeper / pnach loads before 2026-11-23): RW's free/realloc table may still hold our filter ---- */
/* after the load: RenderWare may free / realloc blocks of ours later (resource entries were instanced into the
   arena): keep a filter in the memory table so arena pointers never reach the game's heap functions */
__attribute__((used)) void c_free_perm(u32 p) {
    if (!p || in_arena(p)) return;
    ((void (*)(u32))C->orig_free)(p);
}
__attribute__((used)) u32 c_realloc_perm(u32 p, u32 size, u32 hint) {
    if (!p || !in_arena(p)) return ((u32 (*)(u32, u32, u32))C->orig_realloc)(p, size, hint);
    u32 q = ((u32 (*)(u32, u32))C->orig_malloc)(size, hint);
    if (q) {
        u32 n = RD32(p - 4); if (n > size) n = size;
        for (u32 k = 0; k < n; k += 4) RD32(q + k) = RD32(p + k);
    }
    return q;
}
static void filter_mem(void) {
    Ctl *c = C;
    if (!ptr_ok(c->orig_free) || !ptr_ok(c->orig_realloc) || !ptr_ok(c->orig_malloc)) return;
    if (RD32(RW_MEMFUNCS + 4) != (u32)&bd_free_perm) RD32(RW_MEMFUNCS + 4) = (u32)&bd_free_perm;
    if (RD32(RW_MEMFUNCS + 8) != (u32)&bd_realloc_perm) RD32(RW_MEMFUNCS + 8) = (u32)&bd_realloc_perm;
}

/* ---- load -------------------------------------------------------------------------------- */
typedef struct { u32 type, size, version, build, complex_, pad[3]; } Hdr;
typedef struct { u32 start, length; } RwMem;

/* RMD with its own texdict (M221_*: chunk 0x16 before the clump): read it, make it current for the clump */
static u32 read_rmd(u32 data, u32 len, u32 *dict) {
    RwMem mem __attribute__((aligned(16)));
    Hdr h __attribute__((aligned(16)));
    mem.start = data; mem.length = len;
    u32 s = ((u32 (*)(u32, u32, u32))RW_STREAM_OPEN)(3u, 1u, (u32)&mem);
    if (!s) return 0;
    u32 obj = 0;
    for (u32 k = 0; k < 64; k++) {
        if (!((u32 (*)(u32, u32))RW_READ_HDR)(s, (u32)&h)) break;
        if (h.type == 0x16u && !*dict) {
            *dict = ((u32 (*)(u32))RW_TEXDICT_READ)(s);
            if (*dict) ((u32 (*)(u32))RW_TEXDICT_SET)(*dict);
            continue;
        }
        if (h.type == 0x10u) { obj = ((u32 (*)(u32))RW_CLUMP_READ)(s); break; }
        if (h.size > len) break;
        ((u32 (*)(u32, u32))RW_STREAM_SKIP)(s, h.size);
    }
    ((void (*)(u32, u32))RW_STREAM_CLOSE)(s, (u32)&mem);
    return obj;
}

/* ---- draw -------------------------------------------------------------------------------- */
static float sin_t(float x) {                      /* x in [-pi, pi] */
    const float B = 1.2732395f, Cc = -0.4052847f, P = 0.225f;
    float y = B * x + Cc * x * (x < 0 ? -x : x);
    return P * (y * (y < 0 ? -y : y) - y) + y;
}

static void place(u32 i, float px, float py, float pz, float cy, float sy) {
    Ctl *c = C;
    u32 cl = c->clump[i];
    if (!ptr_ok(cl) || RD32(cl) != 2u) return;
    u32 fr = RD32(cl + 4);
    if (!ptr_ok(fr)) return;
    float s = c->scale * (c->cscale[i] > 0.0f ? c->cscale[i] : 1.0f);
    const float *R = c->rot[i];
    float ys = c->cysc[i] > 0.0f ? c->cysc[i] : 1.0f;
    float m[16] __attribute__((aligned(16)));
    for (int r = 0; r < 3; r++) {                  /* row r of (R * Ry(yaw)) * s */
        float x = R[3 * r], y = R[3 * r + 1], z = R[3 * r + 2];
        m[4 * r]     = (x * cy - z * sy) * s;
        m[4 * r + 1] = y * s * ys;
        m[4 * r + 2] = (x * sy + z * cy) * s;
        m[4 * r + 3] = 0.0f;
    }
    /* base offset (battle root position) rotated + scaled */
    float bx = R[9], by = R[10], bz = R[11];
    m[12] = px + (bx * cy - bz * sy) * s;
    m[13] = py + by * s * ys + c->cyoff[i];
    m[14] = pz + (bx * sy + bz * cy) * s;
    m[15] = 0.0f;
    ((void (*)(u32, float *, u32))RW_FRAME_TRANSFORM)(fr, m, 0u);   /* rwCOMBINEREPLACE + dirty */
}

static void render(u32 cl, u32 bright, u32 mask) {
    if (!ptr_ok(cl) || RD32(cl) != 2u) return;
    u32 head = cl + 8, l = RD32(head);
    for (u32 k = 0; ptr_ok(l) && l != head && k < 64; k++, l = RD32(l)) {
        if (k < 32u && !(mask & (1u << k))) continue;
        u32 a = l - 0x40;
        u32 g = RD32(a + 0x18);
        if (bright && ptr_ok(g)) {                  /* RpGeometry +0x20 materials, +0x24 count; RpMaterial +4 RGBA */
            u32 mats = RD32(g + 0x20), nm = RD32(g + 0x24);
            if (bright > 255u) bright = 255u;
            for (u32 j = 0; ptr_ok(mats) && j < nm && j < 16u; j++) {
                u32 mt = RD32(mats + 4 * j);
                if (ptr_ok(mt)) RD32(mt + 4) = (RD32(mt + 4) & 0xFF000000u) | (bright * 0x010101u);
            }
        }
        u32 cb = RD32(a + 0x48);
        if ((RD32(a) & 0x00040000u) && ptr_ok(cb)) ((u32 (*)(u32))cb)(a);   /* flags byte +2: rpATOMICRENDER */
    }
}

#define ZB_D 2500.0f                       /* backdrop parts nearer than this may rise over the band top */
static void draw(void) {
    Ctl *c = C;
    /* the field's model draws (0x001B3E50) take the camera from 0x00198590 and wrap every draw in
       RwCameraBeginUpdate / EndUpdate themselves (RW's current camera is NULL between draws) */
    u32 cam = ((u32 (*)(void))FIELD_CAMERA)();
    if (!ptr_ok(cam) || (RD32(cam) & 0xFFu) != 4u) return;
    /* first person only: fpcam's beginUpdate hook must be live (its fp_end restores the lens incl. far) */
    u32 bu = RD32(cam + 0x18);
    if (bu < 0x01F00000u || bu >= 0x01F14000u) return;   /* fpcam band (0x01F00000 since 2026-11-09; the old
                                                         0x01F10000 gate silently disabled every backdrop) */
    u32 cf = RD32(cam + 4);
    if (!ptr_ok(cf)) return;
    if (c->frames++ < 2u) return;                  /* let a fresh load settle */
    /* begin first: fpcam's beginUpdate hook puts the camera at the eye (fp_end restores the game's) */
    /* RwGlobals +0 current camera, +4 current world. During the battle transition (Shadow contact) the field
       world goes away: drawing then (our begin/end) left the game's next model draws without a world and its
       light-list walk ran on NULL+0x3C (hang at 0x00499C54, 2026-11-07). Only draw with a world, and put both
       globals back exactly as found. */
    u32 save_cam = RD32(RW_CURCAM), save_world = RD32(RW_CURCAM + 4);
    if (!ptr_ok(save_world)) return;
    u32 own = save_cam != cam;                    /* camera not already begun by "3D Draw Begin" */
    /* fog start for our draw (Malebolge): the map fogs 2000 -> far 3000; with our 12 K far the same start left the
       backdrop ~25 % fogged. A lower start (negative = before the eye) thickens it; the begin below takes it */
    float fog_save = RDF(cam + 0x88);
    u32 fog_set = !c->nofog && c->fogp != 0.0f && c->fogp > -1e6f && c->fogp < 1e6f;
    if (fog_set) { RDF(cam + 0x88) = c->fogp; own = 1; }
    if (c->far > 100.0f && c->far < 1e6f && RDF(cam + 0x84) != c->far) {
        /* RwCameraSetFarClipPlane (0x004C9DB0) = write +0x84, recompute (0x004C89A0); its float arg is in $f12
           (EE ABI), so do its two steps here. Re-begin so this draw already uses the new projection. */
        *(volatile float *)(cam + 0x84) = c->far;
        ((void (*)(u32))RW_CAMERA_RECALC)(cam);
        own = 1;
    }
    /* depth: RW z = zScale / w + zShift (cam +0x8C / +0x90). The map (near 5, far 3000) spans ~88.6 (far) .. 65611;
       our 12 K far puts 3.5-12 K at 88.6-155 = map pixels past ~1.9 K lost the z test to the blocks. zsh -87 moves
       the whole backdrop to ~1.6-68, under every map pixel, with the same depth steps among its own parts */
    /* build 2 (live sweep): an offset alone wrapped faces past the far plane below 0 = drawn in FRONT of everything.
       Now both fields: z = A / w + 1 never goes under 1 however far a face reaches, and everything past ZB_D stays
       under zsh (86 < the map's ~88.6 at its far plane) */
    float zs_save = RDF(cam + 0x90), zk_save = RDF(cam + 0x8C);
    u32 zs_set = c->zsh > 1.5f && c->zsh < 60000.0f;
    if (zs_set) { RDF(cam + 0x8C) = (c->zsh - 1.0f) * ZB_D; RDF(cam + 0x90) = 1.0f; own = 1; }
    if (own && !((u32 (*)(u32))RW_CAMERA_BEGIN)(cam)) {
        if (zs_set) { RDF(cam + 0x90) = zs_save; RDF(cam + 0x8C) = zk_save; }
        if (fog_set) RDF(cam + 0x88) = fog_save;
        return;
    }
    float px, py, pz;
    c->dbg[0] = cam; c->dbg[3]++;
    if (c->follow) { px = RDF(cf + 0x80); py = RDF(cf + 0x84); pz = RDF(cf + 0x88); }
    else { px = c->wx; py = c->wy; pz = c->wz; }
    py += c->yoff;
    float yaw = c->yaw + c->yaw_speed;
    if (yaw > 3.14159265f) yaw -= 6.2831853f;
    if (yaw < -3.14159265f) yaw += 6.2831853f;
    if (!(yaw > -4.0f && yaw < 4.0f)) yaw = 0.0f;  /* NaN-safe */
    c->yaw = yaw;
    u32 rs = RD32(RW_RENDERSTATE_SET);
    if (ptr_ok(rs)) {
        u32 z = c->skybox ? 0u : 1u;
        ((u32 (*)(u32, u32))rs)(6u, z);               /* rwRENDERSTATEZTESTENABLE */
        ((u32 (*)(u32, u32))rs)(8u, z);               /* rwRENDERSTATEZWRITEENABLE */
        if (c->skybox) ((u32 (*)(u32, u32))rs)(20u, 2u);   /* rwRENDERSTATECULLMODE = cull back */
        if (c->nofog) ((u32 (*)(u32, u32))rs)(14u, 0u); /* rwRENDERSTATEFOGENABLE */
    }
    /* RwFrameTransform marks the frames dirty; the atomic render takes RwFrameGetLTM, which re-syncs, so one
       clump can be placed and drawn several times per frame (PS2 RW builds the DMA packets immediately) */
    for (u32 i = 0; i < c->nrmd; i++) {
        if (!(c->enable & (1u << i))) continue;
        u32 n = c->copies[i]; if (n < 1u) n = 1u; if (n > 8u) n = 8u;
        float step = 6.2831853f / (float)n;
        for (u32 k = 0; k < n; k++) {
            float a = yaw + step * (float)k;
            while (a > 3.14159265f) a -= 6.2831853f;
            float sy = sin_t(a), hy = a + 1.5707963f;
            if (hy > 3.14159265f) hy -= 6.2831853f;
            place(i, px, py, pz, sin_t(hy), sy);
            render(c->clump[i], c->bright[i], 0xFFFFFFFFu);
            c->draws++;
        }
    }
    /* scattered props: one atomic group per entry, upright, own spin, centre placed at (ang, dist, h) */
    u32 np = c->nprops < NPROP ? c->nprops : NPROP;
    for (u32 j = 0; j < np; j++) {
        const Prop *q = &c->props[j];
        if (q->clump >= c->nrmd) continue;
        u32 cl = c->clump[q->clump];
        if (!ptr_ok(cl) || RD32(cl) != 2u) continue;
        u32 fr = RD32(cl + 4);
        if (!ptr_ok(fr)) continue;
        float a = q->ang + yaw, sp = q->spin + yaw, s = q->scale > 0.0f ? q->scale : 1.0f;
        if (!(a > -20.0f && a < 20.0f) || !(sp > -20.0f && sp < 20.0f)) continue;   /* NaN-safe */
        while (a > 3.14159265f) a -= 6.2831853f;
        while (a < -3.14159265f) a += 6.2831853f;
        while (sp > 3.14159265f) sp -= 6.2831853f;
        while (sp < -3.14159265f) sp += 6.2831853f;
        float sa = sin_t(a), ca = a + 1.5707963f; if (ca > 3.14159265f) ca -= 6.2831853f; ca = sin_t(ca);
        float ss = sin_t(sp), cs = sp + 1.5707963f; if (cs > 3.14159265f) cs -= 6.2831853f; cs = sin_t(cs);
        float m[16] __attribute__((aligned(16)));
        m[0] = cs * s;  m[1] = 0.0f; m[2] = ss * s;  m[3] = 0.0f;     /* rows right / up / at, as place() */
        m[4] = 0.0f;    m[5] = s;    m[6] = 0.0f;    m[7] = 0.0f;
        m[8] = -ss * s; m[9] = 0.0f; m[10] = cs * s; m[11] = 0.0f;
        float tx = px + sa * q->dist, ty = py + q->h, tz = pz + ca * q->dist;
        m[12] = tx - (q->cx * m[0] + q->cy * m[4] + q->cz * m[8]);
        m[13] = ty - (q->cx * m[1] + q->cy * m[5] + q->cz * m[9]);
        m[14] = tz - (q->cx * m[2] + q->cy * m[6] + q->cz * m[10]);
        m[15] = 0.0f;
        ((void (*)(u32, float *, u32))RW_FRAME_TRANSFORM)(fr, m, 0u);
        render(cl, c->pbright, q->mask);
        c->draws++;
    }
    if (ptr_ok(rs) && c->nofog) ((u32 (*)(u32, u32))rs)(14u, 1u);
    if (ptr_ok(rs) && c->skybox) {
        ((u32 (*)(u32, u32))rs)(6u, 1u);
        ((u32 (*)(u32, u32))rs)(8u, 1u);
    }
    if (own) ((u32 (*)(u32))RW_CAMERA_END)(cam);
    if (fog_set) RDF(cam + 0x88) = fog_save;
    if (zs_set) { RDF(cam + 0x90) = zs_save; RDF(cam + 0x8C) = zk_save; }
    RD32(RW_CURCAM) = save_cam; RD32(RW_CURCAM + 4) = save_world;
}

/* ---- file job (release step 4, 2026-11-18): RMDs read from the disc by the game's own file manager -------------
 * 0x00100D80(name, flags) = file request (logs "REQ CDVD %s", name like "field/rmd/M222_001.RMD", normalised to
 * "VOL:\FIELD\RMD\..."; existing requests are shared, refcount +0x35A); the game's CDVD task fills it:
 * +0xC state (4 = loaded), +0x110 data, +0x118 size. 0x00100EC0(req) releases it (frees the buffer at refcount 0).
 * Job at CTL + 0x800: names for clump slots first.. are requested, and once all are loaded the slots point at the
 * game's buffers (absolute rmd_off) and an append load runs (state 4); the requests are released after it. */
#define FILE_REQUEST 0x00100D80u
#define FILE_RELEASE 0x00100EC0u
#define JMAGIC       0x31424A46u          /* 'FJB1' */
#define JMAX         4
typedef struct {
    u32 magic, state;       /* 1 = names ready (python / EE), 2 = waiting, 3 = loading, 0 = idle, 5 = failed */
    u32 n, first;           /* names, first clump slot */
    u32 frames;             /* frames waited */
    u32 req[JMAX];
    char name[JMAX][48];
} Job;
#define JOB ((Job *)(BD_CTL + 0x800u))

/* Is req still OUR request for path ("field/pack/F251_001.FPC")? Record +0x158 = "VOL:" + file name, refcount
 * byte +0x35A. A request made while a floor was still loading came back "loaded" holding another file (Thebel 6F
 * after a Terminal trip, 2026-11-21: boot err 2 = no texdict in it, backdrop off for the session, and the failure
 * path released a record that was no longer ours). Never use or release a record that fails this. */
static int req_is(u32 r, const char *path) {
    if (!ptr_ok(r) || *(volatile unsigned char *)(r + 0x35Au) == 0u) return 0;
    const char *b = path;
    for (const char *p = path; *p; p++) if (*p == '/') b = p + 1;
    volatile const char *s = (volatile const char *)(r + 0x158u);
    if (s[0] != 'V' || s[1] != 'O' || s[2] != 'L' || s[3] != ':') return 0;
    for (int k = 0; k < 40; k++) {
        char x = s[4 + k], y = b[k];
        if (x >= 'a' && x <= 'z') x -= 32;
        if (y >= 'a' && y <= 'z') y -= 32;
        if (x != y) return 0;
        if (!x) return 1;
    }
    return 0;
}

static void job_release(Job *j) {
    for (u32 k = 0; k < j->n && k < JMAX; k++)
        if (req_is(j->req[k], j->name[k])) ((void (*)(u32))FILE_RELEASE)(j->req[k]);
    for (u32 k = 0; k < JMAX; k++) j->req[k] = 0;
}
static void mb_retry(void);

static void job_tick(Ctl *c) {
    Job *j = JOB;
    if (j->magic != JMAGIC) return;
    if (j->state == 1u) {
        if (j->n == 0 || j->n > JMAX || j->first + j->n > NCL || c->state != 2u) { j->state = 5u; return; }
        for (u32 k = 0; k < j->n; k++) j->req[k] = ((u32 (*)(const char *, u32))FILE_REQUEST)(j->name[k], 0u);
        j->frames = 0;
        j->state = 2u;
    } else if (j->state == 2u) {
        u32 ready = 0;
        for (u32 k = 0; k < j->n; k++) {
            if (!req_is(j->req[k], j->name[k])) {      /* recycled by the game (floor change): ask again, untouched */
                j->req[k] = ((u32 (*)(const char *, u32))FILE_REQUEST)(j->name[k], 0u);
                mb_retry();
                continue;
            }
            if (RD32(j->req[k] + 0xC) == 4u && ptr_ok(RD32(j->req[k] + 0x110))) ready++;
        }
        if (ready < j->n) {
            if (++j->frames > 900u) { job_release(j); j->state = 5u; }   /* 30 s: give up */
            return;
        }
        for (u32 k = 0; k < j->n; k++) {
            u32 i = j->first + k;
            c->rmd_off[i] = RD32(j->req[k] + 0x110);
            c->rmd_len[i] = RD32(j->req[k] + 0x118);
            c->clump[i] = 0;
        }
        c->nrmd = j->first + j->n;
        c->state = 4u;                                  /* append load (do_load(1)) this frame */
        j->state = 3u;
    } else if (j->state == 3u && c->state != 4u) {
        job_release(j);                                 /* RW copied everything into its objects */
        for (u32 k = 0; k < j->n; k++) { c->rmd_off[j->first + k] = 0; c->rmd_len[j->first + k] = 0; }
        j->state = 0;
    }
}

/* ---- EE stage logic (release step 4, 2026-11-18; was tools/bdrop.py keep / load / roll_props) -----------------
 * fpcam.c (gate, every pad read) writes the mailbox at CTL + 0xC00 (want, stage, floor) and hooks / unhooks the
 * "3D Draw Begin" task. Here, every hooked frame: the block's own-texdict RMDs read by the file job into the game
 * heap (stage_tick / load_heap below; another block's set is unloaded first), per-stage draw mask + look, props
 * rolled per floor. The catalog of loaded names (CTL + 0x1000) keeps tools/bdrop.py's format. Mbox boot/req/err are
 * unused since 2026-11-23 (no pack boot). */
#define MB_MAGIC   0x31584D42u            /* 'BMX1' */
#define CAT_MAGIC  0x31544143u            /* 'CAT1' */
#define DRAW_BEGIN 0x00199520u            /* "3D Draw Begin" task function (hooked) */
typedef struct {
    u32 magic, want, stage, floor;        /* fpcam.c: want = Tartarus floor in first person, not a guardian floor */
    u32 boot, req, frames, err;           /* boot job: 1 = pack requested, 2 = load started, 9 = failed */
    u32 nroll;                            /* debug: prop rolls */
    u32 retries;                          /* debug: requests re-made because the record was no longer ours (req_is) */
    u32 drop;                             /* fpcam.c: off Tartarus (Dark Hour over / other field): free the set */
} Mbox;                                  /* (fpcam.c clears +0..+0x3F on a new magic; +0x40/+0x44 are its caches) */
#define MB ((Mbox *)(BD_CTL + 0xC00u))
static void mb_retry(void) { MB->retries++; }
#define CAT ((volatile char *)(BD_CTL + 0x1004u))
typedef struct { const char *name; float r[9]; float p[3]; } Prim;
#define ROTY90 { 0, 0, -1, 0, 1, 0, 1, 0, 0 }
#define IDM    { 1, 0, 0, 0, 1, 0, 0, 0, 1 }
static const Prim P251[4] = {
    { "m251_004.RMD", ROTY90, { 0, -853.7f, 0 } },     /* checkered ring */
    { "m251_031.RMD", ROTY90, { 0, 0, 0 } },           /* floating blocks + walls */
    { "m251_013.RMD", IDM, { 0, 0.268f, 0 } },         /* red streaks */
    { "m251_001.RMD", IDM, { 0, 0, 0 } } };            /* floor light */
static const Prim P222[1] = { { "M222_001.RMD", IDM, { 0, -2.5f, 0 } } };   /* Arqa tunnel */
typedef struct { const char *name; u32 mask; float cx, cy, cz, scale; } PoolItem;
/* tools/bdrop.py POOL[251]; atomic masks in RAM order (= reverse of the file order, checked live 2026-11-18) */
static const PoolItem POOL251[9] = {
    { "m251_031.RMD", 0x20u, 93.5f, 248.9f, 2979.3f, 2.6f },
    { "m251_031.RMD", 0x18u, 1075.0f, 504.5f, -2580.8f, 2.6f },
    { "m251_031.RMD", 0x02u, -1447.7f, 157.3f, -2863.8f, 3.0f },
    { "m251_031.RMD", 0x04u, 1764.3f, -3.0f, 1494.5f, 4.0f },
    { "M221_003.RMD", 0x02u, -659.4f, -287.0f, -3321.9f, 3.0f },
    { "M221_003.RMD", 0x01u, 575.7f, 487.4f, -500.0f, 3.0f },
    { "M221_005.RMD", 0xF0u, 840.3f, -26.1f, 1136.9f, 2.2f },
    { "M221_005.RMD", 0x0Fu, 598.5f, -90.9f, -2550.8f, 2.2f },
    { "M221_033.RMD", 0x07u, -2840.4f, 281.9f, 602.9f, 2.4f } };

static int str_eq(const volatile char *a, const char *b, int ci) {
    for (int k = 0; k < 15; k++) {
        char x = a[k], y = b[k];
        if (ci) { if (x >= 'A' && x <= 'Z') x += 32; if (y >= 'A' && y <= 'Z') y += 32; }
        if (x != y) return 0;
        if (!x) return 1;
    }
    return 1;
}
static u32 cat_n(Ctl *c) {
    if (RD32(BD_CTL + 0x1000u) != CAT_MAGIC || (c->state != 2u && c->state != 4u)) return 0;
    return c->nrmd < NCL ? c->nrmd : NCL;
}
static s32 cat_find(Ctl *c, const char *name) {
    u32 n = cat_n(c);
    for (u32 i = 0; i < n; i++) if (str_eq(CAT + 16 * i, name, 0)) return (s32)i;
    return -1;
}
static void cat_set(u32 i, const char *name) {
    volatile char *d = CAT + 16 * i;
    int k = 0;
    for (; k < 15 && name[k]; k++) d[k] = name[k];
    for (; k < 16; k++) d[k] = 0;
}
static void write_look(Ctl *c, u32 k, const char *name, const float *r, const float *p) {
    for (int q = 0; q < 9; q++) c->rot[k][q] = r[q];
    for (int q = 0; q < 3; q++) c->rot[k][9 + q] = p[q];
    c->cscale[k] = 0.0f; c->cysc[k] = 0.0f; c->cyoff[k] = 0.0f; c->copies[k] = 0; c->bright[k] = 0;
    if (str_eq(name, "M222_001.RMD", 0)) c->bright[k] = 48u;     /* LOOK: Arqa tunnel (user: "too bright") */
    /* LOOK: Tziah ring at 13.7-19.3 K from the centre, beyond the 12 K far clip: 0.6 puts it at 8.2-11.6 K (user OK
       2026-11-24: "background now loads"); floor disc hidden by fpcam BS_DEF mode 6 */
    if (str_eq(name, "M224_011.RMD", 0)) c->cscale[k] = 0.6f;
    /* LOOK: Adamah spiral at 6.2-18.7 K, the outer pieces past the far clip: 0.6 (user chose it live 2026-11-24) */
    if (str_eq(name, "M226_001.RMD", 0)) c->cscale[k] = 0.6f;
    /* LOOK: Malebolge (Abyss 41, 2026-12-06): the game's fog on the backdrop (user: blocks too crisp in the pink
       haze), thickened: start -6000 with our 12 K far = ~60 % at 5 K. Set back to off on a block change */
    if (str_eq(name, "M241_002.RMD", 0)) { c->nofog = 0u; c->fogp = -6000.0f; c->zsh = 86.0f; }
    /* LOOK: Abyss 43 (2026-12-07, user: parts drawn over far walls like Malebolge 3F): same depth band + same fog */
    if (str_eq(name, "M243_011.RMD", 0)) { c->nofog = 0u; c->fogp = -6000.0f; c->zsh = 86.0f; }
    /* Abyss 42: shard ring only 0.5-2 K from the camera: Malebolge's -6000 whited it out; 4000 chosen live (user) */
    if (str_eq(name, "M242_001.RMD", 0)) { c->nofog = 0u; c->fogp = 4000.0f; c->zsh = 86.0f; }
    /* Abyss 44 (2026-12-08): dome + poles at 3.4-12.5 K like Malebolge / Abyss 43: same start look, tune live */
    if (str_eq(name, "M244_011.RMD", 0)) { c->nofog = 0u; c->fogp = -6000.0f; c->zsh = 86.0f; }
    /* Abyss 45 (2026-12-08, Ptolomea): fire-check ring shells 2-7 K + tile blocks 2-4 K, Malebolge start look */
    if (str_eq(name, "M245_002.RMD", 0)) { c->nofog = 0u; c->fogp = -6000.0f; c->zsh = 86.0f; }
    /* LOOK: Monad (2026-12-11, chosen live with the user): fog OFF like Thebel / Arqa (the Abyss fog -6000 blacked the
       ring out), depth band 86. Ring x2 (4.85 -> 9.7 K: above the tall corridor walls) at full brightness (grey
       B4B4B4 a128, unlit: invisible otherwise); M227_031 x2.5 (its arena walls / floor pieces at 1.4-2.8 K drew over
       the map: now ~3.5-7 K, behind the band) dimmed to 80 like Thebel */
    if (str_eq(name, "M227_004.RMD", 0)) { c->zsh = 86.0f; c->cscale[k] = 2.0f; c->bright[k] = 255u; }
    if (str_eq(name, "M227_031.RMD", 0)) { c->cscale[k] = 2.5f; c->bright[k] = 80u; }
    /* Thebel look (tools/bdrop.py DEFAULTS, user 2026-11-07), by name since 2026-11-22: after an Arqa-first boot the
       Thebel clumps are appended into later slots (they were set on slots 0/1 by the Thebel boot only) */
    if (str_eq(name, "m251_004.RMD", 0)) { c->cysc[k] = 1.5f; c->cyoff[k] = 775.0f; c->bright[k] = 80u; }
    if (str_eq(name, "m251_031.RMD", 0)) { c->cscale[k] = 3.0f; c->cyoff[k] = 1500.0f; c->copies[k] = 4u; c->bright[k] = 80u; }
}
static const float IDR[9] = IDM, ZP[3] = { 0, 0, 0 };

/* append names (own texdict, /FIELD/RMD) through the file job; 0 = not started */
static int job_append(Ctl *c, const char *const *names, u32 n) {
    Job *j = JOB;
    u32 first = cat_n(c);
    if (!n || n > JMAX || first + n > NCL || (j->magic == JMAGIC && j->state >= 1u && j->state <= 3u)) return 0;
    static const char pre[] = "field/rmd/";
    for (u32 k = 0; k < n; k++) {
        const Prim *pr = 0;
        for (u32 q = 0; q < 4; q++) if (str_eq(P251[q].name, names[k], 0)) pr = &P251[q];
        if (str_eq(P222[0].name, names[k], 0)) pr = &P222[0];
        write_look(c, first + k, names[k], pr ? pr->r : IDR, pr ? pr->p : ZP);
        cat_set(first + k, names[k]);
        int q = 0;
        for (; pre[q]; q++) j->name[k][q] = pre[q];
        for (int t = 0; names[k][t] && q < 47; t++, q++) j->name[k][q] = names[k][t];
        for (; q < 48; q++) j->name[k][q] = 0;
    }
    j->state = 0; j->n = n; j->first = first; j->magic = JMAGIC; j->state = 1u;
    return 1;
}

static u32 rng_next(u32 *s) { u32 x = *s; x ^= x << 13; x ^= x >> 17; x ^= x << 5; *s = x; return x; }
static float rng_uni(u32 *s, float a, float b) { return a + (b - a) * (float)(rng_next(s) >> 8) * (1.0f / 16777216.0f); }

/* 6 of the pool, spaced around the player (tools/bdrop.py roll_props; own RNG: layouts differ from Python's) */
static void roll_props(Ctl *c, u32 stage, u32 floor) {
    /* pool items whose clump is loaded (2026-11-22: a clump that failed to load no longer blocks every prop; with all
       9 loaded the rolls are the same as before) */
    s32 ci[9];
    u32 order[9], n = 0;
    for (u32 k = 0; k < 9; k++) {
        ci[k] = cat_find(c, POOL251[k].name);
        if (ci[k] >= 0 && ptr_ok(c->clump[ci[k]])) order[n++] = k;
    }
    if (!n) return;
    u32 s = floor * 7919u + stage + 0x9E3779B9u, np = n < 6u ? n : 6u;
    for (u32 k = 0; k < np; k++) { u32 r = k + rng_next(&s) % (n - k), t = order[k]; order[k] = order[r]; order[r] = t; }
    float base = rng_uni(&s, -3.1f, 3.1f);
    c->nprops = 0;
    for (u32 k = 0; k < np; k++) {
        const PoolItem *it = &POOL251[order[k]];
        Prop *q = &c->props[k];
        float ang = base + (float)k * 6.2831853f / (float)np + rng_uni(&s, -0.3f, 0.3f);
        while (ang > 3.14159265f) ang -= 6.2831853f;
        while (ang < -3.14159265f) ang += 6.2831853f;
        q->clump = (u32)ci[order[k]]; q->mask = it->mask; q->cx = it->cx; q->cy = it->cy; q->cz = it->cz;
        q->ang = ang; q->dist = rng_uni(&s, 7500.0f, 10000.0f); q->h = rng_uni(&s, 900.0f, 3600.0f);
        q->spin = rng_uni(&s, -3.1f, 3.1f); q->scale = it->scale;
    }
    c->pbright = 40u;                                 /* half of the ring's 80 (user) */
    c->seed = floor;
    c->nprops = np;
    MB->nroll++;
}


/* ---- one block at a time (2026-11-23) ------------------------------------------------------------------------
 * Every block's backdrop is a set of /FIELD/RMD files that carry their OWN texdict (chunk 0x16 first; checked for
 * M221_*, M222_001, M223_011, M224_011, M225_011, M226_001, M251_*), read by the file job and loaded with the game's
 * own allocator (no arena: an arena cannot be reset, RW free lists may grow pages in it). Changing block: hide, wait
 * 4 hooked frames (no DMA packet of ours left), destroy every clump (RpClumpDestroy 0x00491EA0) then every texdict
 * (RwTexDictionaryDestroy 0x004D0D10; textures are refcounted at +0x54, clumps go first), clear the catalog, load the
 * next set. Loads and unloads wait for gridb to be idle (it scans all RAM for atomics; it skips our clumps by pointer,
 * gridb.c gb_bd_clump) and for heap room (newlib break). Legacy arena sets (older loads, savestates) are dropped, not
 * destroyed. The battle-pack boot (FPC + PAC parse) is gone: its shared request broke a guardian arena (2026-11-22). */
#define RP_CLUMP_DESTROY   0x00491EA0u
#define RW_TEXDICT_DESTROY 0x004D0D10u
#define NEWLIB_BRK         0x0077F494u
#define BRK_MAX            0x01D80000u   /* gridb caps its own blocks at 0x01E80000: leave it room */
#define GB_STATE           0x01F30000u   /* gridb: +0 'GBS1', +8 phase (0 = idle) */
static const char *const N251[7] = { "m251_004.RMD", "m251_031.RMD", "m251_013.RMD", "m251_001.RMD",
                                     "M221_003.RMD", "M221_033.RMD", "M221_005.RMD" };
static const char *const N222[1] = { "M222_001.RMD" };
static const char *const N223[1] = { "M223_011.RMD" };   /* Yabbashah: stage 223 confirmed live 2026-11-23 */
static const char *const N224[1] = { "M224_011.RMD" };   /* Tziah, Harabah, Adamah: stage ids UNCONFIRMED */
static const char *const N225[1] = { "M225_011.RMD" };
static const char *const N226[1] = { "M226_001.RMD" };
/* The Answer, Abyss of Time (2026-12-06): Malebolge (field 41) battles on stage 241 (confirmed live). M241_002 = the
   f241_check01 ring (UV scroll, fpcam BS_DEF) + tile blocks; M241_001 (floor light) and the arena world left out */
static const char *const N241[1] = { "M241_002.RMD" };
/* Abyss field 43 (2026-12-07, "Malebolge 9F" onward): battles on stage 243/1 (confirmed live). M243_011 = Yabbashah's
   M223_011 layout re-textured (same 23 frames / 18 atomics; fpcam animates it with the 223 table) */
static const char *const N243[1] = { "M243_011.RMD" };
/* Abyss field 42 (2026-12-07): battles on stage 242/1 (confirmed live). M242_001 = the purple shard ring (UV scroll,
   fpcam BS_DEF); the arena world (grey rings + floor) left out */
static const char *const N242[1] = { "M242_001.RMD" };
/* Abyss field 44 (2026-12-08, Cocytus 10F): battles on stage 244/1 (confirmed live, raw 0x000100F4). M244_011 = half
   dome (untextured, 208/209/255 a128) + 6 lone poles + Tziah's pole group (fpcam BS_DEF bob); arena world left out */
static const char *const N244[1] = { "M244_011.RMD" };
/* Abyss field 45 (2026-12-08, Ptolomea 9F): battles on stage 245/1 (confirmed live, raw 0x000100F5). M245_002 = two
   f245_check01 ring shells (UV scroll) + floating tile blocks (two bob, fpcam BS_DEF); M245_001 (light shaft, 8 tris)
   and the arena world left out, like Malebolge's M241_001 */
static const char *const N245[1] = { "M245_002.RMD" };
/* Monad (field 27, 2026-12-11): battles on stage 227/1 (confirmed live, raw 0x000100E3). M227_004 = the f227_check01
   twisted ring (UV scroll), M227_031 = 4 wall07 shells + floating floor pieces (two linear bobs, fpcam BS_DEF mode 7);
   M227_001 (light sheet), M227_013 (red streaks, one round the camera like Yabbashah's red01) and the arena world
   (arches) left out. Two clumps: every listed clump of a non-Thebel stage is drawn (stage_tick) */
static const char *const N227[2] = { "M227_004.RMD", "M227_031.RMD" };
typedef struct { u32 stage, n; const char *const *names; } Stage;   /* names[0] = the clump drawn whole */
#define NSTG 12u
static const Stage STG[NSTG] = { { 251u, 7u, N251 }, { 222u, 1u, N222 }, { 223u, 1u, N223 },
                                 { 224u, 1u, N224 }, { 225u, 1u, N225 }, { 226u, 1u, N226 }, { 241u, 1u, N241 },
                                 { 243u, 1u, N243 }, { 242u, 1u, N242 }, { 244u, 1u, N244 }, { 245u, 1u, N245 },
                                 { 227u, 2u, N227 } };

static int gb_idle(void) { return RD32(GB_STATE) != 0x31534247u || RD32(GB_STATE + 8u) == 0u; }

/* ---- part animation: MOVED to fpcam.c (bs_find / bs_tick, 2026-11-24: this module's 16 KB were full) -----------
 * bdrop only says which stage's set is fully loaded (SPIN_REQ) and clears the slots when it unloads. Slot layout and
 * defs live in fpcam.c (BS_DEF: Yabbashah spins / coil swings, Tziah pole bob). Old source: the respective backup file */
#define SPIN_N     (*(volatile u32 *)(BD_CTL + 0xCF8u))
#define SPIN_STAGE (*(volatile u32 *)(BD_CTL + 0xCFCu))
#define SPIN_REQ   (*(volatile u32 *)(BD_CTL + 0xCF4u))

static void ctl_init(Ctl *c) {
    u32 *w = (u32 *)c;
    for (u32 k = 0; k < sizeof(Ctl) / 4; k++) w[k] = 0;
    for (u32 k = 0; k < 16u * NCL; k++) CAT[k] = 0;
    RD32(BD_CTL + 0x1000u) = CAT_MAGIC;
    c->scale = 1.0f; c->yaw_speed = 0.0005f; c->follow = 1u;
    c->task_fn = DRAW_BEGIN; c->after = 1u;
    c->nofog = 1u; c->far = 12000.0f;
    c->state = 2u;
    c->magic = BMAGIC;
    SPIN_N = 0; SPIN_STAGE = 0; SPIN_REQ = 0;
}

/* state 4 (file job done): read the new slots with the game's allocator */
/* LOOK (2026-11-29, Harabah 172F, user): the dotted cubes (32 atomics, texture f225_001_wall02) float 1.8-2.8 K from
 * the camera, nearer than corridor walls: one drew over the wall past the stairs. Each cube frame is scaled x3 about the
 * camera (rows x3, position 3 (p + root) - root): same look, 4.1-9.4 K away (past the map's 3 K clip, inside the
 * backdrop's 12 K). The whole set can't be scaled: BG01 already reaches 17 K. Once per load (file frames). */
#define CUBE_K 3.0f
static void cube_push(u32 cl, const float *root) {
    u32 head = cl + 8, l = RD32(head);
    for (u32 n = 0; ptr_ok(l) && l != head && n < 64u; n++, l = RD32(l)) {
        u32 a = l - 0x40u, fr = RD32(a + 4), g = RD32(a + 0x18);
        u32 mats = ptr_ok(g) ? RD32(g + 0x20) : 0, mt = ptr_ok(mats) ? RD32(mats) : 0, tx = ptr_ok(mt) ? RD32(mt) : 0;
        if (!ptr_ok(fr) || !ptr_ok(tx) || !str_eq((const volatile char *)(tx + 0x10u), "f225_001_wall02", 0)) continue;
        float m[16] __attribute__((aligned(16)));
        for (u32 q = 0; q < 16u; q++) m[q] = RDF(fr + 0x10u + 4u * q) * ((q & 3u) == 3u ? 0.0f : CUBE_K);
        for (u32 q = 0; q < 3u; q++) m[12 + q] += (CUBE_K - 1.0f) * root[q];
        ((void (*)(u32, float *, u32))RW_FRAME_TRANSFORM)(fr, m, 0u);
    }
}

static void load_heap(void) {
    Ctl *c = C;
    c->state = 3;
    u32 old = ((u32 (*)(void))RW_TEXDICT_GET)();
    if (c->nrmd > NCL) c->nrmd = NCL;
    for (u32 i = 0; i < c->nrmd; i++) {
        if (c->clump[i] || !c->rmd_off[i]) continue;
        c->dict2[i] = 0;
        c->clump[i] = read_rmd(c->rmd_off[i], c->rmd_len[i], &c->dict2[i]);
        ((u32 (*)(u32))RW_TEXDICT_SET)(old);
        if (c->clump[i]) {
            c->heapmask |= 1u << i; c->loads++;
            /* no tuned base (identity at 0): take the file's root frame = the battle's root (M223_011 sits at z 4986
               with every part at -4986; centred on the camera it left one side empty, 2026-11-23) */
            float *R = c->rot[i];
            u32 fr = RD32(c->clump[i] + 4), dflt = 1;
            for (int q = 0; q < 12; q++)                  /* bit compare (EE: no unordered FPU compares) */
                if (((volatile u32 *)R)[q] != ((q == 0 || q == 4 || q == 8) ? 0x3F800000u : 0u)) dflt = 0;
            if (dflt && ptr_ok(fr))
                for (int q = 0; q < 12; q++) {
                    float v = RDF(fr + 0x10u + 16u * (u32)(q / 3) + 4u * (u32)(q % 3));
                    if (v > -1e6f && v < 1e6f) R[q] = v;
                }
            if (str_eq(CAT + 16u * i, "M225_011.RMD", 0)) cube_push(c->clump[i], R + 9);
        }
        else {
            c->err |= 2u << i;
            if (ptr_ok(c->dict2[i])) ((u32 (*)(u32))RW_TEXDICT_DESTROY)(c->dict2[i]);
            c->dict2[i] = 0;
        }
    }
    c->frames = 0;
    c->state = 2u;
}

static void unload_all(Ctl *c) {
    u32 at[64];
    for (u32 i = 0; i < NCL; i++) {
        u32 cl = c->clump[i];
        if (!((c->heapmask >> i) & 1u) || !ptr_ok(cl) || in_arena(cl) || RD32(cl) != 2u) continue;
        u32 head = cl + 8, l = RD32(head), n = 0;
        for (; ptr_ok(l) && l != head && n < 64u; l = RD32(l)) at[n++] = l - 0x40u;
        ((u32 (*)(u32))RP_CLUMP_DESTROY)(cl);
        /* freed RW entries keep their contents: clear the type words so gridb's RAM scan never takes them */
        for (u32 k = 0; k < n; k++) RD32(at[k]) = 0;
        RD32(cl) = 0;
    }
    for (u32 i = 0; i < NCL; i++) {
        u32 d = c->dict2[i];
        if (((c->heapmask >> i) & 1u) && ptr_ok(d) && !in_arena(d)) ((u32 (*)(u32))RW_TEXDICT_DESTROY)(d);
    }
    for (u32 i = 0; i < NCL; i++) { c->clump[i] = 0; c->dict2[i] = 0; c->rmd_off[i] = 0; c->rmd_len[i] = 0; }
    for (u32 k = 0; k < 16u * NCL; k++) CAT[k] = 0;
    c->nrmd = 0; c->enable = 0; c->nprops = 0; c->seed = 0; c->heapmask = 0; c->dict = 0; c->err = 0;
    c->nofog = 1u; c->fogp = 0.0f; c->zsh = 0.0f;     /* per-stage fog + depth (write_look) */
    SPIN_N = 0; SPIN_STAGE = 0; SPIN_REQ = 0;
    c->unloads++;
}

/* every hooked frame before the loads / draw: returns 1 = draw allowed */
static int stage_tick(Ctl *c) {
    Mbox *b = MB;
    if (!b->want) {
        /* drop (2026-11-29): a set kept after Tartarus pinned the newlib heap top (its geometry was the highest live
         * block): the 7/20 anime P3CT010 needs one 4.5 MB block under the heap end 0x01F60000 and was skipped with
         * 6.4 MB free below. Off Tartarus fpcam keeps this hook until the set is destroyed. */
        if (b->drop && c->magic == BMAGIC && c->state == 2u && c->nrmd) {
            Job *j = JOB;
            c->enable = 0; c->nprops = 0;
            if (!(j->magic == JMAGIC && j->state >= 1u && j->state <= 3u) && c->idle >= 4u && gb_idle()) {
                unload_all(c);
                if (j->magic == JMAGIC && j->state == 5u) j->state = 0;
            }
        }
        return 0;
    }
    const Stage *st = 0;
    for (u32 q = 0; q < NSTG; q++) if (STG[q].stage == b->stage) st = &STG[q];
    if (!st) return 0;
    if (c->magic != BMAGIC) ctl_init(c);
    if (c->state != 2u) return 0;
    Job *j = JOB;
    int busy = j->magic == JMAGIC && j->state >= 1u && j->state <= 3u;
    u32 n = cat_n(c), foreign = 0;
    for (u32 i = 0; i < n; i++) {
        u32 in = 0;
        for (u32 q = 0; q < st->n; q++) if (str_eq(CAT + 16 * i, st->names[q], 0)) in = 1;
        if (!in) foreign = 1;
    }
    if (foreign) {                                    /* another block's set: hide, then unload it */
        c->enable = 0; c->nprops = 0;
        if (busy || c->idle < 4u || !gb_idle()) return 0;
        unload_all(c);
        if (j->magic == JMAGIC && j->state == 5u) j->state = 0;   /* a failed job belonged to the old block */
        return 0;
    }
    if (busy) return 1;
    if (j->magic == JMAGIC && j->state == 5u) return 0;          /* failed: off for this block */
    const char *miss[8];
    u32 nm = 0;
    for (u32 q = 0; q < st->n; q++) if (cat_find(c, st->names[q]) < 0) miss[nm++] = st->names[q];
    if (nm) {
        if (gb_idle() && RD32(NEWLIB_BRK) < BRK_MAX) job_append(c, miss, nm > JMAX ? JMAX : nm);
        return 1;
    }
    s32 k = cat_find(c, st->names[0]);
    if (k < 0) return 0;
    c->enable = 1u << k;
    if (st->stage != 251u)                             /* Thebel's other names are props; elsewhere all drawn */
        for (u32 q = 1; q < st->n; q++) { s32 kq = cat_find(c, st->names[q]); if (kq >= 0) c->enable |= 1u << kq; }
    if (SPIN_REQ != st->stage) SPIN_REQ = st->stage;   /* fpcam bs_tick finds + animates the parts */
    if (st->stage == 251u) { if (c->seed != b->floor || !c->nprops) roll_props(c, 251u, b->floor); }
    else c->nprops = 0;
    return 1;
}

__attribute__((used))
u32 c_opac(u32 rec) {
    Ctl *c = C;
    /* the EE hooks "3D Draw Begin" and draws after it; a keeper-driven load sets task_fn / after itself */
    u32 fn = c->magic == BMAGIC && ptr_ok(c->task_fn) && c->task_fn < 0x01000000u ? c->task_fn : DRAW_BEGIN;
    u32 after = c->magic == BMAGIC ? c->after : 1u;
    u32 r = 0, ran = 0;
    if (after) { r = ((u32 (*)(u32))fn)(rec); ran = 1; }
    int ok = MB->magic == MB_MAGIC ? stage_tick(c) : 1;          /* no mailbox: keeper-driven (old behaviour) */
    if (c->magic == BMAGIC) {
        job_tick(c);
        u32 d0 = c->draws;
        if (c->state == 4u) load_heap();                /* (state 1 = keeper blob load: removed 2026-11-23) */           /* file job done: the new slots, game allocator */
        else if (c->state == 2u) { filter_mem(); if (c->enable && ok) draw(); }
        if (c->draws != d0) c->idle = 0; else if (c->idle < 1000u) c->idle++;
    }
    if (!ran) r = ((u32 (*)(u32))fn)(rec);
    return r;
}
