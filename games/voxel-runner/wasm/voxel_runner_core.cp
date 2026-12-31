/* voxel_runner_core.cp — shared-state facade for the voxel-runner
 * WebAssembly build.  The native binary draws Mesh::build_scene() through an
 * OpenGL 3.3 batch (GLSL lighting + distance fog) and an alpha HUD overlay;
 * WebAssembly has no GL context, so SoftRenderer rasterises the exact same
 * indexed mesh with the same view-projection matrix, directional/hemisphere
 * lighting, fog constants, back-face culling and depth test into an RGBA
 * framebuffer, then blends Hud's HUD over it.
 * Sound ids: 1 pickup, 2 jump.
 */
#include <cplus/cplus.h>
#include "../../common/fb.hp"
#include "../src/game.hp"
#include "../src/hud.hp"

/* Key bit masks mirroring web/wasm_shim/game_keys.h (the wrapper passes the
 * browser key bitmask through; these defines keep the core self-contained). */
#define WK_UP (1u << 0)
#define WK_DOWN (1u << 1)
#define WK_LEFT (1u << 2)
#define WK_RIGHT (1u << 3)
#define WK_W (1u << 4)
#define WK_A (1u << 5)
#define WK_S (1u << 6)
#define WK_D (1u << 7)
#define WK_SPACE (1u << 8)
#define WK_R (1u << 12)
#define WK_1 (1u << 15)
#define WK_2 (1u << 16)
#define WK_3 (1u << 17)
#define WK_4 (1u << 18)
#define WK_P (1u << 21)
#define WK_N (1u << 28)

#define VR_W 960
#define VR_H 600
#define VR_NEAR_EPS 1e-6f

class VrVert {
    float x;
    float y;
    float z;
    float w;
    Vec3 normal;
    float r;
    float g;
    float b;

    VrVert(float px, float py, float pz, float pw, Vec3 pn, float pr, float pg, float pb) {
        self->x = px;
        self->y = py;
        self->z = pz;
        self->w = pw;
        self->normal = pn;
        self->r = pr;
        self->g = pg;
        self->b = pb;
    }
};

class SoftRenderer {
    RunnerGame game;
    Mesh mesh;
    Framebuffer fb;
    Hud hud;
    uint8_t *rgba;
    float *zbuf;
    int ready;
    int pending_sound;
    uint64_t seed;

    SoftRenderer(void) {
        self->rgba = NULL;
        self->zbuf = NULL;
        self->ready = 0;
        self->pending_sound = 0;
        self->seed = 20260424u;
    }

    VrVert xform(Mat4 *vp, Vertex3D *v) {
        float px = vp->m[0] * v->pos.x + vp->m[4] * v->pos.y + vp->m[8] * v->pos.z + vp->m[12];
        float py = vp->m[1] * v->pos.x + vp->m[5] * v->pos.y + vp->m[9] * v->pos.z + vp->m[13];
        float pz = vp->m[2] * v->pos.x + vp->m[6] * v->pos.y + vp->m[10] * v->pos.z + vp->m[14];
        float pw = vp->m[3] * v->pos.x + vp->m[7] * v->pos.y + vp->m[11] * v->pos.z + vp->m[15];
        return VrVert(px, py, pz, pw, v->normal,
                      (float)v->color.r / 255.0f,
                      (float)v->color.g / 255.0f,
                      (float)v->color.b / 255.0f);
    }

    VrVert lerp(VrVert a, VrVert b, float t) {
        float lx = a.x + (b.x - a.x) * t;
        float ly = a.y + (b.y - a.y) * t;
        float lz = a.z + (b.z - a.z) * t;
        float lw = a.w + (b.w - a.w) * t;
        Vec3 n = Vec3(a.normal.x + (b.normal.x - a.normal.x) * t,
                      a.normal.y + (b.normal.y - a.normal.y) * t,
                      a.normal.z + (b.normal.z - a.normal.z) * t);
        float lr = a.r + (b.r - a.r) * t;
        float lg = a.g + (b.g - a.g) * t;
        float lb = a.b + (b.b - a.b) * t;
        return VrVert(lx, ly, lz, lw, n, lr, lg, lb);
    }

    int clip_near(VrVert *poly, int n, VrVert *out) {
        int m = 0;
        for (int i = 0; i < n; i++) {
            VrVert a = poly[i];
            VrVert b = poly[(i + 1) % n];
            float da = a.z + a.w;
            float db = b.z + b.w;
            if (da >= 0.0f) out[m++] = a;
            if ((da >= 0.0f) != (db >= 0.0f)) {
                float t = da / (da - db);
                out[m++] = self->lerp(a, b, t);
            }
        }
        return m;
    }

    float edge(float ax, float ay, float bx, float by, float px, float py) {
        return (bx - ax) * (py - ay) - (by - ay) * (px - ax);
    }

    int clampi(int v, int lo, int hi) {
        if (v < lo) return lo;
        if (v > hi) return hi;
        return v;
    }

    int round255(float v) {
        int i = (int)(v * 255.0f + 0.5f);
        if (i < 0) i = 0;
        if (i > 255) i = 255;
        return i;
    }

    void raster_tri(VrVert *a, VrVert *b, VrVert *c) {
        if (a->w <= VR_NEAR_EPS || b->w <= VR_NEAR_EPS || c->w <= VR_NEAR_EPS) return;
        float ax = (a->x / a->w * 0.5f + 0.5f) * (float)VR_W;
        float ay = (0.5f - a->y / a->w * 0.5f) * (float)VR_H;
        float az = a->z / a->w;
        float bx = (b->x / b->w * 0.5f + 0.5f) * (float)VR_W;
        float by = (0.5f - b->y / b->w * 0.5f) * (float)VR_H;
        float bz = b->z / b->w;
        float cx = (c->x / c->w * 0.5f + 0.5f) * (float)VR_W;
        float cy = (0.5f - c->y / c->w * 0.5f) * (float)VR_H;
        float cz = c->z / c->w;

        /* GL front face is CCW in NDC; the screen Y flip makes that a negative area. */
        float area = self->edge(ax, ay, bx, by, cx, cy);
        if (area >= 0.0f || area > -1e-9f) return;
        float inv_area = 1.0f / area;

        float minx = fminf(ax, fminf(bx, cx));
        float maxx = fmaxf(ax, fmaxf(bx, cx));
        float miny = fminf(ay, fminf(by, cy));
        float maxy = fmaxf(ay, fmaxf(by, cy));
        int x0 = self->clampi((int)floorf(minx), 0, VR_W - 1);
        int x1 = self->clampi((int)ceilf(maxx), 0, VR_W - 1);
        int y0 = self->clampi((int)floorf(miny), 0, VR_H - 1);
        int y1 = self->clampi((int)ceilf(maxy), 0, VR_H - 1);
        if (x1 < x0 || y1 < y0) return;

        /* The face normal and colour are constant across a box face, so the GLSL
         * lighting term is evaluated once per triangle. */
        Vec3 n = a->normal;
        float nl = sqrtf(n.x * n.x + n.y * n.y + n.z * n.z);
        if (nl < 1e-8f) {
            n.x = 0.0f;
            n.y = 0.0f;
            n.z = 0.0f;
        } else {
            n.x /= nl;
            n.y /= nl;
            n.z /= nl;
        }
        float sun_len = sqrtf(0.45f * 0.45f + 0.85f * 0.85f + 0.35f * 0.35f);
        float diff = (n.x * 0.45f + n.y * 0.85f + n.z * 0.35f) / sun_len;
        if (diff < 0.0f) diff = 0.0f;
        float hemi = 0.32f + 0.14f * n.y;
        float lit_k = hemi + 0.68f * diff;
        float lr = a->r * lit_k;
        float lg = a->g * lit_k;
        float lb = a->b * lit_k;
        float invw_a = 1.0f / a->w;
        float invw_b = 1.0f / b->w;
        float invw_c = 1.0f / c->w;

        for (int y = y0; y <= y1; y++) {
            float py = (float)y + 0.5f;
            for (int x = x0; x <= x1; x++) {
                float px = (float)x + 0.5f;
                float wa = self->edge(bx, by, cx, cy, px, py) * inv_area;
                float wb = self->edge(cx, cy, ax, ay, px, py) * inv_area;
                float wc = 1.0f - wa - wb;
                if (wa < 0.0f || wb < 0.0f || wc < 0.0f) continue;
                float z = wa * az + wb * bz + wc * cz;
                int idx = y * VR_W + x;
                if (z >= self->zbuf[idx]) continue;
                self->zbuf[idx] = z;

                float invw = wa * invw_a + wb * invw_b + wc * invw_c;
                float dist = invw > 1e-9f ? 1.0f / invw : 140.0f;
                float fog = (dist - 24.0f) / 68.0f;
                if (fog < 0.0f) fog = 0.0f;
                if (fog > 1.0f) fog = 1.0f;
                int rr = self->round255(lr + (0.05f - lr) * fog);
                int gg = self->round255(lg + (0.06f - lg) * fog);
                int bb = self->round255(lb + (0.12f - lb) * fog);
                self->fb.pixels()[idx] = ((uint32_t)rr << 16) | ((uint32_t)gg << 8) | (uint32_t)bb;
            }
        }
    }

    void render_scene(RunnerGame *g) {
        self->mesh.build_scene(g);
        int n = VR_W * VR_H;
        for (int i = 0; i < n; i++) {
            self->fb.pixels()[i] = rgb(13, 15, 31);
            self->zbuf[i] = 1e30f;
        }
        float aspect = (float)VR_W / (float)VR_H;
        RunnerGame *gg = g;
        Mat4 vp = gg->view_proj(aspect);
        for (int i = 0; i + 2 < self->mesh.icount; i += 3) {
            VrVert poly[3] = { VrVert(0.0f, 0.0f, 0.0f, 0.0f, Vec3(0.0f, 0.0f, 0.0f), 0.0f, 0.0f, 0.0f) };
            for (int k = 0; k < 3; k++) {
                uint16_t vi = self->mesh.indices[i + k];
                poly[k] = self->xform(&vp, &self->mesh.verts[vi]);
            }
            VrVert clipped[4] = { VrVert(0.0f, 0.0f, 0.0f, 0.0f, Vec3(0.0f, 0.0f, 0.0f), 0.0f, 0.0f, 0.0f) };
            int cn = self->clip_near(poly, 3, clipped);
            if (cn < 3) continue;
            for (int k = 1; k + 1 < cn; k++) {
                self->raster_tri(&clipped[0], &clipped[k], &clipped[k + 1]);
            }
        }
        /* HUD: RGBA overlay blended with SRC_ALPHA / ONE_MINUS_SRC_ALPHA. */
        if (self->hud.ensure(VR_W, VR_H)) {
            self->hud.draw_game(g);
            for (int i = 0; i < n; i++) {
                uint8_t *sp = self->hud.px + (size_t)i * 4u;
                int a = sp[3];
                if (a == 0) continue;
                uint32_t d = self->fb.pixels()[i];
                int dr = (int)((d >> 16) & 255);
                int dg = (int)((d >> 8) & 255);
                int db = (int)(d & 255);
                int rr = (sp[0] * a + dr * (255 - a)) / 255;
                int gvv = (sp[1] * a + dg * (255 - a)) / 255;
                int bb = (sp[2] * a + db * (255 - a)) / 255;
                self->fb.pixels()[i] = ((uint32_t)rr << 16) | ((uint32_t)gvv << 8) | (uint32_t)bb;
            }
        }
    }

    void flush(void) {
        for (int i = 0; i < VR_W * VR_H; i++) {
            uint32_t c = self->fb.pixels()[i];
            self->rgba[i * 4 + 0] = (uint8_t)((c >> 16) & 255);
            self->rgba[i * 4 + 1] = (uint8_t)((c >> 8) & 255);
            self->rgba[i * 4 + 2] = (uint8_t)(c & 255);
            self->rgba[i * 4 + 3] = 255;
        }
    }

    int boot(void) {
        if (self->ready)
            return VR_W * VR_H;
        if (!fb_init(&self->fb, VR_W, VR_H))
            return 0;
        self->mesh = Mesh();
        if (!self->mesh.ready()) return 0;
        self->rgba = (uint8_t *)cplus_alloc_array(VR_W * VR_H * 4, 1u);
        self->zbuf = (float *)cplus_alloc_array(VR_W * VR_H, sizeof(float));
        if (self->rgba == NULL || self->zbuf == NULL) return 0;
        self->hud = Hud();
        self->game = RunnerGame();
        self->game.init(self->seed, 0);
        self->ready = 1;
        self->render_scene(&self->game);
        self->flush();
        return VR_W * VR_H;
    }

    void reset(void) {
        if (self->ready) {
            int best = self->game.best;
            self->game = RunnerGame();
            self->game.init(self->seed, best);
            self->pending_sound = 0;
        }
    }

    void frame(float dt, unsigned held, unsigned pressed) {
        if (!self->ready && !self->boot())
            return;
        if (dt < 0.0f) dt = 0.0f;
        if (dt > 0.04f) dt = 0.04f;

        if (pressed & (WK_LEFT | WK_A)) {
            if (self->game.lane > 0) self->game.lane--;
        }
        if (pressed & (WK_RIGHT | WK_D)) {
            if (self->game.lane < 2) self->game.lane++;
        }
        if (pressed & (WK_SPACE | WK_UP | WK_W)) {
            if (self->game.game_over) {
                int best = self->game.best;
                self->game.init(self->seed, best);
            } else {
                self->game.trigger_jump();
            }
        }
        if (pressed & WK_R) {
            int best = self->game.best;
            self->game.init(self->seed, best);
        }

        self->game.step(dt, 0);
        if (self->game.picked_up) self->pending_sound = 1;
        else if (self->game.jumped) self->pending_sound = 2;

        self->render_scene(&self->game);
        self->flush();
    }

    const uint8_t *fb_ptr(void) { return self->rgba; }
    int width(void) { return VR_W; }
    int height(void) { return VR_H; }
    unsigned hash(void) { return self->ready ? fb_hash(&self->fb) : 0u; }
    int sound(void) {
        int s = self->pending_sound;
        self->pending_sound = 0;
        return s;
    }
    int score(void) { return self->ready ? self->game.score : 0; }
};

static SoftRenderer g_renderer;

int vr_core_init(void) { return g_renderer.boot(); }
void vr_core_reset(void) { g_renderer.reset(); }
void vr_core_frame(float dt, unsigned held, unsigned pressed) {
    g_renderer.frame(dt, held, pressed);
}
const uint8_t *vr_core_fb(void) { return g_renderer.fb_ptr(); }
int vr_core_w(void) { return g_renderer.width(); }
int vr_core_h(void) { return g_renderer.height(); }
unsigned vr_core_hash(void) { return g_renderer.hash(); }
int vr_core_sound(void) { return g_renderer.sound(); }
int vr_core_score(void) { return g_renderer.score(); }
