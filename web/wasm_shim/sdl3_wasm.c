/*
 * sdl3_wasm.c — software-rendering SDL3 shim for the C+ WebAssembly apps.
 *
 * Implements the SDL3 subset used by apps/common/cui.hp (window, RGBA
 * framebuffer renderer, font-atlas textures, event queue, performance clock)
 * and the pomodoro chime audio stream. Frames land in one RGBA buffer that the
 * page reads through cp_fb(); mouse, keyboard and text arrive through
 * cp_sdl_pointer / cp_sdl_key / cp_sdl_text.
 */
#include "SDL3/SDL.h"
#include <stdlib.h>
#include <math.h>

__attribute__((import_module("env"), import_name("now_ms"))) extern double env_now_ms(void);

struct SDL_Window { int w, h; };
struct SDL_Renderer { int unused; };
struct SDL_Texture {
    int w, h;
    unsigned char *px;
    int cr, cg, cb, ca;
};
struct SDL_AudioStream { int ok; };

static SDL_Window g_win;
static SDL_Renderer g_ren;
static unsigned char *g_fb = 0;
static int g_fb_w = 0;
static int g_fb_h = 0;
static int g_col_r = 0, g_col_g = 0, g_col_b = 0, g_col_a = 255;
static int g_clip_x0 = 0, g_clip_y0 = 0, g_clip_x1 = 0, g_clip_y1 = 0;
static int g_sound_pending = 0;
static const char *g_err = "";

#define EVQ_CAP 512
static SDL_Event g_evq[EVQ_CAP];
static int g_evq_head = 0;
static int g_evq_tail = 0;

static int ifloor(double v) {
    int i = (int)v;
    if ((double)i > v) i--;
    return i;
}

static int iceil(double v) {
    int i = (int)v;
    if ((double)i < v) i++;
    return i;
}

const unsigned char *cp_sdl_fb(void) { return g_fb; }
int cp_sdl_w(void) { return g_fb_w; }
int cp_sdl_h(void) { return g_fb_h; }
int cp_sdl_take_sound(void) { int s = g_sound_pending; g_sound_pending = 0; return s; }

/* ------------------------------------------------------------ lifecycle */

int SDL_Init(unsigned int flags) {
    (void)flags;
    return 1;
}

int SDL_InitSubSystem(unsigned int flags) {
    (void)flags;
    return 1;
}

void SDL_Quit(void) {}

const char *SDL_GetError(void) { return g_err; }
int SDL_SetHint(const char *name, const char *value) { (void)name; (void)value; return 1; }

SDL_Window *SDL_CreateWindow(const char *title, int w, int h, unsigned int flags) {
    (void)title;
    (void)flags;
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    if (g_fb != 0) { free(g_fb); g_fb = 0; }
    g_fb = (unsigned char *)malloc((size_t)w * (size_t)h * 4u);
    if (g_fb == 0) return 0;
    memset(g_fb, 0, (size_t)w * (size_t)h * 4u);
    g_fb_w = w;
    g_fb_h = h;
    g_win.w = w;
    g_win.h = h;
    g_clip_x0 = 0;
    g_clip_y0 = 0;
    g_clip_x1 = w;
    g_clip_y1 = h;
    g_col_r = 0; g_col_g = 0; g_col_b = 0; g_col_a = 255;
    return &g_win;
}

void SDL_DestroyWindow(SDL_Window *win) { (void)win; }

int SDL_GetWindowSizeInPixels(SDL_Window *win, int *pw, int *ph) {
    if (win == 0) return 0;
    if (pw != 0) *pw = win->w;
    if (ph != 0) *ph = win->h;
    return 1;
}

int SDL_StartTextInput(SDL_Window *win) { (void)win; return 1; }

SDL_Renderer *SDL_CreateRenderer(SDL_Window *win, const char *name) {
    (void)win;
    (void)name;
    return &g_ren;
}

void SDL_DestroyRenderer(SDL_Renderer *ren) { (void)ren; }
int SDL_SetRenderDrawBlendMode(SDL_Renderer *ren, int mode) { (void)ren; (void)mode; return 1; }
int SDL_SetRenderScale(SDL_Renderer *ren, float sx, float sy) { (void)ren; (void)sx; (void)sy; return 1; }

int SDL_SetRenderDrawColor(SDL_Renderer *ren, Uint8 r, Uint8 g, Uint8 b, Uint8 a) {
    (void)ren;
    g_col_r = r; g_col_g = g; g_col_b = b; g_col_a = a;
    return 1;
}

static void fb_store(int x, int y, int r, int g, int b) {
    unsigned char *p = g_fb + ((size_t)y * (size_t)g_fb_w + (size_t)x) * 4u;
    p[0] = (unsigned char)r;
    p[1] = (unsigned char)g;
    p[2] = (unsigned char)b;
    p[3] = 255;
}

static void fb_blend(int x, int y, int r, int g, int b, int a) {
    if (x < g_clip_x0 || x >= g_clip_x1 || y < g_clip_y0 || y >= g_clip_y1) return;
    if (x < 0 || y < 0 || x >= g_fb_w || y >= g_fb_h) return;
    if (a >= 255) { fb_store(x, y, r, g, b); return; }
    if (a <= 0) return;
    unsigned char *p = g_fb + ((size_t)y * (size_t)g_fb_w + (size_t)x) * 4u;
    int ia = 255 - a;
    p[0] = (unsigned char)((r * a + p[0] * ia) / 255);
    p[1] = (unsigned char)((g * a + p[1] * ia) / 255);
    p[2] = (unsigned char)((b * a + p[2] * ia) / 255);
    p[3] = 255;
}

int SDL_RenderClear(SDL_Renderer *ren) {
    (void)ren;
    if (g_fb == 0) return 0;
    for (int y = 0; y < g_fb_h; y++) {
        for (int x = 0; x < g_fb_w; x++)
            fb_store(x, y, g_col_r, g_col_g, g_col_b);
    }
    return 1;
}

int SDL_RenderFillRect(SDL_Renderer *ren, const SDL_FRect *rect) {
    (void)ren;
    if (g_fb == 0 || rect == 0) return 0;
    int x0 = iceil((double)rect->x - 0.5);
    int x1 = iceil((double)rect->x + (double)rect->w - 0.5);
    int y0 = iceil((double)rect->y - 0.5);
    int y1 = iceil((double)rect->y + (double)rect->h - 0.5);
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > g_fb_w) x1 = g_fb_w;
    if (y1 > g_fb_h) y1 = g_fb_h;
    for (int y = y0; y < y1; y++) {
        for (int x = x0; x < x1; x++)
            fb_blend(x, y, g_col_r, g_col_g, g_col_b, g_col_a);
    }
    return 1;
}

int SDL_SetRenderClipRect(SDL_Renderer *ren, const SDL_Rect *rect) {
    (void)ren;
    if (rect == 0) {
        g_clip_x0 = 0;
        g_clip_y0 = 0;
        g_clip_x1 = g_fb_w;
        g_clip_y1 = g_fb_h;
        return 1;
    }
    g_clip_x0 = rect->x;
    g_clip_y0 = rect->y;
    g_clip_x1 = rect->x + rect->w;
    g_clip_y1 = rect->y + rect->h;
    if (g_clip_x0 < 0) g_clip_x0 = 0;
    if (g_clip_y0 < 0) g_clip_y0 = 0;
    if (g_clip_x1 > g_fb_w) g_clip_x1 = g_fb_w;
    if (g_clip_y1 > g_fb_h) g_clip_y1 = g_fb_h;
    return 1;
}

static void fill_triangle(const SDL_Vertex *v0, const SDL_Vertex *v1, const SDL_Vertex *v2,
                          int r, int g, int b, int a) {
    double x0 = (double)v0->position.x, y0 = (double)v0->position.y;
    double x1 = (double)v1->position.x, y1 = (double)v1->position.y;
    double x2 = (double)v2->position.x, y2 = (double)v2->position.y;
    double area = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0);
    if (area == 0.0) return;
    double minx = x0, maxx = x0, miny = y0, maxy = y0;
    if (x1 < minx) minx = x1;
    if (x2 < minx) minx = x2;
    if (x1 > maxx) maxx = x1;
    if (x2 > maxx) maxx = x2;
    if (y1 < miny) miny = y1;
    if (y2 < miny) miny = y2;
    if (y1 > maxy) maxy = y1;
    if (y2 > maxy) maxy = y2;
    int ix0 = ifloor(minx) - 1;
    int ix1 = iceil(maxx) + 1;
    int iy0 = ifloor(miny) - 1;
    int iy1 = iceil(maxy) + 1;
    if (ix0 < 0) ix0 = 0;
    if (iy0 < 0) iy0 = 0;
    if (ix1 > g_fb_w) ix1 = g_fb_w;
    if (iy1 > g_fb_h) iy1 = g_fb_h;
    for (int y = iy0; y < iy1; y++) {
        double py = (double)y + 0.5;
        for (int x = ix0; x < ix1; x++) {
            double px = (double)x + 0.5;
            double w0 = ((x1 - px) * (y2 - py) - (x2 - px) * (y1 - py)) / area;
            double w1 = ((x2 - px) * (y0 - py) - (x0 - px) * (y2 - py)) / area;
            double w2 = 1.0 - w0 - w1;
            if (w0 >= -0.0001 && w1 >= -0.0001 && w2 >= -0.0001)
                fb_blend(x, y, r, g, b, a);
        }
    }
}

int SDL_RenderGeometry(SDL_Renderer *ren, SDL_Texture *tex, const SDL_Vertex *verts,
                       int nverts, const int *indices, int nindices) {
    (void)ren;
    (void)tex;
    if (g_fb == 0 || verts == 0 || indices == 0) return 0;
    for (int i = 0; i + 2 < nindices; i += 3) {
        int a0 = indices[i], a1 = indices[i + 1], a2 = indices[i + 2];
        if (a0 < 0 || a0 >= nverts || a1 < 0 || a1 >= nverts || a2 < 0 || a2 >= nverts) continue;
        SDL_FColor c = verts[a0].color;
        int r = (int)(c.r * 255.0f + 0.5f);
        int g = (int)(c.g * 255.0f + 0.5f);
        int b = (int)(c.b * 255.0f + 0.5f);
        int a = (int)(c.a * 255.0f + 0.5f);
        fill_triangle(&verts[a0], &verts[a1], &verts[a2], r, g, b, a);
    }
    return 1;
}

int SDL_RenderPresent(SDL_Renderer *ren) { (void)ren; return 1; }

/* -------------------------------------------------------------- textures */

SDL_Texture *SDL_CreateTexture(SDL_Renderer *ren, int format, int access, int w, int h) {
    (void)ren;
    (void)format;
    (void)access;
    SDL_Texture *t = (SDL_Texture *)malloc(sizeof(SDL_Texture));
    if (t == 0) return 0;
    t->w = w;
    t->h = h;
    t->px = (unsigned char *)malloc((size_t)w * (size_t)h * 4u);
    if (t->px == 0) {
        free(t);
        return 0;
    }
    memset(t->px, 0, (size_t)w * (size_t)h * 4u);
    t->cr = 255; t->cg = 255; t->cb = 255; t->ca = 255;
    return t;
}

int SDL_UpdateTexture(SDL_Texture *tex, const SDL_Rect *rect, const void *pixels, int pitch) {
    (void)rect;
    if (tex == 0 || pixels == 0) return 0;
    const unsigned char *src = (const unsigned char *)pixels;
    for (int y = 0; y < tex->h; y++) {
        for (int x = 0; x < tex->w; x++) {
            const unsigned char *s = src + (size_t)y * (size_t)pitch + (size_t)x * 4u;
            unsigned char *d = tex->px + ((size_t)y * (size_t)tex->w + (size_t)x) * 4u;
            d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; d[3] = s[3];
        }
    }
    return 1;
}

int SDL_SetTextureColorMod(SDL_Texture *tex, Uint8 r, Uint8 g, Uint8 b) {
    if (tex == 0) return 0;
    tex->cr = r; tex->cg = g; tex->cb = b;
    return 1;
}

int SDL_SetTextureAlphaMod(SDL_Texture *tex, Uint8 a) {
    if (tex == 0) return 0;
    tex->ca = a;
    return 1;
}

int SDL_SetTextureBlendMode(SDL_Texture *tex, int mode) { (void)tex; (void)mode; return 1; }
int SDL_SetTextureScaleMode(SDL_Texture *tex, int mode) { (void)tex; (void)mode; return 1; }

void SDL_DestroyTexture(SDL_Texture *tex) {
    if (tex == 0) return;
    if (tex->px != 0) free(tex->px);
    free(tex);
}

int SDL_RenderTexture(SDL_Renderer *ren, SDL_Texture *tex, const SDL_FRect *src, const SDL_FRect *dst) {
    (void)ren;
    if (g_fb == 0 || tex == 0 || dst == 0) return 0;
    double sx0 = src != 0 ? (double)src->x : 0.0;
    double sy0 = src != 0 ? (double)src->y : 0.0;
    double sw = src != 0 ? (double)src->w : (double)tex->w;
    double sh = src != 0 ? (double)src->h : (double)tex->h;
    if (sw <= 0.0 || sh <= 0.0 || dst->w <= 0.0f || dst->h <= 0.0f) return 0;
    int dx0 = iceil((double)dst->x - 0.5);
    int dx1 = iceil((double)dst->x + (double)dst->w - 0.5);
    int dy0 = iceil((double)dst->y - 0.5);
    int dy1 = iceil((double)dst->y + (double)dst->h - 0.5);
    if (dx0 < 0) dx0 = 0;
    if (dy0 < 0) dy0 = 0;
    if (dx1 > g_fb_w) dx1 = g_fb_w;
    if (dy1 > g_fb_h) dy1 = g_fb_h;
    for (int y = dy0; y < dy1; y++) {
        double v = ((double)y + 0.5 - (double)dst->y) * sh / (double)dst->h + sy0;
        int ty = ifloor(v);
        if (ty < 0) ty = 0;
        if (ty >= tex->h) ty = tex->h - 1;
        for (int x = dx0; x < dx1; x++) {
            double u = ((double)x + 0.5 - (double)dst->x) * sw / (double)dst->w + sx0;
            int tx = ifloor(u);
            if (tx < 0) tx = 0;
            if (tx >= tex->w) tx = tex->w - 1;
            const unsigned char *s = tex->px + ((size_t)ty * (size_t)tex->w + (size_t)tx) * 4u;
            int a = (int)s[3] * tex->ca / 255;
            if (a <= 0) continue;
            int r = (int)s[0] * tex->cr / 255;
            int g = (int)s[1] * tex->cg / 255;
            int b = (int)s[2] * tex->cb / 255;
            fb_blend(x, y, r, g, b, a);
        }
    }
    return 1;
}

SDL_Surface *SDL_RenderReadPixels(SDL_Renderer *ren, const SDL_Rect *rect) {
    (void)ren;
    (void)rect;
    if (g_fb == 0) return 0;
    SDL_Surface *s = (SDL_Surface *)malloc(sizeof(SDL_Surface));
    if (s == 0) return 0;
    int n = g_fb_w * g_fb_h * 4;
    s->pixels = malloc((size_t)n);
    if (s->pixels == 0) {
        free(s);
        return 0;
    }
    memcpy(s->pixels, g_fb, (size_t)n);
    s->w = g_fb_w;
    s->h = g_fb_h;
    s->format = SDL_PIXELFORMAT_RGBA32;
    s->pitch = g_fb_w * 4;
    return s;
}

int SDL_ConvertPixels(int w, int h, int src_fmt, const void *src, int src_pitch,
                      int dst_fmt, void *dst, int dst_pitch) {
    const unsigned char *sp = (const unsigned char *)src;
    unsigned char *dp = (unsigned char *)dst;
    for (int y = 0; y < h; y++) {
        const unsigned char *sr = sp + (size_t)y * (size_t)src_pitch;
        unsigned char *dr = dp + (size_t)y * (size_t)dst_pitch;
        for (int x = 0; x < w; x++) {
            if (src_fmt == SDL_PIXELFORMAT_RGB24) {
                dr[x * 3 + 0] = sr[x * 3 + 0];
                dr[x * 3 + 1] = sr[x * 3 + 1];
                dr[x * 3 + 2] = sr[x * 3 + 2];
            } else if (dst_fmt == SDL_PIXELFORMAT_RGB24) {
                dr[x * 3 + 0] = sr[x * 4 + 0];
                dr[x * 3 + 1] = sr[x * 4 + 1];
                dr[x * 3 + 2] = sr[x * 4 + 2];
            } else {
                dr[x * 4 + 0] = sr[x * 4 + 0];
                dr[x * 4 + 1] = sr[x * 4 + 1];
                dr[x * 4 + 2] = sr[x * 4 + 2];
                dr[x * 4 + 3] = sr[x * 4 + 3];
            }
        }
    }
    return 1;
}

void SDL_DestroySurface(SDL_Surface *s) {
    if (s == 0) return;
    if (s->pixels != 0) free(s->pixels);
    free(s);
}

/* ---------------------------------------------------------------- events */

int SDL_PushEvent(SDL_Event *ev) {
    int next = (g_evq_tail + 1) % EVQ_CAP;
    if (next == g_evq_head) return 0;
    g_evq[g_evq_tail] = *ev;
    g_evq_tail = next;
    return 1;
}

int SDL_PollEvent(SDL_Event *ev) {
    if (g_evq_head == g_evq_tail) return 0;
    SDL_Event e = g_evq[g_evq_head];
    g_evq_head = (g_evq_head + 1) % EVQ_CAP;
    *ev = e;
    if (e.type == SDL_EVENT_TEXT_INPUT)
        ev->text.text = ev->text_storage;
    return 1;
}

SDL_Keycode SDL_GetKeyFromScancode(SDL_Scancode sc, SDL_Keymod mod, int b) {
    (void)mod;
    (void)b;
    if (sc >= SDL_SCANCODE_A && sc <= SDL_SCANCODE_Z)
        return 'a' + (sc - SDL_SCANCODE_A);
    if (sc >= SDL_SCANCODE_0 && sc <= SDL_SCANCODE_9)
        return '0' + (sc - SDL_SCANCODE_0);
    switch (sc) {
        case SDL_SCANCODE_RETURN: return SDLK_RETURN;
        case SDL_SCANCODE_ESCAPE: return SDLK_ESCAPE;
        case SDL_SCANCODE_BACKSPACE: return SDLK_BACKSPACE;
        case SDL_SCANCODE_TAB: return SDLK_TAB;
        case SDL_SCANCODE_SPACE: return SDLK_SPACE;
        case SDL_SCANCODE_DELETE: return SDLK_DELETE;
        case SDL_SCANCODE_LEFT: return SDLK_LEFT;
        case SDL_SCANCODE_RIGHT: return SDLK_RIGHT;
        case SDL_SCANCODE_UP: return SDLK_UP;
        case SDL_SCANCODE_DOWN: return SDLK_DOWN;
        case SDL_SCANCODE_HOME: return SDLK_HOME;
        case SDL_SCANCODE_END: return SDLK_END;
        default: return 0;
    }
}

void cp_sdl_pointer(int x, int y, int state) {
    SDL_Event ev;
    memset(&ev, 0, sizeof(ev));
    if (state == 0) {
        ev.type = SDL_EVENT_MOUSE_MOTION;
        ev.motion.x = x;
        ev.motion.y = y;
        SDL_PushEvent(&ev);
    } else if (state == 1) {
        ev.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
        ev.button.button = SDL_BUTTON_LEFT;
        ev.button.down = 1;
        ev.button.x = x;
        ev.button.y = y;
        SDL_PushEvent(&ev);
    } else if (state == 2) {
        ev.type = SDL_EVENT_MOUSE_BUTTON_UP;
        ev.button.button = SDL_BUTTON_LEFT;
        ev.button.down = 0;
        ev.button.x = x;
        ev.button.y = y;
        SDL_PushEvent(&ev);
    } else if (state == 3) {
        ev.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
        ev.button.button = SDL_BUTTON_RIGHT;
        ev.button.down = 1;
        ev.button.x = x;
        ev.button.y = y;
        SDL_PushEvent(&ev);
    } else if (state == 4) {
        ev.type = SDL_EVENT_MOUSE_BUTTON_UP;
        ev.button.button = SDL_BUTTON_RIGHT;
        ev.button.down = 0;
        ev.button.x = x;
        ev.button.y = y;
        SDL_PushEvent(&ev);
    }
}

void cp_sdl_key(int code, int mods, int down) {
    SDL_Event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
    ev.key.key = code;
    ev.key.scancode = 0;
    ev.key.mod = mods;
    ev.key.down = down ? 1 : 0;
    ev.key.repeat = 0;
    SDL_PushEvent(&ev);
}

void cp_sdl_text(const char *s, int len) {
    if (s == 0 || len <= 0) return;
    if (len > 255) len = 255;
    SDL_Event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = SDL_EVENT_TEXT_INPUT;
    memcpy(ev.text_storage, s, (size_t)len);
    ev.text_storage[len] = 0;
    ev.text.text = ev.text_storage;
    SDL_PushEvent(&ev);
}

/* ---------------------------------------------------------------- timing */

Uint64 SDL_GetPerformanceCounter(void) {
    return (Uint64)(env_now_ms() * 1000.0);
}

Uint64 SDL_GetPerformanceFrequency(void) {
    return (Uint64)1000000;
}

/* ----------------------------------------------------------------- audio */

SDL_AudioStream *SDL_OpenAudioDeviceStream(unsigned int dev, const SDL_AudioSpec *spec, void *cb, void *ud) {
    (void)dev;
    (void)spec;
    (void)cb;
    (void)ud;
    SDL_AudioStream *s = (SDL_AudioStream *)malloc(sizeof(SDL_AudioStream));
    if (s == 0) return 0;
    s->ok = 1;
    return s;
}

int SDL_ResumeAudioStreamDevice(SDL_AudioStream *stream) { (void)stream; return 1; }

int SDL_PutAudioStreamData(SDL_AudioStream *stream, const void *buf, int len) {
    (void)buf;
    (void)len;
    if (stream == 0) return 0;
    g_sound_pending++;
    return 1;
}

void SDL_DestroyAudioStream(SDL_AudioStream *stream) {
    if (stream != 0) free(stream);
}
