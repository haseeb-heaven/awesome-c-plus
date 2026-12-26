/* cgimp - raster image editor in C+.
 *
 * Shared types and small helpers used by every cgimp translation unit:
 *   cgimp_image.hp   RGBA bitmap class-free struct, pixel blending, stb_image IO
 *   cgimp_filter.hp  gaussian blur, unsharp sharpen, levels, threshold, grayscale, invert
 *   cgimp_ops.hp     resize, crop, rotate, flip, flood fill, brush/pencil/eraser strokes
 *   cgimp_sel.hp     rectangle and lasso selection masks
 *   cgimp_doc.hp     layers, compositing, undo/redo history
 *   cgimp_gui.hp     SDL3 editor window (toolbar, canvas, layers, menus, dialogs)
 *   cgimp.cp         CLI entry point, headless pipeline commands, --selftest, GUI launch
 */
#ifndef CGIMP_H
#define CGIMP_H

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#include "cplus/cplus.h"

#define CGIMP_VERSION "1.0.0"

/* Straight (non-premultiplied) RGBA, 8 bits per channel. */
typedef struct {
    unsigned char r, g, b, a;
} CgRgba;

#define CG_FORMAT_UNKNOWN 0
#define CG_FORMAT_PNG 1
#define CG_FORMAT_JPEG 2
#define CG_FORMAT_BMP 3

static inline double cg_clamp_d(double v, double lo, double hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static inline unsigned char cg_clamp_u8(double v) {
    if (v <= 0.0) return 0;
    if (v >= 255.0) return 255;
    return (unsigned char)(v + 0.5);
}

static inline unsigned char cg_clamp_i(int v) {
    if (v < 0) return 0;
    if (255 < v) return 255;
    return (unsigned char)v;
}

static inline CgRgba cg_rgba(unsigned char r, unsigned char g, unsigned char b, unsigned char a) {
    CgRgba c;
    c.r = r;
    c.g = g;
    c.b = b;
    c.a = a;
    return c;
}

static inline int cg_hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* Parses "#rgb", "#rgba", "#rrggbb", "#rrggbbaa" (the '#' is optional) and a
 * handful of named colours. Returns 0 on success, -1 when malformed. */
static inline int cg_parse_color(const char *s, CgRgba *out) {
    if (s == (const char *)0 || out == (CgRgba *)0)
        return -1;
    while (*s == ' ' || *s == '\t')
        s++;
    if (strcmp(s, "transparent") == 0) { *out = cg_rgba(0, 0, 0, 0); return 0; }
    if (strcmp(s, "black") == 0) { *out = cg_rgba(0, 0, 0, 255); return 0; }
    if (strcmp(s, "white") == 0) { *out = cg_rgba(255, 255, 255, 255); return 0; }
    if (strcmp(s, "red") == 0) { *out = cg_rgba(255, 0, 0, 255); return 0; }
    if (strcmp(s, "green") == 0) { *out = cg_rgba(0, 255, 0, 255); return 0; }
    if (strcmp(s, "blue") == 0) { *out = cg_rgba(0, 0, 255, 255); return 0; }
    if (strcmp(s, "yellow") == 0) { *out = cg_rgba(255, 255, 0, 255); return 0; }
    if (strcmp(s, "cyan") == 0) { *out = cg_rgba(0, 255, 255, 255); return 0; }
    if (strcmp(s, "magenta") == 0) { *out = cg_rgba(255, 0, 255, 255); return 0; }
    if (strcmp(s, "gray") == 0 || strcmp(s, "grey") == 0) { *out = cg_rgba(128, 128, 128, 255); return 0; }
    if (*s == '#')
        s++;
    size_t n = strlen(s);
    if (n != 3 && n != 4 && n != 6 && n != 8)
        return -1;
    for (size_t i = 0; i < n; i++) {
        if (cg_hexval(s[i]) < 0)
            return -1;
    }
    int r, g, b, a = 255;
    if (n == 3 || n == 4) {
        r = cg_hexval(s[0]) * 17;
        g = cg_hexval(s[1]) * 17;
        b = cg_hexval(s[2]) * 17;
        if (n == 4)
            a = cg_hexval(s[3]) * 17;
    } else {
        r = cg_hexval(s[0]) * 16 + cg_hexval(s[1]);
        g = cg_hexval(s[2]) * 16 + cg_hexval(s[3]);
        b = cg_hexval(s[4]) * 16 + cg_hexval(s[5]);
        if (n == 8)
            a = cg_hexval(s[6]) * 16 + cg_hexval(s[7]);
    }
    *out = cg_rgba((unsigned char)r, (unsigned char)g, (unsigned char)b, (unsigned char)a);
    return 0;
}

static inline void cg_format_color(CgRgba c, char *buf, size_t cap) {
    snprintf(buf, cap, "#%02x%02x%02x", c.r, c.g, c.b);
}

static inline int cg_parse_int(const char *s, int *out) {
    if (s == (const char *)0 || *s == 0)
        return -1;
    char *end = (char *)0;
    errno = 0;
    long v = strtol(s, &end, 10);
    if (errno != 0 || end == s || *end != 0 || v < -2147483647L || v > 2147483647L)
        return -1;
    *out = (int)v;
    return 0;
}

static inline int cg_parse_double(const char *s, double *out) {
    if (s == (const char *)0 || *s == 0)
        return -1;
    char *end = (char *)0;
    errno = 0;
    double v = strtod(s, &end);
    if (errno != 0 || end == s || *end != 0 || !isfinite(v))
        return -1;
    *out = v;
    return 0;
}

static inline int cg_format_from_path(const char *path) {
    const char *dot = strrchr(path, '.');
    if (dot == (const char *)0)
        return CG_FORMAT_UNKNOWN;
    if (strcasecmp(dot, ".png") == 0)
        return CG_FORMAT_PNG;
    if (strcasecmp(dot, ".jpg") == 0 || strcasecmp(dot, ".jpeg") == 0)
        return CG_FORMAT_JPEG;
    if (strcasecmp(dot, ".bmp") == 0)
        return CG_FORMAT_BMP;
    return CG_FORMAT_UNKNOWN;
}

static inline const char *cg_format_name(int fmt) {
    switch (fmt) {
        case CG_FORMAT_PNG: return "PNG";
        case CG_FORMAT_JPEG: return "JPEG";
        case CG_FORMAT_BMP: return "BMP";
        default: return "unknown";
    }
}

/* Sniffs the container magic so `info`/error messages can name the format. */
static inline int cg_sniff_format(const char *path) {
    FILE *fp = fopen(path, "rb");
    unsigned char head[8];
    size_t n;
    int fmt = CG_FORMAT_UNKNOWN;
    if (fp == (FILE *)0)
        return CG_FORMAT_UNKNOWN;
    n = fread(head, 1, sizeof(head), fp);
    fclose(fp);
    if (n >= 8 && head[0] == 0x89 && head[1] == 'P' && head[2] == 'N' && head[3] == 'G')
        fmt = CG_FORMAT_PNG;
    else if (n >= 3 && head[0] == 0xFF && head[1] == 0xD8 && head[2] == 0xFF)
        fmt = CG_FORMAT_JPEG;
    else if (n >= 2 && head[0] == 'B' && head[1] == 'M')
        fmt = CG_FORMAT_BMP;
    return fmt;
}

static inline long cg_file_size(const char *path) {
    struct stat st;
    if (stat(path, &st) != 0)
        return -1;
    return (long)st.st_size;
}

static inline const char *cg_basename(const char *path) {
    const char *slash = strrchr(path, '/');
    if (slash != (const char *)0)
        return slash + 1;
    return path;
}

#endif
