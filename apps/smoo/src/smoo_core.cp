/*
 * smoo_core.cp — headless core of smoo, a native text editor written in C+.
 *
 *   piece table  -> a document is a list of (start, len, src) pieces pointing
 *                   into the immutable original bytes or the append-only add
 *                   buffer; inserts/deletes never copy the whole document.
 *   undo/redo    -> snapshots of the piece list + add-buffer length, grouped
 *                   into typing bursts, 256 levels deep, stored in an arena.
 *   find/replace -> literal search with wrap-around and match counts.
 *   highlighting -> per-language, line-at-a-time classifier with a state that
 *                   carries block comments / multi-line strings between lines.
 *   workspace    -> directory listing / recursive tree, recents list.
 *
 * The SDL3 window and UI live in smoo_ui.cp (included below).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <ctype.h>
#include <strings.h>
#include <dirent.h>
#include <sys/stat.h>
#include <sys/resource.h>
#include <time.h>
#include <unistd.h>
#include <fcntl.h>
#include "cplus/cplus.h"
#include "smoo_core.h"

/* ------------------------------------------------------------------ arena */

static size_t smoo_align8(size_t n) {
    return (n + 7u) & ~(size_t)7u;
}

static CPLUS_NULLABLE void *smoo_arena_alloc(SmooArena *a, size_t n) {
    if (n == 0) n = 1;
    size_t need = smoo_align8(n);
    if (need < n || need > 0x40000000u) return NULL;
    if (a->tail == NULL || (uint64_t)a->tail->used + (uint64_t)need > (uint64_t)a->tail->cap) {
        uint32_t cap = SMOO_PAGE_BYTES;
        if (need > (size_t)cap) cap = (uint32_t)need;
        CPLUS_NULLABLE SmooPage *p = (CPLUS_NULLABLE SmooPage *)malloc(sizeof(SmooPage));
        if (p == NULL) return NULL;
        p->data = (CPLUS_NULLABLE unsigned char *)malloc((size_t)cap);
        if (p->data == NULL) {
            free(p);
            return NULL;
        }
        p->next = NULL;
        p->used = 0;
        p->cap = cap;
        if (a->tail != NULL) a->tail->next = p;
        else a->head = p;
        a->tail = p;
        a->pages++;
        a->bytes += (uint64_t)cap;
    }
    CPLUS_NULLABLE unsigned char *ptr = a->tail->data + a->tail->used;
    a->tail->used += (uint32_t)need;
    memset(ptr, 0, need);
    return ptr;
}

static void smoo_arena_free(SmooArena *a) {
    CPLUS_NULLABLE SmooPage *p = a->head;
    while (p != NULL) {
        CPLUS_NULLABLE SmooPage *next = p->next;
        free(p->data);
        free(p);
        p = next;
    }
    a->head = NULL;
    a->tail = NULL;
    a->pages = 0;
    a->bytes = 0;
}

/* --------------------------------------------------------------- document */

static int smoo_pieces_reserve(SmooDoc *d, uint32_t need) {
    if (need <= d->pieces_cap) return 1;
    uint32_t cap = d->pieces_cap == 0 ? 64u : d->pieces_cap;
    while (cap < need) cap *= 2u;
    CPLUS_NULLABLE SmooPiece *np = (CPLUS_NULLABLE SmooPiece *)realloc((void *)d->pieces, (size_t)cap * sizeof(SmooPiece));
    if (np == NULL) return 0;
    d->pieces = np;
    d->pieces_cap = cap;
    return 1;
}

CPLUS_NULLABLE SmooDoc *smoo_doc_new(void) {
    CPLUS_NULLABLE SmooDoc *d = (CPLUS_NULLABLE SmooDoc *)calloc(1, sizeof(SmooDoc));
    if (d == NULL) return NULL;
    d->line_cap = 64;
    d->line_starts = (CPLUS_NULLABLE uint32_t *)calloc((size_t)d->line_cap, sizeof(uint32_t));
    if (d->line_starts == NULL || !smoo_pieces_reserve(d, 64)) {
        smoo_doc_free(d);
        return NULL;
    }
    d->nlines = 1;
    d->lines_valid = 1;
    return d;
}

void smoo_doc_free(CPLUS_NULLABLE SmooDoc *d) {
    if (d == NULL) return;
    free((void *)d->undo);
    free((void *)d->redo);
    free((void *)d->pieces);
    free((void *)d->chunks);
    free((void *)d->line_starts);
    free((void *)d->name_hint);
    smoo_arena_free(&d->arena);
    free(d);
}

static void smoo_addbuf_reset(SmooDoc *d) {
    for (uint32_t i = 0; i < d->nchunks; i++) free((void *)d->chunks[i].data);
    d->nchunks = 0;
    d->add_len = 0;
}

static uint32_t smoo_add_append(SmooDoc *d, const char *text, uint32_t len) {
    if (len == 0) return d->add_len;
    if ((uint64_t)d->add_len + (uint64_t)len > (uint64_t)0xFFFFFF00u) return UINT32_MAX;
    uint32_t start = d->add_len;
    uint32_t done = 0;
    while (done < len) {
        uint32_t ci = d->add_len / SMOO_ADD_CHUNK;
        uint32_t off = d->add_len % SMOO_ADD_CHUNK;
        if (ci >= d->chunks_cap) {
            uint32_t cap = d->chunks_cap == 0 ? 8u : d->chunks_cap * 2u;
            while (cap <= ci) cap *= 2u;
            CPLUS_NULLABLE SmooChunk *nc = (CPLUS_NULLABLE SmooChunk *)realloc((void *)d->chunks, (size_t)cap * sizeof(SmooChunk));
            if (nc == NULL) return UINT32_MAX;
            d->chunks = nc;
            d->chunks_cap = cap;
        }
        if (ci >= d->nchunks) {
            d->chunks[ci].data = (CPLUS_NULLABLE unsigned char *)malloc(SMOO_ADD_CHUNK);
            if (d->chunks[ci].data == NULL) return UINT32_MAX;
            d->nchunks = ci + 1;
        }
        uint32_t room = SMOO_ADD_CHUNK - off;
        uint32_t take = len - done;
        if (take > room) take = room;
        if (d->chunks[ci].data == NULL) return UINT32_MAX;
        memcpy(d->chunks[ci].data + off, text + done, (size_t)take);
        d->add_len += take;
        done += take;
    }
    return start;
}

static uint8_t smoo_byte_at(const SmooDoc *d, const SmooPiece *pc, uint32_t off) {
    if (pc->src == SMOO_SRC_ORIG) {
        if (d->orig == NULL || pc->start + off >= d->orig_len) return 0;
        return d->orig[pc->start + off];
    }
    uint32_t g = pc->start + off;
    uint32_t ci = g / SMOO_ADD_CHUNK;
    uint32_t co = g % SMOO_ADD_CHUNK;
    if (ci >= d->nchunks) return 0;
    if (d->chunks[ci].data == NULL) return 0;
    return d->chunks[ci].data[co];
}

static uint32_t smoo_piece_len(const SmooDoc *d, uint32_t idx) {
    uint32_t acc = 0;
    for (uint32_t i = 0; i < idx && i < d->npieces; i++) acc += d->pieces[i].len;
    return acc;
}

uint32_t smoo_char_at(const SmooDoc *d, uint32_t pos) {
    if (pos >= d->total_len) return 0;
    uint32_t acc = 0;
    for (uint32_t i = 0; i < d->npieces; i++) {
        uint32_t plen = d->pieces[i].len;
        if (pos < acc + plen) return (uint32_t)smoo_byte_at(d, &d->pieces[i], pos - acc);
        acc += plen;
    }
    return 0;
}

uint32_t smoo_copy_range(const SmooDoc *d, uint32_t pos, uint32_t len, CPLUS_NULLABLE char *out, uint32_t cap) {
    if (out == NULL || cap == 0) return 0;
    out[0] = '\0';
    if (len > cap - 1) len = cap - 1;
    if (pos >= d->total_len) return 0;
    if (pos + len > d->total_len) len = d->total_len - pos;
    uint32_t acc = 0;
    uint32_t w = 0;
    for (uint32_t i = 0; i < d->npieces && w < len; i++) {
        const SmooPiece *pc = &d->pieces[i];
        uint32_t plen = pc->len;
        if (pos >= acc + plen) {
            acc += plen;
            continue;
        }
        uint32_t off = pos - acc;
        uint32_t take = plen - off;
        if (take > len - w) take = len - w;
        if (pc->src == SMOO_SRC_ORIG) {
            if (d->orig != NULL && pc->start + off + take <= d->orig_len) {
                memcpy(out + w, d->orig + pc->start + off, (size_t)take);
            }
        } else {
            uint32_t g = pc->start + off;
            uint32_t done = 0;
            while (done < take) {
                uint32_t ci = g / SMOO_ADD_CHUNK;
                uint32_t co = g % SMOO_ADD_CHUNK;
                uint32_t room = SMOO_ADD_CHUNK - co;
                uint32_t n = take - done;
                if (n > room) n = room;
                if (ci < d->nchunks && d->chunks[ci].data != NULL) memcpy(out + w + done, d->chunks[ci].data + co, (size_t)n);
                done += n;
                g += n;
            }
        }
        w += take;
        pos += take;
        acc += plen;
    }
    out[w] = '\0';
    return w;
}

uint32_t smoo_to_string(const SmooDoc *d, char *out, uint32_t cap) {
    return smoo_copy_range(d, 0, d->total_len, out, cap);
}

/* ---------------------------------------------------------------- snapshot */

static int smoo_snapshot_take(SmooDoc *d, SmooSnapshot *s) {
    s->npieces = d->npieces;
    s->add_len = d->add_len;
    s->total_len = d->total_len;
    s->pieces = NULL;
    if (d->npieces > 0) {
        CPLUS_NULLABLE SmooPiece *copy = (CPLUS_NULLABLE SmooPiece *)smoo_arena_alloc(&d->arena, (size_t)d->npieces * sizeof(SmooPiece));
        if (copy == NULL) return 0;
        memcpy(copy, (const void *)d->pieces, (size_t)d->npieces * sizeof(SmooPiece));
        s->pieces = copy;
    }
    return 1;
}

static void smoo_snapshot_restore(SmooDoc *d, const SmooSnapshot *s) {
    if (!smoo_pieces_reserve(d, s->npieces > 0 ? s->npieces : 1)) return;
    if (s->npieces > 0 && s->pieces != NULL) memcpy((void *)d->pieces, (const void *)s->pieces, (size_t)s->npieces * sizeof(SmooPiece));
    d->npieces = s->npieces;
    d->add_len = s->add_len;
    d->total_len = s->total_len;
    d->lines_valid = 0;
    d->version++;
}

static int smoo_stack_push(SmooDoc *d, CPLUS_NULLABLE SmooSnapshot *CPLUS_NULLABLE *stack, int *count, int *cap) {
    SmooSnapshot snap;
    if (!smoo_snapshot_take(d, &snap)) return 0;
    if (*count >= *cap) {
        int ncap = *cap == 0 ? 32 : *cap * 2;
        CPLUS_NULLABLE SmooSnapshot *cur = *stack;
        CPLUS_NULLABLE SmooSnapshot *ns = (CPLUS_NULLABLE SmooSnapshot *)malloc((size_t)ncap * sizeof(SmooSnapshot));
        if (ns == NULL) return 0;
        for (int k = 0; k < *count; k++) ns[k] = cur[k];
        free((void *)cur);
        *stack = ns;
        *cap = ncap;
    }
    (*stack)[*count] = snap;
    (*count)++;
    return 1;
}

static void smoo_stack_drop_oldest(CPLUS_NULLABLE SmooSnapshot *stack, int *count) {
    if (*count <= 0) return;
    for (int i = 1; i < *count; i++) stack[i - 1] = stack[i];
    (*count)--;
}

static void smoo_before_edit(SmooDoc *d) {
    if (d->group_open && d->group_pushed) return;
    if (smoo_stack_push(d, &d->undo, &d->undo_count, &d->undo_cap)) {
        while (d->undo_count > SMOO_UNDO_DEPTH) smoo_stack_drop_oldest(d->undo, &d->undo_count);
        if (d->group_open) d->group_pushed = 1;
    }
    d->redo_count = 0;
}

void smoo_undo_begin(SmooDoc *d) {
    d->group_open = 1;
    d->group_pushed = 0;
}

void smoo_undo_end(SmooDoc *d) {
    d->group_open = 0;
    d->group_pushed = 0;
}

int smoo_can_undo(const SmooDoc *d) {
    return d->undo_count > 0;
}

int smoo_can_redo(const SmooDoc *d) {
    return d->redo_count > 0;
}

int smoo_undo(CPLUS_NULLABLE SmooDoc *d) {
    if (d == NULL || d->undo_count == 0) return 0;
    if (!smoo_stack_push(d, &d->redo, &d->redo_count, &d->redo_cap)) return 0;
    d->undo_count--;
    smoo_snapshot_restore(d, &d->undo[d->undo_count]);
    d->group_open = 0;
    d->group_pushed = 0;
    return 1;
}

int smoo_redo(CPLUS_NULLABLE SmooDoc *d) {
    if (d == NULL || d->redo_count == 0) return 0;
    if (!smoo_stack_push(d, &d->undo, &d->undo_count, &d->undo_cap)) return 0;
    d->redo_count--;
    smoo_snapshot_restore(d, &d->redo[d->redo_count]);
    d->group_open = 0;
    d->group_pushed = 0;
    return 1;
}

/* ------------------------------------------------------------ line index */

static int smoo_lines_reserve(SmooDoc *d, uint32_t need) {
    if (need <= d->line_cap) return 1;
    uint32_t cap = d->line_cap;
    while (cap < need) cap *= 2u;
    CPLUS_NULLABLE uint32_t *nl = (CPLUS_NULLABLE uint32_t *)realloc((void *)d->line_starts, (size_t)cap * sizeof(uint32_t));
    if (nl == NULL) return 0;
    d->line_starts = nl;
    d->line_cap = cap;
    return 1;
}

static uint32_t smoo_line_li(SmooDoc *d, uint32_t pos) {
    uint32_t lo = 0;
    uint32_t hi = d->nlines;
    while (lo + 1 < hi) {
        uint32_t mid = (lo + hi) / 2;
        if (d->line_starts[mid] <= pos) lo = mid;
        else hi = mid;
    }
    return lo;
}

static uint32_t smoo_read_piece(const SmooDoc *d, const SmooPiece *pc, uint32_t off, uint32_t n, char *scratch) {
    if (pc->src == SMOO_SRC_ORIG) {
        if (d->orig == NULL || pc->start + off + n > d->orig_len) return 0;
        memcpy(scratch, d->orig + pc->start + off, (size_t)n);
        return n;
    }
    uint32_t g = pc->start + off;
    uint32_t done = 0;
    while (done < n) {
        uint32_t ci = g / SMOO_ADD_CHUNK;
        uint32_t co = g % SMOO_ADD_CHUNK;
        uint32_t room = SMOO_ADD_CHUNK - co;
        uint32_t take = n - done;
        if (take > room) take = room;
        if (ci >= d->nchunks || d->chunks[ci].data == NULL) return done;
        memcpy(scratch + done, d->chunks[ci].data + co, (size_t)take);
        done += take;
        g += take;
    }
    return done;
}

void smoo_ensure_lines(SmooDoc *d) {
    if (d->lines_valid) return;
    uint32_t count = 1;
    CPLUS_NULLABLE char *scratch = (CPLUS_NULLABLE char *)malloc(SMOO_ADD_CHUNK + 8);
    if (scratch == NULL) return;
    uint32_t acc = 0;
    for (uint32_t i = 0; i < d->npieces; i++) {
        const SmooPiece *pc = &d->pieces[i];
        uint32_t off = 0;
        while (off < pc->len) {
            uint32_t remain = pc->len - off;
            uint32_t n = remain < SMOO_ADD_CHUNK ? remain : SMOO_ADD_CHUNK;
            uint32_t got = smoo_read_piece(d, pc, off, n, scratch);
            for (uint32_t k = 0; k < got; k++) {
                if (scratch[k] == '\n') {
                    if (!smoo_lines_reserve(d, count + 1)) {
                        free(scratch);
                        return;
                    }
                    d->line_starts[count] = acc + k + 1;
                    count++;
                }
            }
            off += got > 0 ? got : n;
        }
        acc += pc->len;
    }
    if (!smoo_lines_reserve(d, count)) {
        free(scratch);
        return;
    }
    d->nlines = count;
    d->lines_valid = 1;
    free(scratch);
}

uint32_t smoo_line_count(SmooDoc *d) {
    smoo_ensure_lines(d);
    return d->nlines;
}

uint32_t smoo_line_of(SmooDoc *d, uint32_t pos) {
    smoo_ensure_lines(d);
    if (pos > d->total_len) pos = d->total_len;
    return smoo_line_li(d, pos);
}

uint32_t smoo_line_start(SmooDoc *d, uint32_t line) {
    smoo_ensure_lines(d);
    if (line >= d->nlines) return d->total_len;
    return d->line_starts[line];
}

uint32_t smoo_line_end(SmooDoc *d, uint32_t line) {
    smoo_ensure_lines(d);
    if (line + 1 >= d->nlines) return d->total_len;
    uint32_t e = d->line_starts[line + 1];
    return e > 0 ? e - 1 : 0;
}

uint32_t smoo_pos_of_line_col(SmooDoc *d, uint32_t line, uint32_t col) {
    uint32_t s = smoo_line_start(d, line);
    uint32_t e = smoo_line_end(d, line);
    if (line >= smoo_line_count(d)) return d->total_len;
    return s + col <= e ? s + col : e;
}

void smoo_stats_bytes(CPLUS_NULLABLE const char *text, size_t len, CPLUS_NULLABLE int *lines, CPLUS_NULLABLE int *words, CPLUS_NULLABLE int *chars) {
    const char *p = text;
    int l = 0;
    int w = 0;
    int in_word = 0;
    if (p != NULL) {
        for (size_t i = 0; i < len; i++) {
            unsigned char c = (unsigned char)p[i];
            if (c == '\n') l++;
            int space = (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v');
            if (!space && !in_word) w++;
            in_word = !space;
        }
        if (len > 0 && p[len - 1] != '\n') l++;
    }
    if (lines != NULL) *lines = l;
    if (words != NULL) *words = w;
    if (chars != NULL) *chars = (int)len;
}

void smoo_doc_stats(SmooDoc *d, CPLUS_NULLABLE int *lines, CPLUS_NULLABLE int *words, CPLUS_NULLABLE int *chars) {
    uint32_t n = d->total_len;
    CPLUS_NULLABLE char *buf = (CPLUS_NULLABLE char *)malloc((size_t)n + 1);
    if (buf == NULL) return;
    smoo_to_string(d, buf, n + 1);
    smoo_stats_bytes(buf, (size_t)n, lines, words, chars);
    free(buf);
}

/* ---------------------------------------------------------------- editing */

static void smoo_lines_inserted(SmooDoc *d, uint32_t pos, const char *text, uint32_t len) {
    if (!d->lines_valid) return;
    int nl = 0;
    for (uint32_t i = 0; i < len; i++) if (text[i] == '\n') nl++;
    if (nl == 0) {
        uint32_t li = smoo_line_li(d, pos);
        for (uint32_t j = li + 1; j < d->nlines; j++) d->line_starts[j] += len;
    } else {
        d->lines_valid = 0;
    }
}

static void smoo_lines_deleted(SmooDoc *d, uint32_t pos, uint32_t len) {
    if (!d->lines_valid) return;
    int nl = 0;
    for (uint32_t i = 0; i < len; i++) if (smoo_char_at(d, pos + i) == '\n') nl++;
    if (nl == 0) {
        uint32_t li = smoo_line_li(d, pos);
        for (uint32_t j = li + 1; j < d->nlines; j++) {
            d->line_starts[j] = d->line_starts[j] >= len ? d->line_starts[j] - len : 0;
        }
    } else {
        d->lines_valid = 0;
    }
}

static void smoo_merge_pieces(SmooDoc *d) {
    if (d->npieces < 2) return;
    uint32_t w = 0;
    for (uint32_t r = 0; r < d->npieces; r++) {
        SmooPiece cur = d->pieces[r];
        if (cur.len == 0) continue;
        if (w > 0) {
            SmooPiece prev = d->pieces[w - 1];
            if (prev.src == cur.src && prev.start + prev.len == cur.start) {
                d->pieces[w - 1].len = prev.len + cur.len;
                continue;
            }
        }
        d->pieces[w] = cur;
        w += 1;
    }
    d->npieces = w;
}

/* index of the piece that starts at `pos` (may equal npieces) */
static int smoo_split_at(SmooDoc *d, uint32_t pos) {
    if (pos >= d->total_len) return (int)d->npieces;
    uint32_t acc = 0;
    for (uint32_t i = 0; i < d->npieces; i++) {
        uint32_t plen = d->pieces[i].len;
        if (pos < acc + plen) {
            uint32_t off = pos - acc;
            if (off == 0) return (int)i;
            if (!smoo_pieces_reserve(d, d->npieces + 1)) return -1;
            SmooPiece a = d->pieces[i];
            SmooPiece first = a;
            first.len = off;
            SmooPiece second = a;
            second.start = a.start + off;
            second.len = a.len - off;
            d->pieces[i] = first;
            for (uint32_t k = d->npieces; k > i + 1; k--) d->pieces[k] = d->pieces[k - 1];
            d->pieces[i + 1] = second;
            d->npieces++;
            return (int)(i + 1);
        }
        acc += plen;
    }
    return (int)d->npieces;
}

static int smoo_do_insert(SmooDoc *d, uint32_t pos, const char *text, uint32_t len) {
    if (pos > d->total_len) pos = d->total_len;
    uint32_t add_start = smoo_add_append(d, text, len);
    if (add_start == UINT32_MAX) return 0;
    int idx = smoo_split_at(d, pos);
    if (idx < 0) {
        d->add_len = add_start;
        return 0;
    }
    if (!smoo_pieces_reserve(d, d->npieces + 1)) {
        d->add_len = add_start;
        return 0;
    }
    SmooPiece piece;
    piece.start = add_start;
    piece.len = len;
    piece.src = SMOO_SRC_ADD;
    for (uint32_t i = d->npieces; i > (uint32_t)idx; i--) d->pieces[i] = d->pieces[i - 1];
    d->pieces[idx] = piece;
    d->npieces++;
    d->total_len += len;
    smoo_merge_pieces(d);
    smoo_lines_inserted(d, pos, text, len);
    d->version++;
    return 1;
}

static int smoo_do_delete(SmooDoc *d, uint32_t pos, uint32_t len) {
    if (pos > d->total_len) return 0;
    if (len > d->total_len - pos) len = d->total_len - pos;
    if (len == 0) return 1;
    smoo_lines_deleted(d, pos, len);
    int i1 = smoo_split_at(d, pos);
    if (i1 < 0) return 0;
    int i2 = smoo_split_at(d, pos + len);
    if (i2 < 0) return 0;
    uint32_t a = (uint32_t)i1;
    uint32_t b = (uint32_t)i2;
    uint32_t removed = b - a;
    if (removed > 0) {
        for (uint32_t i = b; i < d->npieces; i++) d->pieces[i - removed] = d->pieces[i];
        d->npieces -= removed;
    }
    d->total_len -= len;
    smoo_merge_pieces(d);
    d->version++;
    return 1;
}

int smoo_insert(CPLUS_NULLABLE SmooDoc *d, uint32_t pos, CPLUS_NULLABLE const char *text, uint32_t len) {
    if (d == NULL || text == NULL) return 0;
    if (len == 0) return 1;
    smoo_before_edit(d);
    return smoo_do_insert(d, pos, text, len);
}

int smoo_delete(CPLUS_NULLABLE SmooDoc *d, uint32_t pos, uint32_t len) {
    if (d == NULL) return 0;
    if (len == 0) return 1;
    smoo_before_edit(d);
    return smoo_do_delete(d, pos, len);
}

int smoo_replace_at(SmooDoc *d, uint32_t pos, uint32_t old_len, CPLUS_NULLABLE const char *text, uint32_t new_len) {
    if (d == NULL) return 0;
    smoo_before_edit(d);
    if (old_len > 0 && !smoo_do_delete(d, pos, old_len)) return 0;
    if (new_len > 0 && text != NULL && !smoo_do_insert(d, pos, text, new_len)) return 0;
    return 1;
}

/* ------------------------------------------------------------- file I/O */

int smoo_doc_detect_eol(const char *buf, uint32_t len) {
    for (uint32_t i = 0; i + 1 < len; i++) {
        if (buf[i] == '\r' && buf[i + 1] == '\n') return SMOO_EOL_CRLF;
    }
    return SMOO_EOL_LF;
}

int smoo_doc_set_eol(SmooDoc *d, int eol) {
    d->eol = eol == SMOO_EOL_CRLF ? SMOO_EOL_CRLF : SMOO_EOL_LF;
    return d->eol;
}

static CPLUS_NULLABLE char *smoo_read_file(const char *path, CPLUS_NULLABLE size_t *out_len) {
    FILE *f = fopen(path, "rb");
    if (f == NULL) return NULL;
    CPLUS_NULLABLE char *buf = NULL;
    size_t got = 0;
    if (fseek(f, 0, SEEK_END) == 0) {
        long sz = ftell(f);
        if (sz >= 0) {
            rewind(f);
            buf = (CPLUS_NULLABLE char *)malloc((size_t)sz + 1);
            if (buf != NULL) {
                got = fread(buf, 1, (size_t)sz, f);
                buf[got] = '\0';
            }
        }
    }
    fclose(f);
    if (buf == NULL) return NULL;
    if (out_len != NULL) *out_len = got;
    return buf;
}

int smoo_doc_set_text(CPLUS_NULLABLE SmooDoc *d, CPLUS_NULLABLE const char *text, uint32_t len) {
    if (d == NULL) return 0;
    d->undo_count = 0;
    d->redo_count = 0;
    d->group_open = 0;
    d->group_pushed = 0;
    smoo_addbuf_reset(d);
    d->orig = NULL;
    d->orig_len = 0;
    d->npieces = 0;
    d->total_len = 0;
    d->lines_valid = 0;
    if (text == NULL || len == 0) {
        d->nlines = 1;
        if (d->line_starts != NULL) d->line_starts[0] = 0;
        d->lines_valid = 1;
        d->version++;
        return 1;
    }
    /* normalise CRLF to LF for editing; the original style is remembered */
    int crlf = smoo_doc_detect_eol(text, len);
    d->eol = crlf;
    uint32_t cr = 0;
    if (crlf == SMOO_EOL_CRLF) {
        for (uint32_t i = 0; i + 1 < len; i++) {
            if (text[i] == '\r' && text[i + 1] == '\n') cr++;
        }
    }
    uint32_t out_len = len - cr;
    CPLUS_NULLABLE unsigned char *orig = (CPLUS_NULLABLE unsigned char *)smoo_arena_alloc(&d->arena, out_len > 0 ? out_len : 1);
    if (orig == NULL) return 0;
    uint32_t w = 0;
    for (uint32_t i = 0; i < len; i++) {
        if (crlf == SMOO_EOL_CRLF && text[i] == '\r' && i + 1 < len && text[i + 1] == '\n') continue;
        orig[w++] = (unsigned char)text[i];
    }
    d->orig = orig;
    d->orig_len = w;
    SmooPiece p;
    p.start = 0;
    p.len = w;
    p.src = SMOO_SRC_ORIG;
    d->pieces[0] = p;
    d->npieces = 1;
    d->total_len = w;
    d->lines_valid = 0;
    d->version++;
    return 1;
}

int smoo_doc_load_file(SmooDoc *d, const char *path) {
    size_t got = 0;
    CPLUS_NULLABLE char *buf = smoo_read_file(path, &got);
    if (buf == NULL) return 0;
    if (got > 0xFFFFFF00u) {
        free(buf);
        return 0;
    }
    int ok = smoo_doc_set_text(d, buf, (uint32_t)got);
    free(buf);
    return ok;
}

CPLUS_NULLABLE SmooDoc *smoo_doc_from_file(const char *path) {
    CPLUS_NULLABLE SmooDoc *d = smoo_doc_new();
    if (d == NULL) return NULL;
    if (!smoo_doc_load_file(d, path)) {
        smoo_doc_free(d);
        return NULL;
    }
    return d;
}

static ssize_t smoo_read_raw(const char *path, char *out, size_t cap) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    ssize_t got = 0;
    while ((size_t)got < cap) {
        ssize_t r = read(fd, out + got, cap - (size_t)got);
        if (r <= 0) break;
        got += r;
    }
    close(fd);
    return got;
}

static int smoo_fd_write_all(int fd, const char *p, size_t n) {
    size_t done = 0;
    while (done < n) {
        ssize_t w = write(fd, p + done, n - done);
        if (w <= 0) return 0;
        done += (size_t)w;
    }
    return 1;
}

static int smoo_write_small_file(const char *path, const char *text) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return 0;
    int ok = smoo_fd_write_all(fd, text, strlen(text));
    if (close(fd) != 0) ok = 0;
    return ok;
}

int smoo_doc_save_file(const SmooDoc *d, const char *path) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return 0;
    int crlf = d->eol == SMOO_EOL_CRLF;
    CPLUS_NULLABLE char *buf = (CPLUS_NULLABLE char *)malloc(SMOO_ADD_CHUNK * 2 + 8);
    if (buf == NULL) {
        close(fd);
        return 0;
    }
    int ok = 1;
    uint32_t pos = 0;
    while (ok && pos < d->total_len) {
        uint32_t n = d->total_len - pos;
        if (n > SMOO_ADD_CHUNK) n = SMOO_ADD_CHUNK;
        smoo_copy_range(d, pos, n, buf, n + 1);
        if (crlf) {
            uint32_t nl = 0;
            for (uint32_t i = 0; i < n; i++) if (buf[i] == '\n') nl++;
            uint32_t out = n + nl;
            uint32_t w = out;
            for (uint32_t i = n; i > 0; i--) {
                char ch = buf[i - 1];
                if (ch == '\n') {
                    buf[--w] = '\n';
                    buf[--w] = '\r';
                } else {
                    buf[--w] = ch;
                }
            }
            if (!smoo_fd_write_all(fd, buf, out)) ok = 0;
        } else {
            if (!smoo_fd_write_all(fd, buf, n)) ok = 0;
        }
        pos += n;
    }
    free(buf);
    if (close(fd) != 0) ok = 0;
    return ok;
}

/* ----------------------------------------------------------- find/replace */

static CPLUS_NULLABLE char *smoo_doc_buffer(const SmooDoc *d, CPLUS_NULLABLE uint32_t *out_len) {
    uint32_t n = d->total_len;
    CPLUS_NULLABLE char *buf = (CPLUS_NULLABLE char *)malloc((size_t)n + 1);
    if (buf == NULL) return NULL;
    smoo_to_string(d, buf, n + 1);
    if (out_len != NULL) *out_len = n;
    return buf;
}

static CPLUS_NULLABLE char *smoo_lower_dup(const char *s, uint32_t n) {
    CPLUS_NULLABLE char *out = (CPLUS_NULLABLE char *)malloc((size_t)n + 1);
    if (out == NULL) return NULL;
    for (uint32_t i = 0; i < n; i++) {
        char c = s[i];
        out[i] = (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
    }
    out[n] = '\0';
    return out;
}

static CPLUS_NULLABLE const char *smoo_search_next(const char *p, const char *end, const char *needle, size_t ql) {
    if (ql == 0) return NULL;
    while (p + ql <= end) {
        const char *f = (const char *)memchr(p, needle[0], (size_t)(end - p));
        if (f == NULL) return NULL;
        if (f + ql > end) return NULL;
        if (memcmp(f, needle, ql) == 0) return f;
        p = f + 1;
    }
    return NULL;
}

/* case-folding scratch for a search query (returns malloc'd copy) */
static CPLUS_NULLABLE char *smoo_lower_query(const char *q, size_t ql) {
    return smoo_lower_dup(q, (uint32_t)ql);
}

int smoo_find_from(const SmooDoc *d, const char *q, uint32_t from, int backward, int wrap, int ignore_case, CPLUS_NULLABLE SmooMatch *out) {
    size_t ql = strlen(q);
    if (ql == 0) return 0;
    uint32_t n = 0;
    CPLUS_NULLABLE char *buf = smoo_doc_buffer(d, &n);
    if (buf == NULL) return 0;
    if (ql > (size_t)n) {
        free(buf);
        return 0;
    }
    int total = 0;
    uint32_t first = 0;
    uint32_t last = 0;
    int have_first = 0;
    int have_pick = 0;
    uint32_t pick = 0;
    int pick_index = 0;
    CPLUS_NULLABLE char *hay = buf;
    CPLUS_NULLABLE char *qn = NULL;
    const char *needle = q;
    if (ignore_case) {
        hay = smoo_lower_dup(buf, n);
        qn = smoo_lower_query(q, ql);
        if (hay != NULL && qn != NULL) needle = qn;
        else {
            free(hay);
            hay = buf;
        }
    }
    const char *p = hay;
    const char *hend = hay + n;
    while (p < hend) {
        const char *f = smoo_search_next(p, hend, needle, ql);
        if (f == NULL) break;
        uint32_t i = (uint32_t)(f - hay);
        total++;
        if (!have_first) {
            first = i;
            have_first = 1;
        }
        last = i;
        if (!backward) {
            if (!have_pick && i >= from) {
                pick = i;
                pick_index = total;
                have_pick = 1;
            }
        } else {
            if (i < from) {
                pick = i;
                pick_index = total;
                have_pick = 1;
            }
        }
        p = f + 1;
    }
    if (hay != buf) free(hay);
    free(qn);
    free(buf);
    if (total == 0) return 0;
    if (!have_pick) {
        if (!wrap) return 0;
        pick = backward ? last : first;
        pick_index = backward ? total : 1;
    }
    if (out != NULL) {
        out->pos = pick;
        out->len = (uint32_t)ql;
        out->index = pick_index;
        out->total = total;
    }
    return 1;
}

int smoo_find(const SmooDoc *d, const char *q, uint32_t from, int backward, int wrap, int ignore_case, CPLUS_NULLABLE uint32_t *out_pos) {
    SmooMatch m;
    if (!smoo_find_from(d, q, from, backward, wrap, ignore_case, &m)) return 0;
    if (out_pos != NULL) *out_pos = m.pos;
    return 1;
}

int smoo_count_matches(const SmooDoc *d, const char *q, int ignore_case) {
    size_t ql = strlen(q);
    if (ql == 0) return 0;
    uint32_t n = 0;
    CPLUS_NULLABLE char *buf = smoo_doc_buffer(d, &n);
    if (buf == NULL) return 0;
    int total = 0;
    CPLUS_NULLABLE char *hay = buf;
    CPLUS_NULLABLE char *qn = NULL;
    const char *needle = q;
    if (ignore_case) {
        hay = smoo_lower_dup(buf, n);
        qn = smoo_lower_query(q, ql);
        if (hay != NULL && qn != NULL) needle = qn;
        else {
            free(hay);
            hay = buf;
            needle = q;
        }
    }
    const char *p = hay;
    const char *hend = hay + n;
    while (p < hend) {
        const char *f = smoo_search_next(p, hend, needle, ql);
        if (f == NULL) break;
        total++;
        p = f + 1;
    }
    if (hay != buf) free(hay);
    free(qn);
    free(buf);
    return total;
}

int smoo_replace_one(SmooDoc *d, uint32_t pos, const char *q, const char *repl) {
    size_t ql = strlen(q);
    size_t rl = strlen(repl);
    if (ql == 0) return 0;
    if (pos + ql > d->total_len) return 0;
    return smoo_replace_at(d, pos, (uint32_t)ql, repl, (uint32_t)rl);
}

int smoo_replace_all(SmooDoc *d, const char *q, const char *repl, int ignore_case) {
    size_t ql = strlen(q);
    size_t rl = strlen(repl);
    if (ql == 0) return 0;
    uint32_t n = 0;
    CPLUS_NULLABLE char *buf = smoo_doc_buffer(d, &n);
    if (buf == NULL) return 0;
    uint32_t cap = 64;
    uint32_t cnt = 0;
    CPLUS_NULLABLE uint32_t *hits = (CPLUS_NULLABLE uint32_t *)malloc((size_t)cap * sizeof(uint32_t));
    if (hits == NULL) {
        free(buf);
        return 0;
    }
    {
        CPLUS_NULLABLE char *hay = buf;
        CPLUS_NULLABLE char *qn = NULL;
        const char *needle = q;
        if (ignore_case) {
            hay = smoo_lower_dup(buf, n);
            qn = smoo_lower_query(q, ql);
            if (hay != NULL && qn != NULL) needle = qn;
            else {
                free(hay);
                hay = buf;
                needle = q;
            }
        }
        const char *p = hay;
        const char *hend = hay + n;
        while (p < hend) {
            const char *f = smoo_search_next(p, hend, needle, ql);
            if (f == NULL) break;
            if (cnt >= cap) {
                cap *= 2;
                CPLUS_NULLABLE uint32_t *nh = (CPLUS_NULLABLE uint32_t *)realloc((void *)hits, (size_t)cap * sizeof(uint32_t));
                if (nh == NULL) break;
                hits = nh;
            }
            hits[cnt++] = (uint32_t)(f - hay);
            p = f + ql;
        }
        if (hay != buf) free(hay);
        free(qn);
    }
    free(buf);
    if (cnt == 0) {
        free(hits);
        return 0;
    }
    smoo_undo_begin(d);
    for (uint32_t k = cnt; k > 0; k--) {
        smoo_replace_at(d, hits[k - 1], (uint32_t)ql, repl, (uint32_t)rl);
    }
    smoo_undo_end(d);
    free(hits);
    return (int)cnt;
}

/* ----------------------------------------------------- syntax highlighting */

static int smoo_is_ident_start(unsigned char c) {
    return isalpha(c) || c == '_' || c == '$';
}

static int smoo_is_ident(unsigned char c) {
    return isalnum(c) || c == '_' || c == '$';
}

static const char SMOO_C_KEYWORDS[] =
    " if else for while do switch case default break continue return goto sizeof typedef struct union enum "
    "static extern const volatile register inline restrict auto class namespace template typename public "
    "private protected virtual override new delete this nullptr true false try catch throw using operator "
    "friend mutable explicit constexpr decltype co_await co_return co_yield concept requires noexcept static_assert ";
static const char SMOO_C_TYPES[] =
    " void int char short long float double signed unsigned bool size_t ssize_t ptrdiff_t uint8_t uint16_t "
    "uint32_t uint64_t int8_t int16_t int32_t int64_t intptr_t uintptr_t FILE NULL ";
static const char SMOO_PY_KEYWORDS[] =
    " def class return if elif else for while in import from as pass break continue lambda try except finally "
    "with yield raise global nonlocal del not and or is None True False assert async await match case ";
static const char SMOO_PY_TYPES[] =
    " int str float list dict set tuple bool bytes object print len range open enumerate zip map filter sum "
    "min max sorted isinstance super self type ";
static const char SMOO_JS_KEYWORDS[] =
    " var let const function return if else for while do switch case default break continue new delete typeof "
    "instanceof this class extends super throw try catch finally import export from default async await yield "
    "of in void null true false undefined static get set ";
static const char SMOO_JS_TYPES[] =
    " Number String Boolean Object Array JSON Math Promise Map Set Date RegExp console window document ";
static const char SMOO_JSON_KEYWORDS[] = " true false null ";
static const char SMOO_SH_KEYWORDS[] =
    " if then else elif fi for in do done while until case esac function return export local readonly declare "
    "set unset shift exit source alias break continue select time trap ";
static const char SMOO_SH_TYPES[] =
    " echo printf cd pwd read test grep sed awk cat ls mkdir rm cp mv chmod find xargs sort head tail ";

static int smoo_word_in(const char *table, const char *word, int wlen) {
    const char *p = table;
    while (*p != '\0') {
        while (*p == ' ') p++;
        const char *start = p;
        while (*p != '\0' && *p != ' ') p++;
        if ((int)(p - start) == wlen && memcmp(start, word, (size_t)wlen) == 0) return 1;
    }
    return 0;
}

static void smoo_mark(uint8_t *styles, int a, int b, uint8_t st) {
    for (int i = a; i < b; i++) styles[i] = st;
}

static int smoo_scan_quote(const char *line, int len, int i, char q, uint8_t *styles, uint8_t st) {
    int j = i + 1;
    while (j < len) {
        if (line[j] == '\\') {
            j += 2;
            continue;
        }
        if (line[j] == q) {
            j++;
            break;
        }
        j++;
    }
    if (j > len) j = len;
    smoo_mark(styles, i, j, st);
    return j;
}

static int smoo_hl_c(const char *line, int len, int state, uint8_t *styles) {
    int i = 0;
    while (i < len) {
        unsigned char c = (unsigned char)line[i];
        if (state == 1) {
            int j = i;
            int closed = 0;
            while (j + 1 < len) {
                if (line[j] == '*' && line[j + 1] == '/') {
                    closed = 1;
                    break;
                }
                j++;
            }
            if (closed) {
                smoo_mark(styles, i, j + 2, SMOO_ST_COMMENT);
                i = j + 2;
                state = 0;
            } else {
                smoo_mark(styles, i, len, SMOO_ST_COMMENT);
                return 1;
            }
            continue;
        }
        if (c == '/' && i + 1 < len && line[i + 1] == '/') {
            smoo_mark(styles, i, len, SMOO_ST_COMMENT);
            return state;
        }
        if (c == '/' && i + 1 < len && line[i + 1] == '*') {
            smoo_mark(styles, i, i + 2, SMOO_ST_COMMENT);
            i += 2;
            state = 1;
            continue;
        }
        if (c == '"' || c == '\'') {
            i = smoo_scan_quote(line, len, i, (char)c, styles, SMOO_ST_STRING);
            continue;
        }
        if (c == '#' && i == 0) {
            smoo_mark(styles, i, len, SMOO_ST_PREPROC);
            return state;
        }
        if (isdigit(c)) {
            int j = i + 1;
            while (j < len && (isalnum((unsigned char)line[j]) || line[j] == '.' || line[j] == '\'' || line[j] == '_')) j++;
            smoo_mark(styles, i, j, SMOO_ST_NUMBER);
            i = j;
            continue;
        }
        if (smoo_is_ident_start(c)) {
            int j = i + 1;
            while (j < len && smoo_is_ident((unsigned char)line[j])) j++;
            int wl = j - i;
            if (smoo_word_in(SMOO_C_KEYWORDS, line + i, wl)) smoo_mark(styles, i, j, SMOO_ST_KEYWORD);
            else if (smoo_word_in(SMOO_C_TYPES, line + i, wl)) smoo_mark(styles, i, j, SMOO_ST_TYPE);
            i = j;
            continue;
        }
        i++;
    }
    return state;
}

static int smoo_hl_python(const char *line, int len, int state, uint8_t *styles) {
    int i = 0;
    while (i < len) {
        if (state == 2 || state == 3) {
            char q = state == 2 ? '"' : '\'';
            int j = i;
            int closed = 0;
            while (j + 2 < len) {
                if (line[j] == '\\') {
                    j += 2;
                    continue;
                }
                if (line[j] == q && line[j + 1] == q && line[j + 2] == q) {
                    closed = 1;
                    break;
                }
                j++;
            }
            if (closed) {
                smoo_mark(styles, i, j + 3, SMOO_ST_STRING);
                i = j + 3;
                state = 0;
            } else {
                smoo_mark(styles, i, len, SMOO_ST_STRING);
                return state;
            }
            continue;
        }
        unsigned char c = (unsigned char)line[i];
        if (c == '#') {
            smoo_mark(styles, i, len, SMOO_ST_COMMENT);
            return state;
        }
        if (c == '"' || c == '\'') {
            if (i + 2 < len && line[i + 1] == (char)c && line[i + 2] == (char)c) {
                smoo_mark(styles, i, i + 3, SMOO_ST_STRING);
                i += 3;
                state = c == '"' ? 2 : 3;
                continue;
            }
            i = smoo_scan_quote(line, len, i, (char)c, styles, SMOO_ST_STRING);
            continue;
        }
        if (c == '@' && (i == 0 || (i > 0 && isspace((unsigned char)line[i - 1])))) {
            int j = i + 1;
            while (j < len && smoo_is_ident((unsigned char)line[j])) j++;
            smoo_mark(styles, i, j, SMOO_ST_PREPROC);
            i = j;
            continue;
        }
        if (isdigit(c)) {
            int j = i + 1;
            while (j < len && (isalnum((unsigned char)line[j]) || line[j] == '.' || line[j] == '_')) j++;
            smoo_mark(styles, i, j, SMOO_ST_NUMBER);
            i = j;
            continue;
        }
        if (smoo_is_ident_start(c)) {
            int j = i + 1;
            while (j < len && smoo_is_ident((unsigned char)line[j])) j++;
            int wl = j - i;
            if (smoo_word_in(SMOO_PY_KEYWORDS, line + i, wl)) smoo_mark(styles, i, j, SMOO_ST_KEYWORD);
            else if (smoo_word_in(SMOO_PY_TYPES, line + i, wl)) smoo_mark(styles, i, j, SMOO_ST_TYPE);
            i = j;
            continue;
        }
        i++;
    }
    return state;
}

static int smoo_hl_js(const char *line, int len, int state, uint8_t *styles) {
    int i = 0;
    while (i < len) {
        if (state == 1) {
            int j = i;
            int closed = 0;
            while (j + 1 < len) {
                if (line[j] == '*' && line[j + 1] == '/') {
                    closed = 1;
                    break;
                }
                j++;
            }
            if (closed) {
                smoo_mark(styles, i, j + 2, SMOO_ST_COMMENT);
                i = j + 2;
                state = 0;
            } else {
                smoo_mark(styles, i, len, SMOO_ST_COMMENT);
                return state;
            }
            continue;
        }
        if (state == 2) {
            int j = i;
            int closed = 0;
            while (j < len) {
                if (line[j] == '\\') {
                    j += 2;
                    continue;
                }
                if (line[j] == '`') {
                    closed = 1;
                    break;
                }
                j++;
            }
            if (closed) {
                smoo_mark(styles, i, j + 1, SMOO_ST_STRING);
                i = j + 1;
                state = 0;
            } else {
                smoo_mark(styles, i, len, SMOO_ST_STRING);
                return state;
            }
            continue;
        }
        unsigned char c = (unsigned char)line[i];
        if (c == '/' && i + 1 < len && line[i + 1] == '/') {
            smoo_mark(styles, i, len, SMOO_ST_COMMENT);
            return state;
        }
        if (c == '/' && i + 1 < len && line[i + 1] == '*') {
            smoo_mark(styles, i, i + 2, SMOO_ST_COMMENT);
            i += 2;
            state = 1;
            continue;
        }
        if (c == '"' || c == '\'') {
            i = smoo_scan_quote(line, len, i, (char)c, styles, SMOO_ST_STRING);
            continue;
        }
        if (c == '`') {
            smoo_mark(styles, i, i + 1, SMOO_ST_STRING);
            i++;
            state = 2;
            continue;
        }
        if (isdigit(c)) {
            int j = i + 1;
            while (j < len && (isalnum((unsigned char)line[j]) || line[j] == '.' || line[j] == '_')) j++;
            smoo_mark(styles, i, j, SMOO_ST_NUMBER);
            i = j;
            continue;
        }
        if (smoo_is_ident_start(c)) {
            int j = i + 1;
            while (j < len && smoo_is_ident((unsigned char)line[j])) j++;
            int wl = j - i;
            if (smoo_word_in(SMOO_JS_KEYWORDS, line + i, wl)) smoo_mark(styles, i, j, SMOO_ST_KEYWORD);
            else if (smoo_word_in(SMOO_JS_TYPES, line + i, wl)) smoo_mark(styles, i, j, SMOO_ST_TYPE);
            i = j;
            continue;
        }
        i++;
    }
    return state;
}

static int smoo_hl_json(const char *line, int len, int state, uint8_t *styles) {
    int i = 0;
    (void)state;
    while (i < len) {
        unsigned char c = (unsigned char)line[i];
        if (c == '"') {
            i = smoo_scan_quote(line, len, i, '"', styles, SMOO_ST_STRING);
            continue;
        }
        if (c == '-' || isdigit(c)) {
            int j = i + 1;
            while (j < len && (isalnum((unsigned char)line[j]) || line[j] == '.' || line[j] == '+' || line[j] == '-')) j++;
            smoo_mark(styles, i, j, SMOO_ST_NUMBER);
            i = j;
            continue;
        }
        if (smoo_is_ident_start(c)) {
            int j = i + 1;
            while (j < len && smoo_is_ident((unsigned char)line[j])) j++;
            if (smoo_word_in(SMOO_JSON_KEYWORDS, line + i, j - i)) smoo_mark(styles, i, j, SMOO_ST_KEYWORD);
            i = j;
            continue;
        }
        i++;
    }
    return 0;
}

static int smoo_hl_markdown(const char *line, int len, int state, uint8_t *styles) {
    int i = 0;
    while (i < len && (line[i] == ' ' || line[i] == '\t')) i++;
    int start = i;
    if (start + 2 < len && ((line[start] == '`' && line[start + 1] == '`' && line[start + 2] == '`') ||
                            (line[start] == '~' && line[start + 1] == '~' && line[start + 2] == '~'))) {
        smoo_mark(styles, 0, len, SMOO_ST_COMMENT);
        return state == 1 ? 0 : 1;
    }
    if (state == 1) {
        smoo_mark(styles, 0, len, SMOO_ST_COMMENT);
        return state;
    }
    if (start < len && line[start] == '#') {
        smoo_mark(styles, 0, len, SMOO_ST_HEADING);
        return 0;
    }
    if (start < len && line[start] == '>') {
        smoo_mark(styles, 0, len, SMOO_ST_COMMENT);
        return 0;
    }
    if (start + 1 < len && (line[start] == '-' || line[start] == '*' || line[start] == '+') && line[start + 1] == ' ') {
        smoo_mark(styles, start, start + 1, SMOO_ST_KEYWORD);
        i = start + 1;
    } else {
        i = start;
    }
    while (i < len) {
        if (line[i] == '`') {
            int j = i + 1;
            while (j < len && line[j] != '`') j++;
            if (j < len) j++;
            smoo_mark(styles, i, j, SMOO_ST_STRING);
            i = j;
            continue;
        }
        if (line[i] == '[') {
            int j = i + 1;
            while (j < len && line[j] != ']') j++;
            if (j + 1 < len && line[j + 1] == '(') {
                int k = j + 2;
                while (k < len && line[k] != ')') k++;
                if (k < len) k++;
                smoo_mark(styles, i, k, SMOO_ST_STRING);
                i = k;
                continue;
            }
        }
        if (line[i] == '*' && i + 1 < len && line[i + 1] == '*') {
            int j = i + 2;
            while (j + 1 < len && !(line[j] == '*' && line[j + 1] == '*')) j++;
            if (j + 1 < len) {
                smoo_mark(styles, i, j + 2, SMOO_ST_KEYWORD);
                i = j + 2;
                continue;
            }
        }
        i++;
    }
    return 0;
}

static int smoo_hl_shell(const char *line, int len, int state, uint8_t *styles) {
    int i = 0;
    while (i < len) {
        unsigned char c = (unsigned char)line[i];
        if (c == '#' && (i == 0 || isspace((unsigned char)line[i - 1]))) {
            smoo_mark(styles, i, len, SMOO_ST_COMMENT);
            return state;
        }
        if (c == '"' || c == '\'') {
            i = smoo_scan_quote(line, len, i, (char)c, styles, SMOO_ST_STRING);
            continue;
        }
        if (c == '$') {
            int j = i + 1;
            if (j < len && line[j] == '{') {
                while (j < len && line[j] != '}') j++;
                if (j < len) j++;
            } else {
                while (j < len && smoo_is_ident((unsigned char)line[j])) j++;
            }
            smoo_mark(styles, i, j, SMOO_ST_TYPE);
            i = j;
            continue;
        }
        if (isdigit(c) && (i == 0 || !smoo_is_ident((unsigned char)line[i - 1]))) {
            int j = i + 1;
            while (j < len && isdigit((unsigned char)line[j])) j++;
            smoo_mark(styles, i, j, SMOO_ST_NUMBER);
            i = j;
            continue;
        }
        if (smoo_is_ident_start(c)) {
            int j = i + 1;
            while (j < len && smoo_is_ident((unsigned char)line[j])) j++;
            int wl = j - i;
            if (smoo_word_in(SMOO_SH_KEYWORDS, line + i, wl)) smoo_mark(styles, i, j, SMOO_ST_KEYWORD);
            else if (smoo_word_in(SMOO_SH_TYPES, line + i, wl) && (i == 0 || line[i - 1] == ';' || line[i - 1] == '|' || line[i - 1] == ' ' || line[i - 1] == '\t')) smoo_mark(styles, i, j, SMOO_ST_TYPE);
            i = j;
            continue;
        }
        i++;
    }
    return state;
}

int smoo_hl_line(SmooLang lang, CPLUS_NULLABLE const char *line, int len, int state_in, CPLUS_NULLABLE uint8_t *styles, CPLUS_NULLABLE int *state_out) {
    if (styles == NULL) return state_in;
    if (line == NULL || len < 0) len = 0;
    for (int i = 0; i < len; i++) styles[i] = SMOO_ST_NORMAL;
    int out = state_in;
    switch (lang) {
        case SMOO_LANG_C: out = smoo_hl_c(line, len, state_in, styles); break;
        case SMOO_LANG_PYTHON: out = smoo_hl_python(line, len, state_in, styles); break;
        case SMOO_LANG_JS:
        case SMOO_LANG_JSON: out = lang == SMOO_LANG_JS ? smoo_hl_js(line, len, state_in, styles) : smoo_hl_json(line, len, state_in, styles); break;
        case SMOO_LANG_MARKDOWN: out = smoo_hl_markdown(line, len, state_in, styles); break;
        case SMOO_LANG_SHELL: out = smoo_hl_shell(line, len, state_in, styles); break;
        default: out = state_in; break;
    }
    if (state_out != NULL) *state_out = out;
    return out;
}

SmooLang smoo_lang_from_path(const char *path) {
    const char *base = smoo_basename_ptr(path);
    const char *dot = strrchr(base, '.');
    if (dot == NULL) return SMOO_LANG_TEXT;
    if (strcasecmp(dot, ".c") == 0 || strcasecmp(dot, ".h") == 0 || strcasecmp(dot, ".cpp") == 0 ||
        strcasecmp(dot, ".cc") == 0 || strcasecmp(dot, ".hpp") == 0 || strcasecmp(dot, ".cp") == 0 ||
        strcasecmp(dot, ".hp") == 0 || strcasecmp(dot, ".m") == 0 || strcasecmp(dot, ".mm") == 0 ||
        strcasecmp(dot, ".java") == 0 || strcasecmp(dot, ".cs") == 0 || strcasecmp(dot, ".rs") == 0) return SMOO_LANG_C;
    if (strcasecmp(dot, ".py") == 0 || strcasecmp(dot, ".pyw") == 0) return SMOO_LANG_PYTHON;
    if (strcasecmp(dot, ".js") == 0 || strcasecmp(dot, ".mjs") == 0 || strcasecmp(dot, ".cjs") == 0 ||
        strcasecmp(dot, ".ts") == 0 || strcasecmp(dot, ".tsx") == 0 || strcasecmp(dot, ".jsx") == 0) return SMOO_LANG_JS;
    if (strcasecmp(dot, ".json") == 0) return SMOO_LANG_JSON;
    if (strcasecmp(dot, ".md") == 0 || strcasecmp(dot, ".markdown") == 0 || strcasecmp(dot, ".mdx") == 0) return SMOO_LANG_MARKDOWN;
    if (strcasecmp(dot, ".sh") == 0 || strcasecmp(dot, ".bash") == 0 || strcasecmp(dot, ".zsh") == 0 ||
        strcasecmp(dot, ".ps1") == 0) return SMOO_LANG_SHELL;
    return SMOO_LANG_TEXT;
}

const char *smoo_lang_name(SmooLang lang) {
    switch (lang) {
        case SMOO_LANG_C: return "C/C++";
        case SMOO_LANG_PYTHON: return "Python";
        case SMOO_LANG_JS: return "JavaScript";
        case SMOO_LANG_JSON: return "JSON";
        case SMOO_LANG_MARKDOWN: return "Markdown";
        case SMOO_LANG_SHELL: return "Shell";
        default: return "Plain Text";
    }
}

/* ------------------------------------------------------ workspace and fs */

const char *smoo_basename_ptr(const char *path) {
    const char *base = path;
    for (const char *p = path; *p != '\0'; p++) {
        if (*p == '/') base = p + 1;
    }
    return base;
}

void smoo_parent_dir(const char *path, char *out, int cap) {
    snprintf(out, (size_t)cap, "%s", path);
    char *slash = strrchr(out, '/');
    if (slash != NULL) {
        if (slash == out) slash[1] = '\0';
        else *slash = '\0';
    } else {
        snprintf(out, (size_t)cap, ".");
    }
}

void smoo_join_path(const char *a, const char *b, char *out, int cap) {
    if (b[0] == '/') snprintf(out, (size_t)cap, "%s", b);
    else if (a[0] == '\0') snprintf(out, (size_t)cap, "%s", b);
    else snprintf(out, (size_t)cap, "%s/%s", a, b);
}

int smoo_path_is_dir(const char *path) {
    struct stat st;
    if (stat(path, &st) != 0) return 0;
    return S_ISDIR(st.st_mode) ? 1 : 0;
}

int smoo_mkdirs(const char *dir) {
    char tmp[SMOO_PATH_MAX];
    snprintf(tmp, sizeof tmp, "%s", dir);
    size_t len = strlen(tmp);
    if (len == 0) return 0;
    if (tmp[len - 1] == '/') tmp[len - 1] = '\0';
    for (char *p = tmp + 1; *p != '\0'; p++) {
        if (*p == '/') {
            *p = '\0';
            mkdir(tmp, 0755);
            *p = '/';
        }
    }
    if (mkdir(tmp, 0755) != 0) {
        struct stat st;
        if (stat(tmp, &st) != 0 || !S_ISDIR(st.st_mode)) return 0;
    }
    return 1;
}

static int smoo_dir_entry_cmp(const void *a, const void *b) {
    const SmooDirEntry *x = (const SmooDirEntry *)a;
    const SmooDirEntry *y = (const SmooDirEntry *)b;
    if (x->is_dir != y->is_dir) return y->is_dir - x->is_dir;
    return strcasecmp(x->name, y->name);
}

int smoo_dir_list(const char *dir, CPLUS_NULLABLE SmooDirEntry *out, int max) {
    DIR *dp = opendir(dir);
    if (dp == NULL) return 0;
    int n = 0;
    struct dirent *e;
    while ((e = readdir(dp)) != NULL && n < max) {
        if (e->d_name[0] == '.') continue;
        snprintf(out[n].name, sizeof out[n].name, "%s", e->d_name);
        smoo_join_path(dir, e->d_name, out[n].path, (int)sizeof out[n].path);
        out[n].is_dir = smoo_path_is_dir(out[n].path);
        n++;
    }
    closedir(dp);
    qsort(out, (size_t)n, sizeof(SmooDirEntry), smoo_dir_entry_cmp);
    return n;
}

static void smoo_tree_walk(const char *root, int depth, int max_depth, SmooTreeEntry *out, int max, int *count) {
    if (depth > max_depth || *count >= max) return;
    SmooDirEntry entries[512];
    int n = smoo_dir_list(root, entries, 512);
    for (int i = 0; i < n && *count < max; i++) {
        SmooTreeEntry *t = &out[*count];
        snprintf(t->name, sizeof t->name, "%s", entries[i].name);
        snprintf(t->path, sizeof t->path, "%s", entries[i].path);
        t->is_dir = entries[i].is_dir;
        t->depth = depth;
        (*count)++;
        if (entries[i].is_dir && depth < max_depth) smoo_tree_walk(entries[i].path, depth + 1, max_depth, out, max, count);
    }
}

int smoo_tree_build(const char *root, CPLUS_NULLABLE SmooTreeEntry *out, int max, int max_depth) {
    int count = 0;
    if (out == NULL) return 0;
    smoo_tree_walk(root, 0, max_depth, out, max, &count);
    return count;
}

/* ---------------------------------------------------------- recent files */

static void smoo_config_dir(char *out, int cap) {
    const char *env = getenv("SMOO_HOME");
    if (env != NULL && env[0] != '\0') {
        snprintf(out, (size_t)cap, "%s", env);
        return;
    }
    const char *home = getenv("HOME");
    if (home == NULL) home = ".";
    snprintf(out, (size_t)cap, "%s/.config/smoo", home);
}

static void smoo_recent_path(char *out, int cap) {
    char dir[SMOO_PATH_MAX];
    smoo_config_dir(dir, sizeof dir);
    snprintf(out, (size_t)cap, "%s/recent.txt", dir);
}

int smoo_recent_load(CPLUS_NULLABLE char *out, int entry_cap, int max) {
    char path[SMOO_PATH_MAX];
    smoo_recent_path(path, sizeof path);
    FILE *f = fopen(path, "r");
    if (f == NULL) return 0;
    int n = 0;
    char line[SMOO_PATH_MAX];
    while (n < max && fgets(line, sizeof line, f) != NULL) {
        size_t l = strlen(line);
        while (l > 0 && (line[l - 1] == '\n' || line[l - 1] == '\r')) line[--l] = '\0';
        if (l == 0) continue;
        snprintf(out + (size_t)n * (size_t)entry_cap, (size_t)entry_cap, "%s", line);
        n++;
    }
    fclose(f);
    return n;
}

static int smoo_recent_write(CPLUS_NULLABLE char *paths, int entry_cap, int n) {
    char dir[SMOO_PATH_MAX];
    char path[SMOO_PATH_MAX];
    smoo_config_dir(dir, sizeof dir);
    smoo_mkdirs(dir);
    smoo_recent_path(path, sizeof path);
    FILE *f = fopen(path, "w");
    if (f == NULL) return 0;
    for (int i = 0; i < n; i++) {
        const char *p = paths + (size_t)i * (size_t)entry_cap;
        if (p[0] != '\0') fprintf(f, "%s\n", p);
    }
    fclose(f);
    return 1;
}

void smoo_recent_add(const char *path) {
    char existing[SMOO_PATH_MAX * 16];
    int n = smoo_recent_load(existing, SMOO_PATH_MAX, 16);
    char fresh[SMOO_PATH_MAX * 16];
    memset(fresh, 0, sizeof fresh);
    snprintf(fresh, SMOO_PATH_MAX, "%s", path);
    int out = 1;
    for (int i = 0; i < n && out < 12; i++) {
        const char *p = existing + (size_t)i * SMOO_PATH_MAX;
        if (strcmp(p, path) == 0) continue;
        snprintf(fresh + (size_t)out * SMOO_PATH_MAX, SMOO_PATH_MAX, "%s", p);
        out++;
    }
    smoo_recent_write(fresh, SMOO_PATH_MAX, out);
}

void smoo_recent_remove(const char *path) {
    char existing[SMOO_PATH_MAX * 16];
    int n = smoo_recent_load(existing, SMOO_PATH_MAX, 16);
    char fresh[SMOO_PATH_MAX * 16];
    memset(fresh, 0, sizeof fresh);
    int out = 0;
    for (int i = 0; i < n; i++) {
        const char *p = existing + (size_t)i * SMOO_PATH_MAX;
        if (strcmp(p, path) == 0) continue;
        snprintf(fresh + (size_t)out * SMOO_PATH_MAX, SMOO_PATH_MAX, "%s", p);
        out++;
    }
    smoo_recent_write(fresh, SMOO_PATH_MAX, out);
}

/* --------------------------------------------------------------- selftest */

static int smoo_st_pass = 0;
static int smoo_st_total = 0;

static void smoo_expect(int cond, const char *what) {
    smoo_st_total++;
    if (cond) smoo_st_pass++;
    else printf("FAIL: %s\n", what);
}

static int smoo_text_is(SmooDoc *d, const char *want) {
    char buf[8192];
    uint32_t n = d->total_len;
    if (n >= sizeof buf) return 0;
    smoo_to_string(d, buf, sizeof buf);
    return strcmp(buf, want) == 0;
}

static int smoo_count_style(const uint8_t *styles, int len, uint8_t st) {
    int n = 0;
    for (int i = 0; i < len; i++) if (styles[i] == st) n++;
    return n;
}

CPLUS_NULLABLE const char *smoo_selftest_run(void) {
    smoo_st_pass = 0;
    smoo_st_total = 0;
    char buf[2048];

    /* --- editing + piece table --- */
    CPLUS_NULLABLE SmooDoc *d = smoo_doc_new();
    smoo_expect(d != NULL, "doc_new");
    if (d == NULL) return "SELFTEST FAIL 0/0";
    smoo_expect(smoo_insert(d, 0, "hello world", 11) && smoo_text_is(d, "hello world"), "insert into empty");
    smoo_expect(smoo_insert(d, 5, " C+", 3) && smoo_text_is(d, "hello C+ world"), "insert middle");
    smoo_expect(d->npieces >= 3, "piece split");
    smoo_expect(smoo_delete(d, 5, 3) && smoo_text_is(d, "hello world"), "delete middle");
    smoo_expect(smoo_insert(d, 11, "!", 1) && smoo_text_is(d, "hello world!"), "append");
    smoo_expect(smoo_replace_at(d, 0, 5, "HOWDY", 5) && smoo_text_is(d, "HOWDY world!"), "replace_at");
    smoo_expect(smoo_undo(d) && smoo_text_is(d, "hello world!"), "undo replace");
    smoo_expect(smoo_undo(d) && smoo_text_is(d, "hello world"), "undo append");
    smoo_expect(smoo_redo(d) && smoo_text_is(d, "hello world!"), "redo append");

    /* --- multi-level undo through a grouped typing burst --- */
    smoo_doc_set_text(d, "", 0);
    smoo_undo_begin(d);
    for (int i = 0; i < 20; i++) smoo_insert(d, (uint32_t)i, "x", 1);
    smoo_undo_end(d);
    smoo_expect(d->total_len == 20, "grouped insert len");
    smoo_expect(smoo_undo(d) && d->total_len == 0, "grouped insert is one undo step");
    smoo_expect(smoo_redo(d) && d->total_len == 20, "grouped redo");
    for (int i = 0; i < 5; i++) smoo_insert(d, 20, "!", 1);
    smoo_expect(d->total_len == 25, "5 separate inserts");
    for (int i = 0; i < 5; i++) smoo_undo(d);
    smoo_expect(d->total_len == 20, "5 levels undo");
    for (int i = 0; i < 5; i++) smoo_redo(d);
    smoo_expect(d->total_len == 25, "5 levels redo");
    smoo_expect(!smoo_can_redo(d), "redo exhausted");
    smoo_expect(smoo_insert(d, 25, "new", 3) && !smoo_can_redo(d), "new edit clears redo");

    /* --- line index --- */
    smoo_doc_set_text(d, "one\ntwo\nthree\n", 14);
    smoo_expect(smoo_line_count(d) == 4, "line count with trailing newline");
    smoo_expect(smoo_line_of(d, 0) == 0 && smoo_line_of(d, 4) == 1 && smoo_line_of(d, 8) == 2, "line_of");
    smoo_expect(smoo_line_start(d, 1) == 4 && smoo_line_end(d, 1) == 7, "line bounds");
    smoo_expect(smoo_pos_of_line_col(d, 2, 2) == 10, "pos_of_line_col");
    smoo_expect(smoo_insert(d, 0, "zero\n", 5) && smoo_line_count(d) == 5 && smoo_line_of(d, 6) == 1, "line index after insert");
    smoo_expect(smoo_insert(d, 5, "!!", 2) && smoo_line_of(d, 9) == 1 && smoo_line_count(d) == 5, "line index after inline insert");
    smoo_expect(smoo_delete(d, 0, 7) && smoo_line_count(d) == 4, "line index after delete");

    /* --- big insert spill + undo --- */
    uint32_t big_len = 150000;
    CPLUS_NULLABLE char *big = (CPLUS_NULLABLE char *)malloc((size_t)big_len + 1);
    if (big != NULL) {
        for (uint32_t i = 0; i < big_len; i++) big[i] = (char)('a' + (int)(i % 26));
        big[big_len] = '\0';
        smoo_doc_set_text(d, "", 0);
        smoo_expect(smoo_insert(d, 0, big, big_len) && d->total_len == big_len, "big insert");
        smoo_expect(d->nchunks >= 3, "add buffer spills over 64K chunks");
        CPLUS_NULLABLE char *out = (CPLUS_NULLABLE char *)malloc((size_t)big_len + 1);
        if (out != NULL) {
            smoo_to_string(d, out, big_len + 1);
            smoo_expect(memcmp(out, big, big_len) == 0, "big roundtrip");
            free(out);
        }
        smoo_expect(smoo_undo(d) && d->total_len == 0, "undo big insert");
        smoo_expect(smoo_redo(d) && d->total_len == big_len, "redo big insert");
        free(big);
    }

    /* --- find / replace --- */
    const char *ftxt = "the cat sat on the mat, the end\n";
    smoo_doc_set_text(d, ftxt, (uint32_t)strlen(ftxt));
    smoo_expect(smoo_count_matches(d, "the", 0) == 3, "count matches");
    uint32_t p = 0;
    smoo_expect(smoo_find(d, "the", 1, 0, 0, 0, &p) && p == 15, "find next");
    SmooMatch m;
    smoo_expect(smoo_find_from(d, "the", 1, 0, 0, 0, &m) && m.pos == 15 && m.index == 2 && m.total == 3, "find_from index");
    smoo_expect(smoo_find_from(d, "the", 25, 0, 1, 0, &m) && m.pos == 0 && m.index == 1, "wrap forward");
    smoo_expect(smoo_find_from(d, "the", 24, 1, 0, 0, &m) && m.pos == 15 && m.index == 2, "backward search");
    smoo_expect(smoo_find_from(d, "the", 0, 1, 1, 0, &m) && m.pos == 24 && m.index == 3, "wrap backward");
    smoo_expect(smoo_find_from(d, "the", 50, 0, 0, 0, &m) == 0, "no wrap -> no match");
    smoo_expect(smoo_count_matches(d, "THE", 1) == 3, "case-insensitive count");
    smoo_expect(smoo_count_matches(d, "THE", 0) == 0, "case-sensitive count");
    smoo_expect(smoo_count_matches(d, "zzz", 1) == 0, "no match");
    smoo_expect(smoo_replace_one(d, 24, "the", "a") && smoo_text_is(d, "the cat sat on the mat, a end\n"), "replace one");
    smoo_expect(smoo_replace_all(d, "the", "THE", 1) == 2 && smoo_text_is(d, "THE cat sat on THE mat, a end\n"), "replace all");
    smoo_expect(smoo_undo(d) && smoo_text_is(d, "the cat sat on the mat, a end\n"), "replace all is one undo");
    smoo_expect(smoo_replace_all(d, "a", "", 0) == 4 && smoo_text_is(d, "the ct st on the mt,  end\n"), "replace all with empty");
    smoo_expect(smoo_replace_all(d, "zz", "q", 0) == 0, "replace all no match");

    /* --- stats --- */
    int lines = 0, words = 0, chars = 0;
    smoo_stats_bytes("one two\nthree\n", 14, &lines, &words, &chars);
    smoo_expect(lines == 2 && words == 3 && chars == 14, "stats");
    smoo_doc_stats(d, &lines, &words, &chars);
    smoo_expect(lines == 1 && chars == (int)d->total_len, "doc stats");

    /* --- EOL handling --- */
    smoo_doc_set_text(d, "a\r\nb\r\nc\r\n", 9);
    smoo_expect(d->eol == SMOO_EOL_CRLF && d->total_len == 6, "CRLF detected and normalised");
    smoo_expect(smoo_line_count(d) == 4 && smoo_line_end(d, 1) == 3 && smoo_line_end(d, 2) == 5, "CRLF lines");
    const char *tmp = "/tmp/smoo_selftest_crlf.txt";
    smoo_expect(smoo_doc_save_file(d, tmp), "save crlf");
    char raw[64];
    ssize_t rn = smoo_read_raw(tmp, raw, sizeof raw);
    smoo_expect(rn == 9 && raw[1] == '\r' && raw[2] == '\n' && raw[8] == '\n', "crlf written back");
    remove(tmp);
    smoo_doc_set_text(d, "a\nb\n", 4);
    smoo_expect(d->eol == SMOO_EOL_LF && d->total_len == 4, "LF detected");

    /* --- save + load roundtrip --- */
    smoo_doc_set_text(d, "alpha\nbeta\n", 11);
    const char *tmp2 = "/tmp/smoo_selftest_rt.txt";
    smoo_expect(smoo_doc_save_file(d, tmp2), "save file");
    CPLUS_NULLABLE SmooDoc *d2 = smoo_doc_from_file(tmp2);
    smoo_expect(d2 != NULL && d2->total_len == 11 && smoo_text_is(d2, "alpha\nbeta\n"), "load roundtrip");
    if (d2 != NULL) smoo_doc_free(d2);
    remove(tmp2);

    /* --- syntax classification --- */
    uint8_t styles[256];
    int st = 0;
    const char *cline = "int main(void) { /* hi */ return 42; } // done";
    int clen = (int)strlen(cline);
    st = smoo_hl_line(SMOO_LANG_C, cline, clen, 0, styles, &st);
    smoo_expect(styles[0] == SMOO_ST_TYPE, "C: int is a type");
    smoo_expect(styles[4] == SMOO_ST_NORMAL, "C: identifier is normal");
    smoo_expect(styles[26] == SMOO_ST_KEYWORD, "C: return is a keyword");
    smoo_expect(styles[33] == SMOO_ST_NUMBER, "C: number");
    smoo_expect(styles[17] == SMOO_ST_COMMENT && styles[24] == SMOO_ST_COMMENT, "C: block comment");
    smoo_expect(styles[clen - 1] == SMOO_ST_COMMENT, "C: line comment");
    smoo_expect(st == 0, "C: end state normal");
    const char *c2 = "  /* open";
    st = smoo_hl_line(SMOO_LANG_C, c2, (int)strlen(c2), 0, styles, &st);
    smoo_expect(st == 1, "C: block comment opens");
    const char *c3 = "still comment";
    st = smoo_hl_line(SMOO_LANG_C, c3, (int)strlen(c3), st, styles, &st);
    smoo_expect(st == 1 && styles[0] == SMOO_ST_COMMENT, "C: block comment carries");
    const char *c4 = "end */ int x;";
    st = smoo_hl_line(SMOO_LANG_C, c4, (int)strlen(c4), st, styles, &st);
    smoo_expect(st == 0 && styles[7] == SMOO_ST_TYPE, "C: block comment closes");
    const char *c5 = "#include <stdio.h>";
    smoo_hl_line(SMOO_LANG_C, c5, (int)strlen(c5), 0, styles, NULL);
    smoo_expect(styles[0] == SMOO_ST_PREPROC, "C: preprocessor");
    const char *c6 = "char *s = \"hello\";";
    smoo_hl_line(SMOO_LANG_C, c6, (int)strlen(c6), 0, styles, NULL);
    smoo_expect(styles[11] == SMOO_ST_STRING && styles[16] == SMOO_ST_STRING, "C: string");

    const char *py = "def greet(name):  # say hi\n    return f'hi {name}'";
    st = smoo_hl_line(SMOO_LANG_PYTHON, py, (int)strlen(py), 0, styles, &st);
    smoo_expect(styles[0] == SMOO_ST_KEYWORD, "py: def");
    smoo_expect(styles[4] == SMOO_ST_NORMAL, "py: function name");
    smoo_expect(styles[20] == SMOO_ST_COMMENT, "py: comment");
    const char *py2 = "x = \"\"\"multi";
    st = smoo_hl_line(SMOO_LANG_PYTHON, py2, (int)strlen(py2), 0, styles, &st);
    smoo_expect(st == 2 && styles[5] == SMOO_ST_STRING, "py: triple quote opens");
    const char *py3 = "close\"\"\" + 1";
    st = smoo_hl_line(SMOO_LANG_PYTHON, py3, (int)strlen(py3), st, styles, &st);
    smoo_expect(st == 0 && styles[11] == SMOO_ST_NUMBER, "py: triple quote closes");

    const char *js = "const xs = [1, 2]; // list";
    smoo_hl_line(SMOO_LANG_JS, js, (int)strlen(js), 0, styles, NULL);
    smoo_expect(styles[0] == SMOO_ST_KEYWORD && styles[12] == SMOO_ST_NUMBER && styles[20] == SMOO_ST_COMMENT, "js: tokens");
    const char *js2 = "let s = `tpl`;";
    smoo_hl_line(SMOO_LANG_JS, js2, (int)strlen(js2), 0, styles, NULL);
    smoo_expect(styles[8] == SMOO_ST_STRING && styles[12] == SMOO_ST_STRING, "js: template literal");
    const char *json = "{\"key\": 12, \"ok\": true}";
    smoo_hl_line(SMOO_LANG_JSON, json, (int)strlen(json), 0, styles, NULL);
    smoo_expect(styles[1] == SMOO_ST_STRING && styles[8] == SMOO_ST_NUMBER && styles[18] == SMOO_ST_KEYWORD, "json: tokens");

    const char *md = "# Title";
    smoo_hl_line(SMOO_LANG_MARKDOWN, md, (int)strlen(md), 0, styles, NULL);
    smoo_expect(styles[0] == SMOO_ST_HEADING && styles[6] == SMOO_ST_HEADING, "md: heading");
    const char *md2 = "text `code` and **bold**";
    smoo_hl_line(SMOO_LANG_MARKDOWN, md2, (int)strlen(md2), 0, styles, NULL);
    smoo_expect(styles[5] == SMOO_ST_STRING && styles[17] == SMOO_ST_KEYWORD, "md: inline");
    const char *md3 = "```c";
    int fstate = 0;
    fstate = smoo_hl_line(SMOO_LANG_MARKDOWN, md3, (int)strlen(md3), 0, styles, &fstate);
    smoo_expect(fstate == 1, "md: fence opens");
    const char *md4 = "int x = 1;";
    fstate = smoo_hl_line(SMOO_LANG_MARKDOWN, md4, (int)strlen(md4), fstate, styles, &fstate);
    smoo_expect(fstate == 1 && styles[0] == SMOO_ST_COMMENT, "md: fence body");
    fstate = smoo_hl_line(SMOO_LANG_MARKDOWN, md3, (int)strlen(md3), fstate, styles, &fstate);
    smoo_expect(fstate == 0, "md: fence closes");

    const char *sh = "for f in *.txt; do echo \"$f\"; done # end";
    smoo_hl_line(SMOO_LANG_SHELL, sh, (int)strlen(sh), 0, styles, NULL);
    smoo_expect(styles[0] == SMOO_ST_KEYWORD && styles[6] == SMOO_ST_KEYWORD && styles[16] == SMOO_ST_KEYWORD, "sh: keyword");
    smoo_expect(styles[19] == SMOO_ST_TYPE, "sh: command");
    const char *shv = "echo $HOME";
    smoo_hl_line(SMOO_LANG_SHELL, shv, (int)strlen(shv), 0, styles, NULL);
    smoo_expect(styles[5] == SMOO_ST_TYPE && styles[9] == SMOO_ST_TYPE, "sh: variable");
    smoo_expect(styles[24] == SMOO_ST_STRING && styles[35] == SMOO_ST_COMMENT, "sh: string + comment");
    smoo_hl_line(SMOO_LANG_TEXT, "hello", 5, 0, styles, NULL);
    smoo_expect(smoo_count_style(styles, 5, SMOO_ST_NORMAL) == 5, "text: all normal");

    smoo_expect(smoo_lang_from_path("a.py") == SMOO_LANG_PYTHON && smoo_lang_from_path("b.json") == SMOO_LANG_JSON &&
                smoo_lang_from_path("c.cp") == SMOO_LANG_C && smoo_lang_from_path("d.md") == SMOO_LANG_MARKDOWN &&
                smoo_lang_from_path("e.sh") == SMOO_LANG_SHELL && smoo_lang_from_path("f.txt") == SMOO_LANG_TEXT &&
                smoo_lang_from_path("g.ts") == SMOO_LANG_JS, "lang detection");
    smoo_expect(strcmp(smoo_lang_name(SMOO_LANG_PYTHON), "Python") == 0, "lang name");

    /* --- workspace tree --- */
    const char *ws = "/tmp/smoo_selftest_ws";
    smoo_mkdirs("/tmp/smoo_selftest_ws/sub");
    smoo_write_small_file("/tmp/smoo_selftest_ws/a.txt", "x");
    smoo_write_small_file("/tmp/smoo_selftest_ws/sub/b.txt", "y");
    SmooTreeEntry tree[32];
    int tn = smoo_tree_build(ws, tree, 32, 3);
    smoo_expect(tn >= 3, "tree lists entries");
    smoo_expect(tree[0].is_dir == 1 && strcmp(tree[0].name, "sub") == 0, "tree dirs first");
    smoo_expect(strcmp(tree[1].name, "b.txt") == 0 && tree[1].depth == 1, "tree recursion");
    smoo_expect(strcmp(tree[2].name, "a.txt") == 0, "tree file");
    SmooDirEntry de[8];
    smoo_expect(smoo_dir_list(ws, de, 8) == 2, "dir_list");
    remove("/tmp/smoo_selftest_ws/sub/b.txt");
    remove("/tmp/smoo_selftest_ws/a.txt");
    rmdir("/tmp/smoo_selftest_ws/sub");
    rmdir("/tmp/smoo_selftest_ws");
    char par[256];
    smoo_parent_dir("/a/b/c.txt", par, (int)sizeof par);
    smoo_expect(strcmp(par, "/a/b") == 0, "parent_dir");
    smoo_expect(strcmp(smoo_basename_ptr("/a/b/c.txt"), "c.txt") == 0, "basename");

    /* --- recent files --- */
    char old_home[512];
    int had_home = 0;
    const char *env_home = getenv("SMOO_HOME");
    if (env_home != NULL) {
        snprintf(old_home, sizeof old_home, "%s", env_home);
        had_home = 1;
    }
    setenv("SMOO_HOME", "/tmp/smoo_selftest_cfg", 1);
    smoo_recent_add("/tmp/one.txt");
    smoo_recent_add("/tmp/two.txt");
    smoo_recent_add("/tmp/one.txt");
    char rec[4][SMOO_PATH_MAX];
    int rn2 = smoo_recent_load(rec[0], SMOO_PATH_MAX, 4);
    smoo_expect(rn2 == 2 && strcmp(rec[0], "/tmp/one.txt") == 0 && strcmp(rec[1], "/tmp/two.txt") == 0, "recent order + dedupe");
    smoo_recent_remove("/tmp/one.txt");
    rn2 = smoo_recent_load(rec[0], SMOO_PATH_MAX, 4);
    smoo_expect(rn2 == 1 && strcmp(rec[0], "/tmp/two.txt") == 0, "recent remove");
    remove("/tmp/smoo_selftest_cfg/recent.txt");
    rmdir("/tmp/smoo_selftest_cfg");
    if (had_home) setenv("SMOO_HOME", old_home, 1);
    else unsetenv("SMOO_HOME");

    printf("smoo selftest: pieces=%u total=%u arena_pages=%u arena_bytes=%llu\n",
           d->npieces, d->total_len, d->arena.pages, (unsigned long long)d->arena.bytes);
    smoo_doc_free(d);
    static char result[128];
    if (smoo_st_pass == smoo_st_total) {
        snprintf(result, sizeof result, "SELFTEST PASS %d/%d", smoo_st_pass, smoo_st_total);
        return result;
    }
    snprintf(result, sizeof result, "SELFTEST FAIL %d/%d", smoo_st_pass, smoo_st_total);
    return result;
}

/* -------------------------------------------------------------- benchmarks */

static double smoo_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

static long smoo_rss_kb(void) {
    struct rusage ru;
    if (getrusage(RUSAGE_SELF, &ru) != 0) return 0;
    return ru.ru_maxrss / 1024;
}

int smoo_bench_run(const char *path, int iterations) {
    double t0 = smoo_now_ms();
    CPLUS_NULLABLE SmooDoc *d = smoo_doc_from_file(path);
    double t_load = smoo_now_ms() - t0;
    if (d == NULL) {
        fprintf(stderr, "smoo: cannot open %s\n", path);
        return 1;
    }
    char buf[256];
    uint32_t longest = 0;
    int n = smoo_count_matches(d, "the", 1);
    (void)buf;
    (void)longest;
    long rss_open = smoo_rss_kb();
    double t_ins = 0.0;
    uint32_t pos = d->total_len / 2;
    smoo_undo_begin(d);
    for (int i = 0; i < iterations; i++) {
        double a = smoo_now_ms();
        smoo_insert(d, pos, "x", 1);
        pos++;
        t_ins += smoo_now_ms() - a;
    }
    smoo_undo_end(d);
    double t_del = 0.0;
    for (int i = 0; i < iterations; i++) {
        double a = smoo_now_ms();
        smoo_delete(d, pos - 1, 1);
        pos--;
        t_del += smoo_now_ms() - a;
    }
    double t_cnt0 = smoo_now_ms();
    int cnt_n = smoo_count_matches(d, "the piece", 1);
    double t_cnt = smoo_now_ms() - t_cnt0;
    int find_iters = iterations / 10;
    if (find_iters < 5) find_iters = 5;
    double t_find = 0.0;
    for (int i = 0; i < find_iters; i++) {
        double a = smoo_now_ms();
        uint32_t hit = 0;
        smoo_find(d, "the piece", pos, 0, 1, 1, &hit);
        t_find += smoo_now_ms() - a;
    }
    double t_undo = smoo_now_ms();
    int undone = 0;
    while (smoo_undo(d)) undone++;
    t_undo = smoo_now_ms() - t_undo;
    double t_line = smoo_now_ms();
    for (int i = 0; i < 200; i++) smoo_line_of(d, (uint32_t)((i * 7919) % (d->total_len + 1)));
    t_line = smoo_now_ms() - t_line;
    double t_str = smoo_now_ms();
    CPLUS_NULLABLE char *copy = (CPLUS_NULLABLE char *)malloc((size_t)d->total_len + 1);
    if (copy != NULL) smoo_to_string(d, copy, d->total_len + 1);
    t_str = smoo_now_ms() - t_str;
    free(copy);
    long rss_end = smoo_rss_kb();
    printf("{\"file\": \"%s\", \"bytes\": %u, \"lines\": %u, \"matches_the\": %d, ", path, d->total_len, smoo_line_count(d), n);
    printf("\"open_ms\": %.2f, \"insert_us_avg\": %.2f, \"delete_us_avg\": %.2f, \"find_us_avg\": %.2f, ",
           t_load, t_ins * 1000.0 / (iterations > 0 ? iterations : 1), t_del * 1000.0 / (iterations > 0 ? iterations : 1),
           t_find * 1000.0 / (find_iters > 0 ? find_iters : 1));
    printf("\"undo_all_ms\": %.2f, \"undo_levels\": %d, \"line_of_200_ms\": %.3f, \"tostring_ms\": %.2f, \"count_ms\": %.2f, \"count_n\": %d, \"rss_open_kb\": %ld, \"rss_end_kb\": %ld}\n",
           t_undo, undone, t_line, t_str, t_cnt, cnt_n, rss_open, rss_end);
    smoo_doc_free(d);
    return 0;
}

/* ------------------------------------------------------------------ entry */

#include "smoo_ui.cp"

static void smoo_usage(void) {
    printf("smoo — native text editor (C+, SDL3)\n");
    printf("usage: smoo [file ...] [folder]   open the editor\n");
    printf("       smoo --selftest            headless core tests\n");
    printf("       smoo --tree <dir>         headless: list the workspace tree\n");
    printf("       smoo --stats <file>       headless: lines, words, chars\n");
    printf("       smoo --lang <file>        print the detected language\n");
    printf("       smoo --classify <file>    print the highlight styles of the first lines\n");
    printf("       smoo --grep <dir> <word>  headless: search a folder\n");
    printf("       smoo --bench <file> [n]   headless: buffer latency benchmark (JSON)\n");
    printf("       smoo --version\n");
}

static int smoo_grep_dir(const char *dir, const char *word) {
    SmooDirEntry entries[256];
    int n = smoo_dir_list(dir, entries, 256);
    int hits = 0;
    for (int fi = 0; fi < n; fi++) {
        if (entries[fi].is_dir) continue;
        FILE *f = fopen(entries[fi].path, "r");
        if (f == NULL) continue;
        char line[1024];
        int lineno = 0;
        while (fgets(line, sizeof line, f) != NULL) {
            lineno++;
            if (strcasestr(line, word) != NULL) {
                size_t ll = strlen(line);
                while (ll > 0 && (line[ll - 1] == '\n' || line[ll - 1] == '\r')) line[--ll] = '\0';
                printf("%s:%d: %s\n", entries[fi].name, lineno, line);
                hits++;
            }
        }
        fclose(f);
    }
    return hits;
}

static int smoo_classify_cli(const char *path) {
    CPLUS_NULLABLE SmooDoc *d = smoo_doc_from_file(path);
    if (d == NULL) {
        fprintf(stderr, "smoo: cannot open %s\n", path);
        return 1;
    }
    SmooLang lang = smoo_lang_from_path(path);
    int state = 0;
    uint32_t nl = smoo_line_count(d);
    CPLUS_NULLABLE char *line = (CPLUS_NULLABLE char *)malloc(4096);
    CPLUS_NULLABLE uint8_t *styles = (CPLUS_NULLABLE uint8_t *)malloc(4096);
    if (line != NULL && styles != NULL) {
        for (uint32_t l = 0; l < nl && l < 200; l++) {
            uint32_t a = smoo_line_start(d, l);
            uint32_t e = smoo_line_end(d, l);
            uint32_t len = smoo_copy_range(d, a, e - a, line, 4095);
            state = smoo_hl_line(lang, line, (int)len, state, styles, &state);
            printf("%u\t%d\t", l + 1, state);
            for (uint32_t i = 0; i < len; i++) printf("%d", (int)styles[i]);
            printf("\n");
        }
    }
    free(line);
    free(styles);
    smoo_doc_free(d);
    return 0;
}

int main(int argc, char **argv) {
    CPLUS_NULLABLE const char *path = NULL;
    CPLUS_NULLABLE const char *folder = NULL;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--selftest") == 0) {
            const char *r = smoo_selftest_run();
            printf("%s\n", r);
            return strstr(r, "PASS") != NULL ? 0 : 1;
        } else if (strcmp(argv[i], "--version") == 0) {
            printf("smoo 3.0.0 (C+ native editor)\n");
            return 0;
        } else if (strcmp(argv[i], "--tree") == 0 && i + 1 < argc) {
            SmooTreeEntry tree[SMOO_TREE_MAX];
            int n = smoo_tree_build(argv[i + 1], tree, SMOO_TREE_MAX, 6);
            for (int t = 0; t < n; t++) {
                for (int k = 0; k < tree[t].depth; k++) printf("  ");
                printf("%s%s\n", tree[t].name, tree[t].is_dir ? "/" : "");
            }
            return 0;
        } else if (strcmp(argv[i], "--grep") == 0 && i + 2 < argc) {
            return smoo_grep_dir(argv[i + 1], argv[i + 2]) > 0 ? 0 : 1;
        } else if (strcmp(argv[i], "--stats") == 0 && i + 1 < argc) {
            CPLUS_NULLABLE SmooDoc *sd = smoo_doc_from_file(argv[i + 1]);
            if (sd == NULL) {
                fprintf(stderr, "smoo: cannot open %s\n", argv[i + 1]);
                return 1;
            }
            int lines = 0, words = 0, chars = 0;
            smoo_doc_stats(sd, &lines, &words, &chars);
            printf("lines=%d words=%d chars=%d\n", lines, words, chars);
            smoo_doc_free(sd);
            return 0;
        } else if (strcmp(argv[i], "--lang") == 0 && i + 1 < argc) {
            printf("%s\n", smoo_lang_name(smoo_lang_from_path(argv[i + 1])));
            return 0;
        } else if (strcmp(argv[i], "--classify") == 0 && i + 1 < argc) {
            return smoo_classify_cli(argv[i + 1]);
        } else if (strcmp(argv[i], "--bench") == 0 && i + 1 < argc) {
            int iters = i + 2 < argc ? atoi(argv[i + 2]) : 1000;
            return smoo_bench_run(argv[i + 1], iters);
        } else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            smoo_usage();
            return 0;
        } else if (argv[i][0] != '-') {
            if (smoo_path_is_dir(argv[i])) folder = argv[i];
            else path = argv[i];
        }
    }
    smoo_run_gui(path, folder);
    return 0;
}
