/*
 * cwriter_render.cp — SDL3 renderer for cwriter: TrueType glyph atlas built
 * from stb_truetype bitmaps, page drawing, headless PNG export (software
 * renderer) and the interactive editor window.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <SDL3/SDL.h>
#include "stb_truetype.h"
#include "stb_image.h"
#include "stb_image_write.h"
#include "cwriter.h"

/* ---------- glyph atlas ---------- */

#define CW_GLYPHS 95
#define CW_ATLAS_ROW_W 512
#define CW_MAX_ATLAS 48

typedef struct {
    int face;
    int size;
    SDL_Texture *tex;
    int tex_w;
    int tex_h;
    float gadv[CW_GLYPHS];
    int gx[CW_GLYPHS];
    int gy[CW_GLYPHS];
    int gw[CW_GLYPHS];
    int gh[CW_GLYPHS];
    int gxo[CW_GLYPHS];
    int gyo[CW_GLYPHS];
} Atlas;

static Atlas g_atlas[CW_MAX_ATLAS];
static int g_natlas = 0;
static SDL_Renderer *g_atlas_ren = NULL;

static stbtt_fontinfo g_rfi[6];
static unsigned char *g_rdata[6];
static int g_rfi_state[6];

static int render_font(int face, stbtt_fontinfo **out) {
    if (face < 0 || face >= 6) face = 0;
    if (g_rfi_state[face] == 0) {
        g_rfi_state[face] = -1;
        const char *path = cw_font_path(face);
        FILE *f = fopen(path, "rb");
        if (f != NULL) {
            long sz = -1;
            CPLUS_NULLABLE unsigned char *buf = NULL;
            int ok = 0;
            if (fseek(f, 0, SEEK_END) == 0) {
                sz = ftell(f);
                if (sz > 0 && sz <= 64L * 1024L * 1024L && fseek(f, 0, SEEK_SET) == 0) {
                    buf = (unsigned char *)cw_mem_alloc((size_t)sz);
                    if (buf != NULL) {
                        size_t got = fread(buf, 1, (size_t)sz, f);
                        if (got == (size_t)sz) {
                            int off = stbtt_GetFontOffsetForIndex(buf, 0);
                            if (off >= 0 && stbtt_InitFont(&g_rfi[face], buf, off)) ok = 1;
                        }
                    }
                }
            }
            fclose(f);
            if (ok) {
                g_rdata[face] = buf;
                g_rfi_state[face] = 1;
            } else {
                cw_mem_free(buf);
            }
        }
    }
    if (g_rfi_state[face] != 1) return 0;
    *out = &g_rfi[face];
    return 1;
}

static void atlas_reset(SDL_Renderer *ren) {
    for (int i = 0; i < g_natlas; i++) {
        if (g_atlas[i].tex != NULL) SDL_DestroyTexture(g_atlas[i].tex);
        g_atlas[i].tex = NULL;
    }
    g_natlas = 0;
    g_atlas_ren = ren;
}

static CPLUS_NULLABLE Atlas *atlas_get(SDL_Renderer *ren, int face, int size) {
    if (size < 6) size = 6;
    if (size > 96) size = 96;
    if (g_atlas_ren != ren) atlas_reset(ren);
    for (int i = 0; i < g_natlas; i++) {
        if (g_atlas[i].face == face && g_atlas[i].size == size) return &g_atlas[i];
    }
    if (g_natlas >= CW_MAX_ATLAS) return NULL;
    stbtt_fontinfo *fi = NULL;
    if (!render_font(face, &fi)) return NULL;
    Atlas *a = &g_atlas[g_natlas];
    memset(a, 0, sizeof(*a));
    a->face = face;
    a->size = size;
    float sc = stbtt_ScaleForPixelHeight(fi, (float)size);
    unsigned char *bm[CW_GLYPHS];
    for (int i = 0; i < CW_GLYPHS; i++) bm[i] = NULL;
    int x = 1;
    int y = 1;
    int row_h = 0;
    int total_w = CW_ATLAS_ROW_W;
    for (int i = 0; i < CW_GLYPHS; i++) {
        int cp = 32 + i;
        int adv = 0;
        int lsb = 0;
        stbtt_GetCodepointHMetrics(fi, cp, &adv, &lsb);
        a->gadv[i] = (float)adv * sc;
        int w = 0;
        int h = 0;
        int xo = 0;
        int yo = 0;
        unsigned char *bmp = stbtt_GetCodepointBitmap(fi, 0, sc, cp, &w, &h, &xo, &yo);
        if (bmp != NULL) {
            if (w > 0 && h > 0) {
                if (x + w + 1 > total_w) {
                    x = 1;
                    y += row_h + 1;
                    row_h = 0;
                }
                bm[i] = bmp;
                a->gx[i] = x;
                a->gy[i] = y;
                a->gw[i] = w;
                a->gh[i] = h;
                a->gxo[i] = xo;
                a->gyo[i] = yo;
                x += w + 1;
                if (h > row_h) row_h = h;
            } else {
                stbtt_FreeBitmap(bmp, (void *)0);
            }
        }
    }
    a->tex_w = total_w;
    a->tex_h = y + row_h + 2;
    if (a->tex_h < 4) a->tex_h = 4;
    unsigned char *pixels = (unsigned char *)cw_mem_alloc((size_t)a->tex_w * (size_t)a->tex_h * 4);
    if (pixels != NULL) memset(pixels, 0, (size_t)a->tex_w * (size_t)a->tex_h * 4);
    if (pixels != NULL) {
        for (int i = 0; i < CW_GLYPHS; i++) {
            if (bm[i] == NULL) continue;
            for (int r = 0; r < a->gh[i]; r++) {
                for (int c = 0; c < a->gw[i]; c++) {
                    int px = a->gx[i] + c;
                    int py = a->gy[i] + r;
                    unsigned char cov = bm[i][r * a->gw[i] + c];
                    size_t off = ((size_t)py * (size_t)a->tex_w + (size_t)px) * 4;
                    pixels[off + 0] = 255;
                    pixels[off + 1] = 255;
                    pixels[off + 2] = 255;
                    pixels[off + 3] = cov;
                }
            }
        }
        for (int i = 0; i < CW_GLYPHS; i++) {
            if (bm[i] != NULL) stbtt_FreeBitmap(bm[i], (void *)0);
        }
        a->tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, a->tex_w, a->tex_h);
        if (a->tex != NULL) {
            SDL_UpdateTexture(a->tex, NULL, pixels, a->tex_w * 4);
            SDL_SetTextureBlendMode(a->tex, SDL_BLENDMODE_BLEND);
        }
        cw_mem_free(pixels);
    } else {
        for (int i = 0; i < CW_GLYPHS; i++) {
            if (bm[i] != NULL) stbtt_FreeBitmap(bm[i], (void *)0);
        }
    }
    g_natlas++;
    return a;
}

static void draw_glyphs(SDL_Renderer *ren, int face, int size, float x, float baseline, CPLUS_NULLABLE const char *s, int n,
                        unsigned char r, unsigned char g, unsigned char b) {
    if (s == NULL || n <= 0) return;
    Atlas *a = atlas_get(ren, face, size);
    if (a == NULL || a->tex == NULL) {
        char tmp[256];
        int cp = n < 255 ? n : 255;
        memcpy(tmp, s, (size_t)cp);
        tmp[cp] = '\0';
        SDL_SetRenderDrawColor(ren, r, g, b, 255);
        SDL_RenderDebugText(ren, x, baseline - (float)size, tmp);
        return;
    }
    SDL_SetTextureColorMod(a->tex, r, g, b);
    SDL_SetTextureAlphaMod(a->tex, 255);
    float pen = x;
    for (int i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        int idx = (c >= 32 && c < 127) ? (int)c - 32 : '?' - 32;
        if (c >= 32 && c < 127) {
            if (a->gw[idx] > 0 && a->gh[idx] > 0) {
                SDL_FRect src;
                src.x = (float)a->gx[idx];
                src.y = (float)a->gy[idx];
                src.w = (float)a->gw[idx];
                src.h = (float)a->gh[idx];
                SDL_FRect dst;
                dst.x = pen + (float)a->gxo[idx];
                dst.y = baseline + (float)a->gyo[idx];
                dst.w = (float)a->gw[idx];
                dst.h = (float)a->gh[idx];
                SDL_RenderTexture(ren, a->tex, &src, &dst);
            }
        }
        pen += a->gadv[idx];
    }
}

/* ---------- primitives ---------- */

static void fill_rect(SDL_Renderer *ren, float x, float y, float w, float h, unsigned char r, unsigned char g, unsigned char b) {
    SDL_FRect rc;
    rc.x = x;
    rc.y = y;
    rc.w = w;
    rc.h = h;
    SDL_SetRenderDrawColor(ren, r, g, b, 255);
    SDL_RenderFillRect(ren, &rc);
}

static void fill_rect_a(SDL_Renderer *ren, float x, float y, float w, float h, unsigned char r, unsigned char g,
                        unsigned char b, unsigned char a) {
    SDL_FRect rc;
    rc.x = x;
    rc.y = y;
    rc.w = w;
    rc.h = h;
    SDL_SetRenderDrawColor(ren, r, g, b, a);
    SDL_RenderFillRect(ren, &rc);
}

static void outline_rect(SDL_Renderer *ren, float x, float y, float w, float h, float t, unsigned char r,
                         unsigned char g, unsigned char b) {
    fill_rect(ren, x, y, w, t, r, g, b);
    fill_rect(ren, x, y + h - t, w, t, r, g, b);
    fill_rect(ren, x, y, t, h, r, g, b);
    fill_rect(ren, x + w - t, y, t, h, r, g, b);
}

static void fill_circle(SDL_Renderer *ren, float cx, float cy, float rad, unsigned char r, unsigned char g,
                        unsigned char b) {
    if (rad < 0.5f) rad = 0.5f;
    int ir = (int)rad + 1;
    SDL_SetRenderDrawColor(ren, r, g, b, 255);
    for (int dy = -ir; dy <= ir; dy++) {
        float rem = rad * rad - (float)(dy * dy);
        if (rem < 0.0f) continue;
        float half = sqrtf(rem);
        SDL_FRect rc;
        rc.x = cx - half;
        rc.y = cy + (float)dy;
        rc.w = 2.0f * half;
        rc.h = 1.0f;
        SDL_RenderFillRect(ren, &rc);
    }
}

static void draw_ui_text(SDL_Renderer *ren, float x, float y_top, int size, const char *s, unsigned char r,
                         unsigned char g, unsigned char b) {
    float asc = cw_face_ascent(4, size);
    draw_glyphs(ren, 4, size, x, y_top + asc, s, (int)strlen(s), r, g, b);
}

/* ---------- image texture cache ---------- */

typedef struct {
    char path[512];
    SDL_Texture *tex;
    int w;
    int h;
    int loaded;
    int ok;
} ImgSlot;

static ImgSlot g_imgslot[8];
static SDL_Renderer *g_img_ren = NULL;

static void img_cache_clear(SDL_Renderer *ren) {
    for (int i = 0; i < 8; i++) {
        if (g_imgslot[i].tex != NULL && (ren == NULL || ren == g_img_ren)) SDL_DestroyTexture(g_imgslot[i].tex);
        g_imgslot[i].tex = NULL;
        g_imgslot[i].path[0] = '\0';
        g_imgslot[i].loaded = 0;
        g_imgslot[i].ok = 0;
    }
    g_img_ren = ren;
}

static CPLUS_NULLABLE SDL_Texture *img_get(SDL_Renderer *ren, CPLUS_NULLABLE const char *path, int *out_w, int *out_h) {
    if (g_img_ren != ren) img_cache_clear(ren);
    *out_w = 0;
    *out_h = 0;
    if (path == NULL || path[0] == '\0') return NULL;
    for (int i = 0; i < 8; i++) {
        if (g_imgslot[i].loaded && strcmp(g_imgslot[i].path, path) == 0) {
            *out_w = g_imgslot[i].w;
            *out_h = g_imgslot[i].h;
            return g_imgslot[i].ok ? g_imgslot[i].tex : NULL;
        }
    }
    int slot = -1;
    for (int i = 0; i < 8; i++) {
        if (!g_imgslot[i].loaded) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        if (g_imgslot[0].tex != NULL) SDL_DestroyTexture(g_imgslot[0].tex);
        slot = 0;
    }
    ImgSlot *s = &g_imgslot[slot];
    s->loaded = 1;
    s->ok = 0;
    s->tex = NULL;
    s->w = 0;
    s->h = 0;
    snprintf(s->path, sizeof(s->path), "%s", path);
    int iw = 0;
    int ih = 0;
    int comp = 0;
    unsigned char *pix = stbi_load(path, &iw, &ih, &comp, 4);
    if (pix == NULL || iw <= 0 || ih <= 0) {
        if (pix != NULL) stbi_image_free(pix);
        return NULL;
    }
    SDL_Texture *tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, iw, ih);
    if (tex != NULL) {
        SDL_UpdateTexture(tex, NULL, pix, iw * 4);
        SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
        s->tex = tex;
        s->w = iw;
        s->h = ih;
        s->ok = 1;
    }
    stbi_image_free(pix);
    *out_w = s->w;
    *out_h = s->h;
    return s->ok ? s->tex : NULL;
}

/* ---------- page drawing ---------- */

typedef struct {
    SDL_Renderer *ren;
    const CwDoc *doc;
    const CwLayout *L;
    int page;
    float ox;
    float oy;
    float z;
    int chrome;
} PageCtx;

static CPLUS_NULLABLE const CwText *page_text(const CwDoc *d, int block, int cell) {
    if (d == NULL || block < 0 || block >= d->nblocks) return NULL;
    const CwBlock *b = &d->blocks[block];
    if (cell < 0) {
        if (b->kind == CW_KIND_TABLE) return NULL;
        return &b->text;
    }
    if (b->kind != CW_KIND_TABLE) return NULL;
    if (cell >= b->rows * b->cols) return NULL;
    return &b->cells[cell];
}

static void render_page(PageCtx *pc) {
    SDL_Renderer *ren = pc->ren;
    const CwLayout *L = pc->L;
    float z = pc->z;
    float ox = pc->ox;
    float oy = pc->oy;
    float pw = (float)CW_PAGE_W * z;
    float ph = (float)CW_PAGE_H * z;
    /* drop shadow */
    fill_rect(ren, ox + 5.0f * z, oy + 6.0f * z, pw, ph, 176, 180, 186);
    fill_rect(ren, ox, oy, pw, ph, 255, 255, 255);
    /* header-row shading + cell fills */
    for (int i = 0; i < L->nrects; i++) {
        const CwRect *r = &L->rects[i];
        if (r->page != pc->page || r->kind != 2) continue;
        fill_rect(ren, ox + r->x * z, oy + r->y * z, r->w * z, r->h * z, r->r, r->g, r->b);
    }
    /* images */
    for (int i = 0; i < L->nimages; i++) {
        const CwImageBox *ib = &L->images[i];
        if (ib->page != pc->page) continue;
        float x = ox + ib->x * z;
        float y = oy + ib->y * z;
        float w = ib->w * z;
        float h = ib->h * z;
        int iw = 0;
        int ih = 0;
        SDL_Texture *tex = img_get(ren, ib->path[0] != '\0' ? ib->path : ib->src, &iw, &ih);
        if (tex != NULL) {
            SDL_FRect dst;
            dst.x = x;
            dst.y = y;
            dst.w = w;
            dst.h = h;
            SDL_RenderTexture(ren, tex, NULL, &dst);
        } else {
            fill_rect(ren, x, y, w, h, 238, 238, 240);
            outline_rect(ren, x, y, w, h, 1.0f, 170, 172, 178);
            if (z >= 0.45f) {
                char msg[600];
                snprintf(msg, sizeof(msg), "[image not found: %s]", ib->src != NULL ? ib->src : "");
                int sz = (int)(12.0f * z + 0.5f);
                if (sz < 6) sz = 6;
                draw_glyphs(ren, 4, sz, x + 8.0f, y + h * 0.5f, msg, (int)strlen(msg), 120, 120, 128);
            }
        }
    }
    /* table / grid rects and bullet dots */
    float t = 1.0f;
    if (z >= 1.0f) t = 1.0f;
    for (int i = 0; i < L->nrects; i++) {
        const CwRect *r = &L->rects[i];
        if (r->page != pc->page) continue;
        if (r->kind == 0) {
            if (r->outline) {
                outline_rect(ren, ox + r->x * z, oy + r->y * z, r->w * z, r->h * z, t, r->r, r->g, r->b);
            } else {
                fill_rect(ren, ox + r->x * z, oy + r->y * z, r->w * z > 1.0f ? r->w * z : 1.0f, r->h * z, r->r, r->g, r->b);
            }
        } else if (r->kind == 1) {
            fill_circle(ren, ox + (r->x + r->w * 0.5f) * z, oy + (r->y + r->h * 0.5f) * z, r->w * 0.5f * z, r->r, r->g,
                        r->b);
        }
    }
    /* text */
    for (int i = 0; i < L->nlines; i++) {
        const CwLine *ln = &L->lines[i];
        if (ln->page != pc->page) continue;
        for (int k = 0; k < ln->span_count; k++) {
            int si = ln->span_first + k;
            if (si < 0 || si >= L->nspans) continue;
            const CwSpan *sp = &L->spans[si];
            CPLUS_NULLABLE const char *txt = NULL;
            int len = 0;
            if (sp->text_off >= 0 && L->scratch != NULL) {
                txt = L->scratch + sp->text_off;
                len = sp->text_len;
            } else {
                const CwText *t2 = page_text(pc->doc, sp->block, sp->cell);
                if (t2 != NULL) {
                    txt = t2->text + sp->pos;
                    len = sp->len;
                }
            }
            if (txt == NULL || len <= 0) continue;
            int ssz = (int)((float)sp->size * z + 0.5f);
            if (ssz < 6) ssz = 6;
            float bx = ox + sp->x * z;
            float by = oy + sp->baseline * z * (float)ssz / (float)((float)sp->size * z > 0 ? 1.0f : 1.0f);
            by = oy + sp->baseline * z;
            draw_glyphs(ren, sp->face, ssz, bx, by, txt, len, 30, 33, 40);
            if (sp->style & CW_STYLE_UNDERLINE) {
                fill_rect(ren, bx, oy + (sp->baseline + 2.0f) * z, sp->w * z, z >= 1.0f ? 1.0f : 1.0f, 30, 33, 40);
            }
        }
    }
    /* page number footer */
    if (pc->chrome && z >= 0.4f) {
        char foot[64];
        int tot = L->page_count;
        snprintf(foot, sizeof(foot), "Page %d of %d", pc->page, tot);
        int sz = (int)(10.0f * z + 0.5f);
        if (sz < 6) sz = 6;
        float fw = cw_measure(foot, (int)strlen(foot), 4, sz);
        draw_glyphs(ren, 4, sz, ox + (pw - fw) * 0.5f, oy + ((float)CW_PAGE_H - 40.0f) * z, foot, (int)strlen(foot),
                    120, 122, 130);
    }
}

/* ---------- headless PNG export ---------- */

int cw_render_png(const CwDoc *d, int page, const char *out, float zoom, char *err, int errsz) {
    if (err != NULL && errsz > 0) err[0] = '\0';
    if (zoom <= 0.0f) zoom = 1.0f;
    if (zoom > 3.0f) zoom = 3.0f;
    CwLayout L;
    cw_layout_build(d, &L);
    int npages = L.page_count;
    if (page < 0 || page > npages) {
        if (err != NULL) snprintf(err, (size_t)errsz, "page %d out of range (1..%d)", page, npages);
        cw_layout_free(&L);
        return 0;
    }
    int grid = page == 0;
    float z = grid ? zoom : zoom;
    int w = 0;
    int h = 0;
    if (grid) {
        int cols = npages > 1 ? 2 : 1;
        int rows = (npages + cols - 1) / cols;
        int gap = 24;
        w = (int)((float)cols * (float)CW_PAGE_W * z + (float)(cols + 1) * (float)gap);
        h = (int)((float)rows * (float)CW_PAGE_H * z + (float)(rows + 1) * (float)gap);
    } else {
        w = (int)((float)CW_PAGE_W * z) + 2;
        h = (int)((float)CW_PAGE_H * z) + 2;
    }
    if (w < 8) w = 8;
    if (h < 8) h = 8;
    if (w > 8000 || h > 12000) {
        if (err != NULL) snprintf(err, (size_t)errsz, "render too large");
        cw_layout_free(&L);
        return 0;
    }
    SDL_Surface *surf = SDL_CreateSurface(w, h, SDL_PIXELFORMAT_RGBA32);
    if (surf == NULL) {
        if (err != NULL) snprintf(err, (size_t)errsz, "cannot create surface: %s", SDL_GetError());
        cw_layout_free(&L);
        return 0;
    }
    SDL_Renderer *ren = SDL_CreateSoftwareRenderer(surf);
    if (ren == NULL) {
        if (err != NULL) snprintf(err, (size_t)errsz, "cannot create renderer: %s", SDL_GetError());
        SDL_DestroySurface(surf);
        cw_layout_free(&L);
        return 0;
    }
    SDL_SetRenderDrawColor(ren, grid ? 214 : 255, grid ? 217 : 255, grid ? 222 : 255, 255);
    SDL_RenderClear(ren);
    PageCtx pc;
    pc.ren = ren;
    pc.doc = d;
    pc.L = &L;
    pc.z = z;
    pc.chrome = 1;
    if (grid) {
        int gap = 24;
        for (int i = 0; i < npages; i++) {
            pc.page = i + 1;
            pc.ox = (float)gap + (float)(i % 2) * ((float)CW_PAGE_W * z + (float)gap);
            pc.oy = (float)gap + (float)(i / 2) * ((float)CW_PAGE_H * z + (float)gap);
            render_page(&pc);
        }
    } else {
        pc.page = page;
        pc.ox = 1.0f;
        pc.oy = 1.0f;
        render_page(&pc);
    }
    SDL_RenderPresent(ren);
    int ok = 0;
    if (!SDL_LockSurface(surf)) {
        if (err != NULL) snprintf(err, (size_t)errsz, "cannot lock surface: %s", SDL_GetError());
    } else {
        ok = stbi_write_png(out, w, h, 4, surf->pixels, surf->pitch) != 0;
        if (!ok && err != NULL) snprintf(err, (size_t)errsz, "cannot write %s", out);
        SDL_UnlockSurface(surf);
    }
    img_cache_clear(ren);
    atlas_reset((SDL_Renderer *)0);
    SDL_DestroyRenderer(ren);
    SDL_DestroySurface(surf);
    cw_layout_free(&L);
    return ok;
}

/* ---------- interactive editor ---------- */

#define TOOLBAR_H 44
#define STATUS_H 26
#define FINDBAR_H 38
#define PROMPT_H 34

enum {
    AC_NONE = 0,
    AC_BOLD, AC_ITALIC, AC_UNDERLINE,
    AC_H1, AC_H2, AC_H3, AC_PARA,
    AC_BULLET, AC_NUMBERED,
    AC_ALIGN_L, AC_ALIGN_C, AC_ALIGN_R,
    AC_TABLE, AC_IMAGE,
    AC_UNDO, AC_REDO,
    AC_FIND,
    AC_EXPORT_MD, AC_EXPORT_HTML, AC_EXPORT_RTF, AC_SAVE,
    AC_PREVIEW
};

typedef struct {
    const char *label;
    int action;
    int sep;
} ToolBtn;

static const ToolBtn g_buttons[] = {
    {"B", AC_BOLD, 0}, {"I", AC_ITALIC, 0}, {"U", AC_UNDERLINE, 0}, {"", 0, 1},
    {"H1", AC_H1, 0}, {"H2", AC_H2, 0}, {"H3", AC_H3, 0}, {"P", AC_PARA, 0}, {"", 0, 1},
    {"List", AC_BULLET, 0}, {"1. List", AC_NUMBERED, 0}, {"", 0, 1},
    {"Left", AC_ALIGN_L, 0}, {"Center", AC_ALIGN_C, 0}, {"Right", AC_ALIGN_R, 0}, {"", 0, 1},
    {"Table", AC_TABLE, 0}, {"Image", AC_IMAGE, 0}, {"", 0, 1},
    {"Undo", AC_UNDO, 0}, {"Redo", AC_REDO, 0}, {"", 0, 1},
    {"Find", AC_FIND, 0}, {"", 0, 1},
    {"MD", AC_EXPORT_MD, 0}, {"HTML", AC_EXPORT_HTML, 0}, {"RTF", AC_EXPORT_RTF, 0}, {"Save", AC_SAVE, 0},
    {"", 0, 1}, {"Preview", AC_PREVIEW, 0},
};
#define N_BUTTONS ((int)(sizeof(g_buttons) / sizeof(g_buttons[0])))

typedef struct {
    SDL_Window *win;
    SDL_Renderer *ren;
    int w;
    int h;
    CwDoc *doc;
    CwLayout lay;
    int lay_dirty;
    CwPos caret;
    CwPos anchor;
    int has_sel;
    unsigned char cur_style;
    int view_page;
    int scroll_y;
    int preview;
    int find_open;
    int replace_mode;
    char find_q[128];
    char find_repl[96];
    int find_field;
    int prompt_open;
    char prompt[512];
    int prompt_kind; /* 1 = image path */
    CwMatch matches[256];
    int nmatches;
    int match_from;
    int matches_valid;
    int dragging;
    float mouse_x;
    float mouse_y;
    int btn_x[N_BUTTONS];
    int btn_w[N_BUTTONS];
    float find_next_x;
    float find_rep_x;
    float find_all_x;
    float find_close_x;
    float find_rep_one_x;
    char status[300];
    int status_frames;
    const char *shot_path;
    int frames;
    int quit_after_shot;
} Editor;

static void ed_status(Editor *e, const char *msg) {
    snprintf(e->status, sizeof(e->status), "%s", msg);
    e->status_frames = 240;
}

static void ed_msg(Editor *e, const char *fmt, const char *a, CPLUS_NULLABLE const char *b) {
    char tmp[260];
    if (b != NULL) snprintf(tmp, sizeof(tmp), fmt, a, b);
    else snprintf(tmp, sizeof(tmp), fmt, a);
    ed_status(e, tmp);
}

static void ed_touch(Editor *e) {
    e->lay_dirty = 1;
    e->matches_valid = 0;
    if (e->doc != NULL) e->doc->dirty = 1;
}

static const char *ed_title(const Editor *e) {
    const char *p = e->doc->path;
    if (p == NULL || p[0] == '\0') return "untitled.cwd";
    const char *slash = strrchr(p, '/');
    return slash != NULL ? slash + 1 : p;
}

static void ed_relayout(Editor *e) {
    if (!e->lay_dirty) return;
    cw_layout_free(&e->lay);
    cw_layout_build(e->doc, &e->lay);
    e->lay_dirty = 0;
}

static CwPos ed_sel_start(const Editor *e) {
    return cw_pos_compare(e->anchor, e->caret) <= 0 ? e->anchor : e->caret;
}

static CwPos ed_sel_end(const Editor *e) {
    return cw_pos_compare(e->anchor, e->caret) <= 0 ? e->caret : e->anchor;
}

static int ed_has_range(const Editor *e) {
    return e->has_sel && cw_pos_compare(e->anchor, e->caret) != 0;
}

static void ed_clamp_caret(const Editor *e, CwPos *p) {
    CwDoc *d = e->doc;
    if (p->block < 0) p->block = 0;
    if (p->block >= d->nblocks) p->block = d->nblocks > 0 ? d->nblocks - 1 : 0;
    if (p->block < 0) {
        p->cell = -1;
        p->pos = 0;
        return;
    }
    CwBlock *b = &d->blocks[p->block];
    if (b->kind == CW_KIND_TABLE) {
        int n = b->rows * b->cols;
        if (n <= 0) {
            p->cell = -1;
            p->pos = 0;
            return;
        }
        if (p->cell < 0) p->cell = 0;
        if (p->cell >= n) p->cell = n - 1;
        if (p->pos < 0) p->pos = 0;
        if (p->pos > b->cells[p->cell].len) p->pos = b->cells[p->cell].len;
    } else {
        p->cell = -1;
        if (p->pos < 0) p->pos = 0;
        if (p->pos > b->text.len) p->pos = b->text.len;
    }
}

static void ed_set_caret(Editor *e, CwPos p, int extend) {
    ed_clamp_caret(e, &p);
    if (extend) {
        if (!e->has_sel) {
            e->anchor = e->caret;
            e->has_sel = 1;
        }
        e->caret = p;
    } else {
        e->caret = p;
        e->anchor = p;
        e->has_sel = 0;
    }
    /* adopt the style at the caret for typing */
    CwText *t = cw_doc_text(e->doc, e->caret.block, e->caret.cell);
    if (t != NULL && e->caret.pos < t->len) e->cur_style = t->style[e->caret.pos];
    else if (t != NULL && e->caret.pos > 0 && e->caret.pos <= t->len) e->cur_style = t->style[e->caret.pos - 1];
}

static void ed_ensure_visible(Editor *e) {
    int page = 1;
    float x = 0.0f;
    float y = 0.0f;
    float h = 24.0f;
    cw_layout_caret(&e->lay, e->caret, &page, &x, &y, &h);
    if (page != e->view_page) {
        e->view_page = page;
        e->scroll_y = 0;
    }
    int top = TOOLBAR_H + (e->find_open ? FINDBAR_H : 0) + (e->prompt_open ? PROMPT_H : 0);
    int avail_h = e->h - top - STATUS_H - 20;
    if (avail_h < 100) avail_h = 100;
    float sy = y - (float)e->scroll_y;
    if (sy < 10.0f) e->scroll_y = (int)(y - 10.0f);
    if (sy + h > (float)avail_h - 10.0f) e->scroll_y = (int)(y + h - (float)avail_h + 20.0f);
    if (e->scroll_y < 0) e->scroll_y = 0;
    if (e->scroll_y > 4000) e->scroll_y = 4000;
}

/* Moves the caret to the next/previous line using the laid-out geometry. */
static void ed_move_vertical(Editor *e, int dir, int extend) {
    ed_relayout(e);
    if (!extend && ed_has_range(e)) {
        CwPos p = dir < 0 ? ed_sel_start(e) : ed_sel_end(e);
        ed_set_caret(e, p, 0);
        ed_ensure_visible(e);
        return;
    }
    int page = 1;
    float cx = 0.0f;
    float cy = 0.0f;
    float ch = 24.0f;
    cw_layout_caret(&e->lay, e->caret, &page, &cx, &cy, &ch);
    int li = cw_layout_line_at(&e->lay, e->caret.block, e->caret.cell, e->caret.pos);
    if (li >= 0) {
        int target = li + dir;
        int guard = 0;
        while (target >= 0 && target < e->lay.nlines && guard < 8) {
            const CwLine *tl = &e->lay.lines[target];
            float hit_x = cx;
            if (hit_x < tl->content_x) hit_x = tl->content_x;
            CwPos np;
            int hl = -1;
            if (cw_layout_hit(&e->lay, tl->page, hit_x, tl->y + tl->h * 0.5f, &np, &hl)) {
                if (hl == target) {
                    ed_set_caret(e, np, extend);
                    ed_ensure_visible(e);
                    return;
                }
            }
            target += dir;
            guard++;
        }
        /* move to start or end of document */
        if (dir < 0) {
            CwPos np;
            np.block = 0;
            np.cell = -1;
            np.pos = 0;
            if (e->doc->blocks[0].kind == CW_KIND_TABLE && e->doc->blocks[0].rows * e->doc->blocks[0].cols > 0) {
                np.cell = 0;
            }
            ed_set_caret(e, np, extend);
        } else {
            CwPos np;
            np.block = e->doc->nblocks - 1;
            np.cell = -1;
            CwText *t = cw_doc_text(e->doc, np.block, -1);
            if (t == NULL) {
                if (e->doc->blocks[np.block].kind == CW_KIND_TABLE && e->doc->blocks[np.block].rows * e->doc->blocks[np.block].cols > 0) {
                    np.cell = e->doc->blocks[np.block].rows * e->doc->blocks[np.block].cols - 1;
                    t = cw_doc_text(e->doc, np.block, np.cell);
                    np.pos = t != NULL ? t->len : 0;
                } else {
                    np.pos = 0;
                }
            } else {
                np.pos = t->len;
            }
            ed_set_caret(e, np, extend);
        }
    }
    ed_ensure_visible(e);
}

static void ed_move_horizontal(Editor *e, int dir, int extend) {
    ed_relayout(e);
    if (!extend && ed_has_range(e)) {
        CwPos p = dir < 0 ? ed_sel_start(e) : ed_sel_end(e);
        ed_set_caret(e, p, 0);
        ed_ensure_visible(e);
        return;
    }
    CwDoc *d = e->doc;
    CwPos p = e->caret;
    CwText *t = cw_doc_text(d, p.block, p.cell);
    if (t == NULL) {
        /* image block: step to neighbour */
        if (dir < 0 && p.block > 0) {
            CwPos np;
            np.block = p.block - 1;
            np.cell = -1;
            CwText *pt = cw_doc_text(d, np.block, -1);
            if (pt == NULL && d->blocks[np.block].kind == CW_KIND_TABLE && d->blocks[np.block].rows * d->blocks[np.block].cols > 0) {
                np.cell = d->blocks[np.block].rows * d->blocks[np.block].cols - 1;
                pt = cw_doc_text(d, np.block, np.cell);
                np.pos = pt != NULL ? pt->len : 0;
            } else {
                np.pos = pt != NULL ? pt->len : 0;
            }
            ed_set_caret(e, np, extend);
        } else if (dir > 0 && p.block + 1 < d->nblocks) {
            CwPos np;
            np.block = p.block + 1;
            np.cell = -1;
            np.pos = 0;
            ed_set_caret(e, np, extend);
        }
        ed_ensure_visible(e);
        return;
    }
    if (dir < 0) {
        if (p.pos > 0) {
            p.pos--;
            ed_set_caret(e, p, extend);
        } else if (p.block > 0) {
            CwPos np;
            np.block = p.block - 1;
            np.cell = -1;
            CwText *pt = cw_doc_text(d, np.block, -1);
            if (pt == NULL && d->blocks[np.block].kind == CW_KIND_TABLE && d->blocks[np.block].rows * d->blocks[np.block].cols > 0) {
                np.cell = d->blocks[np.block].rows * d->blocks[np.block].cols - 1;
                pt = cw_doc_text(d, np.block, np.cell);
                np.pos = pt != NULL ? pt->len : 0;
            } else {
                np.pos = pt != NULL ? pt->len : 0;
            }
            ed_set_caret(e, np, extend);
        }
    } else {
        if (p.pos < t->len) {
            p.pos++;
            ed_set_caret(e, p, extend);
        } else if (p.cell >= 0 && p.cell + 1 < d->blocks[p.block].rows * d->blocks[p.block].cols) {
            p.cell++;
            p.pos = 0;
            ed_set_caret(e, p, extend);
        } else if (p.block + 1 < d->nblocks) {
            CwPos np;
            np.block = p.block + 1;
            np.cell = -1;
            np.pos = 0;
            ed_set_caret(e, np, extend);
        }
    }
    ed_ensure_visible(e);
}

static void ed_enter(Editor *e) {
    if (ed_has_range(e)) {
        cw_doc_snapshot(e->doc);
        CwPos a = ed_sel_start(e);
        cw_doc_delete_selection(e->doc, e->anchor, e->caret);
        ed_set_caret(e, a, 0);
        ed_touch(e);
        return;
    }
    CwDoc *d = e->doc;
    CwBlock *b = &d->blocks[e->caret.block];
    if (e->caret.cell < 0 && (b->kind == CW_KIND_BULLET || b->kind == CW_KIND_NUMBERED) && b->text.len == 0) {
        cw_doc_snapshot(d);
        cw_doc_set_kind(d, e->caret.block, CW_KIND_PARA, 0);
        ed_touch(e);
        return;
    }
    if (e->caret.cell < 0 && b->kind == CW_KIND_HEADING && b->text.len == 0) {
        cw_doc_snapshot(d);
        cw_doc_set_kind(d, e->caret.block, CW_KIND_PARA, 0);
        ed_touch(e);
        return;
    }
    cw_doc_snapshot(d);
    int nb = cw_doc_enter(d, e->caret.block, e->caret.cell, e->caret.pos);
    if (nb >= 0) {
        CwPos np;
        if (e->caret.cell >= 0) {
            np.block = e->caret.block;
            np.cell = e->caret.cell;
            np.pos = d->blocks[e->caret.block].cells[e->caret.cell].len;
        } else {
            np.block = nb;
            np.cell = -1;
            np.pos = 0;
        }
        ed_set_caret(e, np, 0);
    }
    ed_touch(e);
}

static void ed_backspace(Editor *e) {
    CwDoc *d = e->doc;
    if (ed_has_range(e)) {
        cw_doc_snapshot(d);
        CwPos a = ed_sel_start(e);
        cw_doc_delete_selection(d, e->anchor, e->caret);
        ed_set_caret(e, a, 0);
        ed_touch(e);
        return;
    }
    CwPos p = e->caret;
    CwText *t = cw_doc_text(d, p.block, p.cell);
    if (t == NULL) {
        /* caret on an image block: remove it */
        if (p.block >= 0 && p.block < d->nblocks && d->blocks[p.block].kind == CW_KIND_IMAGE) {
            cw_doc_snapshot(d);
            cw_block_free(&d->blocks[p.block]);
            if (p.block + 1 < d->nblocks) {
                memmove(&d->blocks[p.block], &d->blocks[p.block + 1], (size_t)(d->nblocks - p.block - 1) * sizeof(CwBlock));
            }
            d->nblocks--;
            if (d->nblocks == 0) cw_block_new(d, -1, CW_KIND_PARA);
            CwPos np;
            np.block = p.block < d->nblocks ? p.block : d->nblocks - 1;
            np.cell = -1;
            np.pos = 0;
            ed_set_caret(e, np, 0);
            ed_touch(e);
        }
        return;
    }
    if (p.pos > 0) {
        cw_doc_snapshot(d);
        cw_doc_delete_range(d, p.block, p.cell, p.pos - 1, p.pos);
        p.pos--;
        ed_set_caret(e, p, 0);
        ed_touch(e);
    } else if (p.cell > 0) {
        cw_doc_snapshot(d);
        CwText *pt = cw_doc_text(d, p.block, p.cell - 1);
        int plen = pt != NULL ? pt->len : 0;
        /* only merge when the previous cell is empty; otherwise jump into it */
        if (plen == 0) {
            CwPos np = p;
            np.cell = p.cell - 1;
            np.pos = 0;
            ed_set_caret(e, np, 0);
            ed_touch(e);
            e->matches_valid = 0;
        } else {
            CwPos np = p;
            np.cell = p.cell - 1;
            np.pos = plen;
            ed_set_caret(e, np, 0);
            ed_touch(e);
        }
    } else if (p.cell < 0 && p.block > 0) {
        cw_doc_snapshot(d);
        CwBlock *prev = &d->blocks[p.block - 1];
        int merged = cw_doc_backspace_block(d, p.block);
        CwPos np;
        np.block = merged;
        np.cell = -1;
        CwText *pt = cw_doc_text(d, merged, -1);
        if (pt == NULL && d->blocks[merged].kind == CW_KIND_TABLE) {
            int n = d->blocks[merged].rows * d->blocks[merged].cols;
            np.cell = n > 0 ? n - 1 : -1;
            CwText *ct = cw_doc_text(d, merged, np.cell);
            np.pos = ct != NULL ? ct->len : 0;
        } else {
            np.pos = pt != NULL ? pt->len : 0;
        }
        (void)prev;
        ed_set_caret(e, np, 0);
        ed_touch(e);
    }
    ed_ensure_visible(e);
}

static void ed_delete(Editor *e) {
    CwDoc *d = e->doc;
    if (ed_has_range(e)) {
        cw_doc_snapshot(d);
        CwPos a = ed_sel_start(e);
        cw_doc_delete_selection(d, e->anchor, e->caret);
        ed_set_caret(e, a, 0);
        ed_touch(e);
        return;
    }
    CwPos p = e->caret;
    CwText *t = cw_doc_text(d, p.block, p.cell);
    if (t == NULL) return;
    if (p.pos < t->len) {
        cw_doc_snapshot(d);
        cw_doc_delete_range(d, p.block, p.cell, p.pos, p.pos + 1);
        ed_touch(e);
    } else if (p.block + 1 < d->nblocks) {
        cw_doc_snapshot(d);
        if (p.cell >= 0) {
            CwBlock *tb = &d->blocks[p.block];
            if (p.cell + 1 < tb->rows * tb->cols) {
                CwPos np = p;
                np.cell++;
                np.pos = 0;
                ed_set_caret(e, np, 0);
                ed_touch(e);
            }
        } else {
            int merged = cw_doc_backspace_block(d, p.block + 1);
            (void)merged;
            ed_touch(e);
        }
    }
}

static void ed_insert_text(Editor *e, const char *s, int n) {
    if (n <= 0) return;
    CwDoc *d = e->doc;
    if (e->caret.block >= 0 && e->caret.block < d->nblocks && d->blocks[e->caret.block].kind == CW_KIND_IMAGE) {
        cw_doc_snapshot(d);
        cw_doc_enter(d, e->caret.block, -1, 0);
        CwPos np;
        np.block = e->caret.block + 1;
        np.cell = -1;
        np.pos = 0;
        e->caret = np;
        e->anchor = np;
        e->has_sel = 0;
        ed_touch(e);
    }
    cw_doc_snapshot(d);
    if (e->has_sel && cw_pos_compare(e->anchor, e->caret) != 0) {
        CwPos a = ed_sel_start(e);
        cw_doc_delete_selection(d, e->anchor, e->caret);
        e->caret = a;
        e->anchor = a;
        e->has_sel = 0;
    }
    CwPos p = e->caret;
    ed_clamp_caret(e, &p);
    if (cw_doc_insert(d, p.block, p.cell, p.pos, s, n, e->cur_style)) {
        p.pos += n;
        e->caret = p;
        e->anchor = p;
        e->has_sel = 0;
    }
    ed_touch(e);
    ed_ensure_visible(e);
}

static void apply_style_flag(Editor *e, int flag) {
    CwDoc *d = e->doc;
    if (ed_has_range(e)) {
        CwPos a = ed_sel_start(e);
        CwPos b = ed_sel_end(e);
        cw_doc_snapshot(d);
        if (a.block == b.block && a.cell == b.cell) {
            cw_doc_toggle_style(d, a.block, a.cell, a.pos, b.pos, flag);
        } else {
            for (int blk = a.block; blk <= b.block && blk < d->nblocks; blk++) {
                CwBlock *bk = &d->blocks[blk];
                int ncells = bk->kind == CW_KIND_TABLE ? bk->rows * bk->cols : 1;
                for (int c = 0; c < ncells; c++) {
                    int ci = bk->kind == CW_KIND_TABLE ? c : -1;
                    CwText *t = cw_doc_text(d, blk, ci);
                    if (t == NULL) continue;
                    int s = (blk == a.block && ci == a.cell) ? a.pos : 0;
                    int en = (blk == b.block && ci == b.cell) ? b.pos : t->len;
                    if (s < en) cw_doc_toggle_style(d, blk, ci, s, en, flag);
                }
            }
        }
        ed_touch(e);
    } else {
        e->cur_style ^= (unsigned char)(flag & 0xFF);
        char msg[96];
        snprintf(msg, sizeof(msg), "Typing style: %s%s%s", (e->cur_style & 1) ? "bold " : "", (e->cur_style & 2) ? "italic " : "",
                 (e->cur_style & 4) ? "underline" : "");
        ed_status(e, msg);
    }
}

static void apply_block_kind(Editor *e, int kind, int level) {
    CwDoc *d = e->doc;
    if (e->doc->nblocks == 0) return;
    int b0 = e->caret.block;
    int b1 = e->caret.block;
    if (ed_has_range(e)) {
        b0 = ed_sel_start(e).block;
        b1 = ed_sel_end(e).block;
    }
    cw_doc_snapshot(d);
    for (int blk = b0; blk <= b1 && blk < d->nblocks; blk++) {
        CwBlock *bk = &d->blocks[blk];
        if (bk->kind == CW_KIND_TABLE || bk->kind == CW_KIND_IMAGE) continue;
        if (kind == CW_KIND_HEADING && bk->kind == CW_KIND_HEADING && bk->level == level) {
            cw_doc_set_kind(d, blk, CW_KIND_PARA, 0);
        } else if (kind >= 0) {
            cw_doc_set_kind(d, blk, kind, level);
        }
    }
    ed_touch(e);
    ed_ensure_visible(e);
}

static void apply_align(Editor *e, int align) {
    CwDoc *d = e->doc;
    int b0 = e->caret.block;
    int b1 = e->caret.block;
    if (ed_has_range(e)) {
        b0 = ed_sel_start(e).block;
        b1 = ed_sel_end(e).block;
    }
    cw_doc_snapshot(d);
    for (int blk = b0; blk <= b1 && blk < d->nblocks; blk++) cw_doc_set_align(d, blk, align);
    ed_touch(e);
}

static void export_doc(Editor *e, const char *fmt) {
    char path[1100];
    const char *ext = fmt;
    if (strcmp(fmt, "md") == 0) ext = "md";
    if (strcmp(fmt, "html") == 0) ext = "html";
    if (strcmp(fmt, "rtf") == 0) ext = "rtf";
    const char *src = e->doc->path;
    if (src == NULL || src[0] == '\0') {
        snprintf(path, sizeof(path), "untitled.%s", ext);
    } else {
        const char *slash = strrchr(src, '/');
        const char *base = slash != NULL ? slash + 1 : src;
        const char *dot = strrchr(base, '.');
        size_t blen = dot != NULL ? (size_t)(dot - src) : strlen(src);
        if (blen >= sizeof(path) - 16) blen = sizeof(path) - 16;
        memcpy(path, src, blen);
        path[blen] = '\0';
        snprintf(path + blen, sizeof(path) - blen, ".%s", ext);
    }
    char err[128];
    err[0] = '\0';
    if (cw_doc_save_file(e->doc, path, fmt, err, (int)sizeof(err))) {
        ed_msg(e, "Exported %s -> %s", ext, path);
    } else {
        ed_msg(e, "Export failed: %s", err, NULL);
    }
}

static void save_doc(Editor *e) {
    char path[1100];
    const char *src = e->doc->path;
    if (src == NULL || src[0] == '\0') {
        snprintf(path, sizeof(path), "untitled.cwd");
    } else {
        const char *slash = strrchr(src, '/');
        const char *base = slash != NULL ? slash + 1 : src;
        const char *dot = strrchr(base, '.');
        size_t blen = dot != NULL ? (size_t)(dot - src) : strlen(src);
        if (blen > sizeof(path) - 8) blen = sizeof(path) - 8;
        memcpy(path, src, blen);
        path[blen] = '\0';
        strcat(path, ".cwd");
        /* if the source already is .cwd keep the exact name */
        size_t sl = strlen(src);
        if (sl > 4 && strcmp(src + sl - 4, ".cwd") == 0) snprintf(path, sizeof(path), "%s", src);
    }
    char err[128];
    err[0] = '\0';
    if (cw_doc_save_file(e->doc, path, "cwd", err, (int)sizeof(err))) {
        snprintf(e->doc->path, sizeof(e->doc->path), "%s", path);
        e->doc->dirty = 0;
        ed_msg(e, "Saved %s", path, NULL);
    } else {
        ed_msg(e, "Save failed: %s", err, NULL);
    }
}

static void run_action(Editor *e, int action) {
    CwDoc *d = e->doc;
    switch (action) {
        case AC_BOLD: apply_style_flag(e, CW_STYLE_BOLD); break;
        case AC_ITALIC: apply_style_flag(e, CW_STYLE_ITALIC); break;
        case AC_UNDERLINE: apply_style_flag(e, CW_STYLE_UNDERLINE); break;
        case AC_H1: apply_block_kind(e, CW_KIND_HEADING, 1); break;
        case AC_H2: apply_block_kind(e, CW_KIND_HEADING, 2); break;
        case AC_H3: apply_block_kind(e, CW_KIND_HEADING, 3); break;
        case AC_PARA: apply_block_kind(e, CW_KIND_PARA, 0); break;
        case AC_BULLET: apply_block_kind(e, CW_KIND_BULLET, 0); break;
        case AC_NUMBERED: apply_block_kind(e, CW_KIND_NUMBERED, 0); break;
        case AC_ALIGN_L: apply_align(e, CW_ALIGN_LEFT); break;
        case AC_ALIGN_C: apply_align(e, CW_ALIGN_CENTER); break;
        case AC_ALIGN_R: apply_align(e, CW_ALIGN_RIGHT); break;
        case AC_TABLE: {
            cw_doc_snapshot(d);
            int nb = cw_doc_insert_table(d, e->caret.block, 2, 2);
            if (nb >= 0) {
                CwPos np;
                np.block = nb;
                np.cell = 0;
                np.pos = 0;
                ed_set_caret(e, np, 0);
            }
            ed_touch(e);
            ed_status(e, "Inserted 2x2 table (click a cell to edit)");
            break;
        }
        case AC_IMAGE: {
            e->prompt_open = 1;
            e->prompt_kind = 1;
            e->prompt[0] = '\0';
            ed_status(e, "Type an image path and press Enter");
            break;
        }
        case AC_UNDO:
            if (cw_doc_undo(d)) {
                ed_clamp_caret(e, &e->caret);
                e->anchor = e->caret;
                e->has_sel = 0;
                ed_touch(e);
                e->doc->dirty = 1;
                ed_status(e, "Undo");
            } else {
                ed_status(e, "Nothing to undo");
            }
            break;
        case AC_REDO:
            if (cw_doc_redo(d)) {
                ed_clamp_caret(e, &e->caret);
                e->anchor = e->caret;
                e->has_sel = 0;
                ed_touch(e);
                e->doc->dirty = 1;
                ed_status(e, "Redo");
            } else {
                ed_status(e, "Nothing to redo");
            }
            break;
        case AC_FIND:
            e->find_open = 1;
            e->find_field = 0;
            e->matches_valid = 0;
            ed_status(e, "Find: type a query, Enter = next, Tab = replace field");
            break;
        case AC_EXPORT_MD: export_doc(e, "md"); break;
        case AC_EXPORT_HTML: export_doc(e, "html"); break;
        case AC_EXPORT_RTF: export_doc(e, "rtf"); break;
        case AC_SAVE: save_doc(e); break;
        case AC_PREVIEW:
            e->preview = !e->preview;
            e->scroll_y = 0;
            ed_status(e, e->preview ? "Print preview (Esc to exit)" : "Page view");
            break;
        default: break;
    }
}

static void ed_find_refresh(Editor *e) {
    e->nmatches = 0;
    e->matches_valid = 1;
    e->match_from = 0;
    if (e->find_q[0] == '\0') return;
    e->nmatches = cw_doc_find(e->doc, e->find_q, 0, -1, 0, e->matches, 256);
}

static void ed_find_next(Editor *e) {
    if (e->find_q[0] == '\0') return;
    if (!e->matches_valid) ed_find_refresh(e);
    if (e->nmatches <= 0) {
        ed_status(e, "No matches");
        return;
    }
    /* pick the first match at/after the caret, wrapping */
    int pick = 0;
    for (int i = 0; i < e->nmatches; i++) {
        CwPos mp;
        mp.block = e->matches[i].block;
        mp.cell = e->matches[i].cell;
        mp.pos = e->matches[i].pos;
        if (cw_pos_compare(mp, e->caret) >= 0) {
            pick = i;
            break;
        }
    }
    CwMatch *m = &e->matches[pick];
    CwPos a;
    a.block = m->block;
    a.cell = m->cell;
    a.pos = m->pos;
    CwPos b = a;
    b.pos = m->pos + m->len;
    e->anchor = a;
    e->caret = b;
    e->has_sel = 1;
    ed_ensure_visible(e);
    char msg[128];
    snprintf(msg, sizeof(msg), "Match %d of %d", pick + 1, e->nmatches);
    ed_status(e, msg);
}

static void ed_find_replace_one(Editor *e) {
    if (e->find_q[0] == '\0') return;
    if (!ed_has_range(e) || cw_pos_compare(e->anchor, e->caret) == 0) {
        ed_find_next(e);
        return;
    }
    CwPos a = ed_sel_start(e);
    CwPos b = ed_sel_end(e);
    cw_doc_snapshot(e->doc);
    CwPos del_a = a;
    cw_doc_delete_selection(e->doc, a, b);
    cw_doc_insert(e->doc, del_a.block, del_a.cell, del_a.pos, e->find_repl, (int)strlen(e->find_repl), 0);
    CwPos np = del_a;
    np.pos += (int)strlen(e->find_repl);
    ed_set_caret(e, np, 0);
    ed_touch(e);
    ed_status(e, "Replaced 1 match");
    ed_find_next(e);
}

static void ed_find_replace_all(Editor *e) {
    if (e->find_q[0] == '\0') return;
    cw_doc_snapshot(e->doc);
    int count = 0;
    cw_doc_replace_all(e->doc, e->find_q, e->find_repl, &count);
    ed_touch(e);
    char msg[128];
    snprintf(msg, sizeof(msg), "Replaced %d match%s", count, count == 1 ? "" : "es");
    ed_status(e, msg);
}

/* ---------- layout of the chrome ---------- */

static int measure_button(const char *label) {
    float w = cw_measure(label, (int)strlen(label), 4, 13);
    int bw = (int)w + 18;
    if (bw < 30) bw = 30;
    return bw;
}

static void editor_layout_buttons(Editor *e) {
    int x = 10;
    for (int i = 0; i < N_BUTTONS; i++) {
        if (g_buttons[i].sep) {
            e->btn_x[i] = x + 4;
            e->btn_w[i] = 1;
            x += 12;
        } else {
            int bw = measure_button(g_buttons[i].label);
            e->btn_x[i] = x;
            e->btn_w[i] = bw;
            x += bw + 4;
        }
    }
}

static int find_bar_y(const Editor *e) {
    return TOOLBAR_H;
}

static int prompt_bar_y(const Editor *e) {
    return TOOLBAR_H + (e->find_open ? FINDBAR_H : 0);
}

static int content_top(const Editor *e) {
    return TOOLBAR_H + (e->find_open ? FINDBAR_H : 0) + (e->prompt_open ? PROMPT_H : 0) + 6;
}

static void draw_toolbar(Editor *e) {
    SDL_Renderer *ren = e->ren;
    fill_rect(ren, 0.0f, 0.0f, (float)e->w, (float)TOOLBAR_H, 36, 42, 56);
    fill_rect(ren, 0.0f, (float)TOOLBAR_H - 1.0f, (float)e->w, 1.0f, 60, 68, 86);
    for (int i = 0; i < N_BUTTONS; i++) {
        if (g_buttons[i].sep) {
            fill_rect(ren, (float)(e->btn_x[i]), 10.0f, 1.0f, 24.0f, 74, 82, 102);
            continue;
        }
        float bx = (float)e->btn_x[i];
        float bw = (float)e->btn_w[i];
        int hot = (e->mouse_y >= 6.0f && e->mouse_y <= (float)TOOLBAR_H - 6.0f && e->mouse_x >= bx &&
                   e->mouse_x <= bx + bw);
        int active = 0;
        if (g_buttons[i].action == AC_PREVIEW && e->preview) active = 1;
        if (g_buttons[i].action == AC_FIND && e->find_open) active = 1;
        unsigned char br = 52;
        unsigned char bg = 61;
        unsigned char bb = 80;
        if (hot) {
            br = 66;
            bg = 76;
            bb = 98;
        }
        if (active) {
            br = 70;
            bg = 110;
            bb = 180;
        }
        fill_rect(ren, bx, 6.0f, bw, (float)TOOLBAR_H - 12.0f, br, bg, bb);
        draw_ui_text(ren, bx + 9.0f, 13.0f, 13, g_buttons[i].label, 236, 239, 245);
    }
}

static void draw_findbar(Editor *e) {
    SDL_Renderer *ren = e->ren;
    float y = (float)find_bar_y(e);
    fill_rect(ren, 0.0f, y, (float)e->w, (float)FINDBAR_H, 30, 35, 48);
    fill_rect(ren, 0.0f, y + (float)FINDBAR_H - 1.0f, (float)e->w, 1.0f, 60, 68, 86);
    /* query field */
    int qx = 10;
    int qw = 300;
    int fh = 26;
    int fy = (int)y + 6;
    if (e->find_field == 0) fill_rect(ren, (float)qx, (float)fy, (float)qw, (float)fh, 240, 244, 252);
    else fill_rect(ren, (float)qx, (float)fy, (float)qw, (float)fh, 218, 224, 236);
    if (e->find_field == 0) outline_rect(ren, (float)qx, (float)fy, (float)qw, (float)fh, 1.0f, 90, 140, 220);
    else outline_rect(ren, (float)qx, (float)fy, (float)qw, (float)fh, 1.0f, 120, 128, 144);
    char qshow[180];
    snprintf(qshow, sizeof(qshow), "%s%s", e->find_q[0] == '\0' ? "Find..." : "", e->find_q);
    if (e->find_q[0] == '\0') draw_ui_text(ren, (float)qx + 8.0f, y + 10.0f, 13, qshow, 132, 138, 150);
    else draw_ui_text(ren, (float)qx + 8.0f, y + 10.0f, 13, qshow, 30, 34, 44);
    /* replace field */
    int rx = qx + qw + 58;
    int rw = 220;
    if (e->find_field == 1) fill_rect(ren, (float)rx, (float)fy, (float)rw, (float)fh, 240, 244, 252);
    else fill_rect(ren, (float)rx, (float)fy, (float)rw, (float)fh, 218, 224, 236);
    if (e->find_field == 1) outline_rect(ren, (float)rx, (float)fy, (float)rw, (float)fh, 1.0f, 90, 140, 220);
    else outline_rect(ren, (float)rx, (float)fy, (float)rw, (float)fh, 1.0f, 120, 128, 144);
    char rshow[140];
    snprintf(rshow, sizeof(rshow), "%s%s", e->find_repl[0] == '\0' ? "Replace..." : "", e->find_repl);
    if (e->find_repl[0] == '\0') draw_ui_text(ren, (float)rx + 8.0f, y + 10.0f, 13, rshow, 132, 138, 150);
    else draw_ui_text(ren, (float)rx + 8.0f, y + 10.0f, 13, rshow, 30, 34, 44);
    const char *rlabel = "Replace";
    const char *alabel = "All";
    int bw = 68;
    e->find_next_x = (float)(qx + qw + 8);
    fill_rect(ren, e->find_next_x, (float)fy, (float)bw, (float)fh, 64, 112, 188);
    draw_ui_text(ren, e->find_next_x + 8.0f, y + 10.0f, 13, "Next", 240, 244, 252);
    e->find_rep_one_x = (float)(rx + rw + 8);
    fill_rect(ren, e->find_rep_one_x, (float)fy, (float)bw, (float)fh, 64, 112, 188);
    draw_ui_text(ren, e->find_rep_one_x + 8.0f, y + 10.0f, 13, rlabel, 240, 244, 252);
    e->find_all_x = e->find_rep_one_x + (float)bw + 6.0f;
    fill_rect(ren, e->find_all_x, (float)fy, (float)bw, (float)fh, 64, 112, 188);
    draw_ui_text(ren, e->find_all_x + 8.0f, y + 10.0f, 13, alabel, 240, 244, 252);
    e->find_close_x = e->find_all_x + (float)bw + 8.0f;
    fill_rect(ren, e->find_close_x, (float)fy, 34.0f, (float)fh, 70, 78, 96);
    draw_ui_text(ren, e->find_close_x + 8.0f, y + 10.0f, 13, "X", 240, 244, 252);
    if (e->matches_valid) {
        char mc[48];
        snprintf(mc, sizeof(mc), "%d match%s", e->nmatches, e->nmatches == 1 ? "" : "es");
        draw_ui_text(ren, e->find_close_x + 44.0f, y + 10.0f, 12, mc, 170, 180, 198);
    }
}

static void draw_promptbar(Editor *e) {
    SDL_Renderer *ren = e->ren;
    float y = (float)prompt_bar_y(e);
    fill_rect(ren, 0.0f, y, (float)e->w, (float)PROMPT_H, 30, 35, 48);
    draw_ui_text(ren, 12.0f, y + 8.0f, 13, "Image path:", 170, 180, 198);
    fill_rect(ren, 100.0f, y + 5.0f, 620.0f, 24.0f, 240, 244, 252);
    outline_rect(ren, 100.0f, y + 5.0f, 620.0f, 24.0f, 1.0f, 90, 140, 220);
    char ps[600];
    snprintf(ps, sizeof(ps), "%s_", e->prompt);
    draw_ui_text(ren, 108.0f, y + 10.0f, 13, ps, 30, 34, 44);
    draw_ui_text(ren, 740.0f, y + 10.0f, 12, "Enter: insert   Esc: cancel", 170, 180, 198);
}

static void draw_statusbar(Editor *e, int words, int page) {
    SDL_Renderer *ren = e->ren;
    float y = (float)(e->h - STATUS_H);
    fill_rect(ren, 0.0f, y, (float)e->w, (float)STATUS_H, 36, 42, 56);
    char left[400];
    if (e->status_frames > 0 && e->status[0] != '\0') {
        snprintf(left, sizeof(left), "%s", e->status);
    } else {
        snprintf(left, sizeof(left), "cwriter  |  %s%s  |  %d words  |  page %d/%d  |  %s", ed_title(e),
                 e->doc->dirty ? "*" : "", words, page, e->lay.page_count, e->preview ? "print preview" : "page view");
    }
    draw_ui_text(ren, 10.0f, y + 6.0f, 12, left, 224, 228, 236);
}

static void render_editor(Editor *e) {
    SDL_Renderer *ren = e->ren;
    ed_relayout(e);
    SDL_SetRenderDrawColor(ren, 220, 223, 228, 255);
    SDL_RenderClear(ren);
    int ctop = content_top(e);
    if (e->preview) {
        float z = 0.5f;
        int cols = e->lay.page_count > 1 ? 2 : 1;
        int gap = 20;
        float grid_w = (float)cols * (float)CW_PAGE_W * z + (float)(cols + 1) * (float)gap;
        float gx = ((float)e->w - grid_w) * 0.5f;
        if (gx < 10.0f) gx = (float)gap;
        int rows = (e->lay.page_count + cols - 1) / cols;
        float grid_h = (float)rows * (float)CW_PAGE_H * z + (float)(rows + 1) * (float)gap;
        int avail = e->h - ctop - STATUS_H;
        if (e->scroll_y > (int)(grid_h - (float)avail + 20.0f)) e->scroll_y = (int)(grid_h - (float)avail + 20.0f);
        if (e->scroll_y < 0) e->scroll_y = 0;
        PageCtx pc;
        pc.ren = ren;
        pc.doc = e->doc;
        pc.L = &e->lay;
        pc.z = z;
        pc.chrome = 1;
        for (int i = 0; i < e->lay.page_count; i++) {
            pc.page = i + 1;
            pc.ox = gx + (float)(i % cols) * ((float)CW_PAGE_W * z + (float)gap);
            pc.oy = (float)ctop + (float)gap + (float)(i / cols) * ((float)CW_PAGE_H * z + (float)gap) - (float)e->scroll_y;
            render_page(&pc);
        }
    } else {
        float z = 1.0f;
        float pw = (float)CW_PAGE_W * z;
        float px = ((float)e->w - pw) * 0.5f;
        if (px < 24.0f) px = 24.0f;
        float py = (float)ctop - (float)e->scroll_y;
        PageCtx pc;
        pc.ren = ren;
        pc.doc = e->doc;
        pc.L = &e->lay;
        pc.page = e->view_page;
        pc.ox = px;
        pc.oy = py;
        pc.z = z;
        pc.chrome = 1;
        render_page(&pc);
        /* find matches highlight */
        if (e->find_open && e->find_q[0] != '\0' && e->matches_valid) {
            SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
            for (int m = 0; m < e->nmatches; m++) {
                if (e->matches[m].block < 0) continue;
                int li = cw_layout_line_at(&e->lay, e->matches[m].block, e->matches[m].cell, e->matches[m].pos);
                if (li < 0 || e->lay.lines[li].page != e->view_page) continue;
                const CwLine *ln = &e->lay.lines[li];
                const CwText *t = page_text(e->doc, e->matches[m].block, e->matches[m].cell);
                if (t == NULL) continue;
                int ms = e->matches[m].pos;
                int me = ms + e->matches[m].len;
                if (me > ln->pos_end) me = ln->pos_end;
                if (ms < ln->pos_start) ms = ln->pos_start;
                if (ms >= me) continue;
                float x0 = px + ln->content_x + cw_measure_styled(t, ln->pos_start, ms, ln->family, ln->size);
                float x1 = px + ln->content_x + cw_measure_styled(t, ln->pos_start, me, ln->family, ln->size);
                fill_rect_a(ren, x0, py + ln->y, x1 - x0, ln->h, 255, 214, 80, 130);
            }
            SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_NONE);
        }
        /* selection highlight */
        if (ed_has_range(e)) {
            CwPos sa = ed_sel_start(e);
            CwPos sb = ed_sel_end(e);
            SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
            for (int i = 0; i < e->lay.nlines; i++) {
                const CwLine *ln = &e->lay.lines[i];
                if (ln->page != e->view_page) continue;
                CwPos lstart;
                lstart.block = ln->block;
                lstart.cell = ln->cell;
                lstart.pos = ln->pos_start;
                CwPos lend;
                lend.block = ln->block;
                lend.cell = ln->cell;
                lend.pos = ln->pos_end;
                if (cw_pos_compare(lend, sa) <= 0) continue;
                if (cw_pos_compare(lstart, sb) >= 0) continue;
                const CwText *t = page_text(e->doc, ln->block, ln->cell);
                if (t == NULL) continue;
                int from = ln->pos_start;
                int to = ln->pos_end;
                if (cw_pos_compare(lstart, sa) < 0) from = sa.pos;
                if (cw_pos_compare(lend, sb) > 0) to = sb.pos;
                if (from < ln->pos_start) from = ln->pos_start;
                if (to > ln->pos_end) to = ln->pos_end;
                if (from >= to) continue;
                float x0 = px + ln->content_x + cw_measure_styled(t, ln->pos_start, from, ln->family, ln->size);
                float x1 = px + ln->content_x + cw_measure_styled(t, ln->pos_start, to, ln->family, ln->size);
                fill_rect_a(ren, x0, py + ln->y + 1.0f, x1 - x0, ln->h - 2.0f, 110, 160, 240, 96);
            }
            SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_NONE);
        }
        /* caret */
        if (((e->frames / 30) % 2) == 0 || e->has_sel) {
            int cpage = 1;
            float cx = 0.0f;
            float cy = 0.0f;
            float ch = 24.0f;
            cw_layout_caret(&e->lay, e->caret, &cpage, &cx, &cy, &ch);
            if (cpage == e->view_page) {
                fill_rect(ren, px + cx, py + cy + 2.0f, 1.6f, ch - 4.0f, 30, 90, 200);
            }
        }
    }
    draw_toolbar(e);
    if (e->find_open) draw_findbar(e);
    if (e->prompt_open) draw_promptbar(e);
    CwStats st;
    cw_doc_stats(e->doc, &st);
    draw_statusbar(e, st.words, e->view_page);
    if (e->status_frames > 0) e->status_frames--;
    SDL_RenderPresent(ren);
}

/* ---------- events ---------- */

static void ed_scroll(Editor *e, int dy) {
    int ctop = content_top(e);
    int avail = e->h - ctop - STATUS_H;
    if (e->preview) {
        float z = 0.5f;
        int cols = e->lay.page_count > 1 ? 2 : 1;
        int rows = (e->lay.page_count + cols - 1) / cols;
        float grid_h = (float)rows * (float)CW_PAGE_H * z + 20.0f * (float)(rows + 1);
        int maxs = (int)(grid_h - (float)avail + 20.0f);
        if (maxs < 0) maxs = 0;
        e->scroll_y += dy;
        if (e->scroll_y < 0) e->scroll_y = 0;
        if (e->scroll_y > maxs) e->scroll_y = maxs;
    } else {
        e->scroll_y += dy;
        if (e->scroll_y < 0) e->scroll_y = 0;
        if (e->scroll_y > 5000) e->scroll_y = 5000;
    }
}

static void ed_hit_click(Editor *e, float mx, float my) {
    if (e->preview) return;
    ed_relayout(e);
    float z = 1.0f;
    float pw = (float)CW_PAGE_W * z;
    float px = ((float)e->w - pw) * 0.5f;
    if (px < 24.0f) px = 24.0f;
    float py = (float)content_top(e) - (float)e->scroll_y;
    float lx = (mx - px) / z;
    float ly = (my - py) / z;
    if (lx < 0.0f || lx > (float)CW_PAGE_W || ly < 0.0f || ly > (float)CW_PAGE_H) return;
    CwPos np;
    int hl = -1;
    if (cw_layout_hit(&e->lay, e->view_page, lx, ly, &np, &hl)) {
        ed_set_caret(e, np, 0);
        e->dragging = 1;
    }
}

static void ed_handle_key(Editor *e, SDL_Keycode key, SDL_Keymod mod) {
    int shift = (mod & SDL_KMOD_SHIFT) != 0;
    int cmd = (mod & (SDL_KMOD_GUI | SDL_KMOD_CTRL)) != 0;
    if (e->prompt_open) {
        size_t pl = strlen(e->prompt);
        if (key == SDLK_ESCAPE) {
            e->prompt_open = 0;
            ed_status(e, "Cancelled");
        } else if (key == SDLK_BACKSPACE) {
            if (pl > 0) e->prompt[pl - 1] = '\0';
        } else if (key == SDLK_RETURN || key == SDLK_KP_ENTER) {
            if (pl > 0) {
                cw_doc_snapshot(e->doc);
                int nb = cw_doc_insert_image(e->doc, e->caret.block, e->prompt, 420);
                if (nb >= 0) {
                    CwPos np;
                    np.block = nb;
                    np.cell = -1;
                    np.pos = 0;
                    ed_set_caret(e, np, 0);
                }
                ed_touch(e);
                ed_msg(e, "Inserted image %s", e->prompt, NULL);
            }
            e->prompt_open = 0;
        }
        return;
    }
    if (e->find_open) {
        if (key == SDLK_ESCAPE) {
            e->find_open = 0;
            e->has_sel = 0;
            ed_status(e, "Find closed");
        } else if (key == SDLK_TAB) {
            e->find_field = e->find_field == 0 ? 1 : 0;
        } else if (key == SDLK_BACKSPACE) {
            if (e->find_field == 0) {
                size_t l = strlen(e->find_q);
                if (l > 0) e->find_q[l - 1] = '\0';
                ed_find_refresh(e);
            } else {
                size_t l = strlen(e->find_repl);
                if (l > 0) e->find_repl[l - 1] = '\0';
            }
        } else if (key == SDLK_RETURN || key == SDLK_KP_ENTER) {
            if (cmd || (mod & SDL_KMOD_SHIFT)) ed_find_replace_all(e);
            else if (e->find_field == 1) ed_find_replace_one(e);
            else ed_find_next(e);
        }
        return;
    }
    if (cmd) {
        switch (key) {
            case SDLK_B: apply_style_flag(e, CW_STYLE_BOLD); return;
            case SDLK_I: apply_style_flag(e, CW_STYLE_ITALIC); return;
            case SDLK_U: apply_style_flag(e, CW_STYLE_UNDERLINE); return;
            case SDLK_Z:
                if (shift) run_action(e, AC_REDO);
                else run_action(e, AC_UNDO);
                return;
            case SDLK_Y: run_action(e, AC_REDO); return;
            case SDLK_F: run_action(e, AC_FIND); return;
            case SDLK_S: save_doc(e); return;
            case SDLK_P: run_action(e, AC_PREVIEW); return;
            case SDLK_A:
                if (e->doc->nblocks > 0) {
                    CwPos a;
                    a.block = 0;
                    a.cell = e->doc->blocks[0].kind == CW_KIND_TABLE && e->doc->blocks[0].rows > 0 ? 0 : -1;
                    a.pos = 0;
                    CwPos b;
                    b.block = e->doc->nblocks - 1;
                    CwText *t = cw_doc_text(e->doc, b.block, -1);
                    if (t != NULL) {
                        b.cell = -1;
                        b.pos = t->len;
                    } else {
                        CwBlock *lb = &e->doc->blocks[b.block];
                        if (lb->kind == CW_KIND_TABLE && lb->rows * lb->cols > 0) {
                            b.cell = lb->rows * lb->cols - 1;
                            b.pos = lb->cells[b.cell].len;
                        } else {
                            b.cell = -1;
                            b.pos = 0;
                        }
                    }
                    e->anchor = a;
                    e->caret = b;
                    e->has_sel = 1;
                }
                return;
            default: break;
        }
    }
    switch (key) {
        case SDLK_ESCAPE:
            if (e->preview) {
                e->preview = 0;
                e->scroll_y = 0;
                ed_status(e, "Page view");
            } else if (ed_has_range(e)) {
                ed_set_caret(e, e->caret, 0);
            } else {
                SDL_Event q;
                q.type = SDL_EVENT_QUIT;
                SDL_PushEvent(&q);
            }
            break;
        case SDLK_RETURN:
        case SDLK_KP_ENTER:
            if (e->preview) {
                e->preview = 0;
                break;
            }
            ed_enter(e);
            break;
        case SDLK_BACKSPACE:
            if (!e->preview) ed_backspace(e);
            break;
        case SDLK_DELETE:
            if (!e->preview) ed_delete(e);
            break;
        case SDLK_LEFT:
            if (!e->preview) ed_move_horizontal(e, -1, shift);
            break;
        case SDLK_RIGHT:
            if (!e->preview) ed_move_horizontal(e, 1, shift);
            break;
        case SDLK_UP:
            if (e->preview) ed_scroll(e, -60);
            else ed_move_vertical(e, -1, shift);
            break;
        case SDLK_DOWN:
            if (e->preview) ed_scroll(e, 60);
            else ed_move_vertical(e, 1, shift);
            break;
        case SDLK_PAGEUP:
            ed_scroll(e, -(e->h - TOOLBAR_H - STATUS_H - 60));
            break;
        case SDLK_PAGEDOWN:
            ed_scroll(e, e->h - TOOLBAR_H - STATUS_H - 60);
            break;
        case SDLK_HOME: {
            if (e->preview) break;
            ed_relayout(e);
            int li = cw_layout_line_at(&e->lay, e->caret.block, e->caret.cell, e->caret.pos);
            if (li >= 0) {
                CwPos np = e->caret;
                np.pos = e->lay.lines[li].pos_start;
                ed_set_caret(e, np, shift);
                ed_ensure_visible(e);
            }
            break;
        }
        case SDLK_END: {
            if (e->preview) break;
            ed_relayout(e);
            int li = cw_layout_line_at(&e->lay, e->caret.block, e->caret.cell, e->caret.pos);
            if (li >= 0) {
                CwPos np = e->caret;
                np.pos = e->lay.lines[li].pos_end;
                ed_set_caret(e, np, shift);
                ed_ensure_visible(e);
            }
            break;
        }
        case SDLK_F3:
            ed_find_next(e);
            break;
        default: break;
    }
}

static int cw_gui_main(CwDoc *doc, const char *open_path, const char *shot_path) {
    (void)open_path;
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        fprintf(stderr, "cwriter: SDL init failed: %s\n", SDL_GetError());
        return 1;
    }
    Editor e;
    memset(&e, 0, sizeof(e));
    e.doc = doc;
    e.w = 1340;
    e.h = 880;
    e.win = SDL_CreateWindow("cwriter - document editor", e.w, e.h, SDL_WINDOW_RESIZABLE);
    if (e.win == NULL) {
        fprintf(stderr, "cwriter: window failed: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }
    e.ren = SDL_CreateRenderer(e.win, NULL);
    if (e.ren == NULL) {
        fprintf(stderr, "cwriter: renderer failed: %s\n", SDL_GetError());
        SDL_DestroyWindow(e.win);
        SDL_Quit();
        return 1;
    }
    SDL_StartTextInput(e.win);
    e.shot_path = shot_path;
    e.caret.block = 0;
    e.caret.cell = doc->blocks[0].kind == CW_KIND_TABLE && doc->blocks[0].rows > 0 ? 0 : -1;
    e.caret.pos = 0;
    e.anchor = e.caret;
    e.cur_style = 0;
    e.view_page = 1;
    e.lay_dirty = 1;
    e.nmatches = 0;
    e.doc->dirty = doc->dirty;
    editor_layout_buttons(&e);
    int running = 1;
    int shot_done = 0;
    e.frames = 0;
    while (running) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_EVENT_QUIT || ev.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
                running = 0;
            } else if (ev.type == SDL_EVENT_WINDOW_RESIZED) {
                e.w = ev.window.data1;
                e.h = ev.window.data2;
                if (e.w < 700) e.w = 700;
                if (e.h < 500) e.h = 500;
            } else if (ev.type == SDL_EVENT_TEXT_INPUT) {
                const char *txt = ev.text.text;
                if (txt == NULL) continue;
                if (e.prompt_open) {
                    size_t pl = strlen(e.prompt);
                    for (int i = 0; txt[i] != '\0' && pl + 1 < sizeof(e.prompt); i++) {
                        if ((unsigned char)txt[i] >= 32 && (unsigned char)txt[i] < 127) e.prompt[pl++] = txt[i];
                    }
                    e.prompt[pl] = '\0';
                } else if (e.find_open) {
                    if (e.find_field == 0) {
                        size_t l = strlen(e.find_q);
                        for (int i = 0; txt[i] != '\0' && l + 1 < sizeof(e.find_q); i++) {
                            if ((unsigned char)txt[i] >= 32 && (unsigned char)txt[i] < 127) e.find_q[l++] = txt[i];
                        }
                        e.find_q[l] = '\0';
                        ed_find_refresh(&e);
                    } else {
                        size_t l = strlen(e.find_repl);
                        for (int i = 0; txt[i] != '\0' && l + 1 < sizeof(e.find_repl); i++) {
                            if ((unsigned char)txt[i] >= 32 && (unsigned char)txt[i] < 127) e.find_repl[l++] = txt[i];
                        }
                        e.find_repl[l] = '\0';
                    }
                } else {
                    char clean[64];
                    int cn = 0;
                    for (int i = 0; txt[i] != '\0' && cn < 63; i++) {
                        if ((unsigned char)txt[i] >= 32 && (unsigned char)txt[i] < 127) clean[cn++] = txt[i];
                    }
                    if (cn > 0) ed_insert_text(&e, clean, cn);
                }
            } else if (ev.type == SDL_EVENT_KEY_DOWN) {
                ed_handle_key(&e, ev.key.key, ev.key.mod);
            } else if (ev.type == SDL_EVENT_MOUSE_MOTION) {
                e.mouse_x = ev.motion.x;
                e.mouse_y = ev.motion.y;
                if (e.dragging && !e.find_open && !e.prompt_open) {
                    ed_relayout(&e);
                    float pw = (float)CW_PAGE_W;
                    float px = ((float)e.w - pw) * 0.5f;
                    if (px < 24.0f) px = 24.0f;
                    float py = (float)content_top(&e) - (float)e.scroll_y;
                    float lx = e.mouse_x - px;
                    float ly = e.mouse_y - py;
                    if (lx >= 0.0f && lx <= (float)CW_PAGE_W && ly >= 0.0f && ly <= (float)CW_PAGE_H) {
                        CwPos np;
                        int hl = -1;
                        if (cw_layout_hit(&e.lay, e.view_page, lx, ly, &np, &hl)) {
                            if (!e.has_sel) {
                                e.anchor = e.caret;
                                e.has_sel = 1;
                            }
                            ed_clamp_caret(&e, &np);
                            e.caret = np;
                        }
                    }
                }
            } else if (ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
                e.mouse_x = ev.button.x;
                e.mouse_y = ev.button.y;
                if (ev.button.button == SDL_BUTTON_LEFT) {
                    if (e.mouse_y < (float)TOOLBAR_H) {
                        for (int i = 0; i < N_BUTTONS; i++) {
                            if (g_buttons[i].sep) continue;
                            if (e.mouse_x >= (float)e.btn_x[i] && e.mouse_x <= (float)(e.btn_x[i] + e.btn_w[i])) {
                                run_action(&e, g_buttons[i].action);
                                break;
                            }
                        }
                    } else if (e.find_open && e.mouse_y >= (float)find_bar_y(&e) &&
                               e.mouse_y <= (float)(find_bar_y(&e) + FINDBAR_H)) {
                        int fy = find_bar_y(&e) + 6;
                        if (e.mouse_y >= (float)fy && e.mouse_y <= (float)(fy + 26)) {
                            if (e.mouse_x >= e.find_next_x && e.mouse_x <= e.find_next_x + 68.0f) {
                                ed_find_next(&e);
                            } else if (e.mouse_x >= e.find_rep_one_x && e.mouse_x <= e.find_rep_one_x + 68.0f) {
                                ed_find_replace_one(&e);
                            } else if (e.mouse_x >= e.find_all_x && e.mouse_x <= e.find_all_x + 68.0f) {
                                ed_find_replace_all(&e);
                            } else if (e.mouse_x >= e.find_close_x && e.mouse_x <= e.find_close_x + 34.0f) {
                                e.find_open = 0;
                            } else if (e.mouse_x >= 10.0f && e.mouse_x <= 310.0f) {
                                e.find_field = 0;
                            } else if (e.mouse_x >= 368.0f && e.mouse_x <= 588.0f) {
                                e.find_field = 1;
                            }
                        }
                    } else if (e.prompt_open && e.mouse_y >= (float)prompt_bar_y(&e) &&
                               e.mouse_y <= (float)(prompt_bar_y(&e) + PROMPT_H)) {
                        /* clicks in the prompt bar keep the prompt open */
                    } else {
                        ed_hit_click(&e, e.mouse_x, e.mouse_y);
                    }
                }
            } else if (ev.type == SDL_EVENT_MOUSE_BUTTON_UP) {
                if (ev.button.button == SDL_BUTTON_LEFT) e.dragging = 0;
            } else if (ev.type == SDL_EVENT_MOUSE_WHEEL) {
                ed_scroll(&e, (int)(ev.wheel.y * 70.0f));
            }
        }
        editor_layout_buttons(&e);
        render_editor(&e);
        e.frames++;
        if (shot_path != NULL && !shot_done && e.frames >= 4) {
            shot_done = 1;
            SDL_Surface *surf = SDL_CreateSurface(e.w, e.h, SDL_PIXELFORMAT_RGBA32);
            SDL_Renderer *sren = surf != NULL ? SDL_CreateSoftwareRenderer(surf) : NULL;
            if (sren != NULL) {
                SDL_Renderer *keep = e.ren;
                img_cache_clear(keep);
                atlas_reset((SDL_Renderer *)0);
                e.ren = sren;
                render_editor(&e);
                int ok = 0;
                if (SDL_LockSurface(surf)) {
                    ok = stbi_write_png(shot_path, e.w, e.h, 4, surf->pixels, surf->pitch) != 0;
                    SDL_UnlockSurface(surf);
                }
                e.ren = keep;
                img_cache_clear(sren);
                atlas_reset((SDL_Renderer *)0);
                SDL_DestroyRenderer(sren);
                if (ok) {
                    e.quit_after_shot = 1;
                } else {
                    fprintf(stderr, "cwriter: failed to write screenshot %s\n", shot_path);
                }
            }
            if (surf != NULL) SDL_DestroySurface(surf);
        }
        if (shot_path != NULL && shot_done) {
            running = 0;
        }
        SDL_Delay(12);
    }
    img_cache_clear(e.ren);
    atlas_reset((SDL_Renderer *)0);
    SDL_DestroyRenderer(e.ren);
    SDL_DestroyWindow(e.win);
    SDL_Quit();
    return 0;
}

int cw_run_gui(CwDoc *d, const char *open_path, const char *shot_path) {
    return cw_gui_main(d, open_path, shot_path);
}
