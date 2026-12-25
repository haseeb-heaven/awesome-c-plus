/*
 * flock_core.h — the boids simulation core shared by the native build and the
 * optional WebAssembly target: an arena-carved spatial hash grid (cell size
 * 32, 40x25 cells covering the 1280x800 toroidal world) and the three boid
 * rules (separation, alignment, cohesion). No libc allocation; the arena is a
 * caller-provided buffer that is reset every frame.
 */
#ifndef FLOCK_CORE_H
#define FLOCK_CORE_H
#include <stdint.h>
#include <stddef.h>
#ifdef __wasm__
void *memset(void *dst, int c, size_t n);
#else
#include <string.h>
#endif

#define MAX_BOIDS 8192
#define WORLD_W 1280.0f
#define WORLD_H 800.0f
#define CELL_SIZE 32.0f
#define GRID_W 40
#define GRID_H 25
#define NCELLS (GRID_W * GRID_H)
#define PERCEPT 28.0f
#define SEP_R 12.0f
#define ARENA_CAP (1024 * 1024)
#define FLOCK_PI 3.14159265f

#define W_SEP 1.55f
#define W_ALI 0.85f
#define W_COH 0.50f
#define MAX_ACC 90.0f
#define MIN_SPD 38.0f
#define MAX_SPD 88.0f

#ifdef __wasm__
static inline float fc_sqrt(float x) { return __builtin_sqrtf(x); }
static inline float fc_cos(float x) {
    /* range reduce to [-pi, pi], then a 7-term Taylor series */
    while (x > FLOCK_PI) x -= 2.0f * FLOCK_PI;
    while (x < -FLOCK_PI) x += 2.0f * FLOCK_PI;
    float x2 = x * x;
    float t = 1.0f;
    float s = t;
    t *= -x2 / 2.0f; s += t;
    t *= -x2 / 12.0f; s += t;
    t *= -x2 / 30.0f; s += t;
    t *= -x2 / 56.0f; s += t;
    t *= -x2 / 90.0f; s += t;
    t *= -x2 / 132.0f; s += t;
    return s;
}
static inline float fc_sin(float x) { return fc_cos(x - FLOCK_PI * 0.5f); }
#else
static inline float fc_sqrt(float x) { return __builtin_sqrtf(x); }
static inline float fc_cos(float x) {
    while (x > FLOCK_PI) x -= 2.0f * FLOCK_PI;
    while (x < -FLOCK_PI) x += 2.0f * FLOCK_PI;
    float x2 = x * x;
    float t = 1.0f;
    float s = t;
    t *= -x2 / 2.0f; s += t;
    t *= -x2 / 12.0f; s += t;
    t *= -x2 / 30.0f; s += t;
    t *= -x2 / 56.0f; s += t;
    t *= -x2 / 90.0f; s += t;
    t *= -x2 / 132.0f; s += t;
    return s;
}
static inline float fc_sin(float x) { return fc_cos(x - FLOCK_PI * 0.5f); }
#endif

typedef struct {
    uint8_t *base;
    size_t cap, used, peak;
    int allocs;
} Arena;

static inline void arena_attach(Arena *a, uint8_t *buf, size_t cap) {
    a->base = buf; a->cap = cap; a->used = 0; a->peak = 0; a->allocs = 0;
}
static inline void arena_reset(Arena *a) { a->used = 0; a->allocs = 0; }
static inline void *arena_alloc(Arena *a, size_t bytes, size_t align) {
    size_t off = (a->used + align - 1) & ~(align - 1);
    if (off + bytes > a->cap) return NULL;
    void *p = a->base + off;
    a->used = off + bytes;
    if (a->used > a->peak) a->peak = a->used;
    a->allocs++;
    return p;
}

typedef struct {
    int *count;
    int *start;
    int *cursor;
    int *items;
} Grid;

typedef struct {
    int n;
    float px[MAX_BOIDS], py[MAX_BOIDS], vx[MAX_BOIDS], vy[MAX_BOIDS];
    uint32_t rng;
    uint64_t tick;
    uint32_t pair_checks;
    float avg_neighbors;
    float avg_speed;
} Flock;

static inline uint32_t frnd(Flock *f) {
    uint32_t x = f->rng;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    f->rng = x;
    return x;
}
static inline float frand(Flock *f) { return (float)(frnd(f) & 0xFFFF) / 65536.0f; }

static inline void flock_init(Flock *f, int n, uint32_t seed) {
    memset(f, 0, sizeof(*f));
    if (n < 16) n = 16;
    if (n > MAX_BOIDS) n = MAX_BOIDS;
    f->n = n; f->rng = seed ? seed : 0xC0FFEE11u;
    for (int i = 0; i < n; i++) {
        f->px[i] = frand(f) * WORLD_W;
        f->py[i] = frand(f) * WORLD_H;
        float a = frand(f) * 2.0f * FLOCK_PI;
        float sp = 35.0f + frand(f) * 30.0f;
        f->vx[i] = fc_cos(a) * sp;
        f->vy[i] = fc_sin(a) * sp;
    }
}

static inline int cell_of(float x, float y) {
    int cx = (int)(x / CELL_SIZE), cy = (int)(y / CELL_SIZE);
    if (cx < 0) cx = 0; if (cx >= GRID_W) cx = GRID_W - 1;
    if (cy < 0) cy = 0; if (cy >= GRID_H) cy = GRID_H - 1;
    return cy * GRID_W + cx;
}

static inline int grid_build(const Flock *f, Arena *a, Grid *g) {
    arena_reset(a);
    g->count = (int *)arena_alloc(a, NCELLS * sizeof(int), 8);
    g->start = (int *)arena_alloc(a, (NCELLS + 1) * sizeof(int), 8);
    g->cursor = (int *)arena_alloc(a, NCELLS * sizeof(int), 8);
    g->items = (int *)arena_alloc(a, (size_t)f->n * sizeof(int), 8);
    if (!g->count || !g->start || !g->cursor || !g->items) return 0;
    int *count = g->count, *start = g->start, *cursor = g->cursor, *items = g->items;
    for (int c = 0; c < NCELLS; c++) count[c] = 0;
    for (int i = 0; i < f->n; i++) count[cell_of(f->px[i], f->py[i])]++;
    int acc = 0;
    for (int c = 0; c < NCELLS; c++) { start[c] = acc; cursor[c] = acc; acc += count[c]; }
    start[NCELLS] = acc;
    for (int i = 0; i < f->n; i++) {
        int c = cell_of(f->px[i], f->py[i]);
        items[cursor[c]++] = i;
    }
    return 1;
}

static const int NX[9] = { -1, 0, 1, -1, 0, 1, -1, 0, 1 };
static const int NY[9] = { -1, -1, -1, 0, 0, 0, 1, 1, 1 };

static inline void flock_step(Flock *f, Arena *a, float dt, int naive) {
    /* local pointer views: the C+ bounds checker cannot prove extents on raw
     * pointers, so the inner neighbour loop stays at plain C cost. */
    float *px = f->px, *py = f->py, *vx = f->vx, *vy = f->vy;
    float ax[MAX_BOIDS], ay[MAX_BOIDS];
    float *axp = ax, *ayp = ay;
    uint32_t checks = 0;
    double nsum = 0;
    Grid g;
    int have_grid = naive ? 0 : grid_build(f, a, &g);
    if (naive) arena_reset(a);
    for (int i = 0; i < f->n; i++) {
        float bx = px[i], by = py[i], bvx = vx[i], bvy = vy[i];
        float sx = 0, sy = 0, alx = 0, aly = 0, cohx = 0, cohy = 0;
        int nb = 0;
        if (have_grid) {
            int cx = (int)(bx / CELL_SIZE), cy = (int)(by / CELL_SIZE);
            if (cx < 0) cx = 0; if (cx >= GRID_W) cx = GRID_W - 1;
            if (cy < 0) cy = 0; if (cy >= GRID_H) cy = GRID_H - 1;
            for (int k = 0; k < 9; k++) {
                int gx = cx + NX[k], gy = cy + NY[k];
                if (gx < 0) gx += GRID_W; if (gx >= GRID_W) gx -= GRID_W;
                if (gy < 0) gy += GRID_H; if (gy >= GRID_H) gy -= GRID_H;
                int c = gy * GRID_W + gx;
                int s0 = g.start[c], s1 = g.start[c + 1];
                int *items = g.items;
                for (int s = s0; s < s1; s++) {
                    int j = items[s];
                    if (j == i) continue;
                    float dx = px[j] - bx, dy = py[j] - by;
                    if (dx > WORLD_W * 0.5f) dx -= WORLD_W; if (dx < -WORLD_W * 0.5f) dx += WORLD_W;
                    if (dy > WORLD_H * 0.5f) dy -= WORLD_H; if (dy < -WORLD_H * 0.5f) dy += WORLD_H;
                    float d2 = dx * dx + dy * dy;
                    checks++;
                    if (d2 > PERCEPT * PERCEPT || d2 < 1e-6f) continue;
                    nb++;
                    alx += vx[j]; aly += vy[j];
                    cohx += dx; cohy += dy;
                    if (d2 < SEP_R * SEP_R) { float inv = 1.0f / d2; sx -= dx * inv; sy -= dy * inv; }
                }
            }
        } else {
            for (int j = 0; j < f->n; j++) {
                if (j == i) continue;
                float dx = px[j] - bx, dy = py[j] - by;
                if (dx > WORLD_W * 0.5f) dx -= WORLD_W; if (dx < -WORLD_W * 0.5f) dx += WORLD_W;
                if (dy > WORLD_H * 0.5f) dy -= WORLD_H; if (dy < -WORLD_H * 0.5f) dy += WORLD_H;
                float d2 = dx * dx + dy * dy;
                checks++;
                if (d2 > PERCEPT * PERCEPT || d2 < 1e-6f) continue;
                nb++;
                alx += vx[j]; aly += vy[j];
                cohx += dx; cohy += dy;
                if (d2 < SEP_R * SEP_R) { float inv = 1.0f / d2; sx -= dx * inv; sy -= dy * inv; }
            }
        }
        nsum += (double)nb;
        float accx = 0, accy = 0;
        if (nb > 0) {
            /* classic Reynolds steering: each rule wants MAX_SPD in its direction */
            float invn = 1.0f / (float)nb;
            float sl = fc_sqrt(sx * sx + sy * sy);
            if (sl > 1e-4f) {
                accx += (sx / sl * MAX_SPD - bvx) * W_SEP;
                accy += (sy / sl * MAX_SPD - bvy) * W_SEP;
            }
            float alx_ = alx * invn, aly_ = aly * invn;
            float al_ = fc_sqrt(alx_ * alx_ + aly_ * aly_);
            if (al_ > 1e-4f) {
                accx += (alx_ / al_ * MAX_SPD - bvx) * W_ALI;
                accy += (aly_ / al_ * MAX_SPD - bvy) * W_ALI;
            }
            float cox_ = cohx * invn, coy_ = cohy * invn;
            float cl = fc_sqrt(cox_ * cox_ + coy_ * coy_);
            if (cl > 1e-4f) {
                accx += (cox_ / cl * MAX_SPD - bvx) * W_COH;
                accy += (coy_ / cl * MAX_SPD - bvy) * W_COH;
            }
        }
        float al = fc_sqrt(accx * accx + accy * accy);
        if (al > MAX_ACC) { accx = accx / al * MAX_ACC; accy = accy / al * MAX_ACC; }
        axp[i] = accx; ayp[i] = accy;
    }
    double vsum = 0;
    for (int i = 0; i < f->n; i++) {
        float nvx = vx[i] + axp[i] * dt, nvy = vy[i] + ayp[i] * dt;
        float sp = fc_sqrt(nvx * nvx + nvy * nvy);
        if (sp > MAX_SPD) { nvx = nvx / sp * MAX_SPD; nvy = nvy / sp * MAX_SPD; sp = MAX_SPD; }
        if (sp < MIN_SPD && sp > 1e-4f) { nvx = nvx / sp * MIN_SPD; nvy = nvy / sp * MIN_SPD; sp = MIN_SPD; }
        if (sp <= 1e-4f) { nvx = MIN_SPD; nvy = 0; sp = MIN_SPD; }
        vx[i] = nvx; vy[i] = nvy; vsum += sp;
        float nx = px[i] + nvx * dt, ny = py[i] + nvy * dt;
        if (nx < 0) nx += WORLD_W; if (nx >= WORLD_W) nx -= WORLD_W;
        if (ny < 0) ny += WORLD_H; if (ny >= WORLD_H) ny -= WORLD_H;
        px[i] = nx; py[i] = ny;
    }
    f->pair_checks = checks;
    f->avg_neighbors = (float)(nsum / (double)f->n);
    f->avg_speed = (float)(vsum / (double)f->n);
    f->tick++;
}

static inline uint32_t flock_state_hash(const Flock *f) {
    uint32_t h = 2166136261u;
    for (int i = 0; i < f->n; i++) {
        h ^= (uint32_t)(int32_t)(f->px[i] * 16.0f); h *= 16777619u;
        h ^= (uint32_t)(int32_t)(f->py[i] * 16.0f); h *= 16777619u;
        h ^= (uint32_t)(int32_t)(f->vx[i] * 16.0f); h *= 16777619u;
        h ^= (uint32_t)(int32_t)(f->vy[i] * 16.0f); h *= 16777619u;
    }
    return h;
}
#endif
