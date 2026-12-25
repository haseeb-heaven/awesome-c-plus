/*
 * cwriter_layout.cp — TrueType metrics (stb_truetype) and the paginated layout
 * engine: word wrap, aligned blocks, headings, lists, tables, images, page
 * breaks, plus caret mapping and hit testing for the GUI.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include "stb_truetype.h"
#include "stb_image.h"
#include "cwriter.h"

/* ---------- font registry ---------- */

#define CW_FACES 6

typedef struct {
    unsigned char *data;
    long size;
    stbtt_fontinfo info;
    int ok;
    char path[512];
} CwFace;

static CwFace g_faces[CW_FACES];
static int g_fonts_inited = 0;

static const char *g_face_files[CW_FACES][4] = {
    {"Georgia.ttf", "Times New Roman.ttf", "DejaVuSerif.ttf", "LiberationSerif-Regular.ttf"},
    {"Georgia Bold.ttf", "Times New Roman Bold.ttf", "DejaVuSerif-Bold.ttf", "LiberationSerif-Bold.ttf"},
    {"Georgia Italic.ttf", "Times New Roman Italic.ttf", "DejaVuSerif-Italic.ttf", "LiberationSerif-Italic.ttf"},
    {"Georgia Bold Italic.ttf", "Times New Roman Bold Italic.ttf", "DejaVuSerif-BoldItalic.ttf", "LiberationSerif-BoldItalic.ttf"},
    {"Arial.ttf", "DejaVuSans.ttf", "LiberationSans-Regular.ttf", "FreeSans.ttf"},
    {"Arial Bold.ttf", "DejaVuSans-Bold.ttf", "LiberationSans-Bold.ttf", "FreeSansBold.ttf"},
};

static const char *g_font_dirs[] = {
    "/System/Library/Fonts/Supplemental",
    "/System/Library/Fonts",
    "/Library/Fonts",
    "/usr/share/fonts/truetype/dejavu",
    "/usr/share/fonts/truetype/liberation",
    "/usr/share/fonts/truetype/liberation2",
    "/usr/share/fonts/truetype/freefont",
    "/usr/share/fonts/TTF",
    "/usr/share/fonts",
};

static int face_load_file(CwFace *f, const char *path) {
    FILE *fp = fopen(path, "rb");
    if (fp == NULL) return 0;
    long sz = -1;
    CPLUS_NULLABLE unsigned char *buf = NULL;
    int ok = 0;
    if (fseek(fp, 0, SEEK_END) == 0) {
        sz = ftell(fp);
        if (sz > 0 && sz <= 64L * 1024L * 1024L && fseek(fp, 0, SEEK_SET) == 0) {
            buf = (unsigned char *)cw_mem_alloc((size_t)sz);
            if (buf != NULL) {
                size_t got = fread(buf, 1, (size_t)sz, fp);
                if (got == (size_t)sz) {
                    int off = stbtt_GetFontOffsetForIndex(buf, 0);
                    if (off >= 0 && stbtt_InitFont(&f->info, buf, off)) ok = 1;
                }
            }
        }
    }
    fclose(fp);
    if (!ok) {
        cw_mem_free(buf);
        return 0;
    }
    f->data = buf;
    f->size = sz;
    f->ok = 1;
    snprintf(f->path, sizeof(f->path), "%s", path);
    return 1;
}

void cw_fonts_init(void) {
    if (g_fonts_inited) return;
    g_fonts_inited = 1;
    const char *envdir = getenv("CW_FONT_DIR");
    for (int i = 0; i < CW_FACES; i++) {
        memset(&g_faces[i], 0, sizeof(g_faces[i]));
        char cand[1024];
        if (envdir != NULL && envdir[0] != '\0') {
            for (int k = 0; k < 4 && !g_faces[i].ok; k++) {
                snprintf(cand, sizeof(cand), "%s/%s", envdir, g_face_files[i][k]);
                face_load_file(&g_faces[i], cand);
            }
        }
        int ndirs = (int)(sizeof(g_font_dirs) / sizeof(g_font_dirs[0]));
        for (int d = 0; d < ndirs && !g_faces[i].ok; d++) {
            for (int k = 0; k < 4 && !g_faces[i].ok; k++) {
                snprintf(cand, sizeof(cand), "%s/%s", g_font_dirs[d], g_face_files[i][k]);
                face_load_file(&g_faces[i], cand);
            }
        }
        if (!g_faces[i].ok && i > 0 && g_faces[0].ok) {
            g_faces[i].data = g_faces[0].data;
            g_faces[i].size = g_faces[0].size;
            g_faces[i].info = g_faces[0].info;
            g_faces[i].ok = 1;
            snprintf(g_faces[i].path, sizeof(g_faces[i].path), "%s", g_faces[0].path);
        }
    }
    if (!g_faces[4].ok && g_faces[0].ok) {
        g_faces[4].data = g_faces[0].data;
        g_faces[4].size = g_faces[0].size;
        g_faces[4].info = g_faces[0].info;
        g_faces[4].ok = 1;
        snprintf(g_faces[4].path, sizeof(g_faces[4].path), "%s", g_faces[0].path);
    }
    if (!g_faces[5].ok && g_faces[1].ok) {
        g_faces[5].data = g_faces[1].data;
        g_faces[5].size = g_faces[1].size;
        g_faces[5].info = g_faces[1].info;
        g_faces[5].ok = 1;
        snprintf(g_faces[5].path, sizeof(g_faces[5].path), "%s", g_faces[1].path);
    }
}

int cw_fonts_ready(void) {
    cw_fonts_init();
    return g_faces[0].ok;
}

const char *cw_font_path(int face) {
    cw_fonts_init();
    if (face < 0 || face >= CW_FACES) face = 0;
    return g_faces[face].path;
}

static int face_resolve(int face) {
    if (face < 0 || face >= CW_FACES) face = 0;
    if (g_faces[face].ok) return face;
    if (g_faces[0].ok) return 0;
    return -1;
}

int cw_face_for_style(unsigned char style, int family) {
    if (family == 1) {
        return (style & CW_STYLE_BOLD) ? 5 : 4;
    }
    int f = 0;
    if (style & CW_STYLE_BOLD) f += 1;
    if (style & CW_STYLE_ITALIC) f += 2;
    return f;
}

float cw_measure(const char *s, int n, int face, int size) {
    cw_fonts_init();
    int fr = face_resolve(face);
    if (fr < 0) return (float)n * (float)size * 0.5f;
    float sc = stbtt_ScaleForPixelHeight(&g_faces[fr].info, (float)size);
    float w = 0.0f;
    for (int i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        int cp = c < 128 ? (int)c : '?';
        int adv = 0;
        int lsb = 0;
        stbtt_GetCodepointHMetrics(&g_faces[fr].info, cp, &adv, &lsb);
        w += (float)adv * sc;
    }
    return w;
}

float cw_measure_styled(const CwText *t, int a, int b, int family, int size) {
    if (t == NULL) return 0.0f;
    if (a < 0) a = 0;
    if (b > t->len) b = t->len;
    float w = 0.0f;
    int i = a;
    while (i < b) {
        int j = i;
        unsigned char st = t->style[i];
        while (j < b && t->style[j] == st) j++;
        int face = cw_face_for_style(st, family);
        w += cw_measure(t->text + i, j - i, face, size);
        i = j;
    }
    return w;
}

float cw_face_ascent(int face, int size) {
    cw_fonts_init();
    int fr = face_resolve(face);
    if (fr < 0) return (float)size * 0.8f;
    float sc = stbtt_ScaleForPixelHeight(&g_faces[fr].info, (float)size);
    int asc = 0;
    int desc = 0;
    int gap = 0;
    stbtt_GetFontVMetrics(&g_faces[fr].info, &asc, &desc, &gap);
    return (float)asc * sc;
}

float cw_face_descent(int face, int size) {
    cw_fonts_init();
    int fr = face_resolve(face);
    if (fr < 0) return (float)size * 0.2f;
    float sc = stbtt_ScaleForPixelHeight(&g_faces[fr].info, (float)size);
    int asc = 0;
    int desc = 0;
    int gap = 0;
    stbtt_GetFontVMetrics(&g_faces[fr].info, &asc, &desc, &gap);
    return (float)(-desc) * sc;
}

/* ---------- layout builder ---------- */

typedef struct {
    const CwDoc *d;
    CwLayout *L;
    int page;
    float y;
    float x0;
    float cw;
    float page_bottom;
} Lay;

static void new_page(Lay *st) {
    st->page++;
    st->y = (float)CW_MARGIN;
}

static int push_line(CwLayout *L, CwLine ln) {
    if (L->nlines + 1 > L->lines_cap) {
        int cap = L->lines_cap > 0 ? L->lines_cap * 2 : 128;
        CwLine *nl = (CwLine *)cw_mem_alloc((size_t)cap * sizeof(CwLine));
        if (nl == NULL) return 0;
        if (L->lines != NULL) {
            memcpy(nl, L->lines, (size_t)L->nlines * sizeof(CwLine));
            cw_mem_free(L->lines);
        }
        L->lines = nl;
        L->lines_cap = cap;
    }
    L->lines[L->nlines++] = ln;
    return 1;
}

static int push_span(CwLayout *L, CwSpan sp) {
    if (L->nspans + 1 > L->spans_cap) {
        int cap = L->spans_cap > 0 ? L->spans_cap * 2 : 256;
        CwSpan *ns = (CwSpan *)cw_mem_alloc((size_t)cap * sizeof(CwSpan));
        if (ns == NULL) return 0;
        if (L->spans != NULL) {
            memcpy(ns, L->spans, (size_t)L->nspans * sizeof(CwSpan));
            cw_mem_free(L->spans);
        }
        L->spans = ns;
        L->spans_cap = cap;
    }
    L->spans[L->nspans++] = sp;
    return 1;
}

static int push_rect(CwLayout *L, CwRect r) {
    if (L->nrects + 1 > L->rects_cap) {
        int cap = L->rects_cap > 0 ? L->rects_cap * 2 : 64;
        CwRect *nr = (CwRect *)cw_mem_alloc((size_t)cap * sizeof(CwRect));
        if (nr == NULL) return 0;
        if (L->rects != NULL) {
            memcpy(nr, L->rects, (size_t)L->nrects * sizeof(CwRect));
            cw_mem_free(L->rects);
        }
        L->rects = nr;
        L->rects_cap = cap;
    }
    L->rects[L->nrects++] = r;
    return 1;
}

static int push_image(CwLayout *L, CwImageBox ib) {
    if (L->nimages + 1 > L->images_cap) {
        int cap = L->images_cap > 0 ? L->images_cap * 2 : 8;
        CwImageBox *ni = (CwImageBox *)cw_mem_alloc((size_t)cap * sizeof(CwImageBox));
        if (ni == NULL) return 0;
        if (L->images != NULL) {
            memcpy(ni, L->images, (size_t)L->nimages * sizeof(CwImageBox));
            cw_mem_free(L->images);
        }
        L->images = ni;
        L->images_cap = cap;
    }
    L->images[L->nimages++] = ib;
    return 1;
}

static int push_scratch(CwLayout *L, const char *s) {
    int n = (int)strlen(s);
    if (L->scratch_len + n + 1 > L->scratch_cap) {
        int cap = L->scratch_cap > 0 ? L->scratch_cap : 64;
        while (cap < L->scratch_len + n + 1) cap *= 2;
        char *ns = (char *)cw_mem_alloc((size_t)cap);
        if (ns == NULL) return -1;
        if (L->scratch != NULL) {
            memcpy(ns, L->scratch, (size_t)L->scratch_len + 1);
            cw_mem_free(L->scratch);
        }
        L->scratch = ns;
        L->scratch_cap = cap;
    }
    int off = L->scratch_len;
    memcpy(L->scratch + off, s, (size_t)n + 1);
    L->scratch_len += n + 1;
    return off;
}

static void emit_line(Lay *st, int block, int cell, const CwText *t, int a, int b, float x_text,
                      float avail, float line_h, int size, int family, int align, int in_table,
                      int marker, int number, float marker_x) {
    CwLayout *L = st->L;
    while (b > a && t->text[b - 1] == ' ') b--;
    float w = cw_measure_styled(t, a, b, family, size);
    float x = x_text;
    if (align == CW_ALIGN_CENTER) x += (avail - w) * 0.5f;
    else if (align == CW_ALIGN_RIGHT) x += avail - w;
    if (x < x_text) x = x_text;
    int base_face = cw_face_for_style(0, family);
    float asc = cw_face_ascent(base_face, size);
    float desc = cw_face_descent(base_face, size);
    float baseline = st->y + (line_h - (asc + desc)) * 0.5f + asc;
    CwLine ln;
    memset(&ln, 0, sizeof(ln));
    ln.page = st->page;
    ln.block = block;
    ln.cell = cell;
    ln.pos_start = a;
    ln.pos_end = b;
    ln.x = x;
    ln.y = st->y;
    ln.w = w;
    ln.h = line_h;
    ln.baseline = baseline;
    ln.content_x = x;
    ln.span_first = L->nspans;
    ln.size = size;
    ln.family = family;
    ln.align = align;
    ln.in_table = in_table;
    push_line(L, ln);
    if (marker == 1) {
        CwRect r;
        memset(&r, 0, sizeof(r));
        r.kind = 1;
        r.page = st->page;
        r.x = marker_x;
        r.y = st->y + line_h * 0.5f - 2.5f;
        r.w = 5.5f;
        r.h = 5.5f;
        r.block = block;
        r.cell = -1;
        r.r = 34;
        r.g = 38;
        r.b = 48;
        push_rect(L, r);
    } else if (marker == 2) {
        char num[16];
        snprintf(num, sizeof(num), "%d.", number);
        int off = push_scratch(L, num);
        if (off >= 0) {
            CwSpan sp;
            memset(&sp, 0, sizeof(sp));
            sp.block = block;
            sp.cell = -1;
            sp.pos = a;
            sp.len = 0;
            sp.text_off = off;
            sp.text_len = (int)strlen(num);
            float nw = cw_measure(num, sp.text_len, base_face, size);
            sp.x = marker_x - nw;
            if (sp.x < CW_MARGIN - 24) sp.x = CW_MARGIN - 24;
            sp.baseline = baseline;
            sp.w = nw;
            sp.face = base_face;
            sp.size = size;
            sp.style = 0;
            push_span(L, sp);
        }
    }
    int i = a;
    while (i < b) {
        int j = i;
        unsigned char sty = t->style[i];
        while (j < b && t->style[j] == sty) j++;
        CwSpan sp;
        memset(&sp, 0, sizeof(sp));
        sp.block = block;
        sp.cell = cell;
        sp.pos = i;
        sp.len = j - i;
        sp.text_off = -1;
        sp.text_len = 0;
        sp.x = x + cw_measure_styled(t, a, i, family, size);
        sp.baseline = baseline;
        sp.w = cw_measure_styled(t, i, j, family, size);
        sp.face = cw_face_for_style(sty, family);
        sp.size = size;
        sp.style = sty;
        push_span(L, sp);
        i = j;
    }
    L->lines[L->nlines - 1].span_count = L->nspans - ln.span_first;
}

/* Shared greedy word-wrap loop. Calls emit_line per line (emit=1) or just
 * counts lines (emit=0, st->y untouched). */
static int wrap_loop(Lay *st, int block, int cell, const CwText *t, float x_text, float avail,
                     float line_h, int size, int family, int align, int in_table, int marker,
                     int number, float marker_x, int emit) {
    int len = t->len;
    int lines = 0;
    int first = 1;
    int i = 0;
    if (len == 0) {
        if (emit) {
            if (st->y + line_h > st->page_bottom) new_page(st);
            emit_line(st, block, cell, t, 0, 0, x_text, avail, line_h, size, family, align, in_table,
                      first ? marker : 0, number, marker_x);
            st->y += line_h;
        }
        return 1;
    }
    while (i < len) {
        while (i < len && t->text[i] == ' ') i++;
        if (i >= len) break;
        int line_start = i;
        int line_end = i;
        while (i < len) {
            int j = i;
            while (j < len && t->text[j] != ' ') j++;
            float w_try = cw_measure_styled(t, line_start, j, family, size);
            if (w_try <= avail) {
                line_end = j;
                i = j;
                while (i < len && t->text[i] == ' ') i++;
                continue;
            }
            if (line_end == line_start) {
                int k = line_start + 1;
                int last = line_start + 1;
                while (k <= j) {
                    if (cw_measure_styled(t, line_start, k, family, size) > avail && k > line_start + 1) {
                        last = k - 1;
                        break;
                    }
                    last = k;
                    k++;
                }
                line_end = last;
                i = last;
                break;
            }
            break;
        }
        if (line_end <= line_start) break;
        if (emit) {
            if (st->y + line_h > st->page_bottom) new_page(st);
            emit_line(st, block, cell, t, line_start, line_end, x_text, avail, line_h, size, family, align,
                      in_table, first ? marker : 0, number, marker_x);
            st->y += line_h;
        }
        lines++;
        first = 0;
    }
    if (lines < 1) lines = 1;
    return lines;
}

static void lay_table_block(Lay *st, int block, const CwBlock *b) {
    CwLayout *L = st->L;
    int rows = b->rows;
    int cols = b->cols;
    if (cols < 1) cols = 1;
    if (cols > 6) cols = 6;
    if (rows < 1) rows = 1;
    float colw = st->cw / (float)cols;
    int size = 15;
    float line_h = 22.0f;
    float pad = 6.0f;
    if (st->y + line_h + 2 * pad > st->page_bottom) new_page(st);
    st->y += 4.0f;
    for (int r = 0; r < rows; r++) {
        int maxlines = 1;
        for (int c = 0; c < cols; c++) {
            int idx = r * cols + c;
            if (idx >= b->rows * b->cols) continue;
            int n = wrap_loop(st, block, idx, &b->cells[idx], 0, colw - 2 * pad, line_h, size, 0,
                              CW_ALIGN_LEFT, 1, 0, 0, 0, 0);
            if (n > maxlines) maxlines = n;
        }
        float rowh = (float)maxlines * line_h + 2 * pad;
        if (st->y + rowh > st->page_bottom) new_page(st);
        float row_y = st->y;
        if (r == 0) {
            CwRect fill;
            memset(&fill, 0, sizeof(fill));
            fill.kind = 2;
            fill.page = st->page;
            fill.x = st->x0;
            fill.y = row_y;
            fill.w = st->cw;
            fill.h = rowh;
            fill.block = block;
            fill.cell = -1;
            fill.r = 243;
            fill.g = 244;
            fill.b = 246;
            push_rect(L, fill);
        }
        for (int c = 0; c < cols; c++) {
            int idx = r * cols + c;
            if (idx >= b->rows * b->cols) continue;
            st->y = row_y + pad;
            wrap_loop(st, block, idx, &b->cells[idx], st->x0 + (float)c * colw + pad, colw - 2 * pad,
                      line_h, size, 0, CW_ALIGN_LEFT, 1, 0, 0, 0, 1);
        }
        st->y = row_y + rowh;
        CwRect border;
        memset(&border, 0, sizeof(border));
        border.kind = 0;
        border.page = st->page;
        border.x = st->x0;
        border.y = row_y;
        border.w = st->cw;
        border.h = rowh;
        border.block = block;
        border.cell = -1;
        border.r = 158;
        border.g = 164;
        border.b = 172;
        border.outline = 1;
        push_rect(L, border);
        for (int c = 1; c < cols; c++) {
            CwRect grid;
            memset(&grid, 0, sizeof(grid));
            grid.kind = 0;
            grid.page = st->page;
            grid.x = st->x0 + (float)c * colw;
            grid.y = row_y;
            grid.w = 1.0f;
            grid.h = rowh;
            grid.block = block;
            grid.cell = -1;
            grid.r = 158;
            grid.g = 164;
            grid.b = 172;
            push_rect(L, grid);
        }
    }
    st->y += 12.0f;
}

static void lay_image_block(Lay *st, int block, const CwBlock *b) {
    CwLayout *L = st->L;
    int nat_w = 0;
    int nat_h = 0;
    int ok = 0;
    char resolved[1024];
    resolved[0] = '\0';
    if (b->src != NULL && b->src[0] != '\0') {
        const char *src = b->src;
        if (src[0] != '/') {
            const char *dp = st->d->path;
            const char *slash = dp != NULL ? strrchr(dp, '/') : NULL;
            if (slash != NULL) {
                size_t dlen = (size_t)(slash - dp);
                if (dlen > sizeof(resolved) - 4) dlen = sizeof(resolved) - 4;
                memcpy(resolved, dp, dlen);
                resolved[dlen] = '/';
                snprintf(resolved + dlen + 1, sizeof(resolved) - dlen - 1, "%s", src);
                if (stbi_info(resolved, &nat_w, &nat_h, NULL) && nat_w > 0 && nat_h > 0) ok = 1;
            }
        }
        if (!ok) {
            if (stbi_info(src, &nat_w, &nat_h, NULL) && nat_w > 0 && nat_h > 0) {
                ok = 1;
                snprintf(resolved, sizeof(resolved), "%s", src);
            } else {
                nat_w = 0;
                nat_h = 0;
                snprintf(resolved, sizeof(resolved), "%s", src);
            }
        }
    }
    float w = b->img_width > 0 ? (float)b->img_width : 420.0f;
    if (w > st->cw) w = st->cw;
    float h = ok ? w * (float)nat_h / (float)nat_w : 120.0f;
    if (h > 520.0f) {
        float k = 520.0f / h;
        h = 520.0f;
        w *= k;
    }
    float x = st->x0;
    if (b->align == CW_ALIGN_CENTER) x = st->x0 + (st->cw - w) * 0.5f;
    else if (b->align == CW_ALIGN_RIGHT) x = st->x0 + st->cw - w;
    if (st->y + h > st->page_bottom) new_page(st);
    CwImageBox ib;
    memset(&ib, 0, sizeof(ib));
    ib.page = st->page;
    ib.x = x;
    ib.y = st->y;
    ib.w = w;
    ib.h = h;
    ib.block = block;
    ib.src = b->src;
    snprintf(ib.path, sizeof(ib.path), "%s", resolved);
    ib.ok = ok;
    ib.nat_w = nat_w;
    ib.nat_h = nat_h;
    push_image(L, ib);
    st->y += h + 12.0f;
}

static void lay_block(Lay *st, int block, const CwBlock *b, int number) {
    if (b->kind == CW_KIND_TABLE) {
        lay_table_block(st, block, b);
        return;
    }
    if (b->kind == CW_KIND_IMAGE) {
        lay_image_block(st, block, b);
        return;
    }
    int size = 16;
    float line_h = 24.0f;
    float space_before = 0.0f;
    float space_after = 10.0f;
    int heading = b->kind == CW_KIND_HEADING;
    if (heading) {
        int lv = b->level;
        if (lv < 1) lv = 1;
        if (lv > 4) lv = 4;
        if (lv == 1) {
            size = 30;
            line_h = 40.0f;
        } else if (lv == 2) {
            size = 24;
            line_h = 34.0f;
        } else if (lv == 3) {
            size = 19;
            line_h = 28.0f;
        } else {
            size = 17;
            line_h = 24.0f;
        }
        space_before = 14.0f;
        space_after = 12.0f;
    }
    int marker = 0;
    float indent = 0.0f;
    float marker_x = 0.0f;
    if (b->kind == CW_KIND_BULLET) {
        marker = 1;
        indent = 28.0f;
        marker_x = st->x0 + 9.0f;
        space_after = 4.0f;
    } else if (b->kind == CW_KIND_NUMBERED) {
        marker = 2;
        indent = 30.0f;
        marker_x = st->x0 + 22.0f;
        space_after = 4.0f;
    }
    if (st->y > (float)CW_MARGIN + 1.0f) st->y += space_before;
    if (heading) {
        if (st->y + line_h + 2 * line_h > st->page_bottom) new_page(st);
        if (st->y < (float)CW_MARGIN) st->y = (float)CW_MARGIN;
    }
    float avail = st->cw - indent;
    wrap_loop(st, block, -1, &b->text, st->x0 + indent, avail, line_h, size, 0, b->align, 0, marker,
              number, marker_x, 1);
    st->y += space_after;
}

void cw_layout_free(CwLayout *L) {
    cw_mem_free(L->lines);
    cw_mem_free(L->spans);
    cw_mem_free(L->rects);
    cw_mem_free(L->images);
    cw_mem_free(L->scratch);
    memset(L, 0, sizeof(*L));
}

int cw_layout_build(const CwDoc *d, CwLayout *L) {
    memset(L, 0, sizeof(*L));
    cw_fonts_init();
    L->doc = d;
    L->page_w = CW_PAGE_W;
    L->page_h = CW_PAGE_H;
    L->page_count = 1;
    Lay st;
    st.d = d;
    st.L = L;
    st.page = 1;
    st.x0 = (float)CW_MARGIN;
    st.cw = (float)(CW_PAGE_W - 2 * CW_MARGIN);
    st.y = (float)CW_MARGIN;
    st.page_bottom = (float)(CW_PAGE_H - CW_MARGIN);
    if (d->nblocks == 0) {
        CwText empty;
        cw_text_init(&empty);
        wrap_loop(&st, 0, -1, &empty, st.x0, st.cw, 24.0f, 16, 0, CW_ALIGN_LEFT, 0, 0, 0, 0, 1);
        cw_text_free(&empty);
    }
    int number = 0;
    for (int bi = 0; bi < d->nblocks; bi++) {
        if (d->blocks[bi].kind == CW_KIND_NUMBERED) number++;
        else number = 0;
        lay_block(&st, bi, &d->blocks[bi], number);
    }
    L->page_count = st.page;
    return L->page_count;
}

/* ---------- caret & hit testing ---------- */

static CPLUS_NULLABLE const CwText *layout_text(const CwLayout *L, int block, int cell) {
    if (L->doc == NULL || block < 0 || block >= L->doc->nblocks) return NULL;
    const CwBlock *b = &L->doc->blocks[block];
    if (cell < 0) {
        if (b->kind == CW_KIND_TABLE) return NULL;
        return &b->text;
    }
    if (b->kind != CW_KIND_TABLE) return NULL;
    if (cell >= b->rows * b->cols) return NULL;
    return &b->cells[cell];
}

int cw_layout_line_at(const CwLayout *L, int block, int cell, int pos) {
    int best = -1;
    int best_exact = 0;
    for (int i = 0; i < L->nlines; i++) {
        const CwLine *ln = &L->lines[i];
        if (ln->block != block || ln->cell != cell) continue;
        if (pos >= ln->pos_start && pos <= ln->pos_end) {
            if (pos < ln->pos_end) return i;
            best = i;
            best_exact = 1;
        }
    }
    if (best >= 0) return best;
    /* fall back: closest line of this block */
    int dist = 0x7fffffff;
    for (int i = 0; i < L->nlines; i++) {
        const CwLine *ln = &L->lines[i];
        if (ln->block != block || ln->cell != cell) continue;
        int d = pos < ln->pos_start ? ln->pos_start - pos : pos - ln->pos_end;
        if (d < dist) {
            dist = d;
            best = i;
        }
    }
    (void)best_exact;
    return best;
}

int cw_layout_caret(const CwLayout *L, CwPos pos, int *page, float *x, float *y, float *h) {
    int li = cw_layout_line_at(L, pos.block, pos.cell, pos.pos);
    if (li >= 0) {
        const CwLine *ln = &L->lines[li];
        const CwText *t = layout_text(L, ln->block, ln->cell);
        int p = pos.pos;
        if (p < ln->pos_start) p = ln->pos_start;
        if (p > ln->pos_end) p = ln->pos_end;
        float cx = ln->content_x;
        if (t != NULL) {
            float w = cw_measure_styled(t, ln->pos_start, p, ln->family, ln->size);
            /* only count up to end-of-line text (trailing spaces excluded) */
            if (t != NULL && ln->pos_end < p) w = ln->w;
            if (p >= ln->pos_end) w = ln->w;
            cx = ln->content_x + w;
        }
        *page = ln->page;
        *x = cx;
        *y = ln->y;
        *h = ln->h;
        return 1;
    }
    for (int i = 0; i < L->nimages; i++) {
        if (L->images[i].block == pos.block) {
            *page = L->images[i].page;
            *x = L->images[i].x;
            *y = L->images[i].y;
            *h = L->images[i].h;
            return 1;
        }
    }
    *page = 1;
    *x = (float)CW_MARGIN;
    *y = (float)CW_MARGIN;
    *h = 24.0f;
    return 0;
}

int cw_layout_hit(const CwLayout *L, int page, float px, float py, CwPos *out, int *out_line) {
    out->block = 0;
    out->cell = -1;
    out->pos = 0;
    if (out_line != NULL) *out_line = -1;
    /* images first */
    for (int i = 0; i < L->nimages; i++) {
        const CwImageBox *ib = &L->images[i];
        if (ib->page == page && px >= ib->x && px <= ib->x + ib->w && py >= ib->y && py <= ib->y + ib->h) {
            out->block = ib->block;
            out->cell = -1;
            out->pos = 0;
            return 1;
        }
    }
    int best = -1;
    int best_dist = 0x7fffffff;
    for (int i = 0; i < L->nlines; i++) {
        const CwLine *ln = &L->lines[i];
        if (ln->page != page) continue;
        if (py >= ln->y && py <= ln->y + ln->h) {
            best = i;
            break;
        }
        int d = py < ln->y ? (int)(ln->y - py) : (int)(py - (ln->y + ln->h));
        if (d < best_dist) {
            best_dist = d;
            best = i;
        }
    }
    if (best < 0) return 0;
    const CwLine *ln = &L->lines[best];
    const CwText *t = layout_text(L, ln->block, ln->cell);
    int pos = ln->pos_start;
    if (t != NULL) {
        if (py < ln->y - 40 && ln->pos_start == ln->pos_end) {
            pos = ln->pos_start;
        } else {
            float rel = px - ln->content_x;
            if (rel <= 0) {
                pos = ln->pos_start;
            } else if (rel >= ln->w) {
                pos = ln->pos_end;
            } else {
                pos = ln->pos_end;
                for (int p = ln->pos_start + 1; p <= ln->pos_end; p++) {
                    float w0 = cw_measure_styled(t, ln->pos_start, p - 1, ln->family, ln->size);
                    float w1 = cw_measure_styled(t, ln->pos_start, p, ln->family, ln->size);
                    if (rel >= w0 && rel < w1) {
                        pos = (rel - w0 < w1 - rel) ? p - 1 : p;
                        break;
                    }
                }
            }
        }
    } else {
        pos = 0;
    }
    out->block = ln->block;
    out->cell = ln->cell;
    out->pos = pos;
    if (out_line != NULL) *out_line = best;
    return 1;
}

int cw_layout_page_of_block(const CwLayout *L, int block) {
    for (int i = 0; i < L->nlines; i++) {
        if (L->lines[i].block == block) return L->lines[i].page;
    }
    for (int i = 0; i < L->nimages; i++) {
        if (L->images[i].block == block) return L->images[i].page;
    }
    return 1;
}
