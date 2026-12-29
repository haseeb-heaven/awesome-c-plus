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

const char *fc_version(void) { return FC_VERSION; }

/* ------------------------------------------------------------------ */
/* arena                                                              */
/* ------------------------------------------------------------------ */

int fc_arena_init(fc_arena *a, uint32_t initial_cap) {
    if (initial_cap < 64u)
        initial_cap = 64u;
    a->data = (unsigned char *)malloc(initial_cap);
    if (a->data == (unsigned char *)0) {
        a->len = 0;
        a->cap = 0;
        return -1;
    }
    a->len = 0;
    a->cap = initial_cap;
    return 0;
}

void fc_arena_drop(fc_arena *a) {
    if (a == (fc_arena *)0)
        return;
    if (a->data != (unsigned char *)0)
        free(a->data);
    a->data = (unsigned char *)0;
    a->len = 0;
    a->cap = 0;
}

void fc_arena_reset(fc_arena *a) {
    if (a != (fc_arena *)0)
        a->len = 0;
}

uint32_t fc_arena_alloc(fc_arena *a, uint32_t bytes) {
    uint32_t aligned;
    uint32_t off;
    if (a == (fc_arena *)0 || a->data == (unsigned char *)0)
        return FC_NONE_ID;
    aligned = (bytes + 3u) & ~3u;
    if (aligned > a->cap || a->len > a->cap - aligned) {
        uint32_t ncap = a->cap == 0 ? 64u : a->cap;
        unsigned char *grown;
        while (ncap < a->len + aligned) {
            if (ncap > 0x7FFFFFFFu)
                return FC_NONE_ID;
            ncap *= 2u;
        }
        grown = (unsigned char *)realloc(a->data, ncap);
        if (grown == (unsigned char *)0)
            return FC_NONE_ID;
        a->data = grown;
        a->cap = ncap;
    }
    off = a->len;
    a->len += aligned;
    memset(a->data + off, 0, aligned);
    return off;
}

void * CPLUS_NULLABLE fc_arena_ptr(const fc_arena *a, uint32_t off) {
    if (a == (fc_arena *)0 || a->data == (unsigned char *)0 || off == FC_NONE_ID)
        return (void *)0;
    if (off >= a->len)
        return (void *)0;
    return (void *)(a->data + off);
}

uint32_t fc_arena_copy(fc_arena *a, const void *src, uint32_t len) {
    uint32_t off = fc_arena_alloc(a, len);
    if (off == FC_NONE_ID)
        return FC_NONE_ID;
    if (len > 0 && src != (const void *)0)
        memcpy(a->data + off, src, len);
    return off;
}

void fc_arena_stats_of(const fc_arena *a, fc_arena_stats *out) {
    if (out == (fc_arena_stats *)0)
        return;
    if (a == (fc_arena *)0) {
        out->live_bytes = 0;
        out->capacity = 0;
        out->allocations = 0;
        return;
    }
    out->live_bytes = a->len;
    out->capacity = a->cap;
    out->allocations = a->len / 4u;
}

/* ------------------------------------------------------------------ */
/* interned strings                                                   */
/* ------------------------------------------------------------------ */

static uint32_t fc_hash_bytes(const char *s, uint32_t len) {
    uint32_t h = 2166136261u;
    uint32_t i;
    for (i = 0; i < len; i++) {
        h ^= (unsigned char)s[i];
        h *= 16777619u;
    }
    return h;
}

int fc_intern_init(fc_intern *t) {
    memset(t, 0, sizeof(*t));
    t->bytes_cap = 256u;
    t->bytes = (char *)malloc(t->bytes_cap);
    t->entry_cap = 64u;
    t->entries = (fc_intern_entry *)malloc(t->entry_cap * sizeof(fc_intern_entry));
    t->bucket_cap = 128u;
    t->buckets = (uint32_t *)malloc(t->bucket_cap * sizeof(uint32_t));
    if (t->bytes == (char *)0 || t->entries == (fc_intern_entry *)0 || t->buckets == (uint32_t *)0) {
        fc_intern_drop(t);
        return -1;
    }
    {
        uint32_t i;
        for (i = 0; i < t->bucket_cap; i++)
            t->buckets[i] = FC_NONE_ID;
    }
    /* id 0 is the empty string */
    fc_intern_put(t, "", 0u);
    return 0;
}

void fc_intern_drop(fc_intern *t) {
    if (t == (fc_intern *)0)
        return;
    if (t->bytes != (char *)0)
        free(t->bytes);
    if (t->entries != (fc_intern_entry *)0)
        free(t->entries);
    if (t->buckets != (uint32_t *)0)
        free(t->buckets);
    memset(t, 0, sizeof(*t));
}

static int fc_intern_rehash(fc_intern *t) {
    uint32_t ncap = t->bucket_cap * 2u;
    uint32_t *nb = (uint32_t *)malloc(ncap * sizeof(uint32_t));
    uint32_t i;
    if (nb == (uint32_t *)0)
        return -1;
    for (i = 0; i < ncap; i++)
        nb[i] = FC_NONE_ID;
    for (i = 0; i < t->entry_count; i++) {
        uint32_t slot = t->entries[i].hash & (ncap - 1u);
        while (nb[slot] != FC_NONE_ID)
            slot = (slot + 1u) & (ncap - 1u);
        nb[slot] = i;
    }
    free(t->buckets);
    t->buckets = nb;
    t->bucket_cap = ncap;
    return 0;
}

uint32_t fc_intern_id(const fc_intern *t, const char *s, uint32_t len) {
    uint32_t h;
    uint32_t slot;
    if (t == (fc_intern *)0 || t->buckets == (uint32_t *)0 || s == (const char *)0)
        return FC_NONE_ID;
    h = fc_hash_bytes(s, len);
    slot = h & (t->bucket_cap - 1u);
    while (t->buckets[slot] != FC_NONE_ID) {
        uint32_t id = t->buckets[slot];
        const fc_intern_entry *e = &t->entries[id];
        if (e->hash == h && e->len == len && (len == 0 || memcmp(t->bytes + e->off, s, len) == 0))
            return id;
        slot = (slot + 1u) & (t->bucket_cap - 1u);
    }
    return FC_NONE_ID;
}

uint32_t fc_intern_put(fc_intern *t, const char *s, uint32_t len) {
    uint32_t h;
    uint32_t slot;
    uint32_t id;
    uint32_t off;
    if (t == (fc_intern *)0 || s == (const char *)0)
        return FC_NONE_ID;
    if (t->entry_count > 0) {
        id = fc_intern_id(t, s, len);
        if (id != FC_NONE_ID)
            return id;
    }
    if (t->entry_count * 10u >= t->bucket_cap * 7u) {
        if (fc_intern_rehash(t) != 0)
            return FC_NONE_ID;
    }
    if (t->entry_count >= t->entry_cap) {
        uint32_t ncap = t->entry_cap * 2u;
        fc_intern_entry *grown = (fc_intern_entry *)realloc(t->entries, ncap * sizeof(fc_intern_entry));
        if (grown == (fc_intern_entry *)0)
            return FC_NONE_ID;
        t->entries = grown;
        t->entry_cap = ncap;
    }
    if (t->bytes_len + len + 1u > t->bytes_cap) {
        uint32_t ncap = t->bytes_cap;
        char *grown;
        while (ncap < t->bytes_len + len + 1u) {
            if (ncap > 0x7FFFFFFFu)
                return FC_NONE_ID;
            ncap *= 2u;
        }
        grown = (char *)realloc(t->bytes, ncap);
        if (grown == (char *)0)
            return FC_NONE_ID;
        t->bytes = grown;
        t->bytes_cap = ncap;
    }
    off = t->bytes_len;
    if (len > 0)
        memcpy(t->bytes + off, s, len);
    t->bytes[off + len] = '\0';
    t->bytes_len += len + 1u;
    h = fc_hash_bytes(s, len);
    id = t->entry_count;
    t->entries[id].off = off;
    t->entries[id].len = len;
    t->entries[id].hash = h;
    t->entries[id].next = FC_NONE_ID;
    t->entry_count++;
    slot = h & (t->bucket_cap - 1u);
    while (t->buckets[slot] != FC_NONE_ID)
        slot = (slot + 1u) & (t->bucket_cap - 1u);
    t->buckets[slot] = id;
    return id;
}

uint32_t fc_intern_cstr(fc_intern *t, const char *s) {
    if (s == (const char *)0)
        return FC_NONE_ID;
    return fc_intern_put(t, s, (uint32_t)strlen(s));
}

static const char fc_empty_string[1] = {'\0'};

const char *fc_intern_str(const fc_intern *t, uint32_t id) {
    if (t == (fc_intern *)0 || id >= t->entry_count)
        return fc_empty_string;
    return t->bytes + t->entries[id].off;
}

uint32_t fc_intern_len(const fc_intern *t, uint32_t id) {
    uint32_t result = 0u;
    if (t != (fc_intern *)0 && id < t->entry_count)
        result = t->entries[id].len;
    return result;
}

uint32_t fc_intern_count(const fc_intern *t) {
    uint32_t result = 0u;
    if (t != (fc_intern *)0)
        result = t->entry_count;
    return result;
}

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
    fc_arena a;
    fc_intern t;
    fc_color c;
    fc_rect r1, r2, out;
    fc_arena_stats st;
    char *p;
    uint32_t id1, id2, idoff;

    memset(&a, 0, sizeof(a));
    memset(&t, 0, sizeof(t));

    fails += fc_base_check("arena init", fc_arena_init(&a, 64u) == 0);
    idoff = fc_arena_alloc(&a, 16u);
    p = (char *)fc_arena_ptr(&a, idoff);
    fails += fc_base_check("arena alloc 4-byte aligned", idoff != FC_NONE_ID && (idoff & 3u) == 0u && p != (char *)0);
    if (p != (char *)0) {
        memcpy(p, "falco", 6u);
        fails += fc_base_check("arena write/read", strcmp(p, "falco") == 0);
    }
    fc_arena_reset(&a);
    fails += fc_base_check("arena reset", a.len == 0u);
    fc_arena_stats_of(&a, &st);
    fails += fc_base_check("arena stats capacity", st.capacity >= 64u);
    fc_arena_drop(&a);

    fails += fc_base_check("intern init", fc_intern_init(&t) == 0);
    fails += fc_base_check("intern empty is id 0", fc_intern_count(&t) == 1u && strcmp(fc_intern_str(&t, 0u), "") == 0);
    id1 = fc_intern_cstr(&t, "div");
    id2 = fc_intern_cstr(&t, "div");
    fails += fc_base_check("intern dedupe", id1 != FC_NONE_ID && id1 == id2 && fc_intern_len(&t, id1) == 3u);
    fails += fc_base_check("intern lookup", fc_intern_id(&t, "div", 3u) == id1 && strcmp(fc_intern_str(&t, id1), "div") == 0);
    fails += fc_base_check("intern distinct", fc_intern_cstr(&t, "span") != id1);
    fails += fc_base_check("intern missing", fc_intern_id(&t, "nope", 4u) == FC_NONE_ID);
    fc_intern_drop(&t);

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
