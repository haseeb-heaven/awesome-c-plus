/* fc_base.cp — shared value types, bump arena, interned strings, colours.
 *
 * Wave 0 implementation of fc_base.hp.  Arena offsets are 4-byte aligned and
 * Fibonacci-hashed intern strings give O(1) lookups for tag/attr names.
 */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "../include/fc_base.hp"

void *fc_mem_alloc(size_t n) { return malloc(n); }
void *fc_mem_calloc(size_t n, size_t size) { return calloc(n, size); }
void *fc_mem_realloc(void *p, size_t n) { return realloc(p, n); }
void fc_mem_free(void *p) { free(p); }

const char *fc_version(void) { return FC_VERSION; }

/* ------------------------------------------------------------------ */
/* colours                                                            */
/* ------------------------------------------------------------------ */

static int fc_hex_digit(int c) {
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

static int fc_hex_n(const char *s, int n, unsigned *out) {
    int i;
    unsigned v = 0;
    for (i = 0; i < n; i++) {
        int d = fc_hex_digit((unsigned char)s[i]);
        if (d < 0)
            return -1;
        v = (v << 4) | (unsigned)d;
    }
    *out = v;
    return 0;
}

typedef struct fc_named_color {
    const char *name;
    unsigned rgb;
} fc_named_color;

static const fc_named_color fc_named_colors[] = {
    {"black", 0x000000u}, {"white", 0xFFFFFFu}, {"red", 0xFF0000u},
    {"green", 0x008000u}, {"blue", 0x0000FFu}, {"yellow", 0xFFFF00u},
    {"cyan", 0x00FFFFu}, {"magenta", 0xFF00FFu}, {"gray", 0x808080u},
    {"grey", 0x808080u}, {"silver", 0xC0C0C0u}, {"maroon", 0x800000u},
    {"olive", 0x808000u}, {"lime", 0x00FF00u}, {"aqua", 0x00FFFFu},
    {"teal", 0x008080u}, {"navy", 0x000080u}, {"fuchsia", 0xFF00FFu},
    {"purple", 0x800080u}, {"orange", 0xFFA500u},
    {(const char *)0, 0u}};

int fc_color_parse(const char *s, fc_color *out) {
    if (s == (const char *)0 || out == (fc_color *)0)
        return -1;
    while (*s == ' ' || *s == '\t' || *s == '\n')
        s++;
    if (*s == '#') {
        size_t n = strlen(s + 1);
        while (n > 0 && (s[1 + n - 1] == ' ' || s[1 + n - 1] == '\t' || s[1 + n - 1] == '\n' || s[1 + n - 1] == ';'))
            n--;
        if (n == 3) {
            unsigned r = 0, g = 0, b = 0;
            if (fc_hex_n(s + 1, 1, &r) != 0 || fc_hex_n(s + 2, 1, &g) != 0 ||
                fc_hex_n(s + 3, 1, &b) != 0)
                return -1;
            out->r = (float)(r * 17u) / 255.0f;
            out->g = (float)(g * 17u) / 255.0f;
            out->b = (float)(b * 17u) / 255.0f;
            out->a = 1.0f;
            return 0;
        }
        if (n == 6 || n == 8) {
            unsigned r = 0, g = 0, b = 0, a = 255u;
            if (fc_hex_n(s + 1, 2, &r) != 0 || fc_hex_n(s + 3, 2, &g) != 0 ||
                fc_hex_n(s + 5, 2, &b) != 0)
                return -1;
            if (n == 8 && fc_hex_n(s + 7, 2, &a) != 0)
                return -1;
            out->r = (float)r / 255.0f;
            out->g = (float)g / 255.0f;
            out->b = (float)b / 255.0f;
            out->a = (float)a / 255.0f;
            return 0;
        }
        return -1;
    }
    if (s[0] == 'r' && s[1] == 'g' && s[2] == 'b') {
        const char *p = strchr(s, '(');
        double comps[4] = {0.0, 0.0, 0.0, 255.0};
        int idx = 0;
        int has_alpha = 0;
        if (p == (const char *)0)
            return -1;
        p++;
        while (*p != '\0' && *p != ')' && idx < 4) {
            char *end;
            double v;
            while (*p == ' ' || *p == ',' || *p == '\t' || *p == '/')
                p++;
            if (*p == '\0' || *p == ')')
                break;
            end = (char *)p;
            v = strtod(p, &end);
            if (end == p)
                return -1;
            comps[idx++] = v;
            p = end;
        }
        if (idx < 3)
            return -1;
        if (idx >= 4)
            has_alpha = 1;
        if (comps[0] < 0.0) comps[0] = 0.0;
        if (comps[1] < 0.0) comps[1] = 0.0;
        if (comps[2] < 0.0) comps[2] = 0.0;
        if (comps[0] > 255.0) comps[0] = 255.0;
        if (comps[1] > 255.0) comps[1] = 255.0;
        if (comps[2] > 255.0) comps[2] = 255.0;
        out->r = (float)comps[0] / 255.0f;
        out->g = (float)comps[1] / 255.0f;
        out->b = (float)comps[2] / 255.0f;
        if (has_alpha) {
            double a = comps[3];
            if (a < 0.0) a = 0.0;
            if (a <= 1.0) {
                out->a = (float)a;
            } else {
                if (a > 255.0) a = 255.0;
                out->a = (float)(a / 255.0);
            }
        } else {
            out->a = 1.0f;
        }
        return 0;
    }
    {
        char name[32];
        size_t i = 0;
        while (s[i] != '\0' && s[i] != ' ' && s[i] != ';' && s[i] != '\t' && i + 1 < sizeof(name)) {
            ((unsigned char *)name)[i] = (unsigned char)tolower((unsigned char)s[i]);
            i++;
        }
        name[i] = '\0';
        if (strcmp(name, "transparent") == 0) {
            out->r = 0.0f; out->g = 0.0f; out->b = 0.0f; out->a = 0.0f;
            return 0;
        }
        for (i = 0; fc_named_colors[i].name != (const char *)0; i++) {
            if (strcmp(name, fc_named_colors[i].name) == 0) {
                unsigned v = fc_named_colors[i].rgb;
                out->r = (float)((v >> 16) & 0xFFu) / 255.0f;
                out->g = (float)((v >> 8) & 0xFFu) / 255.0f;
                out->b = (float)(v & 0xFFu) / 255.0f;
                out->a = 1.0f;
                return 0;
            }
        }
        return -1;
    }
}

uint32_t fc_color_pack_rgba8(const fc_color *c) {
    unsigned r, g, b, a;
    if (c == (fc_color *)0)
        return 0u;
    r = (unsigned)(c->r * 255.0f + 0.5f);
    g = (unsigned)(c->g * 255.0f + 0.5f);
    b = (unsigned)(c->b * 255.0f + 0.5f);
    a = (unsigned)(c->a * 255.0f + 0.5f);
    if (r > 255u) r = 255u;
    if (g > 255u) g = 255u;
    if (b > 255u) b = 255u;
    if (a > 255u) a = 255u;
    return (r << 24) | (g << 16) | (b << 8) | a;
}

int fc_color_eq(const fc_color *a, const fc_color *b) {
    if (a == (fc_color *)0 || b == (fc_color *)0)
        return 0;
    return a->r == b->r && a->g == b->g && a->b == b->b && a->a == b->a;
}

/* ------------------------------------------------------------------ */
/* rects                                                              */
/* ------------------------------------------------------------------ */

fc_rect fc_rect_make(float x, float y, float w, float h) {
    fc_rect r;
    r.x = x;
    r.y = y;
    r.w = w;
    r.h = h;
    return r;
}

int fc_rect_intersect(const fc_rect *a, const fc_rect *b, fc_rect *out) {
    float x0, y0, x1, y1;
    if (a == (fc_rect *)0 || b == (fc_rect *)0 || out == (fc_rect *)0)
        return 0;
    x0 = a->x > b->x ? a->x : b->x;
    y0 = a->y > b->y ? a->y : b->y;
    x1 = (a->x + a->w) < (b->x + b->w) ? (a->x + a->w) : (b->x + b->w);
    y1 = (a->y + a->h) < (b->y + b->h) ? (a->y + a->h) : (b->y + b->h);
    if (x1 <= x0 || y1 <= y0) {
        out->x = 0.0f; out->y = 0.0f; out->w = 0.0f; out->h = 0.0f;
        return 0;
    }
    out->x = x0;
    out->y = y0;
    out->w = x1 - x0;
    out->h = y1 - y0;
    return 1;
}

int fc_rect_contains(const fc_rect *a, float x, float y) {
    if (a == (fc_rect *)0)
        return 0;
    return x >= a->x && y >= a->y && x < a->x + a->w && y < a->y + a->h;
}

/* ------------------------------------------------------------------ */
/* selftest                                                           */
/* ------------------------------------------------------------------ */

static int fc_base_check(const char *name, int ok) {
    fprintf(stderr, "fc_base: %-34s %s\n", name, ok ? "ok" : "FAIL");
    return ok ? 0 : 1;
}

int fc_base_selftest(void) {
    int fails = 0;
    FCArena a;
    FCIntern t;
    fc_color c;
    fc_rect r1, r2, out;
    fc_arena_stats st;
    char *p;
    uint32_t id1, id2, idoff;

    fails += fc_base_check("arena init", a.init(64u) == 0);
    idoff = a.alloc(16u);
    p = (char *)a.ptr(idoff);
    fails += fc_base_check("arena alloc 4-byte aligned", idoff != FC_NONE_ID && (idoff & 3u) == 0u && p != (char *)0);
    if (p != (char *)0) {
        memcpy(p, "falco", 6u);
        fails += fc_base_check("arena write/read", strcmp(p, "falco") == 0);
    }
    a.reset();
    fails += fc_base_check("arena reset", a.len == 0u);
    a.stats_of(&st);
    fails += fc_base_check("arena stats capacity", st.capacity >= 64u);
    a.drop();

    fails += fc_base_check("intern init", t.init() == 0);
    fails += fc_base_check("intern empty is id 0", t.count() == 1u && strcmp(t.str(0u), "") == 0);
    id1 = t.cstr("div");
    id2 = t.cstr("div");
    fails += fc_base_check("intern dedupe", id1 != FC_NONE_ID && id1 == id2 && t.length_of(id1) == 3u);
    fails += fc_base_check("intern lookup", t.id("div", 3u) == id1 && strcmp(t.str(id1), "div") == 0);
    fails += fc_base_check("intern distinct", t.cstr("span") != id1);
    fails += fc_base_check("intern missing", t.id("nope", 4u) == FC_NONE_ID);
    t.drop();

    fails += fc_base_check("color #rgb", fc_color_parse("#f08", &c) == 0 && fc_color_pack_rgba8(&c) == 0xFF0088FFu);
    fails += fc_base_check("color #rrggbb", fc_color_parse("#0969da", &c) == 0 && fc_color_pack_rgba8(&c) == 0x0969daffu);
    fails += fc_base_check("color #rrggbbaa", fc_color_parse("#11223380", &c) == 0 && fc_color_pack_rgba8(&c) == 0x11223380u);
    fails += fc_base_check("color rgb()", fc_color_parse("rgb(255, 0, 0)", &c) == 0 && fc_color_pack_rgba8(&c) == 0xFF0000FFu);
    fails += fc_base_check("color rgba()", fc_color_parse("rgba(0,0,0,0.5)", &c) == 0 && c.a > 0.49f && c.a < 0.51f);
    fails += fc_base_check("color named", fc_color_parse("blue", &c) == 0 && fc_color_pack_rgba8(&c) == 0x0000FFFFu);
    fails += fc_base_check("color transparent", fc_color_parse("transparent", &c) == 0 && fc_color_pack_rgba8(&c) == 0x00000000u);
    fails += fc_base_check("color invalid", fc_color_parse("#12", &c) != 0 && fc_color_parse("notacolor", &c) != 0);

    r1 = fc_rect_make(10.0f, 10.0f, 100.0f, 50.0f);
    r2 = fc_rect_make(60.0f, 20.0f, 100.0f, 50.0f);
    fails += fc_base_check("rect intersect", fc_rect_intersect(&r1, &r2, &out) == 1 && out.x == 60.0f && out.y == 20.0f && out.w == 50.0f && out.h == 40.0f);
    r2 = fc_rect_make(200.0f, 200.0f, 10.0f, 10.0f);
    fails += fc_base_check("rect disjoint", fc_rect_intersect(&r1, &r2, &out) == 0);
    fails += fc_base_check("rect contains", fc_rect_contains(&r1, 50.0f, 25.0f) == 1 && fc_rect_contains(&r1, 111.0f, 25.0f) == 0);

    fprintf(stderr, "fc_base: %s (%d failure%s)\n", fails == 0 ? "PASS" : "FAIL", fails, fails == 1 ? "" : "s");
    return fails == 0 ? 0 : 1;
}
