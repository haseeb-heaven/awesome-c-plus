/* DOOM, episode one (shareware), ported to Modern C+ from R44VC0RP/bloom.
 *
 * Original engine: BLOOM by R44VC0RP (https://github.com/R44VC0RP/bloom),
 * GPL-2.0. DOOM and doom1.wad belong to id Software; this port is unaffiliated.
 * See NOTICE and LICENSE in this directory.
 */
#include "doom_engine.h"

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <cplus/cplus.h>
#include "stdlib/vector.hp"

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef int32_t i32;
typedef float f32;

#define NONE 0xffffu
#define PI 3.1415927f
#define FAR 1000000000.0f

#define SOLID 1u
#define SHOOT 2u
#define MISSILE 4u
#define ITEM 8u
#define FLOAT_ 16u
#define ONCE 32u
#define BRIGHT 64u
#define MONSTER 128u
#define COUNT 256u
#define AMBUSH 512u
#define DROPPED 1024u
#define FUZZ 2048u

typedef struct Thing {
    u32 k;
    f32 x, y, z, mx, my, mz, a, r, h, fz, cz;
    i32 hp;
    u32 fl, st, ph, fr, tm, tg, dir, mc, rt;
} Thing;

typedef struct Sector {
    f32 f, c;
    u32 ff, cf, base, li, sp, tag, mv;
    f32 dst, spd;
    u32 wait;
    f32 ret;
    u32 hold, heard;
} Sector;

typedef struct Side { f32 x, y; u32 up, lo, mid, s; } Side;

typedef struct Line {
    f32 x, y, dx, dy;
    u32 fl, sp, tag, s0, s1, f, b, seen;
} Line;

typedef struct Tex { u32 w, h, o, n; } Tex;
typedef struct Sfx { f32 p; u32 o; f32 n, l, r; } Sfx;
typedef struct Voice {
    u32 i, n, c;
    f32 v, f;
    u32 on;
    f32 p0, p1;
    f32 e0, e1;
    u32 s0, s1;
    f32 m0, m1;
} Voice;

typedef struct G {
    u32 wp, t;
    f32 tf;
    u32 skill, ws, mp, hl;
    f32 tc;
    u32 wipe;
    f32 cs, sn;
    u32 ar, cm;
    f32 vz;
    u32 pain, bonus, level, mw;
    f32 ez;
    u32 own, at, dir, mode;
    f32 vx, vy;
    u32 nw;
    f32 wy;
    u32 n, mn, flash, swt, next, sky, slime, nuke;
    f32 a, td;
    u32 ht, wt, refire, bag, key, msg, seed, tcount, mus, ch, open, moving;
    u32 kills, items, secrets, tk, ti, ts, keys, map, pal, gen, s0, skyt, sws, auto_;
    u32 am[3];
    u32 pw[4];
    u32 l[12];
    u32 c[12];
    u32 ins[16];
    f32 vol[16];
    f32 bend[16];
    f32 vel[16];
    Sfx sfx[8];
    i32 melt[160];
    u32 hi[320];
    u32 lo[320];
    Voice vo[24];
    u32 ms[512];
    Tex tn[160];
    f32 sin[1024];
    Sector sec[256];
    Side sd[2048];
    u8 fb[64000];
    u8 old[64000];
    Thing th[768];
    Line ln[1536];
    f32 zb[64000];
    u16 tx[1400000];
    u32 out[64000];
    f32 aud[2520];
    u8 wad[8388608];
} G;

static G g;

typedef struct Kind {
    u32 sp;
    u16 id;
    u16 hp;
    u16 fl;
    u8 f, n, tc, r, h;
} Kind;

typedef struct Monster {
    u8 spd, pc, tc, hit, pf, df, dn, xn;
    const char *see;
    u8 sn;
    const char *pain;
    const char *die;
    u8 kn;
    const char *act;
} Monster;

typedef struct KindSrc {
    u16 id;
    const char *sp;
    u8 f, n, tc, r, h;
    u16 hp, fl;
} KindSrc;

static Kind KINDS[54];

static const KindSrc KIND_SRC[54] = {
    {0, "----", 0, 0, 0, 0, 0, 0, 0},
    {1, "PLAY", 0, 1, 9, 16, 56, 100, 3},
    {3004, "POSS", 0, 2, 9, 20, 56, 20, 131},
    {9, "SPOS", 0, 2, 9, 20, 56, 30, 131},
    {3001, "TROO", 0, 2, 9, 20, 56, 60, 131},
    {3002, "SARG", 0, 2, 9, 30, 56, 150, 131},
    {58, "SARG", 0, 2, 9, 30, 56, 150, 2179},
    {3003, "BOSS", 0, 2, 9, 24, 64, 1000, 131},
    {0, "BAL1", 0, 2, 4, 6, 8, 10, 84},
    {0, "BAL1", 2, 3, 6, 6, 8, 0, 112},
    {0, "BAL7", 0, 2, 4, 6, 16, 15, 84},
    {0, "BAL7", 2, 3, 6, 6, 16, 0, 112},
    {0, "MISL", 0, 1, 4, 11, 8, 20, 84},
    {0, "MISL", 1, 3, 6, 11, 8, 0, 112},
    {2035, "BAR1", 0, 2, 6, 10, 42, 20, 3},
    {0, "BEXP", 0, 5, 6, 10, 42, 0, 112},
    {0, "PUFF", 0, 4, 4, 4, 4, 0, 48},
    {0, "BLUD", 0, 3, 8, 4, 4, 0, 32},
    {0, "TFOG", 0, 10, 6, 4, 4, 0, 112},
    {14, "----", 0, 1, 9, 4, 4, 0, 0},
    {2001, "SHOT", 0, 1, 6, 20, 16, 0, 8},
    {2002, "MGUN", 0, 1, 6, 20, 16, 0, 8},
    {2003, "LAUN", 0, 1, 6, 20, 16, 0, 8},
    {2005, "CSAW", 0, 1, 6, 20, 16, 0, 8},
    {2007, "CLIP", 0, 1, 6, 20, 16, 0, 8},
    {2048, "AMMO", 0, 1, 6, 20, 16, 0, 8},
    {2008, "SHEL", 0, 1, 6, 20, 16, 0, 8},
    {2049, "SBOX", 0, 1, 6, 20, 16, 0, 8},
    {2010, "ROCK", 0, 1, 6, 20, 16, 0, 8},
    {2046, "BROK", 0, 1, 6, 20, 16, 0, 8},
    {8, "BPAK", 0, 1, 6, 20, 16, 0, 8},
    {2011, "STIM", 0, 1, 6, 20, 16, 0, 8},
    {2012, "MEDI", 0, 1, 6, 20, 16, 0, 8},
    {2014, "BON1", 0, 4, 6, 20, 16, 0, 264},
    {2015, "BON2", 0, 4, 6, 20, 16, 0, 264},
    {2013, "SOUL", 0, 4, 6, 20, 16, 0, 328},
    {2018, "ARM1", 0, 2, 6, 20, 16, 0, 8},
    {2019, "ARM2", 0, 2, 6, 20, 16, 0, 8},
    {5, "BKEY", 0, 2, 6, 20, 16, 0, 8},
    {6, "YKEY", 0, 2, 6, 20, 16, 0, 8},
    {13, "RKEY", 0, 2, 6, 20, 16, 0, 8},
    {2024, "PINS", 0, 4, 6, 20, 16, 0, 328},
    {2025, "SUIT", 0, 1, 6, 20, 16, 0, 72},
    {2045, "PVIS", 0, 2, 6, 20, 16, 0, 328},
    {2026, "PMAP", 0, 4, 6, 20, 16, 0, 328},
    {2028, "COLU", 0, 1, 9, 16, 48, 0, 65},
    {48, "ELEC", 0, 1, 9, 16, 128, 0, 1},
    {46, "TRED", 0, 4, 4, 16, 56, 0, 65},
    {35, "CBRA", 0, 1, 9, 16, 56, 0, 65},
    {34, "CAND", 0, 1, 9, 8, 16, 0, 64},
    {24, "POL5", 0, 1, 9, 8, 16, 0, 0},
    {15, "PLAY", 13, 1, 9, 8, 16, 0, 0},
    {10, "PLAY", 22, 1, 9, 8, 16, 0, 0},
    {12, "PLAY", 22, 1, 9, 8, 16, 0, 0},
};

static const Monster MON[6] = {
    {8, 200, 4, 1, 6, 7, 5, 9, "DSPOSIT1", 3, "DSPOPAIN", "DSPODTH1", 3, "DSBGACT"},
    {8, 170, 3, 1, 6, 7, 5, 9, "DSPOSIT1", 3, "DSPOPAIN", "DSPODTH1", 3, "DSBGACT"},
    {8, 200, 3, 2, 7, 8, 5, 8, "DSBGSIT1", 2, "DSPOPAIN", "DSBGDTH1", 2, "DSBGACT"},
    {10, 180, 2, 2, 7, 8, 6, 0, "DSSGTSIT", 1, "DSDMPAIN", "DSSGTDTH", 1, "DSDMACT"},
    {10, 180, 2, 2, 7, 8, 6, 0, "DSSGTSIT", 1, "DSDMPAIN", "DSSGTDTH", 1, "DSDMACT"},
    {8, 50, 3, 2, 7, 8, 7, 0, "DSBRSSIT", 1, "DSDMPAIN", "DSBRSDTH", 1, "DSDMACT"},
};

typedef struct Special { u8 sp, trig, act; } Special;

static const Special SPECIALS[34] = {
    {1, 4, 'd'}, {26, 4, 'd'}, {27, 4, 'd'}, {28, 4, 'd'}, {31, 0, 'o'}, {32, 0, 'o'}, {33, 0, 'o'}, {34, 0, 'o'},
    {2, 1, 'o'}, {5, 1, 'r'}, {7, 0, 's'}, {8, 1, 's'}, {9, 0, 'n'}, {11, 0, 'x'}, {16, 1, 'c'}, {18, 0, 'f'}, {20, 0, 'g'},
    {22, 1, 'g'}, {23, 0, 'l'}, {35, 1, 'i'}, {36, 1, 't'}, {46, 6, 'o'}, {51, 0, 'h'}, {62, 4, 'p'}, {63, 4, 'd'}, {70, 4, 't'},
    {76, 5, 'c'}, {82, 5, 'l'}, {86, 5, 'o'}, {88, 5, 'p'}, {90, 5, 'd'}, {91, 5, 'r'}, {98, 5, 't'}, {103, 0, 'o'},
};

static const char *const ANIM[6] = {
    "B4c4D5C4B5", "A4b6C4B5", "A3a7B5C5D4C5B5A3A7", "a4b4", "B8b<", "a4b4"
};
static vector GUNS;
static const u32 AMMO[6] = {3, 0, 1, 0, 2, 3};
static const u32 MAXAMMO[3] = {200, 50, 50};
static const u32 MAP_SIZE[9] = {1, 10, 14, 30, 4, 12, 4, 28, 26};

static f32 minf(f32 a, f32 b) { return a < b ? a : b; }
static f32 maxf(f32 a, f32 b) { return a > b ? a : b; }
static u32 minu(u32 a, u32 b) { return a < b ? a : b; }
static u32 maxu(u32 a, u32 b) { return a > b ? a : b; }
static i32 min_i(i32 a, i32 b) { return a < b ? a : b; }
static i32 max_i(i32 a, i32 b) { return a > b ? a : b; }
static f32 clampf(f32 v, f32 lo, f32 hi) { return v < lo ? lo : (v > hi ? hi : v); }

/* Wasm-like float conversions: saturate negative to 0 for unsigned. */
static u32 f2u(f32 v) {
    if (!(v > 0.0f)) { return 0; }
    if (v >= 4294967295.0f) { return 0xffffffffu; }
    return (u32)v;
}
static u32 f2i_u(f32 v) {
    if (!(v > -2147483648.0f)) { return 0x80000000u; }
    if (v >= 2147483647.0f) { return 0x7fffffffu; }
    return (u32)(i32)v;
}

static u32 cc4(const char s[4]) {
    return (u32)(u8)s[0] | ((u32)(u8)s[1] << 8) | ((u32)(u8)s[2] << 16) | ((u32)(u8)s[3] << 24);
}

static void init_kinds(void) {
    for (u32 i = 0; i < 54; i++) {
        Kind k;
        k.id = KIND_SRC[i].id;
        k.sp = cc4(KIND_SRC[i].sp);
        k.f = KIND_SRC[i].f;
        k.n = KIND_SRC[i].n;
        k.tc = KIND_SRC[i].tc;
        k.r = KIND_SRC[i].r;
        k.h = KIND_SRC[i].h;
        k.hp = KIND_SRC[i].hp;
        k.fl = KIND_SRC[i].fl;
        KINDS[i] = k;
    }
    if (GUNS.size() == 0) {
        GUNS.push_back((int)cc4("PUNG"));
        GUNS.push_back((int)cc4("PISG"));
        GUNS.push_back((int)cc4("SHTG"));
        GUNS.push_back((int)cc4("CHGG"));
        GUNS.push_back((int)cc4("MISG"));
        GUNS.push_back((int)cc4("SAWG"));
    }
}

/* -- Maths ------------------------------------------------------------------ */

static f32 bsin(f32 x) {
    f32 q = x / (PI * 2.0f);
    q -= floorf(q + 0.5f);
    if (q > 0.25f) { q = 0.5f - q; }
    if (q < -0.25f) { q = -0.5f - q; }
    f32 z = q * PI * 2.0f;
    f32 s = z * z;
    return z * (1.0f - s * (0.16666667f - s * (0.008333333f - s * 0.00019515296f)));
}

static f32 bcos(f32 x) { return bsin(x + PI / 2.0f); }

static f32 batan2(f32 y, f32 x) {
    f32 p = fabsf(x);
    f32 q = fabsf(y);
    f32 a = minf(p, q) / maxf(maxf(p, q), 0.000001f);
    f32 s = a * a;
    f32 r = a * (0.999866f + s * (-0.3302995f + s * (0.180141f + s * (-0.085133f + s * 0.0208351f))));
    if (q > p) { r = PI / 2.0f - r; }
    if (x < 0.0f) { r = PI - r; }
    return y < 0.0f ? -r : r;
}

static f32 bexp2(f32 x) {
    f32 n = floorf(x);
    f32 f = x - n;
    u32 bits = ((u32)((i32)n + 127)) << 23;
    f32 scale;
    memcpy(&scale, &bits, sizeof(scale));
    return (1.0f + f * (0.6931472f + f * (0.2402265f + f * (0.0555041f + f * 0.0111222f)))) * scale;
}

static f32 bhypot(f32 x, f32 y) { return sqrtf(x * x + y * y); }

/* -- WAD -------------------------------------------------------------------- */

static u32 wb(u32 o) { return g.wad[o & 0x7fffffu]; }

static u32 rw(u32 o) { return wb(o) | (wb(o + 1) << 8); }

static u32 lw(u32 o) { return rw(o) | (rw(o + 2) << 16); }

static i32 shs(u32 o) {
    u32 v = rw(o) & 0xffffu;
    return v >= 32768u ? (i32)v - 65536 : (i32)v;
}

static f32 sh(u32 o) { return (f32)shs(o); }

static u32 find_lump(const char *name, u32 add) {
    u32 i = g.n;
    size_t len = strlen(name);
    while (i > 0) {
        i--;
        u32 j = 0;
        while (j < 8) {
            u32 c = j < len ? (u32)(u8)name[j] : 0;
            if (j + 1 == len) { c += add; }
            if (wb(g.dir + i * 16 + 8 + j) != c) { break; }
            j++;
        }
        if (j == 8) { return i; }
    }
    return 0;
}

static u32 off(u32 i) { return lw(g.dir + i * 16); }

static u32 lump(const char *name, u32 add) { return off(find_lump(name, add)); }

static u32 twin(u32 o) {
    u32 i = g.n;
    while (i > 0) {
        i--;
        u32 d = g.dir + i * 16 + 8;
        if (lw(d) == lw(o) && lw(d + 4) == lw(o + 4)) { return i; }
    }
    return 0;
}

static u32 texture(u32 o, u32 flip) {
    for (u32 i = 1; i < g.tcount; i++) {
        u32 n = g.tn[i].n;
        if ((lw(n) ^ flip) == lw(o) && lw(n + 4) == lw(o + 4)) { return i; }
    }
    return 0;
}

/* -- Drawing ---------------------------------------------------------------- */

static u32 px(f32 x, u32 hi) { return minu(f2u(ceilf(x - 0.5f)), hi); }

static u32 wrapf(f32 v, u32 m) {
    if (m == 0) { return 0; }
    i32 r = (i32)floorf(v) % (i32)m;
    return r < 0 ? (u32)(r + (i32)m) : (u32)r;
}

static u32 shade(u32 li, f32 z) {
    if (g.pw[2] > 0) { return g.cm; }
    u32 k = minu((li >> 4) + (g.flash > 0 ? 1u : 0u), 15);
    f32 t = (60.0f - (f32)(k * 4)) - 1280.0f / (z + 16.0f);
    return g.cm + minu(f2u(t), 31) * 256;
}

static void patch(u32 o, f32 x, f32 y, f32 sc, f32 z, u32 cm, bool flip) {
    u32 pw = rw(o);
    u32 sx_end = px(x + (f32)pw * sc, 320);
    for (u32 sx = px(x, 320); sx < sx_end; sx++) {
        u32 c = minu(f2u(((f32)sx + 0.5f - x) / sc), pw - 1);
        if (flip) { c = pw - 1 - c; }
        u32 po = o + lw(o + 8 + c * 4);
        while (wb(po) != 255) {
            f32 top = y + (f32)wb(po) * sc;
            u32 n = wb(po + 1);
            u32 sy_end = px(top + (f32)n * sc, 200);
            for (u32 sy = px(top, 200); sy < sy_end; sy++) {
                u32 i = sy * 320 + sx;
                if (z <= g.zb[i]) {
                    u32 v = po + 3 + minu(f2u(((f32)sy + 0.5f - top) / sc), n - 1);
                    if (cm == 0) {
                        g.fb[i] = g.wad[(g.cm + 1536 + g.fb[(i + 320 * ((i + g.t) % 3)) % 53760]) & 0x7fffffu];
                    } else {
                        g.fb[i] = g.wad[(cm + wb(v)) & 0x7fffffu];
                    }
                    g.zb[i] = z;
                }
            }
            po += n + 4;
        }
    }
}

static void hud(const char *name, u32 add, f32 x, f32 y) {
    u32 o = lump(name, add);
    u32 cm = g.cm;
    patch(o, x - sh(o + 4), y - sh(o + 6), 1.0f, -1.0f, cm, false);
}

static void center(const char *name, u32 add, f32 y) {
    f32 x = 160.0f - sh(lump(name, add)) / 2.0f;
    hud(name, add, x, y);
}

static void number(const char *name, u32 v, f32 x, f32 y, f32 step) {
    u32 n = v;
    f32 at = x;
    for (;;) {
        at -= step;
        hud(name, n % 10, at, y);
        n /= 10;
        if (n == 0) { break; }
    }
}

static void text(const char *s, f32 x, f32 y) {
    f32 at = x;
    for (size_t si = 0; s[si]; si++) {
        u8 c = (u8)s[si];
        if (c > ' ') {
            char name[9];
            u32 v = c;
            name[0] = 'S'; name[1] = 'T'; name[2] = 'C'; name[3] = 'F'; name[4] = 'N';
            name[5] = (char)('0' + v / 100);
            name[6] = (char)('0' + (v / 10) % 10);
            name[7] = (char)('0' + v % 10);
            name[8] = 0;
            hud(name, 0, at, y);
            at += sh(lump(name, 0));
        } else {
            at += 4.0f;
        }
    }
}

static void flat(u32 x, u32 y0, u32 y1, f32 h, u32 f, u32 li) {
    f32 k = (159.5f - (f32)x) / 160.0f;
    if (f == g.sky) {
        u32 o = g.tn[g.skyt].o + wrapf((g.a + batan2(k, 1.0f)) * 162.97466f, 256) * 128;
        for (u32 y = y0; y < y1; y++) { g.fb[y * 320 + x] = (u8)(g.tx[o + ((y + 16) & 127)] & 255u); }
        return;
    }
    u32 o = off(f);
    if (f - g.nuke < 3) { o = off(g.nuke + (f - g.nuke + g.t / 8) % 3); }
    f32 rx = g.cs - g.sn * k;
    f32 ry = g.sn + g.cs * k;
    for (u32 y = y0; y < y1; y++) {
        f32 d = (h - g.vz) * 160.0f / (83.5f - (f32)y);
        if (d > 0.0f) {
            u32 i = y * 320 + x;
            u32 u = f2i_u(floorf(g.vx + d * rx)) & 63;
            u32 v = f2i_u(floorf(-g.vy - d * ry)) & 63;
            g.fb[i] = (u8)wb(shade(li, d) + wb(o + v * 64 + u));
            g.zb[i] = d * 1.15f + 8.0f;
        }
    }
}

static void wall(u32 x, u32 y0, u32 y1, u32 tex, f32 u, f32 top, f32 z, u32 cm, bool once) {
    if (tex == 0) { return; }
    u32 t = tex;
    if (t - g.slime < 3) { t = g.slime + (t - g.slime + g.t / 8) % 3; }
    Tex q = g.tn[t];
    u32 o = q.o + wrapf(u, q.w) * q.h;
    for (u32 y = y0; y < y1; y++) {
        f32 v = top - g.vz - (83.5f - (f32)y) * z / 160.0f;
        u32 i = y * 320 + x;
        if (z <= g.zb[i] && !(once && (v < 0.0f || v >= (f32)q.h))) {
            u32 p = g.tx[o + wrapf(v, q.h)];
            if (p != 0) {
                g.fb[i] = (u8)wb(cm + (p & 255));
                g.zb[i] = z;
            }
        }
    }
}

static void seg(u32 s, bool masked) {
    u32 o = g.l[5] + s * 12;
    u32 li = rw(o + 6);
    Line ln = g.ln[li];
    bool back = rw(o + 8) == 1;
    Side side = g.sd[back ? ln.s1 : ln.s0];
    u32 v1 = g.l[4] + rw(o) * 4;
    u32 v2 = g.l[4] + rw(o + 2) * 4;
    f32 ax = sh(v1) - g.vx;
    f32 ay = sh(v1 + 2) - g.vy;
    f32 bx = sh(v2) - g.vx;
    f32 by = sh(v2 + 2) - g.vy;
    f32 z1 = ax * g.cs + ay * g.sn;
    f32 z2 = bx * g.cs + by * g.sn;
    f32 s1 = ax * g.sn - ay * g.cs;
    f32 s2 = bx * g.sn - by * g.cs;
    f32 u1 = sh(o + 10) + side.x;
    f32 u2 = u1 + bhypot(bx - ax, by - ay);
    if (ln.sp == 48) {
        u1 += (f32)g.t;
        u2 += (f32)g.t;
    }
    if (z1 < 1.0f && z2 < 1.0f) { return; }
    if (z1 < 1.0f) {
        f32 k = (1.0f - z1) / (z2 - z1);
        s1 += (s2 - s1) * k;
        u1 += (u2 - u1) * k;
        z1 = 1.0f;
    }
    if (z2 < 1.0f) {
        f32 k = (1.0f - z2) / (z1 - z2);
        s2 += (s1 - s2) * k;
        u2 += (u1 - u2) * k;
        z2 = 1.0f;
    }
    f32 p1 = 160.0f + s1 * 160.0f / z1;
    f32 p2 = 160.0f + s2 * 160.0f / z2;
    if (p1 >= p2) { return; }
    g.ln[li].seen = 1;
    Sector f = g.sec[side.s];
    bool two = ln.b != NONE;
    Sector r = g.sec[back ? ln.f : (two ? ln.b : ln.f)];
    bool sky = two && f.cf == g.sky && r.cf == g.sky;
    if (sky) { f.c = r.c; }
    if (two && side.mid != 0 && !masked && g.mn < 512) {
        g.ms[g.mn] = s;
        g.mn += 1;
    }
    bool low = (ln.fl & 16) != 0;
    u32 light = f.li;
    if (ax == bx) { light += 16; }
    if (ay == by && light > 15) { light -= 16; }
    u32 x_end = px(p2, 320);
    for (u32 x = px(p1, 320); x < x_end; x++) {
        u32 hi = masked ? 0 : g.hi[x];
        u32 lo = masked ? 168 : g.lo[x];
        if (hi < lo) {
            f32 k = ((f32)x + 0.5f - p1) / (p2 - p1);
            f32 iz = 1.0f / z1 + (1.0f / z2 - 1.0f / z1) * k;
            f32 z = 1.0f / iz;
            f32 u = (u1 / z1 + (u2 / z2 - u1 / z1) * k) * z;
            f32 m = iz * 160.0f;
            u32 cm = shade(light, z);
            u32 yc = maxu(px(84.0f - (f.c - g.vz) * m, lo), hi);
            u32 yf = maxu(px(84.0f - (f.f - g.vz) * m, lo), yc);
            u32 yt = maxu(px(84.0f - (r.c - g.vz) * m, yf), yc);
            u32 yb = maxu(px(84.0f - (r.f - g.vz) * m, yf), yt);
            f32 h = (f32)g.tn[side.mid].h;
            if (masked) {
                f32 top = low ? maxf(f.f, r.f) + h : minf(f.c, r.c);
                wall(x, yt, yb, side.mid, u, top + side.y, z, cm, true);
            } else {
                flat(x, hi, yc, f.c, f.cf, f.li);
                flat(x, yf, lo, f.f, f.ff, f.li);
                if (two) {
                    if (r.c < f.c) {
                        f32 top = (ln.fl & 8) != 0 ? f.c : r.c + (f32)g.tn[side.up].h;
                        wall(x, yc, yt, side.up, u, top + side.y, z, cm, false);
                    }
                    if (r.f > f.f) {
                        f32 top = low ? f.c : r.f;
                        wall(x, yb, yf, side.lo, u, top + side.y, z, cm, false);
                    }
                    g.hi[x] = yt;
                    g.lo[x] = yb;
                } else {
                    wall(x, yc, yf, side.mid, u, (low ? f.f + h : f.c) + side.y, z, cm, false);
                    g.hi[x] = 168;
                }
                if (g.hi[x] >= g.lo[x]) { g.open -= 1; }
            }
        }
    }
}

static u32 behind(u32 o, f32 x, f32 y) {
    return (y - sh(o + 2)) * sh(o + 4) < sh(o + 6) * (x - sh(o)) ? 0 : 1;
}

static void bsp(u32 n) {
    if (g.open == 0) { return; }
    if (n >= 0x8000) {
        u32 o = g.l[6] + (n - 0x8000) * 4;
        u32 cnt = rw(o);
        for (u32 i = 0; i < cnt; i++) { seg(rw(o + 2) + i, false); }
        return;
    }
    u32 o = g.l[7] + n * 28;
    u32 s = behind(o, g.vx, g.vy);
    bsp(rw(o + 24 + s * 2));
    bsp(rw(o + 26 - s * 2));
}

static u32 sector_at(f32 x, f32 y) {
    u32 n = g.c[7] - 1;
    while (n < 0x8000) {
        u32 o = g.l[7] + n * 28;
        n = rw(o + 24 + behind(o, x, y) * 2);
    }
    u32 o = g.l[5] + rw(g.l[6] + (n - 0x8000) * 4 + 2) * 12;
    Line ln = g.ln[rw(o + 6)];
    return rw(o + 8) == 1 ? ln.b : ln.f;
}

static void sprite(u32 sp, u32 fr, u32 rot, f32 x, f32 y, f32 sc, f32 z, u32 cm) {
    u32 i = g.s0;
    while (i + 1 < g.n) {
        i++;
        u32 o = g.dir + i * 16 + 8;
        if (lw(o) == sp) {
            bool one = wb(o + 4) == 65u + fr && (wb(o + 5) == 48 || wb(o + 5) == 49 + rot);
            if (one || (wb(o + 6) == 65u + fr && wb(o + 7) == 49 + rot)) {
                u32 po = off(i);
                f32 left = one ? sh(po + 4) : sh(po) - sh(po + 4);
                patch(po, x - left * sc, y - sh(po + 6) * sc, sc, z, cm, !one);
                return;
            }
        }
    }
}

static void view(void) {
    Thing me = g.th[0];
    g.vx = me.x;
    g.vy = me.y;
    g.vz = minf(g.ez, me.cz - 4.0f);
    g.a = me.a;
    g.cs = bcos(g.a);
    g.sn = bsin(g.a);
    for (u32 i = 0; i < 64000; i++) { g.zb[i] = FAR; }
    for (u32 x = 0; x < 320; x++) {
        g.hi[x] = 0;
        g.lo[x] = 168;
    }
    g.open = 320;
    g.mn = 0;
    bsp(g.c[7] - 1);
    for (u32 i = 0; i < g.mn; i++) { seg(g.ms[i], true); }
    for (u32 i = 1; i < 768; i++) {
        Thing t = g.th[i];
        Kind k = KINDS[t.k];
        f32 dx = t.x - g.vx;
        f32 dy = t.y - g.vy;
        f32 z = dx * g.cs + dy * g.sn;
        if (t.k > 0 && z > 4.0f) {
            f32 sc = 160.0f / z;
            u32 rot = wrapf((batan2(dy, dx) - t.a) * 4.0f / PI + 4.5f, 8);
            bool lit = (t.fl & BRIGHT) != 0 || (t.st == 2 && t.ph == 1 && t.k < 4);
            u32 cm;
            if ((t.fl & FUZZ) != 0) { cm = 0; }
            else if (lit) { cm = g.cm; }
            else { cm = shade(g.sec[sector_at(t.x, t.y)].li, z); }
            sprite(k.sp, t.fr, rot, 160.0f + (dx * g.sn - dy * g.cs) * sc,
                   84.0f - (t.z - g.vz) * sc, sc, z, cm);
        }
    }
    if (me.hp > 0) {
        f32 bob = minf((me.mx * me.mx + me.my * me.my) / 4.0f, 16.0f);
        f32 ph = (f32)g.t * PI / 35.0f;
        bool up = g.ws == 0;
        f32 x = up ? 1.0f + bob * bcos(ph) : 1.0f;
        f32 y = 16.0f + g.wy + (up ? bob * fabsf(bsin(ph)) : 0.0f);
        u32 gun = (u32)GUNS.at((size_t)g.wp);
        u32 fr;
        if (up) {
            fr = g.wp == 5 ? 2 + (g.t / 4) % 2 : 0;
        } else {
            const char *an = ANIM[g.wp];
            fr = ((u32)(u8)an[g.ws * 2 - 2] & 31) - 1;
        }
        u32 cm = g.pw[0] > 0 ? 0 : shade(g.sec[sector_at(me.x, me.y)].li, 64.0f);
        sprite(gun, fr, 0, x, y, 1.0f, -1.0f, cm);
        if (g.flash > 0 && AMMO[g.wp] < 3) {
            u32 fcm = g.cm;
            sprite((gun & 0xffffffu) | 0x46000000u, g.wp == 3 ? fr : 0, 0, x, y, 1.0f, -1.0f, fcm);
        }
    }
}

static void automap(void) {
    Thing me = g.th[0];
    for (u32 i = 0; i < 64000; i++) { g.fb[i] = 0; }
    for (u32 i = 0; i < g.c[2] + 3; i++) {
        Line q = g.ln[minu(i, 1535)];
        u8 c;
        if (q.b == NONE) { c = 176; }
        else if (g.sec[q.f].f != g.sec[q.b].f) { c = 64; }
        else if (g.sec[q.f].c != g.sec[q.b].c) { c = 231; }
        else { c = 0; }
        if (q.seen == 0 && g.pw[3] == 0) { c = 0; }
        if (i >= g.c[2]) {
            f32 a = me.a + (f32)(i - g.c[2]) * 2.4f;
            q.x = me.x;
            q.y = me.y;
            q.dx = bcos(a) * 24.0f;
            q.dy = bsin(a) * 24.0f;
            c = 209;
        }
        f32 n = maxf(fabsf(q.dx), fabsf(q.dy)) / 8.0f;
        if (c > 0) {
            u32 nj = f2u(n) + 1;
            for (u32 j = 0; j < nj; j++) {
                f32 k = minf((f32)j / n, 1.0f);
                u32 x = f2i_u(floorf(160.0f + (q.x + q.dx * k - me.x) / 8.0f));
                u32 y = f2i_u(floorf(84.0f - (q.y + q.dy * k - me.y) / 8.0f));
                if (x < 320 && y < 168) { g.fb[y * 320 + x] = c; }
            }
        }
    }
}

static void status(void) {
    u32 hp = max_i(g.th[0].hp, 0) ? (u32)max_i(g.th[0].hp, 0) : 0;
    hud("STBAR", 0, 0.0f, 168.0f);
    hud("STARMS", 0, 104.0f, 168.0f);
    if (AMMO[g.wp] < 3) { number("STTNUM0", g.am[AMMO[g.wp]], 44.0f, 171.0f, 14.0f); }
    number("STTNUM0", hp, 90.0f, 171.0f, 14.0f);
    hud("STTPRCNT", 0, 90.0f, 171.0f);
    number("STTNUM0", g.ar, 221.0f, 171.0f, 14.0f);
    hud("STTPRCNT", 0, 221.0f, 171.0f);
    for (u32 i = 0; i < 6; i++) {
        f32 x = 111.0f + (f32)(i % 3) * 12.0f;
        f32 y = 172.0f + (f32)(i / 3) * 10.0f;
        if (i < 4 && ((g.own >> ((i + 1) & 31)) & 1) != 0) { hud("STYSNUM2", i, x, y); }
        else { hud("STGNUM2", i, x, y); }
    }
    for (u32 i = 0; i < 3; i++) {
        f32 y = 173.0f + (f32)i * 6.0f;
        number("STYSNUM0", g.am[i], 288.0f, y, 4.0f);
        number("STYSNUM0", MAXAMMO[i] << (g.bag & 31), 314.0f, y, 4.0f);
        if (((g.key >> (i & 31)) & 1) != 0) { hud("STKEYS0", i, 239.0f, 171.0f + (f32)i * 10.0f); }
    }
    number("STYSNUM0", 0, 288.0f, 191.0f, 4.0f);
    number("STYSNUM0", 300u << (g.bag & 31), 314.0f, 191.0f, 4.0f);
    u32 hurt = minu((100 - minu(hp, 100)) / 20, 4);
    if (hp == 0) {
        hud("STFDEAD0", 0, 143.0f, 168.0f);
    } else if (g.pain > 0 || g.refire > 9) {
        hud("STFKILL0", hurt, 143.0f, 168.0f);
    } else if (g.bonus > 6) {
        hud("STFEVL0", hurt, 143.0f, 168.0f);
    } else {
        char name[9];
        memcpy(name, "STFST00", 8);
        name[5] = (char)(name[5] + (int)hurt);
        name[8] = 0;
        hud(name, (g.t / 17 * 7 / 3) % 3, 143.0f, 168.0f);
    }
    if (g.msg > 0) { text("YOU NEED A KEY", 0.0f, 0.0f); }
}

/* -- World ------------------------------------------------------------------ */

static void sound(const char *name, u32 many, f32 x, f32 y);
static void cry(u32 i, const char *name, u32 many);
static void boom(u32 i);
static void blast(u32 i);
static bool fit(u32 i, f32 x, f32 y);
static bool put(u32 i, f32 x, f32 y);
static void hurt(u32 j, i32 amount, u32 src, f32 x, f32 y);
static bool sees(u32 i, u32 j);
static void send_sector(u32 s, u32 mv, f32 dst, f32 spd, u32 wait, f32 ret);
static void act(u32 s, u8 a, u32 n);
static void tagged(u32 tag, u8 a, u32 n);
static void press(u32 s);
static void pull(u32 n, u32 how, u32 i, bool front);
static void sectors(void);
static void go(u32 mode, const char *song, u32 add);
static void leave(bool secret);
static void start(u32 level, bool fresh);

static u32 rnd(void) {
    g.seed = g.seed * 1103515245u + 12345u;
    return (g.seed >> 16) & 255;
}

static f32 spread(f32 k) {
    f32 p = (f32)rnd();
    f32 q = (f32)rnd();
    return (p - q) / 255.0f * k;
}

static i32 roll(u32 n, u32 m) {
    if (n == 0) { return 0; }
    return (i32)((rnd() % n + 1) * m);
}

static void sound(const char *name, u32 many, f32 x, f32 y) {
    u32 v = 0;
    if (many > 1) { v = rnd() % many; }
    u32 o = lump(name, v);
    f32 dx = x - g.th[0].x;
    f32 dy = y - g.th[0].y;
    f32 d = bhypot(dx, dy);
    f32 vol = clampf((1200.0f - d) / 1040.0f, 0.0f, 1.0f) * 0.4f;
    if (vol == 0.0f) { return; }
    f32 pan = d < 1.0f ? 0.0f : (dx * bsin(g.th[0].a) - dy * bcos(g.th[0].a)) / d * 0.6f;
    g.ch = (g.ch + 1) % 8;
    g.sfx[g.ch].p = 0.0f;
    g.sfx[g.ch].o = o + 24;
    g.sfx[g.ch].n = (f32)lw(o + 4) - 34.0f;
    g.sfx[g.ch].l = vol * (1.0f - pan);
    g.sfx[g.ch].r = vol * (1.0f + pan);
}

static void cry(u32 i, const char *name, u32 many) {
    Thing t = g.th[i];
    sound(name, many, t.x, t.y);
}

static u32 spawn(u32 k, f32 x, f32 y, f32 z) {
    u32 i = 1;
    while (i < 767 && g.th[i].k > 0) { i++; }
    Kind q = KINDS[k];
    Sector s = g.sec[sector_at(x, y)];
    Thing nt;
    memset(&nt, 0, sizeof(nt));
    nt.k = k;
    nt.x = x;
    nt.y = y;
    nt.z = z < -30000.0f ? s.f : z;
    nt.mx = 0.0f;
    nt.my = 0.0f;
    nt.mz = 0.0f;
    nt.a = 0.0f;
    nt.r = (f32)q.r;
    nt.h = (f32)q.h;
    nt.fz = s.f;
    nt.cz = s.c;
    nt.hp = (i32)q.hp;
    nt.fl = (u32)q.fl;
    nt.st = 0;
    nt.ph = 0;
    nt.fr = (u32)q.f;
    nt.tm = (u32)q.tc;
    nt.tg = NONE;
    nt.dir = 8;
    nt.mc = 0;
    nt.rt = 8;
    g.th[i] = nt;
    return i;
}

static void boom(u32 i) {
    Thing t = g.th[i];
    Kind q = KINDS[t.k + 1];
    Thing nt = t;
    nt.k = t.k + 1;
    nt.mx = 0.0f;
    nt.my = 0.0f;
    nt.mz = 0.0f;
    nt.fl = (u32)q.fl;
    nt.fr = (u32)q.f;
    nt.tm = (u32)q.tc;
    nt.ph = 0;
    g.th[i] = nt;
    if (t.k > 11) { cry(i, "DSBAREXP", 0); } else { cry(i, "DSFIRXPL", 0); }
    if (t.k == 12) { blast(i); }
}

static void blast(u32 i) {
    Thing t = g.th[i];
    for (u32 j = 0; j < 768; j++) {
        Thing q = g.th[j];
        f32 d = maxf(maxf(fabsf(q.x - t.x), fabsf(q.y - t.y)) - q.r, 0.0f);
        if ((q.fl & SHOOT) != 0 && d < 128.0f && sees(i, j)) {
            hurt(j, (i32)(128.0f - d), t.tg, t.x, t.y);
        }
    }
}

static bool fit(u32 i, f32 x, f32 y) {
    Thing t = g.th[i];
    Sector s = g.sec[sector_at(x, y)];
    g.tf = s.f;
    g.tc = s.c;
    g.td = s.f;
    g.hl = NONE;
    g.ht = NONE;
    for (u32 j = 0; j < 768; j++) {
        Thing q = g.th[j];
        f32 r = t.r + q.r;
        if ((q.fl & (SOLID | SHOOT)) != 0 && j != i && fabsf(q.x - x) < r && fabsf(q.y - y) < r &&
            (t.fl & (SOLID | MISSILE)) != 0) {
            if ((t.fl & MISSILE) == 0 || (j != t.tg && t.z < q.z + q.h && t.z + t.h > q.z)) {
                g.ht = j;
                return false;
            }
        }
    }
    for (u32 j = 0; j < g.c[2]; j++) {
        Line n = g.ln[j];
        f32 px = x - n.x;
        f32 py = y - n.y;
        bool inx = minf(n.dx, 0.0f) < px + t.r && maxf(n.dx, 0.0f) > px - t.r;
        bool iny = minf(n.dy, 0.0f) < py + t.r && maxf(n.dy, 0.0f) > py - t.r;
        if (inx && iny && fabsf(n.dx * py - n.dy * px) < t.r * (fabsf(n.dx) + fabsf(n.dy))) {
            if (n.b == NONE || ((t.fl & MISSILE) == 0 && (n.fl & 1) != 0) ||
                ((t.fl & MONSTER) != 0 && (n.fl & 2) != 0)) {
                g.hl = j;
                return false;
            }
            Sector p = g.sec[n.f];
            Sector q = g.sec[n.b];
            f32 top = minf(p.c, q.c);
            f32 bot = maxf(p.f, q.f);
            if (top - bot < t.h || bot - t.z > 24.0f || top - t.z < t.h) { g.hl = j; }
            g.tc = minf(g.tc, top);
            g.tf = maxf(g.tf, bot);
            g.td = minf(g.td, minf(p.f, q.f));
        }
    }
    return true;
}

static bool put(u32 i, f32 x, f32 y) {
    if (!fit(i, x, y)) { return false; }
    Thing t = g.th[i];
    if ((t.fl & MISSILE) != 0) {
        if (g.tf > t.z || g.tc < t.z + t.h) { return false; }
    } else if (g.tc - g.tf < t.h || g.tc - t.z < t.h || g.tf - t.z > 24.0f ||
               ((t.fl & MONSTER) != 0 && g.tf - g.td > 24.0f)) {
        return false;
    }
    g.hl = NONE;
    g.th[i].x = x;
    g.th[i].y = y;
    g.th[i].fz = g.tf;
    g.th[i].cz = g.tc;
    if ((t.fl & MISSILE) == 0) { g.th[i].z = maxf(t.z, g.tf); }
    if (i == 0 || (t.fl & MONSTER) != 0) {
        for (u32 j = 0; j < g.c[2]; j++) {
            Line n = g.ln[j];
            if (n.sp != 0) {
                bool p = (t.y - n.y) * n.dx < (t.x - n.x) * n.dy;
                bool q = (y - n.y) * n.dx < (x - n.x) * n.dy;
                f32 k = ((x - n.x) * n.dx + (y - n.y) * n.dy) / (n.dx * n.dx + n.dy * n.dy);
                if (p != q && k > -0.01f && k < 1.01f) { pull(j, 1, i, !p); }
            }
        }
    }
    return true;
}

static f32 trace(f32 x, f32 y, f32 z, f32 dx, f32 dy, f32 dz, bool use) {
    f32 best = 1.0f;
    g.hl = NONE;
    for (u32 j = 0; j < g.c[2]; j++) {
        Line n = g.ln[j];
        f32 d = dx * n.dy - dy * n.dx;
        f32 px = n.x - x;
        f32 py = n.y - y;
        f32 t = (px * n.dy - py * n.dx) / d;
        f32 u = (px * dy - py * dx) / d;
        if (d != 0.0f && t > 0.0f && t < best && u >= 0.0f && u <= 1.0f) {
            bool shut = n.b == NONE || (use && n.sp != 0);
            if (!shut) {
                Sector p = g.sec[n.f];
                Sector q = g.sec[n.b];
                f32 h = z + dz * t;
                f32 top = minf(p.c, q.c);
                f32 bot = maxf(p.f, q.f);
                shut = use ? top <= bot : (h <= bot || h >= top);
            }
            if (shut) {
                best = t;
                g.hl = j;
            }
        }
    }
    return best;
}

static bool sees(u32 i, u32 j) {
    Thing t = g.th[i];
    Thing q = g.th[j];
    f32 z = t.z + t.h * 0.75f;
    return trace(t.x, t.y, z, q.x - t.x, q.y - t.y, q.z + q.h * 0.9f - z, false) >= 1.0f ||
           trace(t.x, t.y, z, q.x - t.x, q.y - t.y, q.z + 8.0f - z, false) >= 1.0f;
}

static u32 aim(u32 i, f32 a, f32 range) {
    Thing t = g.th[i];
    f32 c = bcos(a);
    f32 s = bsin(a);
    f32 best = range;
    u32 hit = NONE;
    for (u32 j = 0; j < 768; j++) {
        Thing q = g.th[j];
        f32 dx = q.x - t.x;
        f32 dy = q.y - t.y;
        f32 d = dx * c + dy * s;
        if ((q.fl & SHOOT) != 0 && j != i && d > 0.0f && d - q.r < best &&
            fabsf(dx * s - dy * c) < q.r && fabsf(q.z - t.z) < d * 0.7f + 32.0f && sees(i, j)) {
            best = d - q.r;
            hit = j;
        }
    }
    return hit;
}

static u32 shoot(u32 i, f32 a, f32 range, i32 dmg) {
    Thing t = g.th[i];
    f32 c = bcos(a);
    f32 s = bsin(a);
    u32 j = aim(i, a, range);
    if (j != NONE) {
        Thing q = g.th[j];
        f32 d = bhypot(q.x - t.x, q.y - t.y) - q.r;
        u32 k = ((q.fl & MONSTER) != 0 || j == 0) ? 17u : 16u;
        f32 up = spread(8.0f);
        (void)spawn(k, t.x + c * d, t.y + s * d, q.z + q.h * 0.6f + up);
        hurt(j, dmg, i, t.x, t.y);
        return j;
    }
    f32 z = t.z + 36.0f;
    f32 d = trace(t.x, t.y, z, c * range, s * range, 0.0f, false) * range - 4.0f;
    if (g.hl != NONE) {
        u32 hl = g.hl;
        f32 up = spread(4.0f);
        (void)spawn(16, t.x + c * d, t.y + s * d, z + up);
        pull(hl, 2, i, true);
    }
    return j;
}

static void launch(u32 i, u32 k, f32 a, u32 j) {
    Thing t = g.th[i];
    u32 m = spawn(k, t.x, t.y, t.z + 32.0f);
    f32 spd = (f32)KINDS[k].hp;
    f32 ang = a;
    if (j != NONE) {
        Thing q = g.th[j];
        f32 d = bhypot(q.x - t.x, q.y - t.y);
        g.th[m].mz = (q.z - t.z) / maxf(d, 1.0f) * spd;
        if (i != 0) {
            ang = batan2(q.y - t.y, q.x - t.x);
            if (g.pw[0] > 0) { ang += spread(0.4f); }
        }
    }
    g.th[m].a = ang;
    g.th[m].mx = bcos(ang) * spd;
    g.th[m].my = bsin(ang) * spd;
    g.th[m].tg = i;
    if (k == 12) { cry(i, "DSRLAUNC", 0); } else { cry(i, "DSFIRSHT", 0); }
}

static void hurt(u32 j, i32 amount, u32 src, f32 x, f32 y) {
    Thing t = g.th[j];
    if ((t.fl & SHOOT) == 0) { return; }
    i32 dmg = amount;
    f32 mass = t.k == 7 ? 1000.0f : (t.k == 5 || t.k == 6 ? 400.0f : 100.0f);
    f32 a = batan2(t.y - y, t.x - x);
    if (x != t.x || y != t.y) {
        g.th[j].mx += bcos(a) * (f32)dmg * 12.5f / mass;
        g.th[j].my += bsin(a) * (f32)dmg * 12.5f / mass;
    }
    if (j == 0) {
        if (g.skill == 0) { dmg /= 2; }
        if (g.at > 0) {
            i32 denom = (i32)(4 - g.at);
            i32 save = denom > 0 ? min_i(dmg / denom, (i32)g.ar) : 0;
            g.ar -= (u32)save;
            if (g.ar == 0) { g.at = 0; }
            dmg -= save;
        }
        g.pain = minu(g.pain + (u32)dmg, 100);
    }
    i32 hp = t.hp - dmg;
    g.th[j].hp = hp;
    if (hp <= 0) {
        if (t.k == 14) {
            g.th[j].tg = src;
            boom(j);
            return;
        }
        g.th[j].fl = t.fl & ~3u;
        g.th[j].h = t.h / 4.0f;
        g.th[j].st = 4;
        g.th[j].ph = 0;
        if (j == 0) {
            cry(0, "DSPLDETH", 0);
            return;
        }
        g.kills += 1;
        Monster m = MON[t.k - 2];
        g.th[j].tm = 6;
        g.th[j].fr = m.df;
        if (m.xn > 0 && hp < -(i32)KINDS[t.k].hp) {
            g.th[j].fr = (u32)m.df + m.dn;
            g.th[j].rt = m.xn;
            cry(j, "DSSLOP", 0);
        } else {
            g.th[j].rt = m.dn;
            cry(j, m.die, m.kn);
        }
        if (t.k < 4) {
            u32 d = spawn(t.k == 2 ? 24 : 20, t.x, t.y, -32000.0f);
            g.th[d].fl |= DROPPED;
        }
        if (t.k == 7) {
            u32 left = 0;
            for (u32 qi = 0; qi < 768; qi++) {
                if (g.th[qi].k == 7 && g.th[qi].hp > 0) { left += 1; }
            }
            if (left == 0) { tagged(666, 'l', 0); }
        }
        return;
    }
    if ((t.fl & MONSTER) == 0) {
        if (j == 0) { cry(0, "DSPLPAIN", 0); }
        return;
    }
    if (src != NONE && src != j && (src == 0 || (src < 768 && g.th[src].k != t.k))) { g.th[j].tg = src; }
    Monster m = MON[t.k - 2];
    if (rnd() < m.pc) {
        g.th[j].st = 3;
        g.th[j].fr = m.pf;
        g.th[j].tm = 6;
        cry(j, m.pain, 0);
    } else if (t.st == 0) {
        g.th[j].st = 1;
    }
}

/* -- Doors, lifts and switches ---------------------------------------------- */

static f32 near(u32 s, u32 how) {
    Sector me = g.sec[s];
    f32 v = how == 0 ? me.f : (how == 1 ? -500.0f : (how == 4 ? (f32)me.base : FAR));
    for (u32 i = 0; i < g.c[2]; i++) {
        Line n = g.ln[i];
        if (n.b != NONE && (n.f == s || n.b == s)) {
            Sector o = g.sec[n.f == s ? n.b : n.f];
            if (how == 0) { v = minf(v, o.f); }
            else if (how == 1) { v = maxf(v, o.f); }
            else if (how == 2) { if (o.f > me.f) { v = minf(v, o.f); } }
            else if (how == 3) { v = minf(v, o.c); }
            else { v = minf(v, (f32)o.base); }
        }
    }
    return v;
}

static void send_sector(u32 s, u32 mv, f32 dst, f32 spd, u32 wait, f32 ret) {
    g.sec[s].mv = mv;
    g.sec[s].dst = dst;
    g.sec[s].spd = spd;
    g.sec[s].wait = wait;
    g.sec[s].ret = ret;
    g.sec[s].hold = 0;
    /* rumble */
    Sector q = g.sec[s];
    for (u32 i = 0; i < g.c[2]; i++) {
        Line n = g.ln[i];
        if (n.f == s || n.b == s) {
            if (q.mv == 1) { sound("DSPSTART", 0, n.x, n.y); }
            else if (q.dst > q.c) { sound("DSDOROPN", 0, n.x, n.y); }
            else { sound("DSDORCLS", 0, n.x, n.y); }
            return;
        }
    }
}

static void act(u32 s, u8 a, u32 n) {
    Sector q = g.sec[s];
    if (q.mv != 0 && a != 'i') { return; }
    switch (a) {
        case 'd': send_sector(s, 2, near(s, 3) - 4.0f, 2.0f, 150, q.f); break;
        case 'o': send_sector(s, 2, near(s, 3) - 4.0f, 2.0f, 0, 0.0f); break;
        case 'c': send_sector(s, 2, q.f, 2.0f, 1050, q.c); break;
        case 'r': send_sector(s, 1, minf(near(s, 3), q.c), 1.0f, 0, 0.0f); break;
        case 'f': send_sector(s, 1, near(s, 2), 1.0f, 0, 0.0f); break;
        case 'g':
            g.sec[s].ff = g.sec[g.ln[n].f].ff;
            g.sec[s].sp = 0;
            send_sector(s, 1, near(s, 2), 0.5f, 0, 0.0f);
            break;
        case 'l': send_sector(s, 1, near(s, 0), 1.0f, 0, 0.0f); break;
        case 't': {
            f32 h = near(s, 1);
            send_sector(s, 1, h != q.f ? h + 8.0f : h, 4.0f, 0, 0.0f);
            break;
        }
        case 'p': send_sector(s, 1, near(s, 0), 4.0f, 105, q.f); break;
        case 'i':
            g.sec[s].base = 35;
            g.sec[s].sp = 0;
            break;
        case 's': {
            u32 at = s;
            f32 h = q.f;
            u32 i = 0;
            while (i < g.c[2]) {
                if (i == 0) {
                    h += 8.0f;
                    send_sector(at, 1, h, 0.25f, 0, 0.0f);
                }
                Line e = g.ln[i];
                i++;
                if (e.f == at && e.b != NONE && g.sec[e.b].ff == q.ff && g.sec[e.b].mv == 0) {
                    at = e.b;
                    i = 0;
                }
            }
            break;
        }
        default: {
            /* Donut: the ring rises and the hole sinks to the floor outside. */
            for (u32 i = 0; i < g.c[2]; i++) {
                Line e = g.ln[i];
                if (e.b != NONE && (e.f == s || e.b == s)) {
                    u32 ring = e.f == s ? e.b : e.f;
                    for (u32 j = 0; j < g.c[2]; j++) {
                        Line o = g.ln[j];
                        if (o.b != NONE && (o.f == ring || o.b == ring) && o.f != s && o.b != s) {
                            Sector out = g.sec[o.f == ring ? o.b : o.f];
                            g.sec[ring].ff = out.ff;
                            g.sec[ring].sp = 0;
                            send_sector(ring, 1, out.f, 0.5f, 0, 0.0f);
                            send_sector(s, 1, out.f, 0.5f, 0, 0.0f);
                            return;
                        }
                    }
                }
            }
            break;
        }
    }
}

static void tagged(u32 tag, u8 a, u32 n) {
    for (u32 s = 0; s < g.c[8]; s++) {
        if (g.sec[s].tag == tag) { act(s, a, n); }
    }
}

static void press(u32 s) {
    Side q = g.sd[s];
    for (u32 i = 0; i < 3; i++) {
        u32 t = i == 0 ? q.up : (i == 1 ? q.lo : q.mid);
        u32 n = g.tn[t].n;
        if (t > 0 && (lw(n) & 0xffffu) == 0x5753u) {
            u32 v = texture(n, 0x30000u);
            if (v > 0) {
                if (i == 0) { g.sd[s].up = v; }
                else if (i == 1) { g.sd[s].lo = v; }
                else { g.sd[s].mid = v; }
            }
        }
    }
}

static void pull(u32 n, u32 how, u32 i, bool front) {
    Line q = g.ln[n];
    if (q.sp == 97 && how == 1 && front) {
        for (u32 s = 0; s < g.c[8]; s++) {
            if (g.sec[s].tag == q.tag) {
                for (u32 j = 1; j < 768; j++) {
                    Thing e = g.th[j];
                    if (e.k == 19 && sector_at(e.x, e.y) == s) {
                        Thing t = g.th[i];
                        Thing nt = t;
                        nt.x = e.x;
                        nt.y = e.y;
                        nt.z = g.sec[s].f;
                        nt.a = e.a;
                        nt.mx = 0.0f;
                        nt.my = 0.0f;
                        nt.mz = 0.0f;
                        nt.fz = g.sec[s].f;
                        nt.cz = g.sec[s].c;
                        g.th[i] = nt;
                        if (i == 0) { g.ez = g.sec[s].f + 41.0f; }
                        for (u32 f = 0; f < 2; f++) {
                            f32 x = f == 0 ? t.x : e.x + bcos(e.a) * 20.0f;
                            f32 y = f == 0 ? t.y : e.y + bsin(e.a) * 20.0f;
                            u32 p = spawn(18, x, y, -32000.0f);
                            cry(p, "DSTELEPT", 0);
                        }
                        return;
                    }
                }
            }
        }
        return;
    }
    for (u32 si = 0; si < 34; si++) {
        Special e = SPECIALS[si];
        u32 sp = e.sp;
        if (sp == q.sp && (u32)(e.trig & 3) == how) {
            if (i != 0 && sp != 1 && sp != 88) { return; }
            u32 key = 0;
            if (sp == 26 || sp == 32) { key = 1; }
            else if (sp == 27 || sp == 34) { key = 2; }
            else if (sp == 28 || sp == 33) { key = 4; }
            if ((key & ~g.key) != 0) {
                g.msg = 70;
                cry(0, "DSOOF", 0);
                return;
            }
            if (how == 0 && (sp == 1 || (sp > 25 && sp < 35))) {
                Sector s = g.sec[q.b];
                if (s.mv == 2) {
                    if (s.dst == s.f && s.wait == 0) {
                        send_sector(q.b, 2, near(q.b, 3) - 4.0f, 2.0f, 150, s.f);
                    } else if (i == 0) {
                        send_sector(q.b, 2, s.f, 2.0f, 0, 0.0f);
                    }
                } else {
                    act(q.b, e.act, n);
                }
            } else if (e.act == 'x' || e.act == 'h') {
                leave(e.act == 'h');
            } else {
                tagged(q.tag, e.act, n);
            }
            if (how != 1 && sp != 1 && (sp < 26 || sp > 34)) {
                press(q.s0);
                sound("DSSWTCHN", 0, g.th[0].x, g.th[0].y);
                if (e.trig > 3) {
                    g.sws = q.s0;
                    g.swt = 35;
                }
            }
            if (e.trig < 4) { g.ln[n].sp = 0; }
            return;
        }
    }
}

static void sectors(void) {
    g.moving = 0;
    for (u32 s = 0; s < g.c[8]; s++) {
        Sector q = g.sec[s];
        u32 dim = (u32)near(s, 4);
        u32 t = g.t;
        if (q.sp == 1) { g.sec[s].li = (t / 4 * 7919 + s * 31) % 11 < 2 ? dim : q.base; }
        else if (q.sp == 2 || q.sp == 4) { g.sec[s].li = (t + s * 7) % 20 > 4 ? dim : q.base; }
        else if (q.sp == 3) { g.sec[s].li = (t + s * 7) % 40 > 4 ? dim : q.base; }
        else if (q.sp == 12) { g.sec[s].li = t % 40 > 4 ? dim : q.base; }
        else if (q.sp == 13) { g.sec[s].li = t % 20 > 4 ? dim : q.base; }
        else if (q.sp == 8) {
            u32 d = maxu(q.base - dim, 8);
            u32 mod = d * 2;
            u32 p = mod > 0 ? t * 8 % mod : 0;
            g.sec[s].li = q.base - (p > d ? d * 2 - p : p);
        } else {
            g.sec[s].li = q.base;
        }
        if (q.mv != 0) {
            g.moving = 1;
            if (q.hold > 0) {
                g.sec[s].hold -= 1;
                if (q.hold == 1) { send_sector(s, q.mv, q.ret, q.spd, 0, 0.0f); }
            } else {
                f32 h = q.mv == 1 ? q.f : q.c;
                f32 v = h < q.dst ? minf(h + q.spd, q.dst) : maxf(h - q.spd, q.dst);
                if (q.mv == 1) { g.sec[s].f = v; } else { g.sec[s].c = v; }
                bool jam = false;
                if ((v > h) == (q.mv == 1) && g.sec[s].c - g.sec[s].f < 72.0f) {
                    for (u32 i = 0; i < 768; i++) {
                        Thing tt = g.th[i];
                        if ((tt.fl & SHOOT) != 0 && !jam) {
                            (void)fit(i, tt.x, tt.y);
                            jam = g.tc - g.tf < tt.h && tt.cz - tt.fz >= tt.h;
                        }
                    }
                }
                if (jam) {
                    g.sec[s].f = q.f;
                    g.sec[s].c = q.c;
                    if (q.mv == 2) { send_sector(s, 2, near(s, 3) - 4.0f, q.spd, 150, q.f); }
                } else if (v == q.dst) {
                    if (q.wait > 0) { g.sec[s].hold = q.wait; } else { g.sec[s].mv = 0; }
                }
            }
        }
    }
    if (g.swt > 0) {
        g.swt -= 1;
        if (g.swt == 0) { press(g.sws); }
    }
}

/* -- Monsters --------------------------------------------------------------- */

static bool step(u32 i, u32 d) {
    g.th[i].dir = d;
    if (d == 8) { return false; }
    Thing t = g.th[i];
    f32 a = (f32)d * PI / 4.0f;
    f32 spd = (f32)MON[t.k - 2].spd;
    if (put(i, t.x + bcos(a) * spd, t.y + bsin(a) * spd)) { return true; }
    u32 hl = g.hl;
    if (hl != NONE && g.ln[hl].sp == 1 && g.ln[hl].b != NONE) {
        if (g.sec[g.ln[hl].b].mv == 0) { pull(hl, 0, i, true); }
        return true;
    }
    return false;
}

static void steer(u32 i) {
    Thing t = g.th[i];
    Thing q = g.th[t.tg];
    f32 dx = q.x - t.x;
    f32 dy = q.y - t.y;
    u32 back = t.dir == 8 ? 9 : (t.dir + 4) & 7;
    u32 p = dx > 10.0f ? 0 : (dx < -10.0f ? 4 : 8);
    u32 r = dy > 10.0f ? 2 : (dy < -10.0f ? 6 : 8);
    g.th[i].mc = rnd() & 15;
    if (p != 8 && r != 8) {
        u32 d = p == 0 ? (r == 2 ? 1 : 7) : (r == 2 ? 3 : 5);
        if (d != back && step(i, d)) { return; }
    }
    if (rnd() > 200 || fabsf(dy) > fabsf(dx)) {
        u32 s = p;
        p = r;
        r = s;
    }
    if (p != back && step(i, p)) { return; }
    if (r != back && step(i, r)) { return; }
    if (step(i, t.dir)) { return; }
    u32 s = rnd();
    for (u32 j = 0; j < 8; j++) {
        u32 d = (s & 1) == 0 ? j : 7 - j;
        if (d != back && step(i, d)) { return; }
    }
    if (back < 8 && step(i, back)) { return; }
    g.th[i].dir = 8;
}

static void chase(u32 i) {
    Thing t = g.th[i];
    Monster m = MON[t.k - 2];
    if (t.rt > 0) { g.th[i].rt -= 1; }
    if (t.dir < 8) { g.th[i].a = (f32)t.dir * PI / 4.0f; }
    if (t.tg == NONE || g.th[t.tg].hp <= 0) {
        g.th[i].tg = 0;
        if (g.th[0].hp <= 0) { g.th[i].st = 0; }
        return;
    }
    Thing q = g.th[t.tg];
    f32 d = bhypot(q.x - t.x, q.y - t.y);
    bool near_ = t.k > 3 && d < 44.0f + q.r;
    f32 far = minf(d - (t.k > 3 ? 64.0f : 192.0f), 200.0f);
    bool shot = t.k != 5 && t.k != 6 && t.mc == 0 && t.rt == 0 && (f32)rnd() >= far;
    if ((near_ || shot) && sees(i, t.tg)) {
        g.th[i].st = 2;
        g.th[i].ph = 0;
        g.th[i].fr = 4;
        g.th[i].tm = 8;
        g.th[i].mc = 1;
        g.th[i].a = batan2(q.y - t.y, q.x - t.x);
        return;
    }
    g.th[i].mc -= 1;
    if (t.mc == 0 || !step(i, t.dir)) { steer(i); }
    if (rnd() < 3) { cry(i, m.act, 0); }
}

static void attack(u32 i) {
    Thing t = g.th[i];
    Thing q = g.th[t.tg];
    f32 blur = (g.pw[0] > 0 && t.tg == 0) ? 0.6f : 0.0f;
    f32 a = batan2(q.y - t.y, q.x - t.x) + spread(blur);
    g.th[i].a = a;
    bool near_ = bhypot(q.x - t.x, q.y - t.y) < 44.0f + q.r;
    if (t.k < 4) {
        cry(i, t.k == 2 ? "DSPISTOL" : "DSSHOTGN", 0);
        u32 n = t.k == 2 ? 1u : 3u;
        for (u32 k = 0; k < n; k++) {
            f32 b = a + spread(0.39f);
            i32 dmg = roll(5, 3);
            (void)shoot(i, b, 2048.0f, dmg);
        }
    } else if (t.k == 5 || t.k == 6) {
        cry(i, "DSSGTATK", 0);
        i32 dmg = roll(10, 4);
        if (near_) { hurt(t.tg, dmg, i, t.x, t.y); }
    } else if (near_) {
        cry(i, "DSCLAW", 0);
        i32 dmg = roll(8, t.k == 4 ? 3u : 10u);
        hurt(t.tg, dmg, i, t.x, t.y);
    } else {
        launch(i, t.k == 4 ? 8u : 10u, a, t.tg);
    }
}

static void think(u32 i) {
    Thing t = g.th[i];
    Monster m = MON[t.k - 2];
    Thing me = g.th[0];
    g.th[i].ph += 1;
    u32 ph = t.ph + 1;
    if (t.st == 0) {
        g.th[i].fr = ph & 1;
        g.th[i].tm = 10;
        f32 dx = me.x - t.x;
        f32 dy = me.y - t.y;
        bool front = dx * bcos(t.a) + dy * bsin(t.a) > 0.0f || bhypot(dx, dy) < 64.0f;
        bool heard = g.sec[sector_at(t.x, t.y)].heard > 0;
        if (me.hp > 0 && (heard || front) && ((heard && (t.fl & AMBUSH) == 0) || sees(i, 0))) {
            g.th[i].st = 1;
            g.th[i].tg = 0;
            cry(i, m.see, m.sn);
        }
    } else if (t.st == 1) {
        g.th[i].fr = (ph / 2) & 3;
        g.th[i].tm = g.skill == 4 ? (m.tc + 1) / 2 : m.tc;
        chase(i);
    } else if (t.st == 2) {
        g.th[i].tm = 8;
        if (ph == 3) {
            g.th[i].st = 1;
            g.th[i].tm = 1;
        } else {
            g.th[i].fr = t.k < 4 ? 4 + (ph & 1) : 4 + ph;
            if (ph == m.hit) { attack(i); }
        }
    } else if (t.st == 3) {
        g.th[i].st = 1;
        g.th[i].tm = 1;
    } else {
        g.th[i].tm = 6;
        if (ph < t.rt) { g.th[i].fr += 1; } else { g.th[i].st = 5; }
    }
}

static void thing(u32 i) {
    Thing t = g.th[i];
    if (t.mx != 0.0f || t.my != 0.0f) {
        for (u32 k = 0; k < 2; k++) {
            Thing q = g.th[i];
            f32 x = q.x + q.mx / 2.0f;
            f32 y = q.y + q.my / 2.0f;
            if (q.k == t.k && !put(i, x, y)) {
                if ((t.fl & MISSILE) != 0) {
                    u32 j = g.ht;
                    if (j != NONE) {
                        i32 dmg = roll(8, t.k == 8 ? 3u : (t.k == 10 ? 8u : 20u));
                        hurt(j, dmg, t.tg, t.x, t.y);
                    }
                    boom(i);
                    return;
                }
                u32 hl = g.hl;
                g.th[i].mx = 0.0f;
                g.th[i].my = 0.0f;
                if (i == 0) {
                    if (hl != NONE) {
                        Line n = g.ln[hl];
                        f32 kk = (q.mx * n.dx + q.my * n.dy) / (n.dx * n.dx + n.dy * n.dy);
                        g.th[i].mx = n.dx * kk;
                        g.th[i].my = n.dy * kk;
                    }
                    Thing s = g.th[i];
                    if (!put(i, s.x + s.mx / 2.0f, s.y + s.my / 2.0f) || hl == NONE) {
                        g.th[i].mx = 0.0f;
                        g.th[i].my = 0.0f;
                        if (put(i, x, s.y)) { g.th[i].mx = q.mx; }
                        else if (put(i, s.x, y)) { g.th[i].my = q.my; }
                    }
                }
            }
        }
        if ((t.fl & MISSILE) == 0 && g.th[i].z <= g.th[i].fz) {
            g.th[i].mx *= 0.90625f;
            g.th[i].my *= 0.90625f;
            if (fabsf(g.th[i].mx) + fabsf(g.th[i].my) < 0.06f) {
                g.th[i].mx = 0.0f;
                g.th[i].my = 0.0f;
            }
        }
    }
    if (g.moving != 0 && (t.fl & (FLOAT_ | ONCE)) == 0) {
        Thing q = g.th[i];
        (void)fit(i, q.x, q.y);
        if (g.ht == NONE && g.tc < FAR) {
            g.th[i].fz = g.tf;
            g.th[i].cz = g.tc;
            if (q.z == q.fz || q.z < g.tf) { g.th[i].z = g.tf; }
        }
    }
    Thing q = g.th[i];
    if (q.z != q.fz || q.mz != 0.0f) {
        f32 z = q.z + q.mz;
        if ((q.fl & FLOAT_) == 0) { g.th[i].mz -= 1.0f; }
        if (z <= q.fz || z + q.h > q.cz) {
            if ((q.fl & MISSILE) != 0) {
                boom(i);
                return;
            }
            if (i == 0 && q.mz < -8.0f && z <= q.fz) { cry(0, "DSOOF", 0); }
            z = maxf(minf(z, q.cz - q.h), q.fz);
            g.th[i].mz = 0.0f;
        }
        g.th[i].z = z;
    }
    if (i == 0) { return; }
    if (t.tm > 1) {
        g.th[i].tm -= 1;
        return;
    }
    if ((t.fl & MONSTER) != 0) {
        if (t.st < 5) { think(i); }
        return;
    }
    Kind k = KINDS[t.k];
    g.th[i].tm = k.tc;
    g.th[i].ph += 1;
    if (t.ph + 1 >= k.n && (k.fl & ONCE) != 0) {
        g.th[i].k = 0;
        g.th[i].fl = 0;
        return;
    }
    u32 kn = (u32)k.n;
    g.th[i].fr = (u32)k.f + (kn > 0 ? (t.ph + 1) % kn : 0);
    if (t.k == 15 && t.ph == 2) { blast(i); }
}

/* -- The player ------------------------------------------------------------- */

static void noise(void) {
    u32 s = sector_at(g.th[0].x, g.th[0].y);
    g.sec[s].heard = 2;
    bool more = true;
    while (more) {
        more = false;
        for (u32 i = 0; i < g.c[2]; i++) {
            Line n = g.ln[i];
            if (n.b != NONE) {
                Sector p = g.sec[n.f];
                Sector q = g.sec[n.b];
                u32 v = maxu(p.heard, q.heard);
                if ((n.fl & 64) != 0 && v > 0) { v -= 1; }
                if (minf(p.c, q.c) > maxf(p.f, q.f) && (p.heard < v || q.heard < v)) {
                    g.sec[n.f].heard = maxu(p.heard, v);
                    g.sec[n.b].heard = maxu(q.heard, v);
                    more = true;
                }
            }
        }
    }
}

static void fire(void) {
    f32 a = g.th[0].a;
    u32 am = AMMO[g.wp];
    if (am < 3) {
        if (g.am[am] == 0) { return; }
        g.am[am] -= 1;
        g.flash = 5;
    }
    noise();
    if (g.wp == 0 || g.wp == 5) {
        f32 b = a + spread(0.09f);
        i32 dmg = roll(10, 2);
        u32 j = shoot(0, b, 66.0f, dmg);
        if (g.wp == 5) {
            cry(0, j == NONE ? "DSSAWFUL" : "DSSAWHIT", 0);
        } else if (j != NONE) {
            cry(0, "DSPUNCH", 0);
        }
        if (j != NONE) { g.th[0].a = batan2(g.th[j].y - g.th[0].y, g.th[j].x - g.th[0].x); }
    } else if (g.wp == 4) {
        u32 j = aim(0, a, 1024.0f);
        launch(0, 12, a, j);
    } else {
        cry(0, g.wp == 2 ? "DSSHOTGN" : "DSPISTOL", 0);
        u32 n = g.wp == 2 ? 7u : 1u;
        for (u32 k = 0; k < n; k++) {
            f32 b = a;
            if (g.wp == 2 || g.refire > 0) { b += spread(0.098f); }
            i32 dmg = roll(3, 5);
            (void)shoot(0, b, 2048.0f, dmg);
        }
    }
}

static bool loaded(u32 n) {
    if (n >= 6) { return false; }
    u32 am = AMMO[n];
    return ((g.own >> (n & 31)) & 1) != 0 && (am > 2 || g.am[am] > 0);
}

static void weapon(bool held) {
    if (g.flash > 0) { g.flash -= 1; }
    if (g.nw != g.wp && g.ws == 0) {
        g.wy += 12.0f;
        if (g.wy > 95.0f) {
            g.wp = g.nw;
            if (g.wp == 5) { cry(0, "DSSAWUP", 0); }
        }
        return;
    }
    if (g.wy > 0.0f) {
        g.wy -= 12.0f;
        return;
    }
    if (g.wt > 1) {
        g.wt -= 1;
        return;
    }
    const char *an = ANIM[g.wp];
    if (g.ws > 0 && g.ws * 2 < strlen(an)) {
        g.ws += 1;
    } else {
        g.refire = g.ws > 0 && held ? g.refire + 1 : 0;
        g.ws = 0;
        if (!loaded(g.wp)) {
            static const u32 order[5] = {3, 2, 1, 5, 0};
            for (u32 oi = 0; oi < 5; oi++) {
                if (loaded(order[oi])) {
                    g.nw = order[oi];
                    return;
                }
            }
        }
        if (!held) { return; }
        g.ws = 1;
    }
    g.wt = (u32)(u8)an[g.ws * 2 - 1] - 48;
    if ((u8)an[g.ws * 2 - 2] > 96) { fire(); }
}

static bool ammo(u32 a, u32 n) {
    u32 most = MAXAMMO[a] << (g.bag & 31);
    if (g.am[a] >= most) { return false; }
    g.am[a] = minu(g.am[a] + ((g.skill == 0 || g.skill == 4) ? n * 2 : n), most);
    return true;
}

static bool heal(i32 n, i32 most) {
    if (g.th[0].hp >= most) { return false; }
    g.th[0].hp = min_i(g.th[0].hp + n, most);
    return true;
}

static bool power(u32 i, u32 n) {
    g.pw[i] = n;
    cry(0, "DSGETPOW", 0);
    return true;
}

static void take(u32 j) {
    Thing t = g.th[j];
    bool half = (t.fl & DROPPED) != 0;
    u32 id = KINDS[t.k].id;
    bool ok = false;
    switch (id) {
        case 2001: case 2002: case 2003: case 2005: {
            u32 n = id == 2005 ? 5 : id - 1999;
            bool new_ = ((g.own >> (n & 31)) & 1) == 0;
            u32 add = n == 3 ? 20 : (n == 4 ? 2 : (half ? 4 : 8));
            bool more = AMMO[n] < 3 && ammo(AMMO[n], add);
            if (new_) {
                g.own |= 1u << (n & 31);
                g.nw = n;
                g.bonus = 12;
                cry(0, "DSWPNUP", 0);
            }
            ok = new_ || more;
            break;
        }
        case 2007: ok = ammo(0, half ? 5 : 10); break;
        case 2048: ok = ammo(0, 50); break;
        case 2008: ok = ammo(1, 4); break;
        case 2049: ok = ammo(1, 20); break;
        case 2010: ok = ammo(2, 1); break;
        case 2046: ok = ammo(2, 5); break;
        case 8:
            g.bag = 1;
            (void)ammo(0, 10);
            (void)ammo(1, 4);
            (void)ammo(2, 1);
            ok = true;
            break;
        case 2011: ok = heal(10, 100); break;
        case 2012: ok = heal(25, 100); break;
        case 2014: ok = heal(1, 200) || true; break;
        case 2013: ok = heal(100, 200) || true; break;
        case 2015:
            g.ar = minu(g.ar + 1, 200);
            g.at = maxu(g.at, 1);
            ok = true;
            break;
        case 2018: case 2019: {
            u32 n = id - 2017;
            bool better = g.ar < n * 100;
            if (better) {
                g.ar = n * 100;
                g.at = n;
            }
            ok = better;
            break;
        }
        case 5: case 6: case 13:
            g.key |= id == 5 ? 1u : (id == 6 ? 2u : 4u);
            ok = true;
            break;
        case 2024: ok = power(0, 2100); break;
        case 2025: ok = power(1, 2100); break;
        case 2045: ok = power(2, 4200); break;
        default: ok = power(3, 1); break;
    }
    if (ok) {
        if ((t.fl & COUNT) != 0) { g.items += 1; }
        g.bonus = maxu(g.bonus, 6);
        if (id > 2003 || id < 2001) { cry(0, "DSITEMUP", 0); }
        g.th[j].k = 0;
        g.th[j].fl = 0;
    }
}

static void player(u32 keys, u32 hit, f32 turn) {
    Thing me = g.th[0];
    for (u32 i = 0; i < 3; i++) { if (g.pw[i] > 0) { g.pw[i] -= 1; } }
    if (g.pain > 0) { g.pain -= 1; }
    if (g.bonus > 0) { g.bonus -= 1; }
    if (g.msg > 0) { g.msg -= 1; }
    if (me.hp <= 0) {
        g.ez = maxf(g.ez - 1.0f, me.z + 6.0f);
        if ((hit & 192) != 0) { start(g.level, true); }
        return;
    }
    f32 a = me.a + turn;
    bool slow = (keys & 256) != 0;
    f32 spin = slow ? 0.031f : 0.061f;
    if ((keys & 4) != 0) { a += spin; }
    if ((keys & 8) != 0) { a -= spin; }
    g.th[0].a = a;
    if (me.z <= me.fz) {
        f32 f = (keys & 1) != 0 ? 1.5625f : ((keys & 2) != 0 ? -1.5625f : 0.0f);
        f32 s = (keys & 32) != 0 ? 1.25f : ((keys & 16) != 0 ? -1.25f : 0.0f);
        if (slow) {
            f /= 2.0f;
            s *= 0.6f;
        }
        g.th[0].mx += bcos(a) * f + bsin(a) * s;
        g.th[0].my += bsin(a) * f - bcos(a) * s;
    }
    f32 bob = minf((me.mx * me.mx + me.my * me.my) / 4.0f, 16.0f) / 2.0f * bsin((f32)g.t * PI / 10.0f);
    g.ez += (me.z + 41.0f + bob - g.ez) * 0.5f;
    u32 n = (keys >> 9) & 7;
    if (n > 0 && n < 6) {
        n -= 1;
        if (n == 0 && (g.own & 32) != 0 && g.wp != 5) { n = 5; }
        if ((hit & 0xe00) != 0 && ((g.own >> (n & 31)) & 1) != 0) { g.nw = n; }
    }
    if ((hit & 128) != 0) {
        (void)trace(me.x, me.y, me.z + 32.0f, bcos(a) * 64.0f, bsin(a) * 64.0f, 0.0f, true);
        u32 hl = g.hl;
        if (hl != NONE) {
            Line q = g.ln[hl];
            if (q.sp == 0) { cry(0, "DSNOWAY", 0); }
            else if ((me.y - q.y) * q.dx < (me.x - q.x) * q.dy) { pull(hl, 0, 0, true); }
        }
    }
    weapon((keys & 64) != 0);
    for (u32 j = 1; j < 768; j++) {
        Thing t = g.th[j];
        if ((t.fl & ITEM) != 0 && fabsf(t.x - me.x) < 36.0f && fabsf(t.y - me.y) < 36.0f &&
            t.z - me.z < 56.0f && me.z - t.z < 8.0f) {
            take(j);
        }
    }
    u32 s = sector_at(me.x, me.y);
    Sector q = g.sec[s];
    if (me.z <= q.f) {
        if (q.sp == 9) {
            g.secrets += 1;
            g.sec[s].sp = 0;
        }
        i32 burn = 0;
        if (q.sp == 7) { burn = 5; }
        else if (q.sp == 5) { burn = 10; }
        else if (q.sp == 4 || q.sp == 16 || q.sp == 11) { burn = 20; }
        if (burn > 0 && g.t % 32 == 0 && (g.pw[1] == 0 || q.sp == 11)) { hurt(0, burn, NONE, me.x, me.y); }
        if (q.sp == 11 && g.th[0].hp < 11) { leave(false); }
    }
}

/* -- The game --------------------------------------------------------------- */

static void go(u32 mode, const char *song, u32 add) {
    g.mode = mode;
    g.wipe = 1;
    for (u32 i = 0; i < 64000; i++) { g.old[i] = g.fb[i]; }
    u32 d = rnd() % 16;
    for (u32 i = 0; i < 160; i++) {
        d = minu(d + rnd() % 3 - 1, 16);
        if (d == 16) { d = 0; }
        g.melt[i] = -(i32)d;
    }
    u32 o = lump(song, add);
    g.mus = o;
    g.mp = o + rw(o + 6);
    g.mw = 0;
    for (u32 i = 0; i < 24; i++) { g.vo[i].on = 0; }
    for (u32 i = 0; i < 16; i++) {
        g.vol[i] = 0.8f;
        g.bend[i] = 0.0f;
    }
}

static void leave(bool secret) {
    g.next = secret ? 9 : (g.level == 9 ? 4 : g.level + 1);
    go(3, "D_INTER", 0);
}

static void start(u32 level, bool fresh) {
    if (fresh || g.th[0].hp <= 0) {
        g.th[0].hp = 100;
        g.own = 3;
        g.wp = 1;
        g.nw = 1;
        g.bag = 0;
        g.ar = 0;
        g.at = 0;
        g.am[0] = 50;
        g.am[1] = 0;
        g.am[2] = 0;
    }
    i32 hp = g.th[0].hp;
    g.level = level;
    g.key = 0;
    for (u32 i = 0; i < 4; i++) { g.pw[i] = 0; }
    g.kills = 0;
    g.items = 0;
    g.secrets = 0;
    g.tk = 0;
    g.ti = 0;
    g.ts = 0;
    g.pain = 0;
    g.ws = 0;
    g.wt = 0;
    g.wy = 96.0f;
    g.swt = 0;
    g.map = 0;
    u32 m = find_lump("E1M0", level);
    for (u32 i = 1; i < 9; i++) {
        g.l[i] = off(m + i);
        g.c[i] = lw(g.dir + (m + i) * 16 + 4) / MAP_SIZE[i];
    }
    for (u32 i = 0; i < g.c[8]; i++) {
        u32 o = g.l[8] + i * 26;
        f32 f = sh(o);
        Sector ns;
        memset(&ns, 0, sizeof(ns));
        ns.f = f;
        ns.c = sh(o + 2);
        ns.ff = twin(o + 4);
        ns.cf = twin(o + 12);
        ns.base = rw(o + 20);
        ns.li = 0;
        ns.sp = rw(o + 22);
        ns.tag = rw(o + 24);
        g.sec[i] = ns;
        if (rw(o + 22) == 9) { g.ts += 1; }
    }
    for (u32 i = 0; i < g.c[3]; i++) {
        u32 o = g.l[3] + i * 30;
        Side ns;
        ns.x = sh(o);
        ns.y = sh(o + 2);
        ns.up = texture(o + 4, 0);
        ns.lo = texture(o + 12, 0);
        ns.mid = texture(o + 20, 0);
        ns.s = rw(o + 28);
        g.sd[i] = ns;
    }
    for (u32 i = 0; i < g.c[2]; i++) {
        u32 o = g.l[2] + i * 14;
        u32 p = g.l[4] + rw(o) * 4;
        u32 q = g.l[4] + rw(o + 2) * 4;
        u32 s1 = rw(o + 12);
        Line nl;
        nl.x = sh(p);
        nl.y = sh(p + 2);
        nl.dx = sh(q) - sh(p);
        nl.dy = sh(q + 2) - sh(p + 2);
        nl.fl = rw(o + 4);
        nl.sp = rw(o + 6);
        nl.tag = rw(o + 8);
        nl.s0 = rw(o + 10);
        nl.s1 = s1;
        nl.f = g.sd[rw(o + 10)].s;
        nl.b = s1 == NONE ? NONE : g.sd[s1].s;
        nl.seen = 0;
        g.ln[i] = nl;
    }
    for (u32 i = 0; i < 768; i++) {
        g.th[i].k = 0;
        g.th[i].fl = 0;
    }
    u32 want = g.skill < 2 ? 1 : (g.skill == 2 ? 2 : 4);
    for (u32 i = 0; i < g.c[1]; i++) {
        u32 o = g.l[1] + i * 10;
        u32 id = rw(o + 6);
        u32 fl = rw(o + 8);
        for (u32 k = 1; k < 54; k++) {
            Kind q = KINDS[k];
            if (q.id == id && (fl & want) != 0 && (fl & 16) == 0) {
                u32 j = spawn(k, sh(o), sh(o + 2), -32000.0f);
                g.th[j].a = (f32)(rw(o + 4) / 45) * PI / 4.0f;
                g.th[j].tm = rnd() % 8 + 1;
                if ((fl & 8) != 0) { g.th[j].fl |= AMBUSH; }
                if ((q.fl & MONSTER) != 0) { g.tk += 1; }
                if ((q.fl & COUNT) != 0) { g.ti += 1; }
                if (k == 1) {
                    g.th[0] = g.th[j];
                    g.th[0].hp = hp;
                    g.ez = g.th[j].z + 41.0f;
                    g.th[j].k = 0;
                    g.th[j].fl = 0;
                }
            }
        }
    }
    sectors();
    go(2, "D_E1M0", level);
}

static void page(const char *name) {
    for (u32 i = 0; i < 64000; i++) { g.zb[i] = FAR; }
    hud(name, 0, 0.0f, 0.0f);
}

static void percent(const char *name, u32 v, u32 all, f32 y) {
    hud(name, 0, 50.0f, y);
    number("WINUM0", all == 0 ? 100 : v * 100 / all, 260.0f, y, 12.0f);
    hud("WIPCNT", 0, 260.0f, y);
}

static void frame(u32 keys, u32 hit, f32 turn) {
    if (g.mode == 0) {
        page("TITLEPIC");
        if (hit != 0) {
            g.mode = 1;
            g.skill = 2;
        }
    } else if (g.mode == 1) {
        page("TITLEPIC");
        for (u32 i = 0; i < 64000; i++) { g.fb[i] = (u8)wb(g.cm + 5120 + g.fb[i]); }
        center("M_SKILL", 0, 38.0f);
        f32 y = 63.0f + (f32)g.skill * 16.0f;
        hud("M_JKILL", 0, 48.0f, 63.0f);
        hud("M_ROUGH", 0, 48.0f, 79.0f);
        hud("M_HURT", 0, 48.0f, 95.0f);
        hud("M_ULTRA", 0, 48.0f, 111.0f);
        hud("M_NMARE", 0, 48.0f, 127.0f);
        hud("M_SKULL1", (g.t / 8) % 2, 16.0f, y - 5.0f);
        if ((hit & 1) != 0) { g.skill = (g.skill + 4) % 5; }
        if ((hit & 2) != 0) { g.skill = (g.skill + 1) % 5; }
        if ((hit & 3) != 0) { sound("DSPSTOP", 0, g.th[0].x, g.th[0].y); }
        if ((hit & 192) != 0) {
            sound("DSPISTOL", 0, g.th[0].x, g.th[0].y);
            start(1, true);
        }
    } else if (g.mode == 2) {
        sectors();
        player(keys, hit, turn);
        if (g.mode == 2 && g.wipe == 0) {
            for (u32 i = 0; i < 768; i++) { if (g.th[i].k > 0) { thing(i); } }
        }
        if ((hit & 4096) != 0) { g.map ^= 1; }
    } else if (g.mode == 3) {
        page("WIMAP0");
        center("WILV00", g.level - 1, 2.0f);
        center("WIF", 0, 20.0f);
        percent("WIOSTK", g.kills, g.tk, 60.0f);
        percent("WIOSTI", g.items, g.ti, 85.0f);
        percent("WISCRT2", g.secrets, g.ts, 110.0f);
        if (g.next < 10 && g.level != 8) {
            center("WIENTER", 0, 150.0f);
            center("WILV00", g.next - 1, 168.0f);
        }
        if ((hit & 192) != 0) {
            if (g.level == 8) { go(4, "D_VICTOR", 0); }
            else { start(g.next, false); }
        }
    } else {
        page("CREDIT");
        if ((hit & 192) != 0) { go(0, "D_INTROA", 0); }
    }
}

/* -- Sound ------------------------------------------------------------------ */

static void play(u32 c, u32 note) {
    u32 i = g.gen + 36u * (c == 15 ? 128u + note - 35u : g.ins[c]);
    bool fixed = (rw(i) & 1) != 0 || c == 15;
    u32 voices = (rw(i) & 4) != 0 ? 2u : 1u;
    for (u32 d = 0; d < voices; d++) {
        u32 best = 0;
        f32 most = -1.0f;
        for (u32 j = 0; j < 24; j++) {
            Voice q = g.vo[j];
            f32 s = q.i == 0 ? 1000.0f : q.e1 + (q.on == 0 ? 200.0f : 0.0f);
            if (s > most) {
                most = s;
                best = j;
            }
        }
        u32 o = i + 4 + d * 16;
        f32 n = (f32)(fixed ? wb(i + 3) : note) + sh(o + 14);
        if (d == 1) { n += ((f32)wb(i + 2) / 2.0f - 64.0f) / 32.0f; }
        Voice nv;
        memset(&nv, 0, sizeof(nv));
        nv.i = o;
        nv.n = note;
        nv.c = c;
        nv.v = g.vel[c];
        nv.f = n;
        nv.on = 1;
        nv.p0 = 0.0f;
        nv.p1 = 0.0f;
        nv.e0 = 96.0f;
        nv.e1 = 96.0f;
        g.vo[best] = nv;
    }
}

static void score(void) {
    if (g.mw > 0) {
        g.mw -= 1;
        return;
    }
    for (;;) {
        u32 e = wb(g.mp);
        u32 c = e & 15;
        u32 v = wb(g.mp + 1);
        g.mp += 2;
        u32 cmd = (e >> 4) & 7;
        if (cmd == 0) {
            for (u32 i = 0; i < 24; i++) {
                if (g.vo[i].c == c && g.vo[i].n == (v & 127)) { g.vo[i].on = 0; }
            }
        } else if (cmd == 1) {
            if (v > 127) {
                g.vel[c] = (f32)wb(g.mp) / 127.0f;
                g.mp += 1;
            }
            play(c, v & 127);
        } else if (cmd == 2) {
            g.bend[c] = ((f32)v - 128.0f) / 64.0f;
        } else if (cmd == 4) {
            u32 x = wb(g.mp);
            g.mp += 1;
            if (v == 0) { g.ins[c] = x; }
            if (v == 3) { g.vol[c] = (f32)x / 127.0f; }
        } else if (cmd >= 5) {
            g.mp = g.mus + rw(g.mus + 6);
            return;
        }
        if (e > 127) { break; }
    }
    for (;;) {
        u32 v = wb(g.mp);
        g.mp += 1;
        g.mw = g.mw * 128 + (v & 127);
        if (v < 128) { break; }
    }
    if (g.mw > 0) { g.mw -= 1; }
}

static f32 wave(u32 k, f32 p) {
    f32 q = p - floorf(p);
    f32 s = g.sin[(f2u(q * 1024.0f)) & 1023];
    if (k == 0) { return s; }
    if (k == 1) { return maxf(s, 0.0f); }
    if (k == 2) { return fabsf(s); }
    f32 s2 = g.sin[(f2u((q + 0.25f) * 1024.0f)) & 1023];
    return s * s2 > 0.0f ? fabsf(s) : 0.0f;
}

static void mix(void) {
    for (u32 i = 0; i < 2520; i++) { g.aud[i] = 0.0f; }
    for (u32 part = 0; part < 4; part++) {
        score();
        for (u32 j = 0; j < 24; j++) {
            Voice q = g.vo[j];
            if (q.i > 0) {
                f32 amp[2] = {0.0f, 0.0f};
                f32 inc[2] = {0.0f, 0.0f};
                f32 hz = 880.0f * bexp2((q.f + g.bend[q.c] - 69.0f) / 12.0f);
                f32 vol = sqrtf(q.v * g.vol[q.c]);
                for (u32 vc = 0; vc < 2; vc++) {
                    u32 o = q.i + vc * 7;
                    u32 c = wb(o);
                    u32 ks = f2u(q.f / 6.0f) >> ((c & 16) != 0 ? 0 : 2);
                    u32 s_state = vc == 0 ? q.s0 : q.s1;
                    f32 e_cur = vc == 0 ? q.e0 : q.e1;
                    u32 r;
                    if (q.on == 0) { r = wb(o + 2) & 15; }
                    else if (s_state == 0) { r = wb(o + 1) >> 4; }
                    else if (s_state == 1) { r = wb(o + 1) & 15; }
                    else if ((c & 32) != 0) { r = 0; }
                    else { r = wb(o + 2) & 15; }
                    f32 spd = r == 0 ? 0.0f : bexp2((f32)(r * 4 + ks) / 4.0f - 1.0f) / 140.0f;
                    if (q.on == 1 && s_state == 0) {
                        e_cur = r == 15 ? 0.0f : e_cur * maxf(1.0f - spd * 2.5f, 0.0f) - 0.1f;
                        if (e_cur <= 0.0f) {
                            e_cur = 0.0f;
                            s_state = 1;
                        }
                    } else {
                        e_cur = minf(e_cur + spd * 2.44f, 96.0f);
                        f32 hold = (f32)(wb(o + 2) >> 4) * 3.0f;
                        if (q.on == 1 && s_state == 1 && e_cur >= hold) {
                            e_cur = hold;
                            s_state = 2;
                        }
                    }
                    f32 tl = (f32)(wb(o + 5) & 63);
                    if (vc == 1) { tl = 63.0f - (63.0f - tl) * vol; }
                    amp[vc] = bexp2((e_cur + tl * 0.75f) / -6.02f);
                    u32 mult = c & 15;
                    inc[vc] = hz * (mult == 0 ? 0.5f : (f32)mult) / 44100.0f;
                    if (vc == 0) { q.e0 = e_cur; q.s0 = s_state; }
                    else { q.e1 = e_cur; q.s1 = s_state; }
                }
                u32 fb = wb(q.i + 6);
                f32 back = (fb & 14) == 0 ? 0.0f : bexp2((f32)(fb >> 1) - 7.0f);
                for (u32 sm = 0; sm < 315; sm++) {
                    f32 m = wave(wb(q.i + 3), q.p0 + (q.m0 + q.m1) * back) * amp[0];
                    q.m1 = q.m0;
                    q.m0 = m;
                    f32 s = wave(wb(q.i + 10), q.p1 + ((fb & 1) == 0 ? m * 4.0f : 0.0f)) * amp[1];
                    if ((fb & 1) != 0) { s += m; }
                    q.p0 += inc[0];
                    q.p1 += inc[1];
                    u32 at = (part * 315 + sm) * 2;
                    g.aud[at] += s * 0.07f;
                    g.aud[at + 1] += s * 0.07f;
                }
                q.p0 -= floorf(q.p0);
                q.p1 -= floorf(q.p1);
                if (q.on == 0 && q.e1 >= 96.0f) { q.i = 0; }
                g.vo[j] = q;
            }
        }
    }
    for (u32 j = 0; j < 8; j++) {
        Sfx q = g.sfx[j];
        for (u32 i = 0; i < 1260; i++) {
            if (q.p < q.n) {
                u32 at = q.o + f2u(q.p);
                f32 k = q.p - floorf(q.p);
                f32 s = ((f32)wb(at) * (1.0f - k) + (f32)wb(at + 1) * k - 128.0f) / 128.0f;
                g.aud[i * 2] += s * q.l;
                g.aud[i * 2 + 1] += s * q.r;
                q.p += 0.25f;
            }
        }
        g.sfx[j].p = q.p;
    }
}

/* -- Boot and tick ---------------------------------------------------------- */

static void boot(void) {
    init_kinds();
    g.n = lw(4);
    g.dir = lw(8);
    g.cm = lump("COLORMAP", 0);
    g.pal = lump("PLAYPAL", 0);
    g.gen = lump("GENMIDI", 0) + 8;
    g.s0 = find_lump("S_START", 0);
    g.sky = find_lump("F_SKY1", 0);
    g.nuke = find_lump("NUKAGE1", 0);
    for (u32 i = 0; i < 1024; i++) { g.sin[i] = bsin((f32)i * PI / 512.0f); }
    u32 t1 = lump("TEXTURE1", 0);
    u32 pn = lump("PNAMES", 0) + 4;
    u32 at = 0;
    g.tcount = lw(t1) + 1;
    for (u32 i = 1; i < g.tcount; i++) {
        u32 o = t1 + lw(t1 + i * 4);
        u32 tw = rw(o + 12);
        u32 h = rw(o + 14);
        g.tn[i].w = tw;
        g.tn[i].h = h;
        g.tn[i].o = at;
        g.tn[i].n = o;
        u32 patches = rw(o + 20);
        for (u32 j = 0; j < patches; j++) {
            u32 q = o + 22 + j * 10;
            u32 p = off(twin(pn + rw(q + 4) * 8));
            u32 cols = rw(p);
            for (u32 c = 0; c < cols; c++) {
                u32 x = (u32)shs(q) + c;
                if (x < tw) {
                    u32 s = p + lw(p + 8 + c * 4);
                    while (wb(s) != 255) {
                        u32 nr = wb(s + 1);
                        for (u32 r = 0; r < nr; r++) {
                            u32 y = (u32)shs(q + 2) + wb(s) + r;
                            if (y < h) { g.tx[at + x * h + y] = (u16)(256u | wb(s + 3 + r)); }
                        }
                        s += nr + 4;
                    }
                }
            }
        }
        at += tw * h;
        if (lw(o) == cc4("SKY1")) { g.skyt = i; }
        if (lw(o) == cc4("SLAD") && lw(o + 4) == cc4("RIP1")) { g.slime = i; }
    }
    go(0, "D_INTROA", 0);
}

/* -- Public API ------------------------------------------------------------- */

int doom_load_wad(const void *data, unsigned long size) {
    if (size == 0 || size > DOOM_WAD_MAX) { return -1; }
    memset(g.wad, 0, sizeof(g.wad));
    memcpy(g.wad, data, size);
    g.n = 0;
    return 0;
}

void doom_tick(uint32_t keys, float turn) {
    if (g.n == 0) { boot(); }
    g.t += 1;
    u32 hit = keys & ~g.keys;
    g.keys = keys;
    if (g.wipe != 2) {
        frame(keys, hit, turn);
        if (g.wipe == 1) { frame(0, 0, 0.0f); }
        if (g.mode == 2) {
            if (g.map != 0) { automap(); } else { view(); }
            for (u32 i = 0; i < 64000; i++) { g.zb[i] = FAR; }
            status();
        }
        if (g.wipe == 1) { g.wipe = 2; }
    }
    u32 tint = 0;
    if (g.mode == 2) {
        if (g.pw[1] > 140 || (g.pw[1] & 8) != 0) { tint = 13; }
        if (g.bonus > 0) { tint = 9 + minu((g.bonus + 7) / 8, 3); }
        if (g.pain > 0) { tint = minu((g.pain + 7) / 8, 7) + 1; }
    }
    u32 pal = g.pal + tint * 768;
    bool busy = false;
    for (u32 x = 0; x < 320; x++) {
        u32 d = g.wipe == 2 ? (u32)max_i(g.melt[x / 2], 0) : 200;
        for (u32 y = 0; y < 200; y++) {
            u8 c = y < d ? g.fb[y * 320 + x] : g.old[(y - d) * 320 + x];
            u32 p = pal + (u32)c * 3;
            g.out[y * 320 + x] = 0xff000000u | wb(p) | (wb(p + 1) << 8) | (wb(p + 2) << 16);
        }
        if (d < 200) { busy = true; }
    }
    if (g.wipe == 2) {
        for (u32 i = 0; i < 160; i++) {
            i32 d = g.melt[i];
            g.melt[i] = d + (d < 0 ? 1 : (d < 16 ? d + 1 : 8));
        }
        if (!busy) { g.wipe = 0; }
    }
    mix();
}

const uint32_t *doom_framebuffer(void) { return g.out; }
const float *doom_audio(void) { return g.aud; }
uint32_t doom_mode(void) { return g.mode; }
uint32_t doom_level(void) { return g.level; }
uint32_t doom_tic(void) { return g.t; }

void doom_player(float *x, float *y, float *a, int32_t *hp) {
    *x = g.th[0].x;
    *y = g.th[0].y;
    *a = g.th[0].a;
    *hp = g.th[0].hp;
}

uint32_t doom_kills(void) { return g.kills; }

void doom_stats(uint32_t *kills, uint32_t *total_kills, uint32_t *items,
                uint32_t *secrets, uint32_t *key, uint32_t *own) {
    *kills = g.kills;
    *total_kills = g.tk;
    *items = g.items;
    *secrets = g.secrets;
    *key = g.key;
    *own = g.own;
}

unsigned long doom_state_size(void) { return sizeof(G); }
void doom_state_save(void *dst) { memcpy(dst, &g, sizeof(G)); }
int doom_state_restore(const void *src) {
    memcpy(&g, src, sizeof(G));
    return 0;
}

void doom_start_level(uint32_t level, int fresh) {
    if (g.n == 0) { boot(); }
    if (level < 1) { level = 1; }
    if (level > 9) { level = 9; }
    start(level, fresh != 0);
}

void doom_set_skill(uint32_t skill) {
    if (skill > 4) { skill = 4; }
    g.skill = skill;
}


/* -- Deterministic autoplay driver ------------------------------------------ */

static u32 bot_auto, bot_stuck, bot_turn_ticks, bot_turn_dir, bot_use_cd;
static f32 bot_px, bot_py;

void doom_bot_reset(void) {
    bot_auto = 0;
    bot_stuck = 0;
    bot_turn_ticks = 0;
    bot_turn_dir = 0;
    bot_use_cd = 0;
    bot_px = 0.0f;
    bot_py = 0.0f;
}

void doom_bot_think(uint32_t *keys_out, float *turn_out) {
    u32 keys = 0;
    f32 turn = 0.0f;
    u32 phase = g.t & 3u;
    if (g.mode == 0) {
        if (phase == 0) { keys = 64; }
    } else if (g.mode == 1) {
        if (phase == 0) { keys = 64; }
    } else if (g.mode == 3 || g.mode == 4) {
        if (phase == 0) { keys = 64; }
    } else if (g.mode == 2 && g.wipe == 0) {
        Thing me = g.th[0];
        u32 target = NONE;
        f32 best = 1500.0f;
        for (u32 j = 1; j < 768; j++) {
            Thing q = g.th[j];
            if ((q.fl & MONSTER) != 0 && (q.fl & SHOOT) != 0 && q.hp > 0) {
                f32 d = bhypot(q.x - me.x, q.y - me.y);
                if (d < best) {
                    best = d;
                    target = j;
                }
            }
        }
        if (target != NONE) {
            Thing q = g.th[target];
            f32 want = batan2(q.y - me.y, q.x - me.x);
            f32 diff = want - me.a;
            while (diff > PI) { diff -= PI * 2.0f; }
            while (diff < -PI) { diff += PI * 2.0f; }
            turn = clampf(diff, -0.12f, 0.12f);
            if (bot_use_cd > 0) { bot_use_cd -= 1; }
            (void)trace(me.x, me.y, me.z + 32.0f, bcos(me.a) * 64.0f, bsin(me.a) * 64.0f, 0.0f, true);
            if (g.hl != NONE && g.ln[g.hl].sp != 0 && bot_use_cd == 0) {
                keys |= 128u;
                bot_use_cd = 20;
            }
            if (fabsf(diff) < 0.45f && best > 80.0f) { keys |= 1u; }
            if (fabsf(diff) < 0.12f && sees(0, target)) { keys |= 64u; }
            bot_stuck = 0;
            bot_turn_ticks = 0;
        } else {
            if (bot_use_cd > 0) { bot_use_cd -= 1; }
            (void)trace(me.x, me.y, me.z + 32.0f, bcos(me.a) * 64.0f, bsin(me.a) * 64.0f, 0.0f, true);
            if (g.hl != NONE && g.ln[g.hl].sp != 0 && bot_use_cd == 0) {
                keys |= 128u;
                bot_use_cd = 20;
            }
            f32 moved = fabsf(me.x - bot_px) + fabsf(me.y - bot_py);
            bot_px = me.x;
            bot_py = me.y;
            if (bot_turn_ticks > 0) {
                bot_turn_ticks -= 1;
                keys |= bot_turn_dir == 0 ? 8u : 4u;
            } else if (moved < 0.35f) {
                bot_stuck += 1;
                if (bot_stuck > 10) {
                    bot_turn_ticks = 40;
                    bot_turn_dir ^= 1;
                    bot_stuck = 0;
                    keys |= bot_turn_dir == 0 ? 8u : 4u;
                } else {
                    keys |= 1u;
                }
            } else {
                bot_stuck = 0;
                keys |= 1u;
            }
        }
    }
    *keys_out = keys;
    *turn_out = turn;
}
