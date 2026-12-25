#ifndef FB_H
#define FB_H
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

typedef struct { int w, h; uint32_t *px; } Framebuffer;

static inline uint32_t rgb(int r, int g, int b) {
    if (r < 0) r = 0; if (r > 255) r = 255;
    if (g < 0) g = 0; if (g > 255) g = 255;
    if (b < 0) b = 0; if (b > 255) b = 255;
    return ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}
static inline uint32_t shade(uint32_t c, float k) {
    int r = (int)(((c >> 16) & 255) * k);
    int g = (int)(((c >> 8) & 255) * k);
    int b = (int)((c & 255) * k);
    return rgb(r, g, b);
}
static inline uint32_t mixc(uint32_t a, uint32_t b, float t) {
    if (t < 0) t = 0; if (t > 1) t = 1;
    int ar = (int)((a >> 16) & 255), ag = (int)((a >> 8) & 255), ab = (int)(a & 255);
    int br = (int)((b >> 16) & 255), bg = (int)((b >> 8) & 255), bb = (int)(b & 255);
    return rgb((int)(ar + (br - ar) * t), (int)(ag + (bg - ag) * t), (int)(ab + (bb - ab) * t));
}

static inline int fb_init(Framebuffer *fb, int w, int h) {
    fb->w = w; fb->h = h;
    fb->px = (uint32_t *)malloc((size_t)w * (size_t)h * sizeof(uint32_t));
    if (!fb->px) return 0;
    memset(fb->px, 0, (size_t)w * (size_t)h * sizeof(uint32_t));
    return 1;
}
static inline void fb_free(Framebuffer *fb) { free(fb->px); fb->px = NULL; }
static inline void fb_clear(Framebuffer *fb, uint32_t c) {
    size_t n = (size_t)fb->w * (size_t)fb->h;
    for (size_t i = 0; i < n; i++) fb->px[i] = c;
}
static inline void fb_px(Framebuffer *fb, int x, int y, uint32_t c) {
    if (x < 0 || y < 0 || x >= fb->w || y >= fb->h) return;
    fb->px[(size_t)y * (size_t)fb->w + (size_t)x] = c;
}
static inline void fb_blend(Framebuffer *fb, int x, int y, uint32_t c, float a) {
    if (x < 0 || y < 0 || x >= fb->w || y >= fb->h) return;
    uint32_t *p = fb->px + (size_t)y * (size_t)fb->w + (size_t)x;
    *p = mixc(*p, c, a);
}
static inline void fb_rect(Framebuffer *fb, int x, int y, int w, int h, uint32_t c) {
    int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
    int x1 = x + w > fb->w ? fb->w : x + w, y1 = y + h > fb->h ? fb->h : y + h;
    for (int yy = y0; yy < y1; yy++) {
        uint32_t *row = fb->px + (size_t)yy * (size_t)fb->w;
        for (int xx = x0; xx < x1; xx++) row[xx] = c;
    }
}
static inline void fb_rect_alpha(Framebuffer *fb, int x, int y, int w, int h, uint32_t c, float a) {
    int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
    int x1 = x + w > fb->w ? fb->w : x + w, y1 = y + h > fb->h ? fb->h : y + h;
    for (int yy = y0; yy < y1; yy++)
        for (int xx = x0; xx < x1; xx++) fb_blend(fb, xx, yy, c, a);
}
static inline void fb_frame(Framebuffer *fb, int x, int y, int w, int h, uint32_t c) {
    fb_rect(fb, x, y, w, 1, c); fb_rect(fb, x, y + h - 1, w, 1, c);
    fb_rect(fb, x, y, 1, h, c); fb_rect(fb, x + w - 1, y, 1, h, c);
}
static inline void fb_line(Framebuffer *fb, int x0, int y0, int x1, int y1, uint32_t c) {
    int dx = x1 - x0, dy = y1 - y0;
    if (dx < 0) dx = -dx; if (dy < 0) dy = -dy;
    int sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1;
    int err = dx - dy;
    for (int guard = 0; guard < 8192; guard++) {
        fb_px(fb, x0, y0, c);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 > -dy) { err -= dy; x0 += sx; }
        if (e2 < dx) { err += dx; y0 += sy; }
    }
}
static inline void fb_circle(Framebuffer *fb, int cx, int cy, int r, uint32_t c) {
    for (int y = -r; y <= r; y++)
        for (int x = -r; x <= r; x++)
            if (x * x + y * y <= r * r) fb_px(fb, cx + x, cy + y, c);
}
static inline void fb_disc_alpha(Framebuffer *fb, int cx, int cy, int r, uint32_t c, float a) {
    for (int y = -r; y <= r; y++)
        for (int x = -r; x <= r; x++)
            if (x * x + y * y <= r * r) fb_blend(fb, cx + x, cy + y, c, a);
}
static inline void fb_tri(Framebuffer *fb, float ax, float ay, float bx, float by, float cx, float cy, uint32_t c) {
    int minx = (int)floorf(fminf(ax, fminf(bx, cx))) - 1, maxx = (int)ceilf(fmaxf(ax, fmaxf(bx, cx))) + 1;
    int miny = (int)floorf(fminf(ay, fminf(by, cy))) - 1, maxy = (int)ceilf(fmaxf(ay, fmaxf(by, cy))) + 1;
    float d = (by - cy) * (ax - cx) + (cx - bx) * (ay - cy);
    if (fabsf(d) < 1e-6f) return;
    for (int y = miny; y <= maxy; y++)
        for (int x = minx; x <= maxx; x++) {
            float px = x + 0.5f, py = y + 0.5f;
            float w0 = ((by - cy) * (px - cx) + (cx - bx) * (py - cy)) / d;
            float w1 = ((cy - ay) * (px - cx) + (ax - cx) * (py - cy)) / d;
            float w2 = 1.0f - w0 - w1;
            if (w0 >= 0 && w1 >= 0 && w2 >= 0) fb_px(fb, x, y, c);
        }
}

/* 5x7 ASCII font, columns are bit rows (bit0 top). Covers 32..127. */
static const unsigned char FB_FONT[96][5] = {
{0,0,0,0,0},{0,0,0x5F,0,0},{0,7,0,7,0},{0x14,0x7F,0x14,0x7F,0x14},{0x24,0x2A,0x7F,0x2A,0x12},{0x23,0x13,8,0x64,0x62},
{0x36,0x49,0x55,0x22,0x50},{0,5,3,0,0},{0,0x1C,0x22,0x41,0},{0,0x41,0x22,0x1C,0},{0x14,8,0x3E,8,0x14},{8,8,0x3E,8,8},
{0,0x50,0x30,0,0},{8,8,8,8,8},{0,0x60,0x60,0,0},{0x20,0x10,8,4,2},{0x3E,0x51,0x49,0x45,0x3E},{0,0x42,0x7F,0x40,0},
{0x42,0x61,0x51,0x49,0x46},{0x21,0x41,0x45,0x4B,0x31},{0x18,0x14,0x12,0x7F,0x10},{0x27,0x45,0x45,0x45,0x39},{0x3C,0x4A,0x49,0x49,0x30},
{1,0x71,9,5,3},{0x36,0x49,0x49,0x49,0x36},{6,0x49,0x49,0x29,0x1E},{0,0x36,0x36,0,0},{0,0x56,0x36,0,0},{8,0x14,0x22,0x41,0},
{0x14,0x14,0x14,0x14,0x14},{0,0x41,0x22,0x14,8},{2,1,0x51,9,6},{0x32,0x49,0x79,0x41,0x3E},{0x7E,0x11,0x11,0x11,0x7E},
{0x7F,0x49,0x49,0x49,0x36},{0x3E,0x41,0x41,0x41,0x22},{0x7F,0x41,0x41,0x22,0x1C},{0x7F,0x49,0x49,0x49,0x41},{0x7F,9,9,9,1},
{0x3E,0x41,0x49,0x49,0x7A},{0x7F,8,8,8,0x7F},{0,0x41,0x7F,0x41,0},{0x20,0x40,0x41,0x3F,1},{0x7F,8,0x14,0x22,0x41},
{0x7F,0x40,0x40,0x40,0x40},{0x7F,2,0x0C,2,0x7F},{0x7F,4,8,0x10,0x7F},{0x3E,0x41,0x41,0x41,0x3E},{0x7F,9,9,9,6},
{0x3E,0x41,0x51,0x21,0x5E},{0x7F,9,0x19,0x29,0x46},{0x46,0x49,0x49,0x49,0x31},{1,1,0x7F,1,1},{0x3F,0x40,0x40,0x40,0x3F},
{0x1F,0x20,0x40,0x20,0x1F},{0x3F,0x40,0x38,0x40,0x3F},{0x63,0x14,8,0x14,0x63},{7,8,0x70,8,7},{0x61,0x51,0x49,0x45,0x43},
{0,0x7F,0x41,0x41,0},{0x02,4,8,0x10,0x20},{0,0x41,0x41,0x7F,0},{4,2,1,2,4},{0x40,0x40,0x40,0x40,0x40},{0,1,2,4,0},
{0x20,0x54,0x54,0x54,0x78},{0x7F,0x48,0x44,0x44,0x38},{0x38,0x44,0x44,0x44,0x20},{0x38,0x44,0x44,0x48,0x7F},{0x38,0x54,0x54,0x54,0x18},
{8,0x7E,9,1,2},{0x0C,0x52,0x52,0x52,0x3E},{0x7F,8,4,4,0x78},{0,0x44,0x7D,0x40,0},{0x20,0x40,0x44,0x3D,0},{0x7F,0x10,0x28,0x44,0},
{0,0x41,0x7F,0x40,0},{0x7C,4,0x18,4,0x78},{0x7C,8,4,4,0x78},{0x38,0x44,0x44,0x44,0x38},{0x7C,0x14,0x14,0x14,8},{8,0x14,0x14,0x18,0x7C},
{0x7C,8,4,4,8},{0x48,0x54,0x54,0x54,0x20},{4,0x3F,0x44,0x40,0x20},{0x3C,0x40,0x40,0x20,0x7C},{0x1C,0x20,0x40,0x20,0x1C},
{0x3C,0x40,0x30,0x40,0x3C},{0x44,0x28,0x10,0x28,0x44},{0x0C,0x50,0x50,0x50,0x3C},{0x44,0x64,0x54,0x4C,0x44},{0,8,0x36,0x41,0},
{0,0,0x7F,0,0},{0,0x41,0x36,8,0},{0x10,8,8,0x10,8},{0,0,0,0,0}
};

static inline void fb_glyph(Framebuffer *fb, int x, int y, int ch, uint32_t c, int s) {
    if (ch < 32 || ch > 127) ch = '?';
    const unsigned char *g = FB_FONT[ch - 32];
    for (int col = 0; col < 5; col++)
        for (int row = 0; row < 7; row++)
            if (g[col] & (1 << row))
                fb_rect(fb, x + col * s, y + row * s, s, s, c);
}
static inline void fb_text(Framebuffer *fb, int x, int y, const char *s, uint32_t c, int scale) {
    int cx = x;
    for (; *s; s++) { fb_glyph(fb, cx, y, (unsigned char)*s, c, scale); cx += 6 * scale; }
}
static inline void fb_text_shadow(Framebuffer *fb, int x, int y, const char *s, uint32_t c, int scale) {
    fb_text(fb, x + scale, y + scale, s, 0x000000, scale);
    fb_text(fb, x, y, s, c, scale);
}
static inline int fb_text_w(const char *s, int scale) { return (int)strlen(s) * 6 * scale; }

static inline int fb_ppm(Framebuffer *fb, const char *path) {
    FILE *f = fopen(path, "wb");
    if (!f) return 0;
    fprintf(f, "P6\n%d %d\n255\n", fb->w, fb->h);
    unsigned char *row = (unsigned char *)malloc((size_t)fb->w * 3);
    if (!row) { fclose(f); return 0; }
    for (int y = 0; y < fb->h; y++) {
        uint32_t *src = fb->px + (size_t)y * (size_t)fb->w;
        for (int x = 0; x < fb->w; x++) {
            uint32_t c = src[x];
            row[x * 3] = (unsigned char)((c >> 16) & 255);
            row[x * 3 + 1] = (unsigned char)((c >> 8) & 255);
            row[x * 3 + 2] = (unsigned char)(c & 255);
        }
        fwrite(row, 1, (size_t)fb->w * 3, f);
    }
    free(row);
    fclose(f);
    return 1;
}
static inline uint32_t fb_hash(const Framebuffer *fb) {
    uint32_t h = 2166136261u;
    size_t n = (size_t)fb->w * (size_t)fb->h;
    for (size_t i = 0; i < n; i++) { h ^= fb->px[i]; h *= 16777619u; }
    return h;
}
/* nearest-neighbour upscale: src becomes dst (dst allocated) */
static inline int fb_scale(const Framebuffer *src, Framebuffer *dst) {
    if (!fb_init(dst, src->w, src->h)) return 0;
    for (int y = 0; y < dst->h; y++)
        for (int x = 0; x < dst->w; x++)
            dst->px[(size_t)y * (size_t)dst->w + (size_t)x] = src->px[(size_t)y * (size_t)src->w + (size_t)x];
    return 1;
}
#endif
