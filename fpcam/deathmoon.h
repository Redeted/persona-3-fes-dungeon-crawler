/* Death moon icon (2026-12-05, user: "a little icon like Tartarus, similar to the last SMT Nocturne boss"):
 * the final Nyx battle (fight 0x1AD) runs no Press Turn, so its top left gets a Kagutsuchi-style moon panel:
 * Nyx's moon (nyx1.png / nyx2.webp: red eye in the middle, dark to the sides, dark green glow, small white pieces
 * around) with "DEATH" in vector letters on a dark slanted plate (moondeathicon.webp, Nocturne's "DEAD").
 * Self-contained (included by fpcam.c and by the dmoon preview module): needs common.h, DM_VBUF (4 x 0x40 bytes
 * of scratch for Im2D vertices) and DM_ST (2 words of scratch: {first frame, battle}).
 * Drawn from the "2D Draw Pre End" task (after pturn's pt_draw), RenderWare Im2D as fpcam.c hud_quad. */
#define DM_RWG       0x00960070u
#define DM_FRAME     0x007B2638u
#define DM_BATTLE    0x007CE3ECu
#define DM_TASKS     0x007CE07Cu
#define DM_PT        0x01F34000u
#define DM_KEY       0x1ADu            /* final Nyx */
#define DM_PI2       6.2831853f

static float dm_sin(float x) {         /* x in [-pi, pi] (bdrop.c sin_t) */
    const float B = 1.2732395f, C = -0.4052847f, P = 0.225f;
    float y = B * x + C * x * (x < 0 ? -x : x);
    return P * (y * (y < 0 ? -y : y) - y) + y;
}
static void dm_sincos(float a, float *sn, float *cs) {   /* any a */
    a -= DM_PI2 * (float)f2i(a / DM_PI2);                /* (-2pi, 2pi) */
    if (a > 3.14159265f) a -= DM_PI2;
    if (a < -3.14159265f) a += DM_PI2;
    *sn = dm_sin(a);
    a += 1.5707963f;
    if (a > 3.14159265f) a -= DM_PI2;
    *cs = dm_sin(a);
}

static u32 dm_col(u32 c, float a) {    /* scale the alpha byte */
    u32 al = (u32)f2i((float)(c >> 24) * a);
    return (al > 255u ? 255u : al) << 24 | (c & 0x00FFFFFFu);
}

/* tristrip quad: 0 top left, 1 bottom left, 2 top right, 3 bottom right; c0 left pair, c1 right pair */
static void dm_quad(float x0, float y0, float x1, float y1, float x2, float y2, float x3, float y3, u32 c0, u32 c1,
                    float a) {
    u32 cam = RD32(DM_RWG);
    float z = RDF(DM_RWG + 0x18), rz = 1.0f;
    if (ptr_ok(cam)) { float np = RDF(cam + 0x80); if (np > 0.0f) rz = 1.0f / np; }
    float P[8] = { x0, y0, x1, y1, x2, y2, x3, y3 };
    for (int i = 0; i < 4; i++) {
        volatile float *v = (volatile float *)(DM_VBUF + 0x40u * i);
        for (int k = 0; k < 16; k++) v[k] = 0.0f;
        u32 c = dm_col(i < 2 ? c0 : c1, a);
        v[0] = P[2 * i]; v[1] = P[2 * i + 1]; v[2] = z; v[6] = rz;
        v[8] = (float)((c >> 16) & 0xFFu); v[9] = (float)((c >> 8) & 0xFFu); v[10] = (float)(c & 0xFFu);
        v[11] = (float)(c >> 24);
    }
    ((void (*)(u32, u32, u32))RD32(DM_RWG + 0x30))(4u, DM_VBUF, 4u);   /* rwPRIMTYPETRISTRIP */
}

/* disc (n horizontal slices) */
static void dm_disc(float cx, float cy, float r, int n, u32 c, float a) {
    float py = cy - r, pw = 0.0f;
    for (int i = 1; i <= n; i++) {
        float t = -1.0f + 2.0f * (float)i / (float)n, q = 1.0f - t * t;
        float w = r * ee_sqrt(q > 0.0f ? q : 0.0f), y = cy + r * t;
        dm_quad(cx - pw, py, cx - w, y, cx + pw, py, cx + w, y, c, c, a);
        py = y; pw = w;
    }
}

static void dm_line(float x0, float y0, float x1, float y1, float w, u32 c, float a) {
    float dx = x1 - x0, dy = y1 - y0, l = ee_sqrt(dx * dx + dy * dy);
    if (!(l > 0.01f)) return;
    float nx = -dy / l * 0.5f * w, ny = dx / l * 0.5f * w, ex = dx / l * 0.5f * w, ey = dy / l * 0.5f * w;
    x0 -= ex; y0 -= ey; x1 += ex; y1 += ey;
    dm_quad(x0 + nx, y0 + ny, x0 - nx, y0 - ny, x1 + nx, y1 + ny, x1 - nx, y1 - ny, c, c, a);
}

/* D E A T H as strokes on a 10 x 14 box */
static const signed char DM_GLYPH[5][6][4] = {
    { {0, 0, 0, 14}, {0, 0, 6, 0}, {6, 0, 10, 4}, {10, 4, 10, 10}, {10, 10, 6, 14}, {6, 14, 0, 14} },   /* D */
    { {0, 0, 0, 14}, {0, 0, 10, 0}, {0, 7, 8, 7}, {0, 14, 10, 14}, {-1}, {-1} },                        /* E */
    { {0, 14, 5, 0}, {5, 0, 10, 14}, {2, 9, 8, 9}, {-1}, {-1}, {-1} },                                  /* A */
    { {0, 0, 10, 0}, {5, 0, 5, 14}, {-1}, {-1}, {-1}, {-1} },                                           /* T */
    { {0, 0, 0, 14}, {10, 0, 10, 14}, {0, 7, 10, 7}, {-1}, {-1}, {-1} },                                /* H */
};
static void dm_word(float x, float y, float sc, float a) {
    for (int pass = 0; pass < 3; pass++) {
        float w = pass == 0 ? 5.0f : (pass == 1 ? 3.2f : 1.7f);
        u32 c = pass == 0 ? 0x70082A18u : (pass == 1 ? 0xC03C5A4Eu : 0xFFD6E2DAu);   /* green halo, grey, white */
        for (int g = 0; g < 5; g++)
            for (int k = 0; k < 6; k++) {
                const signed char *q = DM_GLYPH[g][k];
                if (q[0] < 0) break;
                float gx = x + (float)g * 15.0f * sc;
                dm_line(gx + sc * q[0], y + sc * q[1], gx + sc * q[2], y + sc * q[3], w * sc, c, a);
            }
    }
}

/* the moon itself: centre (cx, cy), radius r, t = frames since the icon appeared */
static void dm_moon(float cx, float cy, float r, u32 t, float a) {
    float sn, cs;
    /* dark green glow, slow pulse */
    u32 ph = t % 120u;
    float pulse = ph < 60u ? (float)ph / 60.0f : (float)(120u - ph) / 60.0f;
    for (int g = 4; g >= 1; g--) {
        u32 al = (u32)f2i((7.0f + 7.0f * pulse) * (float)(5 - g));
        dm_disc(cx, cy, r * (1.0f + 0.16f * (float)g), 12, al << 24 | 0x00145A32u, a);
    }
    /* body: black rim to grey-teal centre (radial steps) */
    static const u32 BODY[6] = { 0xFF040605u, 0xFF0C1210u, 0xFF16201Cu, 0xFF222E2Au, 0xFF2E3C38u, 0xFF3A4A45u };
    for (int i = 0; i < 6; i++) dm_disc(cx, cy, r * (1.0f - 0.075f * (float)i), 14, BODY[i], a);
    /* white fragments round the rim (nyx1: pale chunks between the dark lattice arms), slow drift */
    static const signed char FR[8][5] = {    /* angle (x 1/64 turn), half width (x 1/64 turn), inner r, outer r (% of r), jag */
        { 2, 2, 82, 98, 1 }, { 9, 1, 86, 100, 0 }, { 17, 3, 80, 97, 0 }, { 26, 2, 84, 101, 1 },
        { 33, 2, 81, 98, 0 }, { 41, 1, 87, 100, 1 }, { 49, 3, 79, 96, 0 }, { 57, 2, 85, 100, 0 },
    };
    float drift = (float)(t % 3600u) * (DM_PI2 / 3600.0f);                          /* one turn in 2 min */
    for (int k = 0; k < 8; k++) {
        float c = (float)FR[k][0] * (DM_PI2 / 64.0f) + drift, hw = (float)FR[k][1] * (DM_PI2 / 64.0f);
        float ri = r * (float)FR[k][2] * 0.01f, ro = r * (float)FR[k][3] * 0.01f;
        float s0, c0, s1, c1, s2, c2, s3, c3;
        dm_sincos(c - hw * 0.8f, &s0, &c0);             /* inner left (narrower) */
        dm_sincos(c - hw, &s1, &c1);                    /* outer left */
        dm_sincos(c + hw * 0.7f, &s2, &c2);             /* inner right */
        dm_sincos(c + hw * 1.1f, &s3, &c3);             /* outer right */
        dm_quad(cx + ri * c0, cy + ri * s0, cx + ro * c1, cy + ro * s1, cx + ri * c2, cy + ri * s2,
                cx + ro * c3, cy + ro * s3, 0xE0D4DCD8u, 0xD08C9692u, a);
        if (FR[k][4]) {                                 /* a jagged tooth on the outer edge */
            dm_sincos(c, &sn, &cs);
            float ro2 = ro + r * 0.09f;
            dm_quad(cx + ro * c1, cy + ro * s1, cx + ro2 * cs, cy + ro2 * sn, cx + ro * c3, cy + ro * s3,
                    cx + ro2 * cs, cy + ro2 * sn, 0xD0C4CCC8u, 0xC08C9692u, a);
        }
    }
    /* dark ring round the eye */
    dm_disc(cx, cy, r * 0.58f, 14, 0xFF0A0E0Du, a);
    /* red eye: dark rim, red iris, lighter band, black pupil with the thin figure below it */
    dm_disc(cx, cy, r * 0.47f, 14, 0xFF3A0406u, a);
    dm_disc(cx, cy, r * 0.42f, 14, 0xFFB01A1Eu, a);
    dm_disc(cx, cy - r * 0.02f, r * 0.31f, 12, 0xFFE0443Au, a);
    dm_disc(cx, cy - r * 0.02f, r * 0.22f, 12, 0xFFC42A28u, a);
    dm_disc(cx, cy - r * 0.04f, r * 0.11f, 10, 0xFF0A0000u, a);
    dm_line(cx, cy + r * 0.04f, cx, cy + r * 0.40f, 1.1f, 0xE0100000u, a);
    dm_disc(cx - r * 0.16f, cy - r * 0.20f, r * 0.05f, 6, 0x90FFD0C8u, a);          /* glint */
    /* small white pieces drifting round it */
    static const signed char PCS[9][3] = {   /* angle (x 1/36 turn), radius (% of r, +100), size (x 0.1 px) */
        { 0, 34, 30 }, { 4, 50, 20 }, { 9, 28, 26 }, { 13, 44, 18 }, { 17, 36, 32 },
        { 21, 52, 20 }, { 25, 30, 24 }, { 29, 46, 18 }, { 33, 38, 28 },
    };
    float spin = (float)(t % 1440u) * (DM_PI2 / 1440.0f);                           /* one turn in 48 s */
    for (int k = 0; k < 9; k++) {
        float ang = (float)PCS[k][0] * (DM_PI2 / 36.0f) + (k & 1 ? -spin : spin);
        float rr = r * (1.0f + (float)PCS[k][1] * 0.01f), s = (float)PCS[k][2] * 0.1f;
        dm_sincos(ang, &sn, &cs);
        float x = cx + rr * cs, y = cy + rr * sn;
        u32 fl = (t + (u32)k * 37u) % 90u;                                           /* gentle flicker */
        float al = fl < 45u ? 0.65f + 0.35f * (float)fl / 45.0f : 0.65f + 0.35f * (float)(90u - fl) / 45.0f;
        dm_sincos(ang * 3.0f + (float)k, &sn, &cs);                                  /* shard tumble */
        float ux = cs * s, uy = sn * s;
        dm_quad(x - ux, y - uy, x - uy * 0.45f, y + ux * 0.45f, x + uy * 0.45f, y - ux * 0.45f, x + ux, y + uy,
                0xFFF2F6F4u, 0xFFF2F6F4u, a * al);
    }
}

static u32 dm_name_is(u32 n, const char *s) {
    for (int k = 0; k < 16; k++) {
        char c = *(volatile char *)(n + k);
        if (c != s[k]) return 0;
        if (!c) return 1;
    }
    return 1;
}

/* the icon is up while the final Nyx battle (pturn's key) runs and its 2D battle task lives */
static int dm_active(void) {
    u32 B = RD32(DM_BATTLE);
    if (!ptr_ok(B) || RD32(DM_PT) != 0x31545450u || RD32(DM_PT + 8u) != B || RD32(DM_PT + 0x11Cu) != DM_KEY) return 0;
    u32 n = RD32(DM_TASKS);
    for (u32 j = 0; ptr_ok(n) && j < 512u; j++, n = RD32(n + 0x40))
        if (dm_name_is(n, "battle_draw_2d")) return 1;
    return 0;
}

static void dm_draw(void) {
    volatile u32 *st = (volatile u32 *)DM_ST;
    if (!dm_active()) { st[1] = 0; return; }
    if (!ptr_ok(RD32(DM_RWG)) || !ptr_ok(RD32(DM_RWG + 0x30))) return;
    u32 now = RD32(DM_FRAME), B = RD32(DM_BATTLE);
    if (st[1] != B) { st[1] = B; st[0] = now; }
    u32 t = now - st[0];
    float a = t < 40u ? (float)t / 40.0f : 1.0f;                                     /* fade in */
    static const u32 STATES[6] = { 1u, 6u, 8u, 10u, 11u, 12u };   /* raster, ztest, zwrite, src, dst, valpha */
    u32 save[6];
    for (int i = 0; i < 6; i++) ((void (*)(u32, u32 *))RD32(DM_RWG + 0x24))(STATES[i], &save[i]);
    void (*rs)(u32, u32) = (void (*)(u32, u32))RD32(DM_RWG + 0x20);
    rs(1u, 0u); rs(6u, 0u); rs(8u, 0u); rs(10u, 5u); rs(11u, 6u); rs(12u, 1u);

    float X = 40.0f, Y = 34.0f;                     /* moon centre (X + 26, Y + 22) */
    /* plate: dark, fading to the right, slanted end, thin green-white streak below (Nocturne) */
    dm_quad(X + 20.0f, Y + 6.0f, X + 20.0f, Y + 36.0f, X + 196.0f, Y + 6.0f, X + 184.0f, Y + 36.0f,
            0xE0040807u, 0x30040807u, a);
    dm_quad(X + 26.0f, Y + 36.0f, X + 26.0f, Y + 38.0f, X + 184.0f, Y + 36.0f, X + 183.0f, Y + 38.0f,
            0xC07AB89Au, 0x007AB89Au, a);
    dm_moon(X + 26.0f, Y + 22.0f, 24.0f, t, a);
    dm_word(X + 66.0f, Y + 12.0f, 1.0f, a);
    for (int i = 0; i < 6; i++) rs(STATES[i], save[i]);
}
