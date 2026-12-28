/* cb_base.cp — arenas, string interning, byte buffers and geometry helpers.
 *
 * Wave 0 implementation of the cb_base.hp contract. Wave 1 stream W1-1 owns
 * this file from here on and may extend it, but the public surface is frozen.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "../include/cb_base.hp"

/* ------------------------------------------------------------------ */
/* Geometry and colour                                                 */
/* ------------------------------------------------------------------ */

CbRect cb_rect_make(float x, float y, float w, float h) {
    CbRect r;
    r.x = x;
    r.y = y;
    r.w = w < 0.0f ? 0.0f : w;
    r.h = h < 0.0f ? 0.0f : h;
    return r;
}

CbRect cb_rect_empty(void) {
    return cb_rect_make(0.0f, 0.0f, 0.0f, 0.0f);
}

int cb_rect_is_empty(const CbRect *r) {
    if (!r) return 1;
    return r->w <= 0.0f || r->h <= 0.0f;
}

int cb_rect_contains(const CbRect *r, float x, float y) {
    if (!r) return 0;
    return x >= r->x && y >= r->y && x < r->x + r->w && y < r->y + r->h;
}

CbRect cb_rect_intersect(const CbRect *a, const CbRect *b) {
    float x0, y0, x1, y1;
    if (!a || !b) return cb_rect_empty();
    x0 = a->x > b->x ? a->x : b->x;
    y0 = a->y > b->y ? a->y : b->y;
    x1 = (a->x + a->w) < (b->x + b->w) ? (a->x + a->w) : (b->x + b->w);
    y1 = (a->y + a->h) < (b->y + b->h) ? (a->y + a->h) : (b->y + b->h);
    if (x1 <= x0 || y1 <= y0) return cb_rect_empty();
    return cb_rect_make(x0, y0, x1 - x0, y1 - y0);
}

CbColor cb_color_rgba8(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    CbColor c;
    c.r = (float)r / 255.0f;
    c.g = (float)g / 255.0f;
    c.b = (float)b / 255.0f;
    c.a = (float)a / 255.0f;
    return c;
}

CbColor cb_color_transparent(void) {
    CbColor c;
    c.r = 0.0f;
    c.g = 0.0f;
    c.b = 0.0f;
    c.a = 0.0f;
    return c;
}

CbAffine cb_affine_identity(void) {
    CbAffine m;
    m.a = 1.0f;
    m.b = 0.0f;
    m.c = 0.0f;
    m.d = 1.0f;
    m.e = 0.0f;
    m.f = 0.0f;
    return m;
}

CbAffine cb_affine_mul(const CbAffine *lhs, const CbAffine *rhs) {
    CbAffine out;
    if (!lhs || !rhs) return cb_affine_identity();
    out.a = lhs->a * rhs->a + lhs->b * rhs->c;
    out.b = lhs->a * rhs->b + lhs->b * rhs->d;
    out.c = lhs->c * rhs->a + lhs->d * rhs->c;
    out.d = lhs->c * rhs->b + lhs->d * rhs->d;
    out.e = lhs->e * rhs->a + lhs->f * rhs->c + rhs->e;
    out.f = lhs->e * rhs->b + lhs->f * rhs->d + rhs->f;
    return out;
}

CbAffine cb_affine_translate(float tx, float ty) {
    CbAffine m = cb_affine_identity();
    m.e = tx;
    m.f = ty;
    return m;
}

CbAffine cb_affine_scale(float sx, float sy) {
    CbAffine m = cb_affine_identity();
    m.a = sx;
    m.d = sy;
    return m;
}

/* ------------------------------------------------------------------ */
/* Arena                                                               */
/* ------------------------------------------------------------------ */

int cb_arena_init(CbArena *a, size_t initial_capacity) {
    if (!a) return -1;
    if (initial_capacity < 256) initial_capacity = 256;
    a->data = (unsigned char *)malloc(initial_capacity);
    if (!a->data) {
        a->capacity = 0;
        a->used = 0;
        a->high_water = 0;
        a->allocations = 0;
        return -1;
    }
    a->capacity = initial_capacity;
    a->used = 0;
    a->high_water = 0;
    a->allocations = 0;
    return 0;
}

CPLUS_NULLABLE void *cb_arena_alloc(CbArena *a, size_t size, size_t alignment) {
    size_t start, end, ncap;
    unsigned char *grown;
    void *ptr;
    if (!a || !a->data) return NULL;
    if (alignment == 0) alignment = 1;
    if ((alignment & (alignment - 1)) != 0) return NULL;
    start = (a->used + alignment - 1) & ~(alignment - 1);
    if (start < a->used) return NULL;
    if (size > (size_t)-1 - start) return NULL;
    end = start + size;
    if (end > a->capacity) {
        ncap = a->capacity ? a->capacity : 256;
        while (ncap < end) {
            if (ncap > ((size_t)-1) / 2) {
                ncap = end;
                break;
            }
            ncap *= 2;
        }
        grown = (unsigned char *)realloc(a->data, ncap);
        if (!grown) return NULL;
        a->data = grown;
        a->capacity = ncap;
    }
    ptr = a->data + start;
    if (size > 0) memset(ptr, 0, size);
    a->used = end;
    if (a->used > a->high_water) a->high_water = a->used;
    a->allocations++;
    return ptr;
}

void cb_arena_reset(CbArena *a) {
    if (!a) return;
    a->used = 0;
}

void cb_arena_drop(CbArena *a) {
    if (!a) return;
    if (a->data) free(a->data);
    a->data = NULL;
    a->capacity = 0;
    a->used = 0;
    a->high_water = 0;
    a->allocations = 0;
}

size_t cb_arena_used(const CbArena *a) {
    return a ? a->used : 0;
}

size_t cb_arena_capacity(const CbArena *a) {
    return a ? a->capacity : 0;
}

/* ------------------------------------------------------------------ */
/* Interned strings                                                    */
/* ------------------------------------------------------------------ */

static uint32_t cb_hash_bytes(const char *s, size_t len) {
    uint32_t h = 2166136261u;
    size_t i;
    for (i = 0; i < len; i++) {
        h ^= (uint32_t)(unsigned char)s[i];
        h *= 16777619u;
    }
    if (h == 0) h = 1;
    return h;
}

int cb_intern_init(CbIntern *in, size_t initial_bytes) {
    if (!in) return -1;
    if (initial_bytes < 1024) initial_bytes = 1024;
    in->entries = NULL;
    in->entry_capacity = 0;
    in->slots = NULL;
    in->slot_capacity = 0;
    in->slot_count = 0;
    in->count = 0;
    if (cb_arena_init(&in->bytes, initial_bytes) != 0) return -1;
    in->slot_capacity = 64;
    in->slots = (CbInternSlot *)calloc(in->slot_capacity, sizeof(CbInternSlot));
    in->entry_capacity = 64;
    in->entries = (uint32_t *)calloc(in->entry_capacity + 1, sizeof(uint32_t));
    if (!in->slots || !in->entries) {
        if (in->slots) free(in->slots);
        if (in->entries) free(in->entries);
        in->slots = NULL;
        in->entries = NULL;
        in->slot_capacity = 0;
        in->entry_capacity = 0;
        cb_arena_drop(&in->bytes);
        return -1;
    }
    return 0;
}

void cb_intern_clear(CbIntern *in) {
    if (!in) return;
    cb_arena_reset(&in->bytes);
    if (in->slots) memset(in->slots, 0, (size_t)in->slot_capacity * sizeof(CbInternSlot));
    if (in->entries) memset(in->entries, 0, ((size_t)in->entry_capacity + 1) * sizeof(uint32_t));
    in->slot_count = 0;
    in->count = 0;
}

void cb_intern_drop(CbIntern *in) {
    if (!in) return;
    if (in->slots) free(in->slots);
    if (in->entries) free(in->entries);
    in->slots = NULL;
    in->entries = NULL;
    in->slot_capacity = 0;
    in->entry_capacity = 0;
    in->slot_count = 0;
    in->count = 0;
    cb_arena_drop(&in->bytes);
}

static int cb_intern_grow_slots(CbIntern *in) {
    uint32_t newcap = in->slot_capacity ? in->slot_capacity * 2 : 64;
    CbInternSlot *next = (CbInternSlot *)calloc(newcap, sizeof(CbInternSlot));
    uint32_t i;
    if (!next) return -1;
    for (i = 0; i < in->slot_capacity; i++) {
        if (in->slots[i].id != 0) {
            uint32_t pos = in->slots[i].hash & (newcap - 1);
            while (next[pos].id != 0) pos = (pos + 1) & (newcap - 1);
            next[pos] = in->slots[i];
        }
    }
    free(in->slots);
    in->slots = next;
    in->slot_capacity = newcap;
    return 0;
}

static int cb_intern_grow_entries(CbIntern *in, uint32_t wanted) {
    uint32_t newcap = in->entry_capacity ? in->entry_capacity : 64;
    uint32_t *next;
    while (newcap < wanted) newcap *= 2;
    if (newcap == in->entry_capacity) return 0;
    next = (uint32_t *)realloc(in->entries, ((size_t)newcap + 1) * sizeof(uint32_t));
    if (!next) return -1;
    memset(next + in->entry_capacity + 1, 0,
           ((size_t)newcap - in->entry_capacity) * sizeof(uint32_t));
    in->entries = next;
    in->entry_capacity = newcap;
    return 0;
}

uint32_t cb_intern_getn(CbIntern *in, const char *s, size_t len) {
    uint32_t hash, pos, id, off;
    char *stored;
    if (!in || !in->slots) return CB_INTERN_NONE;
    if (!s || len == 0) return CB_INTERN_NONE;
    hash = cb_hash_bytes(s, len);
    pos = hash & (in->slot_capacity - 1);
    for (;;) {
        CbInternSlot *slot = &in->slots[pos];
        if (slot->id == 0) break;
        if (slot->hash == hash) {
            const char *existing = (const char *)in->bytes.data + in->entries[slot->id];
            if (strlen(existing) == len && memcmp(existing, s, len) == 0) return slot->id;
        }
        pos = (pos + 1) & (in->slot_capacity - 1);
    }
    if (in->slot_count + 1 > in->slot_capacity - (in->slot_capacity >> 2)) {
        if (cb_intern_grow_slots(in) != 0) return CB_INTERN_NONE;
        pos = hash & (in->slot_capacity - 1);
        while (in->slots[pos].id != 0) pos = (pos + 1) & (in->slot_capacity - 1);
    }
    id = in->count + 1;
    if (cb_intern_grow_entries(in, id) != 0) return CB_INTERN_NONE;
    off = (uint32_t)in->bytes.used;
    stored = (char *)cb_arena_alloc(&in->bytes, len + 1, 1);
    if (!stored) return CB_INTERN_NONE;
    memcpy(stored, s, len);
    stored[len] = 0;
    in->entries[id] = off;
    in->slots[pos].hash = hash;
    in->slots[pos].id = id;
    in->slot_count++;
    in->count = id;
    return id;
}

uint32_t cb_intern_get(CbIntern *in, const char *s) {
    if (!in || !s) return CB_INTERN_NONE;
    return cb_intern_getn(in, s, strlen(s));
}

CPLUS_NULLABLE const char *cb_intern_str(const CbIntern *in, uint32_t id) {
    if (!in || id == 0 || id > in->count || !in->bytes.data) return "";
    return (const char *)in->bytes.data + in->entries[id];
}

uint32_t cb_intern_len(const CbIntern *in, uint32_t id) {
    if (!in || id == 0 || id > in->count || !in->bytes.data) return 0;
    return (uint32_t)strlen((const char *)in->bytes.data + in->entries[id]);
}

uint32_t cb_intern_count(const CbIntern *in) {
    return in ? in->count : 0;
}

/* ------------------------------------------------------------------ */
/* Byte buffer                                                         */
/* ------------------------------------------------------------------ */

void cb_buf_init(CbBuf *b) {
    if (!b) return;
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
}

void cb_buf_drop(CbBuf *b) {
    if (!b) return;
    if (b->data) free(b->data);
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
}

void cb_buf_clear(CbBuf *b) {
    if (!b) return;
    b->len = 0;
    if (b->data && b->cap > 0) b->data[0] = 0;
}

int cb_buf_reserve(CbBuf *b, size_t extra) {
    size_t need, ncap;
    char *grown;
    if (!b) return -1;
    if (extra > (size_t)-1 - b->len - 1) return -1;
    need = b->len + extra + 1;
    if (need <= b->cap) return 0;
    ncap = b->cap ? b->cap : 64;
    while (ncap < need) {
        if (ncap > ((size_t)-1) / 2) {
            ncap = need;
            break;
        }
        ncap *= 2;
    }
    grown = (char *)realloc(b->data, ncap);
    if (!grown) return -1;
    b->data = grown;
    b->cap = ncap;
    return 0;
}

int cb_buf_append(CbBuf *b, const char *s, size_t len) {
    if (!b) return -1;
    if (len == 0) {
        if (!b->data && cb_buf_reserve(b, 0) != 0) return -1;
        b->data[b->len] = 0;
        return 0;
    }
    if (!s) return -1;
    if (cb_buf_reserve(b, len) != 0) return -1;
    memcpy(b->data + b->len, s, len);
    b->len += len;
    b->data[b->len] = 0;
    return 0;
}

int cb_buf_puts(CbBuf *b, const char *s) {
    if (!s) return 0;
    return cb_buf_append(b, s, strlen(s));
}

int cb_buf_putc(CbBuf *b, char c) {
    return cb_buf_append(b, &c, 1);
}

const char *cb_buf_cstr(const CbBuf *b) {
    if (!b) return "";
    return b->data ? b->data : "";
}

const char *cb_buf_data(const CbBuf *b) {
    return cb_buf_cstr(b);
}

size_t cb_buf_len(const CbBuf *b) {
    return b ? b->len : 0;
}

int cb_buf_append_json_string(CbBuf *b, const char *s, size_t len) {
    static const char *hex = "0123456789abcdef";
    size_t i;
    if (!b) return -1;
    if (cb_buf_putc(b, '"') != 0) return -1;
    if (s) {
        for (i = 0; i < len; i++) {
            unsigned char c = (unsigned char)s[i];
            if (c == '"') {
                if (cb_buf_append(b, "\\\"", 2) != 0) return -1;
            } else if (c == '\\') {
                if (cb_buf_append(b, "\\\\", 2) != 0) return -1;
            } else if (c == '\n') {
                if (cb_buf_append(b, "\\n", 2) != 0) return -1;
            } else if (c == '\r') {
                if (cb_buf_append(b, "\\r", 2) != 0) return -1;
            } else if (c == '\t') {
                if (cb_buf_append(b, "\\t", 2) != 0) return -1;
            } else if (c < 0x20) {
                char esc[7];
                esc[0] = '\\';
                esc[1] = 'u';
                esc[2] = '0';
                esc[3] = '0';
                esc[4] = hex[(c >> 4) & 15];
                esc[5] = hex[c & 15];
                esc[6] = 0;
                if (cb_buf_append(b, esc, 6) != 0) return -1;
            } else {
                if (cb_buf_putc(b, (char)c) != 0) return -1;
            }
        }
    }
    return cb_buf_putc(b, '"');
}
