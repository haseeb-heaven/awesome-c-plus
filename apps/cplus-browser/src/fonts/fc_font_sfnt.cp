/* fc_font_sfnt.cp — sfnt (TrueType/OpenType) and TTC header parsing.
 *
 * Reads the table directory, `name` (family / style / full / PostScript),
 * `head` (unitsPerEm, loca format), `maxp`, `hhea`, `OS/2` and `post`
 * metadata into a fc_font_face. File bytes are loaded lazily so scanning a
 * few hundred system fonts does not keep every font file in memory.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdint.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include "fc_font_internal.hp"

CPLUS_NULLABLE char *fc_font_strdup(const char *s) {
    size_t n;
    char *copy;
    if (!s) s = "";
    n = strlen(s);
    copy = (char *)malloc(n + 1);
    if (!copy) return NULL;
    memcpy(copy, s, n + 1);
    return copy;
}

int fc_font_read_file(const char *path, uint8_t **out, size_t *out_size) {
    FILE *fp;
    uint8_t *buf = NULL;
    long len = -1;
    size_t got = 0;
    int ok = 0;
    if (!path || !out || !out_size) return -1;
    *out = NULL;
    *out_size = 0;
    fp = fopen(path, "rb");
    if (!fp) return -1;
    if (fseek(fp, 0, SEEK_END) == 0) {
        len = ftell(fp);
        if (len > 12 && len <= 128l * 1024l * 1024l && fseek(fp, 0, SEEK_SET) == 0) {
            buf = (uint8_t *)malloc((size_t)len);
            if (buf) {
                got = fread(buf, 1, (size_t)len, fp);
                ok = got == (size_t)len;
            }
        }
    }
    fclose(fp);
    if (!ok || !buf) {
        if (buf) free(buf);
        return -1;
    }
    *out = buf;
    *out_size = (size_t)len;
    return 0;
}

int fc_font_map_file(const char *path, uint8_t **out, size_t *out_size) {
    int fd;
    struct stat st;
    void *map;
    if (!path || !out || !out_size) return -1;
    *out = NULL;
    *out_size = 0;
    fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    if (fstat(fd, &st) != 0 || st.st_size <= 12 ||
        (unsigned long long)st.st_size > 128ull * 1024ull * 1024ull) {
        close(fd);
        return -1;
    }
    map = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (map == MAP_FAILED) return -1;
    *out = (uint8_t *)map;
    *out_size = (size_t)st.st_size;
    return 0;
}

void fc_font_unmap_file(uint8_t *data, size_t size) {
    if (data && size > 0) (void)munmap((void *)data, size);
}

/* Lowercases and strips everything except [a-z0-9] so "Helvetica" and except [a-z0-9] so "Helvetica" and
 * "Helvetica Neue" compare predictably; spaces are kept as single spaces. */
void fc_font_fold_key(const char *in, char *out, size_t cap) {
    size_t j = 0;
    size_t i;
    if (cap == 0) return;
    if (!in) {
        out[0] = '\0';
        return;
    }
    for (i = 0; in[i] != '\0' && j + 1 < cap; i++) {
        unsigned char c = (unsigned char)in[i];
        if (c == '\t' || c == '\n' || c == '\r') c = ' ';
        if (c >= 'A' && c <= 'Z') c = (unsigned char)(c - 'A' + 'a');
        out[j++] = (char)c;
    }
    while (j > 0 && out[j - 1] == ' ') j--;
    out[j] = '\0';
}

int fc_font_file_offsets(const uint8_t *data, size_t size, uint32_t *out, int cap) {
    uint32_t sig;
    if (!data || !out || cap <= 0 || size < 12) return 0;
    sig = fc_font_u32(data);
    if (sig == 0x74746366u) { /* 'ttcf' */
        uint32_t n = fc_font_u32(data + 8);
        uint32_t i;
        int count = 0;
        if (n > 256) n = 256;
        if ((size_t)12 + (size_t)n * 4 > size) return 0;
        for (i = 0; i < n && count < cap; i++) {
            uint32_t at = fc_font_u32(data + 12 + i * 4);
            int dup = 0;
            int k;
            if (at <= 0 || (size_t)at + 12 > size) continue;
            for (k = 0; k < count; k++) {
                if (out[k] == at) dup = 1;
            }
            if (!dup) out[count++] = at;
        }
        return count;
    }
    if (sig == 0x00010000u || sig == 0x4F54544Fu || sig == 0x74727565u) {
        out[0] = 0;
        return 1;
    }
    return 0;
}

int fc_font_face_load(fc_font_face *face) {
    uint8_t *buf = NULL;
    size_t size = 0;
    if (!face) return -1;
    if (face->data_loaded == 1) return 0;
    if (face->data_loaded == -1) return -1;
    if (!face->path) {
        face->data_loaded = -1;
        return -1;
    }
    if (fc_font_map_file(face->path, &buf, &size) != 0 || !buf) {
        face->data_loaded = -1;
        return -1;
    }
    face->data = buf;
    face->data_size = size;
    face->data_loaded = 1;
    return 0;
}

void fc_font_face_unload(fc_font_face *face) {
    if (!face) return;
    if (face->data) fc_font_unmap_file(face->data, face->data_size);
    face->data = NULL;
    face->data_size = 0;
    face->data_loaded = 0;
}

static void fc_font_pick_raw(char *dst, size_t cap, int *score, int next_score,
                             const uint8_t *src, size_t len) {
    if (len == 0 || len + 1 > cap) return;
    if (*score >= 0 && next_score < *score) return;
    memcpy(dst, src, len);
    dst[len] = '\0';
    *score = next_score;
}

static void fc_font_utf16be(char *dst, size_t cap, const uint8_t *src, size_t len, int *out_score,
                            int score) {
    size_t i = 0;
    size_t j = 0;
    if (cap == 0) return;
    while (i + 2 <= len && j + 4 < cap) {
        uint32_t cp = ((uint32_t)src[i] << 8) | (uint32_t)src[i + 1];
        i += 2;
        if (cp >= 0xD800 && cp <= 0xDBFF && i + 2 <= len) {
            uint32_t lo = ((uint32_t)src[i] << 8) | (uint32_t)src[i + 1];
            if (lo >= 0xDC00 && lo <= 0xDFFF) {
                cp = 0x10000u + ((cp - 0xD800u) << 10) + (lo - 0xDC00u);
                i += 2;
            }
        }
        if (cp >= 0xDC00 && cp <= 0xDFFF) cp = 0xFFFDu;
        if (cp < 0x80u) {
            dst[j++] = (char)(unsigned char)cp;
        } else if (cp < 0x800u) {
            dst[j++] = (char)(unsigned char)(0xC0u | (cp >> 6));
            dst[j++] = (char)(unsigned char)(0x80u | (cp & 0x3Fu));
        } else if (cp < 0x10000u) {
            dst[j++] = (char)(unsigned char)(0xE0u | (cp >> 12));
            dst[j++] = (char)(unsigned char)(0x80u | ((cp >> 6) & 0x3Fu));
            dst[j++] = (char)(unsigned char)(0x80u | (cp & 0x3Fu));
        } else {
            dst[j++] = (char)(unsigned char)(0xF0u | (cp >> 18));
            dst[j++] = (char)(unsigned char)(0x80u | ((cp >> 12) & 0x3Fu));
            dst[j++] = (char)(unsigned char)(0x80u | ((cp >> 6) & 0x3Fu));
            dst[j++] = (char)(unsigned char)(0x80u | (cp & 0x3Fu));
        }
    }
    dst[j] = '\0';
    *out_score = score;
}

static void fc_font_latin1(char *dst, size_t cap, const uint8_t *src, size_t len, int *out_score,
                           int score) {
    size_t i;
    size_t j = 0;
    if (cap == 0) return;
    for (i = 0; i < len && j + 3 < cap; i++) {
        uint32_t c = src[i];
        if (c < 0x80u) {
            dst[j++] = (char)(unsigned char)c;
        } else {
            dst[j++] = (char)(unsigned char)(0xC0u | (c >> 6));
            dst[j++] = (char)(unsigned char)(0x80u | (c & 0x3Fu));
        }
    }
    dst[j] = '\0';
    *out_score = score;
}

static void fc_font_parse_names(fc_font_face *face) {
    const uint8_t *d = face->data;
    size_t size = face->data_size;
    size_t base = face->name.offset;
    uint16_t count, str_off;
    int fam_score = -1, sty_score = -1, full_score = -1, ps_score = -1;
    int tfam_score = -1, tsty_score = -1;
    char fam[256] = "", sty[128] = "", full[256] = "", ps[256] = "", tfam[256] = "", tsty[128] = "";
    uint32_t i;
    if (face->name.length < 6 || base + 6 > size) return;
    count = fc_font_u16(d + base + 2);
    str_off = fc_font_u16(d + base + 4);
    for (i = 0; i < count; i++) {
        size_t rec = base + 6 + (size_t)i * 12;
        uint16_t plat, enc, lang, nid, len, soff;
        size_t at;
        int score = 0;
        char tmp[256];
        int dummy = -1;
        if (rec + 12 > base + face->name.length || rec + 12 > size) break;
        plat = fc_font_u16(d + rec);
        enc = fc_font_u16(d + rec + 2);
        lang = fc_font_u16(d + rec + 4);
        nid = fc_font_u16(d + rec + 6);
        len = fc_font_u16(d + rec + 8);
        soff = fc_font_u16(d + rec + 10);
        if (nid != 1 && nid != 2 && nid != 4 && nid != 6 && nid != 16 && nid != 17) continue;
        at = base + (size_t)str_off + soff;
        if (at + len > size || at + len > base + face->name.length) continue;
        if (plat == 3 && (enc == 1 || enc == 10)) {
            score = (lang == 0x0409) ? 4 : 3;
            fc_font_utf16be(tmp, sizeof(tmp), d + at, len, &dummy, score);
        } else if (plat == 0) {
            score = (lang == 0x0409) ? 2 : 1;
            fc_font_utf16be(tmp, sizeof(tmp), d + at, len, &dummy, score);
        } else if (plat == 1 && enc == 0) {
            score = (lang == 0) ? 1 : 0;
            if (score == 0) continue;
            fc_font_latin1(tmp, sizeof(tmp), d + at, len, &dummy, score);
        } else {
            continue;
        }
        if (tmp[0] == '\0') continue;
        if (nid == 1) fc_font_pick_raw(fam, sizeof(fam), &fam_score, score, (const uint8_t *)tmp, strlen(tmp));
        else if (nid == 2) fc_font_pick_raw(sty, sizeof(sty), &sty_score, score, (const uint8_t *)tmp, strlen(tmp));
        else if (nid == 4) fc_font_pick_raw(full, sizeof(full), &full_score, score, (const uint8_t *)tmp, strlen(tmp));
        else if (nid == 6) fc_font_pick_raw(ps, sizeof(ps), &ps_score, score, (const uint8_t *)tmp, strlen(tmp));
        else if (nid == 16) fc_font_pick_raw(tfam, sizeof(tfam), &tfam_score, score, (const uint8_t *)tmp, strlen(tmp));
        else if (nid == 17) fc_font_pick_raw(tsty, sizeof(tsty), &tsty_score, score, (const uint8_t *)tmp, strlen(tmp));
    }
    if (tfam[0] != '\0') {
        face->family = fc_font_strdup(tfam);
    } else if (fam[0] != '\0') {
        face->family = fc_font_strdup(fam);
    } else if (face->path) {
        const char *base_name = strrchr(face->path, '/');
        char stem[256];
        size_t n, k = 0;
        base_name = base_name ? base_name + 1 : face->path;
        n = strlen(base_name);
        while (k < sizeof(stem) - 1 && k < n) {
            char c = base_name[k];
            if (c == '.') break;
            stem[k] = c;
            k++;
        }
        stem[k] = '\0';
        face->family = fc_font_strdup(k > 0 ? stem : "unknown");
    } else {
        face->family = fc_font_strdup("unknown");
    }
    face->style = fc_font_strdup(tsty[0] != '\0' ? tsty : (sty[0] != '\0' ? sty : "Regular"));
    face->full_name = fc_font_strdup(full[0] != '\0' ? full : face->family);
    face->postscript = fc_font_strdup(ps[0] != '\0' ? ps : face->family);
}

static void fc_font_parse_metrics(fc_font_face *face) {
    const uint8_t *d = face->data;
    size_t size = face->data_size;
    int32_t asc = 0, desc = 0, gap = 0;
    uint32_t upem = face->upem ? face->upem : 1000;
    if (face->hhea.length >= 36) {
        size_t at = face->hhea.offset;
        asc = (int32_t)fc_font_i16(d + at + 4);
        desc = (int32_t)fc_font_i16(d + at + 6);
        gap = (int32_t)fc_font_i16(d + at + 8);
        face->num_hmetrics = fc_font_u16(d + at + 34);
    }
    if (face->os2.length >= 78) {
        size_t at = face->os2.offset;
        uint16_t version = fc_font_u16(d + at);
        uint16_t fs_sel = fc_font_u16(d + at + 62);
        int use_typo = (fs_sel & 0x80u) != 0;
        uint32_t wc = fc_font_u16(d + at + 4);
        if (wc >= 100 && wc <= 900) face->weight = wc;
        if (fs_sel & 0x01u) face->italic = 1;
        if (use_typo || (asc == 0 && desc == 0)) {
            int32_t ta = (int32_t)fc_font_i16(d + at + 68);
            int32_t td = (int32_t)fc_font_i16(d + at + 70);
            int32_t tg = (int32_t)fc_font_i16(d + at + 72);
            if (ta != 0 || td != 0) {
                asc = ta;
                desc = td;
                gap = tg;
            } else {
                asc = (int32_t)fc_font_u16(d + at + 74);
                desc = -(int32_t)fc_font_u16(d + at + 76);
            }
        }
        if (version >= 2 && face->os2.length >= 90) {
            face->x_height_units = (int32_t)fc_font_i16(d + at + 86);
            face->cap_height_units = (int32_t)fc_font_i16(d + at + 88);
        }
    }
    if (face->post.length >= 16) {
        size_t at = face->post.offset;
        face->underline_pos_units = (int32_t)fc_font_i16(d + at + 8);
        face->underline_size_units = (int32_t)fc_font_i16(d + at + 10);
        if (fc_font_u32(d + at + 12) != 0) face->monospace = 1;
    }
    if (asc == 0 && desc == 0) {
        asc = (int32_t)(upem * 4 / 5);
        desc = -(int32_t)(upem / 5);
    }
    if (desc > 0) desc = -desc;
    face->ascent_units = asc;
    face->descent_units = -desc;
    face->line_gap_units = gap;
    if (face->x_height_units <= 0) face->x_height_units = (int32_t)(upem / 2);
    if (face->cap_height_units <= 0) face->cap_height_units = (int32_t)((upem * 7) / 10);
    (void)size;
}

static void fc_font_pick_cmap(fc_font_face *face) {
    const uint8_t *d = face->data;
    size_t size = face->data_size;
    size_t cbase = face->cmap.offset;
    uint16_t n;
    uint32_t i;
    int best = 0;
    if (face->cmap.length < 4 || cbase + 4 > size) return;
    n = fc_font_u16(d + cbase + 2);
    if (n > 1024) n = 1024;
    for (i = 0; i < n; i++) {
        size_t rec = cbase + 4 + (size_t)i * 8;
        uint16_t plat, enc;
        uint32_t sub, at, fmt;
        int score = 0;
        if (rec + 8 > size) break;
        plat = fc_font_u16(d + rec);
        enc = fc_font_u16(d + rec + 2);
        sub = fc_font_u32(d + rec + 4);
        at = (uint32_t)(cbase + sub);
        if (at + 6 > size) continue;
        fmt = fc_font_u16(d + at);
        if (!(fmt == 0 || fmt == 4 || fmt == 6 || fmt == 12 || fmt == 13)) continue;
        if (plat == 3 && enc == 10) score = 9;
        else if (plat == 0 && (enc == 4 || enc == 6)) score = 8;
        else if (plat == 3 && enc == 1) score = 7;
        else if (plat == 0 && enc < 4) score = 6;
        else if (plat == 3 && enc == 0) score = 5;
        else if (plat == 1 && enc == 0) score = 1;
        if (score > best) {
            best = score;
            face->cmap_at = at;
            face->cmap_fmt = fmt;
            face->symbol = (score == 5);
        }
    }
}

int fc_font_face_parse(fc_font_face *face) {
    const uint8_t *d;
    size_t size;
    uint32_t sig, num_tables, i;
    size_t base;
    if (!face || !face->data) return -1;
    d = face->data;
    size = face->data_size;
    base = face->base;
    if (base + 12 > size) return -1;
    sig = fc_font_u32(d + base);
    if (!(sig == 0x00010000u || sig == 0x4F54544Fu || sig == 0x74727565u)) return -1;
    num_tables = fc_font_u16(d + base + 4);
    if (num_tables > 4096) return -1;
    if (base + 12 + (size_t)num_tables * 16 > size) return -1;
    memset(&face->cmap, 0, sizeof(face->cmap));
    memset(&face->head, 0, sizeof(face->head));
    memset(&face->hhea, 0, sizeof(face->hhea));
    memset(&face->hmtx, 0, sizeof(face->hmtx));
    memset(&face->maxp, 0, sizeof(face->maxp));
    memset(&face->os2, 0, sizeof(face->os2));
    memset(&face->name, 0, sizeof(face->name));
    memset(&face->post, 0, sizeof(face->post));
    memset(&face->loca, 0, sizeof(face->loca));
    memset(&face->glyf, 0, sizeof(face->glyf));
    memset(&face->kern, 0, sizeof(face->kern));
    for (i = 0; i < num_tables; i++) {
        size_t rec = base + 12 + (size_t)i * 16;
        uint32_t tag = fc_font_u32(d + rec);
        uint32_t off = fc_font_u32(d + rec + 8);
        uint32_t len = fc_font_u32(d + rec + 12);
        fc_font_table t;
        if ((size_t)off > size) continue;
        if (len > size - (size_t)off) len = (uint32_t)(size - (size_t)off);
        t.offset = off;
        t.length = len;
        switch (tag) {
            case 0x636D6170u: face->cmap = t; break; /* cmap */
            case 0x68656164u: face->head = t; break; /* head */
            case 0x68686561u: face->hhea = t; break; /* hhea */
            case 0x686D7478u: face->hmtx = t; break; /* hmtx */
            case 0x6D617870u: face->maxp = t; break; /* maxp */
            case 0x4F532F32u: face->os2 = t; break;  /* OS/2 */
            case 0x6E616D65u: face->name = t; break; /* name */
            case 0x706F7374u: face->post = t; break; /* post */
            case 0x6C6F6361u: face->loca = t; break; /* loca */
            case 0x676C7966u: face->glyf = t; break; /* glyf */
            case 0x6B65726Eu: face->kern = t; break; /* kern */
            default: break;
        }
    }
    if (face->cmap.length == 0 && face->head.length == 0) return -1;
    face->upem = 1000;
    if (face->head.length >= 54) {
        uint32_t upem = fc_font_u16(d + face->head.offset + 18);
        uint16_t mac_style = fc_font_u16(d + face->head.offset + 44);
        if (upem >= 16 && upem <= 16384) face->upem = upem;
        face->loca_long = fc_font_i16(d + face->head.offset + 50) != 0;
        if (mac_style & 0x02u) face->italic = 1;
    }
    if (face->maxp.length >= 6) {
        face->num_glyphs = fc_font_u16(d + face->maxp.offset + 4);
    }
    face->weight = (face->weight >= 100 && face->weight <= 900) ? face->weight : 400;
    fc_font_parse_names(face);
    fc_font_parse_metrics(face);
    fc_font_pick_cmap(face);
    if (face->weight == 0) face->weight = 400;
    if (!face->italic && face->style) {
        char key[128];
        fc_font_fold_key(face->style, key, sizeof(key));
        if (strstr(key, "italic") || strstr(key, "oblique")) face->italic = 1;
    }
    if (!face->monospace && face->family) {
        char key[256];
        fc_font_fold_key(face->family, key, sizeof(key));
        if (strstr(key, "mono") || strstr(key, "courier") || strstr(key, "menlo") ||
            strstr(key, "consol")) {
            face->monospace = 1;
        }
    }
    face->parsed = 1;
    return 0;
}

int fc_font_face_ensure(fc_font_face *face) {
    if (!face) return -1;
    if (face->data_loaded != 1) {
        if (fc_font_face_load(face) != 0) return -1;
    }
    if (!face->parsed) {
        if (fc_font_face_parse(face) != 0) return -1;
    }
    return 0;
}

void fc_font_face_free(fc_font_face *face) {
    if (!face) return;
    if (face->data) fc_font_unmap_file(face->data, face->data_size);
    face->data = NULL;
    face->data_size = 0;
    face->data_loaded = 0;
    if (face->path) free(face->path);
    if (face->family) free(face->family);
    if (face->style) free(face->style);
    if (face->full_name) free(face->full_name);
    if (face->postscript) free(face->postscript);
    face->path = NULL;
    face->family = NULL;
    face->style = NULL;
    face->full_name = NULL;
    face->postscript = NULL;
}
