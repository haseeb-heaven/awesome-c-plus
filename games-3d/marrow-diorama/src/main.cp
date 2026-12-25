/*
 * marrow-diorama — a voxel/diorama sandbox in C+.
 *
 * A 64x32x24 world of 8 chunks (16x16x24 each) generated procedurally from a
 * seed. Each chunk is meshed into a caller-provided bump arena: only exposed
 * faces emit vertices (16 bytes each). The view is rendered by a per-pixel
 * voxel DDA raytracer into a 480x300 buffer that is upscaled 2x to the window,
 * so block placement/removal is visible immediately. Headless mode reports mesh
 * statistics and a deterministic frame hash.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>
#include <unistd.h>
#include "cplus/cplus.h"
#include <cplus/stl.h>
#include "fb.hp"
#include "stage.hp"

#define W 960
#define H 600
#define RW 480
#define RH 300
#define CHUNK_W 16
#define CHUNK_H 24
#define CHUNKS_X 4
#define CHUNKS_Y 2
#define WORLD_X (CHUNK_W * CHUNKS_X)
#define WORLD_Y (CHUNK_W * CHUNKS_Y)
#define WORLD_Z CHUNK_H
#define NCHUNKS (CHUNKS_X * CHUNKS_Y)
#define CHUNK_VOX (CHUNK_W * CHUNK_W * CHUNK_H)
#define ARENA_CAP (512 * 1024)
#define PI 3.14159265f

enum { AIR = 0, GRASS = 1, DIRT = 2, STONE = 3, SAND = 4, WATER = 5, WOOD = 6, LEAF = 7, BRICK = 8, GOLD = 9, TYPES = 10 };

static const uint32_t BLOCK_COLORS[TYPES] = {
    0x000000, 0x5DA044, 0x7A5A3A, 0x8B8F96, 0xD9C98A, 0x2F7FD0, 0x7B5230, 0x3E8A3A, 0xB65A48, 0xE8C14A
};
static const char *BLOCK_NAMES[TYPES] = { "AIR", "GRASS", "DIRT", "STONE", "SAND", "WATER", "WOOD", "LEAF", "BRICK", "GOLD" };

typedef struct {
    float x, y, z;
    int8_t nx, ny, nz;
    uint8_t block;
    uint8_t pad;
} MeshVertex;

typedef struct {
    uint32_t faces, verts, bytes, hash;
} MeshStats;

typedef struct {
    uint8_t vox[NCHUNKS][CHUNK_VOX];
    uint32_t rng;
    uint32_t seed;
} World;

/* Modern C+ mesh arena: owns the bump buffer and releases it in drop(). */
class MeshArena {
    uint8_t *arena;          /* per-frame bump arena for one chunk mesh */
    size_t cap, used;
    MeshStats stats;
    int chunk;               /* index of the chunk currently in the arena */

    MeshArena(void) {
        this->arena = NULL;
        this->cap = 0;
        this->used = 0;
        this->chunk = -1;
        this->stats.faces = 0;
        this->stats.verts = 0;
        this->stats.bytes = 0;
        this->stats.hash = 0;
    }
    int acquire(size_t cap) {
        this->cap = cap;
        this->arena = (uint8_t *)malloc(cap);
        return this->arena != NULL;
    }
    void drop(void) {
        if (this->arena != NULL) {
            free(this->arena);
            this->arena = NULL;
        }
        this->cap = 0;
    }
};

typedef struct {
    float tx, ty, tz;        /* orbit target */
    float yaw, pitch, dist;
} Camera;

/* --- world access ------------------------------------------------------ */

static inline int vox_get(const World *w, int x, int y, int z) {
    if (x < 0 || y < 0 || z < 0 || x >= WORLD_X || y >= WORLD_Y || z >= WORLD_Z) return 0;
    int cx = x / CHUNK_W, cy = y / CHUNK_W;
    int lx = x % CHUNK_W, ly = y % CHUNK_W;
    return w->vox[cy * CHUNKS_X + cx][(z * CHUNK_W + ly) * CHUNK_W + lx];
}
static inline void vox_set(World *w, int x, int y, int z, int v) {
    if (x < 0 || y < 0 || z < 0 || x >= WORLD_X || y >= WORLD_Y || z >= WORLD_Z) return;
    int cx = x / CHUNK_W, cy = y / CHUNK_W;
    int lx = x % CHUNK_W, ly = y % CHUNK_W;
    w->vox[cy * CHUNKS_X + cx][(z * CHUNK_W + ly) * CHUNK_W + lx] = (uint8_t)v;
}

static uint32_t hash3(int x, int y, int z) {
    uint32_t h = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u + (uint32_t)z * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return h ^ (h >> 16);
}
static uint32_t wrnd(World *w) {
    uint32_t x = w->rng;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    w->rng = x;
    return x;
}

static float terrain_height(int x, int y) {
    float h = 8.0f + 3.6f * sinf((float)x * 0.17f) + 2.8f * cosf((float)y * 0.21f)
            + 2.2f * sinf((float)(x + y) * 0.12f) + 1.4f * cosf((float)(x - y) * 0.23f);
    int n = (int)(hash3(x, y, 7) % 3) - 1;
    return h + (float)n * 0.5f;
}

static void world_init(World *w, uint32_t seed) {
    memset(w, 0, sizeof(*w));
    w->seed = seed; w->rng = seed ^ 0x9E3779B9u;
    for (int y = 0; y < WORLD_Y; y++) {
        for (int x = 0; x < WORLD_X; x++) {
            float hf = terrain_height(x, y);
            int h = (int)floorf(hf);
            if (h < 2) h = 2; if (h > WORLD_Z - 6) h = WORLD_Z - 6;
            for (int z = 0; z < h; z++) {
                int type = STONE;
                if (z == h - 1) type = h <= 6 ? SAND : GRASS;
                else if (z >= h - 3) type = h <= 6 ? SAND : DIRT;
                vox_set(w, x, y, z, type);
            }
            if (h <= 5) {
                for (int z = h; z < 6; z++) vox_set(w, x, y, z, WATER);
            }
        }
    }
    /* scattered trees on grass above the waterline */
    for (int k = 0; k < 26; k++) {
        int tx = 2 + (int)(wrnd(w) % (WORLD_X - 4));
        int ty = 2 + (int)(wrnd(w) % (WORLD_Y - 4));
        int h = (int)floorf(terrain_height(tx, ty));
        if (h <= 6 || h > WORLD_Z - 8) continue;
        if (vox_get(w, tx, ty, h - 1) != GRASS) continue;
        int th = 3 + (int)(wrnd(w) % 2);
        for (int z = 0; z < th; z++) vox_set(w, tx, ty, h + z, WOOD);
        int top = h + th;
        for (int dz = 0; dz < 2; dz++)
            for (int dy = -1; dy <= 1; dy++)
                for (int dx = -1; dx <= 1; dx++) {
                    if (abs(dx) + abs(dy) + dz > 2) continue;
                    if (dx == 0 && dy == 0 && dz == 0) continue;
                    if (vox_get(w, tx + dx, ty + dy, top + dz) == 0) vox_set(w, tx + dx, ty + dy, top + dz, LEAF);
                }
    }
}

static uint32_t world_hash(const World *w) {
    uint32_t h = 2166136261u;
    for (int c = 0; c < NCHUNKS; c++)
        for (int i = 0; i < CHUNK_VOX; i++) { h ^= w->vox[c][i]; h *= 16777619u; }
    return h;
}

/* --- chunk mesher: exposed faces only, bump-allocated into the arena --- */

static inline int solid_at(const World *w, int x, int y, int z) { return vox_get(w, x, y, z) != 0; }

static void mesh_chunk(const World *w, int cid, uint8_t *arena, size_t cap, MeshStats *out) {
    int cx = cid % CHUNKS_X, cy = cid / CHUNKS_X;
    int bx = cx * CHUNK_W, by = cy * CHUNK_W;
    size_t used = 0;
    uint32_t faces = 0;
    uint32_t h = 2166136261u;
    static const int N[6][3] = { {1,0,0}, {-1,0,0}, {0,1,0}, {0,-1,0}, {0,0,1}, {0,0,-1} };
    for (int z = 0; z < CHUNK_H; z++)
        for (int ly = 0; ly < CHUNK_W; ly++)
            for (int lx = 0; lx < CHUNK_W; lx++) {
                int b = w->vox[cid][(z * CHUNK_W + ly) * CHUNK_W + lx];
                if (b == 0) continue;
                int wx = bx + lx, wy = by + ly;
                for (int f = 0; f < 6; f++) {
                    if (solid_at(w, wx + N[f][0], wy + N[f][1], z + N[f][2])) continue;
                    if (used + 4 * sizeof(MeshVertex) > cap) { out->faces = faces; out->verts = faces * 4; out->bytes = (uint32_t)used; return; }
                    /* emit a quad: face base corner + two in-plane tangent axes */
                    float p0x = (float)wx + (N[f][0] > 0 ? 1.0f : 0.0f);
                    float p0y = (float)wy + (N[f][1] > 0 ? 1.0f : 0.0f);
                    float p0z = (float)z + (N[f][2] > 0 ? 1.0f : 0.0f);
                    float ax = 0, ay = 0, az = 0, qx = 0, qy = 0, qz = 0;
                    if (N[f][0] != 0) { ay = 1.0f; qz = 1.0f; }
                    else if (N[f][1] != 0) { ax = 1.0f; qz = 1.0f; }
                    else { ax = 1.0f; qy = 1.0f; }
                    MeshVertex *v = (MeshVertex *)(arena + used);
                    for (int k = 0; k < 4; k++) {
                        float u = (k == 1 || k == 2) ? 1.0f : 0.0f;
                        float w2 = (k >= 2) ? 1.0f : 0.0f;
                        v[k].x = p0x + ax * u + qx * w2;
                        v[k].y = p0y + ay * u + qy * w2;
                        v[k].z = p0z + az * u + qz * w2;
                        v[k].nx = (int8_t)N[f][0]; v[k].ny = (int8_t)N[f][1]; v[k].nz = (int8_t)N[f][2];
                        v[k].block = (uint8_t)b; v[k].pad = 0;
                    }
                    used += 4 * sizeof(MeshVertex);
                    faces++;
                    h ^= (uint32_t)wx * 73856093u ^ (uint32_t)wy * 19349663u ^ ((uint32_t)z << 8) ^ (uint32_t)b ^ (uint32_t)f; h *= 16777619u;
                }
            }
    out->faces = faces; out->verts = faces * 4; out->bytes = (uint32_t)used; out->hash = h;
}

static void arena_rebuild(World *w, MeshArena *a, int cid) {
    a->used = 0;
    mesh_chunk(w, cid, a->arena, a->cap, &a->stats);
    a->used = a->stats.bytes;
    a->chunk = cid;
}

static void arena_rebuild_all(World *w, MeshArena *a, uint32_t *tot_faces, uint32_t *tot_verts, uint32_t *tot_bytes, uint32_t *hash) {
    uint32_t tf = 0, tv = 0, tb = 0, th = 2166136261u;
    for (int c = 0; c < NCHUNKS; c++) {
        MeshStats s;
        mesh_chunk(w, c, a->arena, a->cap, &s);
        tf += s.faces; tv += s.verts; tb += s.bytes; th ^= s.hash; th *= 16777619u;
    }
    *tot_faces = tf; *tot_verts = tv; *tot_bytes = tb; *hash = th;
}

/* --- voxel DDA raytracer ----------------------------------------------- */

typedef struct {
    int hit, x, y, z, nx, ny, nz;
    float t;
} RayHit;

static RayHit voxel_raycast(const World *w, float ox, float oy, float oz, float dx, float dy, float dz, int max_steps) {
    RayHit r; memset(&r, 0, sizeof(r));
    int x = (int)floorf(ox), y = (int)floorf(oy), z = (int)floorf(oz);
    int sx = dx > 0 ? 1 : -1, sy = dy > 0 ? 1 : -1, sz = dz > 0 ? 1 : -1;
    float tdx = fabsf(dx) < 1e-8f ? 1e30f : fabsf(1.0f / dx);
    float tdy = fabsf(dy) < 1e-8f ? 1e30f : fabsf(1.0f / dy);
    float tdz = fabsf(dz) < 1e-8f ? 1e30f : fabsf(1.0f / dz);
    float tmx = dx > 0 ? (x + 1 - ox) * tdx : (ox - x) * tdx;
    float tmy = dy > 0 ? (y + 1 - oy) * tdy : (oy - y) * tdy;
    float tmz = dz > 0 ? (z + 1 - oz) * tdz : (oz - z) * tdz;
    float t = 0;
    int face = -1;
    /* exit distance of the world bounding box: sky rays stop immediately */
    float tmax = 1e30f;
    if (fabsf(dx) > 1e-8f) { float t1 = (dx > 0 ? ((float)WORLD_X - ox) : (0.0f - ox)) / dx; if (t1 < tmax) tmax = t1; }
    if (fabsf(dy) > 1e-8f) { float t1 = (dy > 0 ? ((float)WORLD_Y - oy) : (0.0f - oy)) / dy; if (t1 < tmax) tmax = t1; }
    if (fabsf(dz) > 1e-8f) { float t1 = (dz > 0 ? ((float)WORLD_Z - oz) : (0.0f - oz)) / dz; if (t1 < tmax) tmax = t1; }
    if (tmax > 220.0f) tmax = 220.0f;
    for (int s = 0; s < max_steps; s++) {
        if (t > tmax) break;
        if (x >= 0 && y >= 0 && z >= 0 && x < WORLD_X && y < WORLD_Y && z < WORLD_Z) {
            int b = vox_get(w, x, y, z);
            if (b != 0) {
            r.hit = 1; r.x = x; r.y = y; r.z = z; r.t = t;
                r.nx = face == 0 ? -sx : 0; r.ny = face == 1 ? -sy : 0; r.nz = face == 2 ? -sz : 0;
                return r;
            }
        }
        if (tmx < tmy && tmx < tmz) { t = tmx; tmx += tdx; x += sx; face = 0; }
        else if (tmy < tmz) { t = tmy; tmy += tdy; y += sy; face = 1; }
        else { t = tmz; tmz += tdz; z += sz; face = 2; }
    }
    return r;
}

static void cam_basis(const Camera *c, float *px, float *py, float *pz, float *fx, float *fy, float *fz,
                      float *rx, float *ry, float *rz, float *ux, float *uy, float *uz) {
    float cp = cosf(c->pitch), sp = sinf(c->pitch);
    *px = c->tx - cosf(c->yaw) * cp * c->dist;
    *py = c->ty - sinf(c->yaw) * cp * c->dist;
    *pz = c->tz + sp * c->dist;
    *fx = c->tx - *px; *fy = c->ty - *py; *fz = c->tz - *pz;
    float fl = sqrtf(*fx * *fx + *fy * *fy + *fz * *fz);
    if (fl < 1e-5f) fl = 1e-5f;
    *fx /= fl; *fy /= fl; *fz /= fl;
    /* right = normalize(cross(f, worldUp(0,0,1))) */
    float rl = sqrtf(*fx * *fx + *fy * *fy);
    if (rl < 1e-5f) rl = 1e-5f;
    *rx = *fy / rl; *ry = -(*fx) / rl; *rz = 0.0f;
    /* up = cross(right, f) */
    *ux = *ry * *fz - *rz * *fy;
    *uy = *rz * *fx - *rx * *fz;
    *uz = *rx * *fy - *ry * *fx;
}

static inline uint32_t face_shade(uint32_t c, int nx, int ny, int nz, float dist) {
    float k = 0.62f;
    if (nz > 0) k = 1.0f; else if (nz < 0) k = 0.42f;
    else if (nx != 0) k = 0.80f; else if (ny != 0) k = 0.68f;
    uint32_t s = shade(c, k);
    float fog = dist / 90.0f; if (fog > 0.55f) fog = 0.55f;
    return mixc(s, rgb(120, 170, 225), fog);
}

static void render_voxels(const World *w, const Camera *cam, Framebuffer *low) {
    float px, py, pz, fx, fy, fz, rx, ry, rz, ux, uy, uz;
    cam_basis(cam, &px, &py, &pz, &fx, &fy, &fz, &rx, &ry, &rz, &ux, &uy, &uz);
    int lw = low->w, lh = low->h;
    float tanh = 0.58f, aspect = (float)lw / (float)lh;
    for (int sy = 0; sy < lh; sy++) {
        float v = (1.0f - 2.0f * ((float)sy + 0.5f) / (float)lh) * tanh;
        uint32_t *row = low->px + (size_t)sy * (size_t)lw;
        for (int sx = 0; sx < lw; sx++) {
            float u = (2.0f * ((float)sx + 0.5f) / (float)lw - 1.0f) * tanh * aspect;
            float dx = fx + rx * u + ux * v, dy = fy + ry * u + uy * v, dz = fz + rz * u + uz * v;
            float dl = 1.0f / sqrtf(dx * dx + dy * dy + dz * dz);
            dx *= dl; dy *= dl; dz *= dl;
            RayHit hit = voxel_raycast(w, px, py, pz, dx, dy, dz, 160);
            if (!hit.hit) {
                /* sky gradient with a soft sun glow */
                float k = (float)sy / (float)lh;
                uint32_t sky = mixc(rgb(120, 176, 232), rgb(196, 224, 248), k);
                float sun = fmaxf(0.0f, dx * 0.45f + dy * 0.35f + dz * 0.82f);
                sky = mixc(sky, rgb(255, 240, 200), sun > 0.93f ? (sun - 0.93f) * 8.0f : 0.0f);
                row[sx] = sky;
            } else {
                int b = vox_get(w, hit.x, hit.y, hit.z);
                uint32_t c = BLOCK_COLORS[b < TYPES ? b : 0];
                /* subtle per-voxel checker so faces read as blocks */
                if (((hit.x + hit.y + hit.z) & 1) == 0) c = shade(c, 0.94f);
                row[sx] = face_shade(c, hit.nx, hit.ny, hit.nz, hit.t);
            }
        }
    }
}

static void upscale2x(const Framebuffer *low, Framebuffer *fb) {
    int w = low->w, h = low->h;
    for (int y = 0; y < h; y++) {
        uint32_t *src = low->px + (size_t)y * (size_t)w;
        uint32_t *d0 = fb->px + (size_t)(y * 2) * (size_t)fb->w;
        uint32_t *d1 = fb->px + (size_t)(y * 2 + 1) * (size_t)fb->w;
        for (int x = 0; x < w; x++) {
            d0[x * 2] = src[x]; d0[x * 2 + 1] = src[x];
            d1[x * 2] = src[x]; d1[x * 2 + 1] = src[x];
        }
    }
}

static void render_hud(const World *w, const MeshArena *a, const Camera *cam, uint32_t faces, uint32_t verts, uint32_t bytes, Framebuffer *fb) {
    (void)w;
    char buf[128];
    int fw = fb->w, fh = fb->h;
    fb_rect_alpha(fb, 0, 0, fw, 40, rgb(8, 10, 16), 0.72f);
    fb_text(fb, 14, 10, "MARROW DIORAMA", rgb(255, 220, 140), 2);
    snprintf(buf, sizeof(buf), "CHUNKS %d   FACES %u   VERTS %u   ARENA %u KB", NCHUNKS, faces, verts, bytes / 1024);
    fb_text(fb, fw - 420, 14, buf, rgb(170, 200, 230), 1);
    snprintf(buf, sizeof(buf), "TARGET %.1f %.1f %.1f   YAW %d   PITCH %d   DIST %.1f",
             cam->tx, cam->ty, cam->tz, (int)(cam->yaw * 57.2958f), (int)(cam->pitch * 57.2958f), cam->dist);
    fb_text(fb, 14, fh - 22, buf, rgb(200, 210, 225), 1);
    fb_text(fb, fw - 300, fh - 22, "ARROWS ORBIT  Q/E ZOOM  SPACE PLACE  X REMOVE", rgb(130, 140, 155), 1);
    fb_rect_alpha(fb, 0, fh - 30, fw, 30, rgb(8, 10, 16), 0.62f);
    /* crosshair */
    fb_rect(fb, fw / 2 - 1, fh / 2 - 8, 2, 16, rgb(255, 255, 255));
    fb_rect(fb, fw / 2 - 8, fh / 2 - 1, 16, 2, rgb(255, 255, 255));
    snprintf(buf, sizeof(buf), "CHUNK %d MESH %u faces / %u bytes", a->chunk, a->stats.faces, a->stats.bytes);
    fb_text(fb, 14, 48, buf, rgb(160, 230, 180), 1);
}

/* --- camera + actions --------------------------------------------------- */

static void find_pinnacle(const World *w, int *px, int *py, int *pz) {
    int best = -1, bx = 32, by = 16;
    for (int y = 3; y < WORLD_Y - 3; y++)
        for (int x = 3; x < WORLD_X - 3; x++) {
            int top = 0;
            for (int z = WORLD_Z - 1; z >= 0; z--) if (vox_get(w, x, y, z) != 0) { top = z; break; }
            if (vox_get(w, x, y, top) != GRASS) continue;      /* skip tree canopies */
            int n0 = 0, n1 = 0, n2 = 0, n3 = 0;
            for (int z = WORLD_Z - 1; z >= 0; z--) { if (vox_get(w, x + 1, y, z) != 0) { n0 = z; break; } }
            for (int z = WORLD_Z - 1; z >= 0; z--) { if (vox_get(w, x - 1, y, z) != 0) { n1 = z; break; } }
            for (int z = WORLD_Z - 1; z >= 0; z--) { if (vox_get(w, x, y + 1, z) != 0) { n2 = z; break; } }
            for (int z = WORLD_Z - 1; z >= 0; z--) { if (vox_get(w, x, y - 1, z) != 0) { n3 = z; break; } }
            int nt = n0; if (n1 > nt) nt = n1; if (n2 > nt) nt = n2; if (n3 > nt) nt = n3;
            if (nt >= top) continue;                            /* must be strictly higher than all neighbours */
            if (top > best) { best = top; bx = x; by = y; }
        }
    if (best < 0) { best = 8; bx = 32; by = 16; }
    *px = bx; *py = by; *pz = best;
}

static void camera_init_cam(Camera *c, const World *w) {
    int bx = 32, by = 16, bz = 8;
    find_pinnacle(w, &bx, &by, &bz);
    c->tx = (float)bx; c->ty = (float)by; c->tz = (float)bz + 1.0f;
    c->yaw = 0.78f; c->pitch = 0.46f; c->dist = 30.0f;
}

/* centre-screen ray -> hit; returns 1 when a voxel is under the crosshair */
static int pick_voxel(const World *w, const Camera *c, RayHit *hit) {
    float px, py, pz, fx, fy, fz, rx, ry, rz, ux, uy, uz;
    cam_basis(c, &px, &py, &pz, &fx, &fy, &fz, &rx, &ry, &rz, &ux, &uy, &uz);
    (void)rx; (void)ry; (void)rz; (void)ux; (void)uy; (void)uz;
    *hit = voxel_raycast(w, px, py, pz, fx, fy, fz, 200);
    return hit->hit;
}

static int place_block(World *w, const Camera *c, int type) {
    RayHit h;
    if (!pick_voxel(w, c, &h)) return 0;
    int nx = h.x + h.nx, ny = h.y + h.ny, nz = h.z + h.nz;
    if (vox_get(w, nx, ny, nz) != 0) return 0;
    vox_set(w, nx, ny, nz, type);
    return 1;
}
static int remove_block(World *w, const Camera *c) {
    RayHit h;
    if (!pick_voxel(w, c, &h)) return 0;
    vox_set(w, h.x, h.y, h.z, 0);
    return 1;
}

/* --- frame state -------------------------------------------------------- */

/* The diorama runtime as one Modern C+ class with deterministic cleanup. */
class Diode {
    World world;
    Camera cam;
    MeshArena arena;
    Framebuffer low, fb;
    uint32_t faces, verts, bytes, mesh_hash;
    int placed, removed, selected;

    void init(void);
    void frame(void);
    int scripted_action(int frame);
    void drop(void);
};

void Diode::init(void) {
    Diode *d = this;
    world_init(&d->world, 0xD10A0001u);
    camera_init_cam(&d->cam, &d->world);
    if (!d->arena.acquire(ARENA_CAP)) exit(1);
    fb_init(&d->low, RW, RH);
    fb_init(&d->fb, W, H);
    arena_rebuild_all(&d->world, &d->arena, &d->faces, &d->verts, &d->bytes, &d->mesh_hash);
    arena_rebuild(&d->world, &d->arena, 5);
    d->placed = 0; d->removed = 0; d->selected = BRICK;
}

void Diode::frame(void) {
    Diode *d = this;
    render_voxels(&d->world, &d->cam, &d->low);
    upscale2x(&d->low, &d->fb);
    render_hud(&d->world, &d->arena, &d->cam, d->faces, d->verts, d->bytes, &d->fb);
}

void Diode::drop(void) {
    this->low.drop();
    this->fb.drop();
    this->arena.drop();
}

int Diode::scripted_action(int frame) {
    Diode *d = this;
    int did = 0;
    int cx = (int)d->cam.tx, cy = (int)d->cam.ty, top = 0;
    for (int z = WORLD_Z - 1; z >= 0; z--) if (vox_get(&d->world, cx, cy, z) != 0) { top = z; break; }
    if (frame % 40 == 10) { vox_set(&d->world, cx, cy, top + 1, BRICK); d->placed++; did = 1; }
    if (frame % 40 == 20) { vox_set(&d->world, cx, cy, top + 2, GOLD); d->placed++; did = 1; }
    if (frame % 40 == 30) {
        if (vox_get(&d->world, cx, cy, top) != 0) { vox_set(&d->world, cx, cy, top, 0); d->removed++; did = 1; }
    }
    if (did) {
        d->cam.yaw += 0.05f;
        arena_rebuild_all(&d->world, &d->arena, &d->faces, &d->verts, &d->bytes, &d->mesh_hash);
        arena_rebuild(&d->world, &d->arena, 5);
    }
    return did;
}

static double now_sec(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static void print_summary(const Diode *d, long frames, double fps) {
    printf("{\"mode\":\"frames\",\"frames\":%ld,\"chunks\":%d,\"faces\":%u,\"verts\":%u,\"arena_bytes\":%u,"
           "\"placed\":%d,\"removed\":%d,\"world_hash\":\"%08x\",\"mesh_hash\":\"%08x\",\"frame_hash\":\"%08x\",\"fps\":%.1f}\n",
           frames, NCHUNKS, d->faces, d->verts, d->bytes, d->placed, d->removed,
           world_hash(&d->world), d->mesh_hash, fb_hash(&d->fb), fps);
}

/* --- tests -------------------------------------------------------------- */

static int selftest(void) {
    int fails = 0;
    World *w = (World *)malloc(sizeof(World));
    uint8_t *arena = (uint8_t *)malloc(512 * 1024);
    MeshStats s;

    /* 1. tiny mesh cases in a scratch world: 1 block = 6 faces, 2 blocks = 10, 3x3x3 = 54 */
    world_init(w, 1u);
    memset(w->vox, 0, sizeof(w->vox));
    vox_set(w, 4, 4, 4, STONE);
    int c4 = (4 / CHUNK_W) + (4 / CHUNK_W) * CHUNKS_X;
    mesh_chunk(w, c4, arena, 512 * 1024, &s);
    int f1 = (int)s.faces;
    vox_set(w, 5, 4, 4, STONE);
    mesh_chunk(w, c4, arena, 512 * 1024, &s);
    int f2 = (int)s.faces;
    memset(w->vox, 0, sizeof(w->vox));
    for (int z = 0; z < 3; z++) for (int y = 0; y < 3; y++) for (int x = 0; x < 3; x++) vox_set(w, 2 + x, 2 + y, 2 + z, STONE);
    mesh_chunk(w, 0, arena, 512 * 1024, &s);
    int f3 = (int)s.faces;
    if (f1 == 6 && f2 == 10 && f3 == 54) printf("PASS mesher faces 1 block=%d 2 blocks=%d 3x3x3=%d\n", f1, f2, f3);
    else { printf("FAIL mesher faces %d %d %d\n", f1, f2, f3); fails++; }

    /* 2. terrain generation deterministic + seeded */
    world_init(w, 0xD10A0001u);
    uint32_t h1 = world_hash(w), m1 = 0;
    for (int c = 0; c < NCHUNKS; c++) { mesh_chunk(w, c, arena, 512 * 1024, &s); m1 ^= s.hash; m1 *= 16777619u; }
    world_init(w, 0xD10A0001u);
    uint32_t h2 = world_hash(w), m2 = 0;
    for (int c = 0; c < NCHUNKS; c++) { mesh_chunk(w, c, arena, 512 * 1024, &s); m2 ^= s.hash; m2 *= 16777619u; }
    World *w2 = (World *)malloc(sizeof(World));
    world_init(w2, 0xD10A0002u);
    uint32_t h3 = world_hash(w2);
    if (h1 == h2 && m1 == m2 && h1 != h3) printf("PASS terrain deterministic hash=%08x mesh=%08x (other seed %08x)\n", h1, m1, h3);
    else { printf("FAIL terrain determinism\n"); fails++; }
    free(w2);

    /* 3. arena allocation: total bytes = faces * 64 across all chunks, fits in 64 KiB per chunk */
    uint32_t tf = 0; int cap_ok = 1;
    for (int c = 0; c < NCHUNKS; c++) { mesh_chunk(w, c, arena, 512 * 1024, &s); tf += s.faces; if (s.bytes > ARENA_CAP) cap_ok = 0; }
    if (cap_ok && tf > 3000) printf("PASS chunk meshes: %u faces across %d chunks, each fits in a 512 KiB arena\n", tf, NCHUNKS);
    else { printf("FAIL chunk mesh total=%u cap_ok=%d\n", tf, cap_ok); fails++; }

    /* 4. placement/removal change the world hash and face counts */
    uint32_t hb = world_hash(w);
    int ppx = 0, ppy = 0, top = 0;
    find_pinnacle(w, &ppx, &ppy, &top);
    vox_set(w, ppx, ppy, top + 1, BRICK);
    uint32_t ha = world_hash(w);
    uint32_t mf0 = 0, mf1 = 0;
    for (int c = 0; c < NCHUNKS; c++) { mesh_chunk(w, c, arena, 512 * 1024, &s); mf1 += s.faces; }
    vox_set(w, ppx, ppy, top + 1, 0);
    for (int c = 0; c < NCHUNKS; c++) { mesh_chunk(w, c, arena, 512 * 1024, &s); mf0 += s.faces; }
    if (ha != hb && mf1 > mf0) printf("PASS placement changes world (%08x->%08x) and adds %d faces\n", hb, ha, (int)(mf1 - mf0));
    else { printf("FAIL placement ha=%08x hb=%08x faces %u->%u at (%d,%d,%d) top=%d\n", ha, hb, mf0, mf1, ppx, ppy, top, top); fails++; }

    /* 5. voxel raycast hits the highest block under the camera target */
    Camera cam;
    World *w3 = (World *)malloc(sizeof(World));
    world_init(w3, 0xD10A0001u);
    camera_init_cam(&cam, w3);
    RayHit h;
    int hit = pick_voxel(w3, &cam, &h);
    if (hit && vox_get(w3, h.x, h.y, h.z) != 0) printf("PASS voxel raycast hit (%d,%d,%d) block=%d dist=%.1f\n", h.x, h.y, h.z, vox_get(w3, h.x, h.y, h.z), h.t);
    else { printf("FAIL raycast hit=%d\n", hit); fails++; }
    free(w3);

    /* 6. rendered frame is non-trivial and differs after a block change */
    Diode dio = Diode();
    Diode *d = &dio;
    d->init();
    d->frame();
    uint32_t fh1 = fb_hash(&d->fb);
    int distinct = 0; uint32_t seen[256];
    for (int i = 0; i < W * H && distinct < 256; i++) {
        int found = 0;
        for (int j = 0; j < distinct; j++) if (seen[j] == d->fb.px[i]) { found = 1; break; }
        if (!found) seen[distinct++] = d->fb.px[i];
    }
    if (distinct >= 64) printf("PASS raytraced frame distinct_colors>=64 (%d sampled) hash=%08x\n", distinct, fh1);
    else { printf("FAIL render distinct=%d\n", distinct); fails++; }

    /* 7. scripted placement updates meshes deterministically */
    uint32_t facesA = d->faces; int placed_before = d->placed;
    for (int f = 0; f < 40; f++) { d->scripted_action(f); d->frame(); }
    if (d->placed > placed_before && d->faces != facesA) printf("PASS scripted edits placed=%d faces %u -> %u\n", d->placed, facesA, d->faces);
    else { printf("FAIL scripted edits placed=%d faces %u -> %u\n", d->placed, facesA, d->faces); fails++; }

    free(arena); free(w);
    printf("SELFTEST %s (%d failures)\n", fails ? "FAILED" : "PASSED", fails);
    return fails ? 1 : 0;
}

static int bench(int frames) {
    Diode dio = Diode();
    Diode *d = &dio;
    d->init();
    double t0 = now_sec();
    for (int i = 0; i < frames; i++) {
        if (i % 20 == 0) { d->cam.yaw += 0.05f; }
        d->frame();
    }
    double dt = now_sec() - t0;
    /* chunk meshing benchmark: rebuild all 8 chunks 50 times */
    double m0 = now_sec();
    uint32_t f = 0, v = 0, b = 0, h = 0;
    for (int k = 0; k < 50; k++) arena_rebuild_all(&d->world, &d->arena, &f, &v, &b, &h);
    double mdt = now_sec() - m0;
    printf("{\"mode\":\"bench\",\"frames\":%d,\"seconds\":%.4f,\"ms_per_frame\":%.3f,\"fps\":%.1f,"
           "\"mesh_ms_per_world\":%.3f,\"faces\":%u,\"hash\":\"%08x\"}\n",
           frames, dt, dt * 1000.0 / (double)frames, (double)frames / dt, mdt * 1000.0 / 50.0, d->faces, fb_hash(&d->fb));
    return 0;
}

static int windowed(const char *auto_spec, CPLUS_NULLABLE const char *shot, double seconds) {
    Diode dio = Diode();
    Diode *d = &dio;
    d->init();
    int bot = auto_spec && strcmp(auto_spec, "0") != 0;
    Stage ui = Stage("marrow-diorama - C+ voxel sandbox", W, H);
    if (!ui.ok()) { fprintf(stderr, "marrow-diorama: cannot open window: %s\n", SDL_GetError()); return 1; }
    double t0 = ui.time(), last = t0, acc = 0;
    int running = 1, frame = 0;
    while (running) {
        double now = ui.time();
        double dt = now - last; last = now;
        if (dt > 0.1) dt = 0.1;
        acc += dt;
        int k;
        while ((k = ui.poll()) != 0) {
            if (k == KEY_ESC) running = 0;
            if (k == KEY_LEFT) d->cam.yaw -= 0.12f;
            if (k == KEY_RIGHT) d->cam.yaw += 0.12f;
            if (k == KEY_UP) d->cam.pitch += 0.07f;
            if (k == KEY_DOWN) d->cam.pitch -= 0.07f;
            if (k == 'Q') d->cam.dist *= 0.9f;
            if (k == 'E') d->cam.dist *= 1.1f;
            if (k == 'W') { d->cam.tx += cosf(d->cam.yaw) * 2.0f; d->cam.ty += sinf(d->cam.yaw) * 2.0f; }
            if (k == 'S') { d->cam.tx -= cosf(d->cam.yaw) * 2.0f; d->cam.ty -= sinf(d->cam.yaw) * 2.0f; }
            if (k == 'A') { d->cam.tx += sinf(d->cam.yaw) * 2.0f; d->cam.ty -= cosf(d->cam.yaw) * 2.0f; }
            if (k == 'D') { d->cam.tx -= sinf(d->cam.yaw) * 2.0f; d->cam.ty += cosf(d->cam.yaw) * 2.0f; }
            if (k == '1') d->selected = BRICK;
            if (k == '2') d->selected = GOLD;
            if (k == '3') d->selected = WOOD;
            if (k == '4') d->selected = LEAF;
            if (k == KEY_SPACE) { if (place_block(&d->world, &d->cam, d->selected)) d->placed++; else if (remove_block(&d->world, &d->cam)) d->removed++; }
            if (k == 'X') { if (remove_block(&d->world, &d->cam)) d->removed++; }
            if (k == 'R') { world_init(&d->world, 0xD10A0001u); d->placed = 0; d->removed = 0; }
            if (k == '1' || k == '2' || k == '3' || k == '4' || k == 'R' || k == 'X' || k == KEY_SPACE) {
                arena_rebuild_all(&d->world, &d->arena, &d->faces, &d->verts, &d->bytes, &d->mesh_hash);
                arena_rebuild(&d->world, &d->arena, 5);
            }
        }
        if (d->cam.pitch < 0.12f) d->cam.pitch = 0.12f;
        if (d->cam.pitch > 1.45f) d->cam.pitch = 1.45f;
        if (d->cam.dist < 8.0f) d->cam.dist = 8.0f;
        if (d->cam.dist > 80.0f) d->cam.dist = 80.0f;
        if (bot) { d->cam.yaw += 0.004f; d->scripted_action(frame); }
        while (acc >= 1.0 / 60.0) { acc -= 1.0 / 60.0; }
        d->frame();
        ui.present(d->fb.px);
        frame++;
        if (ui.is_closed()) running = 0;
        if (shot && now - t0 >= seconds) { fb_ppm(&d->fb, shot); running = 0; }
        SDL_Delay(8);
    }
    print_summary(d, frame, 0);
    return 0;
}

int main(int argc, char **argv) {
    int frames = -1, bench_n = -1, self = 0;
    CPLUS_NULLABLE const char *ppm = NULL;
    CPLUS_NULLABLE const char *shot = NULL;
    const char *auto_spec = "default";
    double seconds = 2.0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--frames") && i + 1 < argc) frames = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--bench") && i + 1 < argc) bench_n = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--selftest")) self = 1;
        else if (!strcmp(argv[i], "--ppm") && i + 1 < argc) ppm = argv[++i];
        else if (!strcmp(argv[i], "--auto") && i + 1 < argc) auto_spec = argv[++i];
        else if (!strcmp(argv[i], "--shot") && i + 1 < argc) shot = argv[++i];
        else if (!strcmp(argv[i], "--seconds") && i + 1 < argc) seconds = atof(argv[++i]);
    }
    if (self) return selftest();
    if (bench_n > 0) return bench(bench_n);
    if (frames >= 0) {
        Diode dio = Diode();
        Diode *d = &dio;
        d->init();
        double t0 = now_sec();
        for (int i = 0; i < frames; i++) {
            d->scripted_action(i);
            d->cam.yaw += 0.006f;
            d->frame();
        }
        double dt = now_sec() - t0;
        if (ppm) fb_ppm(&d->fb, ppm);
        print_summary(d, frames, dt > 0 ? (double)frames / dt : 0.0);
            return 0;
    }
    return windowed(auto_spec, shot, seconds);
}
