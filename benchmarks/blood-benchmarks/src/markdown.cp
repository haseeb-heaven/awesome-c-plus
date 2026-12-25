/* Markdown rendering benchmark — C+ port of benches/markdown/c/main.c
 * (anomalyco/blood-benchmarks) using system md4c via FFI:
 *   markdown <commonmark|gfm> <file>
 * Renders the document to HTML on stdout with the same dialect flags as the
 * C rival (MD_DIALECT_COMMONMARK, or GFM tables/strikethrough/tasklists/
 * permissive autolinks matching pkg/md Options.gfm()). */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cplus/cplus.h"
#include "md4c-html.h"

typedef struct {
    char *data;
    size_t len;
    size_t cap;
    int oom;
} OutBuf;

static void append_cb(const MD_CHAR *chunk, MD_SIZE size, void *ud) {
    OutBuf *b = (OutBuf *)ud;
    if (b->oom || size == 0) return;
    size_t n = (size_t)size;
    if (n > b->cap - b->len) {
        b->oom = 1;
        return;
    }
    memcpy(b->data + b->len, chunk, n);
    b->len += n;
}

int main(int argc, char **argv) {
    if (argc != 3) {
        fprintf(stderr, "usage: markdown <commonmark|gfm> <file>\n");
        return 2;
    }
    const char *dialect = *(argv + 1);
    const char *path = *(argv + 2);
    unsigned pflags = 0;
    if (strcmp(dialect, "commonmark") == 0) {
        pflags = MD_DIALECT_COMMONMARK;
    } else if (strcmp(dialect, "gfm") == 0) {
        pflags = MD_FLAG_PERMISSIVEAUTOLINKS
               | MD_FLAG_TABLES
               | MD_FLAG_STRIKETHROUGH
               | MD_FLAG_TASKLISTS;
    } else {
        fprintf(stderr, "usage: markdown <commonmark|gfm> <file>\n");
        return 2;
    }

    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        fprintf(stderr, "error: cannot open %s\n", path);
        return 1;
    }
    long sz = -1;
    if (fseek(f, 0, SEEK_END) == 0) {
        sz = ftell(f);
        if (fseek(f, 0, SEEK_SET) != 0) sz = -1;
    }
    int size_ok = sz >= 0;
    size_t len = size_ok ? (size_t)sz : 0;
    managed char *in_buf = cplus_new_array(char, len + 1);
    size_t got = 0;
    if (size_ok) got = fread(in_buf, 1, len, f);
    fclose(f);
    if (!size_ok || got != len) {
        fprintf(stderr, "error: cannot read %s\n", path);
        return 1;
    }
    in_buf[len] = '\0';

    size_t out_cap = len * 4 + 1024;
    managed char *out_data = cplus_new_array(char, out_cap);
    if (out_data == NULL) return 1;
    OutBuf out;
    out.data = out_data;
    out.len = 0;
    out.cap = out_cap;
    out.oom = 0;

    unsigned rflags = MD_HTML_FLAG_XHTML | MD_HTML_FLAG_SKIP_UTF8_BOM;
    int rc = md_html(in_buf, (MD_SIZE)got, append_cb, &out, pflags, rflags);
    if (rc != 0 || out.oom) {
        fprintf(stderr, "markdown: render failed (rc=%d oom=%d)\n", rc, out.oom);
        return 1;
    }
    if (out.len > 0 && fwrite(out.data, 1, out.len, stdout) != out.len) return 1;
    return 0;
}
