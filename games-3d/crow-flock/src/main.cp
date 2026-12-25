/*
 * crow-flock — boids flock simulation in C+ with a spatial hash grid carved
 * from a reusable per-frame bump arena.
 *
 * Every frame the arena is reset and the grid (cell counts, prefix-summed
 * bucket starts, write cursors and the boid index list) is allocated from it,
 * then boids are counting-sorted into cells and each boid only inspects its
 * 3x3 cell neighbourhood. A --naive mode runs the O(N^2) reference for
 * comparison, and --selftest asserts that the grid result matches brute force.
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
#include "flock_core.h"
#define PI FLOCK_PI

static void arena_init_heap(Arena *a, size_t cap) {
    uint8_t *buf = (uint8_t *)malloc(cap);
    if (!buf) exit(1);
    arena_attach(a, buf, cap);
}

/* RAII owner for the simulation state; flock_core.h itself stays C/WASM-clean. */
class FlockBuf {
    Flock *flock;

    FlockBuf(void) {
        this->flock = (Flock *)malloc(sizeof(Flock));
        if (this->flock == NULL) exit(1);
    }
    void drop(void) {
        if (this->flock != NULL) {
            free(this->flock);
            this->flock = NULL;
        }
    }
};

/* --- rendering --------------------------------------------------------- */

static inline uint32_t heading_color(float ang) {
    float h = (ang + PI) / (2.0f * PI);        /* 0..1 */
    float r = fabsf(h * 6.0f - 3.0f) - 1.0f;
    float g = 2.0f - fabsf(h * 6.0f - 2.0f);
    float b = 2.0f - fabsf(h * 6.0f - 4.0f);
    int ri = (int)((r < 0 ? 0 : (r > 1 ? 1 : r)) * 180.0f + 60.0f);
    int gi = (int)((g < 0 ? 0 : (g > 1 ? 1 : g)) * 190.0f + 50.0f);
    int bi = (int)((b < 0 ? 0 : (b > 1 ? 1 : b)) * 200.0f + 55.0f);
    return rgb(ri, gi, bi);
}

static void render_flock(const Flock *f, Framebuffer *fb, int show_grid, double fps) {
    int w = fb->w, h = fb->h;
    for (int y = 0; y < h; y++) {
        uint32_t c = mixc(rgb(8, 10, 22), rgb(20, 26, 48), (float)y / (float)h);
        uint32_t *row = fb->px + (size_t)y * (size_t)w;
        for (int x = 0; x < w; x++) row[x] = c;
    }
    float sx = (float)w / WORLD_W, sy = (float)h / WORLD_H;
    if (show_grid) {
        for (int gx = 0; gx <= GRID_W; gx++) {
            int x = (int)(gx * CELL_SIZE * sx);
            for (int y = 0; y < h; y += 2) fb_px(fb, x, y, rgb(34, 44, 74));
        }
        for (int gy = 0; gy <= GRID_H; gy++) {
            int y = (int)(gy * CELL_SIZE * sy);
            for (int x = 0; x < w; x += 2) fb_px(fb, x, y, rgb(34, 44, 74));
        }
    }
    for (int i = 0; i < f->n; i++) {
        float x = f->px[i] * sx, y = f->py[i] * sy;
        float vx = f->vx[i], vy = f->vy[i];
        float sp = sqrtf(vx * vx + vy * vy);
        if (sp < 1e-3f) sp = 1e-3f;
        float ux = vx / sp, uy = vy / sp;
        float len = 4.5f + sp * 0.045f;
        uint32_t c = heading_color(atan2f(vy, vx));
        float nx = x + ux * len, ny = y + uy * len;
        float lx = x - ux * len * 0.6f - uy * len * 0.42f, ly = y - uy * len * 0.6f + ux * len * 0.42f;
        float rx = x - ux * len * 0.6f + uy * len * 0.42f, ry = y - uy * len * 0.6f - ux * len * 0.42f;
        fb_tri(fb, nx, ny, lx, ly, rx, ry, c);
    }
    char buf[128];
    fb_rect_alpha(fb, 0, 0, w, 38, rgb(6, 8, 16), 0.74f);
    fb_text(fb, 14, 10, "CROW FLOCK", rgb(150, 220, 255), 2);
    snprintf(buf, sizeof(buf), "BOIDS %d   AVG SPEED %.1f   AVG NEIGHBORS %.1f   PAIR CHECKS %u/FRAME",
             f->n, f->avg_speed, f->avg_neighbors, f->pair_checks);
    fb_text(fb, 250, 13, buf, rgb(190, 210, 235), 1);
    fb_rect_alpha(fb, 0, h - 30, w, 30, rgb(6, 8, 16), 0.7f);
    snprintf(buf, sizeof(buf), "TICK %llu   FPS %.1f", (unsigned long long)f->tick, fps);
    fb_text(fb, 14, h - 21, buf, rgb(170, 190, 220), 1);
    fb_text(fb, w - 380, h - 21, "G GRID  PAUSE SPACE  R RESET  ESC QUIT", rgb(120, 135, 155), 1);
}

static double now_sec(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static void print_summary(const Flock *f, const Arena *a, const Framebuffer *fb, long frames, double fps) {
    printf("{\"mode\":\"frames\",\"frames\":%ld,\"boids\":%d,\"avg_speed\":%.2f,\"avg_neighbors\":%.2f,"
           "\"pair_checks_per_frame\":%u,\"arena_used\":%zu,\"arena_peak\":%zu,\"arena_allocs\":%d,"
           "\"state_hash\":\"%08x\",\"frame_hash\":\"%08x\",\"fps\":%.1f}\n",
           frames, f->n, f->avg_speed, f->avg_neighbors, f->pair_checks, a->used, a->peak, a->allocs,
           flock_state_hash(f), fb_hash(fb), fps);
}

/* --- selftest ---------------------------------------------------------- */

/* Brute-force neighbour count for boid i, used as ground truth for the grid. */
static int brute_neighbors(const Flock *f, int i) {
    int nb = 0;
    for (int j = 0; j < f->n; j++) {
        if (j == i) continue;
        float dx = f->px[j] - f->px[i], dy = f->py[j] - f->py[i];
        if (dx > WORLD_W * 0.5f) dx -= WORLD_W; if (dx < -WORLD_W * 0.5f) dx += WORLD_W;
        if (dy > WORLD_H * 0.5f) dy -= WORLD_H; if (dy < -WORLD_H * 0.5f) dy += WORLD_H;
        if (dx * dx + dy * dy <= PERCEPT * PERCEPT) nb++;
    }
    return nb;
}

static int selftest(void) {
    int fails = 0;
    FlockBuf fbuf = FlockBuf();
    Flock *f = fbuf.flock;
    Arena arena; arena_init_heap(&arena, ARENA_CAP);
    Framebuffer fb; fb_init(&fb, W, H);

    /* 1. grid build: every boid appears exactly once, cells match positions */
    flock_init(f, 300, 42u);
    Grid g;
    int ok = grid_build(f, &arena, &g);
    int seen[MAX_BOIDS]; for (int i = 0; i < f->n; i++) seen[i] = 0;
    int misplaced = 0;
    for (int c = 0; c < NCELLS; c++)
        for (int s = g.start[c]; s < g.start[c + 1]; s++) {
            int idx = g.items[s];
            if (idx < 0 || idx >= f->n) { misplaced++; continue; }
            seen[idx]++;
            if (cell_of(f->px[idx], f->py[idx]) != c) misplaced++;
        }
    int dup = 0;
    for (int i = 0; i < f->n; i++) if (seen[i] != 1) dup++;
    if (ok && misplaced == 0 && dup == 0) printf("PASS grid build: %d boids placed once across %d cells (arena %zu bytes)\n", f->n, NCELLS, arena.used);
    else { printf("FAIL grid ok=%d misplaced=%d dup=%d\n", ok, misplaced, dup); fails++; }

    /* 2. neighbour counts from the grid equal brute force for every boid */
    int mismatches = 0;
    for (int i = 0; i < f->n; i++) {
        int cx = (int)(f->px[i] / CELL_SIZE), cy = (int)(f->py[i] / CELL_SIZE);
        int nb = 0;
        for (int k = 0; k < 9; k++) {
            int gx = cx + NX[k], gy = cy + NY[k];
            if (gx < 0) gx += GRID_W; if (gx >= GRID_W) gx -= GRID_W;
            if (gy < 0) gy += GRID_H; if (gy >= GRID_H) gy -= GRID_H;
            int c = gy * GRID_W + gx;
            for (int s = g.start[c]; s < g.start[c + 1]; s++) {
                int j = g.items[s];
                if (j == i) continue;
                float dx = f->px[j] - f->px[i], dy = f->py[j] - f->py[i];
                if (dx > WORLD_W * 0.5f) dx -= WORLD_W; if (dx < -WORLD_W * 0.5f) dx += WORLD_W;
                if (dy > WORLD_H * 0.5f) dy -= WORLD_H; if (dy < -WORLD_H * 0.5f) dy += WORLD_H;
                if (dx * dx + dy * dy <= PERCEPT * PERCEPT) nb++;
            }
        }
        if (nb != brute_neighbors(f, i)) mismatches++;
    }
    if (mismatches == 0) printf("PASS grid neighbours == brute force for all %d boids\n", f->n);
    else { printf("FAIL neighbour mismatches=%d\n", mismatches); fails++; }

    /* 3. step in grid mode equals step in naive mode exactly (same forces) */
    FlockBuf a1buf = FlockBuf();
    FlockBuf a2buf = FlockBuf();
    Flock *a1 = a1buf.flock;
    Flock *a2 = a2buf.flock;
    flock_init(a1, 400, 7u);
    flock_init(a2, 400, 7u);
    Arena ar; arena_init_heap(&ar, ARENA_CAP);
    for (int k = 0; k < 20; k++) { flock_step(a1, &ar, 1.0f / 60.0f, 0); flock_step(a2, &ar, 1.0f / 60.0f, 1); }
    if (flock_state_hash(a1) == flock_state_hash(a2)) printf("PASS spatial hash == naive O(N^2) after 20 steps (hash %08x)\n", flock_state_hash(a1));
    else { printf("FAIL grid %08x != naive %08x\n", flock_state_hash(a1), flock_state_hash(a2)); fails++; }

    /* 4. arena is reused: used bytes identical on every frame, peak stable */
    Arena reuse; arena_init_heap(&reuse, ARENA_CAP);
    size_t used0 = 0; int stable = 1, allocs = 0;
    for (int k = 0; k < 30; k++) {
        flock_step(a1, &reuse, 1.0f / 60.0f, 0);
        if (k == 0) { used0 = reuse.used; allocs = reuse.allocs; }
        else if (reuse.used != used0 || reuse.allocs != allocs) stable = 0;
    }
    if (stable && reuse.peak == used0) printf("PASS arena reused: %zu bytes, %d bumps per frame, constant over 30 frames\n", used0, allocs);
    else { printf("FAIL arena reuse stable=%d used=%zu peak=%zu\n", stable, reuse.used, reuse.peak); fails++; }

    /* 5. flock invariants: speeds clamped, positions wrapped, avg neighbours > 0 */
    int oob = 0, badspeed = 0;
    for (int i = 0; i < a1->n; i++) {
        float sp = sqrtf(a1->vx[i] * a1->vx[i] + a1->vy[i] * a1->vy[i]);
        if (sp < MIN_SPD - 0.1f || sp > MAX_SPD + 0.1f) badspeed++;
        if (a1->px[i] < 0 || a1->px[i] >= WORLD_W || a1->py[i] < 0 || a1->py[i] >= WORLD_H) oob++;
    }
    if (oob == 0 && badspeed == 0 && a1->avg_neighbors > 0.0f) printf("PASS invariants: in-bounds=%d speed-clamped=%d avg_neighbors=%.2f avg_speed=%.1f\n", oob, badspeed, a1->avg_neighbors, a1->avg_speed);
    else { printf("FAIL invariants oob=%d badspeed=%d avg_nb=%.2f\n", oob, badspeed, a1->avg_neighbors); fails++; }

    /* 6. determinism: two 120-step runs with 1000 boids give the same state hash */
    FlockBuf d1buf = FlockBuf();
    FlockBuf d2buf = FlockBuf();
    Flock *d1 = d1buf.flock;
    Flock *d2 = d2buf.flock;
    flock_init(d1, 1000, 1234u); flock_init(d2, 1000, 1234u);
    Arena ad; arena_init_heap(&ad, ARENA_CAP);
    for (int k = 0; k < 120; k++) flock_step(d1, &ad, 1.0f / 60.0f, 0);
    for (int k = 0; k < 120; k++) flock_step(d2, &ad, 1.0f / 60.0f, 0);
    uint32_t h1 = flock_state_hash(d1), h2 = flock_state_hash(d2);
    if (h1 == h2) printf("PASS determinism 1000 boids x 120 steps hash=%08x checks/frame=%u\n", h1, d1->pair_checks);
    else { printf("FAIL determinism %08x vs %08x\n", h1, h2); fails++; }
    /* different seed must differ */
    flock_init(d2, 1000, 1235u);
    for (int k = 0; k < 120; k++) flock_step(d2, &ad, 1.0f / 60.0f, 0);
    if (flock_state_hash(d2) != h1) printf("PASS different seed changes state\n");
    else { printf("FAIL seed independence\n"); fails++; }

    /* 7. render is non-trivial and shows flock density */
    render_flock(d1, &fb, 1, 60.0);
    std::vector<uint32_t, arena> seen_c;
    for (int i = 0; i < W * H && seen_c.size() < 256; i++) {
        int found = 0;
        for (int j = 0; j < (int)seen_c.size(); j++) if (seen_c[j] == fb.px[i]) { found = 1; break; }
        if (!found) seen_c.push_back(fb.px[i]);
    }
    int distinct = (int)seen_c.size();
    if (distinct >= 48) printf("PASS render distinct_colors>=48 (%d sampled)\n", distinct);
    else { printf("FAIL render distinct=%d\n", distinct); fails++; }

    free(arena.base); free(reuse.base); free(ad.base);
    fb_free(&fb);
    printf("SELFTEST %s (%d failures)\n", fails ? "FAILED" : "PASSED", fails);
    return fails ? 1 : 0;
}

static int bench(int frames, int n, int naive) {
    FlockBuf fbuf = FlockBuf();
    Flock *f = fbuf.flock;
    Arena arena; arena_init_heap(&arena, ARENA_CAP);
    flock_init(f, n, 99u);
    double t0 = now_sec();
    for (int i = 0; i < frames; i++) flock_step(f, &arena, 1.0f / 60.0f, naive);
    double dt = now_sec() - t0;
    printf("{\"mode\":\"bench\",\"algo\":\"%s\",\"frames\":%d,\"boids\":%d,\"seconds\":%.4f,\"ms_per_frame\":%.3f,"
           "\"steps_per_sec\":%.1f,\"boid_steps_per_sec\":%.0f,\"pair_checks_per_frame\":%u,\"arena_used\":%zu,\"hash\":\"%08x\"}\n",
           naive ? "naive" : "grid", frames, n, dt, dt * 1000.0 / (double)frames, (double)frames / dt,
           (double)frames * (double)n / dt, f->pair_checks, arena.used, flock_state_hash(f));
    free(arena.base);
    return 0;
}

static int windowed(int n, uint32_t seed, const char *auto_spec, CPLUS_NULLABLE const char *shot, double seconds) {
    FlockBuf fbuf = FlockBuf();
    Flock *f = fbuf.flock;
    Arena arena; arena_init_heap(&arena, ARENA_CAP);
    Framebuffer fb; fb_init(&fb, W, H);
    flock_init(f, n, seed);
    int bot = auto_spec && strcmp(auto_spec, "0") != 0;
    int show_grid = 0, paused = 0;
    Stage ui = Stage("crow-flock - C+ boids + spatial hash arena", W, H);
    if (!ui.ok()) { fprintf(stderr, "crow-flock: cannot open window: %s\n", SDL_GetError()); free(arena.base); return 1; }
    double t0 = ui.time(), last = t0, acc = 0, fps = 60.0;
    int running = 1, frame = 0;
    while (running) {
        double now = ui.time();
        double dt = now - last; last = now;
        if (dt > 0.1) dt = 0.1;
        if (dt > 0.0005) fps = fps * 0.9 + (1.0 / dt) * 0.1;
        acc += dt;
        int k;
        while ((k = ui.poll()) != 0) {
            if (k == KEY_ESC) running = 0;
            if (k == 'G') show_grid = !show_grid;
            if (k == KEY_SPACE) paused = !paused;
            if (k == 'R') flock_init(f, f->n, (uint32_t)(now * 1000.0) | 1u);
            if (k == '+' || k == '=') flock_init(f, f->n + 256, 123u);
            if (k == '-') flock_init(f, f->n - 256, 123u);
        }
        while (acc >= 1.0 / 60.0) {
            if (!paused) flock_step(f, &arena, 1.0f / 60.0f, 0);
            acc -= 1.0 / 60.0;
        }
        if (bot && frame == 25) show_grid = 1;
        render_flock(f, &fb, show_grid, fps);
        ui.present(fb.px);
        frame++;
        if (ui.is_closed()) running = 0;
        if (shot && now - t0 >= seconds) { fb_ppm(&fb, shot); running = 0; }
        SDL_Delay(4);
    }
    print_summary(f, &arena, &fb, frame, fps);
    fb_free(&fb);
    free(arena.base);
    return 0;
}

int main(int argc, char **argv) {
    int frames = -1, bench_n = -1, self = 0, n = 2048, naive = 0;
    uint32_t seed = 0xC0FFEE11u;
    CPLUS_NULLABLE const char *ppm = NULL;
    CPLUS_NULLABLE const char *shot = NULL;
    const char *auto_spec = "0";
    double seconds = 2.0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--frames") && i + 1 < argc) frames = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--bench") && i + 1 < argc) bench_n = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--boids") && i + 1 < argc) n = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--seed") && i + 1 < argc) seed = (uint32_t)strtoul(argv[++i], NULL, 10);
        else if (!strcmp(argv[i], "--naive")) naive = 1;
        else if (!strcmp(argv[i], "--selftest")) self = 1;
        else if (!strcmp(argv[i], "--ppm") && i + 1 < argc) ppm = argv[++i];
        else if (!strcmp(argv[i], "--auto") && i + 1 < argc) auto_spec = argv[++i];
        else if (!strcmp(argv[i], "--shot") && i + 1 < argc) shot = argv[++i];
        else if (!strcmp(argv[i], "--seconds") && i + 1 < argc) seconds = atof(argv[++i]);
    }
    if (self) return selftest();
    if (bench_n > 0) return bench(bench_n, n, naive);
    if (frames >= 0) {
        FlockBuf fbuf = FlockBuf();
        Flock *f = fbuf.flock;
        Arena arena; arena_init_heap(&arena, ARENA_CAP);
        Framebuffer fb; fb_init(&fb, W, H);
        flock_init(f, n, seed);
        double t0 = now_sec();
        for (int i = 0; i < frames; i++) {
            flock_step(f, &arena, 1.0f / 60.0f, naive);
            if (i == frames - 1 || ppm) render_flock(f, &fb, 1, 0.0);
        }
        if (!ppm) render_flock(f, &fb, 1, 0.0);
        double dt = now_sec() - t0;
        if (ppm) fb_ppm(&fb, ppm);
        print_summary(f, &arena, &fb, frames, dt > 0 ? (double)frames / dt : 0.0);
        fb_free(&fb); free(arena.base);
        return 0;
    }
    return windowed(n, seed, auto_spec, shot, seconds);
}
