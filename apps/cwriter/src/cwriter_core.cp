/*
 * cwriter_core.cp — document model, editing operations, undo/redo history,
 * search & replace, statistics and file helpers for cwriter.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include "cwriter.h"

/* ---------- dynamic string buffer ---------- */

typedef struct {
    char *data;
    int len;
    int cap;
} CwBuf;

static int sb_reserve(CwBuf *b, int extra) {
    int need = b->len + extra + 1;
    if (need <= b->cap) return 1;
    int cap = b->cap > 0 ? b->cap : 64;
    while (cap < need) cap *= 2;
    char *p = (char *)cw_mem_alloc((size_t)cap);
    if (p == NULL) return 0;
    if (b->data != NULL) {
        memcpy(p, b->data, (size_t)b->len + 1);
        cw_mem_free(b->data);
    }
    b->data = p;
    b->cap = cap;
    return 1;
}

static void sb_putn(CwBuf *b, const char *s, int n) {
    if (n <= 0) return;
    if (!sb_reserve(b, n)) return;
    memcpy(b->data + b->len, s, (size_t)n);
    b->len += n;
    b->data[b->len] = '\0';
}

static void sb_puts(CwBuf *b, const char *s) {
    if (s == NULL) return;
    sb_putn(b, s, (int)strlen(s));
}

static void sb_putc(CwBuf *b, char c) {
    if (!sb_reserve(b, 1)) return;
    b->data[b->len++] = c;
    b->data[b->len] = '\0';
}

static void sb_putint(CwBuf *b, long long v) {
    char tmp[32];
    int n = snprintf(tmp, sizeof(tmp), "%lld", v);
    if (n > 0) sb_putn(b, tmp, n);
}

static char *sb_take(CwBuf *b) {
    if (b->data == NULL) {
        char *e = (char *)cw_mem_alloc(1);
        if (e != NULL) e[0] = '\0';
        return e;
    }
    char *out = b->data;
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
    return out;
}

static void sb_free(CwBuf *b) {
    cw_mem_free(b->data);
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
}

static CPLUS_NULLABLE char *cw_dup(const char *s) {
    if (s == NULL) return NULL;
    size_t n = strlen(s);
    char *p = (char *)cw_mem_alloc(n + 1);
    if (p == NULL) return NULL;
    memcpy(p, s, n + 1);
    return p;
}

static CPLUS_NULLABLE char *cw_dupn(const char *s, int n) {
    if (n < 0) n = 0;
    char *p = (char *)cw_mem_alloc((size_t)n + 1);
    if (p == NULL) return NULL;
    if (n > 0) memcpy(p, s, (size_t)n);
    p[n] = '\0';
    return p;
}

/* ---------- text ---------- */

void cw_text_init(CwText *t) {
    t->text = NULL;
    t->style = NULL;
    t->len = 0;
    t->cap = 0;
}

void cw_text_free(CwText *t) {
    cw_mem_free(t->text);
    cw_mem_free(t->style);
    t->text = NULL;
    t->style = NULL;
    t->len = 0;
    t->cap = 0;
}

int cw_text_reserve(CwText *t, int need) {
    if (need + 1 <= t->cap) return 1;
    int cap = t->cap > 0 ? t->cap : 32;
    while (cap < need + 1) cap *= 2;
    char *nt = (char *)cw_mem_alloc((size_t)cap);
    unsigned char *ns = (unsigned char *)cw_mem_alloc((size_t)cap);
    if (nt == NULL || ns == NULL) {
        cw_mem_free(nt);
        cw_mem_free(ns);
        return 0;
    }
    if (t->text != NULL) memcpy(nt, t->text, (size_t)t->len + 1);
    if (t->style != NULL) memcpy(ns, t->style, (size_t)t->len + 1);
    cw_mem_free(t->text);
    cw_mem_free(t->style);
    t->text = nt;
    t->style = ns;
    t->cap = cap;
    if (t->len == 0) {
        t->text[0] = '\0';
        t->style[0] = 0;
    } else {
        t->text[t->len] = '\0';
        t->style[t->len] = 0;
    }
    return 1;
}

int cw_text_insert(CwText *t, int pos, const char *s, int n, unsigned char style) {
    if (pos < 0) pos = 0;
    if (pos > t->len) pos = t->len;
    if (n < 0) n = 0;
    if (!cw_text_reserve(t, t->len + n)) return 0;
    if (pos < t->len) {
        memmove(t->text + pos + n, t->text + pos, (size_t)(t->len - pos));
        memmove(t->style + pos + n, t->style + pos, (size_t)(t->len - pos));
    }
    for (int i = 0; i < n; i++) {
        t->text[pos + i] = s[i];
        t->style[pos + i] = style;
    }
    t->len += n;
    t->text[t->len] = '\0';
    t->style[t->len] = 0;
    return 1;
}

void cw_text_delete(CwText *t, int start, int end) {
    if (start < 0) start = 0;
    if (end > t->len) end = t->len;
    if (start >= end) return;
    int rest = t->len - end;
    if (rest > 0) {
        memmove(t->text + start, t->text + end, (size_t)rest);
        memmove(t->style + start, t->style + end, (size_t)rest);
    }
    t->len -= (end - start);
    t->text[t->len] = '\0';
    t->style[t->len] = 0;
}

int cw_text_set_flag(CwText *t, int start, int end, unsigned char flag, int on) {
    if (start < 0) start = 0;
    if (end > t->len) end = t->len;
    if (start >= end) return 0;
    for (int i = start; i < end; i++) {
        if (on) t->style[i] |= flag;
        else t->style[i] &= (unsigned char)((~flag) & 0xFF);
    }
    return 1;
}

int cw_text_span_has_flag(const CwText *t, int start, int end, unsigned char flag) {
    if (start < 0) start = 0;
    if (end > t->len) end = t->len;
    if (start >= end) return 0;
    for (int i = start; i < end; i++) {
        if ((t->style[i] & flag) == 0) return 0;
    }
    return 1;
}

/* ---------- blocks ---------- */

void cw_block_clear(CwBlock *b) {
    cw_text_free(&b->text);
    if (b->cells != NULL) {
        for (int i = 0; i < b->rows * b->cols; i++) cw_text_free(&b->cells[i]);
        cw_mem_free(b->cells);
    }
    cw_mem_free(b->src);
    b->cells = NULL;
    b->cells_cap = 0;
    b->src = NULL;
    b->rows = 0;
    b->cols = 0;
    b->kind = CW_KIND_PARA;
    b->level = 0;
    b->align = CW_ALIGN_LEFT;
    b->img_width = 0;
}

void cw_block_free(CwBlock *b) {
    cw_block_clear(b);
}

void cw_doc_clear(CwDoc *d) {
    if (d->blocks != NULL) {
        for (int i = 0; i < d->nblocks; i++) cw_block_free(&d->blocks[i]);
        cw_mem_free(d->blocks);
    }
    d->blocks = NULL;
    d->nblocks = 0;
    d->cap = 0;
}

void cw_doc_init(CwDoc *d) {
    memset(d, 0, sizeof(*d));
    d->undo = NULL;
    d->redo = NULL;
    CwBlock *b = cw_block_new(d, -1, CW_KIND_PARA);
    if (b != NULL) {
        cw_text_init(&b->text);
    }
}

void cw_doc_free(CwDoc *d) {
    cw_doc_clear(d);
    if (d->undo != NULL) {
        for (int i = 0; i < d->nundo; i++) cw_mem_free(d->undo[i]);
        cw_mem_free(d->undo);
    }
    if (d->redo != NULL) {
        for (int i = 0; i < d->nredo; i++) cw_mem_free(d->redo[i]);
        cw_mem_free(d->redo);
    }
    d->undo = NULL;
    d->redo = NULL;
    d->nundo = 0;
    d->redo = NULL;
    d->redo_cap = 0;
    d->undo_cap = 0;
}

CwBlock *cw_block_new(CwDoc *d, int at, int kind) {
    if (at < 0) at = d->nblocks;
    if (at > d->nblocks) at = d->nblocks;
    if (d->nblocks + 1 > d->cap) {
        int cap = d->cap > 0 ? d->cap : 16;
        while (cap < d->nblocks + 1) cap *= 2;
        CwBlock *nb = (CwBlock *)cw_mem_alloc((size_t)cap * sizeof(CwBlock));
        if (nb == NULL) return NULL;
        if (d->blocks != NULL) {
            memcpy(nb, d->blocks, (size_t)d->nblocks * sizeof(CwBlock));
            cw_mem_free(d->blocks);
        }
        d->blocks = nb;
        d->cap = cap;
    }
    if (at < d->nblocks) {
        memmove(&d->blocks[at + 1], &d->blocks[at], (size_t)(d->nblocks - at) * sizeof(CwBlock));
    }
    CwBlock *b = &d->blocks[at];
    memset(b, 0, sizeof(*b));
    b->kind = kind;
    b->align = CW_ALIGN_LEFT;
    b->level = (kind == CW_KIND_HEADING) ? 1 : 0;
    cw_text_init(&b->text);
    d->nblocks++;
    d->dirty = 1;
    return b;
}

CwText *cw_doc_text(CwDoc *d, int block, int cell) {
    if (block < 0 || block >= d->nblocks) return NULL;
    CwBlock *b = &d->blocks[block];
    if (cell < 0) return &b->text;
    if (b->kind != CW_KIND_TABLE) return &b->text;
    if (cell >= b->rows * b->cols) return NULL;
    return &b->cells[cell];
}

int cw_block_cell_index(const CwBlock *b, int row, int col) {
    if (row < 0 || col < 0 || row >= b->rows || col >= b->cols) return -1;
    return row * b->cols + col;
}

int cw_block_ensure_cells(CwDoc *d, int block, int rows, int cols) {
    if (block < 0 || block >= d->nblocks) return 0;
    if (rows < 1) rows = 1;
    if (cols < 1) cols = 1;
    if (cols > 6) cols = 6;
    if (rows > 200) rows = 200;
    CwBlock *b = &d->blocks[block];
    int total = rows * cols;
    if (total <= b->cells_cap && b->rows == rows && b->cols == cols) return 1;
    CwText *old = b->cells;
    int old_rows = b->rows;
    int old_cols = b->cols;
    CwText *nc = (CwText *)cw_mem_alloc((size_t)total * sizeof(CwText));
    if (nc == NULL) return 0;
    memset(nc, 0, (size_t)total * sizeof(CwText));
    for (int i = 0; i < total; i++) cw_text_init(&nc[i]);
    for (int r = 0; r < rows; r++) {
        for (int c = 0; c < cols; c++) {
            if (r < old_rows && c < old_cols && old != NULL) {
                int oi = r * old_cols + c;
                int ni = r * cols + c;
                nc[ni].text = old[oi].text;
                nc[ni].style = old[oi].style;
                nc[ni].len = old[oi].len;
                nc[ni].cap = old[oi].cap;
                old[oi].text = NULL;
                old[oi].style = NULL;
                old[oi].len = 0;
                old[oi].cap = 0;
            }
        }
    }
    if (old != NULL) {
        for (int i = 0; i < old_rows * old_cols; i++) cw_text_free(&old[i]);
        cw_mem_free(old);
    }
    b->cells = nc;
    b->cells_cap = total;
    b->rows = rows;
    b->cols = cols;
    return 1;
}

int cw_block_set_cell(CwBlock *b, int row, int col, const char *text, unsigned char style) {
    int idx = cw_block_cell_index(b, row, col);
    if (idx < 0) return 0;
    CwText *t = &b->cells[idx];
    cw_text_delete(t, 0, t->len);
    return cw_text_insert(t, 0, text, (int)strlen(text), style);
}

/* ---------- history ---------- */

static int push_snap(char ***arr, int *n, int *cap, const char *snap) {
    if (*n + 1 > *cap) {
        int nc = *cap > 0 ? *cap * 2 : 16;
        char **na = (char **)cw_mem_alloc((size_t)nc * sizeof(char *));
        if (na == NULL) return 0;
        if (*arr != NULL) {
            memcpy(na, *arr, (size_t)(*n) * sizeof(char *));
            cw_mem_free(*arr);
        }
        *arr = na;
        *cap = nc;
    }
    (*arr)[*n] = cw_dup(snap);
    if ((*arr)[*n] == NULL) return 0;
    (*n)++;
    return 1;
}

static void clear_snaps(char **arr, int *n) {
    if (arr == NULL) {
        *n = 0;
        return;
    }
    char **items = *arr;
    if (items != NULL) {
        for (int i = 0; i < *n; i++) {
            char *item = items[i];
            cw_mem_free(item);
        }
    }
    *n = 0;
}

int cw_doc_snapshot(CwDoc *d) {
    char *snap = cw_doc_to_cwd(d);
    if (snap == NULL) return 0;
    if (d->nundo >= CW_MAX_UNDO) {
        cw_mem_free(d->undo[0]);
        memmove(&d->undo[0], &d->undo[1], (size_t)(d->nundo - 1) * sizeof(char *));
        d->nundo--;
    }
    int ok = push_snap(&d->undo, &d->nundo, &d->undo_cap, snap);
    cw_mem_free(snap);
    clear_snaps(&d->redo, &d->nredo);
    return ok;
}

static int restore_snap(CwDoc *d, const char *snap) {
    char err[128];
    err[0] = '\0';
    return cw_doc_from_cwd(d, snap, err, (int)sizeof(err));
}

int cw_doc_undo(CwDoc *d) {
    if (d->nundo <= 0) return 0;
    char *cur = cw_doc_to_cwd(d);
    if (cur == NULL) return 0;
    if (!push_snap(&d->redo, &d->nredo, &d->redo_cap, cur)) {
        cw_mem_free(cur);
        return 0;
    }
    cw_mem_free(cur);
    char *snap = d->undo[d->nundo - 1];
    d->undo[d->nundo - 1] = NULL;
    d->nundo--;
    int ok = restore_snap(d, snap);
    cw_mem_free(snap);
    d->dirty = 1;
    return ok;
}

int cw_doc_redo(CwDoc *d) {
    if (d->nredo <= 0) return 0;
    char *cur = cw_doc_to_cwd(d);
    if (cur == NULL) return 0;
    if (!push_snap(&d->undo, &d->nundo, &d->undo_cap, cur)) {
        cw_mem_free(cur);
        return 0;
    }
    cw_mem_free(cur);
    char *snap = d->redo[d->nredo - 1];
    d->redo[d->nredo - 1] = NULL;
    d->nredo--;
    int ok = restore_snap(d, snap);
    cw_mem_free(snap);
    d->dirty = 1;
    return ok;
}

/* ---------- editing operations ---------- */

int cw_pos_compare(CwPos a, CwPos b) {
    if (a.block != b.block) return a.block < b.block ? -1 : 1;
    if (a.cell != b.cell) return a.cell < b.cell ? -1 : 1;
    if (a.pos != b.pos) return a.pos < b.pos ? -1 : 1;
    return 0;
}

int cw_doc_insert(CwDoc *d, int block, int cell, int pos, const char *s, int n, unsigned char style) {
    CwText *t = cw_doc_text(d, block, cell);
    if (t == NULL) return 0;
    int ok = cw_text_insert(t, pos, s, n, style);
    if (ok) d->dirty = 1;
    return ok;
}

int cw_doc_delete_range(CwDoc *d, int block, int cell, int start, int end) {
    CwText *t = cw_doc_text(d, block, cell);
    if (t == NULL) return 0;
    if (start > end) {
        int tmp = start;
        start = end;
        end = tmp;
    }
    cw_text_delete(t, start, end);
    d->dirty = 1;
    return 1;
}

/* Splits the block at pos; returns the index of the newly created block. */
int cw_doc_enter(CwDoc *d, int block, int cell, int pos) {
    if (block < 0 || block >= d->nblocks) return -1;
    if (cell >= 0) {
        CwText *t = cw_doc_text(d, block, cell);
        if (t == NULL) return -1;
        cw_text_delete(t, pos, t->len);
        d->dirty = 1;
        return block;
    }
    CwBlock *b = &d->blocks[block];
    int kind = CW_KIND_PARA;
    int level = 0;
    int align = b->align;
    if (b->kind == CW_KIND_BULLET || b->kind == CW_KIND_NUMBERED) kind = b->kind;
    if (b->kind == CW_KIND_HEADING) {
        /* Enter in a heading: if the heading text is empty convert to paragraph,
         * else the new block is a paragraph with the heading's alignment. */
        CwBlock *nb = cw_block_new(d, block + 1, CW_KIND_PARA);
        if (nb == NULL) return -1;
        nb->align = align;
        return block + 1;
    }
    CwBlock *nb = cw_block_new(d, block + 1, kind);
    if (nb == NULL) return -1;
    nb->level = level;
    nb->align = align;
    if (kind == CW_KIND_BULLET || kind == CW_KIND_NUMBERED) nb->align = CW_ALIGN_LEFT;
    /* move text after pos into the new block */
    b = &d->blocks[block];
    int rest = b->text.len - pos;
    if (rest > 0) {
        cw_text_insert(&nb->text, 0, b->text.text + pos, rest, 0);
        for (int i = 0; i < rest; i++) nb->text.style[i] = b->text.style[pos + i];
        cw_text_delete(&b->text, pos, b->text.len);
    }
    return block + 1;
}

/* Merges block into the previous block; returns the surviving block index. */
int cw_doc_backspace_block(CwDoc *d, int block) {
    if (block <= 0 || block >= d->nblocks) return block;
    CwBlock *cur = &d->blocks[block];
    if (cur->kind == CW_KIND_TABLE || cur->kind == CW_KIND_IMAGE) return block;
    CwBlock *prev = &d->blocks[block - 1];
    if (prev->kind == CW_KIND_TABLE) {
        /* append into the last cell of the previous table */
        if (prev->rows * prev->cols > 0) {
            CwText *last = &prev->cells[prev->rows * prev->cols - 1];
            cw_text_insert(last, last->len, cur->text.text, cur->text.len, 0);
            for (int i = 0; i < cur->text.len; i++) last->style[last->len - cur->text.len + i] = cur->text.style[i];
        }
        cw_block_free(cur);
        if (block + 1 < d->nblocks) {
            memmove(&d->blocks[block], &d->blocks[block + 1], (size_t)(d->nblocks - block - 1) * sizeof(CwBlock));
        }
        d->nblocks--;
        d->dirty = 1;
        return block - 1;
    }
    if (prev->kind == CW_KIND_IMAGE) {
        cw_block_free(cur);
        if (block + 1 < d->nblocks) {
            memmove(&d->blocks[block], &d->blocks[block + 1], (size_t)(d->nblocks - block - 1) * sizeof(CwBlock));
        }
        d->nblocks--;
        d->dirty = 1;
        return block - 1;
    }
    cw_text_insert(&prev->text, prev->text.len, cur->text.text, cur->text.len, 0);
    for (int i = 0; i < cur->text.len; i++) prev->text.style[prev->text.len - cur->text.len + i] = cur->text.style[i];
    cw_block_free(cur);
    if (block + 1 < d->nblocks) {
        memmove(&d->blocks[block], &d->blocks[block + 1], (size_t)(d->nblocks - block - 1) * sizeof(CwBlock));
    }
    d->nblocks--;
    d->dirty = 1;
    return block - 1;
}

int cw_doc_toggle_style(CwDoc *d, int block, int cell, int start, int end, int flag) {
    CwText *t = cw_doc_text(d, block, cell);
    if (t == NULL) return 0;
    if (start > end) {
        int tmp = start;
        start = end;
        end = tmp;
    }
    if (start >= end) return 0;
    int all_on = cw_text_span_has_flag(t, start, end, (unsigned char)(flag & 0xFF));
    cw_text_set_flag(t, start, end, (unsigned char)(flag & 0xFF), all_on ? 0 : 1);
    d->dirty = 1;
    return 1;
}

int cw_doc_set_align(CwDoc *d, int block, int align) {
    if (block < 0 || block >= d->nblocks) return 0;
    if (align < 0 || align > 2) return 0;
    d->blocks[block].align = align;
    d->dirty = 1;
    return 1;
}

int cw_doc_set_kind(CwDoc *d, int block, int kind, int level) {
    if (block < 0 || block >= d->nblocks) return 0;
    CwBlock *b = &d->blocks[block];
    if (b->kind == CW_KIND_TABLE || b->kind == CW_KIND_IMAGE) return 0;
    if (kind != CW_KIND_PARA && kind != CW_KIND_HEADING && kind != CW_KIND_BULLET && kind != CW_KIND_NUMBERED) return 0;
    b->kind = kind;
    if (kind == CW_KIND_HEADING) {
        if (level < 1) level = 1;
        if (level > 4) level = 4;
        b->level = level;
    } else {
        b->level = 0;
    }
    d->dirty = 1;
    return 1;
}

int cw_doc_insert_table(CwDoc *d, int after, int rows, int cols) {
    if (rows < 1) rows = 1;
    if (cols < 1) cols = 1;
    if (cols > 6) cols = 6;
    if (rows > 100) rows = 100;
    int at = after < 0 ? d->nblocks : after + 1;
    if (at > d->nblocks) at = d->nblocks;
    CwBlock *b = cw_block_new(d, at, CW_KIND_TABLE);
    if (b == NULL) return -1;
    if (!cw_block_ensure_cells(d, at, rows, cols)) return -1;
    b = &d->blocks[at];
    cw_block_set_cell(b, 0, 0, "Header 1", CW_STYLE_BOLD);
    if (cols > 1) cw_block_set_cell(b, 0, 1, "Header 2", CW_STYLE_BOLD);
    return at;
}

int cw_doc_insert_image(CwDoc *d, int after, const char *src, int width) {
    int at = after < 0 ? d->nblocks : after + 1;
    if (at > d->nblocks) at = d->nblocks;
    CwBlock *b = cw_block_new(d, at, CW_KIND_IMAGE);
    if (b == NULL) return -1;
    b->src = cw_dup(src != NULL ? src : "");
    b->img_width = width;
    b->align = CW_ALIGN_CENTER;
    return at;
}

static void clamp_pos(const CwDoc *d, CwPos *p) {
    if (p->block < 0) p->block = 0;
    if (p->block >= d->nblocks) p->block = d->nblocks > 0 ? d->nblocks - 1 : 0;
    if (p->block < 0) {
        p->cell = -1;
        p->pos = 0;
        return;
    }
    const CwBlock *b = &d->blocks[p->block];
    if (b->kind == CW_KIND_TABLE) {
        int n = b->rows * b->cols;
        if (n <= 0) {
            p->cell = -1;
            p->pos = 0;
            return;
        }
        if (p->cell < 0) p->cell = 0;
        if (p->cell >= n) p->cell = n - 1;
        if (p->pos > b->cells[p->cell].len) p->pos = b->cells[p->cell].len;
    } else {
        p->cell = -1;
        if (p->pos > b->text.len) p->pos = b->text.len;
    }
    if (p->pos < 0) p->pos = 0;
}

/* Deletes the selection between a and b (inclusive of a, exclusive of b). */
int cw_doc_delete_selection(CwDoc *d, CwPos a, CwPos b) {
    if (cw_pos_compare(a, b) > 0) {
        CwPos tmp = a;
        a = b;
        b = tmp;
    }
    clamp_pos(d, &a);
    clamp_pos(d, &b);
    if (cw_pos_compare(a, b) == 0) return 0;
    if (a.block == b.block) {
        CwText *t = cw_doc_text(d, a.block, a.cell);
        if (t == NULL) {
            /* selection spans cells in the same table */
            int startc = a.cell < b.cell ? a.cell : b.cell;
            int endc = a.cell < b.cell ? b.cell : a.cell;
            for (int c = startc; c <= endc; c++) {
                CwText *ct = cw_doc_text(d, a.block, c);
                if (ct == NULL) continue;
                int s = (c == startc) ? a.pos : 0;
                int e = (c == endc) ? b.pos : ct->len;
                cw_text_delete(ct, s, e);
            }
            d->dirty = 1;
            return 1;
        }
        cw_text_delete(t, a.pos, b.pos);
        d->dirty = 1;
        return 1;
    }
    /* different blocks */
    CwBlock *bb = &d->blocks[b.block];
    CwText *bt = cw_doc_text(d, b.block, b.cell);
    CwBlock *ab = &d->blocks[a.block];
    CwText *at = cw_doc_text(d, a.block, a.cell);
    if (at != NULL) cw_text_delete(at, a.pos, at->len);
    if (bt != NULL) cw_text_delete(bt, 0, b.pos);
    if (ab->kind == CW_KIND_TABLE && at != NULL) {
        /* clear remaining cells between a and b */
        for (int c = a.cell + 1; c < ab->rows * ab->cols; c++) cw_text_delete(&ab->cells[c], 0, ab->cells[c].len);
        for (int blk = a.block + 1; blk < b.block; blk++) {
            CwBlock *mb = &d->blocks[blk];
            if (mb->kind == CW_KIND_TABLE) {
                for (int c = 0; c < mb->rows * mb->cols; c++) cw_text_delete(&mb->cells[c], 0, mb->cells[c].len);
            } else if (mb->kind != CW_KIND_IMAGE) {
                cw_text_delete(&mb->text, 0, mb->text.len);
            }
        }
        d->dirty = 1;
        return 1;
    }
    /* merge b's content into a */
    if (bb->kind == CW_KIND_TABLE && bt != NULL) {
        for (int c = b.cell + 1; c < bb->rows * bb->cols; c++) cw_text_delete(&bb->cells[c], 0, bb->cells[c].len);
    } else if (bb->kind != CW_KIND_TABLE && bb->kind != CW_KIND_IMAGE) {
        cw_text_insert(at, at->len, bb->text.text, bb->text.len, 0);
        for (int i = 0; i < bb->text.len; i++) at->style[at->len - bb->text.len + i] = bb->text.style[i];
    }
    for (int blk = a.block + 1; blk < b.block; blk++) {
        CwBlock *mb = &d->blocks[blk];
        if (mb->kind == CW_KIND_TABLE) {
            for (int c = 0; c < mb->rows * mb->cols; c++) cw_text_delete(&mb->cells[c], 0, mb->cells[c].len);
        } else if (mb->kind != CW_KIND_IMAGE) {
            cw_text_delete(&mb->text, 0, mb->text.len);
        }
    }
    cw_block_free(bb);
    if (b.block + 1 < d->nblocks) {
        memmove(&d->blocks[b.block], &d->blocks[b.block + 1], (size_t)(d->nblocks - b.block - 1) * sizeof(CwBlock));
    }
    d->nblocks--;
    d->dirty = 1;
    return 1;
}

/* ---------- search & replace ---------- */

static int ci_find(const char *hay, int hlen, const char *needle, int nlen, int from) {
    if (nlen <= 0 || hlen < nlen) return -1;
    for (int i = from; i + nlen <= hlen; i++) {
        int ok = 1;
        for (int k = 0; k < nlen; k++) {
            if (tolower((unsigned char)hay[i + k]) != tolower((unsigned char)needle[k])) {
                ok = 0;
                break;
            }
        }
        if (ok) return i;
    }
    return -1;
}

int cw_doc_find(const CwDoc *d, const char *needle, int from_block, int from_cell, int from_pos,
                CwMatch *out, int max) {
    if (needle == NULL) return 0;
    int nlen = (int)strlen(needle);
    if (nlen <= 0) return 0;
    int count = 0;
    int start_block = from_block < 0 ? 0 : from_block;
    for (int bi = start_block; bi < d->nblocks && count < max; bi++) {
        const CwBlock *b = &d->blocks[bi];
        if (b->kind == CW_KIND_IMAGE) continue;
        int ncells = (b->kind == CW_KIND_TABLE) ? b->rows * b->cols : 1;
        for (int c = 0; c < ncells && count < max; c++) {
            const CwText *t = (b->kind == CW_KIND_TABLE) ? &b->cells[c] : &b->text;
            int cell_sel = (b->kind == CW_KIND_TABLE) ? c : -1;
            int pos = 0;
            if (bi == from_block) {
                if (cell_sel < from_cell) continue;
                if (cell_sel == from_cell) pos = from_pos > 0 ? from_pos : 0;
            }
            while (count < max) {
                int found = ci_find(t->text, t->len, needle, nlen, pos);
                if (found < 0) break;
                out[count].block = bi;
                out[count].cell = cell_sel;
                out[count].pos = found;
                out[count].len = nlen;
                count++;
                pos = found + nlen;
            }
        }
    }
    return count;
}

int cw_doc_replace_all(CwDoc *d, const char *needle, const char *repl, int *count) {
    if (count != NULL) *count = 0;
    if (needle == NULL || repl == NULL) return 0;
    int nlen = (int)strlen(needle);
    int rlen = (int)strlen(repl);
    if (nlen <= 0) return 0;
    int total = 0;
    for (int bi = 0; bi < d->nblocks; bi++) {
        CwBlock *b = &d->blocks[bi];
        if (b->kind == CW_KIND_IMAGE) continue;
        int ncells = (b->kind == CW_KIND_TABLE) ? b->rows * b->cols : 1;
        for (int c = 0; c < ncells; c++) {
            CwText *t = (b->kind == CW_KIND_TABLE) ? &b->cells[c] : &b->text;
            int pos = 0;
            while (pos <= t->len - nlen) {
                int found = ci_find(t->text, t->len, needle, nlen, pos);
                if (found < 0) break;
                unsigned char st = t->style[found];
                cw_text_delete(t, found, found + nlen);
                cw_text_insert(t, found, repl, rlen, st);
                total++;
                pos = found + rlen;
            }
        }
    }
    if (total > 0) d->dirty = 1;
    if (count != NULL) *count = total;
    return total;
}

/* ---------- stats ---------- */

void cw_doc_stats(const CwDoc *d, CwStats *st) {
    memset(st, 0, sizeof(*st));
    st->blocks = d->nblocks;
    for (int bi = 0; bi < d->nblocks; bi++) {
        const CwBlock *b = &d->blocks[bi];
        switch (b->kind) {
            case CW_KIND_HEADING: st->headings++; break;
            case CW_KIND_PARA: st->paragraphs++; break;
            case CW_KIND_BULLET: st->bullets++; break;
            case CW_KIND_NUMBERED: st->numbered++; break;
            case CW_KIND_TABLE: st->tables++; break;
            case CW_KIND_IMAGE: st->images++; break;
        }
        int ncells = (b->kind == CW_KIND_TABLE) ? b->rows * b->cols : 1;
        for (int c = 0; c < ncells; c++) {
            const CwText *t = (b->kind == CW_KIND_TABLE) ? &b->cells[c] : &b->text;
            if (b->kind == CW_KIND_IMAGE) continue;
            st->chars += t->len;
            int in_word = 0;
            for (int i = 0; i < t->len; i++) {
                if (isspace((unsigned char)t->text[i])) {
                    in_word = 0;
                } else if (!in_word) {
                    in_word = 1;
                    st->words++;
                }
            }
        }
    }
}

/* ---------- file helpers ---------- */

CPLUS_NULLABLE char *cw_read_file(const char *path, int *len_out, char *err, int errsz) {
    if (len_out != NULL) *len_out = 0;
    if (err != NULL && errsz > 0) err[0] = '\0';
    if (path == NULL) {
        if (err != NULL) snprintf(err, (size_t)errsz, "no path");
        return NULL;
    }
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        if (err != NULL) snprintf(err, (size_t)errsz, "cannot open %s", path);
        return NULL;
    }
    long sz = -1;
    CPLUS_NULLABLE char *buf = NULL;
    int ok = 0;
    if (fseek(f, 0, SEEK_END) == 0) {
        sz = ftell(f);
        if (sz >= 0 && sz < 512L * 1024L * 1024L && fseek(f, 0, SEEK_SET) == 0) {
            buf = (char *)cw_mem_alloc((size_t)sz + 1);
            if (buf != NULL) {
                size_t got = sz > 0 ? fread(buf, 1, (size_t)sz, f) : 0;
                if (got == (size_t)sz) {
                    buf[sz] = '\0';
                    ok = 1;
                } else {
                    cw_mem_free(buf);
                    buf = NULL;
                    if (err != NULL) snprintf(err, (size_t)errsz, "short read on %s", path);
                }
            }
        }
    }
    fclose(f);
    if (!ok) {
        if (err != NULL && err[0] == '\0') snprintf(err, (size_t)errsz, "cannot read %s", path);
        return NULL;
    }
    if (len_out != NULL) *len_out = (int)sz;
    return buf;
}

int cw_write_file(const char *path, const char *data, int len, char *err, int errsz) {
    FILE *f = fopen(path, "wb");
    if (f == NULL) {
        if (err != NULL) snprintf(err, (size_t)errsz, "cannot write %s", path);
        return 0;
    }
    size_t want = len > 0 ? (size_t)len : 0;
    size_t put = want > 0 ? fwrite(data, 1, want, f) : 0;
    int close_ok = fclose(f) == 0;
    if (put != want || !close_ok) {
        if (err != NULL) snprintf(err, (size_t)errsz, "short write on %s", path);
        return 0;
    }
    return 1;
}

int cw_doc_save_file(CwDoc *d, const char *path, const char *fmt, char *err, int errsz) {
    CPLUS_NULLABLE char *out = NULL;
    if (fmt == NULL || strcmp(fmt, "cwd") == 0) out = cw_doc_to_cwd(d);
    else if (strcmp(fmt, "md") == 0 || strcmp(fmt, "markdown") == 0) out = cw_doc_to_markdown(d);
    else if (strcmp(fmt, "html") == 0 || strcmp(fmt, "htm") == 0) out = cw_doc_to_html(d);
    else if (strcmp(fmt, "rtf") == 0) out = cw_doc_to_rtf(d);
    else if (strcmp(fmt, "txt") == 0 || strcmp(fmt, "text") == 0) out = cw_doc_to_text(d);
    else {
        if (err != NULL) snprintf(err, (size_t)errsz, "unknown output format: %s", fmt);
        return 0;
    }
    if (out == NULL) {
        if (err != NULL) snprintf(err, (size_t)errsz, "out of memory");
        return 0;
    }
    int ok = cw_write_file(path, out, (int)strlen(out), err, errsz);
    cw_mem_free(out);
    if (ok && fmt != NULL && strcmp(fmt, "cwd") == 0) {
        d->dirty = 0;
    }
    return ok;
}
