/* sewing-pattern — cloth constraint solver + pattern layout
 * Modern C+: the cloth is a Cloth class whose particle and constraint state
 * lives in C+ std::vector containers, with a fixed-timestep simulation and
 * pattern export to SVG/JSON. Pattern pieces are SewPiece/SewPattern classes.
 */
#include <cplus/vector.h>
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


/* One cloth: particle state in px/py/ox/oy/pinx/piny, constraints in
 * ca/cb/crest/cstiff, all held by C+ std::vector containers. */
class Cloth {
public:
    std::vector<float> px;
    std::vector<float> py;
    std::vector<float> ox;
    std::vector<float> oy;
    std::vector<float> pinx;
    std::vector<float> piny;
    std::vector<int> pinned;
    std::vector<int> ca;
    std::vector<int> cb;
    std::vector<float> crest;
    std::vector<float> cstiff;
    std::vector<int> handles;
    int n;
    int nc;
    int cols;
    int rows;
    float spacing;
    float margin;
    float floor_y;
    int nhandles;
    int iterations;
    float wind_base;
    float wind;
    float time;
    int paused;
    long steps;
    double acc;

    int init(int cols, int rows, float spacing, int iterations);
    int add_constraint(int a, int b, float stiff);
    void step(float dt);
    int advance(double frame_dt);
    void stats(float *max_stretch, float *avg_stretch, float *energy, uint64_t *checksum);
    void move_handle(int handle, float x, float y);
    void handle_pos(int handle, float *x, float *y);
    void gust(void);
    void reset(void);
    int export_svg(const char *path);
    int export_json(const char *path);
    float scene_w(void);
    float scene_h(void);
    float particle_x(int i) { return this->px[i]; }
    float particle_y(int i) { return this->py[i]; }
    int handle_index(int h) { return this->handles[h]; }
    int constraint_a(int k) { return this->ca[k]; }
    int constraint_b(int k) { return this->cb[k]; }
};

/* The pieces parsed from one pattern.json document: piece metadata in fixed
 * slots, outline points in shared C+ std::vector containers (structure of
 * arrays, indexed by start[piece] + k). */
class SewPattern {
public:
    int npieces;
    char names[32][64];
    int closed[32];
    int npts[32];
    int start[32];
    float perimeter[32];
    float area[32];
    float minx[32], miny[32], maxx[32], maxy[32];
    std::vector<float> pt_x;
    std::vector<float> pt_y;
    std::vector<int> pt_curve;

    int load(const char *path);
    int export_svg(const char *out_path);
    void print(void);
    float point_x(int piece, int k);
    float point_y(int piece, int k);
    int point_curve(int piece, int k);
};

float SewPattern::point_x(int piece, int k) { int at = this->start[piece] + k; return this->pt_x[at]; }
float SewPattern::point_y(int piece, int k) { int at = this->start[piece] + k; return this->pt_y[at]; }
int SewPattern::point_curve(int piece, int k) { int at = this->start[piece] + k; return this->pt_curve[at]; }

/* ---------- Cloth ---------- */

int Cloth::add_constraint(int a, int b, float stiff) {
    if (this->nc >= SEW_MAX_CONSTRAINTS) return 0;
    float dx = this->px[b] - this->px[a];
    float dy = this->py[b] - this->py[a];
    float rest = sqrtf(dx * dx + dy * dy);
    this->ca.push_back(a);
    this->cb.push_back(b);
    this->crest.push_back(rest);
    this->cstiff.push_back(stiff);
    this->nc++;
    return 1;
}

/* Build a cols x rows cloth: particles, draggable handles and constraints. */
int Cloth::init(int cols, int rows, float spacing, int iterations) {
    if (cols < 2 || rows < 2 || cols > SEW_MAX_COLS || rows > SEW_MAX_ROWS) return 0;
    int n = cols * rows;
    this->cols = cols;
    this->rows = rows;
    this->spacing = spacing;
    this->n = n;
    this->nc = 0;
    this->iterations = iterations > 0 ? iterations : SEW_DEFAULT_ITERS;
    this->wind_base = 35.0f;
    this->wind = 0.0f;
    this->time = 0.0f;
    this->paused = 0;
    this->steps = 0;
    this->acc = 0.0;
    this->px.clear();
    this->py.clear();
    this->ox.clear();
    this->oy.clear();
    this->pinx.clear();
    this->piny.clear();
    this->pinned.clear();
    this->ca.clear();
    this->cb.clear();
    this->crest.clear();
    this->cstiff.clear();
    this->handles.clear();
    for (int i = 0; i < n; i++) {
        this->px.push_back(0.0f);
        this->py.push_back(0.0f);
        this->ox.push_back(0.0f);
        this->oy.push_back(0.0f);
        this->pinx.push_back(0.0f);
        this->piny.push_back(0.0f);
        this->pinned.push_back(0);
    }
    this->margin = 40.0f;
    for (int r = 0; r < rows; r++) {
        for (int col = 0; col < cols; col++) {
            int i = r * cols + col;
            float x = this->margin + (float)col * spacing;
            float y = this->margin + (float)r * spacing;
            this->px.set((size_t)i, x);
            this->py.set((size_t)i, y);
            this->ox.set((size_t)i, x);
            this->oy.set((size_t)i, y);
            this->pinx.set((size_t)i, x);
            this->piny.set((size_t)i, y);
            this->pinned.set((size_t)i, 0);
        }
    }
    /* draggable control points: top-left, top-middle, top-right */
    int mid = cols / 2;
    this->handles.push_back(0);
    this->handles.push_back(mid);
    this->handles.push_back(cols - 1);
    this->nhandles = SEW_HANDLES;
    for (int h = 0; h < this->nhandles; h++) {
        int idx = this->handles[h];
        this->pinned.set((size_t)idx, 1);
        this->pinx.set((size_t)idx, this->px[idx]);
        this->piny.set((size_t)idx, this->py[idx]);
    }
    this->floor_y = this->margin + (float)(rows - 1) * spacing + 96.0f;
    /* structural constraints: horizontal + vertical */
    for (int cr = 0; cr < rows; cr++) {
        for (int ccol = 0; ccol < cols; ccol++) {
            int ci = cr * cols + ccol;
            if (ccol + 1 < cols) this->add_constraint(ci, ci + 1, 0.92f);
            if (cr + 1 < rows) this->add_constraint(ci, ci + cols, 0.92f);
        }
    }
    /* shear constraints (diagonals) for a more fabric-like response */
    for (int sr = 0; sr + 1 < rows; sr++) {
        for (int scol = 0; scol + 1 < cols; scol++) {
            int si = sr * cols + scol;
            this->add_constraint(si, si + cols + 1, 0.35f);
            this->add_constraint(si + 1, si + cols, 0.35f);
        }
    }
    return 1;
}

/* One fixed-timestep simulation step (integration + constraint relaxation). */
void Cloth::step(float dt) {
    if (this->paused || this->n <= 0) return;
    float gust = this->wind;
    float base = this->wind_base * (0.65f + 0.35f * sinf(this->time * 1.7f));
    float ax_base = base + gust;
    float dt2 = dt * dt;
    for (int i = 0; i < this->n; i++) {
        if (this->pinned[i]) {
            this->px.set((size_t)i, this->pinx[i]);
            this->py.set((size_t)i, this->piny[i]);
            this->ox.set((size_t)i, this->px[i]);
            this->oy.set((size_t)i, this->py[i]);
            continue;
        }
        float ax = ax_base * (0.6f + 0.4f * sinf(this->time * 3.1f + (float)i * 0.11f));
        float vx = (this->px[i] - this->ox[i]) * SEW_DAMPING;
        float vy = (this->py[i] - this->oy[i]) * SEW_DAMPING;
        float nx = this->px[i] + vx + ax * dt2;
        float ny = this->py[i] + vy + SEW_GRAVITY * dt2;
        this->ox.set((size_t)i, this->px[i]);
        this->oy.set((size_t)i, this->py[i]);
        this->px.set((size_t)i, nx);
        this->py.set((size_t)i, ny);
    }
    for (int it = 0; it < this->iterations; it++) {
        for (int k = 0; k < this->nc; k++) {
            int a = this->ca[k];
            int b = this->cb[k];
            float px_a = this->px[a];
            float py_a = this->py[a];
            float px_b = this->px[b];
            float py_b = this->py[b];
            float dx = px_b - px_a;
            float dy = py_b - py_a;
            float d2 = dx * dx + dy * dy;
            float d = sqrtf(d2);
            if (d < 1e-6f) continue;
            float rest = this->crest[k];
            float diff = (d - rest) / d * this->cstiff[k];
            float wa = this->pinned[a] ? 0.0f : 1.0f;
            float wb = this->pinned[b] ? 0.0f : 1.0f;
            float wsum = wa + wb;
            if (wsum <= 0.0f) continue;
            float ka = diff * (wa / wsum);
            float kb = diff * (wb / wsum);
            if (wa > 0.0f) {
                this->px.set((size_t)a, this->px[a] + dx * ka);
                this->py.set((size_t)a, this->py[a] + dy * ka);
            }
            if (wb > 0.0f) {
                this->px.set((size_t)b, this->px[b] - dx * kb);
                this->py.set((size_t)b, this->py[b] - dy * kb);
            }
        }
        /* floor collision: clamp y and add a little friction */
        for (int i = 0; i < this->n; i++) {
            if (this->pinned[i]) continue;
            if (this->py[i] > this->floor_y) {
                this->py.set((size_t)i, this->floor_y);
                this->ox.set((size_t)i, this->px[i] + (this->ox[i] - this->px[i]) * 0.55f);
            }
        }
    }
    this->time += dt;
    this->steps++;
    if (this->wind > 0.0f) {
        this->wind *= 0.94f;
        if (this->wind < 0.5f) this->wind = 0.0f;
    }
}

/* Advance by a real frame time using a fixed 1/60 s timestep accumulator. */
int Cloth::advance(double frame_dt) {
    if (frame_dt > 0.1) frame_dt = 0.1;
    this->acc += frame_dt;
    int steps = 0;
    double fixed = 1.0 / 60.0;
    while (this->acc + 1e-9 >= fixed && steps < 6) {
        this->step(SEW_FIXED_DT);
        this->acc -= fixed;
        steps++;
    }
    if (steps == 6) this->acc = 0.0;
    return steps;
}

void Cloth::stats(float *max_stretch, float *avg_stretch, float *energy, uint64_t *checksum) {
    float mx = 0.0f;
    double sum_dev = 0.0;
    int counted = 0;
    for (int k = 0; k < this->nc; k++) {
        int a = this->ca[k];
        int b = this->cb[k];
        float dx = this->px[b] - this->px[a];
        float dy = this->py[b] - this->py[a];
        float d = sqrtf(dx * dx + dy * dy);
        float rest = this->crest[k];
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
    for (int i = 0; i < this->n; i++) {
        float vx = this->px[i] - this->ox[i];
        float vy = this->py[i] - this->oy[i];
        e += 0.5 * ((double)vx * (double)vx + (double)vy * (double)vy);
        int64_t qx = (int64_t)llround((double)this->px[i] * 1000.0);
        int64_t qy = (int64_t)llround((double)this->py[i] * 1000.0);
        h ^= (uint64_t)qx;
        h *= 1099511628211ULL;
        h ^= (uint64_t)qy;
        h *= 1099511628211ULL;
    }
    if (energy != NULL) *energy = (float)(e / (double)(this->n > 0 ? this->n : 1));
    if (checksum != NULL) *checksum = h;
}

void Cloth::move_handle(int handle, float x, float y) {
    if (handle < 0 || handle >= this->nhandles) return;
    int idx = this->handles[handle];
    this->pinx.set((size_t)idx, x);
    this->piny.set((size_t)idx, y);
    this->px.set((size_t)idx, x);
    this->py.set((size_t)idx, y);
    this->ox.set((size_t)idx, x);
    this->oy.set((size_t)idx, y);
}

void Cloth::handle_pos(int handle, float *x, float *y) {
    if (handle < 0 || handle >= this->nhandles) {
        if (x != NULL) *x = 0.0f;
        if (y != NULL) *y = 0.0f;
        return;
    }
    int idx = this->handles[handle];
    if (x != NULL) *x = this->pinx[idx];
    if (y != NULL) *y = this->piny[idx];
}

void Cloth::gust(void) {
    this->wind = 520.0f;
}

void Cloth::reset(void) {
    int cols = this->cols;
    int rows = this->rows;
    float sp = this->spacing;
    int it = this->iterations;
    this->init(cols, rows, sp, it);
}

float Cloth::scene_w(void) { return this->margin * 2.0f + (float)(this->cols - 1) * this->spacing; }
float Cloth::scene_h(void) { return this->floor_y + 40.0f; }

/* ---------- pattern export ---------- */

int Cloth::export_svg(const char *path) {
    FILE *f = fopen(path, "wb");
    if (f == NULL) return 0;
    float w = this->margin * 2.0f + (float)(this->cols - 1) * this->spacing;
    float h = this->floor_y + 40.0f;
    fprintf(f, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n");
    fprintf(f, "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"%.0f\" height=\"%.0f\" viewBox=\"0 0 %.0f %.0f\">\n",
            w, h, w, h);
    fprintf(f, "  <title>sewing-pattern %dx%d mesh (step %ld)</title>\n", this->cols, this->rows, this->steps);
    fprintf(f, "  <defs><linearGradient id=\"fabric\" x1=\"0\" y1=\"0\" x2=\"1\" y2=\"1\">"
               "<stop offset=\"0\" stop-color=\"#f2a65a\"/><stop offset=\"1\" stop-color=\"#c8553d\"/></linearGradient></defs>\n");
    fprintf(f, "  <rect x=\"0\" y=\"0\" width=\"%.0f\" height=\"%.0f\" fill=\"#1b1f2a\"/>\n", w, h);
    fprintf(f, "  <line x1=\"0\" y1=\"%.1f\" x2=\"%.0f\" y2=\"%.1f\" stroke=\"#3a4256\" stroke-width=\"1\" stroke-dasharray=\"6 6\"/>\n",
            this->floor_y, w, this->floor_y);
    fprintf(f, "  <g fill=\"none\" stroke=\"url(#fabric)\" stroke-linecap=\"round\">\n");
    for (int r = 0; r < this->rows; r++) {
        fprintf(f, "    <polyline stroke-width=\"%.1f\" points=\"", 2.2 - 0.07 * (float)r);
        for (int col = 0; col < this->cols; col++) {
            int i = r * this->cols + col;
            fprintf(f, "%.1f,%.1f ", this->px[i], this->py[i]);
        }
        fprintf(f, "\"/>\n");
    }
    for (int col = 0; col < this->cols; col++) {
        fprintf(f, "    <polyline stroke-width=\"1.2\" stroke-opacity=\"0.75\" points=\"");
        for (int r = 0; r < this->rows; r++) {
            int i = r * this->cols + col;
            fprintf(f, "%.1f,%.1f ", this->px[i], this->py[i]);
        }
        fprintf(f, "\"/>\n");
    }
    fprintf(f, "  </g>\n");
    for (int hnd = 0; hnd < this->nhandles; hnd++) {
        float x = 0.0f;
        float y = 0.0f;
        this->handle_pos(hnd, &x, &y);
        fprintf(f, "  <circle cx=\"%.1f\" cy=\"%.1f\" r=\"9\" fill=\"#ffd166\" stroke=\"#7a3b1d\" stroke-width=\"2\"/>\n", x, y);
    }
    fprintf(f, "  <text x=\"16\" y=\"24\" fill=\"#e9e4d8\" font-family=\"Helvetica, Arial, sans-serif\" font-size=\"14\">"
               "sewing-pattern %dx%d · step %ld</text>\n", this->cols, this->rows, this->steps);
    fprintf(f, "</svg>\n");
    fclose(f);
    return 1;
}

int Cloth::export_json(const char *path) {
    FILE *f = fopen(path, "wb");
    if (f == NULL) return 0;
    float max_stretch = 0.0f, avg_stretch = 0.0f, energy = 0.0f;
    uint64_t checksum = 0;
    this->stats(&max_stretch, &avg_stretch, &energy, &checksum);
    fprintf(f, "{\n");
    fprintf(f, "  \"meta\": {\"cols\": %d, \"rows\": %d, \"spacing\": %.3f, \"steps\": %ld, \"dt\": %.6f, "
               "\"iterations\": %d, \"max_stretch\": %.6f, \"avg_stretch\": %.6f, \"energy\": %.6f, \"checksum\": \"%llu\"},\n",
            this->cols, this->rows, this->spacing, this->steps, (double)SEW_FIXED_DT, this->iterations,
            max_stretch, avg_stretch, energy, (unsigned long long)checksum);
    fprintf(f, "  \"handles\": [");
    for (int hnd = 0; hnd < this->nhandles; hnd++) {
        float x = 0.0f;
        float y = 0.0f;
        this->handle_pos(hnd, &x, &y);
        fprintf(f, "%s{\"particle\": %d, \"x\": %.3f, \"y\": %.3f}", hnd > 0 ? ", " : "", this->handles[hnd], x, y);
    }
    fprintf(f, "],\n");
    fprintf(f, "  \"particles\": [\n");
    for (int i = 0; i < this->n; i++) {
        fprintf(f, "    [%.3f, %.3f, %d]%s\n", this->px[i], this->py[i], this->pinned[i] ? 1 : 0, i + 1 < this->n ? "," : "");
    }
    fprintf(f, "  ],\n");
    fprintf(f, "  \"constraints\": [\n");
    for (int k = 0; k < this->nc; k++) {
        fprintf(f, "    [%d, %d, %.3f, %.3f]%s\n", this->ca[k], this->cb[k], this->crest[k], this->cstiff[k], k + 1 < this->nc ? "," : "");
    }
    fprintf(f, "  ]\n}\n");
    fclose(f);
    return 1;
}

/* ---------- selftest ---------- */

static int sew_selftest(void) {
    int pass = 0;
    int total = 0;
    Cloth cloth;
    total++;
    int ok = cloth.init(24, 16, 28.0f, 8);
    int expect_nc = (24 - 1) * 16 + 24 * (16 - 1) + 2 * (24 - 1) * (16 - 1);
    if (ok && cloth.n == 384 && cloth.nc == expect_nc && cloth.nhandles == 3 &&
        (int)cloth.px.size() == 384 && (int)cloth.ca.size() == expect_nc) pass++;
    else printf("FAIL: init n=%d nc=%d px=%d\n", cloth.n, cloth.nc, (int)cloth.px.size());

    float mx = 0.0f, avg = 0.0f, en = 0.0f;
    uint64_t ck1 = 0, ck2 = 0;
    cloth.stats(&mx, &avg, &en, &ck1);
    total++;
    if (fabsf(mx - 1.0f) < 0.005f && en == 0.0f) pass++;
    else printf("FAIL: initial stats max=%.4f energy=%.4f\n", mx, en);

    for (int i = 0; i < 240; i++) cloth.step(SEW_FIXED_DT);
    cloth.stats(&mx, &avg, &en, &ck2);
    total++;
    if (mx < 1.15f && mx > 1.0f && avg < 0.08f && ck2 != ck1) pass++;
    else printf("FAIL: settled stats max=%.4f avg=%.4f\n", mx, avg);

    total++;
    if ((int)cloth.px.size() == 384 && (int)cloth.ca.size() == expect_nc) pass++;
    else printf("FAIL: storage grew during steps\n");

    total++;
    float hx = 0.0f, hy = 0.0f;
    cloth.handle_pos(1, &hx, &hy);
    cloth.move_handle(1, hx, hy + 140.0f);
    cloth.step(SEW_FIXED_DT);
    cloth.stats(&mx, &avg, &en, &ck1);
    int stretched = mx > 1.15f;
    cloth.move_handle(1, hx, hy);
    for (int s1 = 0; s1 < 400; s1++) cloth.step(SEW_FIXED_DT);
    cloth.stats(&mx, &avg, &en, &ck2);
    if (stretched && mx < 1.30f) pass++;
    else printf("FAIL: drag stretch reacted=%d settled_max=%.4f\n", stretched, mx);

    total++;
    float px = cloth.particle_x(cloth.handle_index(1));
    float py = cloth.particle_y(cloth.handle_index(1));
    if (fabsf(px - hx) < 0.01f && fabsf(py - hy) < 0.01f) pass++;
    else printf("FAIL: pinned handle moved to %.2f,%.2f\n", px, py);

    /* determinism: same init + same steps -> identical checksum */
    total++;
    cloth.init(24, 16, 28.0f, 8);
    cloth.wind_base = 0.0f;
    for (int s2 = 0; s2 < 120; s2++) cloth.step(SEW_FIXED_DT);
    cloth.stats(&mx, &avg, &en, &ck1);
    uint64_t first = ck1;
    cloth.init(24, 16, 28.0f, 8);
    cloth.wind_base = 0.0f;
    for (int s3 = 0; s3 < 120; s3++) cloth.step(SEW_FIXED_DT);
    cloth.stats(&mx, &avg, &en, &ck2);
    if (first == ck2 && first != 0) pass++;
    else printf("FAIL: determinism %llu vs %llu\n", (unsigned long long)first, (unsigned long long)ck2);

    /* energy decays once the cloth is at rest under gravity only */
    total++;
    float e_early = 0.0f, e_late = 0.0f;
    for (int s4 = 0; s4 < 300; s4++) cloth.step(SEW_FIXED_DT);
    cloth.stats(&mx, &avg, &e_early, &ck1);
    for (int s5 = 0; s5 < 600; s5++) cloth.step(SEW_FIXED_DT);
    cloth.stats(&mx, &avg, &e_late, &ck2);
    if (e_late <= e_early + 1e-6f) pass++;
    else printf("FAIL: energy grew %.6f -> %.6f\n", e_early, e_late);

    total++;
    const char *svg = "/tmp/sew_selftest.svg";
    const char *json = "/tmp/sew_selftest.json";
    int a = cloth.export_svg(svg);
    int b = cloth.export_json(json);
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
    int fixed = cloth.advance(1.0 / 30.0) == 2;
    if (fixed) pass++;
    else printf("FAIL: fixed timestep accumulator for 30 fps frame\n");

    printf("sewing-pattern selftest: %d/%d checks, particles=%d constraints=%d storage=%zu/%zu\n",
           pass, total, cloth.n, cloth.nc, cloth.px.size(), cloth.ca.size());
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

static char sew_pattern_buf[1048576];

int SewPattern::load(const char *path) {
    this->npieces = 0;
    this->pt_x.clear();
    this->pt_y.clear();
    this->pt_curve.clear();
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
    while (*p && this->npieces < 32) {
        while (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t') p++;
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
        int idx = this->npieces;
        this->names[idx][0] = '\0';
        this->closed[idx] = 1;
        this->npts[idx] = 0;
        this->start[idx] = (int)this->pt_x.size();
        this->perimeter[idx] = 0.0f;
        this->area[idx] = 0.0f;
        this->minx[idx] = 0.0f;
        this->miny[idx] = 0.0f;
        this->maxx[idx] = 0.0f;
        this->maxy[idx] = 0.0f;
        const char *np = strstr(start, "\"name\"");
        if (np != NULL && np < end) {
            const char *q1 = strchr(np, '"');
            if (q1 != NULL && q1 < end) {
                const char *colon = strchr(np, ':');
                if (colon != NULL && colon < end) {
                    q1 = strchr(colon, '"');
                    if (q1 != NULL && q1 < end) {
                        const char *q2 = strchr(q1 + 1, '"');
                        if (q2 != NULL && q2 < end) {
                            size_t nl = (size_t)(q2 - q1 - 1);
                            if (nl >= sizeof this->names[idx]) nl = sizeof this->names[idx] - 1;
                            memcpy(this->names[idx], q1 + 1, nl);
                            this->names[idx][nl] = '\0';
                        }
                    }
                }
            }
        }
        if (this->names[idx][0] == '\0') snprintf(this->names[idx], sizeof this->names[idx], "piece%d", idx + 1);
        const char *cp = strstr(start, "\"closed\"");
        if (cp != NULL && cp < end && strstr(cp, "false") != NULL && strstr(cp, "false") < end) this->closed[idx] = 0;
        /* points: each {"pos":{"x":..,"y":..},"kind":"..."} */
        const char *sp = start;
        while (sp < end && this->npts[idx] < SEW_MAX_POINTS) {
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
            this->pt_x.push_back(x);
            this->pt_y.push_back(y);
            this->pt_curve.push_back(curve);
            this->npts[idx]++;
            sp = py + 2;
        }
        /* measurements */
        int n = this->npts[idx];
        if (n > 0) {
            float bx0 = this->point_x(idx, 0);
            float by0 = this->point_y(idx, 0);
            float bx1 = bx0;
            float by1 = by0;
            for (int i = 0; i < n; i++) {
                float qx = this->point_x(idx, i);
                float qy = this->point_y(idx, i);
                if (qx < bx0) bx0 = qx;
                if (qx > bx1) bx1 = qx;
                if (qy < by0) by0 = qy;
                if (qy > by1) by1 = qy;
            }
            this->minx[idx] = bx0;
            this->maxx[idx] = bx1;
            this->miny[idx] = by0;
            this->maxy[idx] = by1;
            double per = 0.0, area2 = 0.0;
            int segs = this->closed[idx] ? n : n - 1;
            for (int i = 0; i < segs; i++) {
                int j = (i + 1) % n;
                double ax = (double)this->point_x(idx, i);
                double ay = (double)this->point_y(idx, i);
                double bx = (double)this->point_x(idx, j);
                double by = (double)this->point_y(idx, j);
                double dx = bx - ax;
                double dy = by - ay;
                per += sqrt(dx * dx + dy * dy);
                area2 += ax * by - bx * ay;
            }
            this->perimeter[idx] = (float)per;
            this->area[idx] = this->closed[idx] ? (float)fabs(area2 / 2.0) : 0.0f;
        }
        this->npieces++;
        p = end;
    }
    return this->npieces > 0 ? 0 : -1;
}

int SewPattern::export_svg(const char *out_path) {
    FILE *f = fopen(out_path, "w");
    if (f == NULL) return 0;
    float minx = 1e9f, miny = 1e9f, maxx = -1e9f, maxy = -1e9f;
    for (int i = 0; i < this->npieces; i++) {
        if (this->minx[i] < minx) minx = this->minx[i];
        if (this->miny[i] < miny) miny = this->miny[i];
        if (this->maxx[i] > maxx) maxx = this->maxx[i];
        if (this->maxy[i] > maxy) maxy = this->maxy[i];
    }
    float w = (maxx - minx) + 40.0f;
    float h = (maxy - miny) + 40.0f;
    fprintf(f, "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 %.0f %.0f' width='%.0f' height='%.0f'>\n", w, h, w, h);
    fprintf(f, "<rect width='100%%' height='100%%' fill='#faf8f3'/>\n");
    for (int i = 0; i < this->npieces; i++) {
        fprintf(f, "<g id='%s'><polygon points='", this->names[i][0] ? "piece" : "piece");
        for (int k = 0; k < this->npts[i]; k++) {
            fprintf(f, "%.1f,%.1f ", this->point_x(i, k) - minx + 20.0f, this->point_y(i, k) - miny + 20.0f);
        }
        fprintf(f, "' fill='none' stroke='#c0392b' stroke-width='1.5'/>");
        for (int k = 0; k < this->npts[i]; k++) {
            int cv = this->point_curve(i, k);
            fprintf(f, "<circle cx='%.1f' cy='%.1f' r='%s' fill='%s'/>", this->point_x(i, k) - minx + 20.0f,
                    this->point_y(i, k) - miny + 20.0f, cv ? "3" : "2.5", cv ? "#2980b9" : "#2c3e50");
        }
        fprintf(f, "<text x='%.1f' y='%.1f' font-family='sans-serif' font-size='11' fill='#444'>%s</text></g>\n",
                this->minx[i] - minx + 20.0f, this->miny[i] - miny + 14.0f, this->names[i]);
    }
    fprintf(f, "</svg>\n");
    fclose(f);
    return 1;
}

void SewPattern::print(void) {
    printf("pieces=%d\n", this->npieces);
    for (int i = 0; i < this->npieces; i++) {
        printf("piece %s closed=%d points=%d perimeter=%.1f area=%.1f bounds=%.1f,%.1f,%.1f,%.1f\n",
               this->names[i], this->closed[i], this->npts[i], this->perimeter[i], this->area[i],
               this->minx[i], this->miny[i], this->maxx[i], this->maxy[i]);
    }
}

/* ---------- GUI bridge ---------- */

int sew_run_gui(Cloth *g_cloth, SewPattern *g_pattern, int cols, int rows, int steps_before_show) {
    (void)cols; (void)rows; (void)steps_before_show;
    cplus_gfx_window g = {0};
    if (!cplus_gfx_open(&g, "sewing-pattern", 980, 660)) return 1;
    int running = 1;
    int show_pattern = g_pattern->npieces > 0 ? 1 : 0;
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
                else if (key == SDLK_G) g_cloth->gust();
                else if (key == SDLK_SPACE) g_cloth->paused = !g_cloth->paused;
                else if (key == SDLK_R) g_cloth->reset();
                else if (key == SDLK_S) {
                    const char *home = getenv("HOME");
                    char dir[512];
                    if (home != NULL) snprintf(dir, sizeof(dir), "%s/sewing-pattern-out", home);
                    else snprintf(dir, sizeof(dir), "/tmp/sewing-pattern-out");
                    mkdir(dir, 0755);
                    char svg_path[1024];
                    char json_path[1024];
                    snprintf(svg_path, sizeof(svg_path), "%s/sewing-pattern.svg", dir);
                    snprintf(json_path, sizeof(json_path), "%s/sewing-pattern.json", dir);
                    g_cloth->export_svg(svg_path);
                    g_cloth->export_json(json_path);
                }
            }
        }
        struct timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        double dt = (double)(now.tv_sec - prev.tv_sec) + (double)(now.tv_nsec - prev.tv_nsec) / 1e9;
        prev = now;
        if (dt > 0.1) dt = 0.1;
        g_cloth->advance(dt);
        cplus_gfx_clear(&g, 27, 31, 42);
        if (show_pattern && g_pattern->npieces > 0) {
            float pminx = 1e9f, pminy = 1e9f, pmaxx = -1e9f, pmaxy = -1e9f;
            for (int i = 0; i < g_pattern->npieces; i++) {
                if (g_pattern->minx[i] < pminx) pminx = g_pattern->minx[i];
                if (g_pattern->miny[i] < pminy) pminy = g_pattern->miny[i];
                if (g_pattern->maxx[i] > pmaxx) pmaxx = g_pattern->maxx[i];
                if (g_pattern->maxy[i] > pmaxy) pmaxy = g_pattern->maxy[i];
            }
            float pw = (pmaxx - pminx) + 80.0f;
            float ph = (pmaxy - pminy) + 80.0f;
            float ps = 880.0f / pw;
            if (ph * ps > 560.0f) ps = 560.0f / ph;
            int ox = 290;
            int oy = 0;
            for (int i = 0; i < g_pattern->npieces; i++) {
                int pn = g_pattern->npts[i];
                for (int k = 0; k < pn; k++) {
                    if (!g_pattern->closed[i] && k + 1 >= pn) break;
                    int a = k;
                    int b = (k + 1) % pn;
                    cplus_gfx_line(&g, ox + (int)((g_pattern->point_x(i, a) - pminx + 40.0f) * ps), oy + (int)((g_pattern->point_y(i, a) - pminy + 40.0f) * ps),
                                   ox + (int)((g_pattern->point_x(i, b) - pminx + 40.0f) * ps), oy + (int)((g_pattern->point_y(i, b) - pminy + 40.0f) * ps), 240, 170, 96);
                }
                for (int k = 0; k < pn; k++) {
                    int cv = g_pattern->point_curve(i, k);
                    cplus_gfx_circle(&g, ox + (int)((g_pattern->point_x(i, k) - pminx + 40.0f) * ps), oy + (int)((g_pattern->point_y(i, k) - pminy + 40.0f) * ps),
                                     4, cv ? 90 : 255, cv ? 170 : 209, cv ? 240 : 102);
                }
            }
            cplus_gfx_color(&g, 235, 232, 224);
            cplus_gfx_text(&g, 20, 20, "Pattern view (Clothing3D pattern.json)");
            for (int i = 0; i < g_pattern->npieces && i < 12; i++) {
                char pline[160];
                snprintf(pline, sizeof pline, "%-14s %d pts  perim %.1f  area %.1f", g_pattern->names[i], g_pattern->npts[i], g_pattern->perimeter[i], g_pattern->area[i]);
                cplus_gfx_text(&g, 20, 44 + i * 16, pline);
            }
            cplus_gfx_text(&g, 16, 640, "pattern view  Tab: cloth / pattern  Esc quit");
            cplus_gfx_present(&g);
            SDL_Delay(16);
            continue;
        }
        Cloth *c = g_cloth;
        float scene_w = c->scene_w();
        float scene_h = c->scene_h();
        float scale = 920.0f / scene_w;
        if (scene_h * scale > 620.0f) scale = 620.0f / scene_h;
        int ox = 20;
        int oy = 20;
        cplus_gfx_line(&g, ox, oy + (int)(c->floor_y * scale), ox + (int)(scene_w * scale), oy + (int)(c->floor_y * scale), 90, 100, 125);
        cplus_gfx_color(&g, 242, 166, 90);
        for (int k = 0; k < c->nc; k++) {
            int a = c->constraint_a(k);
            int b = c->constraint_b(k);
            if (a < 0 || a >= c->n || b < 0 || b >= c->n) continue;
            int x1 = ox + (int)(c->particle_x(a) * scale);
            int y1 = oy + (int)(c->particle_y(a) * scale);
            int x2 = ox + (int)(c->particle_x(b) * scale);
            int y2 = oy + (int)(c->particle_y(b) * scale);
            cplus_gfx_line(&g, x1, y1, x2, y2, 242, 166, 90);
        }
        for (int h = 0; h < c->nhandles; h++) {
            int idx = c->handle_index(h);
            if (idx < 0 || idx >= c->n) continue;
            cplus_gfx_circle(&g, ox + (int)(c->particle_x(idx) * scale), oy + (int)(c->particle_y(idx) * scale), 8, 255, 209, 102);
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
    CPLUS_NULLABLE const char *pattern_path = NULL;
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
            SewPattern pat;
            if (pat.load(args[i + 1]) != 0) {
                fprintf(stderr, "sewing-pattern: cannot read pattern %s\n", args[i + 1]);
                return 1;
            }
            pat.print();
            return 0;
        } else if (strcmp(args[i], "--pattern-svg") == 0 && i + 2 < argc) {
            SewPattern pat;
            if (pat.load(args[i + 1]) != 0) {
                fprintf(stderr, "sewing-pattern: cannot read pattern %s\n", args[i + 1]);
                return 1;
            }
            pat.export_svg(args[i + 2]);
            printf("wrote %s (%d pieces)\n", args[i + 2], pat.npieces);
            return 0;
        } else if (strcmp(args[i], "--pattern-gui") == 0 && i + 1 < argc) {
            pattern_path = args[i + 1];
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
    SewPattern g_pattern;
    Cloth g_cloth;
    if (pattern_gui && pattern_path != NULL) {
        if (g_pattern.load(pattern_path) != 0) {
            fprintf(stderr, "sewing-pattern: cannot read pattern %s\n", pattern_path);
            return 1;
        }
    }
    if (!g_cloth.init(cols, rows, 28.0f, iterations)) {
        fprintf(stderr, "sewing-pattern: init failed\n");
        return 1;
    }
    if (bench) {
        if (steps < 100) steps = 20000;
        struct timespec t0;
        struct timespec t1;
        clock_gettime(CLOCK_MONOTONIC, &t0);
        for (int i = 0; i < steps; i++) g_cloth.step(SEW_FIXED_DT);
        clock_gettime(CLOCK_MONOTONIC, &t1);
        double ms = (double)(t1.tv_sec - t0.tv_sec) * 1e3 + (double)(t1.tv_nsec - t0.tv_nsec) / 1e6;
        float mx = 0.0f, avg = 0.0f, en = 0.0f;
        uint64_t ck = 0;
        g_cloth.stats(&mx, &avg, &en, &ck);
        printf("steps=%d total_ms=%.3f us_per_step=%.2f steps_per_sec=%.0f max_stretch=%.4f avg_stretch=%.4f energy=%.4f checksum=%llu\n",
               steps, ms, ms * 1000.0 / (double)steps, (double)steps / (ms / 1000.0), mx, avg, en, (unsigned long long)ck);
        return 0;
    }
    if (steps >= 0) {
        for (int i = 0; i < steps; i++) g_cloth.step(SEW_FIXED_DT);
        float mx = 0.0f, avg = 0.0f, en = 0.0f;
        uint64_t ck = 0;
        g_cloth.stats(&mx, &avg, &en, &ck);
        printf("steps=%d max_stretch=%.4f avg_stretch=%.4f energy=%.4f checksum=%llu particles=%d constraints=%d\n",
               steps, mx, avg, en, (unsigned long long)ck, g_cloth.n, g_cloth.nc);
        if (svg_path != NULL) printf("svg=%s %s\n", svg_path, g_cloth.export_svg(svg_path) ? "ok" : "failed");
        if (json_path != NULL) printf("json=%s %s\n", json_path, g_cloth.export_json(json_path) ? "ok" : "failed");
        return 0;
    }
    if (svg_path != NULL) {
        if (!g_cloth.export_svg(svg_path)) return 1;
        printf("wrote %s\n", svg_path);
    }
    if (json_path != NULL) {
        if (!g_cloth.export_json(json_path)) return 1;
        printf("wrote %s\n", json_path);
    }
    if (svg_path != NULL || json_path != NULL) {
        return 0;
    }
    for (int wi = 0; wi < warm; wi++) g_cloth.step(SEW_FIXED_DT);
    int rc = sew_run_gui(&g_cloth, &g_pattern, cols, rows, warm);
    return rc;
}
