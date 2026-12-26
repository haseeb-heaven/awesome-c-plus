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
#include <errno.h>
#include <zlib.h>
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
    d->st_valid = 0;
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
    free((void *)d->scache);
    free((void *)d->scache_low);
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
    d->st_valid = 0;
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
        CPLUS_NULLABLE SmooSnapshot *dead = cur;
        *stack = ns;
        *cap = ncap;
        free((void *)dead);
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

static int smoo_is_space(unsigned char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
}

static void smoo_stats_recompute(SmooDoc *d) {
    uint32_t n = d->total_len;
    CPLUS_NULLABLE char *buf = (CPLUS_NULLABLE char *)malloc((size_t)n + 1);
    if (buf == NULL) return;
    smoo_to_string(d, buf, n + 1);
    int l = 0, w = 0, c = 0;
    smoo_stats_bytes(buf, (size_t)n, &l, &w, &c);
    free(buf);
    d->st_lines = l;
    d->st_words = w;
    d->st_chars = c;
    d->st_valid = 1;
}

void smoo_doc_stats(SmooDoc *d, CPLUS_NULLABLE int *lines, CPLUS_NULLABLE int *words, CPLUS_NULLABLE int *chars) {
    if (!d->st_valid) smoo_stats_recompute(d);
    if (lines != NULL) *lines = d->st_lines;
    if (words != NULL) *words = d->st_words;
    if (chars != NULL) *chars = d->st_chars;
}

/* Incremental stats: only the edited range and its immediate neighbours can
 * change word-start counts, so every keystroke stays O(edited bytes). */
static void smoo_stats_note_insert(SmooDoc *d, uint32_t pos, const char *text, uint32_t len) {
    if (!d->st_valid || len == 0) return;
    int nl = 0;
    for (uint32_t i = 0; i < len; i++) if (text[i] == '\n') nl++;
    int left_space = pos == 0 ? 1 : smoo_is_space((unsigned char)smoo_char_at(d, pos - 1));
    int has_right = pos < d->total_len;
    unsigned char right = has_right ? (unsigned char)smoo_char_at(d, pos) : 0;
    int old_right_start = has_right && !smoo_is_space(right) && left_space;
    int add = 0;
    int prev_space = left_space;
    for (uint32_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)text[i];
        int sp = smoo_is_space(c);
        if (!sp && prev_space) add++;
        prev_space = sp;
    }
    int new_right_start = has_right && !smoo_is_space(right) && prev_space;
    d->st_words += add + new_right_start - old_right_start;
    uint32_t old_total = d->total_len;
    int old_tail = old_total > 0 && smoo_char_at(d, old_total - 1) != '\n';
    uint32_t new_total = old_total + len;
    int new_tail = new_total > 0 && (unsigned char)text[len - 1] != '\n';
    if (pos != old_total) new_tail = old_tail;
    d->st_lines += nl + new_tail - old_tail;
    d->st_chars += (int)len;
}

static void smoo_stats_note_delete(SmooDoc *d, uint32_t pos, uint32_t len) {
    if (!d->st_valid || len == 0) return;
    CPLUS_NULLABLE char *removed = (CPLUS_NULLABLE char *)malloc((size_t)len + 1);
    if (removed == NULL) {
        d->st_valid = 0;
        return;
    }
    smoo_copy_range(d, pos, len, removed, len + 1);
    int nl = 0;
    for (uint32_t i = 0; i < len; i++) if (removed[i] == '\n') nl++;
    int left_space = pos == 0 ? 1 : smoo_is_space((unsigned char)smoo_char_at(d, pos - 1));
    int has_right = pos + len < d->total_len;
    unsigned char right = has_right ? (unsigned char)smoo_char_at(d, pos + len) : 0;
    int removed_starts = 0;
    int prev_space = left_space;
    for (uint32_t i = 0; i < len; i++) {
        int sp = smoo_is_space((unsigned char)removed[i]);
        if (!sp && prev_space) removed_starts++;
        prev_space = sp;
    }
    int old_right_start = has_right && !smoo_is_space(right) && prev_space;
    int new_right_start = has_right && !smoo_is_space(right) && left_space;
    d->st_words += new_right_start - old_right_start - removed_starts;
    uint32_t old_total = d->total_len;
    int old_tail = old_total > 0 && smoo_char_at(d, old_total - 1) != '\n';
    uint32_t new_total = old_total - len;
    unsigned char new_last = 0;
    if (new_total > 0) {
        if (pos + len == old_total) new_last = pos > 0 ? (unsigned char)smoo_char_at(d, pos - 1) : 0;
        else new_last = (unsigned char)smoo_char_at(d, old_total - 1);
    }
    int new_tail = new_total > 0 && new_last != '\n';
    d->st_lines += (new_tail - old_tail) - nl;
    d->st_chars -= (int)len;
    free(removed);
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
    smoo_stats_note_insert(d, pos, text, len);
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
    smoo_stats_note_delete(d, pos, len);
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
    d->st_valid = 0;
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
    memset(&p, 0, sizeof p);
    p.start = 0;
    memcpy((char *)&p + offsetof(SmooPiece, len), &w, sizeof(uint32_t));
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

int smoo_path_writable(const char *path) {
    if (path == NULL || path[0] == '\0') return 0;
    struct stat st;
    if (stat(path, &st) != 0) return 1;
    if (S_ISDIR(st.st_mode)) return 0;
    return access(path, W_OK) == 0;
}

/* Copy an existing file to its backup ("<path>~"). Best effort. */
static int smoo_copy_file_backup(const char *path) {
    char bak[SMOO_PATH_MAX + 2];
    if (strlen(path) + 2 > sizeof bak) return 0;
    snprintf(bak, sizeof bak, "%s~", path);
    int in = open(path, O_RDONLY);
    if (in < 0) return 0;
    struct stat st;
    mode_t mode = 0644;
    if (fstat(in, &st) == 0) mode = st.st_mode & 0777;
    int out = open(bak, O_WRONLY | O_CREAT | O_TRUNC, mode);
    if (out < 0) {
        close(in);
        return 0;
    }
    char buf[65536];
    int ok = 1;
    for (;;) {
        ssize_t r = read(in, buf, sizeof buf);
        if (r < 0) {
            ok = 0;
            break;
        }
        if (r == 0) break;
        if (!smoo_fd_write_all(out, buf, (size_t)r)) {
            ok = 0;
            break;
        }
    }
    if (close(out) != 0) ok = 0;
    close(in);
    return ok;
}

static const char *smoo_errno_msg(int e) {
    if (e == EACCES || e == EPERM) return "permission denied";
    if (e == ENOENT) return "no such file or directory";
    if (e == ENOTDIR) return "not a directory";
    if (e == EISDIR) return "is a directory";
    if (e == ENOSPC) return "no space left on device";
    if (e == EROFS) return "read-only file system";
    if (e == ENAMETOOLONG) return "file name too long";
    return "I/O error";
}

static void smoo_set_err(CPLUS_NULLABLE char *err, int errcap, const char *msg) {
    if (err != NULL && errcap > 0) snprintf(err, (size_t)errcap, "%s", msg != NULL ? msg : "unknown error");
}

int smoo_doc_save_file_ex(const SmooDoc *d, const char *path, int backup, CPLUS_NULLABLE char *err, int errcap) {
    if (d == NULL || path == NULL || path[0] == '\0') {
        smoo_set_err(err, errcap, "invalid path");
        return 0;
    }
    struct stat st;
    int exists = stat(path, &st) == 0;
    if (exists && S_ISDIR(st.st_mode)) {
        smoo_set_err(err, errcap, "is a directory");
        return 0;
    }
    if (exists && access(path, W_OK) != 0) {
        smoo_set_err(err, errcap, smoo_errno_msg(errno));
        return 0;
    }
    char parent[SMOO_PATH_MAX];
    smoo_parent_dir(path, parent, (int)sizeof parent);
    if (parent[0] != '\0') {
        struct stat pst;
        if (stat(parent, &pst) != 0) {
            smoo_set_err(err, errcap, "no such directory");
            return 0;
        }
        if (!S_ISDIR(pst.st_mode)) {
            smoo_set_err(err, errcap, "not a directory");
            return 0;
        }
    }
    if (backup && exists) smoo_copy_file_backup(path);

    mode_t mode = exists ? (st.st_mode & 0777) : 0644;
    char tmp[SMOO_PATH_MAX + 64];
    if (strlen(path) + 32 > sizeof tmp) {
        smoo_set_err(err, errcap, "path too long");
        return 0;
    }
    snprintf(tmp, sizeof tmp, "%s.smoo.tmp.%ld", path, (long)getpid());
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, mode);
    if (fd < 0) {
        smoo_set_err(err, errcap, smoo_errno_msg(errno));
        return 0;
    }
    int crlf = d->eol == SMOO_EOL_CRLF;
    CPLUS_NULLABLE char *buf = (CPLUS_NULLABLE char *)malloc(SMOO_ADD_CHUNK * 2 + 8);
    if (buf == NULL) {
        close(fd);
        unlink(tmp);
        smoo_set_err(err, errcap, "out of memory");
        return 0;
    }
    int ok = 1;
    int saved_errno = 0;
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
            if (!smoo_fd_write_all(fd, buf, out)) { ok = 0; saved_errno = errno; }
        } else {
            if (!smoo_fd_write_all(fd, buf, n)) { ok = 0; saved_errno = errno; }
        }
        pos += n;
    }
    free(buf);
    if (ok && fchmod(fd, mode) != 0) { ok = 0; saved_errno = errno; }
    if (ok && fsync(fd) != 0) { ok = 0; saved_errno = errno; }
    if (close(fd) != 0 && ok) { ok = 0; saved_errno = errno; }
    if (!ok) {
        unlink(tmp);
        smoo_set_err(err, errcap, saved_errno != 0 ? smoo_errno_msg(saved_errno) : "write failed");
        return 0;
    }
    if (rename(tmp, path) != 0) {
        saved_errno = errno;
        unlink(tmp);
        smoo_set_err(err, errcap, smoo_errno_msg(saved_errno));
        return 0;
    }
    char dir[SMOO_PATH_MAX];
    if (parent[0] == '\0') snprintf(dir, sizeof dir, ".");
    else snprintf(dir, sizeof dir, "%s", parent);
    int dfd = open(dir, O_RDONLY);
    if (dfd >= 0) {
        (void)fsync(dfd);
        close(dfd);
    }
    return 1;
}

int smoo_doc_save_file(const SmooDoc *d, const char *path) {
    return smoo_doc_save_file_ex(d, path, 1, NULL, 0);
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

static CPLUS_NULLABLE char *smoo_lower_dup(const char *s, uint32_t n);

/* Cached flat copy of the document (invalidated by version). Repeated find
 * queries on a large file avoid rebuilding the same buffer each keystroke. */
static CPLUS_NULLABLE const char *smoo_cache_raw(const SmooDoc *d, CPLUS_NULLABLE uint32_t *out_len) {
    SmooDoc *m = (SmooDoc *)d;
    if (!m->scache_valid || m->scache_ver != m->version || m->scache == NULL) {
        uint32_t n = m->total_len;
        CPLUS_NULLABLE char *buf = (CPLUS_NULLABLE char *)malloc((size_t)n + 1);
        if (buf == NULL) return NULL;
        smoo_to_string(m, buf, n + 1);
        free((void *)m->scache);
        m->scache = buf;
        m->scache_len = n;
        m->scache_ver = m->version;
        m->scache_valid = 1;
        m->scache_low_valid = 0;
    }
    if (out_len != NULL) *out_len = m->scache_len;
    return m->scache;
}

static CPLUS_NULLABLE const char *smoo_cache_lower(const SmooDoc *d, CPLUS_NULLABLE uint32_t *out_len) {
    const char *raw = smoo_cache_raw(d, out_len);
    if (raw == NULL) return NULL;
    SmooDoc *m = (SmooDoc *)d;
    if (!m->scache_low_valid || m->scache_low == NULL) {
        CPLUS_NULLABLE char *low = smoo_lower_dup(raw, m->scache_len);
        if (low == NULL) return raw;
        free((void *)m->scache_low);
        m->scache_low = low;
        m->scache_low_ver = m->version;
        m->scache_low_valid = 1;
    }
    return m->scache_low;
}

static CPLUS_NULLABLE char *smoo_lower_dup(const char *s, uint32_t n) {
    CPLUS_NULLABLE char *out = (CPLUS_NULLABLE char *)malloc((size_t)n + 1);
    if (out == NULL) return NULL;
    for (uint32_t i = 0; i < n; i++) {
        char c = s[i];
        if (c >= 'A' && c <= 'Z') out[i] = (char)(c + 32);
        else out[i] = c;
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
    const char *buf = smoo_cache_raw(d, &n);
    if (buf == NULL) return 0;
    if (ql > (size_t)n) return 0;
    int total = 0;
    uint32_t first = 0;
    uint32_t last = 0;
    int have_first = 0;
    int have_pick = 0;
    uint32_t pick = 0;
    int pick_index = 0;
    const char *hay = buf;
    CPLUS_NULLABLE char *qn = NULL;
    const char *needle = q;
    if (ignore_case) {
        hay = smoo_cache_lower(d, &n);
        qn = smoo_lower_query(q, ql);
        if (hay != NULL && qn != NULL) needle = qn;
        else {
            hay = buf;
            needle = q;
        }
    }
    const char *p = hay;
    const char *hend = (const char *)((uintptr_t)hay + (uintptr_t)n);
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
    free(qn);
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
    const char *buf = smoo_cache_raw(d, &n);
    if (buf == NULL) return 0;
    int total = 0;
    const char *hay = buf;
    CPLUS_NULLABLE char *qn = NULL;
    const char *needle = q;
    if (ignore_case) {
        hay = smoo_cache_lower(d, &n);
        qn = smoo_lower_query(q, ql);
        if (hay != NULL && qn != NULL) needle = qn;
        else {
            hay = buf;
            needle = q;
        }
    }
    const char *p = hay;
    const char *hend = (const char *)((uintptr_t)hay + (uintptr_t)n);
    while (p < hend) {
        const char *f = smoo_search_next(p, hend, needle, ql);
        if (f == NULL) break;
        total++;
        p = f + 1;
    }
    free(qn);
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
    const char *buf = smoo_cache_raw(d, &n);
    if (buf == NULL) return 0;
    uint32_t cap = 64;
    uint32_t cnt = 0;
    CPLUS_NULLABLE uint32_t *hits = (CPLUS_NULLABLE uint32_t *)malloc((size_t)cap * sizeof(uint32_t));
    if (hits == NULL) return 0;
    {
        const char *hay = buf;
        CPLUS_NULLABLE char *qn = NULL;
        const char *needle = q;
        if (ignore_case) {
            hay = smoo_cache_lower(d, &n);
            qn = smoo_lower_query(q, ql);
            if (hay != NULL && qn != NULL) needle = qn;
            else {
                hay = buf;
                needle = q;
            }
        }
        const char *p = hay;
        const char *hend = (const char *)((uintptr_t)hay + (uintptr_t)n);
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
        free(qn);
    }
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

/* ------------------------------------------------------------ regex engine */
/* A compact Thompson-style regex compiler and backtracking VM:
 *    literals  .  ^  $  [classes] [^...]  \d \w \s \D \W \S  \n \t
 *    * + ?  {m} {m,} {m,n} are not expanded (use * + ?)   (ab|cd) groups
 * Capturing groups are available in replacements as $1..$9 (or \1..\9),
 * $& / $0 is the whole match. */

#define SMOO_RE_MAX_INST 2048
#define SMOO_RE_MAX_NODES 512
#define SMOO_RE_MAX_GROUPS 9
#define SMOO_RE_MAX_STEPS 4000000

enum {
    RE_N_EMPTY = 0, RE_N_CHAR, RE_N_ANY, RE_N_CLASS, RE_N_BOL, RE_N_EOL,
    RE_N_CAT, RE_N_ALT, RE_N_STAR, RE_N_PLUS, RE_N_OPT, RE_N_GROUP
};

typedef struct ReNode {
    int type;
    int left;
    int right;
    unsigned char ch;
    unsigned char negate;
    unsigned char cls[32];
    int group;
} ReNode;

typedef struct {
    ReNode nodes[SMOO_RE_MAX_NODES];
    int nnodes;
    int ngroups;
    int err;
    const char *p;
    const char *end;
} ReParser;

enum {
    REI_CHAR = 1, REI_ANY, REI_CLASS, REI_BOL, REI_EOL, REI_SPLIT, REI_JMP, REI_SAVE, REI_MATCH
};

typedef struct {
    uint8_t op;
    uint8_t icase;
    uint16_t a;
    uint16_t b;
    uint32_t ch;
    uint8_t cls[32];
} ReInst;

typedef struct {
    ReInst code[SMOO_RE_MAX_INST];
    int n;
    int ngroups;
    int err;
    int icase;
} ReProg;

static int re_lower(int c) {
    return (c >= 'A' && c <= 'Z') ? c + 32 : c;
}

static int re_node_new(ReParser *ps, int type) {
    if (ps->nnodes >= SMOO_RE_MAX_NODES) {
        ps->err = 1;
        return -1;
    }
    int i = ps->nnodes++;
    memset(&ps->nodes[i], 0, sizeof(ReNode));
    ps->nodes[i].type = type;
    ps->nodes[i].left = -1;
    ps->nodes[i].right = -1;
    return i;
}

static void re_class_add(ReNode *n, unsigned char c) {
    n->cls[c >> 3] |= (unsigned char)(1u << (c & 7));
}

static void re_class_range(ReNode *n, int a, int b) {
    for (int c = a; c <= b && c <= 255; c++) re_class_add(n, (unsigned char)c);
}

static void re_class_escape(ReNode *n, char e) {
    switch (e) {
        case 'd': re_class_range(n, '0', '9'); break;
        case 'D':
            for (int c = 0; c < 256; c++) if (!(c >= '0' && c <= '9')) re_class_add(n, (unsigned char)c);
            break;
        case 'w':
            re_class_range(n, 'a', 'z');
            re_class_range(n, 'A', 'Z');
            re_class_range(n, '0', '9');
            re_class_add(n, '_');
            break;
        case 'W':
            for (int c = 0; c < 256; c++) {
                int w = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
                if (!w) re_class_add(n, (unsigned char)c);
            }
            break;
        case 's':
            re_class_add(n, ' ');
            re_class_add(n, '\t');
            re_class_add(n, '\n');
            re_class_add(n, '\r');
            re_class_add(n, '\f');
            re_class_add(n, '\v');
            break;
        case 'S':
            for (int c = 0; c < 256; c++) {
                int s = c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
                if (!s) re_class_add(n, (unsigned char)c);
            }
            break;
        default: break;
    }
}

static int re_is_class_escape(char e) {
    return e == 'd' || e == 'D' || e == 'w' || e == 'W' || e == 's' || e == 'S';
}

static int re_escape_char(char e) {
    switch (e) {
        case 'n': return '\n';
        case 't': return '\t';
        case 'r': return '\r';
        case 'f': return '\f';
        case 'v': return '\v';
        case '0': return '\0';
        default: return (int)(unsigned char)e;
    }
}

static int re_parse_alt(ReParser *ps);

static int re_parse_class(ReParser *ps) {
    int idx = re_node_new(ps, RE_N_CLASS);
    if (idx < 0) return -1;
    ReNode *n = &ps->nodes[idx];
    if (ps->p < ps->end && *ps->p == '^') {
        n->negate = 1;
        ps->p++;
    }
    int first = 1;
    while (ps->p < ps->end) {
        char c = *ps->p;
        if (c == ']' && !first) {
            ps->p++;
            return idx;
        }
        first = 0;
        ps->p++;
        if (c == '\\' && ps->p < ps->end) {
            char e = *ps->p++;
            if (re_is_class_escape(e)) {
                re_class_escape(n, e);
                continue;
            }
            c = (char)re_escape_char(e);
        }
        if (ps->p + 1 < ps->end && *ps->p == '-' && ps->p[1] != ']') {
            ps->p++;
            char e2 = *ps->p++;
            if (e2 == '\\' && ps->p < ps->end) e2 = (char)re_escape_char(*ps->p++);
            int lo = (unsigned char)c;
            int hi = (unsigned char)e2;
            if (hi < lo) hi = lo;
            re_class_range(n, lo, hi);
        } else {
            re_class_add(n, (unsigned char)c);
        }
    }
    ps->err = 1;
    return -1;
}

static int re_parse_atom(ReParser *ps) {
    if (ps->p >= ps->end) return -2;
    char c = *ps->p;
    if (c == '(') {
        ps->p++;
        if (ps->p < ps->end && *ps->p == '?' && ps->p + 1 < ps->end && ps->p[1] == ':') {
            ps->p += 2;
            int inner = re_parse_alt(ps);
            if (ps->err) return -1;
            if (ps->p >= ps->end || *ps->p != ')') {
                ps->err = 1;
                return -1;
            }
            ps->p++;
            return inner;
        }
        ps->ngroups++;
        if (ps->ngroups > SMOO_RE_MAX_GROUPS) {
            ps->err = 1;
            return -1;
        }
        int gnum = ps->ngroups;
        int inner = re_parse_alt(ps);
        if (ps->err) return -1;
        if (ps->p >= ps->end || *ps->p != ')') {
            ps->err = 1;
            return -1;
        }
        ps->p++;
        int g = re_node_new(ps, RE_N_GROUP);
        if (g < 0) return -1;
        ps->nodes[g].left = inner;
        ps->nodes[g].group = gnum;
        return g;
    }
    if (c == '[') {
        ps->p++;
        return re_parse_class(ps);
    }
    if (c == '.') {
        ps->p++;
        return re_node_new(ps, RE_N_ANY);
    }
    if (c == '^') {
        ps->p++;
        return re_node_new(ps, RE_N_BOL);
    }
    if (c == '$') {
        ps->p++;
        return re_node_new(ps, RE_N_EOL);
    }
    if (c == '\\') {
        ps->p++;
        if (ps->p >= ps->end) {
            ps->err = 1;
            return -1;
        }
        char e = *ps->p++;
        if (re_is_class_escape(e)) {
            int cls = re_node_new(ps, RE_N_CLASS);
            if (cls < 0) return -1;
            re_class_escape(&ps->nodes[cls], e);
            return cls;
        }
        int ch = re_node_new(ps, RE_N_CHAR);
        if (ch < 0) return -1;
        ps->nodes[ch].ch = (unsigned char)re_escape_char(e);
        return ch;
    }
    if (c == '*' || c == '+' || c == '?' || c == ')') return -2;
    ps->p++;
    int n = re_node_new(ps, RE_N_CHAR);
    if (n < 0) return -1;
    ps->nodes[n].ch = (unsigned char)c;
    return n;
}

static int re_parse_repeat(ReParser *ps) {
    int atom = re_parse_atom(ps);
    if (atom == -2) return -2;
    if (atom < 0) return -1;
    while (ps->p < ps->end) {
        char c = *ps->p;
        if (c != '*' && c != '+' && c != '?') break;
        ps->p++;
        if (ps->p < ps->end && *ps->p == '?') ps->p++; /* lazy modifier */
        int type = c == '*' ? RE_N_STAR : (c == '+' ? RE_N_PLUS : RE_N_OPT);
        int n = re_node_new(ps, type);
        if (n < 0) return -1;
        ps->nodes[n].left = atom;
        atom = n;
    }
    return atom;
}

static int re_parse_concat(ReParser *ps) {
    int cat = -1;
    for (;;) {
        if (ps->p >= ps->end) break;
        if (*ps->p == '|' || *ps->p == ')') break;
        int atom = re_parse_repeat(ps);
        if (ps->err) return -1;
        if (atom == -2) {
            ps->err = 1;
            return -1;
        }
        if (cat < 0) {
            cat = atom;
        } else {
            int n = re_node_new(ps, RE_N_CAT);
            if (n < 0) return -1;
            ps->nodes[n].left = cat;
            ps->nodes[n].right = atom;
            cat = n;
        }
    }
    if (cat < 0) cat = re_node_new(ps, RE_N_EMPTY);
    return cat;
}

static int re_parse_alt(ReParser *ps) {
    int left = re_parse_concat(ps);
    if (ps->err || left < 0) return -1;
    while (ps->p < ps->end && *ps->p == '|') {
        ps->p++;
        int right = re_parse_concat(ps);
        if (ps->err || right < 0) return -1;
        int n = re_node_new(ps, RE_N_ALT);
        if (n < 0) return -1;
        ps->nodes[n].left = left;
        ps->nodes[n].right = right;
        left = n;
    }
    return left;
}

static int re_emit(ReProg *pr, int op, int a, int b, uint32_t ch) {
    if (pr->n >= SMOO_RE_MAX_INST) {
        pr->err = 1;
        return -1;
    }
    int i = pr->n++;
    memset(&pr->code[i], 0, sizeof(ReInst));
    pr->code[i].op = (uint8_t)op;
    pr->code[i].a = (uint16_t)a;
    pr->code[i].b = (uint16_t)b;
    pr->code[i].ch = ch;
    pr->code[i].icase = (uint8_t)pr->icase;
    return i;
}

static ReNode *re_compiling_node(ReParser *ps, int idx) {
    return &ps->nodes[idx];
}

static int re_compile_node(ReProg *pr, ReParser *ps, int idx);

static int re_compile_a(ReProg *pr, ReParser *ps, int idx) {
    if (ps->err) return 0;
    if (idx < 0) {
        ps->err = 1;
        return 0;
    }
    return re_compile_node(pr, ps, idx);
}

static int re_compile_node(ReProg *pr, ReParser *ps, int idx) {
    ReNode *n = re_compiling_node(ps, idx);
    switch (n->type) {
        case RE_N_EMPTY: return 0;
        case RE_N_CHAR: re_emit(pr, REI_CHAR, 0, 0, n->ch); break;
        case RE_N_ANY: re_emit(pr, REI_ANY, 0, 0, 0); break;
        case RE_N_CLASS: {
            int i = re_emit(pr, REI_CLASS, n->negate, 0, 0);
            if (i >= 0) memcpy(pr->code[i].cls, n->cls, 32);
            break;
        }
        case RE_N_BOL: re_emit(pr, REI_BOL, 0, 0, 0); break;
        case RE_N_EOL: re_emit(pr, REI_EOL, 0, 0, 0); break;
        case RE_N_CAT:
            re_compile_a(pr, ps, n->left);
            re_compile_a(pr, ps, n->right);
            break;
        case RE_N_ALT: {
            int sp = re_emit(pr, REI_SPLIT, 0, 0, 0);
            if (sp >= 0) pr->code[sp].a = (uint16_t)pr->n;
            int l = n->left;
            int r = n->right;
            re_compile_a(pr, ps, l);
            int jp = re_emit(pr, REI_JMP, 0, 0, 0);
            if (sp >= 0) pr->code[sp].b = (uint16_t)pr->n;
            re_compile_a(pr, ps, r);
            if (jp >= 0) pr->code[jp].a = (uint16_t)pr->n;
            break;
        }
        case RE_N_STAR: {
            int sp = re_emit(pr, REI_SPLIT, 0, 0, 0);
            if (sp >= 0) pr->code[sp].a = (uint16_t)pr->n;
            int l = n->left;
            re_compile_a(pr, ps, l);
            int jp = re_emit(pr, REI_JMP, 0, 0, 0);
            if (jp >= 0) pr->code[jp].a = (uint16_t)sp;
            if (sp >= 0) pr->code[sp].b = (uint16_t)pr->n;
            break;
        }
        case RE_N_PLUS: {
            int l1 = pr->n;
            int l = n->left;
            re_compile_a(pr, ps, l);
            int sp = re_emit(pr, REI_SPLIT, 0, 0, 0);
            if (sp >= 0) {
                pr->code[sp].a = (uint16_t)l1;
                pr->code[sp].b = (uint16_t)pr->n;
            }
            break;
        }
        case RE_N_OPT: {
            int sp = re_emit(pr, REI_SPLIT, 0, 0, 0);
            int l = n->left;
            if (sp >= 0) pr->code[sp].a = (uint16_t)pr->n;
            re_compile_a(pr, ps, l);
            if (sp >= 0) pr->code[sp].b = (uint16_t)pr->n;
            break;
        }
        case RE_N_GROUP: {
            int g = n->group;
            int l = n->left;
            re_emit(pr, REI_SAVE, 2 * g, 0, 0);
            re_compile_a(pr, ps, l);
            re_emit(pr, REI_SAVE, 2 * g + 1, 0, 0);
            break;
        }
        default: break;
    }
    return 0;
}

static int re_compile(ReProg *pr, const char *pattern, int icase) {
    memset(pr, 0, sizeof(ReProg));
    pr->icase = icase;
    ReParser ps;
    memset(&ps, 0, sizeof ps);
    ps.p = pattern;
    ps.end = pattern + strlen(pattern);
    int root = re_parse_alt(&ps);
    if (ps.err || root < 0 || ps.p != ps.end) {
        pr->err = 1;
        return 0;
    }
    pr->ngroups = ps.ngroups;
    re_emit(pr, REI_SAVE, 0, 0, 0);
    re_compile_node(pr, &ps, root);
    re_emit(pr, REI_SAVE, 1, 0, 0);
    re_emit(pr, REI_MATCH, 0, 0, 0);
    if (ps.err || pr->err) return 0;
    return 1;
}

static int re_exec(const ReProg *pr, int pc, const char *text, int tlen, int pos, int *saves, int *steps) {
    if (pc < 0 || pc >= pr->n) return 0;
    if (++(*steps) > SMOO_RE_MAX_STEPS) return -1;
    const ReInst *in = &pr->code[pc];
    switch (in->op) {
        case REI_CHAR: {
            if (pos >= tlen) return 0;
            int c = (unsigned char)text[pos];
            int want = (int)(in->ch & 0xFF);
            if (pr->icase) {
                c = re_lower(c);
                want = re_lower(want);
            }
            if (c != want) return 0;
            return re_exec(pr, pc + 1, text, tlen, pos + 1, saves, steps);
        }
        case REI_ANY: {
            if (pos >= tlen) return 0;
            if (text[pos] == '\n') return 0;
            return re_exec(pr, pc + 1, text, tlen, pos + 1, saves, steps);
        }
        case REI_CLASS: {
            if (pos >= tlen) return 0;
            int c = (unsigned char)text[pos];
            int hit = (in->cls[c >> 3] >> (c & 7)) & 1;
            if (!hit && pr->icase) {
                int lc = re_lower(c);
                int uc = (c >= 'a' && c <= 'z') ? c - 32 : c;
                hit = ((in->cls[lc >> 3] >> (lc & 7)) & 1) || ((in->cls[uc >> 3] >> (uc & 7)) & 1);
            }
            if (in->a != 0) hit = !hit;
            if (!hit) return 0;
            return re_exec(pr, pc + 1, text, tlen, pos + 1, saves, steps);
        }
        case REI_BOL:
            if (!(pos == 0 || text[pos - 1] == '\n')) return 0;
            return re_exec(pr, pc + 1, text, tlen, pos, saves, steps);
        case REI_EOL:
            if (!(pos == tlen || text[pos] == '\n')) return 0;
            return re_exec(pr, pc + 1, text, tlen, pos, saves, steps);
        case REI_SPLIT: {
            int r = re_exec(pr, in->a, text, tlen, pos, saves, steps);
            if (r != 0) return r;
            return re_exec(pr, in->b, text, tlen, pos, saves, steps);
        }
        case REI_JMP:
            return re_exec(pr, in->a, text, tlen, pos, saves, steps);
        case REI_SAVE: {
            int slot = in->a;
            if (slot > 19) return 0;
            int old = saves[slot];
            saves[slot] = pos;
            int r = re_exec(pr, pc + 1, text, tlen, pos, saves, steps);
            if (r != 0) return r;
            saves[slot] = old;
            return 0;
        }
        case REI_MATCH:
            return 1;
        default:
            return 0;
    }
}

static int re_match_at(const ReProg *pr, const char *text, int tlen, int start, int *saves) {
    for (int i = 0; i < 20; i++) saves[i] = -1;
    int steps = 0;
    int r = re_exec(pr, 0, text, tlen, start, saves, &steps);
    if (r != 1) return 0;
    if (saves[0] < 0 || saves[1] < 0 || saves[1] < saves[0]) return 0;
    return 1;
}

typedef struct {
    uint32_t pos;
    uint32_t len;
} ReHit;

/* Scan non-overlapping matches over the whole text. If `hits` is NULL only
 * counts; returns number of matches. */
static int re_scan_all(const ReProg *pr, const char *text, int tlen, CPLUS_NULLABLE ReHit *hits, int max_hits) {
    int count = 0;
    int s = 0;
    int saves[20];
    while (s <= tlen) {
        if (!re_match_at(pr, text, tlen, s, saves)) {
            s++;
            continue;
        }
        int e = saves[1];
        if (hits != NULL && count < max_hits) {
            hits[count].pos = (uint32_t)saves[0];
            hits[count].len = (uint32_t)(e - saves[0]);
        }
        count++;
        if (count >= max_hits) break;
        s = e > s ? e : s + 1;
    }
    return count;
}

int smoo_regex_valid(const char *pattern) {
    if (pattern == NULL || pattern[0] == '\0') return 0;
    ReProg pr;
    return re_compile(&pr, pattern, 0);
}

int smoo_regex_count(const SmooDoc *d, const char *pattern, int icase) {
    if (pattern == NULL || pattern[0] == '\0') return 0;
    ReProg pr;
    if (!re_compile(&pr, pattern, icase)) return 0;
    uint32_t n = 0;
    const char *buf = smoo_cache_raw(d, &n);
    if (buf == NULL) return 0;
    return re_scan_all(&pr, buf, (int)n, NULL, 2000000);
}

int smoo_regex_find_from(const SmooDoc *d, const char *pattern, uint32_t from, int backward, int wrap, int icase, CPLUS_NULLABLE SmooRegexMatch *out) {
    if (pattern == NULL || pattern[0] == '\0') return 0;
    ReProg pr;
    if (!re_compile(&pr, pattern, icase)) return 0;
    uint32_t n = 0;
    const char *buf = smoo_cache_raw(d, &n);
    if (buf == NULL) return 0;
    int cap = 128;
    int cnt = 0;
    CPLUS_NULLABLE ReHit *hits = (CPLUS_NULLABLE ReHit *)malloc((size_t)cap * sizeof(ReHit));
    if (hits == NULL) return 0;
    /* collect all non-overlapping matches (bounded memory: grow as needed) */
    int saves[20];
    int s = 0;
    int pick = -1;
    while (s <= (int)n) {
        if (!re_match_at(&pr, buf, (int)n, s, saves)) {
            s++;
            continue;
        }
        int e = saves[1];
        if (cnt >= cap) {
            int ncap = cap * 2;
            CPLUS_NULLABLE ReHit *nh = (CPLUS_NULLABLE ReHit *)realloc((void *)hits, (size_t)ncap * sizeof(ReHit));
            if (nh == NULL) break;
            hits = nh;
            cap = ncap;
        }
        hits[cnt].pos = (uint32_t)saves[0];
        hits[cnt].len = (uint32_t)(e - saves[0]);
        if (!backward) {
            if (pick < 0 && (int)hits[cnt].pos >= (int)from) pick = cnt;
        } else {
            if ((int)hits[cnt].pos < (int)from) pick = cnt;
        }
        cnt++;
        s = e > s ? e : s + 1;
        if (cnt > 4000000) break;
    }
    int total = cnt;
    if (total == 0) {
        free(hits);
        return 0;
    }
    if (pick < 0) {
        if (!wrap) {
            free(hits);
            return 0;
        }
        pick = backward ? total - 1 : 0;
    }
    uint32_t ppos = hits[pick].pos;
    uint32_t plen = hits[pick].len;
    free(hits);
    if (out != NULL) {
        memset(out, 0, sizeof *out);
        int okm = re_match_at(&pr, buf, (int)n, (int)ppos, saves);
        if (!okm) return 0;
        out->pos = ppos;
        out->len = plen;
        out->index = pick + 1;
        out->total = total;
        out->ngroups = pr.ngroups;
        out->gpos[0] = ppos;
        out->glen[0] = plen;
        for (int g = 1; g <= pr.ngroups && g <= 9; g++) {
            int a = saves[2 * g];
            int b = saves[2 * g + 1];
            if (a >= 0 && b >= a) {
                out->gpos[g] = (uint32_t)a;
                out->glen[g] = (uint32_t)(b - a);
            } else {
                out->gpos[g] = 0;
                out->glen[g] = 0;
            }
        }
    }
    return 1;
}

typedef struct {
    CPLUS_NULLABLE char *buf;
    size_t len;
    size_t cap;
    int err;
} ReBuf;

static void rebuf_reserve(ReBuf *b, size_t add) {
    if (b->err) return;
    if (b->len + add + 1 <= b->cap) return;
    size_t cap = b->cap == 0 ? 256 : b->cap;
    while (cap < b->len + add + 1) cap *= 2;
    CPLUS_NULLABLE char *nb = (CPLUS_NULLABLE char *)realloc((void *)b->buf, cap);
    if (nb == NULL) {
        b->err = 1;
        return;
    }
    b->buf = nb;
    b->cap = cap;
}

static void rebuf_add(ReBuf *b, const char *s, size_t n) {
    rebuf_reserve(b, n);
    if (b->err) return;
    memcpy(b->buf + b->len, s, n);
    b->len += n;
    b->buf[b->len] = '\0';
}

static void rebuf_addc(ReBuf *b, char c) {
    rebuf_reserve(b, 1);
    if (b->err) return;
    b->buf[b->len++] = c;
    b->buf[b->len] = '\0';
}

static void re_expand_replacement(ReBuf *out, const char *repl, const int *saves, const char *text) {
    for (size_t i = 0; repl[i] != '\0'; i++) {
        char c = repl[i];
        int group = -1;
        if (c == '\\' && repl[i + 1] != '\0') {
            char e = repl[++i];
            if (e == 'n') { rebuf_addc(out, '\n'); continue; }
            if (e == 't') { rebuf_addc(out, '\t'); continue; }
            if (e == '\\') { rebuf_addc(out, '\\'); continue; }
            if (e >= '0' && e <= '9') group = e - '0';
            else { rebuf_addc(out, e); continue; }
        } else if (c == '$' && repl[i + 1] != '\0') {
            char e = repl[i + 1];
            if (e == '$') { rebuf_addc(out, '$'); i++; continue; }
            if (e == '&') { i++; group = 0; }
            else if (e >= '0' && e <= '9') { i++; group = e - '0'; }
            else { rebuf_addc(out, '$'); continue; }
        } else {
            rebuf_addc(out, c);
            continue;
        }
        int a = saves[2 * group];
        int b = saves[2 * group + 1];
        if (group >= 0 && group <= 9 && a >= 0 && b >= a) rebuf_add(out, text + a, (size_t)(b - a));
    }
}

static CPLUS_NULLABLE char *re_expand_alloc(const char *repl, const int *saves, const char *text, size_t *out_len) {
    ReBuf b;
    memset(&b, 0, sizeof b);
    re_expand_replacement(&b, repl, saves, text);
    if (b.err) {
        free(b.buf);
        return NULL;
    }
    if (b.buf == NULL) {
        b.buf = (CPLUS_NULLABLE char *)malloc(1);
        if (b.buf != NULL) b.buf[0] = '\0';
    }
    if (out_len != NULL) *out_len = b.len;
    size_t blen = b.len;
    CPLUS_NULLABLE char *out_buf = (CPLUS_NULLABLE char *)malloc(blen + 1);
    if (out_buf == NULL) {
        free(b.buf);
        return NULL;
    }
    if (b.buf != NULL && blen > 0) memcpy(out_buf, b.buf, blen);
    out_buf[blen] = '\0';
    free(b.buf);
    return out_buf;
}

int smoo_regex_replace_one(SmooDoc *d, uint32_t pos, const char *pattern, const char *repl, int icase) {
    if (pattern == NULL || pattern[0] == '\0') return 0;
    ReProg pr;
    if (!re_compile(&pr, pattern, icase)) return 0;
    uint32_t n = 0;
    const char *buf = smoo_cache_raw(d, &n);
    if (buf == NULL || pos > n) return 0;
    int saves[20];
    if (!re_match_at(&pr, buf, (int)n, (int)pos, saves)) return 0;
    if ((uint32_t)saves[0] != pos) return 0;
    size_t rlen = 0;
    CPLUS_NULLABLE char *expanded = re_expand_alloc(repl, saves, buf, &rlen);
    if (expanded == NULL) return 0;
    uint32_t mlen = (uint32_t)(saves[1] - saves[0]);
    int ok = smoo_replace_at(d, pos, mlen, expanded, (uint32_t)rlen);
    free(expanded);
    return ok;
}

int smoo_regex_replace_all(SmooDoc *d, const char *pattern, const char *repl, int icase) {
    if (pattern == NULL || pattern[0] == '\0') return 0;
    ReProg pr;
    if (!re_compile(&pr, pattern, icase)) return 0;
    uint32_t n = 0;
    const char *buf = smoo_cache_raw(d, &n);
    if (buf == NULL) return 0;
    int cap = 64;
    int cnt = 0;
    CPLUS_NULLABLE ReHit *hits = (CPLUS_NULLABLE ReHit *)malloc((size_t)cap * sizeof(ReHit));
    CPLUS_NULLABLE int *saves = (CPLUS_NULLABLE int *)malloc((size_t)cap * 20 * sizeof(int));
    if (hits == NULL || saves == NULL) {
        free(hits);
        free(saves);
        return 0;
    }
    int s = 0;
    int cur_saves[20];
    while (s <= (int)n) {
        if (!re_match_at(&pr, buf, (int)n, s, cur_saves)) {
            s++;
            continue;
        }
        int e = cur_saves[1];
        if (cnt >= cap) {
            int ncap = cap * 2;
            CPLUS_NULLABLE ReHit *nh = (CPLUS_NULLABLE ReHit *)realloc((void *)hits, (size_t)ncap * sizeof(ReHit));
            CPLUS_NULLABLE int *ns = (CPLUS_NULLABLE int *)realloc((void *)saves, (size_t)ncap * 20 * sizeof(int));
            if (nh == NULL || ns == NULL) {
                if (nh != NULL) hits = nh;
                if (ns != NULL) saves = ns;
                break;
            }
            hits = nh;
            saves = ns;
            cap = ncap;
        }
        hits[cnt].pos = (uint32_t)cur_saves[0];
        hits[cnt].len = (uint32_t)(e - cur_saves[0]);
        memcpy(saves + (size_t)cnt * 20, cur_saves, 20 * sizeof(int));
        cnt++;
        s = e > s ? e : s + 1;
        if (cnt > 4000000) break;
    }
    if (cnt == 0) {
        free(hits);
        free(saves);
        return 0;
    }
    smoo_undo_begin(d);
    for (int k = cnt - 1; k >= 0; k--) {
        size_t rlen = 0;
        CPLUS_NULLABLE char *expanded = re_expand_alloc(repl, saves + (size_t)k * 20, buf, &rlen);
        if (expanded == NULL) continue;
        smoo_replace_at(d, hits[k].pos, hits[k].len, expanded, (uint32_t)rlen);
        free(expanded);
    }
    smoo_undo_end(d);
    free(hits);
    free(saves);
    return cnt;
}

/* ----------------------------------------------------------- line operations */
const char *smoo_comment_prefix(const char *path) {
    SmooLang lang = smoo_lang_from_path(path != NULL ? path : "");
    if (lang == SMOO_LANG_PYTHON || lang == SMOO_LANG_SHELL || lang == SMOO_LANG_MARKDOWN) return "#";
    return "//";
}

static void line_op_line_range(SmooDoc *d, uint32_t lo, uint32_t hi, uint32_t *first, uint32_t *last) {
    uint32_t a = lo;
    if (hi > d->total_len) hi = d->total_len;
    if (a > d->total_len) a = d->total_len;
    uint32_t f = smoo_line_of(d, a);
    uint32_t l = smoo_line_of(d, hi);
    if (l > f && hi == smoo_line_start(d, l)) l--;
    *first = f;
    *last = l;
}

static uint32_t line_op_block_end(SmooDoc *d, uint32_t last) {
    uint32_t e = smoo_line_end(d, last);
    if (e < d->total_len) e++;
    return e;
}

int smoo_line_op(SmooDoc *d, int op, uint32_t sel_lo, uint32_t sel_hi, const char *comment_prefix, int tab_width, CPLUS_NULLABLE uint32_t *out_lo, CPLUS_NULLABLE uint32_t *out_hi) {
    if (d == NULL) return 0;
    if (tab_width < 1) tab_width = 4;
    if (tab_width > 16) tab_width = 16;
    if (sel_hi < sel_lo) {
        uint32_t tmp = sel_lo;
        sel_lo = sel_hi;
        sel_hi = tmp;
    }
    int had_sel = sel_hi != sel_lo;
    if (out_lo != NULL) *out_lo = sel_lo;
    if (out_hi != NULL) *out_hi = sel_hi;
    if (op == SMOO_LINEOP_TRIM) {
        uint32_t nl = smoo_line_count(d);
        smoo_undo_begin(d);
        int changed = 0;
        for (uint32_t l = nl; l > 0; l--) {
            uint32_t line = l - 1;
            uint32_t ls = smoo_line_start(d, line);
            uint32_t le = smoo_line_end(d, line);
            uint32_t s = le;
            while (s > ls) {
                uint32_t c = smoo_char_at(d, s - 1);
                if (c != ' ' && c != '\t') break;
                s--;
            }
            if (s < le) {
                smoo_delete(d, s, le - s);
                changed = 1;
            }
        }
        smoo_undo_end(d);
        if (!changed) return 0;
        if (out_lo != NULL) *out_lo = 0;
        if (out_hi != NULL) *out_hi = d->total_len;
        return 1;
    }
    uint32_t first = 0;
    uint32_t last = 0;
    line_op_line_range(d, sel_lo, sel_hi, &first, &last);
    if (op == SMOO_LINEOP_DUPLICATE) {
        uint32_t bs = smoo_line_start(d, first);
        uint32_t be = line_op_block_end(d, last);
        uint32_t blen = be - bs;
        const char *prefix_nl = "";
        if (be == d->total_len && (blen == 0 || smoo_char_at(d, be - 1) != '\n')) prefix_nl = "\n";
        CPLUS_NULLABLE char *block = (CPLUS_NULLABLE char *)malloc((size_t)blen + 1);
        if (block == NULL) return 0;
        smoo_copy_range(d, bs, blen, block, blen + 1);
        smoo_undo_begin(d);
        uint32_t ins_len = blen + (uint32_t)strlen(prefix_nl);
        CPLUS_NULLABLE char *ins = (CPLUS_NULLABLE char *)malloc((size_t)ins_len + 1);
        if (ins == NULL) {
            free(block);
            smoo_undo_end(d);
            return 0;
        }
        uint32_t w = 0;
        for (size_t i = 0; prefix_nl[i] != '\0'; i++) ins[w++] = prefix_nl[i];
        memcpy(ins + w, block, blen);
        w += blen;
        int ok = smoo_insert(d, be, ins, w);
        smoo_undo_end(d);
        free(ins);
        free(block);
        if (!ok) return 0;
        uint32_t shift = w;
        if (had_sel) {
            if (out_lo != NULL) *out_lo = sel_lo + shift;
            if (out_hi != NULL) *out_hi = sel_hi + shift;
        } else {
            if (out_lo != NULL) *out_lo = sel_lo + shift;
            if (out_hi != NULL) *out_hi = sel_lo + shift;
        }
        return 1;
    }
    if (op == SMOO_LINEOP_MOVE_UP || op == SMOO_LINEOP_MOVE_DOWN) {
        uint32_t nl = smoo_line_count(d);
        if (op == SMOO_LINEOP_MOVE_UP) {
            if (first == 0) return 0;
            uint32_t as = smoo_line_start(d, first);
            uint32_t ae = line_op_block_end(d, last);
            uint32_t bs = smoo_line_start(d, first - 1);
            uint32_t alen = ae - as;
            uint32_t blen = as - bs;
            CPLUS_NULLABLE char *a = (CPLUS_NULLABLE char *)malloc((size_t)alen + 1);
            CPLUS_NULLABLE char *b = (CPLUS_NULLABLE char *)malloc((size_t)blen + 1);
            if (a == NULL || b == NULL) {
                free(a);
                free(b);
                return 0;
            }
            smoo_copy_range(d, as, alen, a, alen + 1);
            smoo_copy_range(d, bs, blen, b, blen + 1);
            uint32_t ac = alen;
            uint32_t bc = blen;
            if (ac > 0 && a[ac - 1] == '\n') ac--;
            if (bc > 0 && b[bc - 1] == '\n') bc--;
            int end_nl = (ae < d->total_len) || (alen > 0 && a[alen - 1] == '\n');
            uint32_t out_len = ac + 1 + bc + (end_nl ? 1 : 0);
            CPLUS_NULLABLE char *out = (CPLUS_NULLABLE char *)malloc((size_t)out_len + 1);
            if (out == NULL) {
                free(a);
                free(b);
                return 0;
            }
            uint32_t w = 0;
            memcpy(out + w, a, ac);
            w += ac;
            out[w++] = '\n';
            memcpy(out + w, b, bc);
            w += bc;
            if (end_nl) out[w++] = '\n';
            smoo_undo_begin(d);
            smoo_delete(d, bs, alen + blen);
            int ok = smoo_insert(d, bs, out, w);
            smoo_undo_end(d);
            free(a);
            free(b);
            free(out);
            if (!ok) return 0;
            uint32_t shift = blen;
            if (out_lo != NULL) *out_lo = sel_lo >= shift ? sel_lo - shift : 0;
            if (out_hi != NULL) *out_hi = had_sel ? (sel_hi >= shift ? sel_hi - shift : 0) : (sel_lo >= shift ? sel_lo - shift : 0);
            return 1;
        }
        if (last + 1 >= nl) return 0;
        uint32_t as = smoo_line_start(d, first);
        uint32_t ae = line_op_block_end(d, last);
        uint32_t bs = ae;
        uint32_t be = line_op_block_end(d, last + 1);
        uint32_t alen = ae - as;
        uint32_t blen = be - bs;
        CPLUS_NULLABLE char *a = (CPLUS_NULLABLE char *)malloc((size_t)alen + 1);
        CPLUS_NULLABLE char *b = (CPLUS_NULLABLE char *)malloc((size_t)blen + 1);
        if (a == NULL || b == NULL) {
            free(a);
            free(b);
            return 0;
        }
        smoo_copy_range(d, as, alen, a, alen + 1);
        smoo_copy_range(d, bs, blen, b, blen + 1);
        uint32_t ac = alen;
        uint32_t bc = blen;
        if (ac > 0 && a[ac - 1] == '\n') ac--;
        if (bc > 0 && b[bc - 1] == '\n') bc--;
        int end_nl = (be < d->total_len) || (blen > 0 && b[blen - 1] == '\n');
        uint32_t out_len = bc + 1 + ac + (end_nl ? 1 : 0);
        CPLUS_NULLABLE char *out = (CPLUS_NULLABLE char *)malloc((size_t)out_len + 1);
        if (out == NULL) {
            free(a);
            free(b);
            return 0;
        }
        uint32_t w = 0;
        memcpy(out + w, b, bc);
        w += bc;
        out[w++] = '\n';
        memcpy(out + w, a, ac);
        w += ac;
        if (end_nl) out[w++] = '\n';
        smoo_undo_begin(d);
        smoo_delete(d, as, alen + blen);
        int ok = smoo_insert(d, as, out, w);
        smoo_undo_end(d);
        free(a);
        free(b);
        free(out);
        if (!ok) return 0;
        uint32_t shift = blen;
        if (out_lo != NULL) *out_lo = sel_lo + shift;
        if (out_hi != NULL) *out_hi = had_sel ? sel_hi + shift : sel_lo + shift;
        return 1;
    }
    if (op == SMOO_LINEOP_DELETE) {
        uint32_t bs = smoo_line_start(d, first);
        uint32_t be = line_op_block_end(d, last);
        smoo_undo_begin(d);
        int ok = smoo_delete(d, bs, be - bs);
        smoo_undo_end(d);
        if (!ok) return 0;
        uint32_t np = bs <= d->total_len ? bs : d->total_len;
        uint32_t p = smoo_line_start(d, smoo_line_of(d, np));
        if (out_lo != NULL) *out_lo = p;
        if (out_hi != NULL) *out_hi = p;
        return 1;
    }
    if (op == SMOO_LINEOP_COMMENT) {
        const char *pf = comment_prefix != NULL && comment_prefix[0] != '\0' ? comment_prefix : "//";
        size_t pflen = strlen(pf);
        uint32_t nl = smoo_line_count(d);
        CPLUS_NULLABLE int *is_comment = (CPLUS_NULLABLE int *)malloc((size_t)(last - first + 1) * sizeof(int));
        CPLUS_NULLABLE int *min_indent = (CPLUS_NULLABLE int *)malloc((size_t)(last - first + 1) * sizeof(int));
        CPLUS_NULLABLE int *has_text = (CPLUS_NULLABLE int *)malloc((size_t)(last - first + 1) * sizeof(int));
        if (is_comment == NULL || min_indent == NULL || has_text == NULL) {
            free(is_comment);
            free(min_indent);
            free(has_text);
            return 0;
        }
        int all_commented = 1;
        int common = 1 << 30;
        char linebuf[4096];
        for (uint32_t l = first; l <= last; l++) {
            uint32_t ls = smoo_line_start(d, l);
            uint32_t le = smoo_line_end(d, l);
            uint32_t len = le - ls;
            if (len > sizeof linebuf - 1) len = sizeof linebuf - 1;
            uint32_t got = smoo_copy_range(d, ls, len, linebuf, sizeof linebuf);
            uint32_t i = 0;
            int indent = 0;
            while (i < got && (linebuf[i] == ' ' || linebuf[i] == '\t')) {
                indent += linebuf[i] == '\t' ? tab_width : 1;
                i++;
            }
            uint32_t k = l - first;
            has_text[k] = i < got;
            min_indent[k] = indent;
            int commented = 0;
            if (i < got && got - i >= pflen) {
                uint32_t j = 0;
                while (j < pflen && linebuf[i + j] == pf[j]) j++;
                commented = j == pflen;
            }
            is_comment[k] = commented;
            if (has_text[k]) {
                if (!commented) all_commented = 0;
                if (indent < common) common = indent;
            }
        }
        if (common == (1 << 30)) common = 0;
        smoo_undo_begin(d);
        /* apply from the bottom line up so earlier offsets stay valid */
        uint32_t delta_total = 0;
        for (uint32_t l = last + 1; l > first; l--) {
            uint32_t idx = l - 1 - first;
            uint32_t li = l - 1;
            if (!has_text[idx]) continue;
            uint32_t ls = smoo_line_start(d, li);
            uint32_t le = smoo_line_end(d, li);
            uint32_t len = le - ls;
            if (len > sizeof linebuf - 1) len = sizeof linebuf - 1;
            uint32_t got = smoo_copy_range(d, ls, len, linebuf, sizeof linebuf);
            uint32_t i = 0;
            while (i < got && (linebuf[i] == ' ' || linebuf[i] == '\t')) i++;
            if (all_commented) {
                /* remove the prefix and one following space if present */
                uint32_t rem = (uint32_t)pflen;
                if (i + rem < got && linebuf[i + rem] == ' ') rem++;
                if (ls + i + rem <= d->total_len) {
                    smoo_delete(d, ls + i, rem);
                    delta_total += rem;
                }
            } else {
                /* insert prefix at the common indentation column */
                uint32_t ins_col = 0;
                if (common > 0) {
                    uint32_t c = 0;
                    uint32_t p = 0;
                    while (p < got && c < (uint32_t)common) {
                        c += linebuf[p] == '\t' ? (uint32_t)tab_width : 1;
                        p++;
                    }
                    ins_col = p;
                }
                char ins[16];
                if (pflen + 1 >= sizeof ins) {
                    delta_total += 0;
                } else {
                    memcpy(ins, pf, pflen);
                    ins[pflen] = ' ';
                    smoo_insert(d, ls + ins_col, ins, (uint32_t)pflen + 1);
                    delta_total += (uint32_t)pflen + 1;
                }
            }
        }
        smoo_undo_end(d);
        free(is_comment);
        free(min_indent);
        free(has_text);
        (void)nl;
        uint32_t new_s = smoo_line_start(d, first);
        uint32_t new_e = smoo_line_end(d, last);
        if (had_sel) {
            if (out_lo != NULL) *out_lo = new_s;
            if (out_hi != NULL) *out_hi = new_e;
        } else {
            uint32_t cur = sel_lo;
            if (cur < new_s) cur = new_s;
            if (cur > new_e) cur = new_e;
            if (out_lo != NULL) *out_lo = cur;
            if (out_hi != NULL) *out_hi = cur;
        }
        return 1;
    }
    if (op == SMOO_LINEOP_INDENT || op == SMOO_LINEOP_OUTDENT) {
        smoo_undo_begin(d);
        if (op == SMOO_LINEOP_INDENT) {
            char pad[20];
            int pw = tab_width > 16 ? 16 : tab_width;
            for (int i = 0; i < pw; i++) pad[i] = ' ';
            for (uint32_t l = last + 1; l > first; l--) {
                uint32_t ls = smoo_line_start(d, l - 1);
                smoo_insert(d, ls, pad, (uint32_t)pw);
            }
            smoo_undo_end(d);
            uint32_t shift = (uint32_t)((last - first + 1) * (uint32_t)pw);
            if (out_lo != NULL) *out_lo = had_sel ? sel_lo + (uint32_t)pw : sel_lo + (uint32_t)pw;
            if (out_hi != NULL) *out_hi = had_sel ? sel_hi + shift : sel_lo + (uint32_t)pw;
            return 1;
        }
        for (uint32_t l = last + 1; l > first; l--) {
            uint32_t ls = smoo_line_start(d, l - 1);
            uint32_t le = smoo_line_end(d, l - 1);
            uint32_t len = le - ls;
            if (len == 0) continue;
            char c0 = (char)smoo_char_at(d, ls);
            if (c0 == '\t') {
                smoo_delete(d, ls, 1);
            } else {
                uint32_t rem = 0;
                while (rem < len && rem < (uint32_t)tab_width && (char)smoo_char_at(d, ls + rem) == ' ') rem++;
                if (rem > 0) smoo_delete(d, ls, rem);
            }
        }
        smoo_undo_end(d);
        uint32_t ns = smoo_line_start(d, first);
        uint32_t ne = smoo_line_end(d, last);
        if (out_lo != NULL) *out_lo = had_sel ? ns : sel_lo;
        if (out_hi != NULL) *out_hi = had_sel ? ne : sel_hi;
        return 1;
    }
    return 0;
}

/* --------------------------------------------------- settings persistence */

static void smoo_config_dir(char *out, int cap);

void smoo_settings_defaults(SmooSettings *s) {
    memset((void *)s, 0, sizeof(SmooSettings));
    s->theme = 0;
    s->font_pt = 15;
    s->wrap = 1;
    s->sidebar = 1;
    s->restore_session = 1;
    s->tab_width = 4;
    s->find_regex = 0;
    s->active_tab = 0;
}

void smoo_settings_path(char *out, int cap) {
    char dir[SMOO_PATH_MAX];
    smoo_config_dir(dir, (int)sizeof dir);
    snprintf(out, (size_t)cap, "%s/settings.conf", dir);
}

int smoo_theme_from_name(const char *name) {
    if (name == NULL) return 0;
    if (strcmp(name, "light") == 0 || strcmp(name, "1") == 0) return 1;
    if (strcmp(name, "contrast") == 0 || strcmp(name, "high-contrast") == 0 || strcmp(name, "2") == 0) return 2;
    return 0;
}

const char *smoo_theme_name(int theme) {
    if (theme == 1) return "light";
    if (theme == 2) return "contrast";
    return "dark";
}

int smoo_settings_load(SmooSettings *s) {
    smoo_settings_defaults(s);
    char path[SMOO_PATH_MAX];
    smoo_settings_path(path, (int)sizeof path);
    FILE *f = fopen(path, "r");
    if (f == NULL) return 0;
    char line[SMOO_PATH_MAX + 64];
    while (fgets(line, sizeof line, f) != NULL) {
        size_t l = strlen(line);
        while (l > 0) { l--; char ch = line[l]; if (ch != '\n' && ch != '\r') { l++; break; } line[l] = '\0'; }
        if (l == 0 || line[0] == '#') continue;
        char *eq = strchr(line, '=');
        if (eq == NULL) continue;
        *eq = '\0';
        const char *key = line;
        const char *val = eq + 1;
        if (strcmp(key, "theme") == 0) s->theme = smoo_theme_from_name(val);
        else if (strcmp(key, "font_pt") == 0) {
            int v = atoi(val);
            if (v >= 9 && v <= 30) s->font_pt = v;
        } else if (strcmp(key, "wrap") == 0) s->wrap = atoi(val) != 0;
        else if (strcmp(key, "sidebar") == 0) s->sidebar = atoi(val) != 0;
        else if (strcmp(key, "restore_session") == 0) s->restore_session = atoi(val) != 0;
        else if (strcmp(key, "tab_width") == 0) {
            int v = atoi(val);
            if (v == 2 || v == 4 || v == 8) s->tab_width = v;
        } else if (strcmp(key, "find_regex") == 0) s->find_regex = atoi(val) != 0;
        else if (strcmp(key, "active_tab") == 0) s->active_tab = atoi(val);
        else if (strcmp(key, "workspace") == 0) snprintf(s->workspace, sizeof s->workspace, "%s", val);
        else if (strcmp(key, "session") == 0) {
            if (s->nsession < SMOO_MAX_SESSION_FILES) {
                snprintf(s->session[s->nsession], SMOO_PATH_MAX, "%s", val);
                s->nsession++;
            }
        }
    }
    fclose(f);
    if (s->font_pt < 9) s->font_pt = 15;
    return 1;
}

int smoo_settings_save(const SmooSettings *s) {
    char dir[SMOO_PATH_MAX];
    smoo_config_dir(dir, (int)sizeof dir);
    smoo_mkdirs(dir);
    char path[SMOO_PATH_MAX];
    smoo_settings_path(path, (int)sizeof path);
    char tmp[SMOO_PATH_MAX + 64];
    snprintf(tmp, sizeof tmp, "%s.tmp.%ld", path, (long)getpid());
    FILE *f = fopen(tmp, "w");
    if (f == NULL) return 0;
    fprintf(f, "theme=%s\n", smoo_theme_name(s->theme));
    fprintf(f, "font_pt=%d\n", s->font_pt);
    fprintf(f, "wrap=%d\n", s->wrap ? 1 : 0);
    fprintf(f, "sidebar=%d\n", s->sidebar ? 1 : 0);
    fprintf(f, "restore_session=%d\n", s->restore_session ? 1 : 0);
    fprintf(f, "tab_width=%d\n", s->tab_width);
    fprintf(f, "find_regex=%d\n", s->find_regex ? 1 : 0);
    fprintf(f, "active_tab=%d\n", s->active_tab);
    if (s->workspace[0] != '\0') fprintf(f, "workspace=%s\n", s->workspace);
    for (int i = 0; i < s->nsession; i++) fprintf(f, "session=%s\n", s->session[i]);
    int ok = fflush(f) == 0;
    if (fclose(f) != 0) ok = 0;
    if (!ok) {
        remove(tmp);
        return 0;
    }
    if (rename(tmp, path) != 0) {
        remove(tmp);
        return 0;
    }
    return 1;
}

/* ------------------------------------------------------------- PNG writer */

static void png_be32(unsigned char *p, uint32_t v) {
    p[0] = (unsigned char)((v >> 24) & 255);
    p[1] = (unsigned char)((v >> 16) & 255);
    p[2] = (unsigned char)((v >> 8) & 255);
    p[3] = (unsigned char)(v & 255);
}

static int png_chunk(FILE *f, const char *type, CPLUS_NULLABLE const unsigned char *data, uint32_t len) {
    unsigned char hdr[8];
    png_be32(hdr, len);
    memcpy(hdr + 4, type, 4);
    if (fwrite(hdr, 1, 8, f) != 8) return 0;
    if (len > 0 && fwrite(data, 1, len, f) != len) return 0;
    uLong crc = crc32(0L, (const unsigned char *)type, 4);
    if (len > 0) crc = crc32(crc, data, len);
    unsigned char tail[4];
    png_be32(tail, (uint32_t)crc);
    return fwrite(tail, 1, 4, f) == 4;
}

int smoo_write_png(const char *path, int w, int h, const unsigned char *rgba) {
    if (path == NULL || rgba == NULL || w <= 0 || h <= 0) return 0;
    size_t stride = (size_t)w * 4 + 1;
    size_t raw_len = stride * (size_t)h;
    CPLUS_NULLABLE unsigned char *raw = (CPLUS_NULLABLE unsigned char *)malloc(raw_len);
    if (raw == NULL) return 0;
    for (int y = 0; y < h; y++) {
        raw[(size_t)y * stride] = 0;
        memcpy(raw + (size_t)y * stride + 1, rgba + (size_t)y * (size_t)w * 4, (size_t)w * 4);
    }
    uLongf comp_len = compressBound((uLong)raw_len);
    CPLUS_NULLABLE unsigned char *comp = (CPLUS_NULLABLE unsigned char *)malloc((size_t)comp_len);
    if (comp == NULL) {
        free(raw);
        return 0;
    }
    if (compress2(comp, &comp_len, raw, (uLong)raw_len, 6) != Z_OK) {
        free(raw);
        free(comp);
        return 0;
    }
    free(raw);
    FILE *f = fopen(path, "wb");
    if (f == NULL) {
        free(comp);
        return 0;
    }
    static const unsigned char sig[8] = { 137, 80, 78, 71, 13, 10, 26, 10 };
    int ok = fwrite(sig, 1, 8, f) == 8;
    unsigned char ihdr[13];
    png_be32(ihdr, (uint32_t)w);
    png_be32(ihdr + 4, (uint32_t)h);
    ihdr[8] = 8;
    ihdr[9] = 6;
    ihdr[10] = 0;
    ihdr[11] = 0;
    ihdr[12] = 0;
    if (ok) ok = png_chunk(f, "IHDR", ihdr, 13);
    if (ok) ok = png_chunk(f, "IDAT", comp, (uint32_t)comp_len);
    if (ok) ok = png_chunk(f, "IEND", NULL, 0);
    if (fclose(f) != 0) ok = 0;
    free(comp);
    return ok;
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
        while (l > 0) { l--; char ch = line[l]; if (ch != '\n' && ch != '\r') { l++; break; } line[l] = '\0'; }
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

    /* --- regex engine --- */
    const char *rtxt = "alpha 123 beta 456 alpha7\nline two\n";
    smoo_doc_set_text(d, rtxt, (uint32_t)strlen(rtxt));
    smoo_expect(smoo_regex_count(d, "[0-9]+", 0) == 3, "regex count class");
    smoo_expect(smoo_regex_count(d, "ALPHA", 1) == 2, "regex icase count");
    smoo_expect(smoo_regex_count(d, "ALPHA", 0) == 0, "regex cs count");
    smoo_expect(smoo_regex_valid("a(b|c)*") && !smoo_regex_valid("[abc"), "regex validity");
    SmooRegexMatch rm;
    smoo_expect(smoo_regex_find_from(d, "alpha", 0, 0, 0, 0, &rm) && rm.pos == 0 && rm.len == 5 && rm.index == 1 && rm.total == 2, "regex find first");
    smoo_expect(smoo_regex_find_from(d, "alpha", 1, 0, 0, 0, &rm) && rm.pos == 19 && rm.index == 2, "regex find next");
    smoo_expect(smoo_regex_find_from(d, "alpha", 18, 0, 1, 0, &rm) && rm.pos == 19, "regex find from");
    smoo_expect(smoo_regex_find_from(d, "alpha", 0, 1, 1, 0, &rm) && rm.pos == 19 && rm.index == 2, "regex wrap backward");
    smoo_expect(smoo_regex_find_from(d, "beta(\\s+)(\\d+)", 0, 0, 0, 0, &rm) && rm.pos == 10 && rm.len == 8 && rm.ngroups == 2 && rm.glen[2] == 3, "regex groups");
    smoo_expect(smoo_regex_find_from(d, "^line", 0, 0, 0, 0, &rm) && rm.pos == 26, "regex bol");
    smoo_expect(smoo_regex_find_from(d, "two$", 0, 0, 0, 0, &rm) && rm.pos == 31 && rm.len == 3, "regex eol");
    smoo_expect(smoo_regex_find_from(d, "123|456", 0, 0, 0, 0, &rm) && rm.pos == 6 && rm.len == 3, "regex alternation");
    smoo_expect(smoo_regex_find_from(d, "a.*a", 0, 0, 0, 0, &rm) && rm.pos == 0 && rm.len == 24, "regex greedy dot");
    smoo_expect(smoo_regex_count(d, "z+", 0) == 0, "regex no match");
    smoo_expect(smoo_regex_count(d, "a{2}", 0) == 0, "regex unsupported brace is literal count 0");
    smoo_doc_set_text(d, "foo:bar baz:qux", 15);
    smoo_expect(smoo_regex_replace_all(d, "(\\w+):(\\w+)", "$2-$1", 0) == 2 && smoo_text_is(d, "bar-foo qux-baz"), "regex replace groups");
    smoo_expect(smoo_undo(d) && smoo_text_is(d, "foo:bar baz:qux"), "regex replace all is one undo");
    smoo_expect(smoo_regex_replace_one(d, 0, "foo", "FOO", 0) && smoo_text_is(d, "FOO:bar baz:qux"), "regex replace one");
    smoo_expect(smoo_regex_replace_one(d, 1, "foo", "FOO", 0) == 0, "regex replace one misses");

    /* --- line operations --- */
    smoo_doc_set_text(d, "one\ntwo\nthree\n", 14);
    uint32_t olo = 0, ohi = 0;
    smoo_expect(smoo_line_op(d, SMOO_LINEOP_DUPLICATE, 4, 4, "//", 4, &olo, &ohi) && smoo_text_is(d, "one\ntwo\ntwo\nthree\n") && olo == 8, "duplicate line");
    smoo_doc_set_text(d, "one\ntwo\nthree\n", 14);
    smoo_expect(smoo_line_op(d, SMOO_LINEOP_MOVE_UP, 4, 4, "//", 4, &olo, &ohi) && smoo_text_is(d, "two\none\nthree\n") && olo == 0, "move line up");
    smoo_doc_set_text(d, "one\ntwo\nthree\n", 14);
    smoo_expect(smoo_line_op(d, SMOO_LINEOP_MOVE_DOWN, 4, 4, "//", 4, &olo, &ohi) && smoo_text_is(d, "one\nthree\ntwo\n") && olo == 10, "move line down");
    smoo_doc_set_text(d, "one\ntwo\nthree\n", 14);
    smoo_expect(smoo_line_op(d, SMOO_LINEOP_MOVE_UP, 0, 0, "//", 4, &olo, &ohi) == 0, "move first line up is no-op");
    smoo_doc_set_text(d, "one\ntwo", 7);
    smoo_expect(smoo_line_op(d, SMOO_LINEOP_MOVE_UP, 4, 4, "//", 4, &olo, &ohi) && smoo_text_is(d, "two\none"), "move unterminated last line up");
    smoo_doc_set_text(d, "one\ntwo", 7);
    smoo_expect(smoo_line_op(d, SMOO_LINEOP_MOVE_DOWN, 0, 0, "//", 4, &olo, &ohi) && smoo_text_is(d, "two\none"), "move line down at end without newline");
    smoo_doc_set_text(d, "int a;\n  int b;\n", 16);
    smoo_expect(smoo_line_op(d, SMOO_LINEOP_COMMENT, 0, 16, "//", 4, &olo, &ohi) && smoo_text_is(d, "// int a;\n//   int b;\n"), "comment toggle on");
    smoo_expect(smoo_line_op(d, SMOO_LINEOP_COMMENT, 0, d->total_len, "//", 4, &olo, &ohi) && smoo_text_is(d, "int a;\n  int b;\n"), "comment toggle off");
    smoo_doc_set_text(d, "x = 1\ny = 2\n", 12);
    smoo_expect(smoo_line_op(d, SMOO_LINEOP_COMMENT, 0, 12, "#", 4, &olo, &ohi) && smoo_text_is(d, "# x = 1\n# y = 2\n"), "comment hash");
    smoo_doc_set_text(d, "a\nb\n", 4);
    smoo_expect(smoo_line_op(d, SMOO_LINEOP_INDENT, 0, 4, "//", 4, &olo, &ohi) && smoo_text_is(d, "    a\n    b\n"), "indent block");
    smoo_expect(smoo_line_op(d, SMOO_LINEOP_OUTDENT, 0, d->total_len, "//", 4, &olo, &ohi) && smoo_text_is(d, "a\nb\n"), "outdent block");
    smoo_doc_set_text(d, "a\nb\nc\n", 6);
    smoo_expect(smoo_line_op(d, SMOO_LINEOP_DELETE, 2, 2, "//", 4, &olo, &ohi) && smoo_text_is(d, "a\nc\n") && olo == 2, "delete line");
    smoo_doc_set_text(d, "a  \nb\t\nc ", 9);
    smoo_expect(smoo_line_op(d, SMOO_LINEOP_TRIM, 0, 0, "//", 4, &olo, &ohi) && smoo_text_is(d, "a\nb\nc"), "trim trailing whitespace");

    /* --- incremental stats --- */
    smoo_doc_set_text(d, "hello world\nfoo bar\n", 20);
    int sl = 0, sw = 0, sc = 0;
    smoo_doc_stats(d, &sl, &sw, &sc);
    smoo_expect(sl == 2 && sw == 4 && sc == 20, "stats initial");
    smoo_insert(d, 11, " baz ", 5);
    smoo_doc_stats(d, &sl, &sw, &sc);
    smoo_expect(sl == 2 && sw == 5 && sc == 25, "stats after insert");
    smoo_delete(d, 5, 6);
    smoo_doc_stats(d, &sl, &sw, &sc);
    {
        char check[128];
        int want_l = 0, want_w = 0, want_c = 0;
        uint32_t cn = smoo_to_string(d, check, sizeof check);
        smoo_stats_bytes(check, cn, &want_l, &want_w, &want_c);
        smoo_expect(sl == want_l && sw == want_w && sc == want_c, "stats incremental matches full scan");
    }
    for (int k = 0; k < 40; k++) {
        if (k % 3 == 0) smoo_insert(d, (uint32_t)(k % (d->total_len + 1)), " zz\n", 4);
        else if (d->total_len > 2) smoo_delete(d, (uint32_t)(k % d->total_len), 2);
    }
    smoo_doc_stats(d, &sl, &sw, &sc);
    {
        char check[512];
        int want_l = 0, want_w = 0, want_c = 0;
        uint32_t cn = smoo_to_string(d, check, sizeof check);
        smoo_stats_bytes(check, cn, &want_l, &want_w, &want_c);
        smoo_expect(sl == want_l && sw == want_w && sc == want_c, "stats incremental survives random edits");
    }

    /* --- atomic save + backup + errors --- */
    const char *sdir = "/tmp/smoo_selftest_save";
    smoo_mkdirs(sdir);
    const char *spath = "/tmp/smoo_selftest_save/file.txt";
    const char *sbak = "/tmp/smoo_selftest_save/file.txt~";
    const char *stmp = "/tmp/smoo_selftest_save/file.txt.smoo.tmp.x";
    remove(spath);
    remove(sbak);
    smoo_doc_set_text(d, "first", 5);
    char serr[256];
    smoo_expect(smoo_doc_save_file_ex(d, spath, 1, serr, (int)sizeof serr), "atomic save first");
    smoo_doc_set_text(d, "second", 6);
    smoo_expect(smoo_doc_save_file_ex(d, spath, 1, serr, (int)sizeof serr), "atomic save second");
    char saved[64];
    ssize_t sn = smoo_read_raw(spath, saved, sizeof saved - 1);
    if (sn < 0) sn = 0;
    saved[sn] = '\0';
    smoo_expect(strcmp(saved, "second") == 0, "atomic save content");
    char bakbuf[64];
    ssize_t bn = smoo_read_raw(sbak, bakbuf, sizeof bakbuf - 1);
    if (bn < 0) bn = 0;
    bakbuf[bn] = '\0';
    smoo_expect(strcmp(bakbuf, "first") == 0, "backup holds previous content");
    struct stat tst;
    smoo_expect(stat(stmp, &tst) != 0, "no temp file left behind");
    int tmp_left = 0;
    {
        char tmpguess[SMOO_PATH_MAX];
        snprintf(tmpguess, sizeof tmpguess, "%s.smoo.tmp.%ld", spath, (long)getpid());
        smoo_expect(stat(tmpguess, &tst) != 0, "no pid temp file left behind");
    }
    (void)tmp_left;
    chmod(spath, 0444);
    char err2[256];
    err2[0] = '\0';
    smoo_expect(!smoo_doc_save_file_ex(d, spath, 0, err2, (int)sizeof err2) && err2[0] != '\0', "read-only save reports an error");
    chmod(spath, 0644);
    err2[0] = '\0';
    smoo_expect(!smoo_doc_save_file_ex(d, "/tmp/smoo_selftest_missing_dir/x.txt", 0, err2, (int)sizeof err2) && strstr(err2, "no such directory") != NULL, "missing directory error");
    err2[0] = '\0';
    smoo_expect(!smoo_doc_save_file_ex(d, sdir, 0, err2, (int)sizeof err2) && strstr(err2, "directory") != NULL, "save to directory error");
    remove(spath);
    remove(sbak);
    rmdir(sdir);

    /* --- settings persistence --- */
    char old_home2[512];
    int had_home2 = 0;
    const char *env_home2 = getenv("SMOO_HOME");
    if (env_home2 != NULL) {
        snprintf(old_home2, sizeof old_home2, "%s", env_home2);
        had_home2 = 1;
    }
    setenv("SMOO_HOME", "/tmp/smoo_selftest_cfg2", 1);
    SmooSettings stg;
    smoo_settings_defaults(&stg);
    smoo_expect(stg.theme == 0 && stg.font_pt == 15 && stg.tab_width == 4 && stg.restore_session == 1, "settings defaults");
    stg.theme = 2;
    stg.font_pt = 19;
    stg.wrap = 0;
    stg.sidebar = 0;
    stg.tab_width = 2;
    stg.find_regex = 1;
    snprintf(stg.workspace, sizeof stg.workspace, "%s", "/tmp/ws");
    stg.nsession = 2;
    snprintf(stg.session[0], SMOO_PATH_MAX, "%s", "/tmp/a.txt");
    snprintf(stg.session[1], SMOO_PATH_MAX, "%s", "/tmp/b.txt");
    smoo_expect(smoo_settings_save(&stg), "settings save");
    SmooSettings stg2;
    smoo_expect(smoo_settings_load(&stg2), "settings load");
    smoo_expect(stg2.theme == 2 && stg2.font_pt == 19 && stg2.wrap == 0 && stg2.sidebar == 0 && stg2.tab_width == 2 && stg2.find_regex == 1, "settings roundtrip values");
    smoo_expect(stg2.nsession == 2 && strcmp(stg2.session[1], "/tmp/b.txt") == 0 && strcmp(stg2.workspace, "/tmp/ws") == 0, "settings roundtrip session");
    smoo_expect(strcmp(smoo_theme_name(2), "contrast") == 0 && smoo_theme_from_name("light") == 1, "theme names");
    remove("/tmp/smoo_selftest_cfg2/settings.conf");
    rmdir("/tmp/smoo_selftest_cfg2");
    if (had_home2) setenv("SMOO_HOME", old_home2, 1);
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

/* Simulates the per-frame work the editor UI does on a large document:
 * building the visible line rows, classifying them, moving the caret by
 * line index, selection math and the status-bar stats query. */
int smoo_bench_ui_run(const char *path, int frames) {
    CPLUS_NULLABLE SmooDoc *d = smoo_doc_from_file(path);
    if (d == NULL) {
        fprintf(stderr, "smoo: cannot open %s\n", path);
        return 1;
    }
    if (frames < 1) frames = 60;
    uint32_t nl = smoo_line_count(d);
    char line[2048];
    uint8_t styles[2048];
    int lines = 0, words = 0, chars = 0;
    double t_stats0 = smoo_now_ms();
    smoo_doc_stats(d, &lines, &words, &chars);
    double t_stats = smoo_now_ms() - t_stats0;
    double t_rows0 = smoo_now_ms();
    int hl_state = 0;
    for (int f = 0; f < frames; f++) {
        uint32_t top = (uint32_t)(((uint64_t)f * 7919u) % (nl > 1 ? nl - 1 : 1));
        for (int r = 0; r < 45; r++) {
            uint32_t line_no = top + (uint32_t)r;
            if (line_no >= nl) break;
            uint32_t ls = smoo_line_start(d, line_no);
            uint32_t le = smoo_line_end(d, line_no);
            uint32_t len = le - ls;
            if (len > sizeof line - 1) len = sizeof line - 1;
            uint32_t n = smoo_copy_range(d, ls, len, line, (uint32_t)sizeof line);
            if (r == 0) {
                int out = 0;
                smoo_hl_line(SMOO_LANG_C, line, (int)n, hl_state, styles, &out);
            } else {
                int out = 0;
                smoo_hl_line(SMOO_LANG_C, line, (int)n, 0, styles, &out);
            }
        }
    }
    double t_rows = smoo_now_ms() - t_rows0;
    double t_cur0 = smoo_now_ms();
    for (int f = 0; f < frames * 10; f++) {
        uint32_t pos = (uint32_t)(((uint64_t)f * 104729u) % (d->total_len + 1));
        uint32_t ln = smoo_line_of(d, pos);
        uint32_t ls = smoo_line_start(d, ln);
        (void)smoo_char_at(d, pos);
        (void)ls;
    }
    double t_cur = smoo_now_ms() - t_cur0;
    double t_find0 = smoo_now_ms();
    uint32_t hit = 0;
    int find_count = 0;
    for (int f = 0; f < frames; f++) {
        if (smoo_find(d, "the piece", (uint32_t)(f * 97), 0, 1, 1, &hit)) find_count++;
    }
    double t_find = smoo_now_ms() - t_find0;
    printf("{\"file\": \"%s\", \"bytes\": %u, \"lines\": %u, \"frames\": %d, ", path, d->total_len, nl, frames);
    printf("\"rows_per_frame_ms\": %.3f, \"cursor_us\": %.2f, \"find_cached_us\": %.2f, \"stats_ms\": %.3f, ",
           t_rows / frames, t_cur * 1000.0 / (frames * 10), t_find * 1000.0 / frames, t_stats);
    printf("\"find_hits\": %d, \"stat_lines\": %d, \"stat_words\": %d, \"stat_chars\": %d}\n", find_count, lines, words, chars);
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
    printf("       smoo --bench-ui <file> [n] headless: per-frame UI work benchmark (JSON)\n");
    printf("       smoo --save <file>        read stdin and save atomically (backup: <file>~)\n");
    printf("       smoo --regex <file> <pattern> [--icase]  print matches\n");
    printf("       smoo --regex-replace <file> <pattern> <repl> [--icase]  print result\n");
    printf("       smoo --lineop <file> <op> <line> [endline]  duplicate|up|down|comment|indent|outdent|delete|trim\n");
    printf("       smoo --settings           print persisted settings\n");
    printf("       smoo --set <key> <value>  change a persisted setting\n");
    printf("       smoo --screenshot <out.png> <scene> [files...]  render a scene to PNG\n");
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

static int smoo_cli_save(const char *path) {
    size_t cap = 65536;
    size_t len = 0;
    CPLUS_NULLABLE char *buf = (CPLUS_NULLABLE char *)malloc(cap);
    if (buf == NULL) return 1;
    for (;;) {
        if (len + 4096 + 1 > cap) {
            cap *= 2;
            CPLUS_NULLABLE char *nb = (CPLUS_NULLABLE char *)realloc(buf, cap);
            if (nb == NULL) {
                free(buf);
                return 1;
            }
            buf = nb;
        }
        size_t r = fread(buf + len, 1, 4096, stdin);
        len += r;
        if (r == 0) break;
    }
    buf[len] = '\0';
    CPLUS_NULLABLE SmooDoc *d = smoo_doc_new();
    if (d == NULL) {
        free(buf);
        return 1;
    }
    int ok = smoo_doc_set_text(d, buf, (uint32_t)len);
    char err[256];
    err[0] = '\0';
    if (ok) ok = smoo_doc_save_file_ex(d, path, 1, err, (int)sizeof err);
    if (!ok) fprintf(stderr, "smoo: save failed: %s\n", err[0] != '\0' ? err : "unknown error");
    smoo_doc_free(d);
    free(buf);
    if (!ok) return 1;
    printf("OK %s\n", path);
    return 0;
}

static int smoo_cli_settings(void) {
    SmooSettings s;
    smoo_settings_load(&s);
    printf("theme=%s\nfont_pt=%d\nwrap=%d\nsidebar=%d\nrestore_session=%d\ntab_width=%d\nfind_regex=%d\nactive_tab=%d\n",
           smoo_theme_name(s.theme), s.font_pt, s.wrap ? 1 : 0, s.sidebar ? 1 : 0,
           s.restore_session ? 1 : 0, s.tab_width, s.find_regex ? 1 : 0, s.active_tab);
    printf("workspace=%s\n", s.workspace);
    for (int i = 0; i < s.nsession; i++) printf("session=%s\n", s.session[i]);
    return 0;
}

static int smoo_cli_set(const char *key, const char *val) {
    SmooSettings s;
    smoo_settings_load(&s);
    if (strcmp(key, "theme") == 0) s.theme = smoo_theme_from_name(val);
    else if (strcmp(key, "font_pt") == 0) {
        int v = atoi(val);
        if (v < 9) v = 9;
        if (v > 30) v = 30;
        s.font_pt = v;
    } else if (strcmp(key, "wrap") == 0) s.wrap = atoi(val) != 0;
    else if (strcmp(key, "sidebar") == 0) s.sidebar = atoi(val) != 0;
    else if (strcmp(key, "restore_session") == 0) s.restore_session = atoi(val) != 0;
    else if (strcmp(key, "find_regex") == 0) s.find_regex = atoi(val) != 0;
    else if (strcmp(key, "active_tab") == 0) s.active_tab = atoi(val);
    else if (strcmp(key, "tab_width") == 0) {
        int v = atoi(val);
        if (v != 2 && v != 4 && v != 8) {
            fprintf(stderr, "smoo: tab_width must be 2, 4 or 8\n");
            return 2;
        }
        s.tab_width = v;
    } else if (strcmp(key, "workspace") == 0) snprintf(s.workspace, sizeof s.workspace, "%s", val);
    else if (strcmp(key, "session") == 0) {
        if (val[0] == '\0') {
            s.nsession = 0;
        } else {
            int exists = 0;
            for (int i = 0; i < s.nsession; i++) if (strcmp(s.session[i], val) == 0) exists = 1;
            if (!exists && s.nsession < SMOO_MAX_SESSION_FILES) {
                snprintf(s.session[s.nsession], SMOO_PATH_MAX, "%s", val);
                s.nsession++;
            }
        }
    } else {
        fprintf(stderr, "smoo: unknown setting %s\n", key);
        return 2;
    }
    if (!smoo_settings_save(&s)) {
        fprintf(stderr, "smoo: could not write settings\n");
        return 1;
    }
    printf("%s=%s\n", key, val);
    return 0;
}

static int smoo_cli_regex(const char *path, const char *pattern, int icase, CPLUS_NULLABLE const char *repl) {
    CPLUS_NULLABLE SmooDoc *d = smoo_doc_from_file(path);
    if (d == NULL) {
        fprintf(stderr, "smoo: cannot open %s\n", path);
        return 1;
    }
    if (!smoo_regex_valid(pattern)) {
        fprintf(stderr, "smoo: invalid regex: %s\n", pattern);
        smoo_doc_free(d);
        return 2;
    }
    if (repl != NULL) {
        smoo_regex_replace_all(d, pattern, repl, icase);
        uint32_t n = d->total_len;
        CPLUS_NULLABLE char *out = (CPLUS_NULLABLE char *)malloc((size_t)n + 1);
        if (out != NULL) {
            uint32_t got = smoo_to_string(d, out, n + 1);
            if (fwrite(out, 1, got, stdout) != got) { /* best effort on a closed pipe */ }
            free(out);
        }
        smoo_doc_free(d);
        return 0;
    }
    uint32_t from = 0;
    int count = 0;
    int failed = 0;
    for (;;) {
        SmooRegexMatch rm;
        if (!smoo_regex_find_from(d, pattern, from, 0, 0, icase, &rm)) {
            if (count == 0 && from == 0) failed = 1;
            break;
        }
        uint32_t line = smoo_line_of(d, rm.pos);
        char snippet[256];
        uint32_t sl = rm.len;
        if (sl > sizeof snippet - 1) sl = sizeof snippet - 1;
        smoo_copy_range(d, rm.pos, sl, snippet, (uint32_t)sizeof snippet);
        for (uint32_t k = 0; k < sl; k++) if (snippet[k] == '\n' || snippet[k] == '\r') snippet[k] = ' ';
        printf("%u %u %u %s\n", rm.pos, rm.len, line + 1, snippet);
        count++;
        uint32_t next = rm.pos + (rm.len > 0 ? rm.len : 1);
        if (next <= from) next = from + 1;
        from = next;
        if (from > d->total_len) break;
    }
    fprintf(stderr, "matches=%d\n", count);
    smoo_doc_free(d);
    return (failed || count == 0) ? 1 : 0;
}

static int smoo_cli_lineop(const char *path, const char *opname, int line1, int line2) {
    CPLUS_NULLABLE SmooDoc *d = smoo_doc_from_file(path);
    if (d == NULL) {
        fprintf(stderr, "smoo: cannot open %s\n", path);
        return 1;
    }
    int op = 0;
    if (strcmp(opname, "duplicate") == 0) op = SMOO_LINEOP_DUPLICATE;
    else if (strcmp(opname, "up") == 0) op = SMOO_LINEOP_MOVE_UP;
    else if (strcmp(opname, "down") == 0) op = SMOO_LINEOP_MOVE_DOWN;
    else if (strcmp(opname, "comment") == 0) op = SMOO_LINEOP_COMMENT;
    else if (strcmp(opname, "indent") == 0) op = SMOO_LINEOP_INDENT;
    else if (strcmp(opname, "outdent") == 0) op = SMOO_LINEOP_OUTDENT;
    else if (strcmp(opname, "delete") == 0) op = SMOO_LINEOP_DELETE;
    else if (strcmp(opname, "trim") == 0) op = SMOO_LINEOP_TRIM;
    if (op == 0) {
        fprintf(stderr, "smoo: unknown line op %s\n", opname);
        smoo_doc_free(d);
        return 2;
    }
    uint32_t nl = smoo_line_count(d);
    if (line1 < 1) line1 = 1;
    if (line2 < line1) line2 = line1;
    if ((uint32_t)line1 > nl) line1 = (int)nl;
    if ((uint32_t)line2 > nl) line2 = (int)nl;
    uint32_t lo = smoo_line_start(d, (uint32_t)(line1 - 1));
    uint32_t hi = smoo_line_end(d, (uint32_t)(line2 - 1));
    uint32_t olo = 0, ohi = 0;
    smoo_line_op(d, op, lo, hi, smoo_comment_prefix(path), 4, &olo, &ohi);
    uint32_t n = d->total_len;
    CPLUS_NULLABLE char *out = (CPLUS_NULLABLE char *)malloc((size_t)n + 1);
    if (out != NULL) {
        uint32_t got = smoo_to_string(d, out, n + 1);
        if (fwrite(out, 1, got, stdout) != got) { /* best effort on a closed pipe */ }
        free(out);
    }
    smoo_doc_free(d);
    return 0;
}

int main(int argc, char **argv) {
    CPLUS_NULLABLE const char *path = NULL;
    CPLUS_NULLABLE const char *folder = NULL;
    CPLUS_NULLABLE const char *shot_out = NULL;
    CPLUS_NULLABLE const char *shot_scene = NULL;
    const char *positional[16];
    int npositional = 0;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--selftest") == 0) {
            const char *r = smoo_selftest_run();
            printf("%s\n", r);
            return strstr(r, "PASS") != NULL ? 0 : 1;
        } else if (strcmp(argv[i], "--version") == 0) {
            printf("smoo 3.1.0 (C+ native editor)\n");
            return 0;
        } else if (strcmp(argv[i], "--save") == 0 && i + 1 < argc) {
            return smoo_cli_save(argv[i + 1]);
        } else if (strcmp(argv[i], "--settings") == 0) {
            return smoo_cli_settings();
        } else if (strcmp(argv[i], "--set") == 0 && i + 2 < argc) {
            return smoo_cli_set(argv[i + 1], argv[i + 2]);
        } else if (strcmp(argv[i], "--regex") == 0 && i + 2 < argc) {
            int icase = i + 3 < argc && strcmp(argv[i + 3], "--icase") == 0;
            return smoo_cli_regex(argv[i + 1], argv[i + 2], icase, NULL);
        } else if (strcmp(argv[i], "--regex-replace") == 0 && i + 3 < argc) {
            int icase = i + 4 < argc && strcmp(argv[i + 4], "--icase") == 0;
            return smoo_cli_regex(argv[i + 1], argv[i + 2], icase, argv[i + 3]);
        } else if (strcmp(argv[i], "--lineop") == 0 && i + 3 < argc) {
            int l2 = i + 4 < argc ? atoi(argv[i + 4]) : atoi(argv[i + 3]);
            return smoo_cli_lineop(argv[i + 1], argv[i + 2], atoi(argv[i + 3]), l2);
        } else if (strcmp(argv[i], "--screenshot") == 0 && i + 2 < argc) {
            shot_out = argv[i + 1];
            shot_scene = argv[i + 2];
            i += 2;
        } else if (strcmp(argv[i], "--bench-ui") == 0 && i + 1 < argc) {
            int frames = i + 2 < argc && argv[i + 2][0] != '-' ? atoi(argv[i + 2]) : 60;
            return smoo_bench_ui_run(argv[i + 1], frames);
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
            if (npositional < 16) positional[npositional++] = argv[i];
        }
    }
    if (shot_out != NULL) {
        smoo_gui_set_screenshot(shot_out, shot_scene);
        for (int k = 0; k < npositional; k++) {
            if (smoo_path_is_dir(positional[k])) {
                if (folder == NULL) folder = positional[k];
            } else {
                if (path == NULL) path = positional[k];
                else smoo_gui_add_file(positional[k]);
            }
        }
        smoo_run_gui(path, folder);
        return 0;
    }
    for (int k = 0; k < npositional; k++) {
        if (smoo_path_is_dir(positional[k])) folder = positional[k];
        else path = positional[k];
    }
    smoo_run_gui(path, folder);
    return 0;
}
