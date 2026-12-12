/* First-person Tartarus for P3 FES: camera, grid movement, HUD, gate (started 2026-11-06).
 *
 * Installed by tools/fpcam.py as the field camera's beginUpdate callback (RwCamera+0x18):
 * every frame, just before RenderWare builds the view, the camera frame is set to the
 * player's eye (head height, player facing), then the original callback runs.
 *
 * Verified on the school 1F (user savestate 1):
 *   player     = field category 1: *(*(*(0x007CD540)+8)+4) -> obj, obj+0x128 -> model
 *   model      : +0x20 facing (x,y,z), +0x30 position (y = floor)
 *   cam frame  : RwCamera+4; its world matrix = local * parent (parent = follow rig, a root
 *                frame: parent world = parent local). Matrices are row-vector: v' = v * M.
 * EE rules (tools/build_module.py checks them): no doubles, no libm, no writable globals,
 * 16-byte stack, $gp untouched.
 */
#include "common.h"   /* types, memory macros, Cfg, grid / heights / chest / offset tables (shared with gridb) */
#define RW_CAMERA_SET_VIEW_WINDOW 0x004C9F90u
#define RW_CAMERA_RECALC 0x004C89A0u   /* frustum/projection update after a clip plane change */


__attribute__((section(".cfg"), used))
volatile Cfg cfg = { 1u, 0u, 150.0f, 0.0f, 1.0f, 10.0f, 0.62f, 0.466f, 5.0f, 0u, 0u, 0u, 0u, 0u, 0u,
                     0u, 18u, 8u, 3u, 6u, 40u, 0u, 0u, 0u, 1u, 2.0f, 0u, 640.0f,
                     1u, 8u, 7u,     /* x_block 0: swing patched out */
                     1u, 0u, 0u, 0u, 0u, 0u,
                     1u, 4000000u, 1500000u,
                     1u, 0.0f,
                     (1u << 2) | (1u << 7) | (1u << 9) | (1u << 14), 50u, 0u, 0u, 0u,
                     (1u << 3) | (1u << 5) | (1u << 11) | (1u << 13), 50u, 0u };


/* The game sets the camera frame's LOCAL matrix itself (per room for fixed cameras, an offset behind the
 * hero for the follow camera) and the lens. apply() saves them before overriding and fp_end puts them back
 * after the frame is drawn, so game logic and an uninstall always find the game's own camera. */
#define CAMSAVE_ADDR 0x01F17200u           /* after the ally scratch (0x01F17000 + 0x110) */
#define RW_FRAME_TRANSFORM 0x004CB7F0u    /* RwFrameTransform(frame, matrix, combine): local op + dirty list */
typedef struct { u32 valid, cam, frame, proj; u32 local[16]; u32 lens[12]; } CamSave;   /* lens = cam+0x60..0x90 */
#define CS ((CamSave *)CAMSAVE_ADDR)

static void cam_save(u32 cam, u32 frame) {
    CamSave *cs = CS;
    if (cs->valid == 0x53564143u) return;              /* 'CAVS': already saved this frame */
    for (int k = 0; k < 16; k++) cs->local[k] = RD32(frame + 0x10 + 4 * k);
    for (int k = 0; k < 12; k++) cs->lens[k] = RD32(cam + 0x60 + 4 * k);
    cs->proj = RD32(cam + 0x14); cs->cam = cam; cs->frame = frame;
    cs->valid = 0x53564143u;
}

/* Keep the game's own (third-person) camera turned the way the hero faces. Tartarus draws/brightens map
 * blocks from that camera's view, and it only turns with L1/R1 (RwFrame rotations accumulated in the camera
 * frame's LOCAL matrix: no yaw variable) or when the hero really walks, so after grid turns the parts of
 * the floor behind the game camera stayed black until the hero came close (slot 4; R1 revealed them).
 * The saved local (an orbit around the parent pivot) is rotated about the vertical axis so its horizontal
 * "at" equals the hero's facing; the player never sees this camera. */
static void game_cam_follow(CamSave *cs) {
    u32 model = player_model();
    if (!model) return;
    float hx = RDF(model + 0x20), hz = RDF(model + 0x28);
    float *L = (float *)cs->local;
    float ax = L[8], az = L[10];                       /* local "at" (row 2) */
    u32 parent = RD32(cs->frame + 4);
    if (ptr_ok(parent) && RD32(parent) == 0u) {        /* to world with the parent LTM rotation */
        const volatile float *P = (const volatile float *)(parent + 0x50);
        float wx = L[8] * P[0] + L[9] * P[4] + L[10] * P[8];
        float wz = L[8] * P[2] + L[9] * P[6] + L[10] * P[10];
        ax = wx; az = wz;
    }
    float la = ee_sqrt(ax * ax + az * az), lh = ee_sqrt(hx * hx + hz * hz);
    if (!(la > 0.05f && la < 10.0f && lh > 0.5f && lh < 2.0f)) return;   /* NaN-safe; straight down: skip */
    ax /= la; az /= la; hx /= lh; hz /= lh;
    float c = ax * hx + az * hz, sn = ax * hz - az * hx; /* rotation taking (ax,az) to (hx,hz) */
    if (c > 0.9999f) return;
    for (int r = 0; r < 4; r++) {                      /* rows right/up/at and the orbit position */
        float x = L[4 * r], z = L[4 * r + 2];
        L[4 * r] = x * c - z * sn;
        L[4 * r + 2] = x * sn + z * c;
    }
}

static void cam_restore(void) {
    CamSave *cs = CS;
    if (cs->valid != 0x53564143u) return;
    cs->valid = 0;
    if (!ptr_ok(cs->cam) || RD32(cs->cam + 4) != cs->frame) return;
    for (int k = 0; k < 12; k++) RD32(cs->cam + 0x60 + 4 * k) = cs->lens[k];
    RD32(cs->cam + 0x14) = cs->proj;
    /* the game's local back THROUGH RwFrameTransform (0x004CB7F0, REPLACE: sets +0x10 and puts the frame on
       RenderWare's dirty list), so the next beginUpdate rebuilds LTM + view matrix from it. A plain
       write left the first-person view matrix in place in static rooms (and after an uninstall). */
    game_cam_follow(cs);
    u32 m[16] __attribute__((aligned(16)));
    for (int k = 0; k < 16; k++) { m[k] = cs->local[k]; RD32(cs->frame + 0x10 + 4 * k) = cs->local[k]; }
    ((void (*)(u32, u32 *, u32))RW_FRAME_TRANSFORM)(cs->frame, m, 0u);   /* rwCOMBINEREPLACE */
}

static int eye_lock(float *x, float *z);

/* last first-person pose. The main menu (Triangle, slot 4 2026-11-08) empties the field's category-1 list while
   the scene is still drawn (menu-open transition): without the hero, the game's own camera showed up, which
   game_cam_follow keeps ~960 behind the hero (here behind a wall: a dark slab). While that list is EMPTY the
   last pose is kept; battles fill it with 0x401... (not empty), so they keep the game's camera. */
#define LASTPOSE_ADDR 0x01F17300u          /* after CamSave (0x01F17200 + 0x80) */
typedef struct { u32 valid; float D[12]; } LastPose;
#define LP ((LastPose *)LASTPOSE_ADDR)

static int party_list_empty(void) {
    u32 mgr = RD32(FLD_MGR_PTR);
    if (!ptr_ok(mgr) || !ptr_ok(RD32(mgr + 8))) return 0;
    return RD32(RD32(mgr + 8) + 4) == 0u;
}

static void apply(u32 cam) {
    u32 frame = RD32(cam + 4);
    if (!ptr_ok(frame)) return;
    LastPose *lp = LP;
    float D[12];
    u32 model = player_model();
    if (!model) {
        if (lp->valid != 0x45534F50u || !party_list_empty()) { lp->valid = 0; return; }   /* 'POSE' */
        for (int k = 0; k < 12; k++) D[k] = lp->D[k];
    } else {
        float fx = RDF(model + 0x20), fz = RDF(model + 0x28);
        float px = RDF(model + 0x30), py = RDF(model + 0x34), pz = RDF(model + 0x38);
        eye_lock(&px, &pz);                        /* Terminal reach: the eye stays on the hero's cell */
        float l = ee_sqrt(fx * fx + fz * fz);
        if (!(l > 0.01f && l < 100.0f)) return;
        if (!(px > -1e5f && px < 1e5f && py > -1e5f && py < 1e5f && pz > -1e5f && pz < 1e5f)) return;
        float hx = fx / l, hz = fz / l, sP = cfg.sin_p, cP = cfg.cos_p;
        /* desired world matrix (same axis convention as the game's camera: right = (hz,0,-hx)) */
        D[0] = hz; D[1] = 0.0f; D[2] = -hx;
        D[3] = hx * sP; D[4] = cP; D[5] = hz * sP;
        D[6] = hx * cP; D[7] = -sP; D[8] = hz * cP;
        D[9] = px + hx * cfg.fwd; D[10] = py + cfg.eye_h; D[11] = pz + hz * cfg.fwd;
        for (int k = 0; k < 12; k++) lp->D[k] = D[k];
        lp->valid = 0x45534F50u;
    }
    cam_save(cam, frame);
    /* local = D * inverse(parent): R_l = R_d * R_p^T, t_l = (t_d - t_p) * R_p^T */
    float L[12];
    u32 parent = RD32(frame + 4);
    if (ptr_ok(parent) && RD32(parent) == 0u /* RwFrame object type 0 */) {
        const volatile float *P = (const volatile float *)(parent + 0x10);
        float Pr[9] = { P[0], P[1], P[2], P[4], P[5], P[6], P[8], P[9], P[10] };
        float t[3] = { D[9] - P[12], D[10] - P[13], D[11] - P[14] };
        for (int i = 0; i < 3; i++)
            for (int j = 0; j < 3; j++)
                L[3 * i + j] = D[3 * i] * Pr[3 * j] + D[3 * i + 1] * Pr[3 * j + 1] + D[3 * i + 2] * Pr[3 * j + 2];
        for (int j = 0; j < 3; j++)
            L[9 + j] = t[0] * Pr[3 * j] + t[1] * Pr[3 * j + 1] + t[2] * Pr[3 * j + 2];
    } else {
        for (int k = 0; k < 12; k++) L[k] = D[k];
    }
    /* write local (modelling, +0x10) and world (LTM, +0x50); keep each row's 4th word (flags) */
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 3; c++) {
            WRF(frame + 0x10 + 16 * r + 4 * c, L[3 * r + c]);
            WRF(frame + 0x50 + 16 * r + 4 * c, D[3 * r + c]);
        }
    /* wider perspective lens */
    RD32(cam + 0x14) = 1u;
    if (cfg.vw_x > 0.01f && cfg.vw_y > 0.01f) {
        float vw[4] __attribute__((aligned(16))) = { cfg.vw_x, cfg.vw_y, 0.0f, 0.0f };
        ((void (*)(u32, float *))RW_CAMERA_SET_VIEW_WINDOW)(cam, vw);
    }
    if (cfg.near_clip > 0.0f) WRF(cam + 0x80, cfg.near_clip);
    /* far clip: only while +0x84 still holds the game's value saved for this draw window (cam_save). bdrop raises
       it to 12000 before its own begin: different from the saved value, so the backdrop is never clipped. The lens
       restore at endUpdate puts the game's far back. Recalc = RwCameraSetFarClipPlane's own step (0x004C89A0). */
    {
        float fc = cfg.far_clip, cur = RDF(cam + 0x84), fog = RDF(cam + 0x88);
        u32 gb = CS->lens[9];                         /* lens = cam+0x60.., [9] = +0x84 */
        if (fc > 100.0f && fc < cur && cur < 8000.0f && fc > fog + 100.0f && RD32(cam + 0x84) == gb) {
            WRF(cam + 0x84, fc);
            ((void (*)(u32))RW_CAMERA_RECALC)(cam);
        }
    }
    cfg.frames++;
    cfg.last_model = model;
}

/* ---- allies drawn further away ------------------------------------------------------------
 * The follow logic keeps ~130 units per ally. Only the picture is changed: at the camera's
 * beginUpdate (just before drawing) each ally's real position is saved and the ally is moved to
 * hero + ally_scale * (real - hero); the next pad read (before the game logic) puts the real
 * position back, so the game's own follow/collision code never sees the change. */
#define ALLY_ADDR 0x01F17000u   /* after the grid (0x01F14000 + 32 + 8 KB flags + runtime) */
typedef struct { u32 n; u32 pad[7]; struct { u32 model; float x, z; u32 sx, sz, pad[3]; } a[8]; } Allies;
#define AL ((Allies *)ALLY_ADDR)

static void allies_restore(void) {
    Allies *al = AL;
    if (al->n > 8) al->n = 0;
    for (u32 k = 0; k < al->n; k++) {
        u32 md = al->a[k].model;
        if (!ptr_ok(md)) continue;
        /* only undo our own write: if the game moved the ally meanwhile, its value wins */
        if (RD32(md + 0x30) != al->a[k].sx || RD32(md + 0x38) != al->a[k].sz) continue;
        WRF(md + 0x30, al->a[k].x); WRF(md + 0x38, al->a[k].z);
    }
    al->n = 0;
}

static void allies_spread(u32 hero) {
    Allies *al = AL;
    al->n = 0;
    float sc = cfg.ally_scale;
    if (!(sc > 1.001f && sc < 10.0f)) return;
    float hx = RDF(hero + 0x30), hz = RDF(hero + 0x38);
    u32 mgr = RD32(FLD_MGR_PTR);
    if (!ptr_ok(mgr)) return;
    u32 tbl = RD32(mgr + 8);
    if (!ptr_ok(tbl)) return;
    u32 o = RD32(tbl + 4);
    for (u32 k = 0; ptr_ok(o) && k < 64 && al->n < 8; k++, o = RD32(o + 0xF8)) {
        u32 id = RD32(o);
        if ((id >> 10) != 1 || (id & 0x3FFu) == 0 || (id & 0x3FFu) >= 0x10u) continue;   /* party only */
        u32 md = RD32(o + 0x128);
        if (!ptr_ok(md) || md == hero) continue;
        float x = RDF(md + 0x30), z = RDF(md + 0x38);
        float sx = hx + (x - hx) * sc, sz = hz + (z - hz) * sc;
        al->a[al->n].model = md; al->a[al->n].x = x; al->a[al->n].z = z;
        WRF(md + 0x30, sx); WRF(md + 0x38, sz);
        al->a[al->n].sx = RD32(md + 0x30); al->a[al->n].sz = RD32(md + 0x38);   /* exact stored bits */
        al->n++;
    }
}

static int has_control(void);
u32 fp_norender(u32 atomic);

/* ---- protagonist's weapon trail ----------------------------------------------------------
 * The sword swing leaves an afterimage drawn by the "after effect render" system (0x001EF060,
 * effect/z0.tmx). Its effects form a list: head *0x007CE2CC, next at +0x1C (tail *0x007CE2C8).
 * Each effect owns an RpAtomic at +0x70 (default render callback 0x00490860) whose frame sits
 * at its owner's feet (verified Thebel 2F 2026-11-06: frame LTM pos == hero model +0x30).
 * Trails at the hero get the no-render callback, set here just before the frame is drawn. */
#define AFX_HEAD 0x007CE2CCu
#define RW_ATOMIC_DEFAULT_RENDER 0x00490860u

static void hide_trails(u32 hero) {
    float hx = RDF(hero + 0x30), hz = RDF(hero + 0x38);
    u32 n = RD32(AFX_HEAD);
    for (u32 k = 0; ptr_ok(n) && k < 64; k++, n = RD32(n + 0x1C)) {
        u32 at = RD32(n + 0x70);
        if (!ptr_ok(at) || (RD32(at) & 0xFFu) != 1u) continue;          /* RpAtomic */
        if (RD32(at + 0x48) != RW_ATOMIC_DEFAULT_RENDER) continue;      /* already ours / custom */
        u32 fr = RD32(at + 4);
        if (!ptr_ok(fr)) continue;
        float dx = RDF(fr + 0x80) - hx, dz = RDF(fr + 0x88) - hz;
        if (dx * dx + dz * dz < 300.0f * 300.0f) RD32(at + 0x48) = (u32)&fp_norender;
    }
}

/* Hero body (model +0xDC clump) + sword (model +0x3B8 -> weapon model +0xDC clump): no-render callback every
 * frame. fpcam.py install hides them too, but after a battle the camera is hooked before the field hero is
 * back (list still battle ids), so the sword showed for ~1 s (slot 2, 2026-11-15). uninstall restores any
 * party atomic carrying our callback. */
static void hide_clump(u32 clump) {
    if (!ptr_ok(clump) || (RD32(clump) & 0xFFu) != 2u) return;        /* RpClump */
    u32 head = clump + 8, l = RD32(head);
    for (u32 k = 0; ptr_ok(l) && l != head && k < 64; k++, l = RD32(l)) {
        u32 at = l - 0x40;
        if (RD32(at + 0x48) == RW_ATOMIC_DEFAULT_RENDER) RD32(at + 0x48) = (u32)&fp_norender;
    }
}

static void hide_hero(u32 hero) {
    hide_clump(RD32(hero + 0xDC));
    u32 w = RD32(hero + 0x3B8);
    if (ptr_ok(w)) hide_clump(RD32(w + 0xDC));
}

__attribute__((section(".text.entry"), used))
u32 fp_begin(u32 cam) {
    if (cfg.gate_ee && !(cfg.gate_state & 1u)) {     /* still hooked for a frame outside the gate: game camera */
        u32 o = cfg.orig_begin;
        if (!(o >= 0x00100000u && o < 0x00600000u && !(o & 3))) o = 0x0049AC90u;
        return ((u32 (*)(u32))o)(cam);
    }
    if (cfg.enable) {
        u32 hero = player_model();
        if (hero) { hide_hero(hero); hide_trails(hero); }
    }
    if (cfg.enable) apply(cam);
    allies_restore();                              /* (allies are only moved inside the character draw) */
    u32 orig = cfg.orig_begin;
    if (!ptr_ok(orig)) return cam;
    return ((u32 (*)(u32))orig)(cam);
}

/* RwCamera endUpdate (+0x1C): the frame has been drawn -> real ally positions back */
__attribute__((section(".text.entry"), used))
u32 fp_end(u32 cam) {
    allies_restore();
    cam_restore();
    u32 orig = cfg.orig_end;
    if (!ptr_ok(orig)) return cam;
    return ((u32 (*)(u32))orig)(cam);
}

/* render callback that draws nothing (player's own atomics). Outside the gate (cfg.nr_pass, EE gate) it hands the
   atomic to RW's default render (0x00490860, the only callback hide_clump/hide_trails ever replace): a hidden
   model the game keeps or clones into a battle can never stay invisible (replaces fpcam.py's unhide_sweep).
   Plain asm: the game calls it for every hidden atomic, nothing may be saved with 32-bit stores. */
__asm__(".section .text.entry,\"ax\",@progbits\n.globl fp_norender\n.type fp_norender, @function\n.set noreorder\n"
        "fp_norender:\nlui $8, %hi(cfg+0x90)\nlw $8, %lo(cfg+0x90)($8)\nbnez $8, 1f\nnop\njr $31\nmove $2, $4\n"
        "1:\nj 0x00490860\nnop\n.set reorder\n.previous\n");

/* ---- grid movement ----------------------------------------------------------------------
 * Grid (uploaded by tools/fpcam.py grid) at GRID_ADDR: cell size, origin = centre of cell (0,0),
 * map signature, u16 flags per cell: bit0 walkable, bits1-4 open to +x,+z,-x,-z,
 * bits5-8 exit edge (+x,+z,-x,-z: floor continues past the edge with no wall = door/exit gap).
 * bit 0x800 guided exit: the exit's trigger quad is diagonal (Tartarus stairs). Up glides to just in front
 * of the quad, faces it, then the game walks onto it and we press Cross (the stairs are a check area).
 * Headings: dir 0 = +z, 1 = +x, 2 = -z, 3 = -x. Player model: +0x00 right, +0x20 facing,
 * +0x30 position (authoritative: verified by teleport; the game keeps y on the floor).
 * Map signature: hash of the category-10 objects (doors/exits, fixed per map).
 * Screen: RenderWare cameras put the frame's right vector on the screen's LEFT, so a
 * screen-right turn is dir - 1 here. */
_Static_assert(GRID_ADDR + sizeof(Grid) <= ALLY_ADDR, "grid overlaps ally scratch");

/* Terminal (grid flag 0x1000): the hero glides into it for the Cross check but the eye stays on his cell
   (standing in the arch filled the screen). Only during that reach on the grid's own map. */
static int eye_lock(float *x, float *z) {
    Grid *g = GR;
    if (g->lock != 1u || g->live_sig != g->sig || g->phase < G_BACK) return 0;
    if (!(g->lx > -1e5f && g->lx < 1e5f && g->lz > -1e5f && g->lz < 1e5f)) return 0;
    *x = g->lx; *z = g->lz;
    return 1;
}
#define SMAGIC 0x31505346u  /* 'FSP1' */
static const float DX[4] = { 0.0f, 1.0f, 0.0f, -1.0f };
static const float DZ[4] = { 1.0f, 0.0f, -1.0f, 0.0f };
static const unsigned short OPEN[4] = { 0x04, 0x02, 0x10, 0x08 };   /* +z, +x, -z, -x */

static const s32 IDX[4] = { 0, 1, 0, -1 };
static const s32 IDZ[4] = { 1, 0, -1, 0 };

static unsigned short gflag(s32 i, s32 j) {
    Grid *g = GR;
    if (i < 0 || j < 0 || i >= g->nx || j >= g->nz) return 0;
    return g->f[j * g->nx + i];
}


static void set_facing(u32 model, float fx, float fz) {
    float l = ee_sqrt(fx * fx + fz * fz);
    if (l < 1e-4f) return;
    fx /= l; fz /= l;
    WRF(model + 0x00, fz); WRF(model + 0x04, 0.0f); WRF(model + 0x08, -fx);
    WRF(model + 0x20, fx); WRF(model + 0x24, 0.0f); WRF(model + 0x28, fz);
}

/* ---- floor heights (tools/fpcam.py grid uploads them with the grid) ----------------------
 * The game does not move the hero's y when we write x/z (stairs, raised platforms), so every
 * grid move sets y from this table: per cell 8 samples along +x (centre, 1/8 .. 7/8) and 8
 * along +z, s16 world y, HNONE = no floor there. Lives in verified-free high RAM. */

static int hsample(Grid *g, s32 i, s32 j, s32 line, s32 k, float *out) {
    Heights *H = HG;
    if (k == 8) { k = 0; if (line) j++; else i++; }   /* sample 8 = the next cell's centre */
    if (i < 0 || j < 0 || i >= g->nx || j >= g->nz) return 0;
    short v = H->h[(j * g->nx + i) * 16 + line * 8 + k];
    if (v == HNONE) return 0;
    *out = (float)v;
    return 1;
}

/* floor height at (x, z) on the grid lines; 0 if unknown (then y is left alone) */
static int floor_y(Grid *g, float x, float z, float *out) {
    Heights *H = HG;
    if (H->magic != HMAGIC || H->sig != g->sig || H->nx != g->nx || H->nz != g->nz) return 0;
    float fi = (x - g->ox) / g->cell, fj = (z - g->oz) / g->cell;
    if (!(fi > -1.0f && fi < (float)g->nx && fj > -1.0f && fj < (float)g->nz)) return 0;   /* NaN-safe */
    s32 i = f2i(fi + 1.0f) - 1, j = f2i(fj + 1.0f) - 1;   /* floor() */
    float ri = fi - (float)i, rj = fj - (float)j;
    s32 line; float r;
    float di = rj < 0.5f ? rj : 1.0f - rj, dj = ri < 0.5f ? ri : 1.0f - ri;
    if (di <= dj) { line = 0; r = ri; if (rj >= 0.5f) j++; }   /* nearest grid line: along x */
    else          { line = 1; r = rj; if (ri >= 0.5f) i++; }   /* along z */
    float t = r * 8.0f;
    s32 k = f2i(t); if (k > 7) k = 7; if (k < 0) k = 0;
    float a, b, w = t - (float)k;
    int ha = hsample(g, i, j, line, k, &a), hb = hsample(g, i, j, line, k + 1, &b);
    if (ha && hb) { *out = a + (b - a) * w; return 1; }
    if (ha) { *out = a; return 1; }
    if (hb) { *out = b; return 1; }
    return 0;
}

/* The game's "collision control" task (fn 0x001AD2F0; record at player obj +0x1E0, data at record +0x3C)
 * recomputes the hero's tile (data +0x2C/+0x30 = (pos + 400) / 800) only in state 0 (data +0), which the
 * game's own movement sets. Map blocks are drawn (and the minimap explored) around that tile, so after grid
 * moves the corridors ahead went black (stale tile). On a tile change we ask for one collision pass with
 * zero velocity (data +0x14..+0x1C), as the game does when it moves him. Verified Thebel 2F slot 1. */
static void tile_sync(u32 model, float x, float z) {
    u32 mgr = RD32(FLD_MGR_PTR);
    if (!ptr_ok(mgr) || !ptr_ok(RD32(mgr + 8))) return;
    u32 obj = RD32(RD32(mgr + 8) + 4);
    if (!ptr_ok(obj) || RD32(obj) != 0x400u) return;
    u32 task = RD32(obj + 0x1E0);
    if (!ptr_ok(task) || RD32(task) != 0x6C6C6F63u) return;            /* "coll"ision control */
    u32 col = RD32(task + 0x3C);
    if (!ptr_ok(col) || RD32(col + 0x10) != model) return;
    s32 tx = f2i((x + 400.0f) / 800.0f), tz = f2i((z + 400.0f) / 800.0f);
    if ((s32)RD32(col + 0x2C) == tx && (s32)RD32(col + 0x30) == tz) return;
    if (RD32(col) == 0) return;                                          /* a pass is already pending */
    WR32(col + 0x14, 0); WR32(col + 0x18, 0); WR32(col + 0x1C, 0);
    WR32(col, 0);
}

/* nearest "check" object (field category 16: chests, teleporters; position at +0x100) within r of (x, z) */
static int check_obj(float x, float z, float r, float *ox, float *oz) {
    u32 mgr = RD32(FLD_MGR_PTR);
    if (!ptr_ok(mgr) || !ptr_ok(RD32(mgr + 8))) return 0;
    u32 o = RD32(RD32(mgr + 8) + 16 * 4);
    for (u32 k = 0; ptr_ok(o) && k < 64; o = RD32(o + 0xF8), k++) {
        float qx = RDF(o + 0x100), qz = RDF(o + 0x108);
        float dx = qx - x, dz = qz - z;
        if (dx > -r && dx < r && dz > -r && dz < r) { *ox = qx; *oz = qz; return 1; }
    }
    return 0;
}

/* check object near the edge ahead of the cell centre (ax, az) facing dir: forward 0.5 cell (+-0.2), sideways up to
 * 0.6 cell = edge chests (sideways 0) AND corner chests (sideways 0.5: Yabbashah 87F 2026-11-24, a chest on top of a
 * small staircase at the corner of 4 cells; random chests turn freely, the check takes distance + facing). The
 * smallest sideways offset wins. */
static int check_obj_ahead(float ax, float az, u32 dir, float cell, float *ox, float *oz) {
    u32 mgr = RD32(FLD_MGR_PTR);
    if (!ptr_ok(mgr) || !ptr_ok(RD32(mgr + 8))) return 0;
    u32 o = RD32(RD32(mgr + 8) + 16 * 4);
    float best = cell * 0.6f;                      /* 87F chest: 0.50 sideways; a diagonal-cell chest is 1.0 */
    int got = 0;
    for (u32 k = 0; ptr_ok(o) && k < 64; o = RD32(o + 0xF8), k++) {
        float dx = RDF(o + 0x100) - ax, dz = RDF(o + 0x108) - az;
        float f = dx * DX[dir] + dz * DZ[dir], l = dz * DX[dir] - dx * DZ[dir];
        if (l < 0.0f) l = -l;
        if (f > cell * 0.3f && f < cell * 0.7f && l < best) {
            best = l; *ox = RDF(o + 0x100); *oz = RDF(o + 0x108); got = 1;
        }
    }
    return got;
}

/* chest quads (fixed floors: a category-13 check quad + item_box model, no category-16 object), written by
 * tools/fpcam.py grid for this map: x, z, stand-off (inside the quad), front fx fz (model forward; 0 0 = unknown).
 * The game takes the check only from the chest's front (Thebel 14F 0x3403, slot 6 2026-11-13). */
static int chest_pt(float x, float z, float r, float *ox, float *oz, float *back, float *fr) {
    ChestPts *c = (ChestPts *)CHPT_ADDR;
    if (c->magic != CHPT_MAGIC || c->sig != GR->sig || c->n > 16u) return 0;
    for (u32 k = 0; k < c->n; k++) {
        float dx = c->p[k][0] - x, dz = c->p[k][1] - z;
        if (dx > -r && dx < r && dz > -r && dz < r) {
            *ox = c->p[k][0]; *oz = c->p[k][1]; *back = c->p[k][2]; fr[0] = c->p[k][3]; fr[1] = c->p[k][4];
            return 1;
        }
    }
    return 0;
}

/* chest quad ahead of the cell centre (ax, az) facing dir, the check_obj_ahead window: forward 0.3-0.7 cell, sideways
 * < 0.6 (edge quads: sideways 0; corner quads: Yabbashah 85F guardian chest 2026-11-30 at (+404, +397) from a cell
 * centre, which the old 0.2-cell box round the edge point missed). Not from behind its front (the glide to the front
 * would cross the chest). */
static int chest_ahead(float ax, float az, u32 dir, float cell, float *ox, float *oz, float *back, float *fr) {
    ChestPts *c = (ChestPts *)CHPT_ADDR;
    if (c->magic != CHPT_MAGIC || c->sig != GR->sig || c->n > 16u) return 0;
    float best = cell * 0.6f;
    int got = 0;
    for (u32 k = 0; k < c->n; k++) {
        float dx = c->p[k][0] - ax, dz = c->p[k][1] - az;
        float f = dx * DX[dir] + dz * DZ[dir], l = dz * DX[dir] - dx * DZ[dir];
        if (l < 0.0f) l = -l;
        /* off-line quads only (edge quads keep the old behaviour): skip one whose front faces away from the hero */
        if (l >= cell * 0.2f && dx * c->p[k][3] + dz * c->p[k][4] > 0.3f * (f + l)) continue;
        if (f > cell * 0.3f && f < cell * 0.7f && l < best) {
            best = l; got = 1;
            *ox = c->p[k][0]; *oz = c->p[k][1]; *back = c->p[k][2]; fr[0] = c->p[k][3]; fr[1] = c->p[k][4];
        }
    }
    return got;
}

/* reach for a check at (ox, oz): stand `back` before it. The Cross press that starts a reach must not reach the game:
 * after that stray press at the cell, a chest quad ignored the real press 8 frames later (Thebel 14F 0x3403, slot 6
 * 2026-11-13; the same glide without it opened the chest). Callers release it (buf[3] |= 0x40). A known front (fr): stand on that side and turn to face
 * the chest (lock 2, facing (lx, lz)); else straight ahead along the heading */
static void reach_at(Grid *g, float ox, float oz, float back, const float *fr) {
    g->xprev = 1;
    if (fr && fr[0] * fr[0] + fr[1] * fr[1] > 0.25f) {
        g->bx = ox + fr[0] * back; g->bz = oz + fr[1] * back;
        g->lx = -fr[0]; g->lz = -fr[1]; g->lock = 2;
    } else {
        g->bx = ox - DX[g->dir] * back; g->bz = oz - DZ[g->dir] * back;
    }
    g->phase = G_REACH; g->t = 0; g->dur = 8;
}

static void put_xz(Grid *g, u32 model, float x, float z) {
    float y;
    WRF(model + 0x30, x); WRF(model + 0x38, z);
    if (floor_y(g, x, z, &y)) WRF(model + 0x34, y);
    tile_sync(model, x, z);
}

/* stand-point offsets (gridb.c, 2026-11-24 Tziah 142F): a cell whose centre is inside a room corner is walkable at a
 * clear point 0.25 cell away; the hero stands there instead of the centre (rounding still gives the same cell) */
_Static_assert(GRID_ADDR + sizeof(Grid) <= OFS_ADDR && OFS_ADDR + sizeof(CellOfs) <= ALLY_ADDR, "OFS table placement");
static void cell_pos(Grid *g, s32 i, s32 j, float *x, float *z) {
    *x = g->ox + g->cell * (float)i; *z = g->oz + g->cell * (float)j;
    CellOfs *o = (CellOfs *)OFS_ADDR;
    if (o->magic != OFS_MAGIC || o->sig != g->sig || o->n > 64u) return;
    for (u32 k = 0; k < o->n; k++)
        if (o->e[k].i == i && o->e[k].j == j) { *x += o->e[k].dx; *z += o->e[k].dz; return; }
}

static void hold_cell(Grid *g, u32 model) {
    float x, z;
    cell_pos(g, g->cx, g->cz, &x, &z);
    put_xz(g, model, x, z);
    set_facing(model, DX[g->dir], DZ[g->dir]);
}

/* start a step in direction d; 1 if started (or handed to the game for an exit) */
static void enc_step(void);
static void hook_hud(void);

/* diagonal trigger quad (field category 13, corners at +0x11C + 12k) centred in cell (fi, fj): glide to
   160 in front of its long side (the side of the hero's cell) and face across it */
static void guided_exit(Grid *g, s32 fi, s32 fj) {
    u32 mgr = RD32(FLD_MGR_PTR);
    if (!ptr_ok(mgr) || !ptr_ok(RD32(mgr + 8))) return;
    float hx, hz; cell_pos(g, g->cx, g->cz, &hx, &hz);
    float fx = g->ox + g->cell * (float)fi, fz = g->oz + g->cell * (float)fj, r = g->cell * 0.75f;
    u32 o = RD32(RD32(mgr + 8) + 13 * 4);
    for (u32 k = 0; ptr_ok(o) && k < 64; o = RD32(o + 0xF8), k++) {
        float x[4], z[4], cx = 0.0f, cz = 0.0f;
        for (s32 i = 0; i < 4; i++) {
            x[i] = RDF(o + 0x11C + 12 * i); z[i] = RDF(o + 0x124 + 12 * i);
            cx += x[i] * 0.25f; cz += z[i] * 0.25f;
        }
        if (cx - fx > r || fx - cx > r || cz - fz > r || fz - cz > r) continue;
        float ux = x[1] - x[0], uz = z[1] - z[0], vx = x[2] - x[0], vz = z[2] - z[0];
        float lu2 = ux * ux + uz * uz, lv2 = vx * vx + vz * vz;
        if (lu2 > 160000.0f && lv2 > 160000.0f && lu2 < 1.44f * lv2 && lv2 < 1.44f * lu2) {
            /* Abyss pit (square quad > 400 at a cell corner, gridb.c; Cocytus 10F 445): glide INTO it, 160 short of its centre on the
               line from the hero's cell (entering drops to the next floor at once, no press needed) */
            float dx = cx - hx, dz = cz - hz, d = ee_sqrt(dx * dx + dz * dz);
            if (!(d > 200.0f)) return;
            dx /= d; dz /= d;
            g->ax = hx; g->az = hz;
            g->bx = cx - dx * 160.0f; g->bz = cz - dz * 160.0f;
            g->ex = dx; g->ez = dz; g->dur = 12;
            return;
        }
        if (lu2 < lv2) { vx = ux; vz = uz; }       /* short edge = crossing axis */
        float l = ee_sqrt(vx * vx + vz * vz);
        if (!(l > 1.0f)) return;
        vx /= l; vz /= l;
        if ((hx - cx) * vx + (hz - cz) * vz < 0.0f) { vx = -vx; vz = -vz; }
        g->ax = hx; g->az = hz;
        g->bx = cx + vx * (l * 0.5f + 160.0f); g->bz = cz + vz * (l * 0.5f + 160.0f);
        g->ex = -vx; g->ez = -vz; g->dur = 12;
        return;
    }
}

/* Terminal check quad (field category 13, axis-aligned, centred near (fx, fz)): where to stand for the check, on the
   hero's line (ax, az) heading d. The game takes the check only from inside the quad and short of its centre: Arqa
   25F guardian-floor Terminal 0x3402 sits ~100 off its cell centre toward the hero, so "100 short of the CELL centre"
   was its exact centre and Cross did nothing (2026-11-21; native probes: 139 short of the quad centre OK, centre and
   outside not). Stand min(140, half depth - 40) short of the quad centre. 0 = no quad found. */
static int term_stand(Grid *g, s32 d, float fx, float fz, float *bx, float *bz) {
    u32 mgr = RD32(FLD_MGR_PTR);
    if (!ptr_ok(mgr) || !ptr_ok(RD32(mgr + 8))) return 0;
    float r = g->cell * 0.5f;
    u32 o = RD32(RD32(mgr + 8) + 13 * 4);
    for (u32 k = 0; ptr_ok(o) && k < 64; o = RD32(o + 0xF8), k++) {
        float lo = 1e9f, hi = -1e9f, cx = 0.0f, cz = 0.0f;
        for (s32 i = 0; i < 4; i++) {
            float x = RDF(o + 0x11C + 12 * i), z = RDF(o + 0x124 + 12 * i);
            cx += x * 0.25f; cz += z * 0.25f;
            float a = DX[d] != 0.0f ? x : z;       /* extent along the heading */
            if (a < lo) lo = a;
            if (a > hi) hi = a;
        }
        if (!(cx - fx < r && fx - cx < r && cz - fz < r && fz - cz < r)) continue;   /* NaN-safe */
        float back = (hi - lo) * 0.5f - 40.0f;
        if (back > 140.0f) back = 140.0f;
        if (!(back > 40.0f)) back = 40.0f;
        if (DX[d] != 0.0f) { *bx = cx - DX[d] * back; *bz = fz; }   /* along x: keep the hero's z line */
        else               { *bz = cz - DZ[d] * back; *bx = fx; }
        return 1;
    }
    return 0;
}

/* check quad in the front half of the hero's own cell (2026-12-07, Malebolge 8F door after the boss: quad 0x3401
 * 338 x 212, centre 173 ahead, no model, so gridb leaves it walkable and nothing reached it). The game takes the check
 * only from inside the quad (probed live: glide 44 in, Cross -> Fuuka "This door... I wonder where it leads...").
 * Window: centre 0.05-0.45 cell ahead, < 0.25 cell sideways, both sides 150-600 (Terminals / pits / stairs are
 * elsewhere). Stand point: the hero's line, min(140, half depth - 40) short of the centre (term_stand rule).
 * Abyss: the window starts 0.25 cell BEHIND the cell centre (2026-12-08, Cocytus 8F teleporter "come back to the
 * Desert of Doors?": quad 0x3401 376 x 364 centred on the hero's own walkable dead-end cell, no model; at the centre
 * the game ignores Cross, 140 short of it the prompt opens, probed live). Tartarus keeps 0.05 (emptied chest spots). */
static int quad_ahead(Grid *g, float ax, float az, float *bx, float *bz) {
    u32 mgr = RD32(FLD_MGR_PTR);
    if (!ptr_ok(mgr) || !ptr_ok(RD32(mgr + 8))) return 0;
    s32 d = g->dir;
    u32 o = RD32(RD32(mgr + 8) + 13 * 4);
    for (u32 k = 0; ptr_ok(o) && k < 64; o = RD32(o + 0xF8), k++) {
        float x0 = 1e9f, x1 = -1e9f, z0 = 1e9f, z1 = -1e9f;
        for (s32 i = 0; i < 4; i++) {
            float x = RDF(o + 0x11C + 12 * i), z = RDF(o + 0x124 + 12 * i);
            if (x < x0) x0 = x;
            if (x > x1) x1 = x;
            if (z < z0) z0 = z;
            if (z > z1) z1 = z;
        }
        float w = x1 - x0, h = z1 - z0;
        if (!(w > 150.0f && w < 600.0f && h > 150.0f && h < 600.0f)) continue;   /* NaN-safe */
        float cx = (x0 + x1) * 0.5f, cz = (z0 + z1) * 0.5f, dx = cx - ax, dz = cz - az;
        float f = dx * DX[d] + dz * DZ[d], l = dz * DX[d] - dx * DZ[d];
        if (l < 0.0f) l = -l;
        if (!(f > g->cell * (ABYSS_ON == 1u ? -0.25f : 0.05f) && f < g->cell * 0.45f && l < g->cell * 0.25f)) continue;
        float back = (DX[d] != 0.0f ? w : h) * 0.5f - 40.0f;
        if (back > 140.0f) back = 140.0f;
        if (!(back > 40.0f)) back = 40.0f;
        if (DX[d] != 0.0f) { *bx = cx - DX[d] * back; *bz = az; }
        else               { *bz = cz - DZ[d] * back; *bx = ax; }
        return 1;
    }
    return 0;
}

static int try_step(Grid *g, s32 d) {
    unsigned short f = gflag(g->cx, g->cz);
    s32 ni = g->cx + IDX[d], nj = g->cz + IDZ[d];
    if ((f & OPEN[d]) && (gflag(ni, nj) & 1u)) {
        cell_pos(g, g->cx, g->cz, &g->ax, &g->az);
        g->cx = ni; g->cz = nj;
        cell_pos(g, g->cx, g->cz, &g->bx, &g->bz);
        g->phase = G_STEP; g->t = 0; g->dur = (s32)(cfg.step_frames ? cfg.step_frames : 1);
        g->steps++;
        AL->pad[6]++;                              /* moon steps (HUD below; P1: a phase per 16 steps) */
        enc_step();
        return 1;
    }
    if (d == g->dir && (f & (OPEN[d] << 4))) {    /* exit gap ahead: let the game walk into it */
        g->phase = G_EXIT; g->t = 0; g->dur = 0; g->exits++;
        g->ex = DX[d]; g->ez = DZ[d];
        if (f & 0x800u) guided_exit(g, ni, nj);
        return 1;
    }
    g->bumps++;
    return 0;
}

static void start_turn(Grid *g, u32 lr) {
    g->dir_from = g->dir;
    g->dir_to = (g->dir + ((lr & 8u) ? 3 : 1)) & 3;   /* screen right = dir - 1 */
    g->phase = G_TURN; g->t = 0; g->dur = (s32)(cfg.turn_frames ? cfg.turn_frames : 1);
    g->turns++; g->pend = 0;
}

/* New floor (2026-11-14, slot 1): the keeper needs a few seconds to read the map and upload its grid, and the
   native controls let the hero walk (and spin) off the grid meanwhile. Until this map's grid is live, directions
   are held (D-pad released, stick centred); after WAIT_MAX frames (keeper gone / build failed) native controls
   come back. Cross, menus etc. still reach the game. */
#define WAIT_MAX 600u
static void grid_wait(unsigned char *buf) {
    Grid *g = GR;
    g->prev = 0;                                   /* a held direction is not a fresh press once the grid lands */
    g->xprev = 1;                                  /* nor a held Cross */
    if (g->wait >= WAIT_MAX) return;
    g->wait++;
    buf[2] |= 0xF0u;
    buf[6] = buf[7] = 0x80u;
}

static void grid_frame(unsigned char *buf, int xdown) {
    Grid *g = GR;
    if (!cfg.grid_on || g->magic != GMAGIC || g->nx <= 0 || g->nz <= 0 || g->nx > GMAX || g->nz > GMAX ||
        !(g->cell > 1.0f)) { grid_wait(buf); return; }
    u32 sig = map_sig();
    g->live_sig = sig;
    if (sig != g->sig) { g->smagic = 0; grid_wait(buf); return; }   /* another map: hold until its grid lands */
    g->wait = 0;
    u32 model = player_model();
    if (!model) return;
    /* real (and injected) directions, then hide them from the game */
    u32 b = (u32)(unsigned char)~buf[2];
    s32 lx = buf[6], ly = buf[7];
    u32 dirs = 0;
    if ((b & 0x10u) || ly < 0x40) dirs |= 1u;      /* up    */
    if ((b & 0x40u) || ly > 0xC0) dirs |= 2u;      /* down  */
    if ((b & 0x80u) || lx < 0x40) dirs |= 4u;      /* left  */
    if ((b & 0x20u) || lx > 0xC0) dirs |= 8u;      /* right */
    /* L1 / R1 = strafe left / right (2026-12-07, user; GitHub issue #1 point 3): a side step with the facing kept.
       Same try_step as forward (encounter roll, moon step); exits stay forward-only. Both held = neither. */
    u32 b3 = (u32)(unsigned char)~buf[3];
    if ((b3 & 0x0Cu) == 0x04u) dirs |= 16u;        /* L1: strafe left  (dir + 1, as a left turn) */
    if ((b3 & 0x0Cu) == 0x08u) dirs |= 32u;        /* R1: strafe right (dir + 3, as a right turn) */
    buf[3] |= 0x0Cu;                               /* L1 / R1 never reach the game here */
    buf[2] |= 0xF0u;                               /* release D-pad */
    buf[6] = buf[7] = 0x80u;                       /* centre left stick */
    u32 fresh = dirs & ~g->prev;
    g->prev = dirs;
    if (g->smagic != SMAGIC) {                     /* first frame on this map: snap */
        float px = RDF(model + 0x30), pz = RDF(model + 0x38);
        float fi = (px - g->ox) / g->cell + 0.5f, fj = (pz - g->oz) / g->cell + 0.5f;
        g->cx = f2i(fi < 0.0f ? fi - 1.0f : fi); g->cz = f2i(fj < 0.0f ? fj - 1.0f : fj);
        float fx = RDF(model + 0x20), fz = RDF(model + 0x28);
        float afx = fx < 0.0f ? -fx : fx, afz = fz < 0.0f ? -fz : fz;
        g->dir = afz >= afx ? (fz >= 0.0f ? 0 : 2) : (fx >= 0.0f ? 1 : 3);
        /* arrived on a Terminal (warp back), or on a cell with no open edge (Tziah 149F 2026-11-29: snapped while the
           game had walked the hero onto the stairs strip = the stairs' own cell, under the steps, walkable only as
           "the hero's cell"): step to the first walkable neighbour, facing out */
        u32 f0 = gflag(g->cx, g->cz);
        if ((f0 & 0x1000u) || !(f0 & 0x1Eu)) {
            for (s32 d = 0; d < 4; d++)
                if (gflag(g->cx + IDX[d], g->cz + IDZ[d]) & 1u) { g->cx += IDX[d]; g->cz += IDZ[d]; g->dir = d; break; }
        }
        g->phase = G_IDLE; g->cool = 0; g->pend = 0; g->lock = 0; g->smagic = SMAGIC; g->xprev = 1;
        hold_cell(g, model);
        return;
    }
    if (g->phase == G_STEP) {                      /* constant speed: chained steps are seamless */
        g->t++;
        if (fresh & 12u) g->pend = fresh & 12u;    /* input buffer: a turn pressed mid-step runs at the cell */
        float s = (float)g->t / (float)g->dur;
        if (s > 1.0f) s = 1.0f;
        put_xz(g, model, g->ax + (g->bx - g->ax) * s, g->az + (g->bz - g->az) * s);
        set_facing(model, DX[g->dir], DZ[g->dir]);
        if (g->t < g->dur) return;
        g->phase = G_IDLE;
        if (dirs & 12u) g->pend = dirs & 12u;      /* held through the step: turn too */
        if (g->pend) { start_turn(g, g->pend); return; }
        if ((dirs & 1u) && try_step(g, g->dir)) return;              /* keep walking */
        if ((dirs & 2u) && try_step(g, (g->dir + 2) & 3)) return;   /* keep backing */
        if ((dirs & 16u) && try_step(g, (g->dir + 1) & 3)) return;  /* keep strafing left */
        if ((dirs & 32u) && try_step(g, (g->dir + 3) & 3)) return;  /* keep strafing right */
        g->cool = (s32)cfg.cooldown;
        return;
    }
    if (g->phase == G_TURN) {                      /* normalised lerp of the facing */
        g->t++;
        float s = (float)g->t / (float)g->dur;
        if (s > 1.0f) s = 1.0f;
        float e = s * s * (3.0f - 2.0f * s);
        set_facing(model, DX[g->dir_from] + (DX[g->dir_to] - DX[g->dir_from]) * e,
                          DZ[g->dir_from] + (DZ[g->dir_to] - DZ[g->dir_from]) * e);
        if (g->t >= g->dur) {
            g->dir = g->dir_to; set_facing(model, DX[g->dir], DZ[g->dir]);
            g->phase = G_IDLE; g->cool = (s32)cfg.turn_repeat;   /* held: next turn after this */
        }
        return;
    }
    if (g->phase == G_EXIT) {                      /* the game walks forward into the exit */
        g->t++;
        if (g->t <= g->dur) {                      /* guided: glide in front of the quad, turn to it */
            float s = (float)g->t / (float)g->dur;
            put_xz(g, model, g->ax + (g->bx - g->ax) * s, g->az + (g->bz - g->az) * s);
            set_facing(model, DX[g->dir] + (g->ex - DX[g->dir]) * s, DZ[g->dir] + (g->ez - DZ[g->dir]) * s);
            return;
        }
        buf[7] = 0x00u;                            /* left stick fully up = camera forward */
        if (g->dur) {                              /* guided (stairs): the quad is a check area, Cross on it
                                                      goes up (vanilla, no prompt); presses every 10 frames */
            s32 k = g->t - g->dur;
            if (k >= 12 && (k - 12) % 10 < 2) buf[3] &= (unsigned char)~0x40u;
            else buf[3] |= 0x40u;
        }
        if (g->t >= g->dur + (s32)cfg.exit_frames) {   /* nothing loaded: glide back to the cell */
            g->ax = RDF(model + 0x30); g->az = RDF(model + 0x38);
            cell_pos(g, g->cx, g->cz, &g->bx, &g->bz);
            g->phase = G_BACK; g->t = 0; g->dur = 10;
        }
        return;
    }
    if (g->phase == G_REACH) {                     /* lean toward the object */
        g->t++;
        buf[3] |= 0x40u;                           /* Cross up: the press below is a fresh edge */
        float s = (float)g->t / (float)g->dur;
        if (s > 1.0f) s = 1.0f;
        put_xz(g, model, g->ax + (g->bx - g->ax) * s, g->az + (g->bz - g->az) * s);
        if (g->lock == 2u) set_facing(model, DX[g->dir] + (g->lx - DX[g->dir]) * s, DZ[g->dir] + (g->lz - DZ[g->dir]) * s);
        else set_facing(model, DX[g->dir], DZ[g->dir]);
        if (g->t >= g->dur) { g->phase = G_PRESS; g->t = 0; }
        return;
    }
    if (g->phase == G_PRESS) {                     /* the game sees Cross for two frames */
        put_xz(g, model, g->bx, g->bz);
        buf[3] &= (unsigned char)~0x40u;
        if (++g->t >= 2) { g->phase = G_HOLD; g->t = 0; }
        return;
    }
    if (g->phase == G_HOLD) {                      /* back after the interaction (or nothing) */
        put_xz(g, model, g->bx, g->bz);
        if (++g->t >= 6) {
            g->ax = g->bx; g->az = g->bz;
            cell_pos(g, g->cx, g->cz, &g->bx, &g->bz);
            g->phase = G_BACK; g->t = 0; g->dur = 8;
        }
        return;
    }
    if (g->phase == G_BACK) {
        g->t++;
        float s = (float)g->t / (float)g->dur;
        if (s > 1.0f) s = 1.0f;
        put_xz(g, model, g->ax + (g->bx - g->ax) * s, g->az + (g->bz - g->az) * s);
        if (g->lock == 2u) set_facing(model, g->lx + (DX[g->dir] - g->lx) * s, g->lz + (DZ[g->dir] - g->lz) * s);
        else set_facing(model, DX[g->dir], DZ[g->dir]);
        if (g->t >= g->dur) { g->phase = G_IDLE; g->cool = (s32)cfg.cooldown; g->lock = 0; }
        return;
    }
    /* idle: hold the exact cell centre and heading (nothing may drift) */
    hold_cell(g, model);
    if (fresh & 12u) g->pend = fresh & 12u;        /* pressed during the cooldown: buffered */
    if (g->pend) { start_turn(g, g->pend); g->cool = 0; return; }
    if (g->cool > 0) { g->cool--; return; }
    g->lock = 0;
    if (xdown && !g->xprev && (gflag(g->cx + IDX[g->dir], g->cz + IDZ[g->dir]) & 0x1000u)) {
        /* facing a Terminal cell (not walkable): the hero glides inside the check quad, short of its centre
           (term_stand), Cross is pressed (allies stand close here: the talk guard is bypassed), he glides back;
           the eye stays on this cell meanwhile (eye_lock) */
        g->xprev = 1;
        cell_pos(g, g->cx, g->cz, &g->ax, &g->az);
        if (!term_stand(g, g->dir, g->ax + DX[g->dir] * g->cell, g->az + DZ[g->dir] * g->cell, &g->bx, &g->bz)) {
            g->bx = g->ax + DX[g->dir] * (g->cell - 100.0f); g->bz = g->az + DZ[g->dir] * (g->cell - 100.0f);
        }
        g->lx = g->ax; g->lz = g->az; g->lock = 1;
        g->phase = G_REACH; g->t = 0; g->dur = 6;
        buf[3] |= 0x40u;                           /* this Cross is ours (see reach_at) */
        return;
    }
    if (xdown && !g->xprev && (gflag(g->cx, g->cz) & 0x400u)) {
        /* standing on a chest / teleporter cell (flag 0x400): the game only accepts the check from in
           front of the object, so step back to (cell - reach) = 160 before it, press, come back */
        float ox, oz, fr[2] = { 0.0f, 0.0f };
        cell_pos(g, g->cx, g->cz, &g->ax, &g->az);
        float back = g->cell - cfg.reach;
        if (!check_obj(g->ax, g->az, g->cell * 0.45f, &ox, &oz) &&
            !chest_pt(g->ax, g->az, g->cell * 0.45f, &ox, &oz, &back, fr)) { ox = g->ax; oz = g->az; }
        reach_at(g, ox, oz, back, fr);
        buf[3] |= 0x40u;
        return;
    }
    if (xdown && !g->xprev) {
        /* edge chest (2026-11-13, slot 4 Thebel 13F): a check object ON the edge between two cells (0.5 cell
           from both centres) gets no interact cell (grid wants < 0.4 cell from a centre). Facing it: glide to
           (cell - reach) = 160 before it, press, come back (same stand-off as the 0x400 path).
           Checked BEFORE the 0x200 lean-in (2026-11-24, Arqa 37F: two chests on the edges of one cell made that
           cell 0x200; the lean-in glided 640 = past the chest 450 ahead) */
        float ox, oz;
        cell_pos(g, g->cx, g->cz, &g->ax, &g->az);
        float back = g->cell - cfg.reach, fr[2] = { 0.0f, 0.0f };
        /* corner chests too (check_obj_ahead / chest_ahead): the glide slides sideways onto the chest's line, heading
           kept; a quad with a known front is approached from that front */
        if (check_obj_ahead(g->ax, g->az, g->dir, g->cell, &ox, &oz) ||
            chest_ahead(g->ax, g->az, g->dir, g->cell, &ox, &oz, &back, fr)) {
            reach_at(g, ox, oz, back, fr);
            buf[3] |= 0x40u;
            return;
        }
        if (quad_ahead(g, g->ax, g->az, &g->bx, &g->bz)) {   /* door / check quad in this cell's front half */
            g->xprev = 1;
            g->lx = g->ax; g->lz = g->az; g->lock = 1;      /* eye stays on the cell, like the Terminal reach */
            g->phase = G_REACH; g->t = 0; g->dur = 6;
            buf[3] |= 0x40u;
            return;
        }
    }
    if (xdown && !g->xprev &&
        (gflag(g->cx + IDX[g->dir], g->cz + IDZ[g->dir]) & 0x200u)) {
        g->xprev = 1;
        cell_pos(g, g->cx, g->cz, &g->ax, &g->az);
        g->bx = g->ax + DX[g->dir] * cfg.reach; g->bz = g->az + DZ[g->dir] * cfg.reach;
        g->phase = G_REACH; g->t = 0; g->dur = 6;
        buf[3] |= 0x40u;                           /* this Cross is ours (see reach_at) */
        return;
    }
    g->xprev = (u32)xdown;
    if (dirs & 12u) { start_turn(g, dirs); return; }   /* turn: new press, or held (repeats) */
    (void)fresh;
    if (dirs & 1u) { if (!try_step(g, g->dir)) g->cool = 8; return; }
    if (dirs & 2u) { if (!try_step(g, (g->dir + 2) & 3)) g->cool = 8; return; }
    if (dirs & 16u) { if (!try_step(g, (g->dir + 1) & 3)) g->cool = 8; return; }
    if (dirs & 32u) { if (!try_step(g, (g->dir + 3) & 3)) g->cool = 8; return; }
}

/* ---- free-control detection -------------------------------------------------------------
 * Task records (tree from *0x007CE07C "rootProc", +0x40 links, name in the first 16 bytes,
 * +0x34 function called as fn(record); its return value may replace +0x34). The field's
 * "player pad proc" (0x001E05B0) only runs while the player has control (not in menus,
 * talks, events, battles): fp_ctl wraps it and stamps the frame. */
#define TASK_ROOT_PTR 0x007CE07Cu
#define PLAYER_PAD_PROC 0x001E05B0u
#define FRAME_CTR 0x007B2638u

static int is_pad_task(u32 n) {
    return RD32(n) == 0x79616C70u && RD32(n + 4) == 0x70207265u &&    /* "player p" */
           RD32(n + 8) == 0x70206461u && RD32(n + 12) == 0x00636F72u;  /* "ad proc\0" */
}

__attribute__((section(".text.entry"), used))
u32 fp_ctl(u32 rec) {
    cfg.ctl_seen = RD32(FRAME_CTR);
    return ((u32 (*)(u32))PLAYER_PAD_PROC)(rec);
}

static int has_control(void);

static void hook_ctl(void) {
    u32 n = cfg.ctl_node;
    /* the task is re-created after battles (new record) while the old one keeps its name: when control
       hasn't been seen lately, trust only the record that is really in the live task list */
    if (!(ptr_ok(n) && is_pad_task(n)) || !has_control()) {
        n = RD32(TASK_ROOT_PTR);
        u32 k = 0;
        for (; ptr_ok(n) && k < 512; k++, n = RD32(n + 0x40))
            if (is_pad_task(n)) break;
        if (!ptr_ok(n) || k >= 512 || !is_pad_task(n)) return;
        cfg.ctl_node = n;
    }
    if (RD32(n + 0x34) == PLAYER_PAD_PROC) RD32(n + 0x34) = (u32)&fp_ctl;
}

static int has_control(void) {
    return (u32)(RD32(FRAME_CTR) - cfg.ctl_seen) <= 2u;
}

/* Allies drawn ally_scale x further from the hero ONLY while the "draw character model" task runs
 * (render task list: 3D Draw Begin, draw opac field, draw character m 0x0019E330, ..., 3D Draw End,
 * 2D Draw Begin = HUD/minimap). Moving them for the whole camera update (beginUpdate..endUpdate) let the
 * minimap read the moved positions: the party dots jumped around while walking (slot 5). */
#define DRAW_CHAR_PROC 0x0019E330u
/* a field script that is not ally chatter ("report_lv_up") or a navigator message ("support_death_sign" =
   Mitsuru/Fuuka's Reaper warning; slot 9, 2026-11-21: it let the game's free movement and instant facing run under
   the first-person camera) = talk / menu: no free roam, no HUD. A support_ script that locks the player stops the
   player pad proc, so has_control() still turns the grid off for it */
static int script_blocking(void) {
    u32 sp = RD32(SCRIPT_RUN_PTR);
    return sp && !(RD32(sp) == 0x6F706572u && (RD32(sp + 4) & 0xFFFFFFu) == 0x5F7472u) &&   /* "report_" */
                 !(RD32(sp) == 0x70707573u && RD32(sp + 4) == 0x5F74726Fu);                /* "support_" */
}
static int is_chardraw_task(u32 n) {
    return RD32(n) == 0x77617264u && RD32(n + 4) == 0x61686320u &&    /* "draw cha" */
           RD32(n + 8) == 0x74636172u && RD32(n + 12) == 0x6D207265u;  /* "racter m" */
}

__attribute__((section(".text.entry"), used))
u32 fp_chardraw(u32 rec) {
    u32 hero = 0;
    if (cfg.enable && has_control() && RD32(SCRIPT_RUN_PTR) == 0u && cfg.ally_scale > 1.001f) hero = player_model();
    if (hero) { allies_restore(); allies_spread(hero); }
    u32 r = ((u32 (*)(u32))DRAW_CHAR_PROC)(rec);
    allies_restore();
    return r;
}

static void hook_chardraw(void) {
    u32 n = AL->pad[0];                            /* cached task record */
    if (!(ptr_ok(n) && is_chardraw_task(n))) {
        n = RD32(TASK_ROOT_PTR);
        u32 k = 0;
        for (; ptr_ok(n) && k < 512; k++, n = RD32(n + 0x40))
            if (is_chardraw_task(n)) break;
        if (!ptr_ok(n) || k >= 512 || !is_chardraw_task(n)) return;
        AL->pad[0] = n;
    }
    if (RD32(n + 0x34) == DRAW_CHAR_PROC) RD32(n + 0x34) = (u32)&fp_chardraw;
}

/* ---- step encounters (state in the ally scratch's spare words) -------------------------- */
#define ENC_COOL  (AL->pad[1])    /* steps left without a roll */
#define ENC_PEND  (AL->pad[2])    /* frames since the roll hit (0 = none) */
#define ENC_RNG   (AL->pad[3])
#define ENC_OBJ   (AL->pad[4])    /* Shadow slot index + 1 we wrote to the touch global (0 = none yet) */
#define ENC_COUNT (AL->pad[5])    /* debug: battles started by us */

/* The Reaper (spawns after a long stay on a floor, chains sound): model texture "em0C1_t02_haikai" (first
   material of the first atomic of the model clump at model+0xDC; Thebel 2F, slot 5, 2026-11-07). User rule: it is
   the only Shadow left free to roam and hunt the player; never used for step encounters. */
static int is_reaper(u32 md) {
    u32 cl = RD32(md + 0xDC);
    if (!ptr_ok(cl) || (RD32(cl) & 0xFFu) != 2u) return 0;
    u32 l = RD32(cl + 8);
    if (!ptr_ok(l)) return 0;
    u32 g = RD32(l - 0x40 + 0x18);
    if (!ptr_ok(g) || !ptr_ok(RD32(g + 0x20))) return 0;
    u32 mt = RD32(RD32(g + 0x20));
    u32 tx = ptr_ok(mt) ? RD32(mt) : 0;
    return ptr_ok(tx) && RD32(tx + 0x10) == 0x43306D65u && (RD32(tx + 0x14) & 0xFFu) == 0x31u;   /* "em0C" "1" */
}

static int is_field_shadow(u32 o) {
    u32 id = RD32(o);       /* field Shadows only (0x460-0x4FF); battle enemies are category 1 too (0x501...) */
    u32 md = RD32(o + 0x128);
    return (id >> 10) == 1 && (id & 0x3FFu) >= 0x60u && (id & 0x3FFu) < 0x100u && ptr_ok(md) && !is_reaper(md);
}

static void enc_step(void) {                       /* one grid step done */
    if (!cfg.enc_on || ENC_PEND) return;
    if (ENC_COOL > 0u && ENC_COOL < 1000u) { ENC_COOL--; return; }
    ENC_COOL = 0;
    u32 r = ENC_RNG * 1103515245u + 12345u + RD32(FRAME_CTR);
    ENC_RNG = r;
    u32 d = cfg.enc_div ? cfg.enc_div : 8u;
    if (((r >> 16) & 0x7FFFu) % d == 0u) { ENC_PEND = 1; ENC_OBJ = 0; }
}

/* Direct battle start (2026-11-13). The field state machine (0x001C8810) starts a contact battle as soon as the
   "touching Shadow slot" global (s16 gp-0x45FC = 0x007CE6F4, getter 0x00453460) is >= 0; the Shadow AI sets it
   on a hit (0x0044E0D4) together with the touched field character (s8 gp-0x4600 = 0x007CE6F0, 0 = hero).
   Moving a Shadow in front of the hero was unreliable (slot +0x30 position not following the model: no hit).
   Shadow slots: 0x0086EDA0, 24 x 0x1C0, +0x48 encounter record, +0x54 field object (same test as the getter's
   users). The FSM then sits in state 4 (0x001CAB00) until that Shadow's model animation passes frame 13; a
   parked (culled) Shadow never animates, so it is kept 110 units in front of the hero until the battle starts
   (~1 s, its lunge is visible). Verified 2026-11-13 slot 2 (Thebel 8F): full party, normal start. */
#define ENC_TOUCH     0x007CE6F4u
#define ENC_TOUCH_WHO 0x007CE6F0u
#define SHADOW_SLOTS  0x0086EDA0u

/* Golden Hand (2026-11-22). A field Shadow's encounter record (slot +0x48) carries the encounter id at +8 (u16);
 * the encounter block keeps the record pointer (0x001C7894) and the battle reads the id from it (0x002D50DC, the
 * Reaper test), enemies from the composition table *(gp-0x4848) + id * 0x1C (+8 enemy ids). The floor's rare
 * band = what the spawn picker 0x001D7300 uses: Tartarus blocks (FLD_MGR +0 major 20..28, +4 0) -> group = u16
 * *(gp-0x4840) + floor * 10 (floor = *(*(gp-0x4A88) + 0x3C) + 4), record *(gp-0x4844) + group * 0x7C, type-4
 * band = entries 25..29 (u16 id, u16 weight from +4). Seen: Thebel 0x1FB Wealth Hand (enemy 0xC5), Arqa 0x1FC
 * Treasure Hand (0xC6); 0x1FD Supreme Hand later. Only ids whose first enemy is a Hand (0xC5..0xCA) are used. */
#define HAND_TABLE_A  0x007CE4B0u           /* gp-0x4840: floor -> group (10-byte entries)            */
#define HAND_GROUPS   0x007CE4ACu           /* gp-0x4844: group records, 0x7C bytes                   */
#define HAND_COMP     0x007CE4A8u           /* gp-0x4848: encounter compositions, 0x1C bytes          */
#define DUNGEON_TASK  0x007CE268u           /* gp-0x4A88: "automatic dungeon" task (data +0x3C, floor +4) */
/* The Answer's Abyss of Time: random-floor fields 41-45 (see gate_tick) */
static int abyss_maj(u32 maj) { return maj >= 41u && maj <= 45u; }
static u32 enc_rand(u32 n) {
    u32 r = ENC_RNG * 1103515245u + 12345u + RD32(FRAME_CTR);
    ENC_RNG = r;
    return ((r >> 16) & 0x7FFFu) % n;
}
/* band k0 = 25: the type-4 Hand (first enemy 0xC5..0xCA); k0 = 20: the type-2 red band, weighted like the spawn */
static u32 hand_encounter(u32 k0) {
    u32 mgr = RD32(FLD_MGR_PTR);
    if (!ptr_ok(mgr) || ((RD32(mgr) < 20u || RD32(mgr) > 28u) && !abyss_maj(RD32(mgr))) || RD32(mgr + 4)) return 0;
    u32 t = RD32(DUNGEON_TASK), d = ptr_ok(t) ? RD32(t + 0x3C) : 0;
    u32 floor = ptr_ok(d) ? RD32(d + 4) : 0;
    u32 A = RD32(HAND_TABLE_A), G = RD32(HAND_GROUPS), C = RD32(HAND_COMP);
    if (!floor || floor > 270u || !ptr_ok(A) || !ptr_ok(G) || !ptr_ok(C)) return 0;
    u32 g = RD16(A + floor * 10u);
    if (!g || g > 64u) return 0;
    u32 b = G + g * 0x7Cu + 4u, tot = 0, r = 0;
    for (int pass = 0; pass < 2; pass++) {
        for (u32 k = k0; k < k0 + 5u; k++) {
            u32 id = RD16(b + 4u * k), w = RD16(b + 4u * k + 2u);
            if (!id || id >= 0x400u || id == 0x1FAu) continue;
            u32 e = RD16(C + id * 0x1Cu + 8u);
            if (k0 == 25u) { if (e >= 0xC5u && e <= 0xCAu) return id; continue; }
            if (!e) continue;
            if (!w) w = 1u;
            if (!pass) tot += w;
            else if (r < w) return id;
            else r -= w;
        }
        if (k0 == 25u || !tot) return 0;
        r = enc_rand(tot);
    }
    return 0;
}
/* The Shadow's encounter record (made at spawn by 0x002FF3E0(id), 0x174 bytes) carries PRE-BUILT enemy units:
 * +2 u16 count, +4 -> units (+0xC, 0x3C each, 5 max), +8 u16 id. The battle takes its enemies from the units, so an
 * id swap alone fought the original Shadows (2 x Magic Hand under key 0x1FB, live 2026-11-23). Rebuild it in place
 * like 0x002FF3E0 does: one unit per non-zero composition entry, filled by 0x002FF890(unit, 1, enemy) (table copies,
 * no allocation). */
#define ENC_UNIT_INIT 0x002FF890u
static void hand_build(u32 rec, u32 id) {
    u32 comp = RD32(HAND_COMP) + id * 0x1Cu, n = 0;
    for (u32 a = rec + 0xCu; a < rec + 0x174u; a += 4u) RD32(a) = 0;
    for (u32 k = 0; k < 5u; k++) {
        u32 e = RD16(comp + 8u + 2u * k);
        if (!e) continue;
        ((void (*)(u32, u32, u32))ENC_UNIT_INIT)(rec + 0xCu + n * 0x3Cu, 1u, e);
        n++;
    }
    RD32(rec + 4) = rec + 0xCu;
    RD16(rec + 2) = (unsigned short)n;
    RD16(rec + 8) = (unsigned short)id;
}
/* put the Shadow's own encounter back once its battle is over (fled / dropped: the Shadow stays on the floor);
 * a won battle frees the slot's record: then the slot no longer points at it and nothing is written */
static void hand_restore(void) {
    u32 r = cfg.hand_rec;
    if (!r) return;
    u32 slot = cfg.hand_orig >> 26, hid = (cfg.hand_orig >> 16) & 0x3FFu;
    if (slot < 24u && RD32(SHADOW_SLOTS + slot * 0x1C0u + 0x48) == r && ptr_ok(r) && RD16(r + 8) == hid)
        hand_build(r, cfg.hand_orig & 0xFFFFu);
    cfg.hand_rec = 0;
}
/* on a step encounter's Shadow pick: phase in hand_moon and the roll wins -> that Shadow fights as the Hand */
static void hand_pick(u32 slot) {
    u32 rec = RD32(SHADOW_SLOTS + slot * 0x1C0u + 0x48);
    if (cfg.hand_rec || !ptr_ok(rec) || !(cfg.hand_moon >> ((AL->pad[6] / 16u) & 15u) & 1u)) return;
    if (enc_rand(100u) >= cfg.hand_pct) return;
    u32 id = hand_encounter(25u), orig = RD16(rec + 8);
    if (!id || orig == id || orig == 0x1FAu) return;
    cfg.hand_orig = (slot << 26) | (id << 16) | orig;
    cfg.hand_rec = rec;
    hand_build(rec, id);
    cfg.hand_count++;
}

/* Red Shadows (2026-11-29): RED_KEY (pturn.c RedSt.key, Pt page) = the encounter id of the battle we start with a
 * red Shadow; pturn takes it at the battle start (party opens, escape certain) and clears it */
#define RED_KEY  (*(volatile u32 *)0x01F34CE0u)
static void red_arm(u32 rec) {
    if (RD32(0x01F34000u) == 0x31545450u && ptr_ok(rec)) { RED_KEY = RD16(rec + 8); cfg.red_count++; }
}
/* a red roll whose Shadow is a normal one: it fights as the floor's red encounter (Golden Hand rebuild/restore) */
static int red_convert(u32 slot) {
    u32 rec = RD32(SHADOW_SLOTS + slot * 0x1C0u + 0x48);
    if (cfg.hand_rec || !ptr_ok(rec)) return 0;
    u32 id = hand_encounter(20u), orig = RD16(rec + 8);
    if (!id || orig == 0x1FAu) return 0;
    if (orig != id) {
        cfg.hand_orig = (slot << 26) | (id << 16) | orig;
        cfg.hand_rec = rec;
        hand_build(rec, id);
    }
    return 1;
}

static void enc_frame(void) {
    if (!ENC_PEND) {
        if (cfg.hand_rec && player_model()) hand_restore();
        return;
    }
    volatile short *touch = (volatile short *)ENC_TOUCH;
    u32 hero = player_model();
    if (!hero) {                                   /* field player gone = battle running */
        if (ENC_PEND > 1u) { ENC_COUNT++; ENC_COOL = cfg.enc_cool; }
        ENC_PEND = 0; ENC_OBJ = 0;
        return;
    }
    if (++ENC_PEND > 400u) {                       /* no battle: take our touch back so it can't fire later */
        if (ENC_OBJ && *touch == (short)(ENC_OBJ - 1u)) *touch = -1;
        if (RD32(0x01F34000u) == 0x31545450u) RED_KEY = 0;
        ENC_PEND = 0; ENC_OBJ = 0; ENC_COOL = 2u; return;
    }
    if (ENC_OBJ) {                                 /* keep our Shadow in front: its attack animation must run */
        u32 o = RD32(SHADOW_SLOTS + (ENC_OBJ - 1u) * 0x1C0u + 0x54);
        if (!ptr_ok(o)) return;
        u32 md = RD32(o + 0x128);
        float fx = RDF(hero + 0x20), fz = RDF(hero + 0x28);
        float l = ee_sqrt(fx * fx + fz * fz);
        if (!ptr_ok(md) || !(l > 0.01f && l < 1000.0f)) return;
        fx /= l; fz /= l;
        WRF(md + 0x30, RDF(hero + 0x30) + fx * 110.0f);
        WRF(md + 0x34, RDF(hero + 0x34));
        WRF(md + 0x38, RDF(hero + 0x38) + fz * 110.0f);
        WRF(md + 0x20, -fx); WRF(md + 0x28, -fz);
        return;
    }
    if (*touch >= 0) return;                       /* a real contact is already running */
    /* kind (slot +0x18C): 1 normal first, then 2; 3 (rare Hand) only on a rare-Shadow floor (floor mode 3 =
       0x001C0040(): every Shadow spawns as the floor's Hand, navigator "more Shadows than usual"; Arqa 28F,
       2026-11-26: no kind 1/2 there, so no battle ever started and the Reaper came); never Reaper 4 / special 5.
       Red roll (red_moon phase, red_pct %, not on a Hand floor): kind 2 first, else a kind 1 becomes the red one */
    u32 t = RD32(DUNGEON_TASK), d = ptr_ok(t) ? RD32(t + 0x3C) : 0;
    int rare = ptr_ok(d) && RD32(d + 0x28) == 3u;
    u32 passes = rare ? 72u : 48u;
    int red = !rare && (cfg.red_moon >> ((AL->pad[6] / 16u) & 15u) & 1u) && enc_rand(100u) < cfg.red_pct;
    if (RD32(0x01F34000u) == 0x31545450u) RED_KEY = 0;
    for (u32 n = 0; n < passes; n++) {
        u32 i = n % 24u, s = SHADOW_SLOTS + i * 0x1C0u;
        u32 o = RD32(s + 0x54), kind = n / 24u + 1u;
        if (red && kind < 3u) kind ^= 3u;          /* 2, then 1 */
        if (RD32(s + 0x18C) != kind) continue;
        if (!RD32(s + 0x48) || !ptr_ok(o) || !is_field_shadow(o)) continue;
        if (kind == 2u || (red && red_convert(i))) red_arm(RD32(s + 0x48));
        else hand_pick(i);                         /* Golden Hand: may turn this encounter into the Hand's */
        *(volatile unsigned char *)ENC_TOUCH_WHO = 0;
        *touch = (short)i;
        ENC_OBJ = i + 1u;                          /* slot + 1 (0 = none yet) */
        return;
    }
    ENC_PEND = 0;                                  /* no Shadow on this floor */
}

/* field Shadows (category 1, id 0x460+): keep them far off the map (no sight, no contact) */
static void shadows_away(void) {
    u32 mgr = RD32(FLD_MGR_PTR);
    if (!ptr_ok(mgr)) return;
    u32 tbl = RD32(mgr + 8);
    if (!ptr_ok(tbl)) return;
    u32 o = RD32(tbl + 4);
    for (u32 k = 0; ptr_ok(o) && k < 64; k++, o = RD32(o + 0xF8)) {
        if (!is_field_shadow(o)) continue;
        if (ENC_OBJ && o == RD32(SHADOW_SLOTS + (ENC_OBJ - 1u) * 0x1C0u + 0x54)) continue;   /* enc_frame's */
        u32 model = RD32(o + 0x128);
        WRF(model + 0x30, 90000.0f); WRF(model + 0x38, 90000.0f);
    }
}


/* an ally (party 0x401-0x40F, real positions: allies_restore ran) within talk range of the hero */
#define TALK_DIST 320.0f
static int ally_near(void) {
    u32 hero = player_model();
    if (!hero) return 0;
    float hx = RDF(hero + 0x30), hz = RDF(hero + 0x38);
    u32 mgr = RD32(FLD_MGR_PTR);
    if (!ptr_ok(mgr)) return 0;
    u32 tbl = RD32(mgr + 8);
    if (!ptr_ok(tbl)) return 0;
    u32 o = RD32(tbl + 4);
    for (u32 k = 0; ptr_ok(o) && k < 64; k++, o = RD32(o + 0xF8)) {
        u32 id = RD32(o);
        if ((id >> 10) != 1 || (id & 0x3FFu) == 0 || (id & 0x3FFu) >= 0x10u) continue;
        u32 md = RD32(o + 0x128);
        if (!ptr_ok(md)) continue;
        float dx = RDF(md + 0x30) - hx, dz = RDF(md + 0x38) - hz;
        if (dx * dx + dz * dz < TALK_DIST * TALK_DIST) return 1;
    }
    return 0;
}


/* ---- EE gate (release route A, 2026-11-18; see the respective notes file) ------------------------------------------
 * Mirrors the keeper (tools/fpcam.py keep): fpcam only on Tartarus floors (field major 21-26, not block dead ends)
 * in the Dark Hour (u16 0x0083679E == 8), never on 4/20 (u16 day 0x0083679C == 15). Battles in the Dark Hour keep
 * the battle start type / full party words (the start type is rolled after the field id changes).
 * Code words are switched from the EE itself (no outside writer racing the recompiler), only over the retail or
 * patched word, then FlushCache. A field id of 0/0 (loads) changes nothing; leaving needs GATE_HYST reads. */
#define DAY_ADDR        0x0083679Cu
#define FIELD_ADDR      0x0086AFC0u
#define TOD_DARK_HOUR   8u
#define GATE_HYST       15u
#define NOSWING_ADDR    0x001E0B1Cu
#define NOSWING_ORIG    0x14400009u
#define NOSWING_PATCH   0x10000009u
#define BTLTYPE_ADDR    0x0029B504u
#define BTLTYPE_ORIG    0xA462001Au
#define BTLTYPE_PATCH   0xA460001Au
#define FULLPARTY_ADDR  0x001C7A34u
#define FULLPARTY_ORIG  0x45000012u
#define FULLPARTY_PATCH 0x00000000u
/* No random party split (2026-11-21, see the respective notes file): the new-floor special roll 0x001BF340 returns
 * the floor type (dungeon state +0x28: 1 more enemies, 2 none, 3 rare, 4 SPLIT); its split result `li v0, 4` becomes
 * `li v0, 0` = a normal floor. Only that roll writes the type, so scripted story splits are untouched. */
#define NOSPLIT_ADDR    0x001BF528u
#define NOSPLIT_ORIG    0x24020004u
#define NOSPLIT_PATCH   0x24020000u
#define MOD_LO         0x01F00000u
#define MOD_HI          0x01F14000u

static void flush_cache(void) {
    /* FlushCache(0) = data writeback, FlushCache(2) = instruction cache invalidate (EE syscall 0x64) */
    __asm__ volatile("li $3, 0x64\n\tmove $4, $0\n\tsyscall\n\tnop\n\tli $3, 0x64\n\tli $4, 2\n\tsyscall\n\tnop"
                     ::: "$1", "$2", "$3", "$4", "$5", "$6", "$7", "$8", "$9", "$10", "$11", "$12", "$13", "$14", "$15", "$24", "$25", "memory");
}

static int code_set(u32 a, u32 orig, u32 patch, int on) {
    u32 cur = RD32(a), want = on ? patch : orig;
    if (cur == want || (cur != orig && cur != patch)) return 0;      /* done, or not the retail game: never write */
    WR32(a, want);
    return 1;
}

static int name_is(u32 n, const char *name);
static u32 find_task(const char *name, u32 cache);
static void ee_install(void);
static void ee_uninstall(void);
static void pturn_tick(u32 maj, u32 min, u32 day, u32 st);
static void gb_tick(int active);
static void bd_tick(u32 st, u32 maj);
static int band_ok(void);
static int talk_hook(int on);

static u32 gate_field(void) {
    u32 v = RD32(FIELD_ADDR);
    if (v & 0xFFFFu) return v;                       /* minor << 16 | major (little-endian u16 pair) */
    /* after a Tartarus stairs change the field word stays 0: "field root" task data +0x10 / +0x12 */
    static const char root[] = "field root";
    u32 n = find_task(root, 0);
    if (!n) return 0;
    u32 d = RD32(n + 0x3C);
    return ptr_ok(d) ? (u32)RD16(d + 0x10) | ((u32)RD16(d + 0x12) << 16) : 0;
}

static const struct { const char *name; u32 orig; } TASK_ORIG[] = {
    { "player pad proc", 0x001E05B0u }, { "draw character m", 0x0019E330u },
    { "etc Draw", 0x00198F90u }, { "H_DayPartsDraw", 0x00183410u }, { "GojituDayPartsDraw", 0x00188250u } };

static void tasks_restore(void) {                    /* fpcam.py restore_ctl_task */
    u32 n = RD32(TASK_ROOT_PTR);
    for (u32 k = 0; ptr_ok(n) && k < 512; k++, n = RD32(n + 0x40)) {
        u32 fn = RD32(n + 0x34);
        if (fn < MOD_LO || fn >= MOD_HI) continue;
        for (u32 t = 0; t < sizeof(TASK_ORIG) / sizeof(TASK_ORIG[0]); t++)
            if (name_is(n, TASK_ORIG[t].name)) { WR32(n + 0x34, TASK_ORIG[t].orig); break; }
    }
}

#define HUD_MAGIC_ADDR (0x01F17C00u + 0x88u)

/* returns 1 when fpcam runs this frame */
/* anime cutscene running (2026-11-27). "H_SfdPlay" (h_sfdply.c, proc 0x0010A860) is RESIDENT: idle it keeps state
 * 0, no player, no work buffers (slots 6/7, record 0x01023CF0). Task data (+0x3C): +0x1EE state (0 = idle, the end
 * path writes 0), +0x1EA movie index, +0x4 Sofdec player, +0x1E0 / +0x200 work buffers (freed through RW's table). */
static int movie_on(void) {
    static const char movie[] = "H_SfdPlay";
    u32 n = find_task(movie, 0);
    if (!n) return 0;
    u32 d = RD32(n + 0x3C);
    if (!ptr_ok(d)) return 0;
    return RD16(d + 0x1EE) != 0u || RD32(d + 0x4) || RD32(d + 0x1E0) || RD32(d + 0x200);
}

/* story event on a Tartarus floor (6/8 Fuuka rescue, Arqa 22/18: script "call_event_182_185", tasks evtPMFileReader /
 * event Draw 3D; user 2026-11-27: the scene kept the first-person camera). Chests, Terminals, ally talk, navigator
 * lines are other procedures and keep first person. Gate off while the script runs and EVT_HOLD pad reads after it
 * (an event can drop its script for a moment); then the gate comes back at once if still on the floor. */
#define EVT_HOLD      0x01F13F10u       /* cfg page tail (after HEAL_LOG's 4 words) */
#define EVT_HOLD_N    30u
static int story_event(void) {
    u32 sp = RD32(SCRIPT_RUN_PTR);
    return ptr_ok(sp) && RD32(sp) == 0x6C6C6163u && RD32(sp + 4) == 0x6576655Fu &&    /* "call" "_eve" */
           (RD32(sp + 8) & 0xFFFFFFu) == 0x5F746Eu;                                  /* "nt_" */
}

/* scripts that can play an anime movie while the field is Tartarus at the Dark Hour (disc scan of CALL_MOVIE,
 * 2026-11-29): "call_event_*" (6/8 Fuuka rescue, P3CT007), "last_stair" (1/31 climb: P3CT026-029 + P3CT002_00),
 * COMUPACK "eNNN_*" event procs. bd_tick frees the backdrop set while one runs (its 4.5 MB Sofdec block). */
static int movie_script(void) {
    u32 sp = RD32(SCRIPT_RUN_PTR);
    if (!ptr_ok(sp)) return 0;
    u32 w0 = RD32(sp), w1 = RD32(sp + 4);
    if (story_event()) return 1;
    if (w0 == 0x7473616Cu && w1 == 0x6174735Fu && (RD32(sp + 8) & 0xFFFFFFu) == 0x007269u) return 1;   /* last_stair */
    u32 d1 = ((w0 >> 8) & 0xFFu) - 0x30u, d2 = ((w0 >> 16) & 0xFFu) - 0x30u, d3 = (w0 >> 24) - 0x30u;
    return (w0 & 0xFFu) == 0x65u && d1 < 10u && d2 < 10u && d3 < 10u && (w1 & 0xFFu) == 0x5Fu;      /* eNNN_ */
}

/* The Answer's Abyss of Time (2026-12-06): the same random dungeon (task "automatic dungeon", encounter groups with
 * red / Hand bands) on fields 41-45 (disc: F041-F045 _000 random pack + _050 fixed floor; F046 / F047 only _050).
 * First floor seen live: 41/18, time of day 6 (no Dark Hour in The Answer), day 360. Gate: any time, minor < 50.
 * ABYSS_ON = the last real field was the Abyss (41-47): its battles (major >= 200) and floor changes (0/0) keep the
 * battle / split words like the Dark Hour does for Tartarus. */
/* ABYSS_ON (0x01F13F14, cfg page tail after EVT_HOLD): common.h, gridb reads it too */

static int gate_tick(void) {
    if (!cfg.gate_ee) return 1;
    u32 f = gate_field(), maj = f & 0xFFFFu, min = f >> 16;
    cfg.gate_field = (maj << 16) | min;
    u32 day = RD16(DAY_ADDR), tod = RD16(DAY_ADDR + 2);
    u32 st = cfg.gate_state;
    if (maj && maj < 200u) ABYSS_ON = maj >= 41u && maj <= 47u;
    int abyss = ABYSS_ON == 1u;
    if (maj) {
        int dark = tod == TOD_DARK_HOUR && day != 15u;
        /* minor >= 50 = a block's fixed dead-end floors (vanilla): Thebel 16F (21, 50), Yabbashah 89F (23, 50) and
           114F (23, 51), 2026-11-24. Random and guardian floors use minor 18 */
        int active = (dark && maj >= 21u && maj <= 27u && min < 50u) || (abyss_maj(maj) && min < 50u);   /* 27 = Monad */
        int battle = (dark || abyss) && maj >= 200u;
        u32 want = (u32)active | ((u32)battle << 1);
        if (want == st) cfg.gate_off = 0;
        else if (want & 1u) { st = want; cfg.gate_off = 0; }        /* entering: at once */
        else if (++cfg.gate_off >= GATE_HYST) { st = want; cfg.gate_off = 0; }
    }
    /* a cutscene ends the exploration (6/8: Arqa floor -> anime, user 2026-11-27): first person + grid off at once,
       before its decoder takes the band (band_ok) */
    if ((st & 1u) && movie_on()) { st &= ~1u; cfg.gate_off = 0; }
    u32 hold = RD32(EVT_HOLD);
    if (story_event()) hold = EVT_HOLD_N;
    else hold = (hold && hold <= EVT_HOLD_N) ? hold - 1u : 0u;
    WR32(EVT_HOLD, hold);
    if ((st & 1u) && hold) { st &= ~1u; cfg.gate_off = 0; }
    if (st != cfg.gate_state && !(st & 1u)) {        /* leaving a floor: task hooks back, HUD off */
        tasks_restore();
        WR32(HUD_MAGIC_ADDR, 0);
        ee_uninstall();
    }
    cfg.gate_state = st;
    cfg.nr_pass = !(st & 1u);
    int w = code_set(NOSWING_ADDR, NOSWING_ORIG, NOSWING_PATCH, st & 1u);
    w |= code_set(BTLTYPE_ADDR, BTLTYPE_ORIG, BTLTYPE_PATCH, st != 0);
    w |= code_set(FULLPARTY_ADDR, FULLPARTY_ORIG, FULLPARTY_PATCH, st != 0);
    w |= talk_hook((int)(st & 1u));             /* Square talk menu: the finder's call (see talk_menu) */
    /* the roll runs while the next floor loads (field 0/0) or on the climb from the lobby (outside the gate):
       keep it for the whole Dark Hour, not only while st is set */
    w |= code_set(NOSPLIT_ADDR, NOSPLIT_ORIG, NOSPLIT_PATCH, (tod == TOD_DARK_HOUR && day != 15u) || abyss);
    if (w) flush_cache();
    pturn_tick(maj, min, day, st);
    bd_tick(st, maj);
    return (int)(st & 1u);
}

/* ---- Square = talk menu (2026-12-07, user; GitHub issue #1 points 1-2) ------------------------------------------
 * R3 only talked to an ally standing IN FRONT of the hero: the game's finder 0x001C6F50(self = hero slot 0x008717A0,
 * f12 cone 90, f13 range 200) keeps an ally within 200 units and the 90 degree cone, and in first person the party
 * walks behind (live, Malebolge 1F: R3 did nothing with Yukari / Akihiko / Metis beside and behind). Square (party
 * orders, blocked) now opens a menu of the other three members; picking one returns that ally's field slot from the
 * finder for a few frames while Cross is sent, so the game runs that ally's own talk (status / equipment, healing,
 * per ally) wherever it stands. Field party slots 0x008717A0 + n x 0x1C0 (0 = leader, 1..3 = allies): +0x48 party
 * record (0 = empty slot; its +4 = member unit, u16 char id at +2), +0x1B4 the ally's script. The finder's only
 * call (field control 0x001CA41C) is hooked on gated floors only; the talk then starts as vanilla:
 * 0x0035BB40(10, slot +0x1B4, 9) (Yukari "party_yukari", Metis "party_aragaki" in its own file; both verified live,
 * the camera did not turn). The finder also skips slots where 0x002FF790(+0x48) == 1 (KO'd): shown greyed here. */
#define TM_ADDR      0x01F13F20u       /* cfg page tail, after ABYSS_ON */
#define TM_MAGIC     0x314B4C54u       /* 'TLK1' */
#define TALK_FIND    0x001C6F50u
#define TALK_CALL    0x001CA41Cu
#define TALK_ORIG    0x0C071BD4u       /* jal 0x001C6F50 */
#define FCHAR_TBL    0x008717A0u
#define FCHAR_SZ     0x1C0u
#define PARTY_DOWN   0x002FF790u
#define NAME_TBL     0x005E37D0u       /* first names by char id: 0 Metis, 1 leader, 2 Yukari .. 9 Shinjiro, 10 Koromaru */
#define TM_FORCE     6                 /* pad reads the finder returns the pick (Cross is sent for 3) */
#define TM_OPEN_F    8u                /* frames: panel scale-up from its centre */
#define TM_ROW_D     3u                /* frames: first name bar starts, then one more per row */
#define TM_ROW_F     8u                /* frames: a name bar slides in from the right */
#define TM_CLOSE_F   6u                /* frames: shrink back to the centre */
/* menu sounds = the game's own (0x0010A4E0(0, 0, 0, id), logged 2026-12-07 on slot 2): generic menu input
   0x0011B6xx: 0 cursor, 1 confirm, 2 cancel; camp menu window 0x0011Fxxx: 3 open (Triangle), 4 close (after 2) */
#define SE_PLAY      0x0010A4E0u
static void talk_se(u32 id) { ((void (*)(u32, u32, u32, u32))SE_PLAY)(0u, 0u, 0u, id); }
typedef struct {
    u32 magic, open, cur, n;
    u32 ent[3], id[3], ok[3];          /* slot address, char id, talkable (not KO'd) */
    u32 prev;                          /* buttons held last read (1 = down; bit 0x10000 stick up, 0x20000 down) */
    u32 pick; s32 force;               /* slot the finder returns while force > 0 */
    u32 draws, ldraws, stale;          /* menu drawn (hud_draw): closed if the HUD stops drawing it */
    u32 opens, talks;                  /* debug counters */
    u32 t0, c0;                        /* FRAME_CTR at the open / at the close (open = 2: closing animation) */
} TalkMenu;
#define TM ((TalkMenu *)TM_ADDR)

/* On gated floors an ally talk comes ONLY from the menu (2026-12-07, Tziah 162F: a grid press on an empty chest
   spot reached Akihiko standing in front). The player's own Cross is held back near allies anyway (ally_near), so
   the finder only ever answered our grid presses (chest reach, Terminal, stairs): now "nobody". */
__attribute__((used)) u32 fp_talkpick(u32 self, float cone, float range) {
    TalkMenu *t = TM;
    (void)self; (void)cone; (void)range;
    if (t->magic == TM_MAGIC && t->force > 0 && t->pick) return t->pick;
    return 0;
}

/* the call -> fp_talkpick on gated floors, back to the finder off them; any jal into our band counts as ours (an
   older build's address after a rebuild), anything else (not the retail game) is never written */
static int talk_hook(int on) {
    u32 cur = RD32(TALK_CALL);
    u32 jal = 0x0C000000u | (((u32)&fp_talkpick & 0x0FFFFFFFu) >> 2), want = on ? jal : TALK_ORIG;
    u32 tgt = (cur & 0x03FFFFFFu) << 2;
    if (cur == want) return 0;
    if (cur != TALK_ORIG && !((cur >> 26) == 3u && tgt >= MOD_LO && tgt < MOD_HI)) return 0;
    WR32(TALK_CALL, want);
    return 1;
}

static void talk_reset(void) {
    TalkMenu *t = TM;
    for (u32 k = 0; k < sizeof(TalkMenu); k += 4) WR32(TM_ADDR + k, 0);
    t->magic = TM_MAGIC;
    t->prev = 0xFFFFFFFFu;             /* a button held when the menu state starts is not a press */
}

static void talk_scan(TalkMenu *t) {
    t->n = 0;
    for (u32 s = 1; s <= 3u; s++) {
        u32 e = FCHAR_TBL + s * FCHAR_SZ, p = RD32(e + 0x48);
        if (!ptr_ok(p)) continue;
        u32 u = RD32(p + 4);
        u32 id = ptr_ok(u) ? RD16(u + 2) : 0u;
        if (id < 2u || id > 10u) continue;
        t->ent[t->n] = e; t->id[t->n] = id;
        t->ok[t->n] = ((u32 (*)(u32))PARTY_DOWN)(p) != 1u;
        t->n++;
    }
}

static const char *talk_name(u32 id) {
    /* char 9 is Shinjiro in The Journey and Metis in The Answer (same member block; the table keeps Metis at 0) */
    u32 i = (id == 9u && ABYSS_ON == 1u) ? 0u : id;
    u32 s = RD32(NAME_TBL + 4u * i);
    return ptr_ok(s) ? (const char *)s : "?";
}

/* one free-roam pad read; held = buttons down (bit = BUTTONS in tools/fpcam.py). Returns 1 while the menu takes the
   input (the caller neutralises the pad). Square opens, Up / Down (D-pad or left stick) move, Cross talks, Circle /
   Triangle / Square close. */
static int talk_menu(u32 held, u32 ly) {
    TalkMenu *t = TM;
    if (t->magic != TM_MAGIC || t->open > 2u || t->cur > 2u || t->n > 3u) talk_reset();
    if (ly < 0x40u) held |= 0x10000u;
    else if (ly > 0xC0u) held |= 0x20000u;
    u32 edge = held & ~t->prev;
    t->prev = held;
    u32 now = RD32(FRAME_CTR);
    if (t->open == 2u && (u32)(now - t->c0) >= TM_CLOSE_F) t->open = 0;
    if (t->open != 1u) {                       /* closed (or shrinking away: the pad is the player's again) */
        if (!(edge & 0x80u) || RD32(HUD_MAGIC_ADDR) != 0x31445548u) return 0;   /* HUD on ('HUD1') */
        talk_scan(t);
        if (!t->n) return 0;
        t->open = 1; t->cur = 0; t->stale = 0; t->ldraws = t->draws; t->opens++; t->t0 = now;
        for (u32 k = 0; k < t->n; k++) if (t->ok[k]) { t->cur = k; break; }
        talk_se(3u);                           /* = Triangle's camp menu */
        return 1;
    }
    /* not drawn for ~1 s (y_StratumParts_p screen, HUD gone): never an invisible menu holding the pad */
    if (t->draws != t->ldraws) { t->ldraws = t->draws; t->stale = 0; }
    else if (++t->stale > 60u) { t->open = 0; return 0; }
    s32 dir = (edge & 0x11000u) ? -1 : ((edge & 0x24000u) ? 1 : 0);
    if (dir && t->n > 1u) { t->cur = (t->cur + t->n + (u32)dir) % t->n; talk_se(0u); }
    if (edge & 0x40u) {                /* Cross: talk (a KO'd ally cannot talk, as in vanilla) */
        if (t->ok[t->cur]) {
            t->pick = t->ent[t->cur]; t->force = TM_FORCE; t->talks++;
            GR->talk_inj = 3;
            t->open = 0;
            talk_se(1u);
        }
    } else if (edge & 0xB0u) {         /* Circle, Triangle, Square: backing out of the camp menu = 2 then 4 */
        t->open = 2u; t->c0 = now;
        talk_se(2u); talk_se(4u);
    }
    return 1;
}

/* ---- Alertness / Shadow Sensor help texts (user 2026-12-05) -------------------------------------------------------
 * Alertness (skill 0x230; Shadow Sensor grants it) now raises the party's opening chance (pturn.c party_opens). Its
 * two help texts sit in message files loaded at boot and resident at the same address in every savestate checked
 * (accessory help 0x013774EE, skill help 0x0138E32A). Never a blind pnach write (before the load that is other heap
 * data): each pad read compares the first byte, and only the exact vanilla 40-byte text (incl. its final newline) is replaced by 39 + NUL,
 * same length, the file's sizes untouched). A file elsewhere (other ISO / The Answer) = nothing written. */
static void alert_help(void)
{
    static const char NEWT[40] = "Raises odds of acting\nfirst in battle.\n";   /* 39 + NUL over 40 + NUL */
    static const char OLD0[41] = "Lowers enemy's rate\nof surprise attack.\n";
    static const char OLD1[41] = "Lowers odds of being\ntaken by surprise.\n";
    static const u32 AD[2] = { 0x013774EEu, 0x0138E32Au };
    for (int i = 0; i < 2; i++) {
        volatile unsigned char *p = (volatile unsigned char *)AD[i];
        const char *o = i ? OLD1 : OLD0;
        if (p[0] != (unsigned char)'L') continue;           /* cheap test first: rewritten or not loaded */
        int j = 0;
        while (j < 40 && p[j] == (unsigned char)o[j]) j++;
        if (j < 40 || p[40] != 0) continue;
        for (j = 0; j < 40; j++) p[j] = (unsigned char)NEWT[j];   /* NEWT[39] = NUL */
    }
}

/* replaces 'jal scePadRead' (0x005119E0) at 0x001033F0 in the game's pad update (0x00103110).
   buf = raw DualShock frame at 0x007E0700: [2],[3] buttons active-low, [4..7] rx ry lx ly. */
#define SCE_PAD_READ 0x005119E0u
__attribute__((section(".text.entry"), used))
s32 fp_padread(s32 port, s32 slot, unsigned char *buf) {
    s32 r = ((s32 (*)(s32, s32, unsigned char *))SCE_PAD_READ)(port, slot, buf);
    if (port != 0) return r;
    if (!band_ok()) return r;      /* cfg overwritten (cutscene frame buffers) and not healed yet: game pad only */
    cfg.pad_reads++;
    if (cfg.inj_frames) {          /* injected input counts as real input */
        u32 mk = cfg.inj_mask;
        buf[2] &= (unsigned char)~(mk >> 8);
        buf[3] &= (unsigned char)~(mk & 0xFFu);
        u32 st = cfg.inj_stick;
        if (st) { buf[6] = (unsigned char)(st >> 16); buf[7] = (unsigned char)(st >> 24); }
        cfg.inj_frames--;
    }
    allies_restore();                              /* (before the gate: a frame drawn just before leaving) */
    alert_help();
    if (!gate_tick()) {                            /* outside the gate: the game's own pad read only */
        /* off the floor (lobby, event; not a battle): the grid's runtime starts over on the next floor (user
           2026-11-28, slot 1: Terminal -> lobby -> back to the SAME map kept the frozen G_PRESS, no rebuild) */
        if (!(cfg.gate_state & 2u)) GR->smagic = 0;
        TM->open = 0; TM->force = 0; TM->pick = 0;  /* talk menu closed off the floor (finder unhooked) */
        gb_tick(0); return r;
    }
    if (cfg.gate_ee) ee_install();                 /* camera hook + HUD block (was fpcam.py install) */
    hook_ctl();
    hook_chardraw();
    hook_hud();
    if (cfg.shadows_off) shadows_away();
    enc_frame();
    gb_tick(1);                                    /* EE grid builder (gridb.c): new floor / chest opened */
    /* the player pad task also runs during ally talks: free roam = that task AND no field script running
       (0x007CE57C flag / 0x007CE580 procedure: 1 + pointer in talks, 0 when roaming; verified with Yukari) */
    /* non-blocking scripts keep the grid: ally level-up chatter (top-left portraits) runs as task "report_lv_up"
       (slot 8, 2026-11-07); real talks are "party_<name>" etc. Task name = first 16 bytes of the record. */
    /* a read the game itself ignores (0x00103440: status byte buf[0] != 0 or mode buf[1] not 0x79/0x73/0x41, e.g.
       around a load) is no input: its button bytes must not start a grid action (user 2026-11-28: after a lobby
       teleport a phantom Cross started the Terminal reach and its injected press opened an ally talk) */
    if (buf[0] != 0u || (buf[1] != 0x79u && buf[1] != 0x73u && buf[1] != 0x41u)) return r;
    if (has_control() && !script_blocking()) {
        /* Cross never reaches the game directly (no attack swing, no ally talk); facing an
           object cell (chest, stairs...: grid flag 0x200) the grid leans in and presses it */
        int xdown = !(buf[3] & 0x40u);
        Grid *g = GR;
        u32 held = ~(((u32)buf[2] << 8) | buf[3]) & 0xFFFFu;
        /* Square = party orders (Spread out / Priority / Regroup): blocked (user 2026-11-08: a spread party left
           the hero untouchable by Shadows, slot 2; the grid dungeon keeps the party together). It opens our talk
           menu instead (2026-12-07, talk_menu); R3 no longer talks (it only reached an ally in front) */
        buf[3] |= 0x80u;
        if (talk_menu(held, buf[1] == 0x41u ? 0x80u : buf[7])) {   /* menu open: it takes the whole pad */
            buf[2] = 0xFFu; buf[3] = 0xFFu;
            buf[4] = 0x80u; buf[5] = 0x80u; buf[6] = 0x80u; buf[7] = 0x80u;
            xdown = 0;
        }
        if (cfg.x_block) buf[3] |= 0x40u;          /* Cross released: no swing, no ally talk */
        else if (xdown && ally_near()) buf[3] |= 0x40u;   /* (swing patched out) allies: talk through the menu */
        g->r3prev = 1;
        if (TM->force > 0) TM->force--;
        if (g->talk_inj > 0) { g->talk_inj--; buf[3] &= (unsigned char)~0x40u; }
        grid_frame(buf, xdown);                    /* grid_on 0 / no grid for this map: directions held */
    } else {
        GR->prev = 0;                              /* no edge carried into the next control */
        GR->talk_inj = 0;                          /* the talk started: no leftover Cross after it */
        TM->open = 0; TM->force = 0; TM->pick = 0; /* talk menu: the talk (or anything else) took over */
        TM->prev = 0xFFFFFFFFu;                    /* a button held when control returns is not a press */
        GR->r3prev = 1;                            /* an R3 still held when the talk ends is not a new press */
        GR->xprev = 1;                             /* same for Cross (closing a message / menu, a warp's confirm) */
        /* our Cross press opened something (Terminal menu, talk, chest): it is done. Left at G_PRESS it pressed its
           second frame when control came back (lobby warp back to the same floor -> ally talk, slot 1 2026-11-28) */
        if (GR->phase == G_PRESS) { GR->phase = G_HOLD; GR->t = 0; }
    }
    return r;
}

/* ---- HUD (2026-11-13, user: example1.jpg) ---------------------------------------------------------------------
 * - top right day panel (date / Dark Hour / Next / moon) hidden: task "H_DayPartsDraw" (0x00183410) -> fp_noop
 * - minimap moved to the top right: "y_smap draw proc" data +0x85C/+0x860 = base (tiles, arrow, stairs follow it),
 *   "y_smap mask draw" data +0x14 (window boxes), the octagon backing = 4 RETAINED sprites of smap/i_mini_map01.spr
 *   (ids 0..3, objects at smap data +0x4C..+0x58: +8 spr, +0xC id, +0x10 x, +0x14 y; base + (-25|+63, -24|+62)),
 *   and the creation globals 0x007CC2A0/B0/B8 (minimap rebuilt after menus / battles). tools/fpcam.py restores.
 * - P1 moon panel (top left) + DIR bar + compass letters, drawn after the task "etc Draw" (0x00198F90) with
 *   RenderWare Im2D (as pturn.c) and the game's text call 0x003B2CB0 (EE ABI: a0 x, a1 y, a2 colour, a3 font,
 *   t0 ?, t1 string, t2 size, t3 0, f12 scale; args from the floor-name panel 0x0018EA7C).
 * Moon (Persona 1, DNG step routine 0x80069754): one phase per 16 steps, 16 phases: 0 = new moon -> DIM MOON,
 *   8 = full -> BRIGHT MOON, 1..7 waxing n/8, 9..15 waning (16 - p)/8. Steps = grid steps (MOON_STEPS). */
#define ETC_DRAW_PROC  0x00198F90u
#define DAYPARTS_PROC  0x00183410u
#define GOJITU_DAY_PROC 0x00188250u     /* The Answer: "GojituDayPartsDraw" */
#define TEXT_DRAW      0x003B2CB0u
#define RWG            0x00960070u
#define SMAP_SPR       0x007CE6E4u
#define MOON_STEPS     (AL->pad[6])
#define HUD_VBUF       0x01F17A00u
#define HUD_ADDR       0x01F17C00u
typedef struct {
    s32 x, y; u32 col, font, t0; u32 str; u32 size, t3; float scale; u32 pad[3];
    u32 etc_node, day_node, smap_node, mask_node;
    float bx, by;                  /* minimap base wanted (0 = leave) */
    u32 draws;
    s32 phase_dbg;
    char txt[32];
    u32 col_text, col_dir;         /* text colours (tuning) */
    float tscale, tbig;            /* text scales: small, big */
    s32 tsize;                     /* size arg */
    u32 dirmap;                    /* 2 bits per grid dir (0 +z, 1 +x, 2 -z, 3 -x): 0 N 1 E 2 S 3 W */
    u32 magic;
    u32 t0v, fontv;                /* text call t0 (style) and font id (0 = 5) */
} Hud;
#define HUD ((Hud *)HUD_ADDR)
#define HUD_MAGIC 0x31445548u      /* 'HUD1' */

__asm__(".section .text\n.globl hud_text_call\n.type hud_text_call, @function\n.set noreorder\nhud_text_call:\n"
        "addiu $sp, $sp, -0x20\nsw $ra, 0x10($sp)\nmove $v1, $a0\nlw $a0, 0($v1)\nlw $a1, 4($v1)\nlw $a2, 8($v1)\n"
        "lw $a3, 12($v1)\nlw $t0, 16($v1)\nlw $t1, 20($v1)\nlw $t2, 24($v1)\nlw $t3, 28($v1)\nlwc1 $f12, 32($v1)\n"
        "jal 0x003B2CB0\nnop\nlw $ra, 0x10($sp)\njr $ra\naddiu $sp, $sp, 0x20\n.set reorder\n.previous\n");
void hud_text_call(u32 args);

__asm__(".section .text\n.globl fp_hud\n.type fp_hud, @function\n.set noreorder\nfp_hud:\naddiu $sp, $sp, -0xA0\nsw $ra, 0x90($sp)\n.word 0x7FB00000\n.word 0x7FB10010\n.word 0x7FB20020\n.word 0x7FB30030\n.word 0x7FB40040\n.word 0x7FB50050\n.word 0x7FB60060\n.word 0x7FB70070\n.word 0x7FBE0080\njal c_hud\nnop\n.word 0x7BB00000\n.word 0x7BB10010\n.word 0x7BB20020\n.word 0x7BB30030\n.word 0x7BB40040\n.word 0x7BB50050\n.word 0x7BB60060\n.word 0x7BB70070\n.word 0x7BBE0080\nlw $ra, 0x90($sp)\njr $ra\naddiu $sp, $sp, 0xA0\n.set reorder\n.previous\n");
u32 fp_hud(u32 rec);

__attribute__((used)) u32 fp_noop(u32 rec) { (void)rec; return 0; }

/* a = alpha (the text call uses only the colour's low byte) */
static void hud_text_a(s32 x, s32 y, u32 sz, u32 align, const char *s, u32 a) {
    Hud *h = HUD;
    char *d = h->txt; u32 k = 0;
    while (s[k] && k < 31u) { d[k] = s[k]; k++; }
    d[k] = 0;
    h->x = x; h->y = y; h->col = 0xFFFFFF00u | (a & 0xFFu); h->font = 5u; h->t0 = sz; h->str = (u32)d;
    h->size = align; h->t3 = 0; h->scale = 1.0f;
    hud_text_call(HUD_ADDR);
}
static void hud_text(s32 x, s32 y, u32 sz, u32 align, const char *s) { hud_text_a(x, y, sz, align, s, 0xFFu); }

/* tristrip quad: x0 y0 (top left) x1 y1 (bottom left) x2 y2 (top right) x3 y3 (bottom right);
   colour c0 for the left pair, c1 for the right pair (0xAARRGGBB, 0..255) */
static void hud_quad(float x0, float y0, float x1, float y1, float x2, float y2, float x3, float y3, u32 c0, u32 c1) {
    u32 cam = RD32(RWG);
    float z = *(volatile float *)(RWG + 0x18), rz = 1.0f;
    if (ptr_ok(cam)) { float nearp = *(volatile float *)(cam + 0x80); if (nearp > 0.0f) rz = 1.0f / nearp; }
    float P[8] = { x0, y0, x1, y1, x2, y2, x3, y3 };
    for (int i = 0; i < 4; i++) {
        volatile float *v = (volatile float *)(HUD_VBUF + 0x40u * i);
        for (int k = 0; k < 16; k++) v[k] = 0.0f;
        u32 c = i < 2 ? c0 : c1;
        v[0] = P[2 * i]; v[1] = P[2 * i + 1]; v[2] = z; v[6] = rz;
        v[8] = (float)((c >> 16) & 0xFFu); v[9] = (float)((c >> 8) & 0xFFu); v[10] = (float)(c & 0xFFu);
        v[11] = (float)(c >> 24);
    }
    ((void (*)(u32, u32, u32))RD32(RWG + 0x30))(4u, HUD_VBUF, 4u);   /* rwPRIMTYPETRISTRIP */
}

/* disc of radius r at (cx, cy) as 16 horizontal slices; drawn between kl*w and kr*w (w = half width of the
   slice): kl = -1, kr = 1 = full disc; the moon terminator is the ellipse x = k*w */
static void hud_disc(float cx, float cy, float r, float kl, float kr, u32 c) {
    const int N = 16;
    float prev_y = cy - r, pw = 0.0f;
    for (int i = 1; i <= N; i++) {
        float t = -1.0f + 2.0f * (float)i / (float)N;
        float q = 1.0f - t * t;
        float w = r * ee_sqrt(q > 0.0f ? q : 0.0f);
        float y = cy + r * t;
        hud_quad(cx + kl * pw, prev_y, cx + kl * w, y, cx + kr * pw, prev_y, cx + kr * w, y, c, c);
        prev_y = y; pw = w;
    }
}

/* thick line (x0,y0)-(x1,y1), width w */
static void hud_line(float x0, float y0, float x1, float y1, float w, u32 c) {
    float dx = x1 - x0, dy = y1 - y0, l = ee_sqrt(dx * dx + dy * dy);
    if (!(l > 0.01f)) return;
    float nx = -dy / l * 0.5f * w, ny = dx / l * 0.5f * w;
    float ex = dx / l * 0.5f * w, ey = dy / l * 0.5f * w;      /* square caps */
    x0 -= ex; y0 -= ey; x1 += ex; y1 += ey;
    hud_quad(x0 + nx, y0 + ny, x0 - nx, y0 - ny, x1 + nx, y1 + ny, x1 - nx, y1 - ny, c, c);
}
/* N E S W as strokes on a 10 x 14 box */
static const signed char GLYPH[4][6][4] = {
    { {0, 0, 0, 14}, {0, 0, 10, 14}, {10, 0, 10, 14}, {-1}, {-1}, {-1} },                                  /* N */
    { {0, 0, 0, 14}, {0, 0, 10, 0}, {0, 7, 8, 7}, {0, 14, 10, 14}, {-1}, {-1} },                            /* E */
    { {10, 0, 0, 0}, {0, 0, 0, 7}, {0, 7, 10, 7}, {10, 7, 10, 14}, {10, 14, 0, 14}, {-1} },                 /* S */
    { {0, 0, 2, 14}, {2, 14, 5, 5}, {5, 5, 8, 14}, {8, 14, 10, 0}, {-1}, {-1} },                            /* W */
};
static void hud_letter(u32 g, float x, float y, float sc) {
    for (int pass = 0; pass < 3; pass++) {
        float w = pass == 0 ? 6.0f : (pass == 1 ? 4.0f : 2.2f);
        u32 c = pass == 0 ? 0x302080FFu : (pass == 1 ? 0x605AB4FFu : 0xFFB4E6FFu);
        for (int k = 0; k < 6; k++) {
            const signed char *q = GLYPH[g & 3u][k];
            if (q[0] < 0) break;
            hud_line(x + sc * q[0], y + sc * q[1], x + sc * q[2], y + sc * q[3], w * sc * 0.8f, c);
        }
    }
}

static const float KCOS[9] = { 1.0f, 0.9239f, 0.7071f, 0.3827f, 0.0f, -0.3827f, -0.7071f, -0.9239f, -1.0f };

#define EC_VBUF HUD_VBUF
#include "eclipse.h"

static void hud_moon(float cx, float cy, float r, u32 p) {
    p &= 15u;
    if (ABYSS_ON == 1u) { ec_moon(cx, cy, r, p); return; }     /* Abyss of Time: lunar eclipse (eclipse.h) */
    u32 dark = 0xFF16301Cu, lit = 0xFFB4FF96u;
    if (p == 8u) {                                 /* BRIGHT MOON: green glow, pulsing gently */
        u32 t = RD32(FRAME_CTR) % 90u;
        float pulse = t < 45u ? (float)t / 45.0f : (float)(90u - t) / 45.0f;
        for (int g = 4; g >= 1; g--) {
            u32 a = (u32)f2i((10.0f + 10.0f * pulse) * (float)(5 - g));
            hud_disc(cx, cy, r * (1.0f + 0.22f * (float)g), -1.0f, 1.0f, (a << 24) | 0x00A0FF80u);
        }
        hud_disc(cx, cy, r, -1.0f, 1.0f, 0xFFD2FFB4u);
        return;
    }
    if (p == 0u) {                                 /* DIM MOON: barely there, faint rim */
        hud_disc(cx, cy, r, -1.0f, 1.0f, 0x7040704Au);
        hud_disc(cx, cy, r * 0.9f, -1.0f, 1.0f, 0xFF0C1A10u);
        return;
    }
    hud_disc(cx, cy, r, -1.0f, 1.0f, dark);
    if (p < 8u) hud_disc(cx, cy, r, KCOS[p], 1.0f, lit);            /* waxing: lit on the right */
    else hud_disc(cx, cy, r, -1.0f, -KCOS[16u - p], lit);           /* waning: lit on the left */
}

static int name_is(u32 n, const char *name) {
    for (int k = 0; k < 16; k++) {
        char c = *(volatile char *)(n + k);
        if (c != name[k]) return 0;
        if (!c) return 1;
    }
    return 1;
}

/* Only records found in the LIVE task list. 2026-11-21: the old cache shortcut (cached record still carries the name)
   returned a freed "y_smap mask draw" record (a freed record keeps its name); hud_minimap then wrote the minimap base
   (448.0, 52.0) at its old data +0x14/+0x18 every frame. RW had reused that block for an Arqa chest glow's mesh header
   (numIndices = 0x43E00000, material = 0x42500000): fps 30 -> 15 whenever the chest was in view (slots 4/5, 18F).
   The cache argument is kept for the call sites but only used as a hint (the walk is short). */
static u32 find_task(const char *name, u32 cache) {
    (void)cache;
    u32 n = RD32(TASK_ROOT_PTR);
    for (u32 j = 0; ptr_ok(n) && j < 512; j++, n = RD32(n + 0x40))
        if (name_is(n, name)) return n;
    return 0;
}

static void hud_minimap(void) {
    Hud *h = HUD;
    if (!(h->bx > 0.0f)) return;
    float bx = h->bx, by = h->by;
    h->smap_node = find_task("y_smap draw proc", h->smap_node);
    u32 n = h->smap_node;
    if (!n) return;
    u32 d = RD32(n + 0x3C);
    if (!ptr_ok(d)) return;
    WRF(d + 0x85C, bx); WRF(d + 0x860, by);
    u32 spr = RD32(SMAP_SPR);
    static const float OX[4] = { -25.0f, 63.0f, -25.0f, 63.0f }, OY[4] = { -24.0f, -24.0f, 62.0f, 62.0f };
    for (u32 i = 0; i < 4u; i++) {
        u32 o = RD32(d + 0x4C + 4u * i);
        if (ptr_ok(o) && RD32(o + 8) == spr && RD32(o + 0xC) == i) { WRF(o + 0x10, bx + OX[i]); WRF(o + 0x14, by + OY[i]); }
    }
    h->mask_node = find_task("y_smap mask draw", h->mask_node);
    if (h->mask_node) {
        u32 md = RD32(h->mask_node + 0x3C);
        if (ptr_ok(md)) { WRF(md + 0x14, bx); WRF(md + 0x18, by); }
    }
    WRF(0x007CC2A0u, bx); WRF(0x007CC2A4u, by);
    WRF(0x007CC2B0u, bx); WRF(0x007CC2B4u, by);
    WRF(0x007CC2B8u, bx); WRF(0x007CC2BCu, by);
}

/* Square talk menu (talk_menu): the moon panel's look, centred. Dark slanted plate, light header "TALK TO", one bar
   per ally (navy text: the game font has one colour); the cursor bar is brighter, slid right, with a pulsing glow and a
   navy pointer; a KO'd ally is a grey bar with faded text and "KO". Animation (user 2026-12-07): the panel scales up
   from its centre (TM_OPEN_F), then each name bar slides in from the right while fading in (TM_ROW_D / TM_ROW_F,
   staggered); closing shrinks it back to the centre (TM_CLOSE_F). Text cannot scale: it fades with the panel. */
static float tm_ease(u32 dt, u32 n) {          /* 0..1, ease-out (quadratic) */
    if (dt >= n) return 1.0f;
    float u = 1.0f - (float)dt / (float)n;
    return 1.0f - u * u;
}
static u32 tm_ca(u32 c, float a) {             /* colour with its alpha scaled by a (0..1) */
    return ((u32)f2i((float)(c >> 24) * a) << 24) | (c & 0x00FFFFFFu);
}
/* T = {scale, centre x, centre y} */
static void tm_quad(const float *T, float x0, float y0, float x1, float y1, float x2, float y2, float x3, float y3,
                    u32 c0, u32 c1) {
    float k = T[0], cx = T[1], cy = T[2];
    hud_quad(cx + (x0 - cx) * k, cy + (y0 - cy) * k, cx + (x1 - cx) * k, cy + (y1 - cy) * k,
             cx + (x2 - cx) * k, cy + (y2 - cy) * k, cx + (x3 - cx) * k, cy + (y3 - cy) * k, c0, c1);
}
static void hud_talkmenu(void) {
    TalkMenu *t = TM;
    if (t->magic != TM_MAGIC || (t->open != 1u && t->open != 2u) || !t->n || t->n > 3u) return;
    u32 now = RD32(FRAME_CTR), dt = now - t->t0;
    float sc = tm_ease(dt, TM_OPEN_F), fa = 1.0f;   /* panel scale, global fade (closing) */
    if (t->open == 2u) {
        u32 dc = now - t->c0;
        if (dc >= TM_CLOSE_F) return;
        float e = tm_ease(dc, TM_CLOSE_F);
        sc *= 1.0f - e; fa = 1.0f - e;
    } else t->draws++;
    if (!(sc > 0.02f)) return;
    static const u32 STATES[6] = { 1u, 6u, 8u, 10u, 11u, 12u };
    u32 save[6];
    for (int i = 0; i < 6; i++) ((void (*)(u32, u32 *))RD32(RWG + 0x24))(STATES[i], &save[i]);
    void (*rs)(u32, u32) = (void (*)(u32, u32))RD32(RWG + 0x20);
    rs(1u, 0u); rs(6u, 0u); rs(8u, 0u); rs(10u, 5u); rs(11u, 6u); rs(12u, 1u);
    const float W = 212.0f, X = 320.0f - W * 0.5f, Y = 136.0f, RH = 28.0f, GAP = 6.0f, SL = 12.0f, SLIDE = 72.0f;
    float H = 46.0f + (float)t->n * (RH + GAP) + 4.0f;
    const float T[3] = { sc, X + (W + SL) * 0.5f, Y + H * 0.5f };
    u32 f = now % 60u;
    float pulse = f < 30u ? (float)f / 30.0f : (float)(60u - f) / 30.0f;
    float ra[3];                                /* per row: slide-in progress (0..1) */
    for (u32 k = 0; k < t->n; k++) {
        u32 d0 = TM_ROW_D + TM_ROW_D * k;
        ra[k] = dt < d0 ? 0.0f : tm_ease(dt - d0, TM_ROW_F);
    }
    tm_quad(T, X, Y, X, Y + H, X + W + SL, Y, X + W, Y + H, tm_ca(0xE8102050u, fa), tm_ca(0xE8204A9Cu, fa));   /* plate */
    tm_quad(T, X + 4.0f, Y + 4.0f, X + 4.0f, Y + 34.0f, X + W + SL - 4.0f, Y + 4.0f, X + W + SL - 6.5f, Y + 34.0f,
            tm_ca(0xF03C78DCu, fa), tm_ca(0xF06AAAF5u, fa));                                          /* header */
    for (u32 k = 0; k < t->n; k++) {
        float a = ra[k] * fa;
        if (!(a > 0.01f)) continue;
        float ry = Y + 44.0f + (float)k * (RH + GAP), dx = SLIDE * (1.0f - ra[k]);
        float x0 = X + 12.0f + dx, x1 = X + W - 2.0f - (ry - Y) * SL / H + dx;
        if (!t->ok[k]) {
            tm_quad(T, x0, ry, x0, ry + RH, x1, ry, x1 - 4.0f, ry + RH, tm_ca(0x90505A68u, a), tm_ca(0x90707C8Cu, a));
            continue;
        }
        if (k == t->cur) {
            x0 += 8.0f; x1 += 8.0f;
            u32 gc = 0x00B4E6FFu | ((u32)f2i(40.0f + 50.0f * pulse) << 24);
            tm_quad(T, x0 - 4.0f, ry - 4.0f, x0 - 4.0f, ry + RH + 4.0f, x1 + 4.0f, ry - 4.0f, x1, ry + RH + 4.0f,
                    tm_ca(gc, a), tm_ca(gc, a));                                                    /* glow */
            tm_quad(T, x0, ry, x0, ry + RH, x1, ry, x1 - 4.0f, ry + RH, tm_ca(0xF8A0D2FFu, a), tm_ca(0xF8E6F6FFu, a));
            float px = x0 + 7.0f, py = ry + RH * 0.5f;                                            /* pointer */
            tm_quad(T, px, py - 7.0f, px, py + 7.0f, px + 9.0f, py, px + 9.0f, py, tm_ca(0xFF102050u, a),
                    tm_ca(0xFF102050u, a));
        } else tm_quad(T, x0, ry, x0, ry + RH, x1, ry, x1 - 4.0f, ry + RH, tm_ca(0xD83C78DCu, a), tm_ca(0xD86AAAF5u, a));
    }
    for (int i = 0; i < 6; i++) rs(STATES[i], save[i]);
    /* text: no scaling, so it fades in over the last third of the scale-up and rides the bars' slide */
    float ta = sc < 0.67f ? 0.0f : (sc - 0.67f) / 0.33f;
    u32 ha = (u32)f2i(255.0f * ta * fa);
    if (ha >= 8u) hud_text_a(f2i(X + W * 0.5f + 4.0f), f2i(Y + 6.0f), 4u, 8u, "TALK TO", ha);
    for (u32 k = 0; k < t->n; k++) {
        float ry = Y + 44.0f + (float)k * (RH + GAP), dx = SLIDE * (1.0f - ra[k]);
        float tx = X + 34.0f + dx + (k == t->cur && t->ok[k] ? 8.0f : 0.0f);
        u32 a = (u32)f2i((t->ok[k] ? 255.0f : 112.0f) * ra[k] * ta * fa);
        if (a < 8u) continue;
        hud_text_a(f2i(tx), f2i(ry + 3.0f), 4u, 0u, talk_name(t->id[k]), a);
        if (!t->ok[k]) hud_text_a(f2i(X + W - 24.0f + dx), f2i(ry + 3.0f), 4u, 2u, "KO", a);
    }
}

static void hud_draw(void) {
    Hud *h = HUD;
    if (!ptr_ok(RD32(RWG)) || !ptr_ok(RD32(RWG + 0x30))) return;
    static const u32 STATES[6] = { 1u, 6u, 8u, 10u, 11u, 12u };   /* raster, ztest, zwrite, src, dst, valpha */
    u32 save[6];
    for (int i = 0; i < 6; i++) ((void (*)(u32, u32 *))RD32(RWG + 0x24))(STATES[i], &save[i]);
    void (*rs)(u32, u32) = (void (*)(u32, u32))RD32(RWG + 0x20);
    rs(1u, 0u); rs(6u, 0u); rs(8u, 0u); rs(10u, 5u); rs(11u, 6u); rs(12u, 1u);

    u32 p = (MOON_STEPS / 16u) & 15u;
    h->phase_dbg = (s32)p;
    /* moon panel (example1.jpg, scaled from 960 to 640 wide): dark block with the moon, blue slanted plate */
    /* 2026-11-13 user: bigger label / DIR text (the font has two usable sizes: 0..4 large, 5 small), so the
       plate holds two lines (label, MOON) and the DIR bar is thicker */
    float X = 30.0f, Y = 22.0f, PH = 64.0f;
    hud_quad(X, Y, X, Y + PH, X + 190.0f, Y, X + 178.0f, Y + PH, 0xE0102050u, 0xE0204A9Cu);       /* plate */
    hud_quad(X + 64.0f, Y + 2.0f, X + 64.0f, Y + PH - 2.0f, X + 188.0f, Y + 2.0f, X + 177.0f, Y + PH - 2.0f,
             0xF03C78DCu, 0xF06AAAF5u);                                                            /* light part */
    hud_moon(X + 32.0f, Y + PH * 0.5f, 22.0f, p);
    hud_quad(X + 2.0f, Y + PH + 6.0f, X + 2.0f, Y + PH + 30.0f, X + 160.0f, Y + PH + 6.0f, X + 154.0f, Y + PH + 30.0f,
             0xE03C78DCu, 0xE06AAAF5u);                                                            /* DIR bar */

    if (h->bx > 0.0f) {                            /* compass letters around the moved minimap octagon */
        float cx = h->bx + 63.0f, cy = h->by + 62.0f;
        hud_letter(0, cx - 5.0f, h->by - 44.0f, 1.0f);
        hud_letter(2, cx - 5.0f, h->by + 154.0f, 1.0f);
        hud_letter(3, h->bx - 46.0f, cy - 7.0f, 1.0f);
        hud_letter(1, h->bx + 160.0f, cy - 7.0f, 1.0f);
    }
    for (int i = 0; i < 6; i++) rs(STATES[i], save[i]);

    u32 big = h->t0v ? h->t0v : 1u, lsz = h->fontv ? h->fontv : 4u, dsz = h->tsize ? (u32)h->tsize : 4u;
    float mx = X + 126.0f;                          /* centre of the light plate */
    {                                               /* label line (n/8, BRIGHT, DIM), MOON below (example1.jpg) */
        char num[8];
        const char *lab = num, *low = "MOON";
        int ab = ABYSS_ON == 1u;                    /* Abyss: FULL MOON / TOTAL ECLIPSE (eclipse.h) */
        if (p == 8u) lab = ab ? "FULL" : "BRIGHT";
        else if (p == 0u) { lab = ab ? "TOTAL" : "DIM"; if (ab) low = "ECLIPSE"; }
        else {                                      /* Tartarus: lit part; Abyss: covered part, "n/8 ECLIPSE" */
            u32 lit = p < 8u ? p : 16u - p;
            num[0] = (char)('0' + (ab ? 8u - lit : lit)); num[1] = '/'; num[2] = '8'; num[3] = 0;
            if (ab) low = "ECLIPSE";
        }
        if (p == 8u || p == 0u) hud_text(f2i(mx), f2i(Y + 3.0f + h->tscale), lsz, 8u, lab);
        else hud_text(f2i(X + 176.0f), f2i(Y + 3.0f + h->tscale), lsz, 2u, lab);
        hud_text(f2i(mx), f2i(Y + 28.0f + h->tbig), big, 8u, low);
    }
    static const char *const DN[4] = { "DIR: NORTH", "DIR: EAST", "DIR: SOUTH", "DIR: WEST" };
    u32 gd = (u32)GR->dir & 3u;
    u32 dm = h->dirmap ? h->dirmap : 0xC6u;        /* +z S (2), +x E (1), -z N (0), -x W (3): user-verified */
    hud_text(f2i(X + 12.0f), f2i(Y + PH + 8.0f), dsz, 0u, DN[(dm >> (2u * gd)) & 3u]);
    hud_talkmenu();
    h->draws++;
}

/* New floor (2026-11-14, user: "let the load screen occupy the screen until the grid is loaded"): while the
   loaded map is not the grid's map, the screen stays black (from the game's own fade, through the fade-in, until
   the keeper's upload); then the cover fades out in ~12 frames. Same map (battle return, state load of a known
   floor) = grid already matching = no cover. Gives up after COVER_MAX frames (keeper not running). */
#define COVER_MAX 600u
static void hud_cover(void) {
    Grid *g = GR;
    if (g->magic == GMAGIC && map_sig() != g->sig) {
        if (g->cov < COVER_MAX) { g->cov++; g->cova = 255u; }
        else g->cova = 0u;
    } else {
        g->cov = 0;
        g->cova = g->cova > 21u ? g->cova - 21u : 0u;
    }
    if (!g->cova || g->cova > 255u) return;
    if (!ptr_ok(RD32(RWG)) || !ptr_ok(RD32(RWG + 0x30))) return;
    static const u32 STATES[6] = { 1u, 6u, 8u, 10u, 11u, 12u };
    u32 save[6];
    for (int i = 0; i < 6; i++) ((void (*)(u32, u32 *))RD32(RWG + 0x24))(STATES[i], &save[i]);
    void (*rs)(u32, u32) = (void (*)(u32, u32))RD32(RWG + 0x20);
    rs(1u, 0u); rs(6u, 0u); rs(8u, 0u); rs(10u, 5u); rs(11u, 6u); rs(12u, 1u);
    u32 c = g->cova << 24;
    hud_quad(-16.0f, -16.0f, -16.0f, 500.0f, 660.0f, -16.0f, 660.0f, 500.0f, c, c);
    for (int i = 0; i < 6; i++) rs(STATES[i], save[i]);
}

/* Death moon icon for the final Nyx battle (2026-12-05, fpcam/deathmoon.h): drawn after "etc Draw" too. The
   "2D Draw Pre End" pass (pturn's) sits under that battle's afterimage effect: a ghost copy trailed it. pturn_tick
   hooks "etc Draw" -> fp_hud while that battle runs; tasks_restore gives it back when the battle gate drops. */
#define DM_VBUF HUD_VBUF
#define DM_ST   (HUD_ADDR + 0x24u)       /* Hud.pad[0..1]: {first frame, battle} */
#include "deathmoon.h"

__attribute__((used)) u32 c_hud(u32 rec) {
    u32 r = ((u32 (*)(u32))ETC_DRAW_PROC)(rec);
    dm_draw();
    if (HUD->magic == HUD_MAGIC && cfg.enable && player_model()) {
        hud_minimap();
        /* ally talks and the menus they open (status/equipment, healing) run as a field script
           ("party_yukari" ...): the moon panel / DIR / compass drew over them (slot 1, 2026-11-16) */
        /* the "block number" screen after a dead end (task "y_StratumParts_p", 16F -> Arqa 17F, 2026-11-19):
           the hero exists about 1 s into it and the panel drew over it. No cache: a freed record keeps its name. */
        if (!script_blocking() && !find_task("y_StratumParts_p", 0)) hud_draw();
        hud_cover();
    }
    return r;
}

static void hook_hud(void) {
    Hud *h = HUD;
    if (h->magic != HUD_MAGIC) return;
    h->etc_node = find_task("etc Draw", h->etc_node);
    if (h->etc_node && RD32(h->etc_node + 0x34) == ETC_DRAW_PROC) RD32(h->etc_node + 0x34) = (u32)&fp_hud;
    h->day_node = find_task("H_DayPartsDraw", h->day_node);
    if (h->day_node && RD32(h->day_node + 0x34) == DAYPARTS_PROC) RD32(h->day_node + 0x34) = (u32)&fp_noop;
    /* The Answer's day panel (2026-12-06, Abyss of Time): own task, same treatment */
    u32 gd = find_task("GojituDayPartsDraw", 0);
    if (gd && RD32(gd + 0x34) == GOJITU_DAY_PROC) RD32(gd + 0x34) = (u32)&fp_noop;
}

/* ---- EE install / uninstall (release step 2, 2026-11-18; was fpcam.py install/uninstall) ----------------------
 * The field camera is *(gp - 0x4C30) = 0x007CE0C0 (0x00198590: lw v0,-0x4C30(gp)). Install hooks its
 * begin/endUpdate (perspective only, as fpcam.py find_camera) and keeps the game's own callbacks in cfg (only game
 * code is accepted: an old build's address or garbage falls back to 0x0049AC90 / 0x004A9BE0). Hero, sword and
 * trails are hidden by fp_begin itself. Uninstall (leaving a floor): pending camera save back, callbacks back,
 * minimap home (fpcam.py minimap_home). Hidden atomics need nothing: fp_norender passes through (nr_pass). */
#define FIELD_CAM_PTR   0x007CE0C0u
#define CAM_BEGIN_GAME  0x0049AC90u
#define CAM_END_GAME    0x004A9BE0u
#define SMAP_GLOBALS    0x007CC2A0u     /* + 0x10, + 0x18: minimap creation base (x, y) */

static int game_code(u32 p) { return p >= 0x00100000u && p < 0x00600000u && !(p & 3); }
static int in_module(u32 p) { return p >= MOD_LO && p < MOD_HI; }

static void ee_install(void) {
    Hud *h = HUD;
    if (h->magic != HUD_MAGIC) {                     /* fpcam.py hud_init: zeroed block + minimap base */
        for (u32 k = 0; k < 0xA0u; k += 4) WR32(HUD_ADDR + k, 0);
        h->bx = 448.0f; h->by = 52.0f;
        h->magic = HUD_MAGIC;
    }
    u32 cam = RD32(FIELD_CAM_PTR);
    if (!ptr_ok(cam) || (RD32(cam) & 0xFFu) != 4u || !ptr_ok(RD32(cam + 4))) return;
    if (!game_code(cfg.orig_begin)) cfg.orig_begin = CAM_BEGIN_GAME;    /* cfg rewritten while hooked */
    if (!game_code(cfg.orig_end)) cfg.orig_end = CAM_END_GAME;
    if (RD32(cam + 0x18) == (u32)&fp_begin) { cfg.hook_cam = cam; return; }
    if (RD32(cam + 0x14) != 1u) return;              /* perspective cameras only */
    u32 b = RD32(cam + 0x18), e = RD32(cam + 0x1C);
    cfg.orig_begin = game_code(b) ? b : CAM_BEGIN_GAME;
    cfg.orig_end = game_code(e) ? e : CAM_END_GAME;
    cfg.hook_cam = cam;
    WR32(cam + 0x1C, (u32)&fp_end);
    WR32(cam + 0x18, (u32)&fp_begin);
}

static void cam_unhook(u32 cam) {
    if (!ptr_ok(cam) || (RD32(cam) & 0xFFu) != 4u) return;
    if (in_module(RD32(cam + 0x18))) WR32(cam + 0x18, game_code(cfg.orig_begin) ? cfg.orig_begin : CAM_BEGIN_GAME);
    if (in_module(RD32(cam + 0x1C))) WR32(cam + 0x1C, game_code(cfg.orig_end) ? cfg.orig_end : CAM_END_GAME);
}

static void minimap_home(void) {
    static const float ox[4] = { -25.0f, 63.0f, -25.0f, 63.0f }, oy[4] = { -24.0f, -24.0f, 62.0f, 62.0f };
    const float bx = 32.0f, by = 251.0f;
    for (u32 k = 0; k < 3; k++) {
        u32 a = SMAP_GLOBALS + (k == 0 ? 0u : k == 1 ? 0x10u : 0x18u);
        WRF(a, bx); WRF(a + 4, by);
    }
    u32 spr = RD32(SMAP_SPR);
    u32 n = RD32(TASK_ROOT_PTR);
    for (u32 j = 0; ptr_ok(n) && j < 512; j++, n = RD32(n + 0x40)) {
        u32 d = RD32(n + 0x3C);
        if (!ptr_ok(d)) continue;
        if (name_is(n, "y_smap draw proc")) {
            WRF(d + 0x85C, bx); WRF(d + 0x860, by);
            for (u32 i = 0; i < 4; i++) {
                u32 o = RD32(d + 0x4C + 4 * i);
                if (ptr_ok(o) && RD32(o + 8) == spr && RD32(o + 0xC) == i) {
                    WRF(o + 0x10, bx + ox[i]); WRF(o + 0x14, by + oy[i]);
                }
            }
        } else if (name_is(n, "y_smap mask draw")) {
            WRF(d + 0x14, bx); WRF(d + 0x18, by);
        }
    }
}

static void ee_uninstall(void) {
    cam_restore();                                   /* a pending first-person override back (normally none) */
    cam_unhook(cfg.hook_cam);
    u32 cur = RD32(FIELD_CAM_PTR);
    if (cur != cfg.hook_cam) cam_unhook(cur);
    cfg.hook_cam = 0;
    minimap_home();
}

/* ---- Press Turn per-frame data (release step 3, 2026-11-18; was tools/pturn.py keep) ---------------------------
 * Pt block of the pturn module (pturn.c Pt, 0x01F34000; offsets fixed there): every pad read, when pturn's state is
 * live (magic). TFLOOR (+0x3F0) = a Tartarus floor 21-26 that is not a block dead end, any time of day (pt_day's
 * field-0 case); enable (+4) = not 4/20; in the field (hero 0x400): moon (+0x1D8) = 0x100 | phase while first person
 * runs (gate + HUD), else 0; DIM MOON ailment list (+0x1DC n, +0x1E0 bits); battle (+8) = 0 (a new battle can reuse
 * the last battle object's address). The HUD task "2D Draw Pre End" (0x00198B10) -> pt_draw, whose address pturn's
 * build publishes at Pt +0x3F8 (keeper / pnach): fpcam cannot know pturn's symbols. */
#define PT_BASE        0x01F34000u
#define PT_MAGIC       0x31545450u      /* 'PTT1' */
#define PT_DRAW_FN     (PT_BASE + 0x3F8u)
#define DRAW_PRE_END   0x00198B10u

static void wr_if(u32 a, u32 v) { if (RD32(a) != v) WR32(a, v); }

/* ---- band heal (2026-11-27) ------------------------------------------------------------------------------------
 * Anime cutscenes (task "H_SfdPlay", h_sfdply.c, CRI Sofdec sfd/P3CT*.sfd) take their frame buffers from the newlib
 * heap and can reach ~0x01F3CB40 (6/8: 4 buffers, 640x368 RGBA, table 0x009ACB18). That overwrote cfg, the grid
 * band, gridb's state and Pt: patch=0 boot data the pnach never writes again (code is patch=1 and came back).
 * Garbage inj_frames/inj_mask held six buttons forever ("stuck controller"), bad Pt = Press Turn off until reboot.
 * tools/release.py writes a checksummed copy of both boot blocks at SHADOW (patch=1: every vsync). Once no movie task
 * runs, a bad cfg / Pt is rebuilt like a boot: its band zeroed, the defaults copied. Overwrites come from below, so
 * the first words (cfg.enable, Pt magic) are always hit; the other cfg checks are cheap extra sanity. */
#define SHADOW       0x01F3FC00u        /* top of pturn's band: {magic, n cfg words, n Pt words, sum, cfg.., Pt..} */
#define SH_MAGIC     0x31444853u        /* 'SHD1' */
#define HEAL_LOG     0x01F13F00u        /* cfg page tail (unused): {magic, heals, last mask (1 cfg, 2 Pt), day} */
#define HL_MAGIC     0x314C4548u        /* 'HEL1' */
static int cfg_sane(void) {
    return cfg.enable <= 1u && cfg.gate_ee <= 1u && cfg.gb_on <= 1u && cfg.bd_ee <= 1u && cfg.hand_pct <= 100u && cfg.red_pct <= 100u &&
           cfg.inj_frames <= 100000u;
}
static int band_ok(void) {
    int cb = !cfg_sane(), pb = RD32(PT_BASE) != PT_MAGIC;
    if (!cb && !pb) return 1;
    volatile u32 *s = (volatile u32 *)SHADOW;
    u32 nc = s[1], np = s[2];
    if (s[0] != SH_MAGIC || nc != sizeof(Cfg) / 4u || np > 0x100u) return !cb;   /* keeper / dev build: no shadow */
    if (!np) pb = 0;                                                 /* --no-pturn pnach: Pt is pturn.py's */
    if (!cb && !pb) return 1;
    if (movie_on()) return !cb;                                      /* still decoding into the band: wait */
    u32 sum = SH_MAGIC ^ nc ^ np;
    for (u32 k = 0; k < nc + np; k++) sum = ((sum << 1) | (sum >> 31)) + s[4 + k];
    if (sum != s[3]) return !cb;                                     /* shadow itself hit; the pnach rewrites it */
    u32 mask = 0;
    if (cb) {
        for (u32 a = 0x01F14000u; a < PT_BASE; a += 4) WR32(a, 0);  /* grid, scratch, heights, gridb state */
        volatile u32 *c = (volatile u32 *)&cfg;
        for (u32 k = 0; k < nc; k++) c[k] = s[4 + k];
        mask |= 1u;
    }
    if (pb) {
        for (u32 a = PT_BASE; a < PT_BASE + 0x1000u; a += 4) WR32(a, 0);   /* Pt + its blocks (own magics) */
        for (u32 k = 1; k < np; k++) WR32(PT_BASE + 4 * k, s[4 + nc + k]);
        WR32(PT_BASE, s[4 + nc]);                                    /* magic last */
        mask |= 2u;
    }
    volatile u32 *h = (volatile u32 *)HEAL_LOG;
    if (h[0] != HL_MAGIC || h[1] > 0xFFFFu) { h[0] = HL_MAGIC; h[1] = 0; }
    h[1]++; h[2] = mask; h[3] = RD16(DAY_ADDR);
    return 1;
}

static void pturn_tick(u32 maj, u32 min, u32 day, u32 st) {
    if (RD32(PT_BASE) != PT_MAGIC) return;
    wr_if(PT_BASE + 0x3F0u, (((maj >= 21u && maj <= 27u) || abyss_maj(maj)) && min < 50u) ? 1u : 0u);
    wr_if(PT_BASE + 0x04u, day != 15u ? 1u : 0u);
    if (player_model()) {
        u32 moon = 0;
        if ((st & 1u) && HUD->magic == HUD_MAGIC) moon = 0x100u | ((MOON_STEPS / 16u) & 15u);
        wr_if(PT_BASE + 0x1D8u, moon);
        wr_if(PT_BASE + 0x1DCu, 8u);
        for (u32 k = 0; k < 8; k++) wr_if(PT_BASE + 0x1E0u + 4 * k, 1u << k);
        wr_if(PT_BASE + 0x08u, 0u);
    }
    u32 fn = RD32(PT_DRAW_FN);
    if (fn >= 0x01F35000u && fn < 0x01F40000u && !(fn & 3) && RD32(fn)) {
        u32 n = find_task("2D Draw Pre End", 0);
        if (n && RD32(n + 0x34) == DRAW_PRE_END) WR32(n + 0x34, fn);
    }
    if (dm_active()) {                                   /* final Nyx: Death moon icon (deathmoon.h) */
        u32 n = find_task("etc Draw", 0);
        if (n && RD32(n + 0x34) == ETC_DRAW_PROC) WR32(n + 0x34, (u32)&fp_hud);
    }
}

/* ---- bdrop on the EE (release step 4, 2026-11-18; was tools/bdrop.py keep): every pad read, the backdrop
 * module's mailbox (CTL + 0xC00: want, stage, floor) and its task hook ("3D Draw Begin" -> bd_opac at the module
 * base). want = Tartarus floor in first person (gate), stage known for the block, field player, not a guardian
 * floor (user 2026-11-13: plain dark sky there). bdrop.c does the loads, appends, look and props itself. */
#define BD_BASE      0x01F40000u
#define BD_ENTRY_W0  0x27BDFF60u            /* bd_opac stub: addiu sp, sp, -0xA0 */
#define BD_MBOX      (0x01F44000u + 0xC00u)
#define BD_MB_MAGIC  0x31584D42u
#define DRAW_BEGIN_FN 0x00199520u
static const unsigned char GUARD[] = { 5, 10, 14, 25, 36, 47, 59, 72, 85, 98, 110, 122, 135, 146, 160, 171, 180,
                                       190, 201, 211, 220, 228, 236, 244, 252 };
/* Never keep bdrop's boot pack request while the backdrop is not wanted (unhooked: bdrop cannot release it).
 * The game's file requests are SHARED by name (0x00100D80: same name = refcount +1, the first caller's flags
 * kept): an Arqa battle requests field/pack/f222_001.fpc with flags 1, got bdrop's flag-0 record that was
 * already loaded, and its arena map never filled (no arena drawn, 25F guardian fight 0x1D0, 2026-11-22).
 * mbox +0x10 boot (1 = requested, 2 = loaded, request still held), +0x14 req. Record name +0x158, refs +0x35A. */
#define BD_FILE_RELEASE 0x00100EC0u
static int bd_req_ours(u32 r) {
    if (!ptr_ok(r) || *(volatile short *)(r + 0x35Au) <= 0) return 0;
    volatile const char *s = (volatile const char *)(r + 0x158u);
    const char *a = "VOL:F2xx_001.FPC";                  /* xx = 22 (Arqa) or 51 (Thebel) */
    for (u32 i = 0; i < 17u; i++) if (a[i] != 'x' && s[i] != a[i]) return 0;
    return (s[6] == '2' && s[7] == '2') || (s[6] == '5' && s[7] == '1');
}
static void bd_drop_req(volatile u32 *mb) {
    u32 boot = mb[0x10 / 4], r = mb[0x14 / 4];
    if (boot != 1u && boot != 2u) return;
    if (r && bd_req_ours(r)) ((void (*)(u32))BD_FILE_RELEASE)(r);
    mb[0x14 / 4] = 0;
    if (boot == 1u) mb[0x10 / 4] = 0;     /* boot 2 stays: bdrop clears its pack offsets, its own release sees req 0 */
}
/* ---- backdrop part animation (moved from bdrop.c 2026-11-24: bdrop's 16 KB were full) ---------------------------
 * The battle animates some frames of the stage model (recorded live; STAGES.md F223 / F224). bdrop writes the loaded
 * stage to SPIN_REQ (CTL + 0xCF4) once a block's whole set is loaded and clears SPIN_REQ / SPIN_N / SPIN_STAGE when it
 * unloads; fpcam finds the frames (once per set) and animates them every frame (pad read, before the draw).
 * Each def: the frame's file position (match within 2 units; frames that share one all animate) and a mode:
 *   0 spin: rows = base x R(parent-space axis, game frame counter 0x007B2638 x milli-deg), position kept;
 *   1 spin, but each def takes ONE frame (the two Yabbashah tube halves share a position and turn differently);
 *   2/3 swing path A/B (Yabbashah stair coils): heading 0 -> -360 deg -> 0 at 2 deg/frame (12 s), rows = R_z(h) in
 *     the model's form, position = degree-6 polynomial of s = -h / 360 fitted to the battle. The file pose is s = 1;
 *   4 bob: file matrix, position y + az - ay x cos(2 pi t / P), P = mdeg or 360, az = centre offset (Tziah pole group parent, battle on 115F 2026-11-24:
 *     local y -100..+100 every 12 s about the file's 0, max error 6; recording in the respective notes file);
 *   5 UV scroll: every material of the stage's clumps with a MatFX UV transform (MatFX data = material +0x1C, type 5
 *     at +0x20, base matrix pointer at +0): the slot holds the UV matrix (material +0x20, the UV-anim plugin's own);
 *     U (+0x30) = ax x (t mod mdeg) / mdeg, V (+0x34) = ay x the same (texture widths per mdeg frames; Harabah
 *     BG01: V 1 / 160 frames, recorded in a battle 2026-11-24, see the respective notes file). Our copy's MatFX pointer is 0 (the
 *     game's UV-anim system attaches it; it never runs for our copy): bs_find links it. Tziah "effect" sparkles:
 *     battle 115F 2026-11-24, U +1/90 per frame, V 0;
 *   7 triangle bob: as 4, but y moves linearly (low -> high -> low, half a period each way; Monad's floating pieces,
 *     battle 2026-12-11: cosine fit error 47, linear 0);
 *   6 hide: the atomics attached to the matched frame lose rpATOMICRENDER once (bdrop's render skips them; Tziah's
 *     floor disc floor01f sat in front of the corridor floor as a golden band, 2026-11-24). No slot.
 * Slots (frame + base matrix) written with RwFrameTransform (absolute: no drift). */
#define BD_CTL_ADDR 0x01F44000u
#define BS_MAGIC    0x31524442u                  /* bdrop Ctl 'BDR1' */
typedef struct { u32 stage; float x, y, z, ax, ay, az; u32 mdeg, mode; } BsDef;
#define BS_NDEF 29u
static const BsDef BS_DEF[BS_NDEF] = {
    { 241u, 0.0f, 0.0f, 0.0f, -2.0f, -4.0f, 0.0f, 600u, 5u },                  /* Malebolge ring f241_check01: U -2 V -4
                                                                                 / 600 f = half the battle's speed (user
                                                                                 2026-12-06; game: 300 f, measured live) */
    { 242u, 0.0f, 0.0f, 0.0f, -1.0f, 1.0f, 0.0f, 400u, 5u },                   /* Abyss 42 shard ring f242_parts_01: U -1
                                                                                 V +1 / 400 f (game speed, live 2026-12-07) */
    { 223u, 0.0f, 1558.4f, -4985.6f, 0.0f, -1.0f, 0.0f, 1000u, 0u },          /* inner ring (BG02), 1 turn / 12 s */
    { 223u, 3329.1f, 525.3f, -4872.0f, 0.97f, 0.12f, 0.22f, 1200u, 0u },       /* floor02 / parts02c pieces */
    { 223u, -3295.1f, 525.3f, -5280.5f, -0.97f, 0.12f, -0.22f, 1200u, 0u },
    { 223u, 2186.1f, 1112.2f, -6122.0f, -0.97f, -0.12f, 0.22f, 1200u, 0u },
    { 223u, -2201.1f, 1083.6f, -3737.7f, 0.97f, -0.12f, -0.22f, 1200u, 0u },
    { 223u, 0.0f, 621.8f, -4985.6f, 0.0f, 1.0f, 0.0f, 250u, 1u },             /* outer tube halves (BG01) */
    { 223u, 0.0f, 621.8f, -4985.6f, 0.0f, -1.0f, 0.0f, 125u, 1u },
    { 223u, 0.0f, 0.0f, -4985.6f, 0.0f, 0.0f, 0.0f, 0u, 6u },                 /* Abyss 243 (= 223 layout): its frame 6
                                                                                 grow disc (3840 wide) shares the centre
                                                                                 frame's spot: hide; the centre frame has
                                                                                 no atomics and falls through to: */
    { 223u, 0.0f, 0.0f, -4985.6f, 0.0f, 0.0f, 1.0f, 24u, 0u },                /* centre frame (stair set) */
    { 223u, 742.5f, -441.7f, 0.0f, 0.0f, 0.0f, 0.0f, 0u, 2u },                /* stair coils, both groups */
    { 223u, -742.5f, 390.9f, 0.0f, 0.0f, 0.0f, 0.0f, 0u, 3u },
    { 224u, 113.3f, 0.0f, -4207.0f, 0.0f, 100.0f, 0.0f, 0u, 4u },             /* Tziah pole group: bob +-100 */
    { 244u, 113.3f, 0.0f, -4207.0f, 0.0f, 100.0f, 0.0f, 1000u, 4u },          /* Abyss 44 pole group: bob +-100 every
                                                                                 1000 ticks (battle 2026-12-08, max
                                                                                 error 5.5) */
    { 244u, 0.0f, -2.5f, 0.0f, 0.0f, 0.0f, 0.0f, 0u, 6u },                     /* Abyss 44 floor disc: hide */
    { 245u, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 600u, 5u },                    /* Abyss 45 ring shells f245_check01: V +1
                                                                                 / 600 f = half the battle's 300 (as
                                                                                 Malebolge's ring, user 2026-12-06) */
    { 245u, 510.7f, 56.7f, -3002.1f, 0.0f, 250.0f, 250.0f, 300u, 4u },        /* Abyss 45 tile blocks: file y .. +500 / */
    { 245u, 531.4f, 210.3f, 2851.5f, 0.0f, 150.0f, 150.0f, 300u, 4u },        /* +300 every 300 ticks (battle 2026-12-08,
                                                                                 fit err 7 / 4.5) */
    { 224u, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 90u, 5u },                     /* Tziah effect sparkles: U 1 / 90 f */
    { 225u, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 160u, 5u },                    /* Harabah BG01: V 1 / 160 f */
    { 226u, 0.0f, 0.0f, 0.0f, 0.0f, 4.0f, 0.0f, 400u, 5u },                    /* Adamah spiral: V 4 / 400 f (file) */
    { 224u, 0.0f, -2.5f, 0.0f, 0.0f, 0.0f, 0.0f, 0u, 6u },                     /* Tziah floor disc (floor01f): hide */
    { 225u, -252.4f, -330.9f, 1736.2f, 0.0f, 0.0f, 0.0f, 0u, 6u },             /* Harabah glow sheet (grow): hide */
    { 225u, -252.4f, -332.6f, 1753.6f, 0.0f, 0.0f, 0.0f, 0u, 6u },             /* Harabah floor_02: hide (mist) */
    { 223u, 375.7f, 501.7f, -4982.2f, 0.0f, 0.0f, 0.0f, 0u, 6u },             /* Yabbashah red01 glow (27 tris, round
                                                                                 the camera): hide (75F, 2026-11-29) */
    { 227u, 0.0f, 0.0f, 0.0f, -1.0f, 0.0f, 0.0f, 600u, 5u },                   /* Monad ring f227_check01 (M227_004): U -1
                                                                                 / 600 f = half the battle's 300 (live
                                                                                 2026-12-11; as Malebolge / Abyss 45) */
    { 227u, -2909.6f, 56.7f, 175.3f, 0.0f, 250.0f, 250.0f, 300u, 7u },        /* Monad floating pieces (M227_031 f6 / f7):
                                                                                 file y .. +500 / */
    { 227u, 2656.0f, 210.3f, 1165.8f, 0.0f, 150.0f, 150.0f, 300u, 7u } };     /* +300 and back every 300 ticks, linear
                                                                                 (battle 2026-12-11, error 0) */
static const float BS_PATHC[2][2][7] = {                                  /* x, y coefficients, s^6 .. s^0 */
    { { 27216.491f, -81915.585f, 89192.592f, -41680.045f, 7142.598f, 946.210f, -152.420f },
      { 21727.676f, -58309.825f, 52687.019f, -16147.080f, -938.303f, 50.183f, 496.507f } },
    { { -22963.983f, 72598.503f, -83919.675f, 42695.809f, -8755.367f, -524.026f, 127.219f },
      { -24400.744f, 68342.488f, -66455.427f, 24604.722f, -1341.001f, 139.940f, -501.704f } } };
typedef struct { u32 fr, k; float b[12]; } BsSlot;
#define BS_NSLOT    13u
#define BS_SLOT     ((BsSlot *)(BD_CTL_ADDR + 0xD00u))     /* CTL + 0xD00 .. 0xFD8 (catalog at + 0x1000) */
#define BS_N        (*(volatile u32 *)(BD_CTL_ADDR + 0xCF8u))
#define BS_STAGE    (*(volatile u32 *)(BD_CTL_ADDR + 0xCFCu))
#define BS_REQ      (*(volatile u32 *)(BD_CTL_ADDR + 0xCF4u))
#define BS_FRAME_CTR 0x007B2638u
static float bs_abs(float x) { return x < 0.0f ? -x : x; }
static float bs_sin(float x) {                      /* x in [-pi, pi] (bdrop.c sin_t) */
    const float B = 1.2732395f, Cc = -0.4052847f, P = 0.225f;
    float y = B * x + Cc * x * (x < 0 ? -x : x);
    return P * (y * (y < 0 ? -y : y) - y) + y;
}
static void bs_sincos(float a, float *sn, float *cs) {    /* a in [-2pi, 2pi] */
    if (a > 3.14159265f) a -= 6.2831853f;
    if (a < -3.14159265f) a += 6.2831853f;
    *sn = bs_sin(a);
    a += 1.5707963f;
    if (a > 3.14159265f) a -= 6.2831853f;
    *cs = bs_sin(a);
}
static void bs_find(u32 stage) {
    BS_N = 0;
    u32 key = stage == 243u ? 223u : stage;          /* Abyss 43's M243_011 = M223_011's frames (2026-12-07, live:
                                                        ring 1.0 / tubes 0.25 + 0.125 / centre ~0.03 deg per frame) */
    u32 nrmd = RD32(BD_CTL_ADDR + 0x14u);
    for (u32 i = 0; i < nrmd && i < 8u; i++) {
        u32 cl = RD32(BD_CTL_ADDR + 0x58u + 4u * i);
        if (!ptr_ok(cl) || RD32(cl) != 2u) continue;
        u32 st[24], sp = 0, f = RD32(cl + 4);
        for (u32 guard = 0; ptr_ok(f) && guard < 256u; guard++) {
            float x = RDF(f + 0x40), y = RDF(f + 0x44), z = RDF(f + 0x48);
            for (u32 k = 0; k < BS_NDEF && BS_N < BS_NSLOT; k++) {
                const BsDef *d = &BS_DEF[k];
                if (d->stage != key || d->mode == 5u ||
                    bs_abs(x - d->x) > 2.0f || bs_abs(y - d->y) > 2.0f || bs_abs(z - d->z) > 2.0f)
                    continue;
                if (d->mode == 6u) {                       /* hide: the atomics on this frame stop rendering */
                    u32 head = cl + 8u, l = RD32(head), hid = 0;
                    for (u32 na = 0; ptr_ok(l) && l != head && na < 64u; na++, l = RD32(l))
                        if (RD32(l - 0x40u + 4u) == f) { WR32(l - 0x40u, RD32(l - 0x40u) & ~0x00040000u); hid++; }
                    if (!hid) continue;                    /* no atomics here: later defs may still take the frame */
                    break;
                }
                u32 used = 0;
                if (d->mode == 1u) for (u32 q = 0; q < BS_N; q++) if (BS_SLOT[q].k == k) used = 1;
                if (used) continue;
                BsSlot *s = &BS_SLOT[BS_N];
                s->fr = f; s->k = k;
                for (u32 q = 0; q < 12u; q++) s->b[q] = RDF(f + 0x10u + 16u * (q / 3u) + 4u * (q % 3u));
                BS_N = BS_N + 1u;
                break;                                     /* one def per frame */
            }
            u32 ch = RD32(f + 0x98), nx = RD32(f + 0x9C);    /* RwFrame child / next sibling */
            if (ptr_ok(nx) && sp < 24u) st[sp++] = nx;
            if (ptr_ok(ch)) f = ch;
            else f = sp ? st[--sp] : 0;
        }
        /* mode 5: UV-transform materials (atomics: clump +8 list, atomic = link - 0x40, geometry +0x18) */
        for (u32 k = 0; k < BS_NDEF; k++) {
            const BsDef *d = &BS_DEF[k];
            if (d->stage != key || d->mode != 5u) continue;
            u32 head = cl + 8u, l = RD32(head);
            for (u32 na = 0; ptr_ok(l) && l != head && na < 64u; na++, l = RD32(l)) {
                u32 g = RD32(l - 0x40u + 0x18u);
                if (!ptr_ok(g)) continue;
                u32 mats = RD32(g + 0x20), nm = RD32(g + 0x24);
                for (u32 q = 0; ptr_ok(mats) && q < nm && q < 16u && BS_N < BS_NSLOT; q++) {
                    u32 mt = RD32(mats + 4u * q), fx = ptr_ok(mt) ? RD32(mt + 0x1Cu) : 0, uv = ptr_ok(mt) ? RD32(mt + 0x20u) : 0;
                    if (!ptr_ok(fx) || RD32(fx + 0x20u) != 5u || !ptr_ok(uv)) continue;
                    u32 dup = 0;
                    for (u32 e = 0; e < BS_N; e++) if (BS_SLOT[e].fr == uv) dup = 1;
                    if (dup) continue;
                    if (!RD32(fx)) WR32(fx, uv);           /* link the MatFX base UV matrix (the game's anim does) */
                    BsSlot *s = &BS_SLOT[BS_N];
                    s->fr = uv; s->k = k;
                    BS_N = BS_N + 1u;
                }
            }
        }
    }
    BS_STAGE = stage;
}
static void bs_tick(void) {
    /* only a whole loaded set that bdrop draws: Ctl magic, state 2 (loaded), enable, request = found stage */
    if (RD32(BD_CTL_ADDR) != BS_MAGIC || RD32(BD_CTL_ADDR + 4u) != 2u || !RD32(BD_CTL_ADDR + 8u)) return;
    u32 req = BS_REQ;
    if (!req) return;
    if (BS_STAGE != req) bs_find(req);
    u32 n = BS_N < BS_NSLOT ? BS_N : BS_NSLOT, ctr = RD32(BS_FRAME_CTR), t = ctr % 360000u, u = ctr % 360u;
    float sw = (float)(u < 180u ? u : 360u - u) * (1.0f / 180.0f);     /* coil swing 0 .. 1 .. 0 */
    for (u32 j = 0; j < n; j++) {
        BsSlot *s = &BS_SLOT[j];
        if (s->k >= BS_NDEF || !ptr_ok(s->fr)) continue;
        const BsDef *d = &BS_DEF[s->k];
        if (d->mode == 5u) {                           /* UV matrix: U translation only */
            if (d->mdeg) {                             /* U += ax, V += ay texture widths per mdeg frames */
                float ph = (float)(ctr % d->mdeg) / (float)d->mdeg;
                WRF(s->fr + 0x30u, ph * d->ax); WRF(s->fr + 0x34u, ph * d->ay);
            }
            continue;
        }
        if ((RD32(s->fr) & 0xFFu) != 0u) continue;    /* RwFrame type 0 */
        float m[16] __attribute__((aligned(16))), sn, cs;
        if (d->mode == 4u || d->mode == 7u) {
            u32 per = d->mdeg ? d->mdeg : 360u;
            if (d->mode == 7u) {                       /* triangle: 1 -> -1 -> 1 like the cosine, linear */
                float x = 4.0f * (float)(ctr % per) / (float)per - 2.0f;
                cs = (x < 0.0f ? -x : x) - 1.0f;
            } else bs_sincos((float)(ctr % per) * (6.2831853f / (float)per), &sn, &cs);
            for (u32 q = 0; q < 12u; q++) m[4u * (q / 3u) + q % 3u] = s->b[q];
            m[13] += d->az - d->ay * cs;
        } else if (d->mode >= 2u) {
            const float (*P)[7] = BS_PATHC[d->mode - 2u];
            bs_sincos(-6.2831853f * sw, &sn, &cs);
            float px = 0.0f, py = 0.0f;
            for (u32 q = 0; q < 7u; q++) { px = px * sw + P[0][q]; py = py * sw + P[1][q]; }
            m[0] = cs; m[1] = sn; m[2] = 0.0f;  m[4] = 0.0f; m[5] = 0.0f; m[6] = 1.0f;
            m[8] = sn; m[9] = -cs; m[10] = 0.0f; m[12] = px; m[13] = py; m[14] = 0.0f;
        } else {
            bs_sincos((float)((t * d->mdeg) % 360000u) * (6.2831853f / 360000.0f), &sn, &cs);
            float oc = 1.0f - cs, x = d->ax, y = d->ay, z = d->az;
            float D[9] = { cs + x * x * oc, x * y * oc - z * sn, x * z * oc + y * sn,
                           y * x * oc + z * sn, cs + y * y * oc, y * z * oc - x * sn,
                           z * x * oc - y * sn, z * y * oc + x * sn, cs + z * z * oc };
            for (u32 r = 0; r < 4u; r++) {             /* rows right / up / at x D; position kept */
                const float *b = &s->b[3 * r];
                for (u32 col = 0; col < 3u; col++)
                    m[4 * r + col] = r < 3u ? b[0] * D[col] + b[1] * D[3 + col] + b[2] * D[6 + col] : b[col];
            }
        }
        m[3] = m[7] = m[11] = m[15] = 0.0f;
        ((void (*)(u32, float *, u32))RW_FRAME_TRANSFORM)(s->fr, m, 0u);
    }
}

static void bd_tick(u32 st, u32 maj) {
    if (!cfg.bd_ee || RD32(BD_BASE) != BD_ENTRY_W0) return;
    volatile u32 *mb = (volatile u32 *)BD_MBOX;      /* +0 magic +4 want +8 stage +0xC floor; +0x40/+0x44 task caches */
    /* backdrop stage per block (bdrop.c STG): Thebel 251, Arqa 222, Yabbashah 223 (confirmed live); 224-226 = the
     * battle stages of Tziah / Harabah / Adamah by name (UNCONFIRMED until their first battle) */
    /* Monad (field 27, Journey, Dark Hour, floor 290 seen): battles on stage 227/1 CONFIRMED live 2026-12-11 (raw
     * 0x000100E3) */
    /* The Answer's Abyss (2026-12-06): Malebolge 41 -> stage 241 CONFIRMED live (battle field 241/1); 42-45 -> 242-245
     * by the same pattern (UNCONFIRMED; bdrop only loads stages in its STG table) */
    u32 stage = maj == 21u ? 251u : ((maj >= 22u && maj <= 27u) || abyss_maj(maj)) ? 200u + maj : 0u;
    u32 want = 0, floor = 0;
    if ((st & 1u) && stage && player_model()) {
        u32 n = find_task("automatic dungeon", mb[0x44 / 4]);   /* (name cut to 16 chars in the record) */
        mb[0x44 / 4] = n;
        u32 d = n ? RD32(n + 0x3C) : 0;
        floor = ptr_ok(d) ? RD32(d + 4) : 0;
        /* floor 0 = dungeon task not readable (arrival, battle start): NOT "no guardian". 2026-11-22 pnach run:
         * want flickered to 1 on arriving at Arqa 25F (guardian), the boot pack request was made and held. */
        want = floor ? 1u : 0u;
        if (!abyss_maj(maj))                         /* Tartarus floor numbers (the Abyss counts its own floors) */
            for (u32 k = 0; k < sizeof(GUARD); k++) if (floor == GUARD[k]) want = 0;
    }
    if (mb[0] != BD_MB_MAGIC) { for (u32 k = 0; k < 0x40 / 4; k++) mb[k] = 0; mb[0] = BD_MB_MAGIC; }
    if (!want) bd_drop_req(mb);
    if (mb[1] != want) mb[1] = want;
    if (want) { if (mb[2] != stage) mb[2] = stage; if (mb[3] != floor) mb[3] = floor; }
    if (want) bs_tick();                             /* part animation of the drawn set (was bdrop spin_tick) */
    /* drop (2026-11-29, 7/20 anime skipped): off Tartarus the loaded set pinned the game heap's top, so a movie's
     * 4.5 MB Sofdec work block failed. Kept: Dark Hour on Tartarus floors, its battles (major >= 200), the lobby
     * (32) and field 0/0 (loads). Otherwise bdrop (hook kept until then) destroys the set; it reloads on a floor. */
    u32 tod = RD16(DAY_ADDR + 2u);
    int keep = maj == 0u || (tod == TOD_DARK_HOUR && !movie_script() &&
                             ((maj >= 21u && maj <= 27u) || maj >= 200u || maj == 32u)) ||
               (ABYSS_ON == 1u && !movie_script() && (abyss_maj(maj) || maj >= 200u));   /* Abyss + its battles */
    u32 drop = (!want && !keep && RD32(BD_CTL_ADDR) == BS_MAGIC && RD32(BD_CTL_ADDR + 0x14u)) ? 1u : 0u;
    if (mb[0x28 / 4] != drop) mb[0x28 / 4] = drop;
    u32 t = find_task("3D Draw Begin", mb[0x40 / 4]);
    mb[0x40 / 4] = t;
    if (!t) return;
    u32 fn = RD32(t + 0x34);
    if ((want || drop) && fn == DRAW_BEGIN_FN) WR32(t + 0x34, BD_BASE);
    else if (!want && !drop && fn == BD_BASE) WR32(t + 0x34, DRAW_BEGIN_FN);
}

/* ---- EE grid builder: own module since 2026-11-29 (gridb/gridb.c wraps fpcam/gridb.c, base 0x01F46000, the old
 * bdrop arena band; fpcam was full). Header {magic 'GBM1', version}, then a jump to gb_entry(active) at +8. No module
 * (old pnach, keeper builds): no grid builder, the grid stays as it is. */
#define GB_MOD       0x01F46000u
#define GB_MOD_MAGIC 0x314D4247u
static void gb_tick(int active) {
    if (RD32(GB_MOD) == GB_MOD_MAGIC) ((void (*)(int))(GB_MOD + 8u))(active);
}
