/* smoo - minimal native text editor * Piece-table text buffer backed by a paged arena.
 * Written in C+ (.cp); compiles with c+ build --release.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <strings.h>
#include <dirent.h>
#include <sys/stat.h>
#include <time.h>
#include "cplus/cplus.h"
#include "smoo_core.h"
#include "stdlib/gfx_sdl3.hp"
#include "stdlib/input.hp"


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
        p->data = (unsigned char *)malloc((size_t)cap);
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
    SmooPage *p = a->head;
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

static CPLUS_NULLABLE SmooDoc *smoo_doc_new(void) {
    CPLUS_NULLABLE SmooDoc *d = (CPLUS_NULLABLE SmooDoc *)calloc(1, sizeof(SmooDoc));
    if (d == NULL) return NULL;
    d->undo = (SmooSnapshot *)smoo_arena_alloc(&d->arena, sizeof(SmooSnapshot) * SMOO_UNDO_DEPTH);
    d->redo = (SmooSnapshot *)smoo_arena_alloc(&d->arena, sizeof(SmooSnapshot) * SMOO_UNDO_DEPTH);
    if (d->undo == NULL || d->redo == NULL) return NULL;
    return d;
}

static void smoo_doc_free(CPLUS_NULLABLE SmooDoc *d) {
    if (d == NULL) return;
    for (uint32_t i = 0; i < d->nchunks; i++) free(d->chunks[i]);
    smoo_arena_free(&d->arena);
    free(d);
}

static int smoo_snapshot_take(SmooDoc *d, SmooSnapshot *s) {
    s->npieces = d->npieces;
    s->add_len = d->add_len;
    s->total_len = d->total_len;
    for (uint32_t i = 0; i < d->npieces; i++) s->pieces[i] = d->pieces[i];
    return 1;
}

static void smoo_snapshot_restore(SmooDoc *d, const SmooSnapshot *s) {
    d->npieces = s->npieces;
    d->add_len = s->add_len;
    d->total_len = s->total_len;
    for (uint32_t i = 0; i < s->npieces; i++) d->pieces[i] = s->pieces[i];
}

static void smoo_push_undo(SmooDoc *d) {
    if (d->undo_count == SMOO_UNDO_DEPTH) {
        for (int i = 1; i < SMOO_UNDO_DEPTH; i++) d->undo[i - 1] = d->undo[i];
        d->undo_count--;
    }
    smoo_snapshot_take(d, &d->undo[d->undo_count]);
    d->undo_count++;
    d->redo_count = 0;
}

static uint32_t smoo_add_append(SmooDoc *d, const char *text, uint32_t len) {
    if (len == 0) return d->add_len;
    if ((uint64_t)d->add_len + (uint64_t)len > (uint64_t)SMOO_ADD_CHUNK * (uint64_t)SMOO_ADD_MAX_CHUNKS) {
        return UINT32_MAX;
    }
    uint32_t start = d->add_len;
    uint32_t done = 0;
    while (done < len) {
        uint32_t off = d->add_len % SMOO_ADD_CHUNK;
        uint32_t ci = d->add_len / SMOO_ADD_CHUNK;
        if (ci >= SMOO_ADD_MAX_CHUNKS) return UINT32_MAX;
        if (d->chunks[ci] == NULL) {
            d->chunks[ci] = (CPLUS_NULLABLE unsigned char *)malloc(SMOO_ADD_CHUNK);
            if (d->chunks[ci] == NULL) return UINT32_MAX;
            d->nchunks++;
        }
        uint32_t room = SMOO_ADD_CHUNK - off;
        uint32_t take = len - done;
        if (take > room) take = room;
        memcpy(d->chunks[ci] + off, text + done, (size_t)take);
        d->add_len += take;
        done += take;
    }
    return start;
}

static void smoo_locate(const SmooDoc *d, uint32_t pos, uint32_t *out_piece, uint32_t *out_off) {
    uint32_t acc = 0;
    for (uint32_t i = 0; i < d->npieces; i++) {
        uint32_t plen = d->pieces[i].len;
        if (pos <= acc + plen) {
            *out_piece = i;
            *out_off = pos - acc;
            return;
        }
        acc += plen;
    }
    *out_piece = d->npieces;
    *out_off = 0;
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

static int smoo_split_at(SmooDoc *d, uint32_t pos) {
    if (pos >= d->total_len) return (int)d->npieces;
    uint32_t p = 0;
    uint32_t off = 0;
    smoo_locate(d, pos, &p, &off);
    if (off == 0) return (int)p;
    if (d->npieces + 1 > SMOO_MAX_PIECES) return -1;
    SmooPiece a = d->pieces[p];
    SmooPiece first = a;
    first.len = (uint32_t)off;
    SmooPiece second = a;
    second.start = a.start + (uint32_t)off;
    second.len = a.len - (uint32_t)off;
    d->pieces[p] = first;
    for (uint32_t i = d->npieces; i > p + 1; i--) d->pieces[i] = d->pieces[i - 1];
    d->pieces[p + 1] = second;
    d->npieces++;
    return (int)(p + 1);
}

int smoo_insert(CPLUS_NULLABLE SmooDoc *d, uint32_t pos, CPLUS_NULLABLE const char *text, uint32_t len) {
    if (d == NULL || text == NULL) return 0;
    if (pos > d->total_len) return 0;
    if (len == 0) return 1;
    if (d->npieces + 2 > SMOO_MAX_PIECES) return 0;
    SmooSnapshot snap;
    smoo_snapshot_take(d, &snap);
    uint32_t add_start = smoo_add_append(d, text, len);
    if (add_start == UINT32_MAX) return 0;
    int idx = smoo_split_at(d, pos);
    if (idx < 0) {
        d->add_len = snap.add_len;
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
    if (d->undo_count == SMOO_UNDO_DEPTH) {
        for (int i = 1; i < SMOO_UNDO_DEPTH; i++) d->undo[i - 1] = d->undo[i];
        d->undo_count--;
    }
    d->undo[d->undo_count] = snap;
    d->undo_count++;
    d->redo_count = 0;
    return 1;
}

int smoo_delete(CPLUS_NULLABLE SmooDoc *d, uint32_t pos, uint32_t len) {
    if (d == NULL) return 0;
    if (pos > d->total_len) return 0;
    if (len > d->total_len - pos) len = d->total_len - pos;
    if (len == 0) return 1;
    SmooSnapshot snap;
    smoo_snapshot_take(d, &snap);
    int i1 = smoo_split_at(d, pos);
    if (i1 < 0) return 0;
    int i2 = smoo_split_at(d, pos + len);
    if (i2 < 0) {
        smoo_snapshot_restore(d, &snap);
        return 0;
    }
    uint32_t a = (uint32_t)i1;
    uint32_t b = (uint32_t)i2;
    uint32_t removed = b - a;
    for (uint32_t i = b; i < d->npieces; i++) d->pieces[i - removed] = d->pieces[i];
    d->npieces -= removed;
    d->total_len -= len;
    smoo_merge_pieces(d);
    if (d->undo_count == SMOO_UNDO_DEPTH) {
        for (int i = 1; i < SMOO_UNDO_DEPTH; i++) d->undo[i - 1] = d->undo[i];
        d->undo_count--;
    }
    d->undo[d->undo_count] = snap;
    d->undo_count++;
    d->redo_count = 0;
    return 1;
}

int smoo_undo(CPLUS_NULLABLE SmooDoc *d) {
    if (d == NULL || d->undo_count == 0) return 0;
    smoo_snapshot_take(d, &d->redo[d->redo_count]);
    d->redo_count++;
    d->undo_count--;
    smoo_snapshot_restore(d, &d->undo[d->undo_count]);
    return 1;
}

int smoo_redo(CPLUS_NULLABLE SmooDoc *d) {
    if (d == NULL || d->redo_count == 0) return 0;
    smoo_snapshot_take(d, &d->undo[d->undo_count]);
    d->undo_count++;
    d->redo_count--;
    smoo_snapshot_restore(d, &d->redo[d->redo_count]);
    return 1;
}

static uint8_t smoo_byte_at(const SmooDoc *d, const SmooPiece *pc, uint32_t off) {
    if (pc->src == SMOO_SRC_ORIG) return d->orig[pc->start + off];
    uint32_t g = pc->start + off;
    uint32_t ci = g / SMOO_ADD_CHUNK;
    uint32_t co = g % SMOO_ADD_CHUNK;
    return d->chunks[ci][co];
}

uint32_t smoo_to_string(const SmooDoc *d, char *out, uint32_t cap) {
    uint32_t w = 0;
    for (uint32_t i = 0; i < d->npieces; i++) {
        const SmooPiece *pc = &d->pieces[i];
        for (uint32_t j = 0; j < pc->len && w + 1 < cap; j++) {
            out[w++] = (char)smoo_byte_at(d, pc, j);
        }
    }
    if (cap > 0) out[w] = '\0';
    return w;
}

static void smoo_doc_reset(SmooDoc *d) {
    d->orig = NULL;
    d->orig_len = 0;
    d->npieces = 0;
    d->total_len = 0;
    d->add_len = 0;
    d->undo_count = 0;
    d->redo_count = 0;
}

int smoo_doc_set_text(CPLUS_NULLABLE SmooDoc *d, const char *text, uint32_t len) {
    if (d == NULL) return 0;
    smoo_doc_reset(d);
    if (len == 0) return 1;
    d->orig = (unsigned char *)smoo_arena_alloc(&d->arena, len);
    if (d->orig == NULL) return 0;
    memcpy(d->orig, text, len);
    d->orig_len = len;
    SmooPiece p;
    p.start = 0;
    p.len = len;
    p.src = SMOO_SRC_ORIG;
    d->pieces[0] = p;
    d->npieces = 1;
    d->total_len = len;
    return 1;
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

CPLUS_NULLABLE SmooDoc *smoo_doc_from_file(const char *path) {
    size_t got = 0;
    CPLUS_NULLABLE char *buf = smoo_read_file(path, &got);
    if (buf == NULL) return NULL;
    CPLUS_NULLABLE SmooDoc *d = smoo_doc_new();
    if (d == NULL) {
        free(buf);
        return NULL;
    }
    if (!smoo_doc_set_text(d, buf, (uint32_t)got)) {
        smoo_doc_free(d);
        free(buf);
        return NULL;
    }
    free(buf);
    return d;
}

int smoo_doc_save_file(const SmooDoc *d, const char *path) {
    uint32_t n = d->total_len;
    CPLUS_NULLABLE char *buf = (CPLUS_NULLABLE char *)malloc((size_t)n + 1);
    if (buf == NULL) return 0;
    smoo_to_string(d, buf, n + 1);
    FILE *f = fopen(path, "wb");
    if (f == NULL) {
        free(buf);
        return 0;
    }
    size_t wrote = fwrite(buf, 1, n, f);
    fclose(f);
    free(buf);
    return wrote == (size_t)n;
}

void smoo_stats_bytes(CPLUS_NULLABLE const char *text, size_t len, CPLUS_NULLABLE int *lines, CPLUS_NULLABLE int *words, CPLUS_NULLABLE int *chars) {
    const char *p = text;
    int l = 0;
    int w = 0;
    int in_word = 0;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)p[i];
        if (c == '\n') l++;
        int space = (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v');
        if (!space && !in_word) w++;
        in_word = !space;
    }
    if (len > 0 && p[len - 1] != '\n') l++;
    if (lines != NULL) *lines = l;
    if (words != NULL) *words = w;
    if (chars != NULL) *chars = (int)len;
}

static int smoo_selftest(void) {
    int pass = 0;
    int total = 0;
    char buf[1024];
    CPLUS_NULLABLE SmooDoc *d = smoo_doc_new();
    if (d == NULL) {
        printf("SELFTEST FAIL: out of memory\n");
        return 1;
    }
    total++;
    if (smoo_insert(d, 0, "hello world", 11) && d->total_len == 11 && d->npieces == 1) {
        smoo_to_string(d, buf, sizeof(buf));
        if (strcmp(buf, "hello world") == 0) pass++;
        else printf("FAIL: insert text = '%s'\n", buf);
    } else printf("FAIL: insert into empty\n");

    total++;
    if (smoo_insert(d, 5, " C+", 3) && d->total_len == 14) {
        smoo_to_string(d, buf, sizeof(buf));
        if (strcmp(buf, "hello C+ world") == 0 && d->npieces == 3) pass++;
        else printf("FAIL: insert middle = '%s' pieces=%u\n", buf, d->npieces);
    } else printf("FAIL: insert middle\n");

    total++;
    if (smoo_delete(d, 5, 3)) {
        smoo_to_string(d, buf, sizeof(buf));
        if (strcmp(buf, "hello world") == 0 && d->total_len == 11) pass++;
        else printf("FAIL: delete middle = '%s'\n", buf);
    } else printf("FAIL: delete middle\n");

    total++;
    if (smoo_insert(d, 11, "!", 1)) {
        smoo_to_string(d, buf, sizeof(buf));
        if (strcmp(buf, "hello world!") == 0) pass++;
        else printf("FAIL: append = '%s'\n", buf);
    } else printf("FAIL: append\n");

    total++;
    if (smoo_undo(d)) {
        smoo_to_string(d, buf, sizeof(buf));
        if (strcmp(buf, "hello world") == 0) pass++;
        else printf("FAIL: undo = '%s'\n", buf);
    } else printf("FAIL: undo returned 0\n");

    total++;
    if (smoo_redo(d)) {
        smoo_to_string(d, buf, sizeof(buf));
        if (strcmp(buf, "hello world!") == 0) pass++;
        else printf("FAIL: redo = '%s'\n", buf);
    } else printf("FAIL: redo returned 0\n");

    total++;
    /* force add-buffer spill across multiple 64 KiB chunks */
    uint32_t big_len = 150000;
    CPLUS_NULLABLE char *big = (CPLUS_NULLABLE char *)malloc((size_t)big_len + 1);
    if (big != NULL) {
        for (uint32_t i = 0; i < big_len; i++) big[i] = (char)('a' + (int)(i % 26));
        big[big_len] = '\0';
        int ok = smoo_insert(d, 0, big, big_len);
        if (ok && d->total_len == big_len + 12) {
            CPLUS_NULLABLE char *out = (CPLUS_NULLABLE char *)malloc((size_t)d->total_len + 1);
            if (out != NULL) {
                smoo_to_string(d, out, d->total_len + 1);
                int good = (memcmp(out, big, big_len) == 0) && strcmp(out + big_len, "hello world!") == 0;
                if (good && d->nchunks >= 3) pass++;
                else printf("FAIL: big insert chunks=%u len=%u\n", d->nchunks, d->total_len);
                free(out);
            } else printf("FAIL: big insert alloc\n");
        } else printf("FAIL: big insert len=%u ok=%d\n", d->total_len, ok);
        free(big);
    } else printf("FAIL: big alloc\n");

    total++;
    if (smoo_undo(d) && d->total_len == 12) pass++;
    else printf("FAIL: undo big insert len=%u\n", d->total_len);

    total++;
    int lines = 0, words = 0, chars = 0;
    smoo_stats_bytes("one two\nthree\n", 14, &lines, &words, &chars);
    if (lines == 2 && words == 3 && chars == 14) pass++;
    else printf("FAIL: stats lines=%d words=%d chars=%d\n", lines, words, chars);

    total++;
    const char *tmp = "/tmp/smoo_selftest.txt";
    int saved = smoo_doc_save_file(d, tmp);
    CPLUS_NULLABLE SmooDoc *d2 = smoo_doc_from_file(tmp);
    if (saved && d2 != NULL) {
        CPLUS_NULLABLE char *a = (CPLUS_NULLABLE char *)malloc((size_t)d->total_len + 1);
        CPLUS_NULLABLE char *b = (CPLUS_NULLABLE char *)malloc((size_t)d2->total_len + 1);
        if (a != NULL && b != NULL) {
            smoo_to_string(d, a, d->total_len + 1);
            smoo_to_string(d2, b, d2->total_len + 1);
            if (strcmp(a, b) == 0 && d->total_len == d2->total_len) pass++;
            else printf("FAIL: roundtrip mismatch\n");
        }
        free(a);
        free(b);
    } else printf("FAIL: save/load saved=%d\n", saved);
    if (d2 != NULL) smoo_doc_free(d2);
    remove(tmp);

    total++;
    if (d->arena.pages >= 2 && d->arena.bytes > 0) pass++;
    else printf("FAIL: arena pages=%u bytes=%llu\n", d->arena.pages, (unsigned long long)d->arena.bytes);

    printf("smoo selftest: pieces=%u total=%u arena_pages=%u arena_bytes=%llu\n",
           d->npieces, d->total_len, d->arena.pages, (unsigned long long)d->arena.bytes);
    smoo_doc_free(d);
    if (pass == total) {
        printf("SELFTEST PASS %d/%d\n", pass, total);
        return 0;
    }
    printf("SELFTEST FAIL %d/%d\n", pass, total);
    return 1;
}

static const char *smoo_basename(const char *path) {
    const char *base = path;
    for (const char *p = path; *p != '\0'; p++) {
        if (*p == '/') base = p + 1;
    }
    return base;
}

/* ------------------------------------------------- workspace (file tree) */

typedef struct {
    char name[256];
    char path[768];
} SmooFile;

static int smoo_is_text_ext(const char *name) {
    const char *dot = strrchr(name, '.');
    if (dot == NULL) return 0;
    return strcasecmp(dot, ".md") == 0 || strcasecmp(dot, ".markdown") == 0 ||
           strcasecmp(dot, ".mdx") == 0 || strcasecmp(dot, ".txt") == 0;
}

static int smoo_scan_dir(const char *dir, SmooFile *out, int max) {
    DIR *d = opendir(dir);
    if (d == NULL) return 0;
    int n = 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL && n < max) {
        if (e->d_name[0] == '.' || !smoo_is_text_ext(e->d_name)) continue;
        snprintf(out[n].name, sizeof(out[n].name), "%s", e->d_name);
        snprintf(out[n].path, sizeof(out[n].path), "%s/%s", dir, e->d_name);
        n++;
    }
    closedir(d);
    for (int i = 1; i < n; i++) {
        SmooFile key = out[i];
        int j = i - 1;
        while (j >= 0 && strcasecmp(out[j].name, key.name) > 0) {
            out[j + 1] = out[j];
            j--;
        }
        out[j + 1] = key;
    }
    return n;
}

static int smoo_grep_dir(const char *dir, const char *word) {
    SmooFile files[256];
    int n = smoo_scan_dir(dir, files, 256);
    int hits = 0;
    for (int fi = 0; fi < n; fi++) {
        FILE *f = fopen(files[fi].path, "r");
        if (f == NULL) continue;
        char line[1024];
        int lineno = 0;
        while (fgets(line, sizeof line, f) != NULL) {
            lineno++;
            if (strcasestr(line, word) != NULL) {
                size_t ll = strlen(line);
                while (ll > 0 && (line[ll - 1] == '\n' || line[ll - 1] == '\r')) line[--ll] = '\0';
                printf("%s:%d: %s\n", files[fi].name, lineno, line);
                hits++;
            }
        }
        fclose(f);
    }
    return hits;
}

static void smoo_gui_set_title(cplus_gfx_window *g, const char *path) {
    char title[512];
    if (path != NULL && path[0] != '\0') {
        snprintf(title, sizeof(title), "smoo - %s", smoo_basename(path));
    } else {
        snprintf(title, sizeof(title), "smoo");
    }
    SDL_SetWindowTitle(g->window, title);
}

static int smoo_find_fwd(const char *buf, uint32_t len, uint32_t from, const char *q, uint32_t *pos) {
    size_t ql = strlen(q);
    if (ql == 0 || ql > (size_t)len) return 0;
    if (from + ql > len) return 0;
    for (uint32_t i = from; i + ql <= len; i++) {
        size_t k = 0;
        while (k < ql && tolower((unsigned char)buf[i + k]) == tolower((unsigned char)q[k])) k++;
        if (k == ql) {
            *pos = i;
            return 1;
        }
    }
    return 0;
}

static int smoo_find_back(const char *buf, uint32_t len, uint32_t from, const char *q, uint32_t *pos) {
    size_t ql = strlen(q);
    if (ql == 0 || ql > (size_t)len) return 0;
    uint32_t start = from > len ? len - (uint32_t)ql : from;
    for (uint32_t i = start + 1; i > 0; i--) {
        uint32_t at = i - 1;
        if (at + ql > len) continue;
        size_t k = 0;
        while (k < ql && tolower((unsigned char)buf[at + k]) == tolower((unsigned char)q[k])) k++;
        if (k == ql) {
            *pos = at;
            return 1;
        }
    }
    return 0;
}

static double smoo_now_sec(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

void smoo_run_gui(CPLUS_NULLABLE const char *path) {
    cplus_gfx_window g = {0};
    if (!cplus_gfx_open(&g, "smoo", 1080, 680)) return;
    SDL_StartTextInput(g.window);

    /* workspace: a directory argument opens the file tree; a file argument
     * opens its folder as the workspace and loads that file. */
    char workspace[768];
    workspace[0] = '\0';
    char start_file[768];
    start_file[0] = '\0';
    SmooFile files[128];
    int nfiles = 0;
    if (path != NULL && path[0] != '\0') {
        struct stat stt;
        if (stat(path, &stt) == 0 && S_ISDIR(stt.st_mode)) {
            snprintf(workspace, sizeof workspace, "%s", path);
        } else {
            snprintf(start_file, sizeof start_file, "%s", path);
            snprintf(workspace, sizeof workspace, "%s", path);
            char *slash = strrchr(workspace, '/');
            if (slash != NULL) *slash = '\0';
            else snprintf(workspace, sizeof workspace, ".");
        }
        nfiles = smoo_scan_dir(workspace, files, 128);
        if (start_file[0] == '\0' && nfiles > 0) snprintf(start_file, sizeof start_file, "%s", files[0].path);
    }
    int sidebar_on = nfiles > 0 ? 1 : 0;
    int sidebar_w = 220;

    CPLUS_NULLABLE SmooDoc *doc = smoo_doc_new();
    if (doc == NULL) {
        cplus_gfx_close(&g);
        return;
    }
    char cur_path[768];
    cur_path[0] = '\0';
    if (start_file[0] != '\0') {
        CPLUS_NULLABLE SmooDoc *loaded = smoo_doc_from_file(start_file);
        if (loaded != NULL) {
            smoo_doc_free(doc);
            doc = loaded;
            snprintf(cur_path, sizeof cur_path, "%s", start_file);
        }
    }
    smoo_gui_set_title(&g, cur_path);

    uint32_t cursor = doc->total_len;
    uint32_t view_first = 0;
    int running = 1;
    int dirty = 0;
    int line_h = 16;
    int32_t win_w = 1080;
    int32_t win_h = 680;
    SDL_GetWindowSize(g.window, &win_w, &win_h);
    int visible_rows = (win_h - 100) / line_h;
    if (visible_rows < 1) visible_rows = 1;

    /* find & replace bar (Cmd+F / Cmd+H) */
    int find_open = 0;
    int replace_open = 0;
    int find_focus = 0; /* 1 = query, 2 = replacement */
    char find_q[128];
    char repl_q[128];
    find_q[0] = '\0';
    repl_q[0] = '\0';
    int match_len = 0;
    double last_edit = 0.0;

    for (int frame = 0; running; frame++) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_EVENT_QUIT) {
                running = 0;
            } else if (ev.type == SDL_EVENT_WINDOW_RESIZED) {
                win_w = ev.window.data1;
                win_h = ev.window.data2;
                visible_rows = (win_h - 100) / line_h;
                if (visible_rows < 1) visible_rows = 1;
            } else if (ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN && ev.button.button == SDL_BUTTON_LEFT) {
                int mx = ev.button.x;
                int my = ev.button.y;
                if (sidebar_on && mx < sidebar_w && my >= 28) {
                    int row = (my - 28) / 20;
                    if (row >= 0 && row < nfiles) {
                        if (dirty && cur_path[0] != '\0') smoo_doc_save_file(doc, cur_path);
                        CPLUS_NULLABLE SmooDoc *loaded = smoo_doc_from_file(files[row].path);
                        if (loaded != NULL) {
                            smoo_doc_free(doc);
                            doc = loaded;
                            snprintf(cur_path, sizeof cur_path, "%s", files[row].path);
                            cursor = doc->total_len;
                            view_first = 0;
                            dirty = 0;
                            smoo_gui_set_title(&g, cur_path);
                        }
                    }
                }
            } else if (ev.type == SDL_EVENT_TEXT_INPUT) {
                const char *t = ev.text.text;
                if (t == NULL || t[0] == '\0') continue;
                if (find_open && find_focus == 1) {
                    size_t l = strlen(find_q);
                    size_t tl = strlen(t);
                    if (l + tl < sizeof(find_q) - 1) strcat(find_q, t);
                } else if (find_open && find_focus == 2) {
                    size_t l = strlen(repl_q);
                    size_t tl = strlen(t);
                    if (l + tl < sizeof(repl_q) - 1) strcat(repl_q, t);
                } else {
                    uint32_t tl = (uint32_t)strlen(t);
                    if (smoo_insert(doc, cursor, t, tl)) {
                        cursor += tl;
                        dirty = 1;
                        last_edit = smoo_now_sec();
                    }
                }
            } else if (ev.type == SDL_EVENT_KEY_DOWN) {
                SDL_Keycode key = ev.key.key;
                SDL_Keymod mod = SDL_GetModState();
                int cmd_mod = ((mod & SDL_KMOD_GUI) != 0 || (mod & SDL_KMOD_CTRL) != 0);
                if (cmd_mod) {
                    if (key == SDLK_Z) {
                        if ((mod & SDL_KMOD_SHIFT) != 0) smoo_redo(doc);
                        else smoo_undo(doc);
                        if (cursor > doc->total_len) cursor = doc->total_len;
                        dirty = 1;
                        last_edit = smoo_now_sec();
                    } else if (key == SDLK_S) {
                        if (cur_path[0] != '\0' && smoo_doc_save_file(doc, cur_path)) dirty = 0;
                    } else if (key == SDLK_Q) {
                        running = 0;
                    } else if (key == SDLK_F) {
                        find_open = 1;
                        replace_open = 0;
                        find_focus = 1;
                        match_len = 0;
                    } else if (key == SDLK_H) {
                        find_open = 1;
                        replace_open = 1;
                        find_focus = 1;
                        match_len = 0;
                    } else if (key == SDLK_B) {
                        sidebar_on = !sidebar_on;
                    } else if (key == SDLK_R && find_open && find_focus == 2) {
                        /* replace the current match with the replacement text */
                        uint32_t mlen = (uint32_t)strlen(find_q);
                        if (mlen > 0 && cursor + mlen <= doc->total_len) {
                            if (smoo_delete(doc, cursor, mlen)) {
                                uint32_t rl = (uint32_t)strlen(repl_q);
                                if (rl > 0) smoo_insert(doc, cursor, repl_q, rl);
                                cursor += rl;
                                dirty = 1;
                                last_edit = smoo_now_sec();
                            }
                        }
                    }
                    continue;
                }
                if (key == SDLK_ESCAPE && find_open) {
                    find_open = 0;
                    find_focus = 0;
                    continue;
                }
                if (find_open && find_focus != 0) {
                    if (key == SDLK_TAB && replace_open) {
                        find_focus = (find_focus == 1) ? 2 : 1;
                    } else if (key == SDLK_BACKSPACE) {
                        char *field = find_focus == 1 ? find_q : repl_q;
                        size_t l = strlen(field);
                        if (l > 0) field[l - 1] = '\0';
                    } else if (key == SDLK_RETURN || key == SDLK_KP_ENTER || key == SDLK_DOWN || key == SDLK_UP) {
                        uint32_t slen = doc->total_len;
                        CPLUS_NULLABLE char *sbuf = (CPLUS_NULLABLE char *)malloc((size_t)slen + 2);
                        if (sbuf != NULL) {
                            smoo_to_string(doc, sbuf, slen + 1);
                            uint32_t found = 0;
                            int ok = 0;
                            if (key == SDLK_UP || ((mod & SDL_KMOD_SHIFT) != 0 && (key == SDLK_RETURN || key == SDLK_KP_ENTER))) {
                                ok = smoo_find_back(sbuf, slen, cursor > 0 ? cursor - 1 : 0, find_q, &found);
                                if (!ok) ok = smoo_find_back(sbuf, slen, slen, find_q, &found);
                            } else {
                                ok = smoo_find_fwd(sbuf, slen, cursor + (match_len > 0 ? 0 : 1), find_q, &found);
                                if (!ok) ok = smoo_find_fwd(sbuf, slen, 0, find_q, &found);
                            }
                            if (ok) {
                                cursor = found;
                                match_len = (int)strlen(find_q);
                            }
                            free(sbuf);
                        }
                    }
                    continue;
                }
                if (key == SDLK_BACKSPACE) {
                    if (cursor > 0) {
                        if (smoo_delete(doc, cursor - 1, 1)) { cursor--; dirty = 1; last_edit = smoo_now_sec(); }
                    }
                } else if (key == SDLK_DELETE) {
                    if (cursor < doc->total_len) {
                        if (smoo_delete(doc, cursor, 1)) { dirty = 1; last_edit = smoo_now_sec(); }
                    }
                } else if (key == SDLK_RETURN || key == SDLK_KP_ENTER) {
                    if (smoo_insert(doc, cursor, "\n", 1)) { cursor++; dirty = 1; last_edit = smoo_now_sec(); }
                } else if (key == SDLK_LEFT) {
                    if (cursor > 0) cursor--;
                } else if (key == SDLK_RIGHT) {
                    if (cursor < doc->total_len) cursor++;
                } else if (key == SDLK_UP) {
                    if (cursor > 0) cursor--;
                } else if (key == SDLK_DOWN) {
                    if (cursor < doc->total_len) cursor++;
                } else if (key == SDLK_PAGEUP) {
                    if (view_first > (uint32_t)visible_rows) view_first -= (uint32_t)visible_rows;
                    else view_first = 0;
                } else if (key == SDLK_PAGEDOWN) {
                    if (view_first + (uint32_t)visible_rows < doc->total_len) view_first += (uint32_t)visible_rows;
                }
            }
        }

        /* autosave 700 ms after the last edit (Smoo saves as you write) */
        if (dirty && cur_path[0] != '\0' && last_edit > 0.0 && smoo_now_sec() - last_edit > 0.7) {
            if (smoo_doc_save_file(doc, cur_path)) dirty = 0;
        }

        cplus_gfx_clear(&g, 250, 249, 244);
        int text_x = sidebar_on ? sidebar_w + 12 : 12;

        CPLUS_NULLABLE char *buf = (CPLUS_NULLABLE char *)malloc((size_t)doc->total_len + 2);
        if (buf != NULL) {
            smoo_to_string(doc, buf, doc->total_len + 1);
            int lines = 0, words = 0, chars = 0;
            smoo_stats_bytes(buf, doc->total_len, &lines, &words, &chars);
            uint32_t cur_line = 0;
            uint32_t line_start = 0;
            for (uint32_t i = 0; i < cursor && i < doc->total_len; i++) {
                if (buf[i] == '\n') {
                    cur_line++;
                    line_start = i + 1;
                }
            }
            if (cur_line < view_first) view_first = cur_line;
            if (cur_line >= view_first + (uint32_t)visible_rows) view_first = cur_line - (uint32_t)visible_rows + 1;

            if (sidebar_on) {
                cplus_gfx_rect(&g, 0, 0, sidebar_w, (int)win_h - 28, 238, 236, 230);
                cplus_gfx_color(&g, 90, 90, 100);
                char hdr[256];
                snprintf(hdr, sizeof hdr, "WORKSPACE  %s", workspace[0] ? smoo_basename(workspace) : "");
                cplus_gfx_text(&g, 10, 8, hdr);
                for (int fi = 0; fi < nfiles && fi < visible_rows + 4; fi++) {
                    int y = 28 + fi * 20;
                    if (strcmp(files[fi].path, cur_path) == 0) cplus_gfx_rect(&g, 0, y - 3, sidebar_w, 19, 219, 228, 245);
                    cplus_gfx_color(&g, 40, 40, 50);
                    cplus_gfx_text(&g, 12, y, files[fi].name);
                }
                cplus_gfx_color(&g, 150, 150, 160);
                cplus_gfx_text(&g, 10, (int)win_h - 52, "Cmd+B toggles the file tree");
            }

            char linebuf[512];
            uint32_t line_idx = 0;
            int row = 0;
            cplus_gfx_color(&g, 22, 22, 26);
            for (uint32_t i = 0; i <= doc->total_len && row < visible_rows; i++) {
                if (i == doc->total_len || buf[i] == '\n') {
                    if (line_idx >= view_first) {
                        cplus_gfx_text(&g, text_x, 12 + row * line_h, linebuf);
                        row++;
                    }
                    line_idx++;
                    linebuf[0] = '\0';
                    if (i == doc->total_len) break;
                    continue;
                }
                if (line_idx >= view_first) {
                    size_t l = strlen(linebuf);
                    if (l < sizeof(linebuf) - 1) {
                        linebuf[l] = buf[i];
                        linebuf[l + 1] = '\0';
                    }
                }
            }

            if (find_open) {
                int fy = (int)win_h - 62;
                cplus_gfx_rect(&g, 0, fy, (int)win_w, 34, 243, 241, 235);
                cplus_gfx_color(&g, 30, 30, 40);
                char fq[200];
                snprintf(fq, sizeof fq, "Find: %s%s", find_q, find_focus == 1 ? "_" : "");
                cplus_gfx_text(&g, 12, fy + 4, fq);
                if (replace_open) {
                    char rq[200];
                    snprintf(rq, sizeof rq, "Replace: %s%s", repl_q, find_focus == 2 ? "_" : "");
                    cplus_gfx_text(&g, 420, fy + 4, rq);
                }
                cplus_gfx_color(&g, 120, 120, 130);
                cplus_gfx_text(&g, 12, fy + 18, "Enter/Shift+Enter next/prev · Tab switch field · Cmd+R replace · Esc close");
            }

            cplus_gfx_rect(&g, 0, (int)win_h - 28, (int)win_w, 28, 236, 233, 226);
            cplus_gfx_color(&g, 64, 64, 72);
            char status[512];
            snprintf(status, sizeof status, "%s%s  Ln %u, Col %u  %d lines  %d words  %d chars", cur_path[0] ? smoo_basename(cur_path) : "untitled",
                     dirty ? " *" : "", cur_line + 1, cursor - line_start + 1, lines, words, chars);
            cplus_gfx_text(&g, 10, win_h - 20, status);
            free(buf);
        }
        cplus_gfx_present(&g);
        SDL_Delay(16);
    }
    smoo_doc_free(doc);
    cplus_gfx_close(&g);
}

int main(int argc, char **argv) {
    char **args = argv;
    CPLUS_NULLABLE const char *path = NULL;
    for (int i = 1; i < argc; i++) {
        if (strcmp(args[i], "--selftest") == 0) {
            return smoo_selftest();
        } else if (strcmp(args[i], "--version") == 0) {
            printf("smoo 2.0.0 (C+ workspace editor)\n");
            return 0;
        } else if (strcmp(args[i], "--tree") == 0 && i + 1 < argc) {
            SmooFile files[256];
            int n = smoo_scan_dir(args[i + 1], files, 256);
            for (int fi = 0; fi < n; fi++) printf("%s\n", files[fi].name);
            return 0;
        } else if (strcmp(args[i], "--grep") == 0 && i + 2 < argc) {
            return smoo_grep_dir(args[i + 1], args[i + 2]) > 0 ? 0 : 1;
        } else if (strcmp(args[i], "--stats") == 0 && i + 1 < argc) {
            CPLUS_NULLABLE SmooDoc *sd = smoo_doc_from_file(args[i + 1]);
            if (sd == NULL) {
                fprintf(stderr, "smoo: cannot open %s\n", args[i + 1]);
                return 1;
            }
            CPLUS_NULLABLE char *sbuf = (CPLUS_NULLABLE char *)malloc((size_t)sd->total_len + 2);
            if (sbuf != NULL) {
                smoo_to_string(sd, sbuf, sd->total_len + 1);
                int lines = 0, words = 0, chars = 0;
                smoo_stats_bytes(sbuf, sd->total_len, &lines, &words, &chars);
                printf("lines=%d words=%d chars=%d\n", lines, words, chars);
                free(sbuf);
            }
            smoo_doc_free(sd);
            return 0;
        } else if (strcmp(args[i], "--help") == 0 || strcmp(args[i], "-h") == 0) {
            printf("usage: smoo [file|workspace-dir]   open the editor (file tree for a folder)\n");
            printf("       smoo --tree <dir>           headless: list the workspace files\n");
            printf("       smoo --grep <dir> <word>    headless: full-text search in the workspace\n");
            printf("       smoo --stats <file>         headless: lines, words, chars\n");
            printf("       smoo --selftest             run headless piece-table buffer tests\n");
            printf("       smoo --version              print version\n");
            return 0;
        } else if (args[i][0] != '-') {
            path = args[i];
        }
    }
    smoo_run_gui(path);
    return 0;
}
