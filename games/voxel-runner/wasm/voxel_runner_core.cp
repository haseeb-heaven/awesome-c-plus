/* voxel_runner_core.cp — shared-state facade for the voxel-runner
 * WebAssembly build.  The native binary draws build_scene_mesh() through an
 * OpenGL 3.3 batch (GLSL lighting + distance fog) and an alpha HUD overlay;
 * WebAssembly has no GL context, so this facade rasterises the exact same
 * indexed mesh with the same view-projection matrix, directional/hemisphere
 * lighting, fog constants, back-face culling and depth test into an RGBA
 * framebuffer, then blends hud.hp's HUD over it.
 * Sound ids: 1 pickup, 2 jump.
 */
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

static RunnerGame g_game;
static Mesh g_mesh;
static Framebuffer g_fb;
static uint8_t g_rgba[VR_W * VR_H * 4];
static float g_zbuf[VR_W * VR_H];
static Hud g_hud;
static int g_ready = 0;
static int g_pending_sound = 0;
static uint64_t g_seed = 20260424u;

typedef struct {
    float x, y, z, w;
    Vec3 normal;
    float r, g, b;
} VrVert;

static VrVert vr_xform(const Mat4 *vp, const Vertex3D *v) {
    VrVert o;
    o.x = vp->m[0] * v->pos.x + vp->m[4] * v->pos.y + vp->m[8] * v->pos.z + vp->m[12];
    o.y = vp->m[1] * v->pos.x + vp->m[5] * v->pos.y + vp->m[9] * v->pos.z + vp->m[13];
    o.z = vp->m[2] * v->pos.x + vp->m[6] * v->pos.y + vp->m[10] * v->pos.z + vp->m[14];
    o.w = vp->m[3] * v->pos.x + vp->m[7] * v->pos.y + vp->m[11] * v->pos.z + vp->m[15];
    o.normal = v->normal;
    o.r = (float)v->color[0] / 255.0f;
    o.g = (float)v->color[1] / 255.0f;
    o.b = (float)v->color[2] / 255.0f;
    return o;
}

static VrVert vr_lerp(const VrVert *a, const VrVert *b, float t) {
    VrVert o;
    o.x = a->x + (b->x - a->x) * t;
    o.y = a->y + (b->y - a->y) * t;
    o.z = a->z + (b->z - a->z) * t;
    o.w = a->w + (b->w - a->w) * t;
    o.normal.x = a->normal.x + (b->normal.x - a->normal.x) * t;
    o.normal.y = a->normal.y + (b->normal.y - a->normal.y) * t;
    o.normal.z = a->normal.z + (b->normal.z - a->normal.z) * t;
    o.r = a->r + (b->r - a->r) * t;
    o.g = a->g + (b->g - a->g) * t;
    o.b = a->b + (b->b - a->b) * t;
    return o;
}

static int vr_clip_near(const VrVert *poly, int n, VrVert *out) {
    int m = 0;
    for (int i = 0; i < n; i++) {
        VrVert a = poly[i];
        VrVert b = poly[(i + 1) % n];
        float da = a.z + a.w;
        float db = b.z + b.w;
        if (da >= 0.0f) out[m++] = a;
        if ((da >= 0.0f) != (db >= 0.0f)) {
            float t = da / (da - db);
            out[m++] = vr_lerp(&a, &b, t);
        }
    }
    return m;
}

static inline float vr_edge(float ax, float ay, float bx, float by, float px, float py) {
    return (bx - ax) * (py - ay) - (by - ay) * (px - ax);
}

static int vr_clampi(int v, int lo, int hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static int vr_round255(float v) {
    int i = (int)(v * 255.0f + 0.5f);
    if (i < 0) i = 0;
    if (i > 255) i = 255;
    return i;
}

static void vr_raster_tri(Framebuffer *fb, const VrVert *a, const VrVert *b, const VrVert *c) {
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
    float area = vr_edge(ax, ay, bx, by, cx, cy);
    if (area >= 0.0f || area > -1e-9f) return;
    float inv_area = 1.0f / area;

    float minx = fminf(ax, fminf(bx, cx));
    float maxx = fmaxf(ax, fmaxf(bx, cx));
    float miny = fminf(ay, fminf(by, cy));
    float maxy = fmaxf(ay, fmaxf(by, cy));
    int x0 = vr_clampi((int)floorf(minx), 0, VR_W - 1);
    int x1 = vr_clampi((int)ceilf(maxx), 0, VR_W - 1);
    int y0 = vr_clampi((int)floorf(miny), 0, VR_H - 1);
    int y1 = vr_clampi((int)ceilf(maxy), 0, VR_H - 1);
    if (x1 < x0 || y1 < y0) return;

    /* The face normal and colour are constant across a box face, so the GLSL
     * lighting term is evaluated once per triangle. */
    Vec3 n = v3_norm(a->normal);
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
            float wa = vr_edge(bx, by, cx, cy, px, py) * inv_area;
            float wb = vr_edge(cx, cy, ax, ay, px, py) * inv_area;
            float wc = 1.0f - wa - wb;
            if (wa < 0.0f || wb < 0.0f || wc < 0.0f) continue;
            float z = wa * az + wb * bz + wc * cz;
            int idx = y * VR_W + x;
            if (z >= g_zbuf[idx]) continue;
            g_zbuf[idx] = z;

            float invw = wa * invw_a + wb * invw_b + wc * invw_c;
            float dist = invw > 1e-9f ? 1.0f / invw : 140.0f;
            float fog = (dist - 24.0f) / 68.0f;
            if (fog < 0.0f) fog = 0.0f;
            if (fog > 1.0f) fog = 1.0f;
            int r = vr_round255(lr + (0.05f - lr) * fog);
            int g = vr_round255(lg + (0.06f - lg) * fog);
            int b = vr_round255(lb + (0.12f - lb) * fog);
            fb->px[idx] = ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
        }
    }
}

static void vr_render_scene(RunnerGame *g) {
    build_scene_mesh(g, &g_mesh);
    int n = VR_W * VR_H;
    for (int i = 0; i < n; i++) {
        g_fb.px[i] = rgb(13, 15, 31);
        g_zbuf[i] = 1e30f;
    }
    float aspect = (float)VR_W / (float)VR_H;
    Mat4 vp = runner_view_proj(g, aspect);
    for (int i = 0; i + 2 < g_mesh.icount; i += 3) {
        VrVert poly[3];
        for (int k = 0; k < 3; k++) {
            uint16_t vi = g_mesh.indices[i + k];
            poly[k] = vr_xform(&vp, &g_mesh.verts[vi]);
        }
        VrVert clipped[4];
        int cn = vr_clip_near(poly, 3, clipped);
        if (cn < 3) continue;
        for (int k = 1; k + 1 < cn; k++) {
            vr_raster_tri(&g_fb, &clipped[0], &clipped[k], &clipped[k + 1]);
        }
    }
    /* HUD: RGBA overlay blended with SRC_ALPHA / ONE_MINUS_SRC_ALPHA. */
    if (hud_ensure(&g_hud, VR_W, VR_H)) {
        hud_draw_game(&g_hud, g);
        for (int i = 0; i < n; i++) {
            uint8_t *sp = g_hud.px + (size_t)i * 4u;
            int a = sp[3];
            if (a == 0) continue;
            uint32_t d = g_fb.px[i];
            int dr = (int)((d >> 16) & 255), dg = (int)((d >> 8) & 255), db = (int)(d & 255);
            int r = (sp[0] * a + dr * (255 - a)) / 255;
            int gg = (sp[1] * a + dg * (255 - a)) / 255;
            int b = (sp[2] * a + db * (255 - a)) / 255;
            g_fb.px[i] = ((uint32_t)r << 16) | ((uint32_t)gg << 8) | (uint32_t)b;
        }
    }
}

static void vr_core_flush(void) {
    for (int i = 0; i < VR_W * VR_H; i++) {
        uint32_t c = g_fb.px[i];
        g_rgba[i * 4 + 0] = (uint8_t)((c >> 16) & 255);
        g_rgba[i * 4 + 1] = (uint8_t)((c >> 8) & 255);
        g_rgba[i * 4 + 2] = (uint8_t)(c & 255);
        g_rgba[i * 4 + 3] = 255;
    }
}

int vr_core_init(void) {
    if (g_ready)
        return VR_W * VR_H;
    if (!fb_init(&g_fb, VR_W, VR_H))
        return 0;
    g_mesh.verts = (Vertex3D *)malloc(sizeof(Vertex3D) * VR_MAX_VERTS);
    g_mesh.indices = (uint16_t *)malloc(sizeof(uint16_t) * VR_MAX_INDICES);
    g_mesh.vcount = 0;
    g_mesh.icount = 0;
    if (!g_mesh.verts || !g_mesh.indices) return 0;
    runner_init(&g_game, g_seed, 0);
    g_ready = 1;
    vr_render_scene(&g_game);
    vr_core_flush();
    return VR_W * VR_H;
}

void vr_core_reset(void) {
    if (g_ready) {
        runner_init(&g_game, g_seed, g_game.best);
        g_pending_sound = 0;
    }
}

void vr_core_frame(float dt, unsigned held, unsigned pressed) {
    if (!g_ready && !vr_core_init())
        return;
    if (dt < 0.0f) dt = 0.0f;
    if (dt > 0.04f) dt = 0.04f;

    if (pressed & (WK_LEFT | WK_A)) {
        if (g_game.lane > 0) g_game.lane--;
    }
    if (pressed & (WK_RIGHT | WK_D)) {
        if (g_game.lane < 2) g_game.lane++;
    }
    if (pressed & (WK_SPACE | WK_UP | WK_W)) {
        if (g_game.game_over) runner_init(&g_game, g_seed, g_game.best);
        else trigger_jump(&g_game);
    }
    if (pressed & WK_R) runner_init(&g_game, g_seed, g_game.best);

    step_runner(&g_game, dt, 0);
    if (g_game.picked_up) g_pending_sound = 1;
    else if (g_game.jumped) g_pending_sound = 2;

    vr_render_scene(&g_game);
    vr_core_flush();
}

const uint8_t *vr_core_fb(void) { return g_rgba; }
int vr_core_w(void) { return VR_W; }
int vr_core_h(void) { return VR_H; }
unsigned vr_core_hash(void) { return g_ready ? fb_hash(&g_fb) : 0u; }
int vr_core_sound(void) {
    int s = g_pending_sound;
    g_pending_sound = 0;
    return s;
}
int vr_core_score(void) { return g_ready ? g_game.score : 0; }
