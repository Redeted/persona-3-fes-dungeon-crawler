/* Abyss of Time moon (The Answer, 2026-12-06, user: "Full and eclipse"): the Tartarus moon cycle redrawn as a lunar
 * eclipse, same 16 phases and effects (fpcam.c hud_moon). p = 8 FULL: pale silver moon, cold white glow (BRIGHT's
 * enemies-first effect). 9..15: the Earth's umbra (a dark copper disc 1.6 x the moon) creeps in from the left,
 * 0 ECLIPSE: total, deep red moon with a red pulsing glow (DIM's ailment effect), 1..7: the umbra leaves to the right.
 * Coverage = the Tartarus phase's dark part: (8 - p) / 8 waxing side, (p - 8) / 8 waning side.
 * Self-contained (fpcam.c and the emoon preview module): needs common.h, EC_VBUF (4 x 0x40 bytes of Im2D scratch). */
#define EC_RWG       0x00960070u
#define EC_FRAME     0x007B2638u
#define EC_SLICES    20

static void ec_quad(float x0, float y0, float x1, float y1, float x2, float y2, float x3, float y3, u32 c) {
    u32 cam = RD32(EC_RWG);
    float z = RDF(EC_RWG + 0x18), rz = 1.0f;
    if (ptr_ok(cam)) { float np = RDF(cam + 0x80); if (np > 0.0f) rz = 1.0f / np; }
    float P[8] = { x0, y0, x1, y1, x2, y2, x3, y3 };
    for (int i = 0; i < 4; i++) {
        volatile float *v = (volatile float *)(EC_VBUF + 0x40u * i);
        for (int k = 0; k < 16; k++) v[k] = 0.0f;
        v[0] = P[2 * i]; v[1] = P[2 * i + 1]; v[2] = z; v[6] = rz;
        v[8] = (float)((c >> 16) & 0xFFu); v[9] = (float)((c >> 8) & 0xFFu); v[10] = (float)(c & 0xFFu);
        v[11] = (float)(c >> 24);
    }
    ((void (*)(u32, u32, u32))RD32(EC_RWG + 0x30))(4u, EC_VBUF, 4u);   /* rwPRIMTYPETRISTRIP */
}

/* the part of the moon disc (cx, cy, r) inside a shadow disc of radius R centred (cx + sx, cy); sx = 0, R >= r gives
   the whole disc. Horizontal slices: per row the moon span [-w, w] meets the shadow span [sx - W, sx + W]. */
static void ec_clip(float cx, float cy, float r, float sx, float R, u32 c) {
    float py = cy - r, pl = 0.0f, pr = 0.0f;
    int pok = 0;
    for (int i = 1; i <= EC_SLICES; i++) {
        float t = -1.0f + 2.0f * (float)i / (float)EC_SLICES, dy = r * t;
        float q = 1.0f - t * t, w = r * ee_sqrt(q > 0.0f ? q : 0.0f);
        float s = R * R - dy * dy, W = s > 0.0f ? ee_sqrt(s) : -1.0f;
        float l = -w, rr = w;
        int ok = W >= 0.0f;
        if (ok) { if (sx - W > l) l = sx - W; if (sx + W < rr) rr = sx + W; ok = rr > l; }
        if (!ok) { float m = sx < 0.0f ? -w : w; l = rr = m; }
        if (ok || pok) ec_quad(cx + pl, py, cx + l, cy + dy, cx + pr, py, cx + rr, cy + dy, c);
        py = cy + dy; pl = l; pr = rr; pok = ok;
    }
}

static void ec_glow(float cx, float cy, float r, u32 rgb, float lo, float hi) {
    u32 t = RD32(EC_FRAME) % 90u;
    float pulse = t < 45u ? (float)t / 45.0f : (float)(90u - t) / 45.0f;
    for (int g = 4; g >= 1; g--) {
        u32 a = (u32)f2i((lo + hi * pulse) * (float)(5 - g));
        float gr = r * (1.0f + 0.22f * (float)g);
        ec_clip(cx, cy, gr, 0.0f, gr, (a << 24) | (rgb & 0x00FFFFFFu));
    }
}

static void ec_moon(float cx, float cy, float r, u32 p) {
    p &= 15u;
    if (p == 8u) {                                         /* FULL: silver, cold white glow */
        ec_glow(cx, cy, r, 0x00C8DCFFu, 8.0f, 8.0f);
        ec_clip(cx, cy, r, 0.0f, r, 0xFFF2F4FAu);
        return;
    }
    if (p == 0u) {                                         /* ECLIPSE: total, deep red, red glow */
        ec_glow(cx, cy, r, 0x00FF2814u, 10.0f, 10.0f);
        ec_clip(cx, cy, r, 0.0f, r, 0xFFB0301Cu);         /* copper-red, brighter rim on the right */
        ec_clip(cx, cy, r, -0.35f * r, r, 0xFF781810u);    /* umbra's darker centre to the left */
        return;
    }
    float cov = (float)(p < 8u ? 8u - p : p - 8u) / 8.0f;  /* 1/8 .. 7/8 of the way into totality */
    float R = 1.6f * r, d = r * (2.6f - 2.0f * cov);       /* contact at 2.6 r, totality at 0.6 r */
    float sx = p > 8u ? -d : d;                            /* entering from the left, leaving to the right */
    ec_clip(cx, cy, r, 0.0f, r, 0xFFE6EAF2u);             /* lit moon */
    ec_clip(cx, cy, r, sx, R * 1.08f, 0x70301010u);        /* penumbra fringe */
    ec_clip(cx, cy, r, sx, R, 0xFF5A1812u);                /* umbra, dark copper */
}
