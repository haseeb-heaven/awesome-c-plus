/* sewing-pattern — cloth constraint solver + pattern layout
 * Structure-of-Arrays cloth in a fixed arena, fixed-timestep simulation,
 * pattern export to SVG/JSON.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include <time.h>
#include "cplus/cplus.h"

#include "cloth_core.h"
#include "stdlib/gfx_sdl3.hp"
#include "stdlib/input.hp"
#include <sys/stat.h>

static Cloth g_cloth;

static CPLUS_NULLABLE void *sew_alloc(Cloth *c, size_t bytes) {
    size_t need = (bytes + 7u) & ~(size_t)7u;
    if (c->arena_used + need > c->arena_cap) return NULL;
    unsigned char *p = c->arena + c->arena_used;
    c->arena_used += need;
    memset(p, 0, need);
    return p;
}

static void sew_free_arena(Cloth *c) {
    if (c->arena != NULL) free(c->arena);
    c->arena = NULL;
    c->arena_cap = 0;
    c->arena_used = 0;
}

static int sew_init_arena(Cloth *c) {
    sew_free_arena(c);
    c->arena = (unsigned char *)malloc(SEW_ARENA_BYTES);
    if (c->arena == NULL) return 0;
    c->arena_cap = SEW_ARENA_BYTES;
    c->arena_used = 0;
    return 1;
}

static int sew_add_constraint(Cloth *c, int a, int b, float stiff) {
    if (c->nc >= SEW_MAX_CONSTRAINTS) return 0;
    float dx = c->px[b] - c->px[a];
    float dy = c->py[b] - c->py[a];
    float rest = sqrtf(dx * dx + dy * dy);
    int k = c->nc;
    c->ca[k] = a;
    c->cb[k] = b;
    c->crest[k] = rest;
    c->cstiff[k] = stiff;
    c->nc++;
    return 1;
}

/* Build a cols x rows cloth pattern in the fixed arena. */
int sew_init(Cloth *c, int cols, int rows, float spacing, int iterations) {
    if (cols < 2 || rows < 2 || cols > SEW_MAX_COLS || rows > SEW_MAX_ROWS) return 0;
    if (!sew_init_arena(c)) return 0;
    int n = cols * rows;
    c->cols = cols;
    c->rows = rows;
    c->spacing = spacing;
    c->n = n;
    c->nc = 0;
    c->iterations = iterations > 0 ? iterations : SEW_DEFAULT_ITERS;
    c->wind_base = 35.0f;
    c->wind = 0.0f;
    c->time = 0.0f;
    c->paused = 0;
    c->steps = 0;
    c->acc = 0.0;
    c->px = (float *)sew_alloc(c, sizeof(float) * (size_t)n);
    c->py = (float *)sew_alloc(c, sizeof(float) * (size_t)n);
    c->ox = (float *)sew_alloc(c, sizeof(float) * (size_t)n);
    c->oy = (float *)sew_alloc(c, sizeof(float) * (size_t)n);
    c->pinx = (float *)sew_alloc(c, sizeof(float) * (size_t)n);
    c->piny = (float *)sew_alloc(c, sizeof(float) * (size_t)n);
    c->pinned = (uint8_t *)sew_alloc(c, sizeof(uint8_t) * (size_t)n);
    c->ca = (int *)sew_alloc(c, sizeof(int) * SEW_MAX_CONSTRAINTS);
    c->cb = (int *)sew_alloc(c, sizeof(int) * SEW_MAX_CONSTRAINTS);
    c->crest = (float *)sew_alloc(c, sizeof(float) * SEW_MAX_CONSTRAINTS);
    c->cstiff = (float *)sew_alloc(c, sizeof(float) * SEW_MAX_CONSTRAINTS);
    c->handles = (int *)sew_alloc(c, sizeof(int) * SEW_HANDLES);
    if (c->px == NULL || c->py == NULL || c->ox == NULL || c->oy == NULL || c->pinx == NULL ||
        c->piny == NULL || c->pinned == NULL || c->ca == NULL || c->cb == NULL || c->crest == NULL ||
        c->cstiff == NULL || c->handles == NULL) {
        return 0;
    }
    c->margin = 40.0f;
    for (int r = 0; r < rows; r++) {
        for (int col = 0; col < cols; col++) {
            int i = r * cols + col;
            c->px[i] = c->margin + (float)col * spacing;
            c->py[i] = c->margin + (float)r * spacing;
            c->ox[i] = c->px[i];
            c->oy[i] = c->py[i];
            c->pinx[i] = c->px[i];
            c->piny[i] = c->py[i];
            c->pinned[i] = 0;
        }
    }
    /* draggable control points: top-left, top-middle, top-right */
    int mid = cols / 2;
    c->handles[0] = 0;
    c->handles[1] = mid;
    c->handles[2] = cols - 1;
    c->nhandles = SEW_HANDLES;
    for (int h = 0; h < c->nhandles; h++) {
        int idx = c->handles[h];
        c->pinned[idx] = 1;
        c->pinx[idx] = c->px[idx];
        c->piny[idx] = c->py[idx];
    }
    c->floor_y = c->margin + (float)(rows - 1) * spacing + 96.0f;
    /* structural constraints: horizontal + vertical */
    for (int cr = 0; cr < rows; cr++) {
        for (int ccol = 0; ccol < cols; ccol++) {
            int ci = cr * cols + ccol;
            if (ccol + 1 < cols) sew_add_constraint(c, ci, ci + 1, 0.92f);
            if (cr + 1 < rows) sew_add_constraint(c, ci, ci + cols, 0.92f);
        }
    }
    /* shear constraints (diagonals) for a more fabric-like response */
    for (int sr = 0; sr + 1 < rows; sr++) {
        for (int scol = 0; scol + 1 < cols; scol++) {
            int si = sr * cols + scol;
            sew_add_constraint(c, si, si + cols + 1, 0.35f);
            sew_add_constraint(c, si + 1, si + cols, 0.35f);
        }
    }
    return 1;
}

/* One fixed-timestep simulation step (integration + constraint relaxation). */
void sew_step(Cloth *c, float dt) {
    if (c->paused || c->n <= 0) return;
    float gust = c->wind;
    float base = c->wind_base * (0.65f + 0.35f * sinf(c->time * 1.7f));
    float ax_base = base + gust;
    float dt2 = dt * dt;
    for (int i = 0; i < c->n; i++) {
        if (c->pinned[i]) {
            c->px[i] = c->pinx[i];
            c->py[i] = c->piny[i];
            c->ox[i] = c->px[i];
            c->oy[i] = c->py[i];
            continue;
        }
        float ax = ax_base * (0.6f + 0.4f * sinf(c->time * 3.1f + (float)i * 0.11f));
        float vx = (c->px[i] - c->ox[i]) * SEW_DAMPING;
        float vy = (c->py[i] - c->oy[i]) * SEW_DAMPING;
        c->ox[i] = c->px[i];
        c->oy[i] = c->py[i];
        c->px[i] += vx + ax * dt2;
        c->py[i] += vy + SEW_GRAVITY * dt2;
    }
    for (int it = 0; it < c->iterations; it++) {
        for (int k = 0; k < c->nc; k++) {
            int a = c->ca[k];
            int b = c->cb[k];
            float px_a = c->px[a];
            float py_a = c->py[a];
            float px_b = c->px[b];
            float py_b = c->py[b];
            float dx = px_b - px_a;
            float dy = py_b - py_a;
            float d2 = dx * dx + dy * dy;
            float d = sqrtf(d2);
            if (d < 1e-6f) continue;
            float rest = c->crest[k];
            float diff = (d - rest) / d * c->cstiff[k];
            float wa = c->pinned[a] ? 0.0f : 1.0f;
            float wb = c->pinned[b] ? 0.0f : 1.0f;
            float wsum = wa + wb;
            if (wsum <= 0.0f) continue;
            float ka = diff * (wa / wsum);
            float kb = diff * (wb / wsum);
            if (wa > 0.0f) {
                c->px[a] += dx * ka;
                c->py[a] += dy * ka;
            }
            if (wb > 0.0f) {
                c->px[b] -= dx * kb;
                c->py[b] -= dy * kb;
            }
        }
        /* floor collision: clamp y and add a little friction */
        for (int i = 0; i < c->n; i++) {
            if (c->pinned[i]) continue;
            if (c->py[i] > c->floor_y) {
                c->py[i] = c->floor_y;
                c->ox[i] = c->px[i] + (c->ox[i] - c->px[i]) * 0.55f;
            }
        }
    }
    c->time += dt;
    c->steps++;
    if (c->wind > 0.0f) {
        c->wind *= 0.94f;
        if (c->wind < 0.5f) c->wind = 0.0f;
    }
}

/* Advance by a real frame time using a fixed 1/60 s timestep accumulator. */
int sew_advance(Cloth *c, double frame_dt) {
    if (frame_dt > 0.1) frame_dt = 0.1;
    c->acc += frame_dt;
    int steps = 0;
    double fixed = 1.0 / 60.0;
    while (c->acc + 1e-9 >= fixed && steps < 6) {
        sew_step(c, SEW_FIXED_DT);
        c->acc -= fixed;
        steps++;
    }
    if (steps == 6) c->acc = 0.0;
    return steps;
}

void sew_stats(const Cloth *c, float *max_stretch, float *avg_stretch, float *energy, uint64_t *checksum) {
    float mx = 0.0f;
    double sum_dev = 0.0;
    int counted = 0;
    for (int k = 0; k < c->nc; k++) {
        int a = c->ca[k];
        int b = c->cb[k];
        float dx = c->px[b] - c->px[a];
        float dy = c->py[b] - c->py[a];
        float d = sqrtf(dx * dx + dy * dy);
        float rest = c->crest[k];
        if (rest < 1e-4f) continue;
        float ratio = d / rest;
        if (ratio > mx) mx = ratio;
        sum_dev += fabs((double)ratio - 1.0);
        counted++;
    }
    if (max_stretch != NULL) *max_stretch = mx;
    if (avg_stretch != NULL) *avg_stretch = counted > 0 ? (float)(sum_dev / (double)counted) : 0.0f;
    double e = 0.0;
    uint64_t h = 1469598103934665603ULL;
    for (int i = 0; i < c->n; i++) {
        float vx = c->px[i] - c->ox[i];
        float vy = c->py[i] - c->oy[i];
        e += 0.5 * ((double)vx * (double)vx + (double)vy * (double)vy);
        int64_t qx = (int64_t)llround((double)c->px[i] * 1000.0);
        int64_t qy = (int64_t)llround((double)c->py[i] * 1000.0);
        h ^= (uint64_t)qx;
        h *= 1099511628211ULL;
        h ^= (uint64_t)qy;
        h *= 1099511628211ULL;
    }
    if (energy != NULL) *energy = (float)(e / (double)(c->n > 0 ? c->n : 1));
    if (checksum != NULL) *checksum = h;
}

void sew_move_handle(Cloth *c, int handle, float x, float y) {
    if (handle < 0 || handle >= c->nhandles) return;
    int idx = c->handles[handle];
    c->pinx[idx] = x;
    c->piny[idx] = y;
    c->px[idx] = x;
    c->py[idx] = y;
    c->ox[idx] = x;
    c->oy[idx] = y;
}

void sew_handle_pos(const Cloth *c, int handle, float *x, float *y) {
    if (handle < 0 || handle >= c->nhandles) {
        if (x != NULL) *x = 0.0f;
        if (y != NULL) *y = 0.0f;
        return;
    }
    int idx = c->handles[handle];
    if (x != NULL) *x = c->pinx[idx];
    if (y != NULL) *y = c->piny[idx];
}

void sew_gust(Cloth *c) {
    c->wind = 520.0f;
}

void sew_reset(Cloth *c) {
    int cols = c->cols;
    int rows = c->rows;
    float sp = c->spacing;
    int it = c->iterations;
    sew_init(c, cols, rows, sp, it);
}

/* ---------- pattern export ---------- */

static int sew_export_svg(const Cloth *c, const char *path) {
    FILE *f = fopen(path, "wb");
    if (f == NULL) return 0;
    float w = c->margin * 2.0f + (float)(c->cols - 1) * c->spacing;
    float h = c->floor_y + 40.0f;
    fprintf(f, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n");
    fprintf(f, "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"%.0f\" height=\"%.0f\" viewBox=\"0 0 %.0f %.0f\">\n",
            w, h, w, h);
    fprintf(f, "  <title>sewing-pattern %dx%d mesh (step %ld)</title>\n", c->cols, c->rows, c->steps);
    fprintf(f, "  <defs><linearGradient id=\"fabric\" x1=\"0\" y1=\"0\" x2=\"1\" y2=\"1\">"
               "<stop offset=\"0\" stop-color=\"#f2a65a\"/><stop offset=\"1\" stop-color=\"#c8553d\"/></linearGradient></defs>\n");
    fprintf(f, "  <rect x=\"0\" y=\"0\" width=\"%.0f\" height=\"%.0f\" fill=\"#1b1f2a\"/>\n", w, h);
    fprintf(f, "  <line x1=\"0\" y1=\"%.1f\" x2=\"%.0f\" y2=\"%.1f\" stroke=\"#3a4256\" stroke-width=\"1\" stroke-dasharray=\"6 6\"/>\n",
            c->floor_y, w, c->floor_y);
    fprintf(f, "  <g fill=\"none\" stroke=\"url(#fabric)\" stroke-linecap=\"round\">\n");
    for (int r = 0; r < c->rows; r++) {
        fprintf(f, "    <polyline stroke-width=\"%.1f\" points=\"", 2.2 - 0.07 * (float)r);
        for (int col = 0; col < c->cols; col++) {
            int i = r * c->cols + col;
            fprintf(f, "%.1f,%.1f ", c->px[i], c->py[i]);
        }
        fprintf(f, "\"/>\n");
    }
    for (int col = 0; col < c->cols; col++) {
        fprintf(f, "    <polyline stroke-width=\"1.2\" stroke-opacity=\"0.75\" points=\"");
        for (int r = 0; r < c->rows; r++) {
            int i = r * c->cols + col;
            fprintf(f, "%.1f,%.1f ", c->px[i], c->py[i]);
        }
        fprintf(f, "\"/>\n");
    }
    fprintf(f, "  </g>\n");
    for (int hnd = 0; hnd < c->nhandles; hnd++) {
        float x = 0.0f;
        float y = 0.0f;
        sew_handle_pos(c, hnd, &x, &y);
        fprintf(f, "  <circle cx=\"%.1f\" cy=\"%.1f\" r=\"9\" fill=\"#ffd166\" stroke=\"#7a3b1d\" stroke-width=\"2\"/>\n", x, y);
    }
    fprintf(f, "  <text x=\"16\" y=\"24\" fill=\"#e9e4d8\" font-family=\"Helvetica, Arial, sans-serif\" font-size=\"14\">"
               "sewing-pattern %dx%d · step %ld</text>\n", c->cols, c->rows, c->steps);
    fprintf(f, "</svg>\n");
    fclose(f);
    return 1;
}

static int sew_export_json(const Cloth *c, const char *path) {
    FILE *f = fopen(path, "wb");
    if (f == NULL) return 0;
    float max_stretch = 0.0f, avg_stretch = 0.0f, energy = 0.0f;
    uint64_t checksum = 0;
    sew_stats(c, &max_stretch, &avg_stretch, &energy, &checksum);
    fprintf(f, "{\n");
    fprintf(f, "  \"meta\": {\"cols\": %d, \"rows\": %d, \"spacing\": %.3f, \"steps\": %ld, \"dt\": %.6f, "
               "\"iterations\": %d, \"max_stretch\": %.6f, \"avg_stretch\": %.6f, \"energy\": %.6f, \"checksum\": \"%llu\"},\n",
            c->cols, c->rows, c->spacing, c->steps, (double)SEW_FIXED_DT, c->iterations,
            max_stretch, avg_stretch, energy, (unsigned long long)checksum);
    fprintf(f, "  \"handles\": [");
    for (int hnd = 0; hnd < c->nhandles; hnd++) {
        float x = 0.0f;
        float y = 0.0f;
        sew_handle_pos(c, hnd, &x, &y);
        fprintf(f, "%s{\"particle\": %d, \"x\": %.3f, \"y\": %.3f}", hnd > 0 ? ", " : "", c->handles[hnd], x, y);
    }
    fprintf(f, "],\n");
    fprintf(f, "  \"particles\": [\n");
    for (int i = 0; i < c->n; i++) {
        fprintf(f, "    [%.3f, %.3f, %d]%s\n", c->px[i], c->py[i], c->pinned[i] ? 1 : 0, i + 1 < c->n ? "," : "");
    }
    fprintf(f, "  ],\n");
    fprintf(f, "  \"constraints\": [\n");
    for (int k = 0; k < c->nc; k++) {
        fprintf(f, "    [%d, %d, %.3f, %.3f]%s\n", c->ca[k], c->cb[k], c->crest[k], c->cstiff[k], k + 1 < c->nc ? "," : "");
    }
    fprintf(f, "  ]\n}\n");
    fclose(f);
    return 1;
}

/* ---------- GUI bridge ---------- */

int sew_gui_particle_count(void) { return g_cloth.n; }
int sew_gui_constraint_count(void) { return g_cloth.nc; }
int sew_gui_cols(void) { return g_cloth.cols; }
int sew_gui_rows(void) { return g_cloth.rows; }
int sew_gui_handle_count(void) { return g_cloth.nhandles; }
float sew_gui_px(int i) { return (i >= 0 && i < g_cloth.n) ? g_cloth.px[i] : 0.0f; }
float sew_gui_py(int i) { return (i >= 0 && i < g_cloth.n) ? g_cloth.py[i] : 0.0f; }
int sew_gui_ca(int k) { return (k >= 0 && k < g_cloth.nc) ? g_cloth.ca[k] : 0; }
int sew_gui_cb(int k) { return (k >= 0 && k < g_cloth.nc) ? g_cloth.cb[k] : 0; }
void sew_gui_handle(int h, float *x, float *y) { sew_handle_pos(&g_cloth, h, x, y); }
void sew_gui_move_handle(int h, float x, float y) { sew_move_handle(&g_cloth, h, x, y); }
int sew_gui_steps(void) { return (int)g_cloth.steps; }
int sew_gui_paused(void) { return g_cloth.paused; }
float sew_gui_floor(void) { return g_cloth.floor_y; }
float sew_gui_scene_w(void) { return g_cloth.margin * 2.0f + (float)(g_cloth.cols - 1) * g_cloth.spacing; }
float sew_gui_scene_h(void) { return g_cloth.floor_y + 40.0f; }
void sew_gui_toggle_pause(void) { g_cloth.paused = !g_cloth.paused; }
void sew_gui_gust(void) { sew_gust(&g_cloth); }
void sew_gui_reset(void) { sew_reset(&g_cloth); }
int sew_gui_step_advance(double dt) { return sew_advance(&g_cloth, dt); }
int sew_gui_export(const char *dir) {
    char svg_path[1024];
    char json_path[1024];
    snprintf(svg_path, sizeof(svg_path), "%s/sewing-pattern.svg", dir);
    snprintf(json_path, sizeof(json_path), "%s/sewing-pattern.json", dir);
    int a = sew_export_svg(&g_cloth, svg_path);
    int b = sew_export_json(&g_cloth, json_path);
    return a && b;
}

/* ---------- selftest ---------- */

static int sew_selftest(void) {
    int pass = 0;
    int total = 0;
    memset(&g_cloth, 0, sizeof(g_cloth));
    total++;
    int ok = sew_init(&g_cloth, 24, 16, 28.0f, 8);
    size_t arena_after_init = g_cloth.arena_used;
    int expect_nc = (24 - 1) * 16 + 24 * (16 - 1) + 2 * (24 - 1) * (16 - 1);
    if (ok && g_cloth.n == 384 && g_cloth.nc == expect_nc && g_cloth.nhandles == 3 && arena_after_init < SEW_ARENA_BYTES) pass++;
    else printf("FAIL: init n=%d nc=%d used=%zu\n", g_cloth.n, g_cloth.nc, arena_after_init);

    float mx = 0.0f, avg = 0.0f, en = 0.0f;
    uint64_t ck1 = 0, ck2 = 0;
    sew_stats(&g_cloth, &mx, &avg, &en, &ck1);
    total++;
    if (fabsf(mx - 1.0f) < 0.005f && en == 0.0f) pass++;
    else printf("FAIL: initial stats max=%.4f energy=%.4f\n", mx, en);

    for (int i = 0; i < 240; i++) sew_step(&g_cloth, SEW_FIXED_DT);
    sew_stats(&g_cloth, &mx, &avg, &en, &ck2);
    total++;
    if (mx < 1.15f && mx > 1.0f && avg < 0.08f && ck2 != ck1) pass++;
    else printf("FAIL: settled stats max=%.4f avg=%.4f\n", mx, avg);

    total++;
    if (g_cloth.arena_used == arena_after_init) pass++;
    else printf("FAIL: arena grew during steps\n");

    total++;
    float hx = 0.0f, hy = 0.0f;
    sew_handle_pos(&g_cloth, 1, &hx, &hy);
    sew_move_handle(&g_cloth, 1, hx, hy + 140.0f);
    sew_step(&g_cloth, SEW_FIXED_DT);
    sew_stats(&g_cloth, &mx, &avg, &en, &ck1);
    int stretched = mx > 1.15f;
    sew_move_handle(&g_cloth, 1, hx, hy);
    for (int s1 = 0; s1 < 400; s1++) sew_step(&g_cloth, SEW_FIXED_DT);
    sew_stats(&g_cloth, &mx, &avg, &en, &ck2);
    if (stretched && mx < 1.30f) pass++;
    else printf("FAIL: drag stretch reacted=%d settled_max=%.4f\n", stretched, mx);

    total++;
    float px = g_cloth.px[g_cloth.handles[1]];
    float py = g_cloth.py[g_cloth.handles[1]];
    if (fabsf(px - hx) < 0.01f && fabsf(py - hy) < 0.01f) pass++;
    else printf("FAIL: pinned handle moved to %.2f,%.2f\n", px, py);

    /* determinism: same init + same steps -> identical checksum */
    total++;
    memset(&g_cloth, 0, sizeof(g_cloth));
    sew_init(&g_cloth, 24, 16, 28.0f, 8);
    g_cloth.wind_base = 0.0f;
    for (int s2 = 0; s2 < 120; s2++) sew_step(&g_cloth, SEW_FIXED_DT);
    sew_stats(&g_cloth, &mx, &avg, &en, &ck1);
    uint64_t first = ck1;
    memset(&g_cloth, 0, sizeof(g_cloth));
    sew_init(&g_cloth, 24, 16, 28.0f, 8);
    g_cloth.wind_base = 0.0f;
    for (int s3 = 0; s3 < 120; s3++) sew_step(&g_cloth, SEW_FIXED_DT);
    sew_stats(&g_cloth, &mx, &avg, &en, &ck2);
    if (first == ck2 && first != 0) pass++;
    else printf("FAIL: determinism %llu vs %llu\n", (unsigned long long)first, (unsigned long long)ck2);

    /* energy decays once the cloth is at rest under gravity only */
    total++;
    float e_early = 0.0f, e_late = 0.0f;
    for (int s4 = 0; s4 < 300; s4++) sew_step(&g_cloth, SEW_FIXED_DT);
    sew_stats(&g_cloth, &mx, &avg, &e_early, &ck1);
    for (int s5 = 0; s5 < 600; s5++) sew_step(&g_cloth, SEW_FIXED_DT);
    sew_stats(&g_cloth, &mx, &avg, &e_late, &ck2);
    if (e_late <= e_early + 1e-6f) pass++;
    else printf("FAIL: energy grew %.6f -> %.6f\n", e_early, e_late);

    total++;
    const char *svg = "/tmp/sew_selftest.svg";
    const char *json = "/tmp/sew_selftest.json";
    int a = sew_export_svg(&g_cloth, svg);
    int b = sew_export_json(&g_cloth, json);
    FILE *fj = fopen(json, "rb");
    long jsz = 0;
    if (fj != NULL) {
        fseek(fj, 0, SEEK_END);
        jsz = ftell(fj);
        fclose(fj);
    }
    FILE *fs = fopen(svg, "rb");
    char head[256];
    size_t got = 0;
    if (fs != NULL) {
        got = fread(head, 1, sizeof(head) - 1, fs);
        head[got] = '\0';
        fclose(fs);
    }
    if (a && b && jsz > 5000 && strstr(head, "<svg") != NULL) pass++;
    else printf("FAIL: export svg=%d json=%d size=%ld\n", a, b, jsz);
    remove(svg);
    remove(json);

    total++;
    int fixed = sew_advance(&g_cloth, 1.0 / 30.0) == 2;
    if (fixed) pass++;
    else printf("FAIL: fixed timestep accumulator for 30 fps frame\n");

    printf("sewing-pattern selftest: %d/%d checks, particles=%d constraints=%d arena_used=%zu/%u\n",
           pass, total, g_cloth.n, g_cloth.nc, g_cloth.arena_used, SEW_ARENA_BYTES);
    sew_free_arena(&g_cloth);
    if (pass == total) {
        printf("SELFTEST PASS %d/%d\n", pass, total);
        return 0;
    }
    printf("SELFTEST FAIL %d/%d\n", pass, total);
    return 1;
}


/* ---------- pattern pieces (Clothing3D pattern.json compatible) ---------- */

#define SEW_MAX_PIECES 32
#define SEW_MAX_POINTS 256

typedef struct {
    float x;
    float y;
    int curve;
} SewPPoint;

typedef struct {
    char name[64];
    int closed;
    int npts;
    SewPPoint pts[SEW_MAX_POINTS];
    float perimeter;
    float area;
    float minx, miny, maxx, maxy;
} SewPiece;

static SewPiece g_pieces[SEW_MAX_PIECES];
static int g_npieces = 0;

static const char *sew_skip_ws(const char *p) {
    while (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t') p++;
    return p;
}

static char sew_pattern_buf[1048576];

static int sew_load_pattern(const char *path) {
    g_npieces = 0;
    FILE *f = fopen(path, "r");
    if (f == NULL) return -1;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    int too_big = (sz <= 0 || sz > 1048575) ? 1 : 0;
    size_t got = 0;
    if (!too_big) got = fread(sew_pattern_buf, 1, (size_t)sz, f);
    fclose(f);
    if (too_big) return -1;
    char *buf = sew_pattern_buf;
    buf[got] = '\0';
    const char *p = strstr(buf, "\"pieces\"");
    if (p == NULL) return -1;
    p = strchr(p, '[');
    if (p == NULL) return -1;
    p++;
    while (*p && g_npieces < SEW_MAX_PIECES) {
        p = sew_skip_ws(p);
        if (*p == ']') break;
        if (*p == ',') { p++; continue; }
        if (*p != '{') { p++; continue; }
        /* one piece object: find its closing brace at depth 0 */
        int depth = 0;
        const char *start = p;
        const char *end = p;
        for (; *end; end++) {
            if (*end == '{') depth++;
            else if (*end == '}') {
                depth--;
                if (depth == 0) { end++; break; }
            }
        }
        if (end == start) break;
        SewPiece *pc = &g_pieces[g_npieces];
        memset(pc, 0, sizeof(*pc));
        pc->closed = 1;
        const char *np = strstr(start, "\"name\"");
        if (np != NULL && np < end) {
            const char *q1 = strchr(np, '"');
            if (q1 != NULL && q1 < end) {
                const char *q2 = strchr(q1 + (q1 == np + 6 ? 0 : 1), '"');
                /* find the opening quote of the value: the first quote after the colon */
                const char *colon = strchr(np, ':');
                if (colon != NULL && colon < end) {
                    q1 = strchr(colon, '"');
                    if (q1 != NULL && q1 < end) {
                        q2 = strchr(q1 + 1, '"');
                        if (q2 != NULL && q2 < end) {
                            size_t nl = (size_t)(q2 - q1 - 1);
                            if (nl >= sizeof pc->name) nl = sizeof pc->name - 1;
                            memcpy(pc->name, q1 + 1, nl);
                            pc->name[nl] = '\0';
                        }
                    }
                }
            }
        }
        if (pc->name[0] == '\0') snprintf(pc->name, sizeof pc->name, "piece%d", g_npieces + 1);
        const char *cp = strstr(start, "\"closed\"");
        if (cp != NULL && cp < end && strstr(cp, "false") != NULL && strstr(cp, "false") < end) pc->closed = 0;
        /* points: each {"pos":{"x":..,"y":..},"kind":"..."} */
        const char *sp = start;
        while (sp < end && pc->npts < SEW_MAX_POINTS) {
            const char *pos = strstr(sp, "\"pos\"");
            if (pos == NULL || pos >= end) break;
            const char *px = strstr(pos, "\"x\"");
            const char *py = strstr(pos, "\"y\"");
            if (px == NULL || py == NULL || px >= end || py >= end) break;
            float x = (float)strtod(strchr(px, ':') + 1, NULL);
            float y = (float)strtod(strchr(py, ':') + 1, NULL);
            int curve = 0;
            const char *kind = strstr(pos, "\"kind\"");
            if (kind != NULL && kind < end) {
                const char *colon = strchr(kind, ':');
                const char *q1 = colon != NULL ? strchr(colon, '"') : NULL;
                if (q1 != NULL && q1 < end) {
                    const char *q2 = strchr(q1 + 1, '"');
                    if (q2 != NULL && q2 < end && (size_t)(q2 - q1 - 1) >= 5 && strncasecmp(q1 + 1, "Curve", 5) == 0) curve = 1;
                }
            }
            SewPPoint *pt = &pc->pts[pc->npts++];
            pt->x = x;
            pt->y = y;
            pt->curve = curve;
            sp = py + 2;
        }
        /* measurements */
        int n = pc->npts;
        if (n > 0) {
            pc->minx = pc->maxx = pc->pts[0].x;
            pc->miny = pc->maxy = pc->pts[0].y;
            for (int i = 0; i < n; i++) {
                if (pc->pts[i].x < pc->minx) pc->minx = pc->pts[i].x;
                if (pc->pts[i].x > pc->maxx) pc->maxx = pc->pts[i].x;
                if (pc->pts[i].y < pc->miny) pc->miny = pc->pts[i].y;
                if (pc->pts[i].y > pc->maxy) pc->maxy = pc->pts[i].y;
            }
            double per = 0.0, area2 = 0.0;
            int segs = pc->closed ? n : n - 1;
            for (int i = 0; i < segs; i++) {
                SewPPoint *a = &pc->pts[i];
                SewPPoint *b = &pc->pts[(i + 1) % n];
                double dx = b->x - a->x;
                double dy = b->y - a->y;
                per += sqrt(dx * dx + dy * dy);
                area2 += (double)a->x * b->y - (double)b->x * a->y;
            }
            pc->perimeter = (float)per;
            pc->area = pc->closed ? (float)fabs(area2 / 2.0) : 0.0f;
        }
        g_npieces++;
        p = end;
    }
    return g_npieces > 0 ? 0 : -1;
}

static void sew_pattern_svg(const char *out_path) {
    FILE *f = fopen(out_path, "w");
    if (f == NULL) return;
    float minx = 1e9f, miny = 1e9f, maxx = -1e9f, maxy = -1e9f;
    for (int i = 0; i < g_npieces; i++) {
        if (g_pieces[i].minx < minx) minx = g_pieces[i].minx;
        if (g_pieces[i].miny < miny) miny = g_pieces[i].miny;
        if (g_pieces[i].maxx > maxx) maxx = g_pieces[i].maxx;
        if (g_pieces[i].maxy > maxy) maxy = g_pieces[i].maxy;
    }
    float w = (maxx - minx) + 40.0f;
    float h = (maxy - miny) + 40.0f;
    fprintf(f, "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 %.0f %.0f' width='%.0f' height='%.0f'>\n", w, h, w, h);
    fprintf(f, "<rect width='100%%' height='100%%' fill='#faf8f3'/>\n");
    for (int i = 0; i < g_npieces; i++) {
        SewPiece *pc = &g_pieces[i];
        fprintf(f, "<g id='%s'><polygon points='", pc->name[0] ? "piece" : "piece");
        for (int k = 0; k < pc->npts; k++) {
            fprintf(f, "%.1f,%.1f ", pc->pts[k].x - minx + 20.0f, pc->pts[k].y - miny + 20.0f);
        }
        fprintf(f, "' fill='none' stroke='#c0392b' stroke-width='1.5'/>");
        for (int k = 0; k < pc->npts; k++) {
            fprintf(f, "<circle cx='%.1f' cy='%.1f' r='%s' fill='%s'/>", pc->pts[k].x - minx + 20.0f,
                    pc->pts[k].y - miny + 20.0f, pc->pts[k].curve ? "3" : "2.5", pc->pts[k].curve ? "#2980b9" : "#2c3e50");
        }
        fprintf(f, "<text x='%.1f' y='%.1f' font-family='sans-serif' font-size='11' fill='#444'>%s</text></g>\n",
                pc->minx - minx + 20.0f, pc->miny - miny + 14.0f, pc->name);
    }
    fprintf(f, "</svg>\n");
    fclose(f);
}

static void sew_pattern_print(void) {
    printf("pieces=%d\n", g_npieces);
    for (int i = 0; i < g_npieces; i++) {
        SewPiece *pc = &g_pieces[i];
        printf("piece %s closed=%d points=%d perimeter=%.1f area=%.1f bounds=%.1f,%.1f,%.1f,%.1f\n",
               pc->name, pc->closed, pc->npts, pc->perimeter, pc->area, pc->minx, pc->miny, pc->maxx, pc->maxy);
    }
}

int sew_run_gui(int cols, int rows, int steps_before_show) {
    (void)cols; (void)rows; (void)steps_before_show;
    cplus_gfx_window g = {0};
    if (!cplus_gfx_open(&g, "sewing-pattern", 980, 660)) return 1;
    int running = 1;
    int show_pattern = g_npieces > 0 ? 1 : 0;
    struct timespec prev;
    clock_gettime(CLOCK_MONOTONIC, &prev);
    for (int frame = 0; running; frame++) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_EVENT_QUIT) running = 0;
            else if (ev.type == SDL_EVENT_KEY_DOWN) {
                SDL_Keycode key = ev.key.key;
                if (key == SDLK_ESCAPE) running = 0;
                else if (key == SDLK_TAB) show_pattern = !show_pattern;
                else if (key == SDLK_G) sew_gust(&g_cloth);
                else if (key == SDLK_SPACE) g_cloth.paused = !g_cloth.paused;
                else if (key == SDLK_R) sew_reset(&g_cloth);
                else if (key == SDLK_S) {
                    const char *home = getenv("HOME");
                    char dir[512];
                    if (home != NULL) snprintf(dir, sizeof(dir), "%s/sewing-pattern-out", home);
                    else snprintf(dir, sizeof(dir), "/tmp/sewing-pattern-out");
                    mkdir(dir, 0755);
                    sew_gui_export(dir);
                }
            }
        }
        struct timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        double dt = (double)(now.tv_sec - prev.tv_sec) + (double)(now.tv_nsec - prev.tv_nsec) / 1e9;
        prev = now;
        if (dt > 0.1) dt = 0.1;
        sew_advance(&g_cloth, dt);
        cplus_gfx_clear(&g, 27, 31, 42);
        if (show_pattern && g_npieces > 0) {
            float pminx = 1e9f, pminy = 1e9f, pmaxx = -1e9f, pmaxy = -1e9f;
            for (int i = 0; i < g_npieces; i++) {
                if (g_pieces[i].minx < pminx) pminx = g_pieces[i].minx;
                if (g_pieces[i].miny < pminy) pminy = g_pieces[i].miny;
                if (g_pieces[i].maxx > pmaxx) pmaxx = g_pieces[i].maxx;
                if (g_pieces[i].maxy > pmaxy) pmaxy = g_pieces[i].maxy;
            }
            float pw = (pmaxx - pminx) + 80.0f;
            float ph = (pmaxy - pminy) + 80.0f;
            float ps = 880.0f / pw;
            if (ph * ps > 560.0f) ps = 560.0f / ph;
            int ox = 290;
            int oy = 0;
            for (int i = 0; i < g_npieces; i++) {
                SewPiece *pc = &g_pieces[i];
                for (int k = 0; k < pc->npts; k++) {
                    if (!pc->closed && k + 1 >= pc->npts) break;
                    int a = k;
                    int b = (k + 1) % pc->npts;
                    cplus_gfx_line(&g, ox + (int)((pc->pts[a].x - pminx + 40.0f) * ps), oy + (int)((pc->pts[a].y - pminy + 40.0f) * ps),
                                   ox + (int)((pc->pts[b].x - pminx + 40.0f) * ps), oy + (int)((pc->pts[b].y - pminy + 40.0f) * ps), 240, 170, 96);
                }
                for (int k = 0; k < pc->npts; k++) {
                    cplus_gfx_circle(&g, ox + (int)((pc->pts[k].x - pminx + 40.0f) * ps), oy + (int)((pc->pts[k].y - pminy + 40.0f) * ps),
                                     4, pc->pts[k].curve ? 90 : 255, pc->pts[k].curve ? 170 : 209, pc->pts[k].curve ? 240 : 102);
                }
            }
            cplus_gfx_color(&g, 235, 232, 224);
            cplus_gfx_text(&g, 20, 20, "Pattern view (Clothing3D pattern.json)");
            for (int i = 0; i < g_npieces && i < 12; i++) {
                char pline[160];
                snprintf(pline, sizeof pline, "%-14s %d pts  perim %.1f  area %.1f", g_pieces[i].name, g_pieces[i].npts, g_pieces[i].perimeter, g_pieces[i].area);
                cplus_gfx_text(&g, 20, 44 + i * 16, pline);
            }
            cplus_gfx_text(&g, 16, 640, "pattern view  Tab: cloth / pattern  Esc quit");
            cplus_gfx_present(&g);
            SDL_Delay(16);
            continue;
        }
        const Cloth *c = &g_cloth;
        float scene_w = c->margin * 2.0f + (float)(c->cols - 1) * c->spacing;
        float scene_h = c->floor_y + 40.0f;
        float scale = 920.0f / scene_w;
        if (scene_h * scale > 620.0f) scale = 620.0f / scene_h;
        int ox = 20;
        int oy = 20;
        cplus_gfx_line(&g, ox, oy + (int)(c->floor_y * scale), ox + (int)(scene_w * scale), oy + (int)(c->floor_y * scale), 90, 100, 125);
        cplus_gfx_color(&g, 242, 166, 90);
        for (int k = 0; k < c->nc; k++) {
            int a = c->ca[k];
            int b = c->cb[k];
            if (a < 0 || a >= c->n || b < 0 || b >= c->n) continue;
            int x1 = ox + (int)(c->px[a] * scale);
            int y1 = oy + (int)(c->py[a] * scale);
            int x2 = ox + (int)(c->px[b] * scale);
            int y2 = oy + (int)(c->py[b] * scale);
            cplus_gfx_line(&g, x1, y1, x2, y2, 242, 166, 90);
        }
        for (int h = 0; h < c->nhandles; h++) {
            int idx = c->handles[h];
            if (idx < 0 || idx >= c->n) continue;
            cplus_gfx_circle(&g, ox + (int)(c->px[idx] * scale), oy + (int)(c->py[idx] * scale), 8, 255, 209, 102);
        }
        cplus_gfx_color(&g, 230, 228, 220);
        char info[256];
        snprintf(info, sizeof(info), "sewing-pattern %dx%d  step %ld  G gust  S export  Space pause  R reset  Tab pattern", c->cols, c->rows, c->steps);
        cplus_gfx_text(&g, 16, 640, info);
        cplus_gfx_present(&g);
        SDL_Delay(16);
    }
    cplus_gfx_close(&g);
    return 0;
}

int main(int argc, char **argv) {
    int pattern_gui = 0;
    char **args = argv;
    int steps = -1;
    int bench = 0;
    int cols = 24;
    int rows = 16;
    CPLUS_NULLABLE const char *svg_path = NULL;
    CPLUS_NULLABLE const char *json_path = NULL;
    int iterations = 8;
    int warm = 0;
    for (int i = 1; i < argc; i++) {
        if (strcmp(args[i], "--selftest") == 0) {
            return sew_selftest();
        } else if (strcmp(args[i], "--steps") == 0 && i + 1 < argc) {
            steps = atoi(args[i + 1]);
            i++;
        } else if (strcmp(args[i], "--bench") == 0) {
            bench = 1;
            if (i + 1 < argc && args[i + 1][0] != '-') {
                steps = atoi(args[i + 1]);
                i++;
            }
        } else if (strcmp(args[i], "--export-svg") == 0 && i + 1 < argc) {
            svg_path = args[i + 1];
            i++;
        } else if (strcmp(args[i], "--export-json") == 0 && i + 1 < argc) {
            json_path = args[i + 1];
            i++;
        } else if (strcmp(args[i], "--cols") == 0 && i + 1 < argc) {
            cols = atoi(args[i + 1]);
            i++;
        } else if (strcmp(args[i], "--rows") == 0 && i + 1 < argc) {
            rows = atoi(args[i + 1]);
            i++;
        } else if (strcmp(args[i], "--iterations") == 0 && i + 1 < argc) {
            iterations = atoi(args[i + 1]);
            i++;
        } else if (strcmp(args[i], "--warm") == 0 && i + 1 < argc) {
            warm = atoi(args[i + 1]);
            i++;
        } else if (strcmp(args[i], "--pattern") == 0 && i + 1 < argc) {
            if (sew_load_pattern(args[i + 1]) != 0) {
                fprintf(stderr, "sewing-pattern: cannot read pattern %s\n", args[i + 1]);
                return 1;
            }
            sew_pattern_print();
            return 0;
        } else if (strcmp(args[i], "--pattern-svg") == 0 && i + 2 < argc) {
            if (sew_load_pattern(args[i + 1]) != 0) {
                fprintf(stderr, "sewing-pattern: cannot read pattern %s\n", args[i + 1]);
                return 1;
            }
            sew_pattern_svg(args[i + 2]);
            printf("wrote %s (%d pieces)\n", args[i + 2], g_npieces);
            return 0;
        } else if (strcmp(args[i], "--pattern-gui") == 0 && i + 1 < argc) {
            if (sew_load_pattern(args[i + 1]) != 0) {
                fprintf(stderr, "sewing-pattern: cannot read pattern %s\n", args[i + 1]);
                return 1;
            }
            pattern_gui = 1;
        } else if (strcmp(args[i], "--version") == 0) {
            printf("sewing-pattern 1.0.0 (C+ cloth solver)\n");
            return 0;
        } else if (strcmp(args[i], "--help") == 0 || strcmp(args[i], "-h") == 0) {
            printf("usage: sewing-pattern                      open the simulator window\n");
            printf("       sewing-pattern --steps N            run N fixed steps headless, print stats\n");
            printf("       sewing-pattern --bench [N]          time N steps (default 20000)\n");
            printf("       sewing-pattern --export-svg <file>  write the pattern mesh as SVG\n");
            printf("       sewing-pattern --export-json <file> write particles/constraints as JSON\n");
            printf("       sewing-pattern --cols C --rows R --iterations I\n");
            printf("       sewing-pattern --pattern <file.json>  read a Clothing3D pattern: per-piece perimeter/area/bounds\n");
            printf("       sewing-pattern --pattern-svg <file.json> <out.svg>  render pattern pieces\n");
            printf("       sewing-pattern --pattern-gui <file.json>  open the pattern view (Tab toggles the cloth)\n");
            printf("       sewing-pattern --selftest           headless physics/export checks\n");
            printf("       sewing-pattern --version\n");
            return 0;
        }
    }
    memset(&g_cloth, 0, sizeof(g_cloth));
    if (!sew_init(&g_cloth, cols, rows, 28.0f, iterations)) {
        fprintf(stderr, "sewing-pattern: init failed\n");
        return 1;
    }
    if (bench) {
        if (steps < 100) steps = 20000;
        struct timespec t0;
        struct timespec t1;
        clock_gettime(CLOCK_MONOTONIC, &t0);
        for (int i = 0; i < steps; i++) sew_step(&g_cloth, SEW_FIXED_DT);
        clock_gettime(CLOCK_MONOTONIC, &t1);
        double ms = (double)(t1.tv_sec - t0.tv_sec) * 1e3 + (double)(t1.tv_nsec - t0.tv_nsec) / 1e6;
        float mx = 0.0f, avg = 0.0f, en = 0.0f;
        uint64_t ck = 0;
        sew_stats(&g_cloth, &mx, &avg, &en, &ck);
        printf("steps=%d total_ms=%.3f us_per_step=%.2f steps_per_sec=%.0f max_stretch=%.4f avg_stretch=%.4f energy=%.4f checksum=%llu\n",
               steps, ms, ms * 1000.0 / (double)steps, (double)steps / (ms / 1000.0), mx, avg, en, (unsigned long long)ck);
        sew_free_arena(&g_cloth);
        return 0;
    }
    if (steps >= 0) {
        for (int i = 0; i < steps; i++) sew_step(&g_cloth, SEW_FIXED_DT);
        float mx = 0.0f, avg = 0.0f, en = 0.0f;
        uint64_t ck = 0;
        sew_stats(&g_cloth, &mx, &avg, &en, &ck);
        printf("steps=%d max_stretch=%.4f avg_stretch=%.4f energy=%.4f checksum=%llu particles=%d constraints=%d\n",
               steps, mx, avg, en, (unsigned long long)ck, g_cloth.n, g_cloth.nc);
        if (svg_path != NULL) printf("svg=%s %s\n", svg_path, sew_export_svg(&g_cloth, svg_path) ? "ok" : "failed");
        if (json_path != NULL) printf("json=%s %s\n", json_path, sew_export_json(&g_cloth, json_path) ? "ok" : "failed");
        sew_free_arena(&g_cloth);
        return 0;
    }
    if (svg_path != NULL) {
        if (!sew_export_svg(&g_cloth, svg_path)) return 1;
        printf("wrote %s\n", svg_path);
    }
    if (json_path != NULL) {
        if (!sew_export_json(&g_cloth, json_path)) return 1;
        printf("wrote %s\n", json_path);
    }
    if (svg_path != NULL || json_path != NULL) {
        sew_free_arena(&g_cloth);
        return 0;
    }
    for (int wi = 0; wi < warm; wi++) sew_step(&g_cloth, SEW_FIXED_DT);
    int rc = sew_run_gui(cols, rows, warm);
    sew_free_arena(&g_cloth);
    return rc;
}
