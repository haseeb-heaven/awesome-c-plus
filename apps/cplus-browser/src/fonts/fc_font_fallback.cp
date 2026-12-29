/* fc_font_fallback.cp — per-glyph fallback chain for code points the
 * requested font face does not cover (CJK, emoji/symbols, other scripts).
 *
 * The font DB is already sorted by path (deterministic order from #171), so
 * the fallback chain is: preferred CJK/symbol families first (in a fixed
 * order), then every remaining face in DB order.  A candidate only wins when
 * it has a glyf outline for the code point (CFF-only and color-bitmap faces
 * such as Apple Color Emoji are skipped: the glyph cache rasterizes outlines).
 *
 * The chosen face supplies the glyph outline, advance and metrics.  Results
 * are cached per (primary face family, codepoint) so repeated lookups never
 * rescan the font table.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stddef.h>
#include "fc_font_internal.hp"
#include "fc_fonts_fallback.hp"

/* ------------------------------------------------------------------ */
/* UTF-8 decoding (mirrors fc_font_shape.cp)                           */
/* ------------------------------------------------------------------ */

static uint32_t fc_fb_utf8_next(const char *s, uint32_t len, uint32_t at, uint32_t *out_cp) {
    const unsigned char *p = (const unsigned char *)s + at;
    unsigned char c;
    if (at >= len) {
        *out_cp = 0;
        return 0;
    }
    c = p[0];
    if (c < 0x80u) {
        *out_cp = c;
        return 1;
    }
    if ((c & 0xE0u) == 0xC0u && at + 2 <= len && (p[1] & 0xC0u) == 0x80u) {
        uint32_t cp = ((uint32_t)(c & 0x1Fu) << 6) | (uint32_t)(p[1] & 0x3Fu);
        if (cp >= 0x80u) {
            *out_cp = cp;
            return 2;
        }
    } else if ((c & 0xF0u) == 0xE0u && at + 3 <= len && (p[1] & 0xC0u) == 0x80u &&
               (p[2] & 0xC0u) == 0x80u) {
        uint32_t cp = ((uint32_t)(c & 0x0Fu) << 12) | ((uint32_t)(p[1] & 0x3Fu) << 6) |
                      (uint32_t)(p[2] & 0x3Fu);
        if (cp >= 0x800u && !(cp >= 0xD800u && cp <= 0xDFFFu)) {
            *out_cp = cp;
            return 3;
        }
    } else if ((c & 0xF8u) == 0xF0u && at + 4 <= len && (p[1] & 0xC0u) == 0x80u &&
               (p[2] & 0xC0u) == 0x80u && (p[3] & 0xC0u) == 0x80u) {
        uint32_t cp = ((uint32_t)(c & 0x07u) << 18) | ((uint32_t)(p[1] & 0x3Fu) << 12) |
                      ((uint32_t)(p[2] & 0x3Fu) << 6) | (uint32_t)(p[3] & 0x3Fu);
        if (cp >= 0x10000u && cp <= 0x10FFFFu) {
            *out_cp = cp;
            return 4;
        }
    }
    *out_cp = 0xFFFDu;
    return 1;
}

/* ------------------------------------------------------------------ */
/* Preferred fallback families (Apple + Linux/Noto coverage)           */
/* ------------------------------------------------------------------ */

static const char *const fc_fb_preferred[] = {
    "arial unicode ms", "arial unicode",
    "applegothic", "apple gothic",
    "songti sc", "songti tc",
    "stheitisc", "stheitimedium", "stheitilight",
    "hiragino sans gb", "hiragino sans", "hiragino kaku gothic pro",
    "pingfang sc", "pingfang tc", "pingfang hk", "pingfang",
    "apple sd gothic neo", "applesdgothicneo",
    "wenquanyi micro hei", "wqy zenhei", "wqy-microhei", "wenquanyi zen hei",
    "droid sans fallback",
    "noto sans cjk jp", "noto sans cjk sc", "noto sans cjk kr", "noto sans cjk",
    "noto sans", "noto serif",
    "apple symbols", "apple color emoji", "applesymbols",
    "noto color emoji", "noto emoji", "symbola",
    "dejavu sans", "liberation sans",
    NULL
};

static CPLUS_NULLABLE fc_font_face *fc_fb_face(fc_font_db *db, fc_font_id id) {
    if (!db || id == 0 || id == FC_NONE_ID || id > db->face_count) return NULL;
    return ((fc_font_face *)db->faces) + (id - 1);
}

static int fc_fb_family_is(const fc_font_face *f, const char *folded_key) {
    char key[256];
    if (!f || !f->family) return 0;
    fc_font_fold_key(f->family, key, sizeof(key));
    return strcmp(key, folded_key) == 0;
}

static int fc_fb_style_score(const fc_font_face *f, uint32_t weight, int italic) {
    int fw = (int)(f->weight ? f->weight : 400u);
    int want = (int)(weight ? weight : 400u);
    int diff = fw - want;
    int score;
    if (diff < 0) diff = -diff;
    score = diff;
    if ((f->italic != 0) != (italic != 0)) score += 200;
    return score;
}

/* True when the face carries color bitmap tables (sbix/CBDT) instead of
 * drawable outlines; the outline rasterizer cannot render those glyphs. */
static int fc_fb_is_color_bitmap(const fc_font_face *face) {
    const uint8_t *d;
    size_t size;
    uint32_t base, n, i;
    if (!face || !face->data) return 0;
    d = face->data;
    size = face->data_size;
    base = face->base;
    if ((size_t)base + 12 > size) return 0;
    n = fc_font_u16(d + base + 4);
    if (n > 256u) n = 256u;
    for (i = 0; i < n; i++) {
        size_t rec = (size_t)base + 12u + (size_t)i * 16u;
        uint32_t tag;
        if (rec + 16u > size) break;
        tag = fc_font_u32(d + rec);
        if (tag == 0x73626978u || tag == 0x43424454u || tag == 0x43424C43u)
            return 1; /* sbix, CBDT, CBLC */
    }
    return 0;
}

static int fc_fb_glyph_has_outline(const fc_font_face *face, uint32_t gid) {
    int32_t box[4];
    if (!fc_font_glyf_bbox(face, gid, box)) return 0;
    return box[2] > box[0] && box[3] > box[1];
}

/* ------------------------------------------------------------------ */
/* Chains                                                              */
/* ------------------------------------------------------------------ */

#define FC_FB_MAX_CHAINS 16u

typedef struct fc_fb_chain {
    fc_font_db *db;
    fc_font_id primary;
    fc_font_id *ids;
    uint32_t count;
} fc_fb_chain;

static fc_fb_chain fc_fb_chains[FC_FB_MAX_CHAINS];
static uint32_t fc_fb_chain_count = 0u;

static int fc_fb_chain_has(const fc_font_id *ids, uint32_t count, fc_font_id id) {
    uint32_t i;
    for (i = 0; i < count; i++) {
        if (ids[i] == id) return 1;
    }
    return 0;
}

static CPLUS_NULLABLE fc_fb_chain *fc_fb_get_chain(fc_font_db *db, fc_font_id primary) {
    fc_fb_chain *chain;
    fc_font_face *pf;
    fc_font_face *faces;
    fc_font_id *ids;
    uint32_t count = 0u;
    uint32_t weight;
    int italic;
    uint32_t i, p;
    if (!db || primary == 0 || primary == FC_NONE_ID || primary > db->face_count) return NULL;
    for (i = 0; i < fc_fb_chain_count; i++) {
        if (fc_fb_chains[i].db == db && fc_fb_chains[i].primary == primary)
            return &fc_fb_chains[i];
    }
    pf = fc_fb_face(db, primary);
    if (!pf) return NULL;
    weight = pf->weight ? pf->weight : 400u;
    italic = pf->italic ? 1 : 0;
    faces = (fc_font_face *)db->faces;
    ids = (fc_font_id *)malloc((size_t)(db->face_count + 8u) * sizeof(fc_font_id));
    if (!ids) return NULL;
    for (p = 0; fc_fb_preferred[p] != NULL; p++) {
        char key[256];
        int best = -1;
        int best_score = 0;
        fc_font_fold_key(fc_fb_preferred[p], key, sizeof(key));
        for (i = 0; i < db->face_count; i++) {
            int score;
            if (!fc_fb_family_is(&faces[i], key)) continue;
            score = fc_fb_style_score(&faces[i], weight, italic);
            if (best < 0 || score < best_score) {
                best = (int)i;
                best_score = score;
            }
        }
        if (best >= 0 && !fc_fb_chain_has(ids, count, (fc_font_id)(best + 1)))
            ids[count++] = (fc_font_id)(best + 1);
    }
    for (i = 0; i < db->face_count; i++) {
        fc_font_id id = i + 1;
        if (id == primary || fc_fb_chain_has(ids, count, id)) continue;
        if (fc_fb_family_is(&faces[i], "lastresort")) continue;
        ids[count++] = id;
    }
    if (fc_fb_chain_count >= FC_FB_MAX_CHAINS) {
        fc_font_id *old = fc_fb_chains[0].ids;
        if (old) free(old);
        memmove(&fc_fb_chains[0], &fc_fb_chains[1],
                (size_t)(FC_FB_MAX_CHAINS - 1u) * sizeof(fc_fb_chain));
        fc_fb_chain_count = FC_FB_MAX_CHAINS - 1u;
    }
    chain = &fc_fb_chains[fc_fb_chain_count++];
    chain->db = db;
    chain->primary = primary;
    chain->ids = ids;
    chain->count = count;
    return chain;
}

/* ------------------------------------------------------------------ */
/* (family, codepoint) mapping cache                                   */
/* ------------------------------------------------------------------ */

#define FC_FB_CACHE_CAP 4096u

typedef struct fc_fb_cache_entry {
    fc_font_db *db;
    fc_font_id primary;
    uint32_t cp;
    fc_font_id font;
    uint32_t gid;
    int used;
} fc_fb_cache_entry;

static fc_fb_cache_entry fc_fb_cache[FC_FB_CACHE_CAP];

static uint32_t fc_fb_hash(const fc_font_db *db, fc_font_id primary, uint32_t cp) {
    uint64_t p = (uint64_t)(size_t)db;
    uint64_t h = (p ^ (p >> 32)) & 0xFFFFFFFFu;
    h = ((h * 2654435761u) ^ ((uint64_t)primary * 2246822519u) ^
         ((uint64_t)cp * 3266489917u)) & 0xFFFFFFFFu;
    h = (h ^ (h >> 15)) & 0xFFFFFFFFu;
    return (uint32_t)h & (FC_FB_CACHE_CAP - 1u);
}

static CPLUS_NULLABLE fc_fb_cache_entry *fc_fb_cache_find(fc_font_db *db, fc_font_id primary, uint32_t cp) {
    uint32_t idx = fc_fb_hash(db, primary, cp);
    uint32_t probes;
    for (probes = 0; probes < FC_FB_CACHE_CAP; probes++) {
        fc_fb_cache_entry *e = &fc_fb_cache[idx];
        if (!e->used) return NULL;
        if (e->db == db && e->primary == primary && e->cp == cp) return e;
        idx = (idx + 1u) & (FC_FB_CACHE_CAP - 1u);
    }
    return NULL;
}

static void fc_fb_cache_store(fc_font_db *db, fc_font_id primary, uint32_t cp,
                              fc_font_id font, uint32_t gid) {
    uint32_t idx = fc_fb_hash(db, primary, cp);
    uint32_t probes;
    for (probes = 0; probes < FC_FB_CACHE_CAP; probes++) {
        fc_fb_cache_entry *e = &fc_fb_cache[idx];
        if (!e->used || (e->db == db && e->primary == primary && e->cp == cp)) {
            e->db = db;
            e->primary = primary;
            e->cp = cp;
            e->font = font;
            e->gid = gid;
            e->used = 1;
            return;
        }
        idx = (idx + 1u) & (FC_FB_CACHE_CAP - 1u);
    }
}

void fc_fonts_fallback_reset(void) {
    uint32_t i;
    for (i = 0; i < fc_fb_chain_count; i++) {
        if (fc_fb_chains[i].ids) free(fc_fb_chains[i].ids);
        fc_fb_chains[i].ids = NULL;
        fc_fb_chains[i].db = NULL;
    }
    fc_fb_chain_count = 0u;
    memset(fc_fb_cache, 0, sizeof(fc_fb_cache));
}

int fc_fonts_fallback_resolve(fc_font_db *db, fc_font_id primary, uint32_t cp,
                              fc_font_id *out_font, uint32_t *out_gid) {
    fc_fb_cache_entry *hit;
    fc_fb_chain *chain;
    uint32_t k;
    if (!db || primary == 0 || primary == FC_NONE_ID || primary > db->face_count) return 0;
    if (cp == 0u) return 0;
    hit = fc_fb_cache_find(db, primary, cp);
    if (hit) {
        if (hit->font == FC_NONE_ID) return 0;
        if (out_font) *out_font = hit->font;
        if (out_gid) *out_gid = hit->gid;
        return 1;
    }
    chain = fc_fb_get_chain(db, primary);
    if (!chain) {
        fc_fb_cache_store(db, primary, cp, FC_NONE_ID, 0u);
        return 0;
    }
    for (k = 0; k < chain->count; k++) {
        fc_font_id id = chain->ids[k];
        fc_font_face *face;
        uint32_t gid;
        if (id == primary) continue;
        face = fc_fb_face(db, id);
        if (!face) continue;
        if (fc_font_face_ensure(face) != 0) continue;
        if (face->glyf.length == 0 || face->loca.length == 0) continue;
        if (fc_fb_is_color_bitmap(face)) continue;
        gid = fc_font_face_glyph(face, cp);
        if (gid == 0u || (face->num_glyphs > 0u && gid >= face->num_glyphs)) continue;
        if (!fc_fb_glyph_has_outline(face, gid)) continue;
        fc_fb_cache_store(db, primary, cp, id, gid);
        if (out_font) *out_font = id;
        if (out_gid) *out_gid = gid;
        return 1;
    }
    fc_fb_cache_store(db, primary, cp, FC_NONE_ID, 0u);
    return 0;
}

/* ------------------------------------------------------------------ */
/* Fallback-aware shaping                                              */
/* ------------------------------------------------------------------ */

int fc_fonts_shape_span(fc_font_db *db, fc_font_id font, float font_size,
                        const char *text, uint32_t len,
                        fc_glyph_span *out, uint32_t cap, uint32_t *out_count) {
    fc_font_face *primary_face;
    fc_font_id prev_font = 0;
    uint32_t prev_gid = 0;
    int have_prev = 0;
    uint32_t at = 0u;
    uint32_t count = 0u;
    if (!db || font == 0 || font == FC_NONE_ID || font > db->face_count) return -1;
    if (out_count) *out_count = 0u;
    if (!out) return -1;
    primary_face = fc_fb_face(db, font);
    if (!primary_face) return -1;
    if (fc_font_face_ensure(primary_face) != 0) return -1;
    if (!text) len = 0u;
    while (at < len) {
        uint32_t cp = 0u;
        uint32_t step = fc_fb_utf8_next(text, len, at, &cp);
        fc_font_id use_font = font;
        fc_font_face *use_face = primary_face;
        uint32_t gid = fc_font_face_glyph(primary_face, cp);
        float scale;
        float adv;
        if (gid == 0u) {
            fc_font_id fb_font = FC_NONE_ID;
            uint32_t fb_gid = 0u;
            if (fc_fonts_fallback_resolve(db, font, cp, &fb_font, &fb_gid)) {
                fc_font_face *fb_face = fc_fb_face(db, fb_font);
                if (fb_face) {
                    use_font = fb_font;
                    use_face = fb_face;
                    gid = fb_gid;
                }
            }
        }
        scale = (font_size < 0.0f ? 0.0f : font_size) /
                (float)(use_face->upem ? use_face->upem : 1000u);
        adv = (float)fc_font_advance_units(use_face, gid) * scale;
        if (count >= cap) break;
        if (have_prev && prev_font == use_font && use_face->kern.length >= 6u) {
            int kern = fc_font_kern_units(use_face, prev_gid, gid);
            if (kern != 0) out[count - 1].advance += (float)kern * scale;
        }
        out[count].font = use_font;
        out[count].glyph = (fc_glyph_id)(gid > 0xFFFFu ? 0u : gid);
        out[count].advance = adv;
        out[count].codepoint = cp;
        prev_font = use_font;
        prev_gid = gid;
        have_prev = 1;
        count++;
        at += step;
    }
    if (out_count) *out_count = count;
    return 0;
}
