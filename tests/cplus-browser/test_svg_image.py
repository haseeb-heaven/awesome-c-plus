#!/usr/bin/env python3
"""Wave 1 W1-8 tests: fc_svg (SVG parse + render) and fc_image (decoders,
loader, cache, nearest scaling) for cplus-browser.

The test builds a small C+ harness that links the real modules from
apps/cplus-browser/src/{svg,image}/ plus test-only stubs for the canvas and
net contracts, then drives it end-to-end.  No external network is used:
image loading is exercised against local files, data: URLs and synthetic
in-memory buffers.

Run: python3 -m pytest tests/cplus-browser/test_svg_image.py
"""
import base64
import gzip
import os
import shutil
import struct
import subprocess
import sys
import zlib

import pytest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
APP = os.path.join(ROOT, "apps", "cplus-browser")
SRC = os.path.join(APP, "src")

# 16x16 JPEG (red/green/blue/white quadrants), produced with `sips` on macOS.
GIF_B64 = (
    "R0lGODdhBAAEAKIAAAAAAAAA//8AAAD/AP///wAAAAAAAAAAACH5BAQAAAAALAAAAAAEAAQAAAMHKBOk7G2RBAA7"
)

JPEG_B64 = (
    "/9j/4AAQSkZJRgABAQAASABIAAD/4QBMRXhpZgAATU0AKgAAAAgAAYdpAAQAAAABAAAAGgAAAAAAA6ABAAMAAAABAAEAAKACAAQAAAABAAAAEKADAAQAAAABAAAAEAAAAAD/7QA4UGhvdG9zaG9wIDMuMAA4QklNBAQAAAAAAAA4QklNBCUAAAAAABDUHYzZjwCyBOmACZjs+EJ+/8AAEQgAEAAQAwEiAAIRAQMRAf/EAB8AAAEFAQEBAQEBAAAAAAAAAAABAgMEBQYHCAkKC//EALUQAAIBAwMCBAMFBQQEAAABfQECAwAEEQUSITFBBhNRYQcicRQygZGhCCNCscEVUtHwJDNicoIJChYXGBkaJSYnKCkqNDU2Nzg5OkNERUZHSElKU1RVVldYWVpjZGVmZ2hpanN0dXZ3eHl6g4SFhoeIiYqSk5SVlpeYmZqio6Slpqeoqaqys7S1tre4ubrCw8TFxsfIycrS09TV1tfY2drh4uPk5ebn6Onq8fLz9PX29/j5+v/EAB8BAAMBAQEBAQEBAQEAAAAAAAABAgMEBQYHCAkKC//EALURAAIBAgQEAwQHBQQEAAECdwABAgMRBAUhMQYSQVEHYXETIjKBCBRCkaGxwQkjM1LwFWJy0QoWJDThJfEXGBkaJicoKSo1Njc4OTpDREVGR0hJSlNUVVZXWFlaY2RlZmdoaWpzdHV2d3h5eoKDhIWGh4iJipKTlJWWl5iZmqKjpKWmp6ipqrKztLW2t7i5usLDxMXGx8jJytLT1NXW19jZ2uLj5OXm5+jp6vLz9PX29/j5+v/bAEMAAQEBAQEBAgEBAgICAgICAwICAgIDBAMDAwMDBAUEBAQEBAQFBQUFBQUFBQYGBgYGBgcHBwcHCAgICAgICAgICP/bAEMBAQEBAgICAwICAwgFBQUICAgICAgICAgICAgICAgICAgICAgICAgICAgICAgICAgICAgICAgICAgICAgICAgICP/dAAQAAf/aAAwDAQACEQMRAD8A/F+v6UK/g3r/AHEKP2mP7DP/AIhz/q3/AMZt9a+tfWf+YL2fL7P6v/1GTvfn8rW630n9sF4lf8To/wCqX+zf2F/YX1v7X1z231z6r/dwns/Z/Vf+nnP7T7PL73//2Q=="
)

HARNESS_SRC = r"""
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <zlib.h>
#include "include/fc_base.hp"
#include "include/fc_canvas.hp"
#include "include/fc_svg.hp"
#include "include/fc_image.hp"
#include "include/fc_net.hp"

/* ---------------- test canvas (implements fc_canvas.hp) ---------------- */

static void blend(unsigned char *d, fc_color c) {
    float sa = c.a;
    float da;
    if (sa <= 0.0f) return;
    if (sa >= 1.0f) {
        d[0] = (unsigned char)(c.r * 255.0f + 0.5f);
        d[1] = (unsigned char)(c.g * 255.0f + 0.5f);
        d[2] = (unsigned char)(c.b * 255.0f + 0.5f);
        d[3] = 255;
        return;
    }
    da = (float)d[3] / 255.0f;
    {
        float oa = sa + da * (1.0f - sa);
        if (oa <= 0.0001f) return;
        d[0] = (unsigned char)(((c.r * 255.0f) * sa + d[0] * da * (1.0f - sa)) / oa + 0.5f);
        d[1] = (unsigned char)(((c.g * 255.0f) * sa + d[1] * da * (1.0f - sa)) / oa + 0.5f);
        d[2] = (unsigned char)(((c.b * 255.0f) * sa + d[2] * da * (1.0f - sa)) / oa + 0.5f);
        d[3] = (unsigned char)(oa * 255.0f + 0.5f);
    }
}

int fc_canvas_init(fc_canvas *c, uint32_t width, uint32_t height, fc_color background) {
    uint32_t i;
    unsigned char *px;
    c->width = width;
    c->height = height;
    c->stride = width * 4u;
    px = (unsigned char *)malloc((size_t)width * (size_t)height * 4u + 8u);
    if (px == (unsigned char *)0) return -1;
    c->pixels = px;
    for (i = 0; i < width * height; i++) {
        unsigned char *q = px + (size_t)i * 4u;
        q[0] = (unsigned char)(background.r * 255.0f + 0.5f);
        q[1] = (unsigned char)(background.g * 255.0f + 0.5f);
        q[2] = (unsigned char)(background.b * 255.0f + 0.5f);
        q[3] = (unsigned char)(background.a * 255.0f + 0.5f);
    }
    return 0;
}
void fc_canvas_drop(fc_canvas *c) { if (c->pixels != (unsigned char *)0) free(c->pixels); c->pixels = (unsigned char *)0; }
void fc_canvas_clear(fc_canvas *c, fc_color color) {
    uint32_t i;
    for (i = 0; i < c->width * c->height; i++) {
        unsigned char *q = c->pixels + (size_t)i * 4u;
        q[0] = (unsigned char)(color.r * 255.0f + 0.5f);
        q[1] = (unsigned char)(color.g * 255.0f + 0.5f);
        q[2] = (unsigned char)(color.b * 255.0f + 0.5f);
        q[3] = (unsigned char)(color.a * 255.0f + 0.5f);
    }
}
void fc_canvas_fill_rect(fc_canvas *c, const fc_rect *r, fc_color color) {
    int x0, y0, x1, y1, py, px;
    if (r->w <= 0.0f || r->h <= 0.0f) return;
    x0 = (int)(r->x);
    y0 = (int)(r->y);
    x1 = (int)(r->x + r->w + 0.999f);
    y1 = (int)(r->y + r->h + 0.999f);
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > (int)c->width) x1 = (int)c->width;
    if (y1 > (int)c->height) y1 = (int)c->height;
    for (py = y0; py < y1; py++) {
        for (px = x0; px < x1; px++)
            blend(c->pixels + ((size_t)py * (size_t)c->width + (size_t)px) * 4u, color);
    }
}
void fc_canvas_fill_round_rect(fc_canvas *c, const fc_rect *r, float radius, fc_color color) {
    (void)radius;
    fc_canvas_fill_rect(c, r, color);
}
void fc_canvas_stroke_rect(fc_canvas *c, const fc_rect *r, float thickness, fc_color color) {
    fc_rect t;
    t = *r; t.h = thickness; fc_canvas_fill_rect(c, &t, color);
    t = *r; t.y = r->y + r->h - thickness; t.h = thickness; fc_canvas_fill_rect(c, &t, color);
    t = *r; t.w = thickness; fc_canvas_fill_rect(c, &t, color);
    t = *r; t.x = r->x + r->w - thickness; t.w = thickness; fc_canvas_fill_rect(c, &t, color);
}
void fc_canvas_fill_linear_gradient(fc_canvas *c, const fc_rect *r, const fc_gradient_stop *s, uint32_t n, float angle) {
    (void)c; (void)r; (void)s; (void)n; (void)angle;
}
void fc_canvas_fill_radial_gradient(fc_canvas *c, const fc_rect *r, const fc_gradient_stop *s, uint32_t n) {
    (void)c; (void)r; (void)s; (void)n;
}
void fc_canvas_fill_shadow(fc_canvas *c, const fc_rect *r, float dx, float dy, float blur, fc_color col) {
    (void)c; (void)r; (void)dx; (void)dy; (void)blur; (void)col;
}
void fc_canvas_blend_rect(fc_canvas *c, const fc_rect *r, fc_color col, float alpha) {
    (void)c; (void)r; (void)col; (void)alpha;
}
void fc_canvas_blit(fc_canvas *dst, const fc_canvas *src, int32_t dx, int32_t dy, float alpha) {
    (void)dst; (void)src; (void)dx; (void)dy; (void)alpha;
}
void fc_canvas_draw_alpha(fc_canvas *c, int32_t x, int32_t y, uint32_t w, uint32_t h, const unsigned char *alpha, fc_color col) {
    (void)c; (void)x; (void)y; (void)w; (void)h; (void)alpha; (void)col;
}
void fc_canvas_clip_rect(fc_canvas *c, const fc_rect *r) { (void)c; (void)r; }

/* ---------------- test net stubs (implements the file/gzip subset) ---------------- */

void fc_net_opts_default(fc_net_opts *opts) {
    memset(opts, 0, sizeof(*opts));
    opts->follow_redirects = 1;
    opts->max_redirects = 10;
    opts->decompress = 1;
    opts->insecure = 0;
    opts->timeout_ms = 30000;
}
int fc_net_is_url(const char *s) { return strncmp(s, "http://", 7) == 0 || strncmp(s, "https://", 8) == 0; }
int fc_net_fetch(const char *url, const fc_net_opts *opts, struct fc_cookie_jar *jar, fc_http_response *resp) {
    (void)url; (void)opts; (void)jar; (void)resp;
    return -1;
}
void fc_net_response_drop(fc_http_response *resp) { (void)resp; }
static unsigned char net_tmp[4 * 1024 * 1024];
int fc_net_read_file(const char *path, unsigned char **out, uint32_t *out_len) {
    FILE *fi = fopen(path, "rb");
    size_t got;
    unsigned char *buf;
    if (fi == (FILE *)0) return -1;
    got = fread(net_tmp, 1, sizeof(net_tmp), fi);
    fclose(fi);
    if (got == 0u) return -1;
    buf = (unsigned char *)malloc(got + 1u);
    if (buf == (unsigned char *)0) return -1;
    memcpy(buf, net_tmp, got);
    buf[got] = 0;
    *out = buf;
    *out_len = (uint32_t)got;
    return 0;
}
int fc_net_resolve_url(const char *base, const char *rel, char *out, uint32_t cap) {
    const char *slash;
    size_t blen;
    if (rel[0] == '/' || strncmp(rel, "http://", 7) == 0 || strncmp(rel, "https://", 8) == 0 ||
        strncmp(rel, "data:", 5) == 0) {
        snprintf(out, cap, "%s", rel);
        return 0;
    }
    slash = strrchr(base, '/');
    if (slash == (const char *)0) { snprintf(out, cap, "%s", rel); return 0; }
    blen = (size_t)(slash - base) + 1u;
    if (blen + strlen(rel) + 1u > cap) return -1;
    memcpy(out, base, blen);
    memcpy(out + blen, rel, strlen(rel) + 1u);
    return 0;
}
int fc_net_inflate_gzip(const unsigned char *in, uint32_t in_len, unsigned char **out, uint32_t *out_len) {
    z_stream zs;
    unsigned char *buf;
    size_t cap = (size_t)in_len * 8u + 4096u;
    int rc;
    memset(&zs, 0, sizeof(zs));
    if (inflateInit2(&zs, 16 + MAX_WBITS) != Z_OK) return -1;
    buf = (unsigned char *)malloc(cap);
    if (buf == (unsigned char *)0) { inflateEnd(&zs); return -1; }
    zs.next_in = (Bytef *)in;
    zs.avail_in = in_len;
    for (;;) {
        zs.next_out = buf + zs.total_out;
        zs.avail_out = (uInt)(cap - zs.total_out);
        rc = inflate(&zs, Z_NO_FLUSH);
        if (rc == Z_STREAM_END) break;
        if (rc != Z_OK && rc != Z_BUF_ERROR) { inflateEnd(&zs); free(buf); return -1; }
        if (zs.avail_out == 0u) {
            unsigned char *grown = (unsigned char *)realloc(buf, cap * 2u);
            if (grown == (unsigned char *)0) { inflateEnd(&zs); free(buf); return -1; }
            buf = grown;
            cap *= 2u;
        } else if (rc == Z_BUF_ERROR) {
            inflateEnd(&zs); free(buf); return -1;
        }
    }
    *out_len = (uint32_t)zs.total_out;
    inflateEnd(&zs);
    *out = buf;
    return 0;
}
int fc_net_inflate_deflate(const unsigned char *in, uint32_t in_len, unsigned char **out, uint32_t *out_len) {
    (void)in; (void)in_len; (void)out; (void)out_len; return -1;
}
int fc_net_inflate_brotli(const unsigned char *in, uint32_t in_len, unsigned char **out, uint32_t *out_len) {
    (void)in; (void)in_len; (void)out; (void)out_len; return -1;
}

/* ---------------- file helpers ---------------- */

static unsigned char read_tmp[4 * 1024 * 1024];
static int read_all(const char *path, unsigned char **out, uint32_t *out_len) {
    FILE *fi = fopen(path, "rb");
    size_t got;
    unsigned char *buf;
    if (fi == (FILE *)0) return -1;
    got = fread(read_tmp, 1, sizeof(read_tmp), fi);
    fclose(fi);
    buf = (unsigned char *)malloc(got + 1u);
    if (buf == (unsigned char *)0) return -1;
    memcpy(buf, read_tmp, got);
    buf[got] = 0;
    *out = buf;
    *out_len = (uint32_t)got;
    return 0;
}

static int write_all(const char *path, const unsigned char *data, size_t len) {
    FILE *fo = fopen(path, "wb");
    size_t wrote;
    if (fo == (FILE *)0) return -1;
    wrote = fwrite(data, 1, len, fo);
    fclose(fo);
    return wrote == len ? 0 : -1;
}

static int write_rgba(const char *path, const fc_bitmap *bmp) {
    return write_all(path, bmp->rgba, (size_t)bmp->width * (size_t)bmp->height * 4u);
}

/* Wrappers that keep C+'s ownership analysis from auto-freeing the cache
 * handle while also letting the harness release it explicitly. */
static void *harness_cache_new(void) { return (void *)fc_image_cache_new(); }
static void harness_cache_drop(void *p) { fc_image_cache_drop((fc_image_cache *)p); }

/* ---------------- subcommands ---------------- */

static int cmd_svg(int argc, char **argv) {
    CPLUS_NULLABLE unsigned char *raw = (unsigned char *)0;
    uint32_t rlen = 0u;
    char *text;
    fc_svg_doc *doc;
    fc_canvas canvas;
    fc_rect vp;
    fc_color bg;
    float dw = 0.0f, dh = 0.0f;
    int cw, ch;
    if (argc < 6) return 2;
    if (read_all(argv[2], &raw, &rlen) != 0) { printf("read failed\n"); return 1; }
    text = (char *)malloc((size_t)rlen + 1u);
    if (text == (char *)0) return 1;
    if (raw == (unsigned char *)0) { free(text); return 1; }
    memcpy(text, raw, rlen);
    text[rlen] = '\0';
    doc = fc_svg_parse(text, rlen);
    free(raw);
    if (doc == (fc_svg_doc *)0) { printf("parse failed\n"); free(text); return 1; }
    fc_svg_size(doc, &dw, &dh);
    cw = atoi(argv[4]);
    ch = atoi(argv[5]);
    bg.r = 1.0f; bg.g = 1.0f; bg.b = 1.0f; bg.a = 1.0f;
    if (fc_canvas_init(&canvas, (uint32_t)cw, (uint32_t)ch, bg) != 0) { printf("canvas failed\n"); return 1; }
    vp.x = 0.0f; vp.y = 0.0f; vp.w = (float)cw; vp.h = (float)ch;
    if (argc >= 10) {
        vp.x = (float)atof(argv[6]);
        vp.y = (float)atof(argv[7]);
        vp.w = (float)atof(argv[8]);
        vp.h = (float)atof(argv[9]);
    }
    if (fc_svg_render(doc, &canvas, &vp) != 0) { printf("render failed\n"); return 1; }
    printf("%.2f %.2f\n", (double)dw, (double)dh);
    if (argc >= 4 && strcmp(argv[3], "-") != 0) {
        fc_bitmap flat;
        flat.width = canvas.width;
        flat.height = canvas.height;
        flat.rgba = canvas.pixels;
        write_rgba(argv[3], &flat);
    }
    fc_canvas_drop(&canvas);
    fc_svg_drop(doc);
    free(text);
    return 0;
}

static int cmd_gunzip(int argc, char **argv) {
    CPLUS_NULLABLE unsigned char *raw = (unsigned char *)0;
    uint32_t rlen = 0u;
    CPLUS_NULLABLE unsigned char *out = (unsigned char *)0;
    uint32_t olen = 0u;
    if (argc < 4) return 2;
    if (read_all(argv[2], &raw, &rlen) != 0) return 1;
    if (fc_svg_gunzip(raw, rlen, &out, &olen) != 0) { printf("gunzip failed\n"); free(raw); return 1; }
    if (out == (unsigned char *)0) { free(raw); return 1; }
    write_all(argv[3], out, (size_t)olen);
    printf("%u\n", olen);
    free(raw);
    free(out);
    return 0;
}

static int cmd_decode(int argc, char **argv) {
    CPLUS_NULLABLE unsigned char *raw = (unsigned char *)0;
    uint32_t rlen = 0u;
    fc_bitmap bmp;
    if (argc < 4) return 2;
    if (read_all(argv[2], &raw, &rlen) != 0) return 1;
    memset(&bmp, 0, sizeof(bmp));
    if (raw == (unsigned char *)0) return 1;
    if (fc_image_decode(raw, rlen, &bmp) != 0) { printf("decode failed\n"); free(raw); return 1; }
    printf("%u %u\n", bmp.width, bmp.height);
    write_rgba(argv[3], &bmp);
    fc_image_bitmap_drop(&bmp);
    free(raw);
    return 0;
}

static int cmd_image(int argc, char **argv) {
    fc_bitmap bmp;
    fc_image_cache *cache;
    CPLUS_NULLABLE const char *base = (const char *)0;
    int rc = 0;
    if (argc < 4) return 2;
    if (argc >= 5) base = argv[4];
    cache = (fc_image_cache *)harness_cache_new();
    memset(&bmp, 0, sizeof(bmp));
    if (fc_image_load(cache, argv[2], base, &bmp) != 0) {
        printf("load failed\n");
        rc = 1;
    } else {
        printf("%u %u\n", bmp.width, bmp.height);
        write_rgba(argv[3], &bmp);
        fc_image_bitmap_drop(&bmp);
    }
    harness_cache_drop((void *)cache);
    return rc;
}

static int cmd_cache(int argc, char **argv) {
    fc_image_cache *cache;
    fc_bitmap a, b;
    int same = 0;
    int rc = 0;
    if (argc < 3) return 2;
    cache = (fc_image_cache *)harness_cache_new();
    memset(&a, 0, sizeof(a));
    memset(&b, 0, sizeof(b));
    if (fc_image_load(cache, argv[2], (const char *)0, &a) != 0) rc = 1;
    else if (fc_image_load(cache, argv[2], (const char *)0, &b) != 0) rc = 1;
    else {
        if (a.width == b.width && a.height == b.height &&
            memcmp(a.rgba, b.rgba, (size_t)a.width * (size_t)a.height * 4u) == 0 &&
            a.rgba != b.rgba)
            same = 1;
        printf("%u %u %d\n", a.width, a.height, same);
        if (!same) rc = 1;
    }
    fc_image_bitmap_drop(&a);
    fc_image_bitmap_drop(&b);
    harness_cache_drop((void *)cache);
    return rc;
}

static int cmd_scale(int argc, char **argv) {
    fc_bitmap src, dst;
    int rc = 0;
    if (argc < 6) return 2;
    memset(&src, 0, sizeof(src));
    memset(&dst, 0, sizeof(dst));
    if (fc_image_load((fc_image_cache *)0, argv[2], (const char *)0, &src) != 0) {
        printf("load failed\n");
        rc = 1;
    } else {
        fc_image_scale_nearest(&src, (uint32_t)atoi(argv[4]), (uint32_t)atoi(argv[5]), &dst);
        if (dst.rgba == (unsigned char *)0) {
            printf("scale failed\n");
            rc = 1;
        } else {
            printf("%u %u\n", dst.width, dst.height);
            write_rgba(argv[3], &dst);
        }
    }
    fc_image_bitmap_drop(&src);
    fc_image_bitmap_drop(&dst);
    return rc;
}

int main(int argc, char **argv) {
    if (argc < 2) return 2;
    if (strcmp(argv[1], "svg") == 0) return cmd_svg(argc, argv);
    if (strcmp(argv[1], "gunzip") == 0) return cmd_gunzip(argc, argv);
    if (strcmp(argv[1], "decode") == 0) return cmd_decode(argc, argv);
    if (strcmp(argv[1], "image") == 0) return cmd_image(argc, argv);
    if (strcmp(argv[1], "cache") == 0) return cmd_cache(argc, argv);
    if (strcmp(argv[1], "scale") == 0) return cmd_scale(argc, argv);
    return 2;
}
"""


def _find_cplus():
    cand = os.environ.get("CPLUS")
    if cand and os.path.isfile(cand):
        return cand
    sdk = os.path.expanduser("~/.capy/work/cplus-sdk-0.4.0/bin/c+")
    if os.path.isfile(sdk):
        return sdk
    found = shutil.which("c+")
    if found:
        return found
    pytest.skip("C+ compiler (c+ 0.4.0-alpha) not found")


def _find_stb_dir(cplus):
    cands = []
    env = os.environ.get("CPLUS_SDK_DIR")
    if env:
        cands.append(os.path.join(env, "third_party", "stb"))
    cands.append(os.path.join(os.path.dirname(os.path.dirname(os.path.realpath(cplus))), "third_party", "stb"))
    cands.append("/opt/homebrew/include")
    for c in cands:
        if os.path.isfile(os.path.join(c, "stb_image.h")):
            return c
    return None


@pytest.fixture(scope="module")
def harness(tmp_path_factory):
    cplus = _find_cplus()
    work = str(tmp_path_factory.mktemp("fc_svg_image"))
    os.symlink(os.path.join(SRC, "include"), os.path.join(work, "include"))
    main_cp = os.path.join(work, "harness.cp")
    with open(main_cp, "w") as f:
        f.write(HARNESS_SRC)

    # stb_image shim object (JPEG only) or a stub when stb is not present.
    stb_obj = os.path.join(work, "stb.o")
    stb_dir = _find_stb_dir(cplus)
    if stb_dir is not None:
        subprocess.run(
            ["clang", "-O2", "-c", os.path.join(SRC, "image", "fc_stb_shim.c"),
             "-I", stb_dir, "-o", stb_obj],
            check=True,
        )
    else:
        stub = os.path.join(work, "stb_stub.c")
        with open(stub, "w") as f:
            f.write(
                "unsigned char *stbi_load_from_memory(const unsigned char *b, int l, int *x, int *y, int *c, int n)"
                " { (void)b; (void)l; (void)x; (void)y; (void)c; (void)n; return 0; }\n"
                "void stbi_image_free(void *p) { (void)p; }\n"
            )
        subprocess.run(["clang", "-O2", "-c", stub, "-o", stb_obj], check=True)

    binary = os.path.join(work, "harness")
    cmd = [
        cplus,
        main_cp,
        os.path.join(SRC, "base", "fc_base.cp"),
        os.path.join(SRC, "image", "fc_image.cp"),
        os.path.join(SRC, "image", "fc_image_inflate.cp"),
        os.path.join(SRC, "svg", "fc_svg.cp"),
        os.path.join(SRC, "svg", "fc_svg_parse.cp"),
        os.path.join(SRC, "svg", "fc_svg_render.cp"),
        "--default", "--no-werror", "--sanitize=none",
        "-I", SRC, "-I", os.path.join(SRC, "include"),
        "-o", binary,
        "--", stb_obj, "-lz", "-lm",
    ]
    res = subprocess.run(cmd, capture_output=True, text=True)
    assert res.returncode == 0, "harness build failed:\n" + res.stdout + res.stderr
    return {"bin": binary, "work": work, "stb": stb_dir is not None}


def run(harness, args):
    return subprocess.run([harness["bin"], *args], capture_output=True, text=True)


def load_rgba(path, w, h):
    data = open(path, "rb").read()
    assert len(data) == w * h * 4, f"unexpected raster size {len(data)} for {w}x{h}"
    return data


def px(data, w, x, y):
    i = (y * w + x) * 4
    return tuple(data[i:i + 4])


def near(actual, expected, tol=8):
    return all(abs(a - e) <= tol for a, e in zip(actual, expected))


# --------------------------------------------------------------- PNG ----

def _chunk(tag, data):
    return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)


def make_png(w, h, color_type, bit_depth, raw, interlace=0, plte=None, trns=None):
    ihdr = struct.pack(">IIBBBBB", w, h, bit_depth, color_type, 0, 0, interlace)
    out = b"\x89PNG\r\n\x1a\n" + _chunk(b"IHDR", ihdr)
    if plte:
        out += _chunk(b"PLTE", plte)
    if trns:
        out += _chunk(b"tRNS", trns)
    out += _chunk(b"IDAT", zlib.compress(raw)) + _chunk(b"IEND", b"")
    return out


def make_rgb_png(pix, w, h, color_type=6):
    raw = b""
    for y in range(h):
        raw += b"\x00"
        for x in range(w):
            raw += bytes(pix[y * w + x])
    return make_png(w, h, color_type, 8, raw)


def test_png_rgb_rgba_and_16bit(harness, tmp_path):
    pix = [(255, 0, 0), (0, 255, 0), (0, 0, 255), (10, 20, 30)]
    p = tmp_path / "rgb.png"
    p.write_bytes(make_rgb_png(pix, 2, 2, color_type=2))
    out = tmp_path / "rgb.rgba"
    r = run(harness, ["decode", str(p), str(out)])
    assert r.returncode == 0, r.stdout + r.stderr
    assert r.stdout.strip() == "2 2"
    data = load_rgba(out, 2, 2)
    assert [px(data, 2, i % 2, i // 2) for i in range(4)] == [
        (255, 0, 0, 255), (0, 255, 0, 255), (0, 0, 255, 255), (10, 20, 30, 255)]

    pix = [(255, 0, 0, 255), (0, 255, 0, 128), (0, 0, 255, 0), (1, 2, 3, 4)]
    p = tmp_path / "rgba.png"
    p.write_bytes(make_rgb_png(pix, 2, 2, color_type=6))
    out = tmp_path / "rgba.rgba"
    r = run(harness, ["decode", str(p), str(out)])
    assert r.returncode == 0, r.stdout + r.stderr
    data = load_rgba(out, 2, 2)
    assert [px(data, 2, i % 2, i // 2) for i in range(4)] == pix

    raw = b"\x00" + struct.pack(">HHHHHH", 0xFFFF, 0x8080, 0, 0x1234, 0x5678, 0x9ABC)
    p = tmp_path / "rgb16.png"
    p.write_bytes(make_png(2, 1, 2, 16, raw))
    out = tmp_path / "rgb16.rgba"
    r = run(harness, ["decode", str(p), str(out)])
    assert r.returncode == 0, r.stdout + r.stderr
    data = load_rgba(out, 2, 1)
    assert px(data, 2, 0, 0) == (255, 128, 0, 255)
    assert px(data, 2, 1, 0) == (18, 86, 154, 255)


def test_png_palette_gray_alpha_and_filters(harness, tmp_path):
    plte = bytes([255, 0, 0, 0, 255, 0, 0, 0, 255, 255, 255, 0])
    trns = bytes([255, 128, 0, 255])
    p = tmp_path / "pal.png"
    p.write_bytes(make_png(4, 1, 3, 2, b"\x00" + bytes([0b00011011]), plte=plte, trns=trns))
    out = tmp_path / "pal.rgba"
    r = run(harness, ["decode", str(p), str(out)])
    assert r.returncode == 0, r.stdout + r.stderr
    data = load_rgba(out, 4, 1)
    assert [px(data, 4, i, 0) for i in range(4)] == [
        (255, 0, 0, 255), (0, 255, 0, 128), (0, 0, 255, 0), (255, 255, 0, 255)]

    p = tmp_path / "ga.png"
    p.write_bytes(make_png(2, 1, 4, 8, b"\x00" + bytes([100, 255, 50, 128])))
    out = tmp_path / "ga.rgba"
    r = run(harness, ["decode", str(p), str(out)])
    assert r.returncode == 0, r.stdout + r.stderr
    data = load_rgba(out, 2, 1)
    assert px(data, 2, 0, 0) == (100, 100, 100, 255)
    assert px(data, 2, 1, 0) == (50, 50, 50, 128)

    # Sub filter on row 2: first pixel raw (10,20,30), second delta (+5,+6,+7).
    raw = b"\x00" + bytes([10, 20, 30, 40, 50, 60]) + b"\x01" + bytes([5, 6, 7, 1, 2, 3])
    p = tmp_path / "sub.png"
    p.write_bytes(make_png(2, 2, 2, 8, raw))
    out = tmp_path / "sub.rgba"
    r = run(harness, ["decode", str(p), str(out)])
    assert r.returncode == 0, r.stdout + r.stderr
    data = load_rgba(out, 2, 2)
    assert px(data, 2, 1, 1) == (6, 8, 10, 255)


def test_png_interlaced_adam7(harness, tmp_path):
    w = h = 8
    pixel = bytes([0x11, 0x22, 0x33, 0x44])
    x0 = [0, 4, 0, 2, 0, 1, 0]
    y0 = [0, 0, 4, 0, 2, 0, 1]
    dx = [8, 8, 4, 4, 2, 2, 1]
    dy = [8, 8, 8, 4, 4, 2, 2]
    raw = b""
    for p in range(7):
        pw = (w - x0[p] + dx[p] - 1) // dx[p] if w > x0[p] else 0
        ph = (h - y0[p] + dy[p] - 1) // dy[p] if h > y0[p] else 0
        if pw == 0 or ph == 0:
            continue
        for _ in range(ph):
            raw += b"\x00" + pixel * pw
    p = tmp_path / "inter.png"
    p.write_bytes(make_png(8, 8, 6, 8, raw, interlace=1))
    out = tmp_path / "inter.rgba"
    r = run(harness, ["decode", str(p), str(out)])
    assert r.returncode == 0, r.stdout + r.stderr
    data = load_rgba(out, 8, 8)
    assert set(tuple(data[i:i + 4]) for i in range(0, len(data), 4)) == {(0x11, 0x22, 0x33, 0x44)}


def test_png_corrupt_is_rejected(harness, tmp_path):
    p = tmp_path / "bad.png"
    p.write_bytes(b"\x89PNG\r\n\x1a\n" + b"\x00" * 40)
    r = run(harness, ["decode", str(p), str(tmp_path / "bad.rgba")])
    assert r.returncode == 1
    assert "decode failed" in r.stdout


# --------------------------------------------------------------- BMP / TGA / GIF / JPEG ----

def make_bmp24(pix, w, h):
    rows = bytearray()
    for y in range(h - 1, -1, -1):
        row = bytearray()
        for x in range(w):
            r, g, b = pix[y * w + x]
            row += bytes([b, g, r])
        while len(row) % 4:
            row += b"\x00"
        rows += row
    hdr = b"BM" + struct.pack("<IHHI", 54 + len(rows), 0, 0, 54) + struct.pack(
        "<IiiHHIIiiII", 40, w, h, 1, 24, 0, len(rows), 2835, 2835, 0, 0)
    return hdr + bytes(rows)


def test_bmp_decoder(harness, tmp_path):
    pix = [(255, 0, 0), (0, 255, 0), (0, 0, 255), (10, 20, 30)]
    p = tmp_path / "t.bmp"
    p.write_bytes(make_bmp24(pix, 2, 2))
    out = tmp_path / "t.rgba"
    r = run(harness, ["decode", str(p), str(out)])
    assert r.returncode == 0, r.stdout + r.stderr
    data = load_rgba(out, 2, 2)
    assert [px(data, 2, i % 2, i // 2) for i in range(4)] == [
        (255, 0, 0, 255), (0, 255, 0, 255), (0, 0, 255, 255), (10, 20, 30, 255)]


def test_tga_decoder_raw_and_rle(harness, tmp_path):
    pix = [(255, 0, 0, 255), (0, 255, 0, 128), (0, 0, 255, 0), (1, 2, 3, 4)]
    hdr = bytes([0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 0, 2, 0, 32, 0x28])
    body = b"".join(bytes([b, g, r, a]) for (r, g, b, a) in pix)
    p = tmp_path / "t.tga"
    p.write_bytes(hdr + body)
    out = tmp_path / "t.rgba"
    r = run(harness, ["decode", str(p), str(out)])
    assert r.returncode == 0, r.stdout + r.stderr
    data = load_rgba(out, 2, 2)
    assert [px(data, 2, i % 2, i // 2) for i in range(4)] == pix

    # RLE: one raw packet of two pixels, then a run packet repeating one pixel twice.
    hdr = bytes([0, 0, 10, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 0, 2, 0, 24, 0x20])
    body = bytes([1]) + bytes([0, 0, 255, 0, 255, 0]) + bytes([0x81]) + bytes([255, 0, 0])
    p = tmp_path / "rle.tga"
    p.write_bytes(hdr + body)
    out = tmp_path / "rle.rgba"
    r = run(harness, ["decode", str(p), str(out)])
    assert r.returncode == 0, r.stdout + r.stderr
    data = load_rgba(out, 2, 2)
    assert px(data, 2, 0, 0) == (255, 0, 0, 255)
    assert px(data, 2, 1, 0) == (0, 255, 0, 255)
    assert px(data, 2, 0, 1) == (0, 0, 255, 255)
    assert px(data, 2, 1, 1) == (0, 0, 255, 255)


def test_gif_first_frame(harness, tmp_path):
    # 4x4 GIF87a (red/green/blue/white rows), captured from macOS `sips`.
    p = tmp_path / "t.gif"
    p.write_bytes(base64.b64decode(GIF_B64))
    out = tmp_path / "t.rgba"
    r = run(harness, ["decode", str(p), str(out)])
    assert r.returncode == 0, r.stdout + r.stderr
    assert r.stdout.strip() == "4 4"
    data = load_rgba(out, 4, 4)
    pix = [(255, 0, 0), (0, 255, 0), (0, 0, 255), (255, 255, 255)] * 4
    for i, expected in enumerate(pix):
        assert px(data, 4, i % 4, i // 4) == expected + (255,)


def test_jpeg_decoder(harness, tmp_path):
    if not harness["stb"]:
        pytest.skip("stb_image.h not available in the C+ SDK")
    p = tmp_path / "quad.jpg"
    p.write_bytes(base64.b64decode(JPEG_B64))
    out = tmp_path / "quad.rgba"
    r = run(harness, ["decode", str(p), str(out)])
    assert r.returncode == 0, r.stdout + r.stderr
    assert r.stdout.strip() == "16 16"
    data = load_rgba(out, 16, 16)
    assert near(px(data, 16, 4, 4), (255, 0, 0, 255), 30)
    assert near(px(data, 16, 12, 4), (0, 255, 0, 255), 30)
    assert near(px(data, 16, 4, 12), (0, 0, 255, 255), 30)
    assert near(px(data, 16, 12, 12), (255, 255, 255, 255), 30)


def test_unsupported_formats_fail_cleanly(harness, tmp_path):
    p = tmp_path / "x.webp"
    p.write_bytes(b"RIFF\x10\x00\x00\x00WEBPVP8 " + b"\x00" * 16)
    r = run(harness, ["decode", str(p), str(tmp_path / "x.rgba")])
    assert r.returncode == 1 and "decode failed" in r.stdout
    p = tmp_path / "garbage.bin"
    p.write_bytes(b"not an image at all")
    r = run(harness, ["decode", str(p), str(tmp_path / "y.rgba")])
    assert r.returncode == 1


# --------------------------------------------------------------- loading, cache, scaling ----

def test_image_load_file_data_url_and_cache(harness, tmp_path):
    pix = [(255, 0, 0), (0, 255, 0), (0, 0, 255), (255, 255, 0)]
    png = make_rgb_png(pix, 2, 2, color_type=2)
    p = tmp_path / "load.png"
    p.write_bytes(png)

    out = tmp_path / "load.rgba"
    r = run(harness, ["image", str(p), str(out)])
    assert r.returncode == 0, r.stdout + r.stderr
    assert r.stdout.strip() == "2 2"
    assert load_rgba(out, 2, 2)[:4] == bytes([255, 0, 0, 255])

    url = "data:image/png;base64," + base64.b64encode(png).decode()
    out2 = tmp_path / "data.rgba"
    r = run(harness, ["image", url, str(out2)])
    assert r.returncode == 0, r.stdout + r.stderr
    assert load_rgba(out2, 2, 2) == load_rgba(out, 2, 2)

    # Relative path resolved against base_url.
    out3 = tmp_path / "rel.rgba"
    r = run(harness, ["image", "load.png", str(out3), str(tmp_path / "page.html")])
    assert r.returncode == 0, r.stdout + r.stderr
    assert load_rgba(out3, 2, 2) == load_rgba(out, 2, 2)

    # Cache returns an independent copy with the same pixels.
    r = run(harness, ["cache", str(p)])
    assert r.returncode == 0, r.stdout + r.stderr
    assert r.stdout.strip() == "2 2 1"


def test_scale_nearest(harness, tmp_path):
    pix = [(255, 0, 0), (0, 255, 0), (0, 0, 255), (255, 255, 0)]
    p = tmp_path / "src.png"
    p.write_bytes(make_rgb_png(pix, 2, 2, color_type=2))
    out = tmp_path / "scaled.rgba"
    r = run(harness, ["scale", str(p), str(out), "4", "4"])
    assert r.returncode == 0, r.stdout + r.stderr
    data = load_rgba(out, 4, 4)
    assert px(data, 4, 0, 0) == (255, 0, 0, 255)
    assert px(data, 4, 1, 1) == (255, 0, 0, 255)
    assert px(data, 4, 2, 0) == (0, 255, 0, 255)
    assert px(data, 4, 0, 2) == (0, 0, 255, 255)
    assert px(data, 4, 3, 3) == (255, 255, 0, 255)


# --------------------------------------------------------------- SVG ----

def render_svg(harness, tmp_path, svg_text, w, h, name="t", extra=None):
    src = tmp_path / (name + ".svg")
    src.write_text(svg_text)
    out = tmp_path / (name + ".rgba")
    args = ["svg", str(src), str(out), str(w), str(h)]
    if extra:
        args += [str(v) for v in extra]
    r = run(harness, args)
    assert r.returncode == 0, r.stdout + r.stderr
    return load_rgba(out, w, h), r.stdout.strip()


BASIC_SVG = """<svg width="100" height="100" viewBox="0 0 100 100">
  <rect x="10" y="10" width="80" height="80" fill="#ff0000" stroke="#000000" stroke-width="2"/>
  <circle cx="50" cy="50" r="20" fill="#0000ff"/>
</svg>"""


def test_svg_size_and_basic_shapes(harness, tmp_path):
    data, info = render_svg(harness, tmp_path, BASIC_SVG, 100, 100)
    assert info == "100.00 100.00"
    assert px(data, 100, 0, 0) == (255, 255, 255, 255)
    assert px(data, 100, 20, 20) == (255, 0, 0, 255)
    assert px(data, 100, 50, 50) == (0, 0, 255, 255)
    assert px(data, 100, 50, 10) == (0, 0, 0, 255)
    assert px(data, 100, 50, 89) == (0, 0, 0, 255)


def test_svg_shapes_line_polygon_polyline_ellipse(harness, tmp_path):
    svg = """<svg width="120" height="80">
  <ellipse cx="100" cy="60" rx="12" ry="8" fill="#abcdef" stroke="#111111"/>
  <polygon points="10,10 30,10 20,30" fill="#00aa00"/>
  <polyline points="40,10 50,20 60,10" fill="none" stroke="#ff0000" stroke-width="2"/>
  <line x1="0" y1="78" x2="119" y2="78" stroke="#000000" stroke-width="2"/>
</svg>"""
    data, _ = render_svg(harness, tmp_path, svg, 120, 80, name="shapes")
    assert px(data, 120, 0, 0) == (255, 255, 255, 255)
    assert px(data, 120, 20, 16) == (0, 170, 0, 255)
    assert px(data, 120, 20, 20) == (0, 170, 0, 255)
    assert px(data, 120, 45, 15) == (255, 0, 0, 255)
    assert px(data, 120, 100, 60) == (171, 205, 239, 255)
    assert px(data, 120, 88, 60) == (17, 17, 17, 255)
    assert px(data, 120, 60, 78) == (0, 0, 0, 255)


def test_svg_path_fill_and_stroke(harness, tmp_path):
    svg = """<svg width="100" height="100">
  <path d="M10 80 L50 10 L90 80 Z" fill="#123456" stroke="#ffffff" stroke-width="2"/>
  <path d="M20 90 Q50 70 80 90" fill="none" stroke="#ff0000" stroke-width="2"/>
</svg>"""
    data, _ = render_svg(harness, tmp_path, svg, 100, 100, name="path")
    assert px(data, 100, 50, 60) == (18, 52, 86, 255)
    assert px(data, 100, 5, 5) == (255, 255, 255, 255)
    # Quadratic curve stroke passes near its midpoint (50, 80).
    assert px(data, 100, 50, 80) == (255, 0, 0, 255)


def test_svg_group_transform_and_style_inheritance(harness, tmp_path):
    svg = """<svg width="120" height="80">
  <g transform="translate(70,10) scale(1.5)" fill="#ff00ff">
    <polygon points="0,0 20,0 10,20"/>
  </g>
  <rect x="10" y="10" width="20" height="20" fill="#00ff00" transform="rotate(45 20 20)"/>
</svg>"""
    data, _ = render_svg(harness, tmp_path, svg, 120, 80, name="xf")
    assert px(data, 120, 85, 18) == (255, 0, 255, 255)
    # Rotated square still covers its centre (20, 20) but not a corner of the unrotated box.
    assert px(data, 120, 20, 20) == (0, 255, 0, 255)
    assert px(data, 120, 11, 11) == (255, 255, 255, 255) or px(data, 120, 11, 11) == (0, 0, 0, 0)


def test_svg_linear_and_radial_gradients(harness, tmp_path):
    svg = """<svg width="120" height="60">
  <defs>
    <linearGradient id="lg" x1="0%" y1="0%" x2="100%" y2="0%">
      <stop offset="0%" stop-color="#ff0000"/>
      <stop offset="100%" stop-color="#0000ff"/>
    </linearGradient>
    <radialGradient id="rg" cx="50%" cy="50%" r="50%">
      <stop offset="0%" stop-color="#ffffff"/>
      <stop offset="100%" stop-color="#000000"/>
    </radialGradient>
  </defs>
  <rect x="0" y="0" width="60" height="60" fill="url(#lg)"/>
  <circle cx="90" cy="30" r="25" fill="url(#rg)"/>
</svg>"""
    data, _ = render_svg(harness, tmp_path, svg, 120, 60, name="grad")
    left = px(data, 120, 2, 30)
    mid = px(data, 120, 30, 30)
    right = px(data, 120, 57, 30)
    assert left[0] > 220 and left[2] < 40
    assert abs(left[0] - right[2]) <= 16 and abs(left[2] - right[0]) <= 16
    assert 90 <= mid[0] <= 165 and 90 <= mid[2] <= 165
    center = px(data, 120, 90, 30)
    edge = px(data, 120, 66, 30)
    assert center[0] > 230 and center[1] > 230 and center[2] > 230
    assert edge[0] < 80 and edge[1] < 80 and edge[2] < 80


def test_svg_defs_use_and_group_use(harness, tmp_path):
    svg = """<svg width="120" height="80">
  <defs>
    <rect id="tile" x="0" y="0" width="20" height="20" fill="#00aa00"/>
    <circle id="dot" cx="0" cy="0" r="8" fill="#0000ff"/>
  </defs>
  <use href="#tile" x="60" y="50"/>
  <use xlink:href="#dot" transform="translate(30,20)"/>
  <use href="#missing" x="0" y="0"/>
</svg>"""
    data, _ = render_svg(harness, tmp_path, svg, 120, 80, name="use")
    assert px(data, 120, 70, 60) == (0, 170, 0, 255)
    assert px(data, 120, 30, 20) == (0, 0, 255, 255)
    assert px(data, 120, 2, 2) == (255, 255, 255, 255)


def test_svg_viewbox_scaling_and_viewport(harness, tmp_path):
    svg = """<svg width="50" height="50" viewBox="0 0 50 50">
  <rect x="0" y="0" width="25" height="25" fill="#ff0000"/>
</svg>"""
    data, _ = render_svg(harness, tmp_path, svg, 200, 200, name="vb")
    assert px(data, 200, 10, 10) == (255, 0, 0, 255)
    assert px(data, 200, 90, 90) == (255, 0, 0, 255)
    assert px(data, 200, 110, 110) == (255, 255, 255, 255)

    # Draw into a sub-rectangle of a larger canvas.
    data, _ = render_svg(harness, tmp_path, svg, 240, 240, name="vp", extra=[20, 20, 100, 100])
    assert px(data, 240, 25, 25) == (255, 0, 0, 255)
    assert px(data, 240, 65, 65) == (255, 0, 0, 255)
    assert px(data, 240, 10, 10) == (255, 255, 255, 255)
    assert px(data, 240, 130, 130) == (255, 255, 255, 255)


def test_svg_rounded_rect_and_text_fallback(harness, tmp_path):
    svg = """<svg width="100" height="60">
  <rect x="5" y="5" width="40" height="40" rx="10" ry="10" fill="#ff8800"/>
  <text x="60" y="30" font-size="16" fill="#222222">Hi</text>
</svg>"""
    data, _ = render_svg(harness, tmp_path, svg, 100, 60, name="rt")
    assert px(data, 100, 25, 25) == (255, 136, 0, 255)
    # Rounded corner: the exact corner pixel is outside the radius.
    assert px(data, 100, 6, 6) == (255, 255, 255, 255)
    # Text fallback boxes are drawn with the fill colour (two glyphs).
    assert px(data, 100, 62, 26) == (34, 34, 34, 255)


def test_svg_rejects_invalid_input(harness, tmp_path):
    src = tmp_path / "not.svg"
    src.write_text("<html><body>no vector art here</body></html>")
    r = run(harness, ["svg", str(src), "-", "10", "10"])
    assert r.returncode == 1
    assert "parse failed" in r.stdout


def test_svg_gunzip(harness, tmp_path):
    svg = '<svg width="20" height="20"><rect width="20" height="20" fill="#ff0000"/></svg>'
    gz = gzip.compress(svg.encode())
    src = tmp_path / "art.svgz"
    src.write_bytes(gz)
    out = tmp_path / "art.svg"
    r = run(harness, ["gunzip", str(src), str(out)])
    assert r.returncode == 0, r.stdout + r.stderr
    assert out.read_text() == svg
    # Rendered after gunzip.
    data, _ = render_svg(harness, tmp_path, out.read_text(), 20, 20, name="unz")
    assert px(data, 20, 10, 10) == (255, 0, 0, 255)

    bad = tmp_path / "bad.svgz"
    bad.write_bytes(b"not gzip")
    r = run(harness, ["gunzip", str(bad), str(tmp_path / "x.svg")])
    assert r.returncode == 1
