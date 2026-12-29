/* fc_fonts_db.cp — font database: file registration, system scan, family
 * resolution, metrics, glyph rasterization cache and the public entry points
 * declared in ../include/fc_fonts.hp.
 *
 * Metrics conventions (fc_fonts_metrics):
 *   ascent, descent, line_gap, x_height and cap_height are in font units of
 *   the face; scale by font_size / units_per_em.  ascent is positive above
 *   the baseline and descent is positive below it.
 *
 * Glyph bitmap conventions (fc_fonts_glyph):
 *   w x h coverage mask (alpha 0..255).  left is the x offset of the
 *   bitmap's left column from the pen position and top is the y offset of
 *   its top row from the baseline, with y growing downward (negative above
 *   the baseline).  advance is the horizontal advance in pixels.  Glyphs
 *   with no outline (space) produce a 1x1 transparent bitmap.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdint.h>
#include <stddef.h>
#include "fc_font_internal.hp"
#include "fc_fonts_ext.hp"
#include "fc_fonts_fallback.hp"

#define FC_GLYPH_CACHE_MAX 512u

/* @font-face family aliases (CSS family -> local font file path). */
#define FC_FONT_ALIAS_MAX 64
typedef struct fc_font_alias_entry {
    char family[256];
    char path[1024];
} fc_font_alias_entry;
static fc_font_alias_entry fc_font_aliases[FC_FONT_ALIAS_MAX];
static int fc_font_alias_count = 0;

void fc_fonts_add_alias(const char *family, const char *path) {
    char key[256];
    int i;
    if (family == (const char *)0 || path == (const char *)0 || family[0] == '\0' || path[0] == '\0')
        return;
    fc_font_fold_key(family, key, sizeof(key));
    for (i = 0; i < fc_font_alias_count; i++) {
        if (strcmp(fc_font_aliases[i].family, key) == 0) {
            snprintf(fc_font_aliases[i].path, sizeof(fc_font_aliases[i].path), "%s", path);
            return;
        }
    }
    if (fc_font_alias_count >= FC_FONT_ALIAS_MAX) {
        memmove(&fc_font_aliases[0], &fc_font_aliases[1],
                (size_t)(FC_FONT_ALIAS_MAX - 1) * sizeof(fc_font_alias_entry));
        fc_font_alias_count = FC_FONT_ALIAS_MAX - 1;
    }
    snprintf(fc_font_aliases[fc_font_alias_count].family, sizeof(fc_font_aliases[0].family), "%s", key);
    snprintf(fc_font_aliases[fc_font_alias_count].path, sizeof(fc_font_aliases[0].path), "%s", path);
    fc_font_alias_count++;
}

void fc_fonts_flush_aliases(void) {
    fc_font_alias_count = 0;
}

/* Implemented in shims/fc_fonts_shim.c. */
extern int fc_sysfonts_enumerate(void (*sink)(const char *path, void *user), void *user);

static fc_font_face *fc_face_for(const fc_font_db *db, fc_font_id id) {
    if (!db || id == 0 || id == FC_NONE_ID || id > db->face_count) return NULL;
    return ((fc_font_face *)db->faces) + (id - 1);
}

static fc_glyph_cache *fc_cache_of(fc_font_db *db) {
    if (!db) return NULL;
    if (!db->glyph_cache) {
        db->glyph_cache = calloc(1, sizeof(fc_glyph_cache));
    }
    return (fc_glyph_cache *)db->glyph_cache;
}

static void fc_cache_drop(fc_glyph_cache *cache) {
    uint32_t i;
    if (!cache) return;
    for (i = 0; i < cache->count; i++) {
        if (cache->entries[i].bm.alpha) free(cache->entries[i].bm.alpha);
    }
    if (cache->entries) free(cache->entries);
    if (cache->buckets) free(cache->buckets);
    if (cache->resolve) free(cache->resolve);
    free(cache);
}

int fc_fonts_init(fc_font_db *db) {
    if (!db) return -1;
    memset(db, 0, sizeof(*db));
    db->glyph_cache = calloc(1, sizeof(fc_glyph_cache));
    if (!db->glyph_cache) return -1;
    fc_fonts_fallback_reset();
    return 0;
}

void fc_fonts_drop(fc_font_db *db) {
    uint32_t i;
    fc_font_face *faces;
    if (!db) return;
    faces = (fc_font_face *)db->faces;
    for (i = 0; i < db->face_count; i++) fc_font_face_free(&faces[i]);
    if (faces) free(faces);
    fc_cache_drop((fc_glyph_cache *)db->glyph_cache);
    fc_fonts_fallback_reset();
    memset(db, 0, sizeof(*db));
}

static int fc_db_append(fc_font_db *db, fc_font_face *face) {
    if (db->face_count == db->cap) {
        uint32_t ncap = db->cap ? db->cap * 2 : 32;
        fc_font_face *next =
            (fc_font_face *)realloc(db->faces, (size_t)ncap * sizeof(fc_font_face));
        if (!next) return -1;
        db->faces = next;
        db->cap = ncap;
    }
    ((fc_font_face *)db->faces)[db->face_count++] = *face;
    return 0;
}

static fc_font_id fc_db_find_path(const fc_font_db *db, const char *path) {
    uint32_t i;
    const fc_font_face *faces = (const fc_font_face *)db->faces;
    for (i = 0; i < db->face_count; i++) {
        if (faces[i].path && strcmp(faces[i].path, path) == 0) return i + 1;
    }
    return FC_NONE_ID;
}

fc_font_id fc_fonts_load_file(fc_font_db *db, const char *path) {
    uint8_t *buf = NULL;
    size_t len = 0;
    uint32_t offsets[256];
    int n, i, added = 0;
    fc_font_id first = FC_NONE_ID;
    if (!db || !path || path[0] == '\0') return FC_NONE_ID;
    if (db->face_count > 0) {
        fc_font_id existing = fc_db_find_path(db, path);
        if (existing != FC_NONE_ID) return existing;
    }
    if (fc_font_map_file(path, &buf, &len) != 0 || !buf) return FC_NONE_ID;
    n = fc_font_file_offsets(buf, len, offsets, 256);
    if (n <= 0) {
        fc_font_unmap_file(buf, len);
        return FC_NONE_ID;
    }
    for (i = 0; i < n; i++) {
        fc_font_face face;
        memset(&face, 0, sizeof(face));
        face.path = fc_font_strdup(path);
        face.data = buf;
        face.data_size = len;
        face.data_loaded = 1;
        face.base = offsets[i];
        if (fc_font_face_parse(&face) != 0) {
            face.data = NULL;
            fc_font_face_free(&face);
            continue;
        }
        face.data = NULL;
        face.data_size = 0;
        face.data_loaded = 0;
        if (fc_db_append(db, &face) != 0) {
            fc_font_face_free(&face);
            continue;
        }
        if (first == FC_NONE_ID) first = db->face_count;
        added++;
    }
    fc_font_unmap_file(buf, len);
    if (added == 0) return FC_NONE_ID;
    return first;
}

static void fc_sys_sink(const char *path, void *user) {
    fc_font_db *db = (fc_font_db *)user;
    if (db && path) (void)fc_fonts_load_file(db, path);
}

static int fc_db_scan_system(fc_font_db *db) {
    fc_glyph_cache *cache;
    int found;
    if (!db) return -1;
    cache = fc_cache_of(db);
    if (!cache) return -1;
    if (cache->scanned) return (int)db->face_count;
    cache->scanned = 1;
    found = fc_sysfonts_enumerate(fc_sys_sink, db);
    if (found < 0) return -1;
    return (int)db->face_count;
}

/* ------------------------------------------------------------------ */
/* Family matching                                                     */
/* ------------------------------------------------------------------ */

#ifdef __APPLE__
static const char *const FC_CHAIN_SANS[] = {
    "helvetica", "helvetica neue", "arial", "avenir next", "geneva", "sf pro",
    "san francisco", ".apple system ui", ".sf ns", "dejavu sans", "liberation sans",
    "noto sans", NULL
};
static const char *const FC_CHAIN_SERIF[] = {
    "times new roman", "times", "georgia", "palatino", "charter", "dejavu serif",
    "liberation serif", "noto serif", NULL
};
static const char *const FC_CHAIN_MONO[] = {
    "menlo", "courier new", "courier", "monaco", "sf mono", ".sf ns mono",
    "dejavu sans mono", "liberation mono", "noto sans mono", NULL
};
static const char *const FC_CHAIN_SYSTEM[] = {
    ".apple system ui", ".sf ns", "sf pro", "sf pro text", "system font", "helvetica neue",
    "helvetica", "arial", "dejavu sans", NULL
};
static const char *const FC_CHAIN_EMOJI[] = {
    "apple color emoji", "noto color emoji", "segoe ui emoji", NULL
};
#else
static const char *const FC_CHAIN_SANS[] = {
    "dejavu sans", "liberation sans", "noto sans", "arial", "helvetica", "ubuntu",
    "cantarell", NULL
};
static const char *const FC_CHAIN_SERIF[] = {
    "dejavu serif", "liberation serif", "noto serif", "times new roman", "times", NULL
};
static const char *const FC_CHAIN_MONO[] = {
    "dejavu sans mono", "liberation mono", "noto sans mono", "courier new", "courier", NULL
};
static const char *const FC_CHAIN_SYSTEM[] = {
    "noto sans", "dejavu sans", "liberation sans", "arial", NULL
};
static const char *const FC_CHAIN_EMOJI[] = {
    "noto color emoji", "apple color emoji", "segoe ui emoji", NULL
};
#endif

static int fc_face_path_less(const fc_font_face *a, const fc_font_face *b) {
    const char *pa = a->path ? a->path : "";
    const char *pb = b->path ? b->path : "";
    int c = strcmp(pa, pb);
    if (c != 0) return c < 0;
    pa = a->family ? a->family : "";
    pb = b->family ? b->family : "";
    c = strcmp(pa, pb);
    if (c != 0) return c < 0;
    return a->base < b->base;
}

static int fc_match_score(const fc_font_face *f, const char *key, uint32_t weight, int italic,
                          int check_family, int monospace) {
    int score = 0;
    uint32_t w, want_weight;
    int want_italic;
    if (check_family) {
        char folded[256];
        int matched = 0;
        fc_font_fold_key(f->family, folded, sizeof(folded));
        if (strcmp(folded, key) == 0) matched = 1;
        if (!matched && f->full_name) {
            fc_font_fold_key(f->full_name, folded, sizeof(folded));
            if (strcmp(folded, key) == 0) {
                matched = 1;
                score += 60;
            }
        }
        if (!matched && f->postscript) {
            fc_font_fold_key(f->postscript, folded, sizeof(folded));
            if (strcmp(folded, key) == 0) {
                matched = 1;
                score += 80;
            }
        }
        if (!matched) return -1;
    }
    want_weight = weight ? weight : 400u;
    if (want_weight < 100u) want_weight = 100u;
    if (want_weight > 900u) want_weight = 900u;
    w = f->weight;
    if (w < 100u) w = 400u;
    {
        int diff = (int)w - (int)want_weight;
        if (diff < 0) diff = -diff;
        score += diff;
        if (want_weight >= 600u && w < 600u) score += 200;
        if (want_weight < 600u && w >= 600u) score += 150;
    }
    want_italic = italic != 0;
    if (want_italic != (f->italic != 0)) score += 120;
    if (monospace && !f->monospace) score += 40;
    if (f->symbol) score += 30;
    return score;
}

static fc_font_id fc_match_family(const fc_font_db *db, const char *name, uint32_t weight,
                                  int italic, int monospace) {
    char key[256];
    uint32_t i;
    int best = -1;
    fc_font_id best_id = FC_NONE_ID;
    const fc_font_face *faces = (const fc_font_face *)db->faces;
    fc_font_fold_key(name, key, sizeof(key));
    if (key[0] == '\0') return FC_NONE_ID;
    for (i = 0; i < db->face_count; i++) {
        int score = fc_match_score(&faces[i], key, weight, italic, 1, monospace);
        if (score < 0) continue;
        if (best < 0 || score < best ||
            (score == best && fc_face_path_less(&faces[i], &faces[best_id - 1]))) {
            best = score;
            best_id = i + 1;
        }
    }
    return best_id;
}

static fc_font_id fc_match_chain(const fc_font_db *db, const char *const *chain,
                                 uint32_t weight, int italic, int monospace) {
    int i;
    for (i = 0; chain[i] != NULL; i++) {
        fc_font_id id = fc_match_family(db, chain[i], weight, italic, monospace);
        if (id != FC_NONE_ID) return id;
    }
    return FC_NONE_ID;
}

static fc_font_id fc_match_any(const fc_font_db *db, uint32_t weight, int italic, int monospace) {
    uint32_t i;
    int best = -1;
    fc_font_id best_id = FC_NONE_ID;
    const fc_font_face *faces = (const fc_font_face *)db->faces;
    for (i = 0; i < db->face_count; i++) {
        int score = fc_match_score(&faces[i], "", weight, italic, 0, monospace);
        if (score < 0) continue;
        if (best < 0 || score < best ||
            (score == best && fc_face_path_less(&faces[i], &faces[best_id - 1]))) {
            best = score;
            best_id = i + 1;
        }
    }
    return best_id;
}

static fc_font_id fc_resolve_cached(fc_font_db *db, const char *key, uint32_t weight, int italic) {
    fc_glyph_cache *cache = fc_cache_of(db);
    uint32_t i;
    if (!cache) return FC_NONE_ID;
    for (i = 0; i < cache->resolve_count; i++) {
        fc_resolve_cache_entry *e = &cache->resolve[i];
        if (e->weight == weight && e->italic == italic && strcmp(e->family, key) == 0)
            return e->font;
    }
    return FC_NONE_ID;
}

static void fc_resolve_store(fc_font_db *db, const char *key, uint32_t weight, int italic,
                             fc_font_id font) {
    fc_glyph_cache *cache = fc_cache_of(db);
    fc_resolve_cache_entry *e;
    if (!cache) return;
    if (cache->resolve_count == cache->resolve_cap) {
        uint32_t ncap = cache->resolve_cap ? cache->resolve_cap * 2 : 16;
        fc_resolve_cache_entry *next =
            (fc_resolve_cache_entry *)realloc(cache->resolve, (size_t)ncap * sizeof(fc_resolve_cache_entry));
        if (!next) return;
        cache->resolve = next;
        cache->resolve_cap = ncap;
    }
    e = &cache->resolve[cache->resolve_count++];
    memset(e, 0, sizeof(*e));
    snprintf(e->family, sizeof(e->family), "%s", key ? key : "");
    e->weight = weight;
    e->italic = italic;
    e->font = font;
}

fc_font_id fc_fonts_resolve(fc_font_db *db, const char *family, uint32_t weight, int italic) {
    char key[256];
    int monospace = 0;
    fc_font_id id = FC_NONE_ID;
    if (!db) return FC_NONE_ID;
    key[0] = '\0';
    if (family) fc_font_fold_key(family, key, sizeof(key));
    {
        fc_font_id hit = fc_resolve_cached(db, key, weight, italic);
        if (hit != FC_NONE_ID) return hit;
    }
    if (key[0] != '\0') {
        int ai;
        for (ai = fc_font_alias_count - 1; ai >= 0; ai--) {
            if (strcmp(fc_font_aliases[ai].family, key) == 0) {
                fc_font_id alias_id = fc_fonts_load_file(db, fc_font_aliases[ai].path);
                if (alias_id != FC_NONE_ID) {
                    fc_resolve_store(db, key, weight, italic, alias_id);
                    return alias_id;
                }
                break;
            }
        }
    }
    if (fc_db_scan_system(db) < 0 && db->face_count == 0) return FC_NONE_ID;
    if (db->face_count == 0) return FC_NONE_ID;
    if (strcmp(key, "monospace") == 0 || strcmp(key, "ui-monospace") == 0) monospace = 1;
    if (key[0] != '\0' && strcmp(key, "serif") != 0 && strcmp(key, "sans-serif") != 0 &&
        strcmp(key, "sans") != 0 && strcmp(key, "monospace") != 0 &&
        strcmp(key, "ui-monospace") != 0 && strcmp(key, "system-ui") != 0 &&
        strcmp(key, "-apple-system") != 0 && strcmp(key, "blinkmacsystemfont") != 0 &&
        strcmp(key, "ui-sans-serif") != 0 && strcmp(key, "emoji") != 0 &&
        strcmp(key, "cursive") != 0 && strcmp(key, "fantasy") != 0) {
        id = fc_match_family(db, family, weight, italic, 0);
    }
    if (id == FC_NONE_ID) {
        if (strcmp(key, "serif") == 0) id = fc_match_chain(db, FC_CHAIN_SERIF, weight, italic, 0);
        else if (strcmp(key, "monospace") == 0 || strcmp(key, "ui-monospace") == 0)
            id = fc_match_chain(db, FC_CHAIN_MONO, weight, italic, 1);
        else if (strcmp(key, "system-ui") == 0 || strcmp(key, "-apple-system") == 0 ||
                 strcmp(key, "blinkmacsystemfont") == 0 || strcmp(key, "ui-sans-serif") == 0)
            id = fc_match_chain(db, FC_CHAIN_SYSTEM, weight, italic, 0);
        else if (strcmp(key, "emoji") == 0)
            id = fc_match_chain(db, FC_CHAIN_EMOJI, weight, italic, 0);
        else
            id = fc_match_chain(db, FC_CHAIN_SANS, weight, italic, 0);
    }
    if (id == FC_NONE_ID) {
        id = fc_match_chain(db, FC_CHAIN_SERIF, weight, italic, 0);
        if (id == FC_NONE_ID) id = fc_match_chain(db, FC_CHAIN_MONO, weight, italic, 1);
        if (id == FC_NONE_ID) id = fc_match_any(db, weight, italic, monospace);
    }
    fc_resolve_store(db, key, weight, italic, id);
    return id;
}

/* ------------------------------------------------------------------ */
/* Metrics, glyph cache, rasterization                                 */
/* ------------------------------------------------------------------ */

int fc_fonts_metrics(const fc_font_db *db, fc_font_id font, fc_font_metrics *out) {
    fc_font_face *f = fc_face_for(db, font);
    if (!f || !out) return -1;
    if (fc_font_face_ensure(f) != 0) return -1;
    out->ascent = (float)f->ascent_units;
    out->descent = (float)f->descent_units;
    out->line_gap = (float)f->line_gap_units;
    out->x_height = (float)f->x_height_units;
    out->cap_height = (float)f->cap_height_units;
    out->units_per_em = (float)(f->upem ? f->upem : 1000u);
    return 0;
}

static CPLUS_NULLABLE unsigned char *fc_dup_alpha(const unsigned char *src, size_t n) {
    unsigned char *copy;
    if (n == 0) return NULL;
    copy = (unsigned char *)malloc(n);
    if (!copy) return NULL;
    memcpy(copy, src, n);
    return copy;
}

static int fc_rasterize_uncached(fc_font_db *db, fc_font_id font, uint32_t gid, float font_size,
                                 fc_glyph_bitmap *out) {
    fc_font_face *f = fc_face_for(db, font);
    float scale;
    float advance;
    fc_path path;
    int rc;
    if (!f || !out) return -1;
    if (fc_font_face_ensure(f) != 0) return -1;
    scale = (font_size < 0.0f ? 0.0f : font_size) / (float)(f->upem ? f->upem : 1000u);
    advance = (float)fc_font_advance_units(f, gid) * scale;
    if (f->num_glyphs > 0 && gid >= f->num_glyphs) return -1;
    memset(&path, 0, sizeof(fc_path));
    rc = fc_font_glyf_path(f, gid, scale, &path);
    if (rc == 0) rc = fc_font_rasterize_path(&path, out);
    if (path.verbs) free(path.verbs);
    if (path.points) free(path.points);
    if (rc != 0) {
        int width = (int)(advance + 0.5f);
        if (width < 1) width = 1;
        if (width > 4096) width = 4096;
        out->w = (uint32_t)width;
        out->h = 1;
        out->left = 0;
        out->top = 0;
        out->advance = advance;
        out->alpha = (unsigned char *)calloc((size_t)out->w, sizeof(unsigned char));
        if (!out->alpha) return -1;
        return 0;
    }
    out->advance = advance;
    return 0;
}

static uint32_t fc_size_key(float font_size) {
    float s = font_size < 0.0f ? 0.0f : font_size;
    uint32_t bits = 0;
    memcpy(&bits, &s, sizeof(bits));
    return bits;
}

static uint32_t fc_glyph_hash(fc_font_id font, uint32_t gid, uint32_t size_key) {
    uint32_t h = font * 2654435761u ^ gid * 2246822519u ^ size_key * 3266489917u;
    return (h ^ (h >> 15)) & 1023u;
}

static void fc_glyph_buckets_init(fc_glyph_cache *cache) {
    uint32_t i;
    if (cache->buckets) return;
    cache->bucket_cap = 1024u;
    cache->buckets = (uint32_t *)malloc((size_t)cache->bucket_cap * sizeof(uint32_t));
    if (!cache->buckets) {
        cache->bucket_cap = 0u;
        return;
    }
    for (i = 0; i < cache->bucket_cap; i++) cache->buckets[i] = 0xFFFFFFFFu;
}

static fc_glyph_cache_entry *fc_glyph_find(fc_glyph_cache *cache, fc_font_id font, uint32_t gid,
                                           uint32_t key) {
    uint32_t idx;
    if (!cache || !cache->buckets) return NULL;
    idx = cache->buckets[fc_glyph_hash(font, gid, key)];
    while (idx != 0xFFFFFFFFu && idx < cache->count) {
        fc_glyph_cache_entry *e = &cache->entries[idx];
        if (e->font == font && e->gid == gid && e->size_key == key) return e;
        idx = e->next;
    }
    return NULL;
}

static fc_glyph_cache_entry *fc_glyph_insert(fc_glyph_cache *cache, fc_font_id font, uint32_t gid,
                                             uint32_t key, const fc_glyph_bitmap *bm) {
    fc_glyph_cache_entry *e;
    uint32_t idx, h;
    if (!cache || !cache->buckets || cache->count >= FC_GLYPH_CACHE_MAX) return NULL;
    if (cache->count == cache->cap) {
        uint32_t ncap = cache->cap ? cache->cap * 2 : 32;
        fc_glyph_cache_entry *next =
            (fc_glyph_cache_entry *)realloc(cache->entries,
                                            (size_t)ncap * sizeof(fc_glyph_cache_entry));
        if (!next) return NULL;
        cache->entries = next;
        cache->cap = ncap;
    }
    idx = cache->count;
    e = &cache->entries[idx];
    memset(e, 0, sizeof(*e));
    e->font = font;
    e->gid = gid;
    e->size_key = key;
    e->bm = *bm;
    e->bm.alpha = fc_dup_alpha(bm->alpha, (size_t)bm->w * (size_t)bm->h);
    if (!e->bm.alpha && (size_t)bm->w * (size_t)bm->h > 0) return NULL;
    h = fc_glyph_hash(font, gid, key);
    e->next = cache->buckets[h];
    cache->buckets[h] = idx;
    cache->count++;
    return e;
}

int fc_fonts_glyph(fc_font_db *db, fc_font_id font, fc_glyph_id gid, float font_size,
                   fc_glyph_bitmap *out) {
    fc_glyph_cache *cache;
    fc_glyph_cache_entry *e;
    fc_glyph_bitmap tmp;
    uint32_t key;
    if (!db || !out) return -1;
    memset(out, 0, sizeof(*out));
    cache = fc_cache_of(db);
    if (!cache) return -1;
    fc_glyph_buckets_init(cache);
    key = fc_size_key(font_size);
    e = fc_glyph_find(cache, font, (uint32_t)gid, key);
    if (e) {
        *out = e->bm;
        out->alpha = fc_dup_alpha(e->bm.alpha, (size_t)e->bm.w * (size_t)e->bm.h);
        if (!out->alpha && (size_t)e->bm.w * (size_t)e->bm.h > 0) return -1;
        return 0;
    }
    memset(&tmp, 0, sizeof(tmp));
    if (fc_rasterize_uncached(db, font, (uint32_t)gid, font_size, &tmp) != 0) return -1;
    *out = tmp;
    fc_glyph_insert(cache, font, (uint32_t)gid, key, &tmp);
    db->cache_count = cache->count;
    return 0;
}

void fc_fonts_bitmap_drop(fc_glyph_bitmap *bmp) {
    if (!bmp) return;
    if (bmp->alpha) free(bmp->alpha);
    memset(bmp, 0, sizeof(*bmp));
}

/* ------------------------------------------------------------------ */
/* Built-in selftest (no system font required)                         */
/* ------------------------------------------------------------------ */

int fc_fonts_selftest(void) {
    fc_font_db db;
    int fails = 0;
    if (fc_fonts_init(&db) != 0) return 1;
    if (fc_fonts_load_file(&db, "/nonexistent/font.ttf") != FC_NONE_ID) fails++;
    {
        fc_font_id sans = fc_fonts_resolve(&db, "sans-serif", 400, 0);
        if (sans != FC_NONE_ID) {
            fc_font_id fb1 = FC_NONE_ID;
            fc_font_id fb2 = FC_NONE_ID;
            uint32_t g1 = 0u;
            uint32_t g2 = 0u;
            if (fc_fonts_fallback_resolve(&db, sans, 0x4E2Du, &fb1, &g1)) {
                if (fb1 == sans || g1 == 0u) fails++;
                if (!fc_fonts_fallback_resolve(&db, sans, 0x4E2Du, &fb2, &g2) ||
                    fb1 != fb2 || g1 != g2)
                    fails++;
                {
                    fc_glyph_span span;
                    uint32_t count = 0u;
                    memset(&span, 0, sizeof(span));
                    if (fc_fonts_shape_span(&db, sans, 16.0f, "\xE4\xB8\xAD", 3u,
                                            &span, 1u, &count) != 0 ||
                        count != 1u || span.advance <= 0.0f)
                        fails++;
                    else if (span.font != fb1)
                        fails++;
                }
            }
        }
    }
    fc_fonts_drop(&db);
    fprintf(stderr, "fc_fonts: %s (%d failures)\n", fails == 0 ? "PASS" : "FAIL", fails);
    return fails;
}
