/*
 * C+ port of slugify.py (worked example for the cplus-anything skill).
 *
 * Idiomatic C+ shown here:
 *   - `class Slug` owns its buffer and frees it in drop(); scope exit is the
 *     only cleanup path (no manual free on the hot path).
 *   - the result is returned as a `Slice` (pointer + length) view into the
 *     owner instead of a bare `char *` with hidden strlen bounds.
 *   - reads one input per stdin line and prints one result line, which is the
 *     protocol scripts/difftest.py drives.
 *
 * Build: sh build.sh
 */
#include "cplus/cplus.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct Slice {
    char *ptr;
    size_t len;
};

class Slug {
    char *buf;
    size_t cap;
    size_t len;
    int pending_dash;

    Slug(size_t capacity) {
        this->cap = capacity > 0 ? capacity : 1;
        this->buf = (char *)malloc(this->cap);
        this->len = 0;
        this->pending_dash = 0;
        if (this->buf) this->buf[0] = 0;
    }

    void feed(struct Slice text) {
        if (!this->buf) return;
        for (size_t i = 0; i < text.len; i++) {
            char c = text.ptr[i];
            if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
            int is_alnum = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
            if (is_alnum) {
                if (this->pending_dash && this->len > 0 && this->len + 2 < this->cap) {
                    this->buf[this->len++] = '-';
                }
                this->pending_dash = 0;
                if (this->len + 2 < this->cap) {
                    this->buf[this->len++] = c;
                }
            } else if (this->len > 0) {
                this->pending_dash = 1;
            }
        }
        this->buf[this->len] = 0;
    }

    struct Slice slice(void) {
        struct Slice s;
        s.ptr = this->buf ? this->buf : (char *)"";
        s.len = this->buf ? this->len : 0;
        return s;
    }

    void drop(void) {
        if (this->buf) free(this->buf);
        this->buf = nullptr;
        this->len = 0;
        this->cap = 0;
    }
};

int main(void) {
    char *line = nullptr;
    size_t line_cap = 0;
    ssize_t n;
    while ((n = getline(&line, &line_cap, stdin)) > 0) {
        while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = 0;
        Slug slug = Slug((size_t)n + 4);
        struct Slice input;
        input.ptr = line;
        input.len = (size_t)n;
        slug.feed(input);
        struct Slice result = slug.slice();
        if (result.len > 0) {
            size_t wrote = fwrite(result.ptr, 1, result.len, stdout);
            (void)wrote;
        }
        fputc('\n', stdout);
    }
    free(line);
    return 0;
}
