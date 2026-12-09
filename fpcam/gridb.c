/* EE floor grid builder (release route A, step 5, 2026-11-18). Included by fpcam.c (uses its helpers).
 *
 * C port of tools/walkmap.py build() + tools/fpcam.py grid_upload() (cell 800, origin 0 0) + the keeper's
 * rebuild rules (new map, chest opened, lost-cells refusal). Same rules and constants as the Python; tools/
 * gridcheck.py diffs the grid this code writes against a Python dry run on the same RAM.
 *
 * Work memory comes from the game's own allocator (RwEngine malloc 0x00104140 -> newlib, break 0x0077F494) for the
 * length of one build and is freed at its end (or on any abort). The raster is sparse: 16 x 16-pixel tiles (20
 * units per pixel) exist only where an up-facing triangle covers a pixel; layer 0 of each pixel is inline, layers
 * 1-5 in an overflow pool. Walls are a dense bitmap. The build runs as a state machine, a cycle budget per pad
 * read (COP0 Count), while fpcam.c grid_wait holds the hero and hud_cover keeps the screen black.
 * Floats only (-ffast-math, no NaN): "no height" = GB_NONE. */

#define GB_ADDR       0x01F30000u          /* state (free band; fpcam's code now reaches 0x01F14000) */
#define GB_MAGIC      0x31534247u          /* 'GBS1' */
#define GB_RAISE_MAX  260.0f               /* platforms up to this above the ground (walkmap.py RAISE_MAX; was 230:
                                              Adamah 256F ramp platform at 240 fell back to the ground, 2026-11-24) */
#define GB_LAYOUT     10u                  /* bump when GBS changes: a stale state is dropped, not trusted */
#define RW_MEMFUNCS   0x00960178u          /* malloc(size, hint), free(p), ... */
#define GAME_MALLOC   0x00104140u
#define GAME_FREE_LO  0x00100000u
#define GAME_FREE_HI  0x00600000u
#define BD_CODE_LO    0x01F40000u          /* bdrop's permanent free filter (bd_free_perm) forwards to the game's */
#define BD_CODE_HI    0x01F44000u
#define NEWLIB_BRK    0x0077F494u          /* newlib heap break */
#define GB_HARD_MAX   0x01EF0000u          /* a malloc that may grow the break must leave it below fpcam (0x01F00000) */
#define GB_BRK_MAX    0x01E80000u          /* never let our blocks push the heap toward the modules (0x01F00000); was
                                              0x01D80000 until 2026-11-23: a 10000 x 12400 Thebel 4F (nfin 104920, 9 tile
                                              chunks) needed ~0x01DAE000 and failed 40 times (0x80700) = no grid */
#define GRID_VER      25u               /* = tools/fpcam.py GRID_VER */
#define GB_RES        20.0f
#define GB_NONE       (-1.0e30f)
#define GB_K          6
#define GB_MAXAT      2048
#define GB_MAXCH      128
#define GB_TCH        16                   /* tiles per chunk (16 x 3.25 KB = 52 KB). 64 until 2026-12-03: a 208 KB block
                                              fits almost no hole of a fragmented heap (Tziah 155F: 3.2 MB free below the
                                              break, largest hole 238 KB) so every chunk came from the top and the build
                                              hit GB_BRK_MAX (fail 0x50581, ~3 retries/s); 52 KB blocks fit 32 holes */
#define GB_MAXTCH     80                   /* 1280 tiles (Thebel 4F needed <= 576, Tziah 155F 347) */
#define GB_OCH        8192                 /* overflow layers per chunk (64 KB; was 4096 until 2026-11-29) */
#define GB_MAXOCH     15
#define GB_RING       65536u
#define GB_MAXDIM     4000
#define BDROP_LO      0x01F40000u          /* bdrop module + blob + arena: backdrop clumps, moved every frame (not map) */
#define BDROP_HI      0x01FE0000u
#define RD8(a)  (*(volatile unsigned char *)(a))
#define RDS16(a) (*(volatile short *)(a))

typedef unsigned short u16;
typedef unsigned char u8;
/* layer ids are 24-bit since 2026-11-29 (Tziah 152F needed 67499 > the u16 maximum): low 16 bits in ov / next, high
   8 in ovh / nexth. Pool = GB_MAXOCH x GB_OCH = 122880 (GBS layout unchanged: tools/gridcheck.py reads it) */
typedef struct { float y[256]; float h[256]; u16 ov[256]; u8 ovh[256]; u8 f[256]; u8 n[256]; } GTile;
typedef struct { float y; u16 next; u8 f; u8 nexth; } GOv;
#define OV_ID(t, loc) ((u32)(t)->ov[loc] | ((u32)(t)->ovh[loc] << 16))
#define OV_NEXT(o)    ((u32)(o)->next | ((u32)(o)->nexth << 16))
enum { LF_S = 1, LF_V = 2, LF_A = 4, LF_SEEN = 16 };

enum { GB_IDLE, GB_SCAN, GB_ORDER, GB_BOUNDS, GB_ALLOC, GB_RASTER, GB_FLOOD0, GB_FLOOD, GB_HPASS, GB_COMP,
       GB_FINAL, GB_WALL0, GB_WALL, GB_GRID, GB_HELD, GB_HOLES };

typedef struct {
    u32 magic, layout, phase, sig;
    u32 cur, cur2, err, ticks;
    u32 rebuild;                   /* 1 = chest rebuild (refused when it loses walkable cells) */
    u32 nchunk, chunk[GB_MAXCH];   /* every block from the game's malloc (freed at the end / abort) */
    u32 at, nat, at2;              /* atomic list: 3 words each (atomic, clump, kept) */
    u32 objc[256], nobjc;          /* clumps of field object models (characters, chests...) */
    u32 tch[GB_MAXTCH], ntile;     /* tile chunks */
    u32 och[GB_MAXOCH], nov;       /* overflow chunks, entries used (1-based ids) */
    u32 dir, wall, ring, vals, comp, gw;
    u32 rh, rt;                    /* ring head / tail */
    s32 nx, nz, tnx, tnz;
    float lo[3], hi[3], P[3], fl, g0, hmin, hmax;
    u32 pclump, ntri, nfin, anyh;
    s32 pi0, pj0;
    /* keeper rules */
    u32 stable, last_cur, field_n, rebuild_floor, retries, retry_wait;
    char script[16];
    /* results / debug (tools/gridcheck.py prints them) */
    u32 builds, fails, last_ticks, last_cycles, cyc, last_err;
    u32 nwalk, nexit, nguide, nobj, ninter, nterm, ntrig, ndiag, lost, ncp;
    /* chest quads seen per map (tools/fpcam.py build/chest_quads.json): opened ones stay non-Terminals */
    u32 cq_sig[16], cq_n[16], cq_next;
    u16 cq_id[16][16];
    u32 pcyc[16];                  /* EE cycles per phase, last build */
    u32 keep;                      /* gridcheck.py --keep: scratch held after the build (phase GB_HELD) */
    /* failure log (2026-11-29: "fails 2" with only the last error kept): last 8 aborts {why | phase << 16, map sig,
       game day << 16 | field major << 8 | minor} ring, n = total. Appended: earlier offsets unchanged */
    u32 elog_n, elog[8][3];
    u32 nraise;                    /* raised pixels (h > g0 + 100): size of vals / comp since 2026-12-08 */
    u32 br_pend, br_cur, br_passes; /* field 43 corridor brightening after a battle (gb_br_scan): 1 due, 2 scanning */
} GBS;
#define GB ((GBS *)GB_ADDR)
_Static_assert(sizeof(GBS) <= 0x4000, "GB state over its band");

typedef struct {
    u8 walk[4096], inter[4096];
    u16 flags[4096];
    short hv[4096 * 16];
    float ch[64][4]; s32 nch;              /* chest models: x z fx fz */
    float om[16][2]; s32 nom;              /* other category-3 models (Terminals): x z */
    unsigned char oi[4096];                /* stand-point offset per cell: 0 none, else index + 1 into of */
    float of[64][2]; s32 oij[64][2]; s32 nof;
    float cp[64][5]; s32 ncp;              /* chest points: x z stand-off fx fz */
    float tr[64][4]; s32 ntr;              /* trigger rects */
    float dg[64][7]; s32 ndg;              /* diagonal: cx cz ux uz vx vz lu */
    s32 tm[64][2]; s32 ntm;                /* Terminal cells */
    s32 fc[64][26][2]; s32 nfc[64];        /* stairs footprint cells */
    u16 cq[16]; s32 ncq;
    s32 i0, j0, nx, nz, pm, ppi, ppj;
    float af[4096], aw[4096];                        /* floor area (0.25 cell), wall area (0.15 cell; -1 = not read) */
} GWork;

static inline u32 gb_cyc(void) { u32 c; __asm__ volatile("mfc0 %0, $9" : "=r"(c)); return c; }
static inline int gb_over(u32 dl) { return (s32)(gb_cyc() - dl) >= 0; }
static inline float gabs(float x) { return x < 0.0f ? -x : x; }
static inline int fin(float x, float lim) {          /* finite (exponent < 255) and |x| < lim */
    union { float f; u32 u; } v; v.f = x;
    return ((v.u >> 23) & 0xFFu) != 0xFFu && x < lim && x > -lim;
}
static inline int rptr(u32 p) { return p >= 0x00100000u && p < 0x02000000u; }   /* Python p(): range only */
static float gb_floor(float x) { s32 i = f2i(x); float f = (float)i; return f > x ? f - 1.0f : f; }
static s32 gb_ifloor(float x) { return f2i(gb_floor(x)); }
static s32 gb_iceil(float x) { return -gb_ifloor(-x); }
static s32 gb_round(float x) {                        /* Python round(): half to even */
    float f = gb_floor(x), d = x - f; s32 i = f2i(f);
    if (d > 0.5f) return i + 1;
    if (d < 0.5f) return i;
    return (i & 1) ? i + 1 : i;
}
static void gb_zero(u32 p, u32 n) { for (u32 a = p; a < p + n; a += 4) *(volatile u32 *)a = 0; }

/* ---- memory ---- */
static u32 gb_malloc(GBS *s, u32 size) {
    if (s->nchunk >= GB_MAXCH || RD32(RW_MEMFUNCS) != GAME_MALLOC) return 0;
    /* 2026-12-03: a free hole below the break may take the block, so the break alone no longer refuses it; only a
       call that could grow the break past GB_HARD_MAX is never made. After the call the block AND the break must be
       under GB_BRK_MAX (the game keeps its 512 KB below the modules) */
    if (RD32(NEWLIB_BRK) + size > GB_HARD_MAX) { s->err |= 128u; return 0; }
    u32 p = ((u32 (*)(u32, u32))GAME_MALLOC)(size, 0);
    if (!ptr_ok(p)) return 0;
    s->chunk[s->nchunk++] = p;
    if (p + size > GB_BRK_MAX || RD32(NEWLIB_BRK) > GB_BRK_MAX) { s->err |= 128u; return 0; }   /* (kept in chunk[]: freed by the abort) */
    return p;
}
static u32 gb_free_fn(void) {
    u32 fr = RD32(RW_MEMFUNCS + 4);
    return ((fr >= GAME_FREE_LO && fr < GAME_FREE_HI) || (fr >= BD_CODE_LO && fr < BD_CODE_HI)) ? fr : 0;
}
static void gb_free_one(GBS *s, u32 p) {             /* free one chunk early and drop it from chunk[] */
    u32 fr = gb_free_fn();
    if (!p || !fr) return;                            /* (no usable free: gb_free_all counts the leak later) */
    for (u32 k = 0; k < s->nchunk && k < GB_MAXCH; k++)
        if (s->chunk[k] == p) {
            ((void (*)(u32))fr)(p);
            s->chunk[k] = s->chunk[--s->nchunk];
            return;
        }
}
static void gb_free_all(GBS *s) {
    /* the table's free, as RenderWare calls it: the game's, or bdrop's permanent filter (bd_free_perm). 2026-11-18:
       requiring game code here freed nothing, every build leaked ~2 MB and the break reached 0x01F5E000 */
    u32 fr = RD32(RW_MEMFUNCS + 4);
    if ((fr >= GAME_FREE_LO && fr < GAME_FREE_HI) || (fr >= BD_CODE_LO && fr < BD_CODE_HI))
        for (u32 k = 0; k < s->nchunk && k < GB_MAXCH; k++) ((void (*)(u32))fr)(s->chunk[k]);
    else if (s->nchunk) { s->err |= 256u; s->fails++; }   /* leak (never expected): counted */
    s->nchunk = 0;
    s->at = s->at2 = s->dir = s->wall = s->ring = s->vals = s->comp = s->gw = 0;
    s->ntile = s->nov = 0;
}

/* ---- sparse raster ---- */
static GTile *gb_tile(GBS *s, s32 i, s32 j) {
    if (i < 0 || j < 0 || i >= s->nx || j >= s->nz) return 0;
    u16 t = ((u16 *)s->dir)[(j >> 4) * s->tnx + (i >> 4)];
    if (!t) return 0;
    t--;
    return (GTile *)(s->tch[t / GB_TCH] + (t % GB_TCH) * sizeof(GTile));
}
#define LOC(i, j) ((((j) & 15) << 4) | ((i) & 15))
static GTile *gb_tile_new(GBS *s, s32 i, s32 j) {
    u16 *d = &((u16 *)s->dir)[(j >> 4) * s->tnx + (i >> 4)];
    if (*d) return gb_tile(s, i, j);
    u32 t = s->ntile;
    if (!(t % GB_TCH)) {
        if (t / GB_TCH >= GB_MAXTCH) return 0;
        u32 p = gb_malloc(s, GB_TCH * sizeof(GTile));
        if (!p) return 0;
        s->tch[t / GB_TCH] = p;
    }
    GTile *g = (GTile *)(s->tch[t / GB_TCH] + (t % GB_TCH) * sizeof(GTile));
    for (int k = 0; k < 256; k++) { g->h[k] = GB_NONE; g->ov[k] = 0; g->ovh[k] = 0; g->f[k] = 0; g->n[k] = 0; }
    s->ntile = t + 1;
    *d = (u16)(t + 1);
    return g;
}
static GOv *gb_ov(GBS *s, u32 e) { e--; return (GOv *)(s->och[e >> 13] + (e & 8191u) * sizeof(GOv)); }
static u32 gb_ov_new(GBS *s) {
    u32 e = s->nov;                                 /* entries used; ids are 1-based */
    if (e >= 0xFFFFFFu) return 0;
    if (!(e & 8191u)) {
        if ((e >> 13) >= GB_MAXOCH) return 0;
        u32 p = gb_malloc(s, GB_OCH * sizeof(GOv));
        if (!p) return 0;
        s->och[e >> 13] = p;
    }
    s->nov = e + 1;
    return e + 1;
}
/* layer k (0-based) of pixel loc: height and flags */
static int gb_lay(GBS *s, GTile *t, int loc, int k, float **y, u8 **f) {
    if (k >= t->n[loc]) return 0;
    if (!k) { *y = &t->y[loc]; *f = &t->f[loc]; return 1; }
    u32 e = OV_ID(t, loc);
    for (int q = 1; q < k; q++) e = OV_NEXT(gb_ov(s, e));
    GOv *o = gb_ov(s, e);
    *y = &o->y; *f = &o->f;
    return 1;
}
__attribute__((noinline)) static void gb_insert(GBS *s, s32 i, s32 j, float yv, u8 sl) {
    GTile *t = gb_tile_new(s, i, j);
    if (!t) { s->err |= 1u; return; }
    int loc = LOC(i, j), n = t->n[loc];
    if (!n) { t->y[loc] = yv; t->f[loc] = sl; t->n[loc] = 1; return; }
    if (gabs(t->y[loc] - yv) < 5.0f) { t->y[loc] = yv; t->f[loc] |= sl; return; }
    u32 e = OV_ID(t, loc), prev = 0;
    for (int k = 1; k < n; k++) {
        GOv *o = gb_ov(s, e);
        if (gabs(o->y - yv) < 5.0f) { o->y = yv; o->f |= sl; return; }
        prev = e; e = OV_NEXT(o);
    }
    if (n >= GB_K) return;                          /* 6 layers full: dropped (as walkmap.py) */
    u32 ne = gb_ov_new(s);
    if (!ne) { s->err |= 2u; return; }
    GOv *o = gb_ov(s, ne);
    o->y = yv; o->f = sl; o->next = 0; o->nexth = 0;
    if (prev) { GOv *pv = gb_ov(s, prev); pv->next = (u16)ne; pv->nexth = (u8)(ne >> 16); }
    else { t->ov[loc] = (u16)ne; t->ovh[loc] = (u8)(ne >> 16); }
    t->n[loc] = (u8)(n + 1);
}
__attribute__((noinline)) static float gb_h(GBS *s, s32 i, s32 j) {
    GTile *t = gb_tile(s, i, j);
    return t ? t->h[LOC(i, j)] : GB_NONE;
}
__attribute__((noinline)) static int gb_wall(GBS *s, s32 i, s32 j) {
    if (i < 0 || j < 0 || i >= s->nx || j >= s->nz) return 0;
    u32 b = (u32)j * (u32)s->nx + (u32)i;
    return (((u8 *)s->wall)[b >> 3] >> (b & 7)) & 1;
}
static void gb_wall_set(GBS *s, s32 i, s32 j) {
    u32 b = (u32)j * (u32)s->nx + (u32)i;
    ((u8 *)s->wall)[b >> 3] |= (u8)(1u << (b & 7));
}

/* ---- ring (BFS queue) ---- */
static int gb_push(GBS *s, u32 node) {
    u32 nt = (s->rt + 1u) & (GB_RING - 1u);
    if (nt == s->rh) { s->err |= 4u; return 0; }
    ((u32 *)s->ring)[s->rt] = node; s->rt = nt;
    return 1;
}
#define NODE(k, i, j) (((u32)(k) << 24) | ((u32)(j) * (u32)s->nx + (u32)(i)))

/* ---- atomics (atomics.py find + walkmap.py filters) ---- */
static int gb_has(const char *n, const char *w) {   /* substring */
    for (int a = 0; n[a]; a++) {
        int b = 0;
        while (w[b] && n[a + b] == w[b]) b++;
        if (!w[b]) return 1;
    }
    return 0;
}
static int gb_objclump(GBS *s, u32 c) {
    for (u32 k = 0; k < s->nobjc; k++) if (s->objc[k] == c) return 1;
    return 0;
}
/* geometry of a kept map atomic: 0 = skip */
typedef struct { u32 nt, nv, tri, vtx; float L[16]; } GGeo;
static int gb_geo(GBS *s, u32 at, u32 cl, GGeo *g) {
    if (cl == s->pclump) return 0;
    u32 geo = RD32(at + 0x18), fr = RD32(at + 4);
    if ((geo & 3) || (fr & 3)) return 0;
    if (gb_objclump(s, cl)) return 0;               /* characters: player, party, NPCs, Shadows, weapons */
    u32 mats = RD32(geo + 0x20), nm = RD32(geo + 0x24);
    int nn = 0, light = 1, check = 1;
    if (ptr_ok(mats) && nm > 0 && nm < 64) {
        for (u32 i = 0; i < nm; i++) {
            u32 mt = RD32(mats + 4 * i), tx = ptr_ok(mt) ? RD32(mt) : 0;
            if (!ptr_ok(tx)) continue;
            char nb[33];
            for (int c = 0; c < 32; c++) nb[c] = *(volatile char *)(tx + 0x10 + c);
            nb[32] = 0;
            nn++;
            /* glow sheets are not solid: "light" shafts; Yabbashah "f023_red01" (2026-11-24, 88F: a 400-high red glow
               plane across a room blocked the step to the stairs; the other 16 uses are flat floor lines) */
            if (!gb_has(nb, "light") && !gb_has(nb, "_red0")) light = 0;
            if (!gb_has(nb, "_check")) check = 0;
        }
    }
    if (!nn || light) return 0;                     /* (no names: Python's all() of nothing = skipped too) */
    if (check) return 0;                            /* Tartarus floating checker decoration */
    u32 nt = RD32(geo + 0x10), nv = RD32(geo + 0x14), tri = RD32(geo + 0x2C), mt = RD32(geo + 0x5C);
    if (!(ptr_ok(tri) && ptr_ok(mt) && nt > 0 && nt < 30000 && nv > 0 && nv < 30000)) return 0;
    u32 vtx = RD32(mt + 0x14);
    if (!ptr_ok(vtx)) return 0;
    if (!rptr(fr + 0x90)) return 0;
    g->nt = nt; g->nv = nv; g->tri = tri; g->vtx = vtx;
    for (int k = 0; k < 16; k++) g->L[k] = RDF(fr + 0x50 + 4 * k);
    return 1;
}
/* triangle t of a geometry in world space; 0 = an index out of range (dropped) or a non-finite vertex */
static int gb_tri(GGeo *g, u32 t, float W[3][3], const float *lo, const float *hi) {
    u32 a = g->tri + 8u * t;
    u32 w0 = RD32(a), w1 = RD32(a + 4);
    u32 ix[3] = { w0 & 0xFFFFu, w0 >> 16, w1 & 0xFFFFu };
    for (int q = 0; q < 3; q++) {
        if (ix[q] >= g->nv) return 0;
        u32 v = g->vtx + 12u * ix[q];
        float x = RDF(v), y = RDF(v + 4), z = RDF(v + 8);
        for (int c = 0; c < 3; c++) {
            float r = x * g->L[c] + y * g->L[4 + c] + z * g->L[8 + c] + g->L[12 + c];
            if (!fin(r, 1.0e7f)) return 0;
            if (lo && (r < lo[c] - 1.0f || r > hi[c] + 1.0f)) return -1;   /* moved since the bounds pass */
            W[q][c] = r;
        }
    }
    return 1;
}

/* a backdrop clump of bdrop (Ctl 'BDR1' at 0x01F44000, clump[8] at +0x58): they move with the camera every frame */
static int gb_bd_clump(u32 cl) {
    if (RD32(0x01F44000u) != 0x31524442u) return 0;
    for (u32 i = 0; i < 8u; i++) if (RD32(0x01F44058u + 4u * i) == cl) return 1;
    return 0;
}
__attribute__((noinline)) static int gb_scan(GBS *s, u32 dl) {
    u32 a = s->cur;
    const u32 end = 0x02000000u - 0x50u;
    u32 *L = (u32 *)s->at;
    while (a < end) {
        u32 stop = a + 0x8000u;
        if (stop > end) stop = end;
        for (; a < stop; a += 4) {
            u32 w = RD32(a);
            if ((w & 0xFFFFu) != 1u) continue;
            u32 fr = RD32(a + 4), geo = RD32(a + 0x18), cl = RD32(a + 0x3C);
            if (!rptr(fr) || !rptr(geo) || !rptr(cl)) continue;
            if (RD8(cl) != 2u || RD8(fr) != 0u) continue;
            int bad = 0;
            for (int k = 0; k < 4; k++) if (!fin(RDF(a + 0x2C + 4 * k), 1.0e6f)) bad = 1;
            if (bad || RDF(a + 0x38) < 0.0f) continue;
            if ((a >= BDROP_LO && a < BDROP_HI) || (geo >= BDROP_LO && geo < BDROP_HI)) continue;
            if (gb_bd_clump(cl)) continue;               /* bdrop loads into the game heap since 2026-11-23 */
            if (s->nat >= GB_MAXAT) { s->err |= 8u; continue; }
            L[3 * s->nat] = a; L[3 * s->nat + 1] = cl; L[3 * s->nat + 2] = 0;
            s->nat++;
        }
        if (gb_over(dl)) { s->cur = a; return 0; }
    }
    return 1;
}

/* Brighter corridors (user 2026-12-08, Abyss field 43 = Malebolge 9F+ / Caina): the map is prelit and its geometry
 * modulates by the material colour (flag 0x40), so every map material (scan list minus the hero / field objects;
 * backdrop clumps never enter it) gets RGB x 1.42 (180 -> 255, the u8 cap; floor brightness 38 -> 50 live), magenta
 * ff00ff markers skipped. Done once per material: specular (+0x10, unused by the PS2 renderer; 0 / 0.5 / 1 seen)
 * becomes BR_MARK, so chest rebuilds and rescans never scale twice. Gate: ABYSS_ON + fpcam's real field 43 */
#define BR_MARK (-1.4242f)
static int gb_br_field(void) { return ABYSS_ON == 1u && (cfg.gate_field >> 16) == 43u; }
__attribute__((noinline, minsize)) static void gb_br_geo(u32 geo) {
    {
        if (!ptr_ok(geo)) return;
        u32 mats = RD32(geo + 0x20), nm = RD32(geo + 0x24);
        if (!ptr_ok(mats) || nm == 0u || nm >= 64u) return;
        for (u32 i = 0; i < nm; i++) {
            u32 mt = RD32(mats + 4u * i);
            if (!ptr_ok(mt) || RDF(mt + 0x10) == BR_MARK) continue;
            u32 c = RD32(mt + 4), r = c & 0xFFu, g = (c >> 8) & 0xFFu, b = (c >> 16) & 0xFFu;
            if (r == 0xFFu && g == 0u && b == 0xFFu) continue;
            r = (r * 142u + 50u) / 100u; g = (g * 142u + 50u) / 100u; b = (b * 142u + 50u) / 100u;
            if (r > 255u) r = 255u;
            if (g > 255u) g = 255u;
            if (b > 255u) b = 255u;
            WR32(mt + 4, (c & 0xFF000000u) | (b << 16) | (g << 8) | r);
            WRF(mt + 0x10, BR_MARK);
        }
    }
}
__attribute__((noinline, minsize)) static void gb_brighten(GBS *s) {
    if (!gb_br_field()) return;
    u32 *L = (u32 *)s->at;
    for (u32 a = 0; a < s->nat; a++) {
        u32 cl = L[3 * a + 1];
        if (cl == s->pclump || gb_objclump(s, cl)) continue;
        gb_br_geo(RD32(L[3 * a] + 0x18));
    }
}

/* After a battle the game loads the floor's map again (fresh materials, original colours; seen 2026-12-08 on Caina 1F:
 * during the battle only 8 map materials were left) and the grid is not rebuilt (same map): this pass scans RAM like
 * gb_scan (cursor br_cur, time-budgeted per tick) and brightens every map atomic's materials (gb_br_geo, marked) */
__attribute__((noinline, minsize)) static int gb_br_scan(GBS *s, u32 dl) {
    u32 a = s->br_cur;
    const u32 end = 0x02000000u - 0x50u;
    while (a < end) {
        u32 stop = a + 0x8000u;
        if (stop > end) stop = end;
        for (; a < stop; a += 4) {
            if ((RD32(a) & 0xFFFFu) != 1u) continue;
            u32 fr = RD32(a + 4), geo = RD32(a + 0x18), cl = RD32(a + 0x3C);
            if (!rptr(fr) || !rptr(geo) || !rptr(cl)) continue;
            if (RD8(cl) != 2u || RD8(fr) != 0u) continue;
            if ((a >= BDROP_LO && a < BDROP_HI) || (geo >= BDROP_LO && geo < BDROP_HI)) continue;
            if (gb_bd_clump(cl) || cl == s->pclump || gb_objclump(s, cl)) continue;
            gb_br_geo(geo);
        }
        if (gb_over(dl)) { s->br_cur = a; return 0; }
    }
    return 1;
}

/* atomics grouped by clump in order of the clump's first atomic (Python dict order), address order inside */
__attribute__((noinline)) static void gb_order(GBS *s) {
    u32 *L = (u32 *)s->at, *O = (u32 *)s->at2, n = s->nat, o = 0;
    for (u32 a = 0; a < n; a++) {
        u32 c = L[3 * a + 1], first = 1;
        for (u32 b = 0; b < a; b++) if (L[3 * b + 1] == c) { first = 0; break; }
        if (!first) continue;
        for (u32 b = a; b < n; b++)
            if (L[3 * b + 1] == c) { O[3 * o] = L[3 * b]; O[3 * o + 1] = c; O[3 * o + 2] = 0; o++; }
    }
    u32 t = s->at; s->at = s->at2; s->at2 = t;
}

__attribute__((noinline)) static int gb_bounds(GBS *s, u32 dl) {
    u32 *L = (u32 *)s->at;
    for (; s->cur < s->nat; s->cur++) {
        GGeo g;
        if (!gb_geo(s, L[3 * s->cur], L[3 * s->cur + 1], &g)) continue;
        u32 kept = 0;
        for (u32 t = 0; t < g.nt; t++) {
            float W[3][3];
            if (gb_tri(&g, t, W, 0, 0) <= 0) continue;
            kept++;
            for (int q = 0; q < 3; q++)
                for (int c = 0; c < 3; c++) {
                    if (W[q][c] < s->lo[c]) s->lo[c] = W[q][c];
                    if (W[q][c] > s->hi[c]) s->hi[c] = W[q][c];
                }
        }
        if (kept) { L[3 * s->cur + 2] = 1; s->ntri += kept; }
        if (gb_over(dl)) { s->cur++; return 0; }
    }
    return 1;
}

static void gb_tri_up(float W[3][3], float *up, float *ym, float *y0, float *y1) {
    float ux = W[1][0] - W[0][0], uy = W[1][1] - W[0][1], uz = W[1][2] - W[0][2];
    float vx = W[2][0] - W[0][0], vy = W[2][1] - W[0][1], vz = W[2][2] - W[0][2];
    float nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx;
    *up = ny / (ee_sqrt(nx * nx + ny * ny + nz * nz) + 1e-9f);
    *ym = (W[0][1] + W[1][1] + W[2][1]) / 3.0f;
    float a = W[0][1], b = W[1][1], c = W[2][1];
    *y0 = a < b ? (a < c ? a : c) : (b < c ? b : c);
    *y1 = a > b ? (a > c ? a : c) : (b > c ? b : c);
}

__attribute__((noinline)) static int gb_raster(GBS *s, u32 dl) {
    u32 *L = (u32 *)s->at;
    const float res = GB_RES;
    for (; s->cur < s->nat; s->cur++, s->cur2 = 0) {
        if (!L[3 * s->cur + 2]) continue;
        GGeo g;
        if (!gb_geo(s, L[3 * s->cur], L[3 * s->cur + 1], &g)) { s->err |= 16u; continue; }
        for (u32 t = s->cur2; t < g.nt; t++) {
            if (!(t & 15u) && t != s->cur2 && gb_over(dl)) { s->cur2 = t; return 0; }
            float W[3][3], up, ym, y0, y1;
            int tr = gb_tri(&g, t, W, s->lo, s->hi);
            if (tr < 0) { s->err |= 64u; return 1; }     /* geometry changed mid-build: restart */
            if (!tr) continue;
            gb_tri_up(W, &up, &ym, &y0, &y1);
            if (!(up > 0.7f && gabs(ym - s->fl) < 1500.0f)) continue;
            u8 sl = up < 0.985f ? LF_S : 0;
            float ax = W[0][0], az = W[0][2], bx = W[1][0], bz = W[1][2], cx = W[2][0], cz = W[2][2];
            float xmn = ax < bx ? (ax < cx ? ax : cx) : (bx < cx ? bx : cx);
            float xmx = ax > bx ? (ax > cx ? ax : cx) : (bx > cx ? bx : cx);
            float zmn = az < bz ? (az < cz ? az : cz) : (bz < cz ? bz : cz);
            float zmx = az > bz ? (az > cz ? az : cz) : (bz > cz ? bz : cz);
            s32 ti0 = f2i((xmn - s->lo[0]) / res), ti1 = f2i((xmx - s->lo[0]) / res);
            s32 tj0 = f2i((zmn - s->lo[2]) / res), tj1 = f2i((zmx - s->lo[2]) / res);
            if (ti0 < 0) ti0 = 0;
            if (tj0 < 0) tj0 = 0;
            if (ti1 > s->nx - 1) ti1 = s->nx - 1;
            if (tj1 > s->nz - 1) tj1 = s->nz - 1;
            float dd = (bz - cz) * (ax - cx) + (cx - bx) * (az - cz);
            if (gabs(dd) < 1e-6f || ti1 < ti0 || tj1 < tj0) continue;
            for (s32 jj = tj0; jj <= tj1; jj++) {
                float gz = s->lo[2] + ((float)jj + 0.5f) * res;
                for (s32 ii = ti0; ii <= ti1; ii++) {
                    float gx = s->lo[0] + ((float)ii + 0.5f) * res;
                    float l1 = ((bz - cz) * (gx - cx) + (cx - bx) * (gz - cz)) / dd;
                    float l2 = ((cz - az) * (gx - cx) + (ax - cx) * (gz - cz)) / dd;
                    if (!(l1 >= -0.02f && l2 >= -0.02f && l1 + l2 <= 1.02f)) continue;
                    float yv = l1 * W[0][1] + l2 * W[1][1] + (1.0f - l1 - l2) * W[2][1];
                    gb_insert(s, ii, jj, yv, sl);
                    if (s->err & 1u) return 1;          /* out of tiles / memory: stop (abort) */
                }
            }
        }
        if (gb_over(dl)) { s->cur++; s->cur2 = 0; return 0; }
    }
    return 1;
}

/* ---- flood fill over (layer, pixel) nodes from the hero ---- */
static void gb_flood0(GBS *s) {
    const float res = GB_RES;
    s->pi0 = f2i((s->P[0] - s->lo[0]) / res); s->pj0 = f2i((s->P[2] - s->lo[2]) / res);
    s->rh = s->rt = 0;
    GTile *t = gb_tile(s, s->pi0, s->pj0);
    if (!t) return;
    int loc = LOC(s->pi0, s->pj0), k0 = -1;
    float best = 0.0f;
    for (int k = 0; k < t->n[loc]; k++) {
        float *y; u8 *f;
        gb_lay(s, t, loc, k, &y, &f);
        float d = gabs(*y - s->fl);
        if (k0 < 0 || d < best) { best = d; k0 = k; }
    }
    if (k0 < 0 || !(best < 300.0f)) return;
    float *y; u8 *f;
    gb_lay(s, t, loc, k0, &y, &f);
    s->fl = *y;
    *f |= LF_V;
    gb_push(s, NODE(k0, s->pi0, s->pj0));
}
static const s32 NB[4][2] = { { 0, 1 }, { 0, -1 }, { 1, 0 }, { -1, 0 } };   /* (di, dj) */

__attribute__((noinline)) static int gb_flood(GBS *s, u32 dl) {
    u32 *R = (u32 *)s->ring;
    u32 n = 0;
    while (s->rh != s->rt) {
        if (!(++n & 255u) && gb_over(dl)) return 0;
        u32 node = R[s->rh]; s->rh = (s->rh + 1u) & (GB_RING - 1u);
        u32 k = node >> 24, p = node & 0xFFFFFFu;
        s32 j = (s32)(p / (u32)s->nx), i = (s32)p - j * s->nx;
        float *yp; u8 *fp;
        GTile *t = gb_tile(s, i, j);
        if (!t || !gb_lay(s, t, LOC(i, j), (int)k, &yp, &fp)) continue;
        float y = *yp;
        for (int d = 0; d < 4; d++) {
            s32 i2 = i + NB[d][0], j2 = j + NB[d][1];
            GTile *t2 = gb_tile(s, i2, j2);
            if (!t2) continue;
            int l2 = LOC(i2, j2);
            for (int k2 = 0; k2 < t2->n[l2]; k2++) {
                float *y2; u8 *f2;
                gb_lay(s, t2, l2, k2, &y2, &f2);
                if (*f2 & LF_V) continue;
                float c = gabs(*y2 - y);
                if (c <= 30.0f || (c <= 80.0f && (*f2 & LF_S))) {
                    *f2 |= LF_V;
                    if (!gb_push(s, NODE(k2, i2, j2))) return 1;
                }
            }
        }
    }
    return 1;
}

/* per pixel: highest reached layer (Hv) into h, its index; lowest reached */
static int gb_reached(GBS *s, GTile *t, int loc, float *hv, int *kmax, float *low) {
    int any = 0;
    for (int k = 0; k < t->n[loc]; k++) {
        float *y; u8 *f;
        gb_lay(s, t, loc, k, &y, &f);
        if (!(*f & LF_V)) continue;
        if (!any || *y > *hv) { *hv = *y; *kmax = k; }
        if (!any || *y < *low) *low = *y;
        any = 1;
    }
    return any;
}

/* k-th smallest (0-based), partial sort in place */
static float gb_select(float *a, s32 n, s32 k) {
    s32 l = 0, r = n - 1;
    while (l < r) {
        float pv = a[(l + r) >> 1];
        s32 i = l, j = r;
        while (i <= j) {
            while (a[i] < pv) i++;
            while (a[j] > pv) j--;
            if (i <= j) { float t = a[i]; a[i] = a[j]; a[j] = t; i++; j--; }
        }
        if (k <= j) r = j;
        else if (k >= i) l = i;
        else break;
    }
    return a[k];
}
static float gb_pct(float *a, s32 n, float q) {         /* numpy percentile, linear */
    float r = q * (float)(n - 1);
    s32 lo = f2i(r);
    float fr = r - (float)lo, a0 = gb_select(a, n, lo);
    if (lo + 1 >= n) return a0;
    float a1 = a[lo + 1];
    for (s32 k = lo + 2; k < n; k++) if (a[k] < a1) a1 = a[k];
    return fr >= 0.5f ? a1 - (a1 - a0) * (1.0f - fr) : a0 + (a1 - a0) * fr;
}

/* 2026-12-08 (GitHub issue #2, "the grid sometimes stops"): g0 used to copy every reached height into vals (nfin x 4
   B, plus comp the same size: ~690 KB on a 621 x 621 Thebel floor) only for one percentile. When the heap had less
   room than that the build failed at HPASS (0x80700) on every retry = no grid on the floor. Now an exact radix
   select over the tiles (histogram in the idle BFS ring), and vals / comp hold only the raised pixels. */
static u32 gb_key(float v) { union { float f; u32 u; } x; x.f = v; return (x.u & 0x80000000u) ? ~x.u : (x.u | 0x80000000u); }
static float gb_unkey(u32 k) { union { float f; u32 u; } x; x.u = (k & 0x80000000u) ? (k & 0x7FFFFFFFu) : ~k; return x.f; }
#define GB_EACH_H(body) do { u16 *D_ = (u16 *)s->dir;                                                    \
        for (s32 q_ = 0; q_ < s->tnx * s->tnz; q_++) {                                                 \
            if (!D_[q_]) continue;                                                                     \
            GTile *t_ = gb_tile(s, (q_ % s->tnx) << 4, (q_ / s->tnx) << 4);                            \
            for (int l_ = 0; l_ < 256; l_++) { float hv_ = t_->h[l_]; if (hv_ > -1e29f) { body } }     \
        } } while (0)
__attribute__((noinline)) static u32 gb_kth(GBS *s, u32 k) {        /* key of the k-th smallest reached height */
    static const u8 SH[3] = { 21, 10, 0 }, NBIT[3] = { 11, 11, 10 };
    u32 *H = (u32 *)s->ring, prefix = 0, pmask = 0;
    for (int p = 0; p < 3; p++) {
        u32 nb = 1u << NBIT[p], sh = SH[p], m = nb - 1u;
        for (u32 b = 0; b < nb; b++) H[b] = 0;
        GB_EACH_H({ u32 key = gb_key(hv_); if ((key & pmask) == prefix) H[(key >> sh) & m]++; });
        u32 b = 0;
        for (; b < nb - 1u && k >= H[b]; b++) k -= H[b];
        prefix |= b << sh; pmask |= m << sh;
    }
    return prefix;
}
static float gb_g0(GBS *s) {                                         /* = gb_pct(all heights, 0.05) */
    s32 n = (s32)s->nfin;
    float r = 0.05f * (float)(n - 1);
    s32 lo = f2i(r);
    float fr = r - (float)lo;
    u32 k0 = gb_kth(s, (u32)lo), le = 0, k1 = 0xFFFFFFFFu;
    float a0 = gb_unkey(k0);
    if (lo + 1 >= n) return a0;
    GB_EACH_H({ u32 key = gb_key(hv_); if (key <= k0) le++; else if (key < k1) k1 = key; });
    float a1 = le > (u32)lo + 1u ? a0 : gb_unkey(k1);
    return fr >= 0.5f ? a1 - (a1 - a0) * (1.0f - fr) : a0 + (a1 - a0) * fr;
}

__attribute__((noinline)) static void gb_hpass(GBS *s) {
    u16 *D = (u16 *)s->dir;
    s->nfin = 0;
    for (s32 tj = 0; tj < s->tnz; tj++)
        for (s32 ti = 0; ti < s->tnx; ti++) {
            if (!D[tj * s->tnx + ti]) continue;
            GTile *t = gb_tile(s, ti << 4, tj << 4);
            for (int loc = 0; loc < 256; loc++) {
                float hv = GB_NONE, low = 0.0f; int km = 0;
                t->h[loc] = gb_reached(s, t, loc, &hv, &km, &low) ? hv : GB_NONE;
                if (t->h[loc] > -1e29f) s->nfin++;
            }
        }
}

/* raised component from (i, j): collect, p90, seeds -> A fill. Returns 0 on a ring/buffer error. */
__attribute__((noinline)) static int gb_comp(GBS *s, s32 si, s32 sj) {
    u32 *R = (u32 *)s->ring, *C = (u32 *)s->comp;
    float *V = (float *)s->vals;
    const float rmin = s->g0 + 100.0f;
    u32 nc = 0;
    s->rh = s->rt = 0;
    gb_tile(s, si, sj)->f[LOC(si, sj)] |= LF_SEEN;
    gb_push(s, (u32)sj * (u32)s->nx + (u32)si);
    while (s->rh != s->rt) {
        u32 p = R[s->rh]; s->rh = (s->rh + 1u) & (GB_RING - 1u);
        if (nc >= s->nraise) return 0;
        C[nc++] = p;
        s32 j = (s32)(p / (u32)s->nx), i = (s32)p - j * s->nx;
        for (int d = 0; d < 4; d++) {
            s32 i2 = i + NB[d][0], j2 = j + NB[d][1];
            GTile *t2 = gb_tile(s, i2, j2);
            if (!t2) continue;
            int l2 = LOC(i2, j2);
            if (!(t2->h[l2] > rmin) || (t2->f[l2] & LF_SEEN)) continue;
            t2->f[l2] |= LF_SEEN;
            if (!gb_push(s, (u32)j2 * (u32)s->nx + (u32)i2)) return 0;
        }
    }
    for (u32 c = 0; c < nc; c++) {
        s32 j = (s32)(C[c] / (u32)s->nx), i = (s32)C[c] - j * s->nx;
        V[c] = gb_h(s, i, j);
    }
    if (nc < 400u) return 1;
    if (!(gb_pct(V, (s32)nc, 0.9f) <= s->g0 + GB_RAISE_MAX)) return 1;
    /* seeds: the highest reached layer of every pixel at most RAISE_MAX high */
    s->rh = s->rt = 0;
    for (u32 c = 0; c < nc; c++) {
        s32 j = (s32)(C[c] / (u32)s->nx), i = (s32)C[c] - j * s->nx;
        GTile *t = gb_tile(s, i, j);
        int loc = LOC(i, j);
        if (!(t->h[loc] <= s->g0 + GB_RAISE_MAX)) continue;
        float hv = GB_NONE, low = 0.0f; int km = 0;
        gb_reached(s, t, loc, &hv, &km, &low);
        float *y; u8 *f;
        gb_lay(s, t, loc, km, &y, &f);
        if (*f & LF_A) continue;
        *f |= LF_A;
        if (!gb_push(s, NODE(km, i, j))) return 0;
    }
    /* A: raised nodes reached going down or level only (the ramp descends to the ground) */
    while (s->rh != s->rt) {
        u32 node = R[s->rh]; s->rh = (s->rh + 1u) & (GB_RING - 1u);
        u32 k = node >> 24, p = node & 0xFFFFFFu;
        s32 j = (s32)(p / (u32)s->nx), i = (s32)p - j * s->nx;
        float *yp; u8 *fp;
        GTile *t = gb_tile(s, i, j);
        if (!t || !gb_lay(s, t, LOC(i, j), (int)k, &yp, &fp)) continue;
        float y = *yp;
        for (int d = 0; d < 4; d++) {
            s32 i2 = i + NB[d][0], j2 = j + NB[d][1];
            GTile *t2 = gb_tile(s, i2, j2);
            if (!t2) continue;
            int l2 = LOC(i2, j2);
            float hv = GB_NONE, low = 0.0f; int km = 0;
            if (!gb_reached(s, t2, l2, &hv, &km, &low)) continue;
            for (int k2 = 0; k2 < t2->n[l2]; k2++) {
                float *y2; u8 *f2;
                gb_lay(s, t2, l2, k2, &y2, &f2);
                if (!(*f2 & LF_V) || (*f2 & LF_A)) continue;
                if (!(*y2 > low + 5.0f || *y2 > rmin)) continue;          /* E */
                if (*y2 > y + 5.0f) continue;
                float c = gabs(*y2 - y);
                if (c <= 30.0f || (c <= 80.0f && (*f2 & LF_S))) {
                    *f2 |= LF_A;
                    if (!gb_push(s, NODE(k2, i2, j2))) return 0;
                }
            }
        }
    }
    return 1;
}

__attribute__((noinline)) static int gb_comps(GBS *s, u32 dl) {
    u16 *D = (u16 *)s->dir;
    const float rmin = s->g0 + 100.0f;
    u32 nt = (u32)(s->tnx * s->tnz);
    for (; s->cur < nt; s->cur++) {
        if (!D[s->cur]) continue;
        s32 tj = (s32)(s->cur / (u32)s->tnx), ti = (s32)s->cur - tj * s->tnx;
        GTile *t = gb_tile(s, ti << 4, tj << 4);
        for (int loc = 0; loc < 256; loc++) {
            if (!(t->h[loc] > rmin) || (t->f[loc] & LF_SEEN)) continue;
            if (!gb_comp(s, (ti << 4) | (loc & 15), (tj << 4) | (loc >> 4))) { s->err |= 32u; return 1; }
        }
        if (gb_over(dl)) { s->cur++; return 0; }
    }
    return 1;
}

__attribute__((noinline)) static void gb_final(GBS *s) {
    u16 *D = (u16 *)s->dir;
    const float rmin = s->g0 + 100.0f;
    for (s32 q = 0; q < s->tnx * s->tnz; q++) {
        if (!D[q]) continue;
        s32 tj = q / s->tnx, ti = q - tj * s->tnx;
        GTile *t = gb_tile(s, ti << 4, tj << 4);
        for (int loc = 0; loc < 256; loc++) {
            float ha = GB_NONE, low = 0.0f; int anya = 0, anyv = 0;
            for (int k = 0; k < t->n[loc]; k++) {
                float *y; u8 *f;
                gb_lay(s, t, loc, k, &y, &f);
                if (*f & LF_A) { if (!anya || *y > ha) ha = *y; anya = 1; }
                if (*f & LF_V) { if (!anyv || *y < low) low = *y; anyv = 1; }
            }
            t->h[loc] = anya ? ha : (anyv && low <= rmin) ? low : GB_NONE;
        }
    }
}

/* 1-pixel ramp holes (walkmap.py HOLE, 2026-11-18, Arqa 17F: a riser between two stair pieces falls between pixel
   centres, h 30 -> 0 -> 50, and the ledge test refused the step). Decided on the unfilled heights: copied into the
   tiles' layer-0 array first (layers are not read after gb_final). */
static float gb_h0(GBS *s, s32 i, s32 j) {
    GTile *t = gb_tile(s, i, j);
    return t ? t->y[LOC(i, j)] : GB_NONE;
}
__attribute__((noinline)) static void gb_holes(GBS *s) {
    u16 *D = (u16 *)s->dir;
    const float hole = 25.0f;
    for (s32 q = 0; q < s->tnx * s->tnz; q++) {
        if (!D[q]) continue;
        GTile *t = gb_tile(s, (q % s->tnx) << 4, (q / s->tnx) << 4);
        for (int loc = 0; loc < 256; loc++) t->y[loc] = t->h[loc];
    }
    for (s32 q = 0; q < s->tnx * s->tnz; q++) {
        if (!D[q]) continue;
        s32 ti = (q % s->tnx) << 4, tj = (q / s->tnx) << 4;
        GTile *t = gb_tile(s, ti, tj);
        for (int loc = 0; loc < 256; loc++) {
            float h = t->y[loc];
            if (!(h > -1e29f)) continue;
            s32 i = ti | (loc & 15), j = tj | (loc >> 4);
            float a = gb_h0(s, i, j - 1), b = gb_h0(s, i, j + 1);
            if (a > -1e29f && b > -1e29f && a - h > hole && b - h > hole && gabs(b - a) <= 2.0f * hole) { t->h[loc] = (a + b) / 2.0f; continue; }
            a = gb_h0(s, i - 1, j); b = gb_h0(s, i + 1, j);
            if (a > -1e29f && b > -1e29f && a - h > hole && b - h > hole && gabs(b - a) <= 2.0f * hole) t->h[loc] = (a + b) / 2.0f;
        }
    }
}

/* walkmap.py hw: h, else the max of h at the nearest Manhattan distance 1..3, else the hero's floor */
static int gb_tile_any(GBS *s, s32 i, s32 j) {        /* a tile exists at pixel (i, j) (clipped) */
    if (i < 0) i = 0;
    if (j < 0) j = 0;
    if (i >= s->nx) i = s->nx - 1;
    if (j >= s->nz) j = s->nz - 1;
    return ((u16 *)s->dir)[(j >> 4) * s->tnx + (i >> 4)] != 0;
}
__attribute__((noinline)) static float gb_hw(GBS *s, s32 i, s32 j) {
    float v = gb_h(s, i, j);
    if (v > -1e29f) return v;
    /* no tile within 3 px (the tiles under the 4 corners of the 7 x 7 box cover it): no floor near */
    if (!gb_tile_any(s, i - 3, j - 3) && !gb_tile_any(s, i + 3, j - 3) && !gb_tile_any(s, i - 3, j + 3) &&
        !gb_tile_any(s, i + 3, j + 3)) return s->fl;
    for (s32 d = 1; d <= 3; d++) {
        float best = GB_NONE;
        for (s32 a = -d; a <= d; a++) {
            s32 b = d - (a < 0 ? -a : a);
            float w = gb_h(s, i + a, j + b);
            if (w > best) best = w;
            if (b) { w = gb_h(s, i + a, j - b); if (w > best) best = w; }
        }
        if (best > -1e29f) return best;
    }
    return s->fl;
}

static void gb_wall0(GBS *s) {
    u16 *D = (u16 *)s->dir;
    s->hmin = s->hmax = s->fl;                      /* pixels left after the spread are the hero's floor */
    for (s32 q = 0; q < s->tnx * s->tnz; q++) {
        if (!D[q]) continue;
        s32 tj = q / s->tnx, ti = q - tj * s->tnx;
        GTile *t = gb_tile(s, ti << 4, tj << 4);
        for (int loc = 0; loc < 256; loc++) {
            float h = t->h[loc];
            if (!(h > -1e29f)) continue;
            if (h < s->hmin) s->hmin = h;
            if (h > s->hmax) s->hmax = h;
        }
    }
}

__attribute__((noinline)) static int gb_walls(GBS *s, u32 dl) {
    u32 *L = (u32 *)s->at;
    const float res = GB_RES;
    for (; s->cur < s->nat; s->cur++, s->cur2 = 0) {
        if (!L[3 * s->cur + 2]) continue;
        GGeo g;
        if (!gb_geo(s, L[3 * s->cur], L[3 * s->cur + 1], &g)) { s->err |= 16u; continue; }
        for (u32 t = s->cur2; t < g.nt; t++) {
            if (!(t & 15u) && t != s->cur2 && gb_over(dl)) { s->cur2 = t; return 0; }
            float W[3][3], up, ym, y0, y1;
            int tr = gb_tri(&g, t, W, s->lo, s->hi);
            if (tr < 0) { s->err |= 64u; return 1; }     /* geometry changed mid-build: restart */
            if (!tr) continue;
            gb_tri_up(W, &up, &ym, &y0, &y1);
            if (!(y1 > s->hmin + 60.0f && y0 < s->hmax + 160.0f && gabs(up) < 0.7f && y1 - y0 >= 50.0f)) continue;
            for (int e = 0; e < 3; e++) {
                float *A = W[e], *B = W[e == 2 ? 0 : e + 1];
                for (int q = 0; q < 40; q++) {
                    float sg = (float)q / 39.0f;
                    float px = A[0] + (B[0] - A[0]) * sg, py = A[1] + (B[1] - A[1]) * sg, pz = A[2] + (B[2] - A[2]) * sg;
                    s32 ii = f2i((px - s->lo[0]) / res), jj = f2i((pz - s->lo[2]) / res);
                    if (ii < 0 || jj < 0 || ii >= s->nx || jj >= s->nz) continue;
                    /* loc is within [hmin, hmax]: points outside the band never mark; marked pixels stay marked */
                    if (py < s->hmin + 20.0f || py > s->hmax + 560.0f || gb_wall(s, ii, jj)) continue;
                    float loc = gb_hw(s, ii, jj);
                    if (py >= loc + 20.0f && py <= loc + 560.0f) gb_wall_set(s, ii, jj);
                }
            }
        }
        if (gb_over(dl)) { s->cur++; s->cur2 = 0; return 0; }
    }
    return 1;
}

/* ---- grid (tools/fpcam.py grid_upload, cell 800, origin 0 0) ---- */
#define GCELL 800.0f
static s32 gpx(GBS *s, float x) { return f2i((x - s->lo[0]) / GB_RES); }
static s32 gpz(GBS *s, float z) { return f2i((z - s->lo[2]) / GB_RES); }
static float gb_area(GBS *s, float cx, float cz, float hh, int wall) {
    s32 a0 = gpx(s, cx - hh), b0 = gpz(s, cz - hh), a1 = gpx(s, cx + hh), b1 = gpz(s, cz + hh);
    if (a0 < 0) a0 = 0;
    if (b0 < 0) b0 = 0;
    if (a1 > s->nx - 1) a1 = s->nx - 1;
    if (b1 > s->nz - 1) b1 = s->nz - 1;
    if (a1 < a0 || b1 < b0) return 0.0f;
    if (!wall) {                                     /* no tile under the window: no floor */
        int any = 0;
        for (s32 tj = b0 >> 4; tj <= b1 >> 4 && !any; tj++)
            for (s32 ti = a0 >> 4; ti <= a1 >> 4; ti++)
                if (((u16 *)s->dir)[tj * s->tnx + ti]) { any = 1; break; }
        if (!any) return 0.0f;
    }
    s32 c = 0;
    for (s32 j = b0; j <= b1; j++)
        for (s32 i = a0; i <= a1; i++)
            c += wall ? gb_wall(s, i, j) : (gb_h(s, i, j) > -1e29f);
    return (float)c / (float)((a1 - a0 + 1) * (b1 - b0 + 1));
}
static int gb_in(GBS *s, s32 i, s32 j) { return i >= 0 && j >= 0 && i < s->nx && j < s->nz; }
/* wall pixels on the border of the window (cx +- hh, cz +- hh): walls crossing the cell, not an object inside it */
static int gb_border_wall(GBS *s, float cx, float cz, float hh) {
    s32 a0 = gpx(s, cx - hh), b0 = gpz(s, cz - hh), a1 = gpx(s, cx + hh), b1 = gpz(s, cz + hh);
    if (a0 < 0) a0 = 0;
    if (b0 < 0) b0 = 0;
    if (a1 > s->nx - 1) a1 = s->nx - 1;
    if (b1 > s->nz - 1) b1 = s->nz - 1;
    for (s32 j = b0; j <= b1; j++)
        for (s32 i = a0; i <= a1; i++)
            if ((i == a0 || i == a1 || j == b0 || j == b1) && gb_wall(s, i, j)) return 1;
    return 0;
}
/* walls: the centre lane OR a lane 60 to either side must be clear (GRID_VER 25, Abyss 44 Cocytus 10F: a diagonal
   stepped block on a 4-cell corner, its sheer sides' tips 30-60 over both centre lines, split the room). A wall
   across the edge blocks every lane; only a corner grazing the line is passed (the glide clips it by <= 60). */
__attribute__((noinline)) static int gb_lane_clear(GBS *s, float x0, float z0, float x1, float z1, float off) {
    float dx = x1 - x0, dz = z1 - z0, n = ee_sqrt(dx * dx + dz * dz);
    float ox = n > 1.0f ? -dz / n * off : 0.0f, oz = n > 1.0f ? dx / n * off : 0.0f;
    for (int k = 0; k < 40; k++) {
        float t = 0.3f + 0.4f * (float)k / 39.0f;
        s32 i = gpx(s, x0 + dx * t + ox), j = gpz(s, z0 + dz * t + oz);
        if (gb_in(s, i, j) && gb_wall(s, i, j)) return 0;
    }
    return 1;
}
__attribute__((noinline)) static int gb_seg_clear(GBS *s, float x0, float z0, float x1, float z1) {
    if (!gb_lane_clear(s, x0, z0, x1, z1, 0.0f) && !gb_lane_clear(s, x0, z0, x1, z1, 60.0f) &&
        !gb_lane_clear(s, x0, z0, x1, z1, -60.0f)) return 0;
    int have = 0; float prev = 0.0f;
    for (int k = 0; k <= 80; k++) {
        float t = (float)k / 80.0f;
        s32 i = gpx(s, x0 + (x1 - x0) * t), j = gpz(s, z0 + (z1 - z0) * t);
        float y = gb_in(s, i, j) ? gb_h(s, i, j) : GB_NONE;
        if (y > -1e29f) {
            /* 48 (was 25): Harabah 165F stepped platform, risers 43.5 / 24 / 24 / 24 / 16, flat treads, no ramp */
            if (have && gabs(y - prev) > 48.0f) return 0;
            prev = y; have = 1;
        }
    }
    return 1;
}
#define WX(i) (GCELL * (float)(w->i0 + (i)))
#define WZ(j) (GCELL * (float)(w->j0 + (j)))

static int gb_chest_near(GWork *w, float x, float z, float *fx, float *fz) {
    for (s32 k = 0; k < w->nch; k++)
        if (gabs(w->ch[k][0] - x) < 150.0f && gabs(w->ch[k][1] - z) < 150.0f) {
            *fx = w->ch[k][2]; *fz = w->ch[k][3]; return 1;
        }
    *fx = *fz = 0.0f;
    return 0;
}
/* a Terminal quad needs a Terminal model on it (2026-11-24, Yabbashah 110F: a centred square check quad 0x3404 with
 * no model at all, a fixed chest spot whose chest was taken in the save, became a blocked Terminal cell) */
static int gb_model_near(GWork *w, float x, float z) {
    for (s32 k = 0; k < w->nom; k++)
        if (gabs(w->om[k][0] - x) < 150.0f && gabs(w->om[k][1] - z) < 150.0f) return 1;
    return 0;
}
static void gb_chests(GWork *w, u32 tbl) {          /* fpcam.py chest_models + other_models */
    w->nch = 0; w->nom = 0;
    u32 o = RD32(tbl + 3 * 4);
    for (u32 k = 0; ptr_ok(o) && k < 64; k++) {
        u32 md = RD32(o + 0x128), shown = RD32(o + 0x28);
        o = RD32(o + 0xF8);
        if (!ptr_ok(md)) continue;
        int isbox = 0;
        {
            u32 c0 = RD32(md + 0xDC), l0 = ptr_ok(c0) ? RD32(c0 + 8) : 0, g0 = ptr_ok(l0) ? RD32(l0 - 0x40 + 0x18) : 0;
            u32 m0 = ptr_ok(g0) ? RD32(g0 + 0x20) : 0, t0 = ptr_ok(m0) && ptr_ok(RD32(m0)) ? RD32(RD32(m0)) : 0;
            if (ptr_ok(t0) && *(volatile char *)(t0 + 0x10) == 'i' && *(volatile char *)(t0 + 0x14) == '_' &&
                *(volatile char *)(t0 + 0x15) == 'b') isbox = 1;
        }
        if (!isbox && w->nom < 16) { w->om[w->nom][0] = RDF(md + 0x30); w->om[w->nom][1] = RDF(md + 0x38); w->nom++; }
        if (!shown) continue;
        u32 cl = RD32(md + 0xDC);
        if (!ptr_ok(cl)) continue;
        u32 l = RD32(cl + 8);
        if (!ptr_ok(l)) continue;
        u32 g = RD32(l - 0x40 + 0x18);
        if (!ptr_ok(g) || !ptr_ok(RD32(g + 0x20)) || !ptr_ok(RD32(RD32(g + 0x20)))) continue;
        u32 tx = RD32(RD32(RD32(g + 0x20)));
        if (!ptr_ok(tx)) continue;
        static const char ib[8] = { 'i', 't', 'e', 'm', '_', 'b', 'o', 'x' };
        int m = 1;
        for (int c = 0; c < 8; c++) if (*(volatile char *)(tx + 0x10 + c) != ib[c]) m = 0;
        if (!m || w->nch >= 64) continue;
        float fx = RDF(md + 0x20), fz = RDF(md + 0x28), n = ee_sqrt(fx * fx + fz * fz);
        float *c = w->ch[w->nch++];
        c[0] = RDF(md + 0x30); c[1] = RDF(md + 0x38);
        if (n > 0.1f) { c[2] = fx / n; c[3] = fz / n; } else c[2] = c[3] = 0.0f;
    }
}
static int gb_cq_has(GWork *w, u32 id) {
    for (s32 k = 0; k < w->ncq; k++) if (w->cq[k] == (u16)id) return 1;
    return 0;
}
static void gb_cq_add(GWork *w, u32 id) { if (!gb_cq_has(w, id) && w->ncq < 16) w->cq[w->ncq++] = (u16)id; }

/* returns 1 = written, 0 = refused (chest rebuild lost cells), -1 = map changed */
__attribute__((noinline)) static int gb_grid(GBS *s) {
    GWork *w = (GWork *)s->gw;
    const float cell = GCELL;
    float hi0 = s->lo[0] + (float)s->nx * GB_RES, hi2 = s->lo[2] + (float)s->nz * GB_RES;
    w->i0 = gb_ifloor(s->lo[0] / cell); w->j0 = gb_ifloor(s->lo[2] / cell);
    s32 i1 = gb_iceil(hi0 / cell), j1 = gb_iceil(hi2 / cell);
    s32 nx = i1 - w->i0 + 1, nz = j1 - w->j0 + 1;
    if (nx > GMAX) nx = GMAX;
    if (nz > GMAX) nz = GMAX;
    w->nx = nx; w->nz = nz;
    for (s32 c = 0; c < 4096; c++) { w->walk[c] = 0; w->inter[c] = 0; w->flags[c] = 0; }
    for (s32 j = 0; j < nz; j++)
        for (s32 i = 0; i < nx; i++) {
            s32 c = j * nx + i;
            w->af[c] = gb_area(s, WX(i), WZ(j), cell * 0.25f, 0);
            w->aw[c] = w->af[c] >= 0.6f ? gb_area(s, WX(i), WZ(j), cell * 0.15f, 1) : -1.0f;
            w->walk[c] = w->af[c] >= 0.6f && w->aw[c] < 0.02f;
        }
    u32 mgr = RD32(FLD_MGR_PTR), tbl = ptr_ok(mgr) ? RD32(mgr + 8) : 0;
    if (!ptr_ok(tbl)) return -1;
    /* interact cells: category-16 check objects */
    u32 o = RD32(tbl + 16 * 4);
    for (u32 n = 0; ptr_ok(o) && n < 64; n++, o = RD32(o + 0xF8)) {
        float qx = RDF(o + 0x100), qz = RDF(o + 0x108);
        if (!fin(qx, 1e6f) || !fin(qz, 1e6f)) continue;
        s32 qi = gb_round((qx - WX(0)) / cell), qj = gb_round((qz - WZ(0)) / cell);
        if (qi >= 0 && qi < nx && qj >= 0 && qj < nz && gabs(qx - WX(qi)) < cell * 0.4f &&
            gabs(qz - WZ(qj)) < cell * 0.4f && gb_area(s, WX(qi), WZ(qj), cell * 0.25f, 0) >= 0.6f &&
            gb_area(s, qx, qz, 40.0f, 1) >= 0.05f)
            w->inter[qj * nx + qi] = w->walk[qj * nx + qi] = 1;
        /* (2026-12-07, Tziah 162F) only with something standing there: random floors keep EMPTY chest spots as
           category-16 objects (ids 0x4000.., paired 17/18, no mesh); one under the arrival point made the start
           cell 0x400, Cross glided and pressed -> ally talk (Akihiko). A real chest / teleporter mesh is part of the
           rasterised geometry (wall pixels at the point: chest 0.40 within 40, empty spots 0.00); an opened chest's
           mesh goes too (rebuild after field_tbox*) */
    }
    /* never start inside a blocked cell */
    w->pm = 0; w->ppi = w->ppj = -9999;
    u32 pobj = RD32(tbl + 4);
    if (ptr_ok(pobj) && (RD32(pobj) >> 10) == 1u) {
        u32 pm = RD32(pobj + 0x128);
        if (pm) {
            w->pm = 1;
            if (ptr_ok(pm)) {
                float ppx = RDF(pm + 0x30), ppz = RDF(pm + 0x38);
                w->ppi = gb_round((ppx - WX(0)) / cell); w->ppj = gb_round((ppz - WZ(0)) / cell);
                if (w->ppi >= 0 && w->ppi < nx && w->ppj >= 0 && w->ppj < nz &&
                    gb_area(s, WX(w->ppi), WZ(w->ppj), cell * 0.25f, 0) >= 0.6f)
                    w->walk[w->ppj * nx + w->ppi] = 1;
            }
        }
    }
    /* category-13 quads: triggers, stairs strips, Terminals, chest quads */
    gb_chests(w, tbl);
    w->ncq = 0;
    for (u32 k = 0; k < 16; k++)
        if (s->cq_sig[k] == s->sig && s->cq_n[k]) {
            for (u32 q = 0; q < s->cq_n[k] && q < 16; q++) w->cq[w->ncq++] = s->cq_id[k][q];
            break;
        }
    w->ntr = w->ndg = w->ntm = w->ncp = 0;
    o = RD32(tbl + 13 * 4);
    for (u32 n = 0; ptr_ok(o) && w->ntr + w->ndg + w->ntm < 64 && n < 256; n++) {
        u32 oid = RD32(o);
        float xs[4], zs[4], qy = 0.0f;
        for (int k = 0; k < 4; k++) {
            xs[k] = RDF(o + 0x11C + 12 * k); zs[k] = RDF(o + 0x11C + 12 * k + 8); qy += 0.25f * RDF(o + 0x11C + 12 * k + 4);
        }
        o = RD32(o + 0xF8);
        int bad = 0;
        for (int k = 0; k < 4; k++) if (!fin(xs[k], 1e6f) || !fin(zs[k], 1e6f)) bad = 1;
        if (bad) continue;
        float ux = xs[1] - xs[0], uz = zs[1] - zs[0], vx = xs[2] - xs[0], vz = zs[2] - zs[0];
        float lu = ee_sqrt(ux * ux + uz * uz), lv = ee_sqrt(vx * vx + vz * vz);
        if (lu < lv) { float t = ux; ux = vx; vx = t; t = uz; uz = vz; vz = t; t = lu; lu = lv; lv = t; }
        float mn = gabs(ux) < gabs(uz) ? gabs(ux) : gabs(uz);
        /* straight stairs strips (Harabah 165F 2026-11-24: spiral stairs, two axis-aligned check quads 333 x 175 /
           334 x 160 at y ~120): stairs proportions, short side < 200 (Terminals / chests are squares) and RAISED more
           than 50 above the ground (every stairs strip so far sits 74..127 up; event lines / doors lie at y ~3) */
        /* long side > 250 (Harabah strips 333 / 297 long: a later floor's 297 x 191 missed the first bound of 300) */
        /* short side up to 250 if clearly oblong (Harabah 171F 2026-11-29: 303 x 223 / 296 x 218 at y ~135 missed the
           200 bound: plain exit, Up walked past the stairs); Terminals / chest quads stay out (near-square, on the ground) */
        int straight = !(mn / lu > 0.26f) && lu > 250.0f && lu < 900.0f && lv >= 90.0f && lv < 250.0f &&
                       lu >= 1.25f * lv && qy > s->g0 + 50.0f;
        if (lu > 1.0f && lv > 1.0f && (mn / lu > 0.26f || straight)) {
            /* short side >= 90: Thebel 190, Arqa 184, Yabbashah 112 (85F id 0x3400 495 x 112, 2026-11-24);
               Thebel 5F tutorial line 1150 x 65 stays out */
            if ((straight || (lu > 300.0f && lu < 900.0f && lv >= 90.0f)) && w->ndg < 64) {
                float *d = w->dg[w->ndg++];
                d[0] = (xs[0] + xs[1] + xs[2] + xs[3]) / 4.0f; d[1] = (zs[0] + zs[1] + zs[2] + zs[3]) / 4.0f;
                d[2] = ux / lu; d[3] = uz / lu; d[4] = vx / lv; d[5] = vz / lv; d[6] = lu;
            }
            continue;
        }
        float tcx = (xs[0] + xs[1] + xs[2] + xs[3]) / 4.0f, tcz = (zs[0] + zs[1] + zs[2] + zs[3]) / 4.0f;
        s32 ti = gb_round((tcx - WX(0)) / cell), tj = gb_round((tcz - WZ(0)) / cell);
        float fx, fz;
        int sz = lv > 200.0f && lv <= lu && lu < 600.0f;
        int centred = gabs(tcx - WX(ti)) < cell * 0.25f && gabs(tcz - WZ(tj)) < cell * 0.25f;
        int inr = ti >= 0 && ti < nx && tj >= 0 && tj < nz;
        int chest = gb_chest_near(w, tcx, tcz, &fx, &fz);
        if (sz && centred && inr && chest) {
            w->inter[tj * nx + ti] = w->walk[tj * nx + ti] = 1;
            gb_cq_add(w, oid);
            if (w->ncp < 64) {
                float *c = w->cp[w->ncp++];
                c[0] = tcx; c[1] = tcz; c[2] = lv / 2.0f - 40.0f < 160.0f ? lv / 2.0f - 40.0f : 160.0f; c[3] = fx; c[4] = fz;
            }
        } else if (sz && chest) {
            gb_cq_add(w, oid);
            if (w->ncp < 64) {
                float *c = w->cp[w->ncp++];
                c[0] = tcx; c[1] = tcz; c[2] = lv / 2.0f - 40.0f < 160.0f ? lv / 2.0f - 40.0f : 160.0f; c[3] = fx; c[4] = fz;
            }
        } else if (gb_cq_has(w, oid)) {
            /* opened chest quad: not a Terminal / trigger */
        } else if (sz && centred && inr && gb_model_near(w, tcx, tcz)) {
            w->tm[w->ntm][0] = ti; w->tm[w->ntm][1] = tj; w->ntm++;
        } else if (sz && centred && inr) {
            /* Terminal-sized check quad with no model: an emptied chest spot, walk over it (fpcam.py same rule) */
        } else {
            float *r = w->tr[w->ntr++];
            r[0] = r[2] = xs[0]; r[1] = r[3] = zs[0];
            for (int k = 1; k < 4; k++) {
                if (xs[k] < r[0]) r[0] = xs[k];
                if (zs[k] < r[1]) r[1] = zs[k];
                if (xs[k] > r[2]) r[2] = xs[k];
                if (zs[k] > r[3]) r[3] = zs[k];
            }
        }
    }
    /* stairs footprints */
    for (s32 q = 0; q < w->ndg; q++) {
        float *d = w->dg[q];
        s32 fi = gb_round((d[0] - WX(0)) / cell), fj = gb_round((d[1] - WZ(0)) / cell);
        if (fi >= 0 && fi < nx && fj >= 0 && fj < nz && w->walk[fj * nx + fi]) {
            for (int sg = 0; sg < 2; sg++) {
                float m = sg ? -0.5f * cell : 0.5f * cell;
                s32 ci = gb_round((d[0] + d[4] * m - WX(0)) / cell), cj = gb_round((d[1] + d[5] * m - WZ(0)) / cell);
                if (ci >= 0 && ci < nx && cj >= 0 && cj < nz && !w->walk[cj * nx + ci]) { fi = ci; fj = cj; break; }
            }
        }
        s32 nc = 0;
        w->fc[q][nc][0] = fi; w->fc[q][nc][1] = fj; nc++;
        for (s32 j = fj - 2 < 0 ? 0 : fj - 2; j < (fj + 3 < nz ? fj + 3 : nz); j++)
            for (s32 i = fi - 2 < 0 ? 0 : fi - 2; i < (fi + 3 < nx ? fi + 3 : nx); i++) {
                float dx = WX(i) - d[0], dz = WZ(j) - d[1];
                if (gabs(dx * d[4] + dz * d[5]) < cell * 0.3f && gabs(dx * d[2] + dz * d[3]) < d[6] / 2.0f + cell * 0.6f) {
                    int dup = 0;
                    for (s32 e = 0; e < nc; e++) if (w->fc[q][e][0] == i && w->fc[q][e][1] == j) dup = 1;
                    if (!dup && nc < 26) { w->fc[q][nc][0] = i; w->fc[q][nc][1] = j; nc++; }
                }
            }
        w->nfc[q] = nc;
        for (s32 e = 0; e < nc; e++) {
            s32 i = w->fc[q][e][0], j = w->fc[q][e][1];
            if (i >= 0 && i < nx && j >= 0 && j < nz && !(w->pm && i == w->ppi && j == w->ppj)) w->walk[j * nx + i] = 0;
        }
    }
    for (s32 q = 0; q < w->ntm; q++) w->walk[w->tm[q][1] * nx + w->tm[q][0]] = 0;
    /* stand-point offsets (2026-11-24, Tziah 142F: a 1.5-cell room put its outside corner ON a cell centre, the only
       link between a corridor and the rest of the floor): a mostly-floor cell whose centre window holds walls that
       cross its border (room walls, not an object) and no check object / model within 0.6 cell takes the first clear
       point 0.25 cell away (axes, then diagonals): walkable there; fpcam.c stands the hero on it (table OFS_ADDR) */
    w->nof = 0;
    for (s32 c = 0; c < 4096; c++) w->oi[c] = 0;
    for (s32 j = 0; j < nz; j++)
        for (s32 i = 0; i < nx; i++) {
            s32 c = j * nx + i;
            if (w->walk[c] || w->af[c] < 0.6f || w->aw[c] < 0.02f || w->nof >= 64) continue;
            int skip = 0;
            for (s32 q = 0; q < w->ntm; q++) if (w->tm[q][0] == i && w->tm[q][1] == j) skip = 1;
            for (s32 q = 0; q < w->ndg && !skip; q++)
                for (s32 e = 0; e < w->nfc[q]; e++) if (w->fc[q][e][0] == i && w->fc[q][e][1] == j) skip = 1;
            float x0 = WX(i), z0 = WZ(j), r6 = cell * 0.6f;
            if (skip || !gb_border_wall(s, x0, z0, cell * 0.15f)) continue;
            for (s32 k = 0; k < w->nch && !skip; k++) if (gabs(w->ch[k][0] - x0) < r6 && gabs(w->ch[k][1] - z0) < r6) skip = 1;
            for (s32 k = 0; k < w->nom && !skip; k++) if (gabs(w->om[k][0] - x0) < r6 && gabs(w->om[k][1] - z0) < r6) skip = 1;
            u32 ob = RD32(tbl + 16 * 4);
            for (u32 n = 0; ptr_ok(ob) && n < 64 && !skip; n++, ob = RD32(ob + 0xF8))
                if (gabs(RDF(ob + 0x100) - x0) < r6 && gabs(RDF(ob + 0x108) - z0) < r6) skip = 1;
            if (skip) continue;
            static const float OD[8][2] = { { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 }, { 1, 1 }, { 1, -1 }, { -1, 1 }, { -1, -1 } };
            for (int k = 0; k < 8; k++) {
                float x = x0 + OD[k][0] * cell * 0.25f, z = z0 + OD[k][1] * cell * 0.25f;
                if (gb_area(s, x, z, cell * 0.25f, 0) >= 0.6f && gb_area(s, x, z, cell * 0.15f, 1) < 0.02f) {
                    w->of[w->nof][0] = x - x0; w->of[w->nof][1] = z - z0;
                    w->oij[w->nof][0] = i; w->oij[w->nof][1] = j;
                    w->nof++; w->oi[c] = (unsigned char)w->nof; w->walk[c] = 1;
                    break;
                }
            }
        }
#define OX(i, j) (WX(i) + (w->oi[(j) * nx + (i)] ? w->of[w->oi[(j) * nx + (i)] - 1][0] : 0.0f))
#define OZ(i, j) (WZ(j) + (w->oi[(j) * nx + (i)] ? w->of[w->oi[(j) * nx + (i)] - 1][1] : 0.0f))
    /* edges + exits */
    static const s32 ED[4][3] = { { 2, 1, 0 }, { 4, 0, 1 }, { 8, -1, 0 }, { 16, 0, -1 } };
    u32 nexit = 0, nwalk = 0;
    for (s32 j = 0; j < nz; j++)
        for (s32 i = 0; i < nx; i++) {
            if (!w->walk[j * nx + i]) continue;
            nwalk++;
            u32 f = 1;
            for (int e = 0; e < 4; e++) {
                s32 ii = i + ED[e][1], jj = j + ED[e][2];
                if (ii >= 0 && ii < nx && jj >= 0 && jj < nz && w->walk[jj * nx + ii] &&
                    gb_seg_clear(s, OX(i, j), OZ(i, j), OX(ii, jj), OZ(ii, jj))) { f |= (u32)ED[e][0]; continue; }
                for (s32 r = 0; r < w->ntr; r++) {
                    float *t = w->tr[r];
                    int hit = 0;
                    for (int k = 0; k < 40 && !hit; k++) {
                        float tt = 0.05f + 0.95f * (float)k / 39.0f;
                        float x = WX(i) + (float)ED[e][1] * cell * tt, z = WZ(j) + (float)ED[e][2] * cell * tt;
                        if (t[0] - 20.0f <= x && x <= t[2] + 20.0f && t[1] - 20.0f <= z && z <= t[3] + 20.0f) hit = 1;
                    }
                    if (hit) { f |= (u32)ED[e][0] << 4; nexit++; break; }
                }
            }
            w->flags[j * nx + i] = (u16)f;
        }
    /* guided exits toward the stairs footprints */
    u32 nguide = 0;
    for (s32 q = 0; q < w->ndg; q++) {
        float *d = w->dg[q];
        for (s32 e0 = 0; e0 < w->nfc[q]; e0++) {
            s32 fi = w->fc[q][e0][0], fj = w->fc[q][e0][1];
            for (int e = 0; e < 4; e++) {
                s32 di = ED[e][1], dj = ED[e][2], ci = fi - di, cj = fj - dj;
                int inc = 0;
                for (s32 e1 = 0; e1 < w->nfc[q]; e1++) if (w->fc[q][e1][0] == ci && w->fc[q][e1][1] == cj) inc = 1;
                if (inc || !(ci >= 0 && ci < nx && cj >= 0 && cj < nz) || !w->walk[cj * nx + ci]) continue;
                if (gabs((WX(ci) - d[0]) * d[4] + (WZ(cj) - d[1]) * d[5]) < cell * 0.3f) continue;
                float ex = (WX(ci) + WX(fi)) / 2.0f, ez = (WZ(cj) + WZ(fj)) / 2.0f;
                s32 wl = 0;
                for (int k = 0; k < 19; k++) {
                    float t = (-0.45f + 0.9f * (float)k / 18.0f) * cell;
                    s32 a = gpx(s, ex + (di ? 0.0f : t)), b = gpz(s, ez + (di ? t : 0.0f));
                    if (!(a >= 0 && a < s->nx && b >= 0 && b < s->nz)) { wl++; continue; }
                    int any = 0;
                    for (s32 bb = b - 1 < 0 ? 0 : b - 1; bb <= b + 1 && bb < s->nz; bb++)
                        for (s32 aa = a - 1 < 0 ? 0 : a - 1; aa <= a + 1 && aa < s->nx; aa++)
                            if (gb_wall(s, aa, bb)) any = 1;
                    wl += any;
                }
                if ((float)wl > 19.0f * 0.5f) continue;
                w->flags[cj * nx + ci] |= (u16)(((u32)ED[e][0] << 4) | 0x800u);
                nguide++;
            }
        }
    }
    /* Abyss pits (2026-12-06, Malebolge 1F: the way down is a square check quad 643 x 641 at floor height centred on
       the corner of 4 cells; entering it drops to the next floor at once). Up from one of those cells toward another
       one = guided exit into the pit (user: Up once more, like Tartarus' stairs): the open edge becomes exit + 0x800,
       fpcam.c guided_exit glides in. Abyss fields only = ABYSS_ON (fpcam gate, real field id 41-47); FLD_MGR +0 was
       wrong: 71 on Malebolge 7F, the safe floor with the save point (2026-12-07). fpcam.py same rule */
    {
        for (s32 r = 0; ABYSS_ON == 1u && r < w->ntr; r++) {
            float *t = w->tr[r], qw = t[2] - t[0], qh = t[3] - t[1];
            /* 400 (was 450): Abyss 44 Cocytus 10F pit 445 x 444 (2026-12-08); the 376 x 364 pad sits on a cell centre */
            if (!(qw > 400.0f && qw < 900.0f && qh > 400.0f && qh < 900.0f)) continue;
            if (gabs(qw - qh) > 0.2f * (qw > qh ? qw : qh)) continue;
            float fi = ((t[0] + t[2]) * 0.5f - WX(0)) / cell, fj = ((t[1] + t[3]) * 0.5f - WZ(0)) / cell;
            if (!(fi >= 0.0f && fj >= 0.0f && fi < (float)nx && fj < (float)nz)) continue;
            s32 i0 = f2i(fi), j0 = f2i(fj);
            if (gabs(fi - (float)i0 - 0.5f) > 0.15f || gabs(fj - (float)j0 - 0.5f) > 0.15f) continue;
            for (s32 c = 0; c < 4; c++) {
                s32 i = i0 + (c & 1), j = j0 + (c >> 1);
                if (i >= nx || j >= nz || !w->walk[j * nx + i]) continue;
                u32 bx = (c & 1) ? 8u : 2u, bz = (c >> 1) ? 16u : 4u;   /* toward the other column / row */
                u16 *f = &w->flags[j * nx + i];
                if (*f & bx) { *f = (u16)((*f & ~bx) | (bx << 4) | 0x800u); nguide++; }
                if (*f & bz) { *f = (u16)((*f & ~bz) | (bz << 4) | 0x800u); nguide++; }
            }
        }
    }
    /* object / interact cells, Terminals */
    u32 nobj = 0, ninter = 0;
    for (s32 j = 0; j < nz; j++)
        for (s32 i = 0; i < nx; i++) {
            float c = w->aw[j * nx + i];
            if (!w->walk[j * nx + i] && w->af[j * nx + i] >= 0.6f && c >= 0.02f && c < 0.6f) {
                w->flags[j * nx + i] |= 0x200u; nobj++;
            }
            if (w->inter[j * nx + i]) { w->flags[j * nx + i] |= 0x400u; ninter++; }
        }
    for (s32 q = 0; q < w->ntm; q++) {
        u16 *f = &w->flags[w->tm[q][1] * nx + w->tm[q][0]];
        *f = (u16)((*f & 0xFFFEu) | 0x1000u);
    }
    /* a closed off-centre chest on an edge blocks that edge */
    for (s32 q = 0; q < w->ncp; q++) {
        float fi = (w->cp[q][0] - WX(0)) / cell, fj = (w->cp[q][1] - WZ(0)) / cell;
        for (int ax = 0; ax < 2; ax++) {
            float fa = ax ? fj : fi, fb = ax ? fi : fj;
            float fr = fa - gb_floor(fa);
            if (!(gabs(fb - (float)gb_round(fb)) < 0.25f && fr > 0.25f && fr < 0.75f)) continue;
            s32 a0 = gb_ifloor(fa), b = gb_round(fb);
            s32 i0 = ax ? b : a0, j0 = ax ? a0 : b, i1 = ax ? b : a0 + 1, j1 = ax ? a0 + 1 : b;
            u16 lob = ax ? 4 : 2, hib = ax ? 16 : 8;
            if (i0 >= 0 && i0 < nx && j0 >= 0 && j0 < nz) w->flags[j0 * nx + i0] &= (u16)~lob;
            if (i1 >= 0 && i1 < nx && j1 >= 0 && j1 < nz) w->flags[j1 * nx + i1] &= (u16)~hib;
        }
    }
    /* chest quads of this map, kept across rebuilds */
    if (w->ncq) {
        u32 k = 0;
        while (k < 16 && s->cq_sig[k] != s->sig) k++;
        if (k == 16) { k = s->cq_next % 16u; s->cq_next++; s->cq_sig[k] = s->sig; }
        s->cq_n[k] = (u32)w->ncq;
        for (s32 q = 0; q < w->ncq; q++) s->cq_id[k][q] = w->cq[q];
    }
    if (map_sig() != s->sig) return -1;
    /* heights along the grid lines */
    for (s32 j = 0; j < nz; j++)
        for (s32 i = 0; i < nx; i++)
            for (int line = 0; line < 2; line++)
                for (int k = 0; k < 8; k++) {
                    float x = WX(i) + (line == 0 ? cell * (float)k / 8.0f : 0.0f);
                    float z = WZ(j) + (line == 1 ? cell * (float)k / 8.0f : 0.0f);
                    s32 a = gpx(s, x), b = gpz(s, z);
                    short hv = HNONE;
                    if (a >= 0 && a < s->nx && b >= 0 && b < s->nz) {
                        float v = gb_h(s, a, b);
                        if (!(v > -1e29f)) {
                            for (s32 bb = b - 1 < 0 ? 0 : b - 1; bb <= b + 1 && bb < s->nz; bb++)
                                for (s32 aa = a - 1 < 0 ? 0 : a - 1; aa <= a + 1 && aa < s->nx; aa++) {
                                    float u = gb_h(s, aa, bb);
                                    if (u > v) v = u;
                                }
                        }
                        if (v > -1e29f) hv = (short)gb_round(v);
                    }
                    w->hv[(j * nx + i) * 16 + line * 8 + k] = hv;
                }
    s->nwalk = nwalk; s->nexit = nexit; s->nguide = nguide; s->nobj = nobj; s->ninter = ninter;
    s->nterm = (u32)w->ntm; s->ntrig = (u32)w->ntr; s->ndiag = (u32)w->ndg; s->ncp = (u32)w->ncp;
    /* chest rebuild: a grid that loses walkable cells is refused (the opened chest's model lingers) */
    Grid *g = GR;
    s->lost = 0;
    if (s->rebuild && g->magic == GMAGIC && g->sig == s->sig && g->nx > 0 && g->nz > 0 && g->nx <= GMAX && g->nz <= GMAX) {
        for (s32 k = 0; k < g->nx * g->nz; k++) {
            if (!(g->f[k] & 1u)) continue;
            s32 ox = gb_round(g->ox + g->cell * (float)(k % g->nx)), oz = gb_round(g->oz + g->cell * (float)(k / g->nx));
            s32 i = gb_round(((float)ox - WX(0)) / cell), j = gb_round(((float)oz - WZ(0)) / cell);
            if (!(i >= 0 && i < nx && j >= 0 && j < nz && (w->flags[j * nx + i] & 1u) &&
                  gb_round(WX(i)) == ox && gb_round(WZ(j)) == oz)) s->lost++;
        }
        if (s->lost && s->retries < 15u) return 0;
    }
    /* upload: heights, grid (snap), chest points, grid on */
    Heights *hg = HG;
    hg->magic = 0;
    if (16 + nx * nz * 32 <= 0x01F30000 - (s32)HGT_ADDR) {
        hg->sig = s->sig; hg->nx = nx; hg->nz = nz;
        for (s32 c = 0; c < nx * nz * 16; c++) hg->h[c] = w->hv[c];
        hg->magic = HMAGIC;
    }
    g->smagic = 0;
    g->magic = 0;
    CellOfs *co = (CellOfs *)OFS_ADDR;               /* stand-point offsets (fpcam.c cell_pos) */
    co->magic = 0;
    co->sig = s->sig; co->n = (u32)w->nof;
    for (s32 q = 0; q < w->nof; q++) {
        co->e[q].i = (short)w->oij[q][0]; co->e[q].j = (short)w->oij[q][1];
        co->e[q].dx = w->of[q][0]; co->e[q].dz = w->of[q][1];
    }
    co->magic = OFS_MAGIC;
    g->nx = nx; g->nz = nz; g->ox = WX(0); g->oz = WZ(0); g->cell = cell; g->sig = s->sig; g->pad = GRID_VER;
    for (s32 c = 0; c < GMAX * GMAX; c++) g->f[c] = c < nx * nz ? w->flags[c] : 0;
    g->magic = GMAGIC;
    ChestPts *cp = (ChestPts *)CHPT_ADDR;
    cp->magic = 0;
    cp->sig = s->sig;
    cp->n = (u32)(w->ncp < 16 ? w->ncp : 16);
    for (u32 q = 0; q < cp->n; q++) for (int k = 0; k < 5; k++) cp->p[q][k] = w->cp[q][k];
    cp->magic = CHPT_MAGIC;
    cfg.grid_on = 1;
    return 1;
}

/* ---- driver ---- */
static void gb_abort(GBS *s, u32 why) {
    gb_free_all(s);
    if (why) {
        s->fails++; s->last_err = why | (s->phase << 16);
        u32 *e = s->elog[s->elog_n & 7u], fld = RD32(0x0086AFC0u);
        e[0] = s->last_err; e[1] = s->sig; e[2] = (RD32(0x0083679Cu) << 16) | ((fld & 0xFFu) << 8) | ((fld >> 16) & 0xFFu);
        s->elog_n++;
        /* 2026-12-08: a failed build restarted on the next pad read, every ~2 s for good (issue #2: fps down, the
           heap never got a breath). Wait ~1 s; battle / map-change aborts (0x1000 / 0x2000) are not failures */
        if (why != 0x1000u && why != 0x2000u) s->retry_wait = 60u;
    }
    s->phase = GB_IDLE;
}

/* hero clump + clumps of every field object's model (+ party / Shadow weapons): never map geometry */
__attribute__((noinline)) static void gb_objs(GBS *s, u32 tbl, u32 model) {
    s->pclump = RD32(model + 0xDC);
    s->nobjc = 0;
    for (u32 cat = 0; cat < 22; cat++) {
        u32 o = RD32(tbl + 4 * cat);
        for (u32 n = 0; ptr_ok(o) && n < 128; n++, o = RD32(o + 0xF8)) {
            u32 md = RD32(o + 0x128);
            if (!ptr_ok(md)) continue;
            u32 c = RD32(md + 0xDC);
            if (ptr_ok(c) && s->nobjc < 256) s->objc[s->nobjc++] = c;
            if (cat == 1) {
                u32 wp = RD32(md + 0x3B8);
                if (ptr_ok(wp) && ptr_ok(RD32(wp + 0xDC)) && s->nobjc < 256) s->objc[s->nobjc++] = RD32(wp + 0xDC);
            }
        }
    }
}
static int gb_start(GBS *s, u32 sig, u32 rebuild) {
    u32 mgr = RD32(FLD_MGR_PTR), tbl = ptr_ok(mgr) ? RD32(mgr + 8) : 0;
    if (!ptr_ok(tbl)) return 0;
    u32 obj = RD32(tbl + 4), model = ptr_ok(obj) ? RD32(obj + 0x128) : 0;
    if (!ptr_ok(model)) return 0;
    s->P[0] = RDF(model + 0x30); s->P[1] = RDF(model + 0x34); s->P[2] = RDF(model + 0x38);
    s->fl = s->P[1];
    s->br_pend = 0;                                  /* this build brightens (gb_brighten) */
    gb_objs(s, tbl, model);
    s->nchunk = 0;
    s->at = gb_malloc(s, GB_MAXAT * 12);
    s->at2 = gb_malloc(s, GB_MAXAT * 12);
    if (!s->at || !s->at2) { gb_abort(s, 0x100u); return 0; }
    s->sig = sig; s->rebuild = rebuild; s->err = 0; s->ticks = 0; s->cyc = 0;
    s->nat = 0; s->ntri = 0; s->ntile = 0; s->nov = 0; s->cur = 0x00100000u; s->cur2 = 0;
    for (int c = 0; c < 3; c++) { s->lo[c] = 1e30f; s->hi[c] = -1e30f; }
    s->phase = GB_SCAN;
    return 1;
}

static void gb_step(GBS *s, u32 dl) {
    switch (s->phase) {
    case GB_SCAN:
        if (gb_scan(s, dl)) { s->phase = GB_ORDER; }
        break;
    case GB_ORDER:
        gb_brighten(s);                                        /* field 43 corridors (before the order swap) */
        gb_order(s); s->cur = 0; s->phase = GB_BOUNDS;
        gb_free_one(s, s->at2); s->at2 = 0;                     /* order scratch only (2026-12-08) */
        break;
    case GB_BOUNDS:
        if (gb_bounds(s, dl)) {
            if (!s->ntri) { gb_abort(s, 0x200u); return; }
            s->phase = GB_ALLOC;
        }
        break;
    case GB_ALLOC: {
        s->nx = f2i((s->hi[0] - s->lo[0]) / GB_RES) + 1; s->nz = f2i((s->hi[2] - s->lo[2]) / GB_RES) + 1;
        if (s->nx < 1 || s->nz < 1 || s->nx > GB_MAXDIM || s->nz > GB_MAXDIM) { gb_abort(s, 0x300u); return; }
        s->tnx = (s->nx + 15) >> 4; s->tnz = (s->nz + 15) >> 4;
        u32 dsz = ((u32)(s->tnx * s->tnz) * 2u + 15u) & ~15u, wsz = (((u32)(s->nx * s->nz) + 7u) / 8u + 15u) & ~15u;
        s->dir = gb_malloc(s, dsz); s->wall = gb_malloc(s, wsz); s->ring = gb_malloc(s, GB_RING * 4u);
        if (!s->dir || !s->wall || !s->ring) { gb_abort(s, 0x400u); return; }
        gb_zero(s->dir, dsz); gb_zero(s->wall, wsz);
        s->cur = 0; s->cur2 = 0; s->phase = GB_RASTER;
        break;
    }
    case GB_RASTER:
        if (gb_raster(s, dl)) {
            /* err 2 (overflow layer pool full) is NOT fatal (2026-11-29, Tziah 152F: 67499 extra layers needed, pool
               15 x 4096 with u16 ids; every build aborted, 31 fails, no grid): the rest are dropped like a pixel's 7th
               layer. Kept in err (gridcheck shows it); the Python grid has no cap, so such floors differ there */
            if (s->err & 65u) { gb_abort(s, 0x500u | s->err); return; }
            s->phase = GB_FLOOD0;
        }
        break;
    case GB_FLOOD0:
        gb_flood0(s); s->phase = GB_FLOOD;
        break;
    case GB_FLOOD:
        if (gb_flood(s, dl)) {
            if (s->err & 4u) { gb_abort(s, 0x600u); return; }
            s->phase = GB_HPASS;
        }
        break;
    case GB_HPASS:
        gb_hpass(s);
        s->anyh = s->nfin != 0;
        if (s->anyh) {
            s->g0 = gb_g0(s);                         /* g0 = 5th percentile of Hv */
            const float rmin = s->g0 + 100.0f;
            u32 nr = 0;
            GB_EACH_H({ if (hv_ > rmin) nr++; });
            s->nraise = nr;
            s->vals = gb_malloc(s, nr * 4u + 16u); s->comp = gb_malloc(s, nr * 4u + 16u);
            if (!s->vals || !s->comp) { gb_abort(s, 0x700u); return; }
            s->cur = 0; s->phase = GB_COMP;
        } else { gb_free_one(s, s->ring); s->ring = 0; s->phase = GB_HOLES; }
        break;
    case GB_COMP:
        if (gb_comps(s, dl)) {
            if (s->err & 32u) { gb_abort(s, 0x800u); return; }
            gb_free_one(s, s->comp); gb_free_one(s, s->vals);   /* only gb_comp uses them: lower peak for GWork */
            gb_free_one(s, s->ring);                            /* last BFS user (2026-12-08): GWork can take its hole */
            s->comp = s->vals = s->ring = 0;
            s->phase = GB_FINAL;
        }
        break;
    case GB_FINAL:
        gb_final(s); s->phase = GB_HOLES;
        break;
    case GB_HOLES:
        gb_holes(s); s->phase = GB_WALL0;
        break;
    case GB_WALL0:
        gb_wall0(s); s->cur = 0; s->cur2 = 0; s->phase = GB_WALL;
        break;
    case GB_WALL:
        if (gb_walls(s, dl)) {
            if (s->err & 64u) { gb_abort(s, 0x580u | s->err); return; }
            s->gw = gb_malloc(s, sizeof(GWork));
            if (!s->gw) { gb_abort(s, 0x900u); return; }
            s->phase = GB_GRID;
        }
        break;
    case GB_GRID: {
        int r = gb_grid(s);
        if (r < 0) { gb_abort(s, 0xA00u); return; }
        if (r == 0) {                                   /* refused: old grid kept, retry later */
            s->retries++; s->retry_wait = 45u;
            gb_abort(s, 0);
            s->rebuild_floor = 2u;                      /* (retry flag, see gb_tick) */
            return;
        }
        s->retries = 0;
        s->builds++; s->last_ticks = s->ticks; s->last_cycles = s->cyc; s->last_err = s->err;
        if (s->keep) { s->phase = GB_HELD; break; }   /* gridcheck.py reads the raster, then gb_on 1 frees it */
        gb_free_all(s);
        s->phase = GB_IDLE;
        break;
    }
    default:
        gb_abort(s, 0xF00u);
    }
}

/* every pad read; active = fpcam's gate is on (Tartarus floor in the Dark Hour) */
static void gb_tick(int active) {
    GBS *s = GB;
    if (s->magic != GB_MAGIC || s->layout != GB_LAYOUT) {
        u32 *p = (u32 *)s;
        for (u32 k = 0; k < sizeof(GBS) / 4; k++) p[k] = 0;
        s->magic = GB_MAGIC; s->layout = GB_LAYOUT;
    }
    u32 model = active ? player_model() : 0;
    if (!active || !cfg.gb_on || !model) {             /* battle, menus, events, gate off: no build */
        if (RD32(0x007CE3ECu)) s->br_pend = 1u;      /* battle object: the map is reloaded after it */
        if (s->phase != GB_IDLE) gb_abort(s, 0x1000u);
        s->stable = 0; s->field_n = 0;
        return;
    }
    if (s->field_n < 0x7FFFFFFFu) s->field_n++;
    u32 cur = map_sig();
    /* a chest was opened (script field_tbox* / get_item* ended): rebuild this floor once */
    u32 sp = RD32(SCRIPT_RUN_PTR);
    char nm[16];
    for (int k = 0; k < 16; k++) nm[k] = ptr_ok(sp) ? *(volatile char *)(sp + k) : 0;
    int same = 1;
    for (int k = 0; k < 16; k++) { if (nm[k] != s->script[k]) same = 0; if (!nm[k] && !s->script[k]) break; }
    if (!same) {
        static const char tb[] = "field_tbox", gi[] = "get_item";
        int a = 1, b = 1;
        for (int k = 0; tb[k]; k++) if (s->script[k] != tb[k]) { a = 0; break; }
        for (int k = 0; gi[k]; k++) if (s->script[k] != gi[k]) { b = 0; break; }
        if (a || b) s->rebuild_floor = 1u;
        for (int k = 0; k < 16; k++) s->script[k] = nm[k];
    }
    s->stable = (cur && cur == s->last_cur) ? s->stable + 1u : 0u;
    s->last_cur = cur;
    if (s->phase == GB_HELD) {
        if (cfg.gb_on != 3u) { gb_free_all(s); s->phase = GB_IDLE; s->keep = 0; }
        return;
    }
    if (s->phase == GB_IDLE && s->br_pend) {            /* field 43 brightening after a battle (same map) */
        if (!gb_br_field() || !cur || GR->magic != GMAGIC || GR->sig != cur) s->br_pend = 0;   /* new map: the build does it */
        else if (s->stable >= 8u && s->field_n >= 30u) {
            if (s->br_pend == 1u) {
                u32 mgr = RD32(FLD_MGR_PTR), tbl = ptr_ok(mgr) ? RD32(mgr + 8) : 0;
                if (!ptr_ok(tbl)) return;
                gb_objs(s, tbl, model);
                s->br_cur = 0x00100000u; s->br_pend = 2u;
            }
            if (gb_br_scan(s, gb_cyc() + cfg.gb_budget)) { s->br_pend = 0; s->br_passes++; }
            return;
        }
    }
    if (s->phase != GB_IDLE) {
        if (cur != s->sig) { gb_abort(s, 0x2000u); return; }
        u32 c0 = gb_cyc();
        Grid *g = GR;
        u32 budget = s->keep ? 0x40000000u :              /* gridcheck --keep: one tick (same RAM as its read) */
                     (g->magic == GMAGIC && g->sig == cur) ? cfg.gb_budget_live : cfg.gb_budget;
        u32 dl = c0 + budget;
        s->ticks++;
        while (s->phase != GB_IDLE && s->phase != GB_HELD && !gb_over(dl)) {
            u32 ph = s->phase, t0 = gb_cyc();
            gb_step(s, dl);
            s->pcyc[ph & 15u] += gb_cyc() - t0;
        }
        s->cyc += gb_cyc() - c0;
        return;
    }
    Grid *g = GR;
    u32 have = (g->magic == GMAGIC && g->pad == GRID_VER) ? g->sig : 0;
    if (cur && cur == have && !cfg.grid_on) cfg.grid_on = 1;
    if (s->retry_wait) { s->retry_wait--; return; }
    int rebuild = 0;
    if (s->rebuild_floor && cur && cur == have && g->phase == G_IDLE && !nm[0]) {
        /* a chest rebuild waits for 3 s of field (after a battle the fading Shadow counted as wall) */
        if (s->field_n < 90u) return;
        rebuild = 1;
    }
    if (!cur || s->stable < 8u) return;
    if (cfg.gb_on == 2u || cfg.gb_on == 3u) {        /* gridcheck.py --force (3 = --keep: scratch held after) */
        s->keep = cfg.gb_on == 3u;
        if (!s->keep) cfg.gb_on = 1u;
        s->retries = 0;
        for (int k = 0; k < 16; k++) s->pcyc[k] = 0;
        gb_start(s, cur, 0);
        return;
    }
    if (cur != have || rebuild) {
        if (rebuild) s->rebuild_floor = 0;
        else s->retries = 0;
        gb_start(s, cur, (u32)rebuild);
    }
}
