/*
 * smoo_core.h — piece-table text buffer core for smoo.
 * Paged-arena storage, undo/redo snapshots and the public editing API.
 * Compiled in C+'s default checked mode.
 */
#ifndef SMOO_CORE_H
#define SMOO_CORE_H
#include <stdint.h>
#include <stddef.h>
#include "cplus/cplus.h"

#define SMOO_PAGE_BYTES 4096
#define SMOO_MAX_PIECES 1024
#define SMOO_UNDO_DEPTH 64
#define SMOO_ADD_CHUNK 65536
#define SMOO_ADD_MAX_CHUNKS 256
#define SMOO_SRC_ORIG 0
#define SMOO_SRC_ADD 1

typedef struct SmooPage {
    struct SmooPage *CPLUS_NULLABLE next;
    uint32_t used;
    uint32_t cap;
    CPLUS_NULLABLE unsigned char *data;
} SmooPage;

typedef struct {
    CPLUS_NULLABLE SmooPage *head;
    CPLUS_NULLABLE SmooPage *tail;
    uint32_t pages;
    uint64_t bytes;
} SmooArena;

typedef struct {
    uint32_t start;
    uint32_t len;
    uint8_t src;
} SmooPiece;

typedef struct {
    uint32_t npieces;
    uint32_t add_len;
    uint32_t total_len;
    SmooPiece pieces[SMOO_MAX_PIECES];
} SmooSnapshot;

typedef struct SmooDoc {
    SmooArena arena;
    CPLUS_NULLABLE unsigned char *orig;
    uint32_t orig_len;
    CPLUS_NULLABLE unsigned char *chunks[SMOO_ADD_MAX_CHUNKS];
    uint32_t nchunks;
    uint32_t add_len;
    SmooPiece pieces[SMOO_MAX_PIECES];
    uint32_t npieces;
    uint32_t total_len;
    CPLUS_NULLABLE SmooSnapshot *undo;
    CPLUS_NULLABLE SmooSnapshot *redo;
    int undo_count;
    int redo_count;
} SmooDoc;


CPLUS_NULLABLE SmooDoc *smoo_doc_from_file(const char *path);
int smoo_doc_save_file(const SmooDoc *d, const char *path);
int smoo_doc_set_text(CPLUS_NULLABLE SmooDoc *d, const char *text, uint32_t len);
int smoo_insert(CPLUS_NULLABLE SmooDoc *d, uint32_t pos, CPLUS_NULLABLE const char *text, uint32_t len);
int smoo_delete(CPLUS_NULLABLE SmooDoc *d, uint32_t pos, uint32_t len);
int smoo_undo(CPLUS_NULLABLE SmooDoc *d);
int smoo_redo(CPLUS_NULLABLE SmooDoc *d);
uint32_t smoo_to_string(const SmooDoc *d, char *out, uint32_t cap);
void smoo_stats_bytes(CPLUS_NULLABLE const char *text, size_t len, CPLUS_NULLABLE int *lines, CPLUS_NULLABLE int *words, CPLUS_NULLABLE int *chars);
void smoo_run_gui(CPLUS_NULLABLE const char *path);

#endif
