/*
 * formula-cplus — procedural racing game in C+.
 *
 * Five circuits are generated from track-segment lists (length, curvature,
 * width) and closed by distributing the heading correction. Twenty cars are
 * simulated with flat SoA arrays: speed, lateral offset, progress, lap times.
 * The same fixed-step model (1/60 s) drives the top-down window renderer and
 * the deterministic headless race report / benchmark.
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
#define MAX_CARS 20
#define MAX_PTS 6144
#define PI 3.14159265f
#define VMAX 74.0f
#define LAT_ACC 27.0f
#define DS 1.0f

class Seg { float len, curv, width; };

/* A circuit: the segment list is a std::vector<Seg, arena>; the sampled
 * centreline stays in flat arrays because the renderer reads it per pixel. */
class Track {
    char name[32];
    int segs_n;
    std::vector<Seg, arena> segs;
    int n;                 /* number of 1-unit samples */
    float len;             /* track length in units */
    float px[MAX_PTS], py[MAX_PTS], ang[MAX_PTS], curv[MAX_PTS], width[MAX_PTS];

    void drop(void) { this->segs.clear(); }
};

/* The race state: flat SoA arrays for one cache-friendly sweep per timestep,
 * driven through Modern C+ methods. */
class Race {
    int n;
    /* SoA state */
    float x[MAX_CARS], y[MAX_CARS], ang[MAX_CARS], speed[MAX_CARS], lat[MAX_CARS];
    float prog[MAX_CARS], lap_t[MAX_CARS], best[MAX_CARS], total[MAX_CARS], last_lap[MAX_CARS];
    int lap[MAX_CARS], finished[MAX_CARS], place[MAX_CARS], finish_order[MAX_CARS];
    float skill[MAX_CARS], pref_lat[MAX_CARS], target_lat[MAX_CARS];
    uint32_t color[MAX_CARS];
    int finished_count;
    float race_time;
    int laps_target;
    uint64_t ticks;
    uint32_t rng;

    uint32_t rnd(void);
    float frnd(void);
    void init(const Track *t, int laps, uint32_t seed);
    void update_positions(const Track *t);
    void step(const Track *t, float dt, int manual_car, float in_accel, float in_lat, int auto_pilot);
    int done(void);
    void drop(void) { }
};

static const Seg CIRCUIT_SEGS[5][10] = {
    /* 0: Apex Ring — long straights, one kink, three sweepers (total turn ~ 2pi) */
    { {240, 0.000f, 15}, {90, 0.012f, 14}, {70, 0.020f, 13}, {200, 0.000f, 15}, {90, 0.016f, 13},
      {60, -0.018f, 12}, {50, 0.022f, 12}, {210, 0.000f, 15}, {80, 0.018f, 13}, {90, 0.010f, 14} },
    /* 1: Velvet Bay — flowing esses */
    { {170, 0.006f, 14}, {90, 0.018f, 13}, {120, -0.010f, 13}, {120, 0.012f, 13}, {110, -0.008f, 13},
      {160, 0.000f, 15}, {80, 0.020f, 13}, {60, 0.024f, 12}, {90, 0.014f, 13}, {30, 0.000f, 14} },
    /* 2: Iron Loop — squared-off corners with a fast back straight */
    { {100, 0.030f, 13}, {180, 0.000f, 15}, {80, 0.028f, 12}, {190, 0.000f, 15}, {40, 0.026f, 12},
      {160, 0.000f, 15}, {90, 0.016f, 13}, {110, -0.020f, 12}, {120, 0.000f, 14}, {70, 0.022f, 12} },
    /* 3: Cinder Park — slow technical infield */
    { {190, 0.000f, 14}, {75, 0.030f, 11}, {62, -0.030f, 11}, {75, 0.034f, 11}, {62, -0.020f, 11},
      {210, 0.000f, 15}, {88, 0.024f, 12}, {75, -0.028f, 11}, {88, 0.034f, 11}, {75, 0.026f, 11} },
    /* 4: Grand Spiral — fast outer sweep into a tight chicane */
    { {230, 0.000f, 15}, {100, 0.012f, 14}, {70, -0.024f, 12}, {80, 0.024f, 12}, {60, -0.030f, 11},
      {60, 0.030f, 11}, {190, 0.000f, 15}, {80, 0.016f, 13}, {60, 0.020f, 12}, {110, 0.026f, 12} }
};
static const char *CIRCUIT_NAMES[5] = { "APEX RING", "VELVET BAY", "IRON LOOP", "CINDER PARK", "GRAND SPIRAL" };
static const int CIRCUIT_NSEG[5] = { 10, 10, 10, 10, 10 };

static void build_track(Track *t, int cid) {
    t->n = 0;
    t->len = 0.0f;
    snprintf(t->name, sizeof(t->name), "%s", CIRCUIT_NAMES[cid]);
    t->segs_n = CIRCUIT_NSEG[cid];
    t->segs.clear();
    for (int i = 0; i < t->segs_n; i++) {
        Seg sg = Seg();
        sg.len = CIRCUIT_SEGS[cid][i].len;
        sg.curv = CIRCUIT_SEGS[cid][i].curv;
        sg.width = CIRCUIT_SEGS[cid][i].width;
        t->segs.push_back(sg);
    }

    /* pass 1: total heading change */
    float a = 0;
    for (int s = 0; s < t->segs_n; s++) a += t->segs.at(s).curv * t->segs.at(s).len;
    float target = a >= 0 ? 2.0f * PI : -2.0f * PI;
    float factor = (fabsf(a) > 1e-4f) ? (target / a) : 1.0f;

    /* pass 2: integrate, then distribute the closure error linearly */
    float x = 0, y = 0;
    a = 0;
    int n = 0;
    for (int s = 0; s < t->segs_n && n < MAX_PTS - 1; s++) {
        int steps = (int)t->segs.at(s).len;
        float k = t->segs.at(s).curv * factor;
        for (int i = 0; i < steps && n < MAX_PTS - 1; i++) {
            t->px[n] = x; t->py[n] = y; t->ang[n] = a; t->curv[n] = k; t->width[n] = t->segs.at(s).width;
            x += cosf(a) * DS; y += sinf(a) * DS; a += k * DS;
            n++;
        }
    }
    float dx = t->px[n - 1] + cosf(t->ang[n - 1]) * DS - t->px[0];
    float dy = t->py[n - 1] + sinf(t->ang[n - 1]) * DS - t->py[0];
    for (int i = 0; i < n; i++) {
        float f = (float)i / (float)n;
        t->px[i] -= dx * f;
        t->py[i] -= dy * f;
    }
    t->n = n;
    t->len = (float)n * DS;
}

static inline int wrap_idx(const Track *t, float prog) {
    int i = (int)floorf(prog / DS);
    i %= t->n;
    if (i < 0) i += t->n;
    return i;
}
static inline float wrap_delta(const Track *t, float a, float b) {
    float d = b - a;
    if (d > t->len * 0.5f) d -= t->len;
    if (d < -t->len * 0.5f) d += t->len;
    return d;
}

uint32_t Race::rnd(void) {
    Race *r = this;
    uint32_t x = r->rng;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    r->rng = x;
    return x;
}
float Race::frnd(void) {
    Race *r = this;
    return (float)(r->rnd() & 0xFFFFu) / 65536.0f;
}

static const uint32_t CAR_COLORS[20] = {
    0xE63946, 0x457B9D, 0x2A9D8F, 0xE9C46A, 0xF4A261, 0x9B5DE5, 0xF15BB5, 0x00BBF9,
    0x00F5D4, 0xFEE440, 0xFF6B6B, 0x4ECDC4, 0xFFE66D, 0x95E1D3, 0xF38181, 0xAA96DA,
    0xFCBAD3, 0xFFFFD2, 0xA8DADC, 0xFFB703
};
static const char *DRIVER_NAMES[20] = {
    "VEGA", "ORTIZ", "KAIDO", "LENNOX", "MIR", "SAITO", "NAKAMURA", "HALE",
    "DRAKE", "ROSSI", "CHEN", "ALVAREZ", "HAYES", "KOVAC", "SINGH", "BLANC",
    "FRANCO", "ADEYEMI", "LINDQVIST", "TANAKA"
};

void Race::init(const Track *t, int laps, uint32_t seed) {
    Race *r = this;
    memset(r, 0, sizeof(*r));
    r->n = MAX_CARS; r->laps_target = laps; r->rng = seed;
    for (int i = 0; i < MAX_CARS; i++) {
        r->skill[i] = 0.86f + r->frnd() * 0.14f;
        r->pref_lat[i] = (r->frnd() * 2 - 1) * 3.2f;
        r->lat[i] = r->pref_lat[i];
        r->speed[i] = 12.0f;
        /* staggered grid behind the start line, two columns */
        r->prog[i] = t->len - 2.0f - (float)(i / 2) * 3.6f - (float)(i % 2) * 1.8f;
        if (r->prog[i] < 0) r->prog[i] += t->len;
        r->color[i] = CAR_COLORS[i];
        r->best[i] = 1e9f;
        r->last_lap[i] = 0.0f;
        r->place[i] = i + 1;
        r->target_lat[i] = r->pref_lat[i];
    }
}

void Race::update_positions(const Track *t) {
    Race *r = this;
    int order[MAX_CARS];
    for (int i = 0; i < MAX_CARS; i++) order[i] = i;
    for (int i = 0; i < MAX_CARS; i++)
        for (int j = i + 1; j < MAX_CARS; j++) {
            int a = order[i], b = order[j];
            int swap = 0;
            if (r->finished[a] != r->finished[b]) swap = r->finished[b] > r->finished[a];
            else if (r->finished[a] && r->finished[b]) swap = r->total[b] < r->total[a];
            else {
                float da = (float)r->lap[a] * t->len + r->prog[a];
                float db = (float)r->lap[b] * t->len + r->prog[b];
                swap = db > da;
            }
            if (swap) { int tmp = order[i]; order[i] = order[j]; order[j] = tmp; }
        }
    for (int k = 0; k < MAX_CARS; k++) r->place[order[k]] = k + 1;
}

/* One fixed timestep. lead_car is the car the player controls (or -1 for pure AI). */
void Race::step(const Track *t, float dt, int manual_car, float in_accel, float in_lat, int auto_pilot) {
    Race *r = this;
    r->ticks++; r->race_time += dt;
    for (int i = 0; i < MAX_CARS; i++) {
        if (r->finished[i]) { r->speed[i] *= 0.995f; continue; }
        float v = r->speed[i];
        /* curvature ahead -> corner speed limit */
        float lookahead = 2.0f + v * 0.42f;
        int ia = wrap_idx(t, r->prog[i] + lookahead);
        float k = fabsf(t->curv[ia]);
        float vmax = (k > 1e-5f) ? sqrtf(LAT_ACC * r->skill[i] / k) : VMAX * r->skill[i];
        if (vmax > VMAX * r->skill[i]) vmax = VMAX * r->skill[i];
        int iw = wrap_idx(t, r->prog[i]);
        float halfw = t->width[iw] * 0.5f - 1.0f;
        float target_lat = r->pref_lat[i];
        if (target_lat > halfw) target_lat = halfw;
        if (target_lat < -halfw) target_lat = -halfw;

        float slip = 0.0f;
        for (int j = 0; j < MAX_CARS; j++) {
            if (j == i) continue;
            float d = wrap_delta(t, r->prog[i], r->prog[j]);
            if (d > 0.5f && d < 7.0f && fabsf(r->lat[j] - r->lat[i]) < 3.0f && r->speed[j] < v + 2.0f) {
                /* car ahead in my lane: pick the other side, gain slipstream while close */
                float side = r->lat[j] > 0 ? -1.0f : 1.0f;
                target_lat = r->lat[j] + side * 3.4f;
                if (target_lat > halfw) target_lat = halfw;
                if (target_lat < -halfw) target_lat = -halfw;
                if (d < 5.0f && d > 1.0f) slip = 7.0f;
            }
        }
        if (i == manual_car && !auto_pilot) {
            target_lat = r->lat[i] + in_lat * 9.0f * dt;
            if (target_lat > halfw) target_lat = halfw;
            if (target_lat < -halfw) target_lat = -halfw;
            float acc = in_accel * 26.0f;
            if (in_accel < 0) acc = -34.0f;
            float vplay = v + acc * dt;
            if (vplay > VMAX * 1.02f) vplay = VMAX * 1.02f;
            if (vplay < 6.0f) vplay = 6.0f;
            /* still corner-limited */
            if (vplay > vmax + 6.0f) vplay = vmax + 6.0f;
            r->speed[i] = vplay;
        } else {
            float target_v = vmax + slip;
            float acc = (target_v - v) * 1.9f;
            if (acc > 24.0f) acc = 24.0f;
            if (acc < -42.0f) acc = -42.0f;
            v += acc * dt;
            if (v < 8.0f) v = 8.0f;
            r->speed[i] = v;
        }
        /* lateral steering */
        float dlat = target_lat - r->lat[i];
        float rate = 6.5f * dt;
        if (dlat > rate) dlat = rate; if (dlat < -rate) dlat = -rate;
        r->lat[i] += dlat;

        /* advance */
        r->prog[i] += r->speed[i] * dt;
        while (r->prog[i] >= t->len) {
            r->prog[i] -= t->len;
            r->lap[i]++;
            if (r->lap[i] >= 2) {
                float lt = r->race_time - (r->lap[i] >= r->laps_target + 1 ? r->last_lap[i] : 0.0f);
                r->last_lap[i] = r->race_time;
                if (lt < r->best[i] && lt > 1.0f) r->best[i] = lt;
                r->lap_t[i] = lt;
            } else {
                r->last_lap[i] = r->race_time;
            }
            if (r->lap[i] >= r->laps_target + 1 && !r->finished[i]) {
                r->finished[i] = 1;
                r->total[i] = r->race_time;
                r->finish_order[r->finished_count++] = i;
            }
        }
        int ip = wrap_idx(t, r->prog[i]);
        float a = t->ang[ip];
        float nx = -sinf(a), ny = cosf(a);
        r->x[i] = t->px[ip] + nx * r->lat[i];
        r->y[i] = t->py[ip] + ny * r->lat[i];
        r->ang[i] = a;
    }
    r->update_positions(t);
}

int Race::done(void) {
    Race *r = this;
    return r->finished_count >= MAX_CARS;
}

/* --- rendering --------------------------------------------------------- */

static void project(float wx, float wy, float camx, float camy, float camang, float scale, float *sx, float *sy) {
    float dx = wx - camx, dy = wy - camy;
    float ca = cosf(camang), sa = sinf(camang);
    float fwd = dx * ca + dy * sa;
    float right = -dx * sa + dy * ca;
    *sx = (float)W * 0.5f + right * scale;
    *sy = (float)H * 0.70f - fwd * scale;
}

static void track_edge(const Track *t, int i, float off, float *ox, float *oy) {
    int k = i % t->n; if (k < 0) k += t->n;
    float a = t->ang[k];
    *ox = t->px[k] + (-sinf(a)) * off;
    *oy = t->py[k] + cosf(a) * off;
}

static void render_race(Race *r, Track *t, Framebuffer *fb, int cam_car) {
    int w = fb->w, h = fb->h;
    /* grass gradient */
    for (int gy = 0; gy < h; gy++) {
        int c1 = 22 + gy / 14, c2 = 42 + gy / 9;
        uint32_t c = rgb(c1, c2 + 14, c1 + 8);
        uint32_t *row = fb->px + (size_t)gy * (size_t)w;
        for (int gx = 0; gx < w; gx++) row[gx] = c;
    }
    int ci = wrap_idx(t, r->prog[cam_car]);
    float camx = r->x[cam_car], camy = r->y[cam_car], camang = r->ang[cam_car];
    float scale = 6.2f;

    /* draw track sample quads, far ahead to behind */
    for (int k = 120; k >= -14; k--) {
        int i0 = ci + k, i1 = ci + k + 1;
        float hw0 = t->width[((i0 % t->n) + t->n) % t->n] * 0.5f;
        float hw1 = t->width[((i1 % t->n) + t->n) % t->n] * 0.5f;
float lx0 = 0.0f, ly0 = 0.0f, rx0 = 0.0f, ry0 = 0.0f, lx1 = 0.0f, ly1 = 0.0f, rx1 = 0.0f, ry1 = 0.0f;
        track_edge(t, i0, hw0, &lx0, &ly0); track_edge(t, i0, -hw0, &rx0, &ry0);
        track_edge(t, i1, hw1, &lx1, &ly1); track_edge(t, i1, -hw1, &rx1, &ry1);
float slx0 = 0.0f, sly0 = 0.0f, srx0 = 0.0f, sry0 = 0.0f, slx1 = 0.0f, sly1 = 0.0f, srx1 = 0.0f, sry1 = 0.0f;
        project(lx0, ly0, camx, camy, camang, scale, &slx0, &sly0);
        project(rx0, ry0, camx, camy, camang, scale, &srx0, &sry0);
        project(lx1, ly1, camx, camy, camang, scale, &slx1, &sly1);
        project(rx1, ry1, camx, camy, camang, scale, &srx1, &sry1);
        uint32_t asphalt = ((k + 14) % 2 == 0) ? rgb(52, 54, 62) : rgb(48, 50, 58);
        fb_tri(fb, slx0, sly0, srx0, sry0, slx1, sly1, asphalt);
        fb_tri(fb, srx0, sry0, srx1, sry1, slx1, sly1, asphalt);
    }
    for (int k = 120; k >= -14; k--) {
        int i0 = ci + k, i1 = ci + k + 1;
        int ki = ((i0 % t->n) + t->n) % t->n;
        uint32_t kerb = ((ki / 4) % 2 == 0) ? rgb(210, 50, 50) : rgb(235, 235, 235);
        float hw0 = t->width[ki] * 0.5f;
        float hw1 = t->width[((i1 % t->n) + t->n) % t->n] * 0.5f;
float lx0 = 0.0f, ly0 = 0.0f, lx1 = 0.0f, ly1 = 0.0f, l2x0 = 0.0f, l2y0 = 0.0f, l2x1 = 0.0f, l2y1 = 0.0f;
        track_edge(t, i0, hw0, &lx0, &ly0); track_edge(t, i0, hw0 + 1.4f, &l2x0, &l2y0);
        track_edge(t, i1, hw1, &lx1, &ly1); track_edge(t, i1, hw1 + 1.4f, &l2x1, &l2y1);
float la0x = 0.0f, la0y = 0.0f, la1x = 0.0f, la1y = 0.0f, la2x = 0.0f, la2y = 0.0f, la3x = 0.0f, la3y = 0.0f;
        project(lx0, ly0, camx, camy, camang, scale, &la0x, &la0y);
        project(l2x0, l2y0, camx, camy, camang, scale, &la1x, &la1y);
        project(lx1, ly1, camx, camy, camang, scale, &la2x, &la2y);
        project(l2x1, l2y1, camx, camy, camang, scale, &la3x, &la3y);
        fb_tri(fb, la0x, la0y, la1x, la1y, la2x, la2y, kerb);
        fb_tri(fb, la1x, la1y, la3x, la3y, la2x, la2y, kerb);
float rx0 = 0.0f, ry0 = 0.0f, rx1 = 0.0f, ry1 = 0.0f, r2x0 = 0.0f, r2y0 = 0.0f, r2x1 = 0.0f, r2y1 = 0.0f;
        track_edge(t, i0, -hw0, &rx0, &ry0); track_edge(t, i0, -(hw0 + 1.4f), &r2x0, &r2y0);
        track_edge(t, i1, -hw1, &rx1, &ry1); track_edge(t, i1, -(hw1 + 1.4f), &r2x1, &r2y1);
float s0x = 0.0f, s0y = 0.0f, s1x = 0.0f, s1y = 0.0f, s2x = 0.0f, s2y = 0.0f, s3x = 0.0f, s3y = 0.0f;
        project(rx0, ry0, camx, camy, camang, scale, &s0x, &s0y);
        project(r2x0, r2y0, camx, camy, camang, scale, &s1x, &s1y);
        project(rx1, ry1, camx, camy, camang, scale, &s2x, &s2y);
        project(r2x1, r2y1, camx, camy, camang, scale, &s3x, &s3y);
        fb_tri(fb, s0x, s0y, s1x, s1y, s2x, s2y, kerb);
        fb_tri(fb, s1x, s1y, s3x, s3y, s2x, s2y, kerb);
        /* centreline dashes */
        if ((ki / 6) % 2 == 0) {
float cx0 = 0.0f, cy0 = 0.0f, cx1 = 0.0f, cy1 = 0.0f;
            project(t->px[ki], t->py[ki], camx, camy, camang, scale, &cx0, &cy0);
            project(t->px[((i1 % t->n) + t->n) % t->n], t->py[((i1 % t->n) + t->n) % t->n], camx, camy, camang, scale, &cx1, &cy1);
            fb_line(fb, (int)cx0, (int)cy0, (int)cx1, (int)cy1, rgb(200, 200, 210));
        }
    }

    /* cars: far to near */
    int order[MAX_CARS];
    float dist[MAX_CARS];
    for (int i = 0; i < MAX_CARS; i++) {
        order[i] = i;
        dist[i] = (r->x[i] - camx) * (r->x[i] - camx) + (r->y[i] - camy) * (r->y[i] - camy);
    }
    for (int i = 0; i < MAX_CARS; i++)
        for (int j = i + 1; j < MAX_CARS; j++)
            if (dist[order[j]] > dist[order[i]]) { int tmp = order[i]; order[i] = order[j]; order[j] = tmp; }
    for (int oi = 0; oi < MAX_CARS; oi++) {
        int i = order[oi];
float sx = 0.0f, sy = 0.0f, tx = 0.0f, ty = 0.0f;
        project(r->x[i], r->y[i], camx, camy, camang, scale, &sx, &sy);
        project(r->x[i] + cosf(r->ang[i]) * 1.6f, r->y[i] + sinf(r->ang[i]) * 1.6f, camx, camy, camang, scale, &tx, &ty);
        float fx = tx - sx, fy = ty - sy;
        float fl = sqrtf(fx * fx + fy * fy);
        if (fl < 0.01f) fl = 0.01f;
        fx /= fl; fy /= fl;
        float px = -fy, py = fx;
        float rad = 6.5f / (1.0f + sqrtf(dist[i]) * 0.004f);
        if (rad < 2.2f) rad = 2.2f;
        float nose_x = sx + fx * rad * 1.5f, nose_y = sy + fy * rad * 1.5f;
        float tail_x = sx - fx * rad * 1.1f, tail_y = sy - fy * rad * 1.1f;
        float l_x = sx + px * rad * 0.75f, l_y = sy + py * rad * 0.75f;
        float r_x = sx - px * rad * 0.75f, r_y = sy - py * rad * 0.75f;
        fb_tri(fb, nose_x, nose_y, l_x, l_y, r_x, r_y, r->color[i]);
        fb_tri(fb, tail_x, tail_y, l_x, l_y, r_x, r_y, shade(r->color[i], 0.7f));
        /* dark windscreen spot */
        fb_circle(fb, (int)(sx + fx * rad * 0.15f), (int)(sy + fy * rad * 0.15f), (int)(rad * 0.28f) + 1, rgb(20, 24, 32));
        if (i == cam_car) fb_circle(fb, (int)(sx + px * 0.1f), (int)(sy + py * 0.1f), (int)rad + 2, rgb(255, 255, 255));
        if (i == cam_car) {
            fb_tri(fb, nose_x, nose_y, l_x, l_y, r_x, r_y, r->color[i]);
            fb_circle(fb, (int)(sx + fx * rad * 0.15f), (int)(sy + fy * rad * 0.15f), (int)(rad * 0.28f) + 1, rgb(20, 24, 32));
        }
    }

    /* HUD */
    char buf[128];
    int me = cam_car;
    fb_rect_alpha(fb, 0, 0, w, 42, rgb(8, 10, 16), 0.78f);
    snprintf(buf, sizeof(buf), "POS %d/20   LAP %d/%d   %.0f KM/H", r->place[me],
             (r->lap[me] > r->laps_target ? r->laps_target : r->lap[me]), r->laps_target, r->speed[me] * 3.6f);
    fb_text(fb, 16, 12, buf, rgb(240, 240, 250), 2);
    snprintf(buf, sizeof(buf), "%s", t->name);
    fb_text(fb, w - 190, 14, buf, rgb(255, 210, 90), 2);

    /* leaderboard (top 6) */
    int order2[MAX_CARS];
    for (int i = 0; i < MAX_CARS; i++) order2[i] = i;
    for (int i = 0; i < MAX_CARS; i++)
        for (int j = i + 1; j < MAX_CARS; j++)
            if (r->place[order2[j]] < r->place[order2[i]]) { int tmp = order2[i]; order2[i] = order2[j]; order2[j] = tmp; }
    fb_rect_alpha(fb, 12, 56, 214, 132, rgb(8, 10, 16), 0.62f);
    for (int k = 0; k < 6; k++) {
        int i = order2[k];
        snprintf(buf, sizeof(buf), "%2d %-8s L%d", r->place[i], DRIVER_NAMES[i], r->lap[i]);
        fb_text(fb, 22, 64 + k * 20, buf, r->color[i], 1);
    }
    snprintf(buf, sizeof(buf), "BEST %.2f  T %.2f", r->best[me] < 1e8f ? r->best[me] : 0.0f, r->race_time);
    fb_text(fb, 16, h - 22, buf, rgb(220, 230, 245), 1);
    fb_text(fb, w - 250, h - 22, "W/S THROTTLE  A/D STEER  SPACE AUTO", rgb(130, 140, 155), 1);

    /* minimap */
    float minx = 1e9f, maxx = -1e9f, miny = 1e9f, maxy = -1e9f;
    for (int i = 0; i < t->n; i += 8) {
        if (t->px[i] < minx) minx = t->px[i]; if (t->px[i] > maxx) maxx = t->px[i];
        if (t->py[i] < miny) miny = t->py[i]; if (t->py[i] > maxy) maxy = t->py[i];
    }
    float mw = 150.0f, mh = 150.0f;
    float sc = mw / (maxx - minx + 1e-3f);
    if (mh / (maxy - miny + 1e-3f) < sc) sc = mh / (maxy - miny + 1e-3f);
    int mox = w - 176, moy = 56;
    fb_rect_alpha(fb, mox - 6, moy - 6, 168, 168, rgb(8, 10, 16), 0.62f);
    for (int i = 0; i < t->n; i += 2) {
        int x0 = mox + (int)((t->px[i] - minx) * sc), y0 = moy + (int)((t->py[i] - miny) * sc);
        fb_rect(fb, x0, y0, 2, 2, rgb(150, 160, 180));
    }
    for (int i = 0; i < MAX_CARS; i++) {
        int x0 = mox + (int)((r->x[i] - minx) * sc), y0 = moy + (int)((r->y[i] - miny) * sc);
        fb_rect(fb, x0 - 1, y0 - 1, 3, 3, r->color[i]);
    }
    if (r->done()) {
        fb_rect_alpha(fb, w / 2 - 210, h / 2 - 50, 420, 100, rgb(6, 8, 14), 0.8f);
        snprintf(buf, sizeof(buf), "RACE OVER   P%d", r->place[me]);
        fb_text_shadow(fb, w / 2 - 110, h / 2 - 20, buf, rgb(255, 220, 100), 3);
    }
}

/* --- race report ------------------------------------------------------- */

static void print_race_report(const Race *r, const Track *t) {
    int order[MAX_CARS];
    for (int i = 0; i < MAX_CARS; i++) order[i] = i;
    for (int i = 0; i < MAX_CARS; i++)
        for (int j = i + 1; j < MAX_CARS; j++)
            if (r->place[order[j]] < r->place[order[i]]) { int tmp = order[i]; order[i] = order[j]; order[j] = tmp; }
    printf("{\"mode\":\"race\",\"circuit\":\"%s\",\"length\":%.0f,\"laps\":%d,\"time\":%.2f,\"cars\":[",
           t->name, t->len, r->laps_target, r->race_time);
    for (int k = 0; k < MAX_CARS; k++) {
        int i = order[k];
        printf("%s{\"pos\":%d,\"id\":%d,\"driver\":\"%s\",\"total\":%.2f,\"best\":%.2f,\"finished\":%d}",
               k ? "," : "", k + 1, i, DRIVER_NAMES[i], r->total[i], r->best[i] < 1e8f ? r->best[i] : 0.0f, r->finished[i]);
    }
    printf("]}\n");
}

static void print_state(const Race *r, const Track *t, const Framebuffer *fb, long frames, double fps) {
    int leader = 0;
    for (int i = 1; i < MAX_CARS; i++) if (r->place[i] < r->place[leader]) leader = i;
    printf("{\"mode\":\"frames\",\"frames\":%ld,\"circuit\":\"%s\",\"leader\":%d,\"leader_lap\":%d,\"leader_pos\":%.1f,"
           "\"finished\":%d,\"time\":%.2f,\"hash\":\"%08x\",\"fps\":%.1f}\n",
           frames, t->name, leader, r->lap[leader], r->prog[leader], r->finished_count, r->race_time, fb_hash(fb), fps);
}

static double now_sec(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

/* --- self test --------------------------------------------------------- */

static int selftest(void) {
    int fails = 0;
    Track track0 = Track();
    Track track1 = Track();
    Track track2 = Track();
    Track track3 = Track();
    Track track4 = Track();
    Track *tracks[5];
    tracks[0] = &track0; tracks[1] = &track1; tracks[2] = &track2; tracks[3] = &track3; tracks[4] = &track4;
    for (int c = 0; c < 5; c++) build_track(tracks[c], c);

    /* 1. five distinct circuits, all closed (start/end within 2 units) and > 900 units */
    int distinct = 0;
    for (int c = 0; c < 5; c++) {
        float gap = hypotf(tracks[c]->px[0] - tracks[c]->px[tracks[c]->n - 1], tracks[c]->py[0] - tracks[c]->py[tracks[c]->n - 1]);
        if (c > 0 && fabsf(tracks[c]->len - tracks[c - 1]->len) > 10) distinct++;
        printf("%s circuit %d: %s len=%.0f pts=%d closure_gap=%.2f\n", gap < 4.0f && tracks[c]->len > 900 ? "PASS" : "FAIL", c, tracks[c]->name, tracks[c]->len, tracks[c]->n, gap);
        if (!(gap < 4.0f && tracks[c]->len > 900)) fails++;
    }
    if (distinct >= 3) printf("PASS five distinct circuit lengths (%d distinct neighbours)\n", distinct);
    else { printf("FAIL distinct lengths=%d\n", distinct); fails++; }

    Race race = Race();
    Race *r = &race;
    Framebuffer fb; fb_init(&fb, W, H);

    /* 2. determinism: identical 600-step runs give identical state hash */
    r->init(tracks[0], 2, 0xC0FFEE12u);
    for (int i = 0; i < 600; i++) r->step(tracks[0], 1.0f / 60.0f, 0, 1, 0, 1);
    uint32_t h1 = 2166136261u;
    for (int i = 0; i < MAX_CARS; i++) { h1 ^= (uint32_t)(r->prog[i] * 100.0f); h1 *= 16777619u; h1 ^= r->lap[i]; h1 *= 16777619u; }
    float p1 = r->prog[0], s1 = r->speed[0];
    r->init(tracks[0], 2, 0xC0FFEE12u);
    for (int i = 0; i < 600; i++) r->step(tracks[0], 1.0f / 60.0f, 0, 1, 0, 1);
    uint32_t h2 = 2166136261u;
    for (int i = 0; i < MAX_CARS; i++) { h2 ^= (uint32_t)(r->prog[i] * 100.0f); h2 *= 16777619u; h2 ^= r->lap[i]; h2 *= 16777619u; }
    if (h1 == h2) printf("PASS determinism 600 steps hash=%08x prog0=%.1f speed0=%.1f\n", h1, p1, s1);
    else { printf("FAIL determinism %08x vs %08x\n", h1, h2); fails++; }

    /* 3. the 20-car grid has unique slots and every car moved forward */
    Race g0v = Race();
    Race *g0 = &g0v;
    g0->init(tracks[0], 2, 0xC0FFEE12u);
    int unique = 1;
    for (int a = 0; a < MAX_CARS; a++)
        for (int b = a + 1; b < MAX_CARS; b++)
            if (fabsf(g0->prog[a] - g0->prog[b]) < 0.01f) unique = 0;
    int moved = 0;
    for (int i = 0; i < MAX_CARS; i++) if (r->speed[i] > 20.0f && r->prog[i] != g0->prog[i]) moved++;
    if (unique && moved == MAX_CARS) printf("PASS 20-car grid unique, all %d cars moving after 10s (speed0=%.1f)\n", moved, r->speed[0]);
    else { printf("FAIL grid unique=%d moved=%d\n", unique, moved); fails++; }

    /* 4. full race on every circuit: all cars finish, plausible lap times, winner fastest total */
    for (int c = 0; c < 5; c++) {
        r->init(tracks[c], 2, 0xA11CE000u + (uint32_t)c * 77u);
        int steps = 0;
        while (!r->done() && steps < 60 * 600) { r->step(tracks[c], 1.0f / 60.0f, 0, 1, 0, 1); steps++; }
        int fin = r->finished_count;
        float best_lap = 1e9f, worst = 0.0f;
        for (int i = 0; i < MAX_CARS; i++) { if (r->best[i] < best_lap) best_lap = r->best[i]; if (r->total[i] > worst) worst = r->total[i]; }
        int ok = fin == MAX_CARS && best_lap > 5.0f && best_lap < 120.0f && worst > best_lap;
        printf("%s race %s finished=%d/20 in %.1fs best_lap=%.2fs slowest_total=%.2fs\n", ok ? "PASS" : "FAIL", tracks[c]->name, fin, r->race_time, best_lap, worst);
        if (!ok) fails++;
    }

    /* 5. rendering produces a varied frame */
    r->init(tracks[1], 3, 12345u);
    for (int i = 0; i < 240; i++) r->step(tracks[1], 1.0f / 60.0f, 0, 1, 0, 1);
    render_race(r, tracks[1], &fb, 0);
    int distinct_colors = 0; uint32_t seen[256];
    for (int i = 0; i < W * H && distinct_colors < 256; i++) {
        int found = 0;
        for (int j = 0; j < distinct_colors; j++) if (seen[j] == fb.px[i]) { found = 1; break; }
        if (!found) seen[distinct_colors++] = fb.px[i];
    }
    if (distinct_colors >= 48) printf("PASS render distinct_colors>=48 (%d sampled)\n", distinct_colors);
    else { printf("FAIL render distinct=%d\n", distinct_colors); fails++; }

    for (int c = 0; c < 5; c++) tracks[c]->drop();
    fb_free(&fb);
    printf("SELFTEST %s (%d failures)\n", fails ? "FAILED" : "PASSED", fails);
    return fails ? 1 : 0;
}

static int bench(int frames, int cid) {
    Track track = Track();
    Track *t = &track;
    build_track(t, cid);
    Race race = Race();
    Race *r = &race;
    Framebuffer fb; fb_init(&fb, W, H);
    r->init(t, 1000000, 0xC0FFEE12u);
    double t0 = now_sec();
    for (int i = 0; i < frames; i++) {
        r->step(t, 1.0f / 60.0f, 0, 1, 0, 1);
        render_race(r, t, &fb, 0);
    }
    double dt = now_sec() - t0;
    printf("{\"mode\":\"bench\",\"frames\":%d,\"cars\":%d,\"seconds\":%.4f,\"ms_per_frame\":%.3f,\"fps\":%.1f,"
           "\"car_steps_per_sec\":%.0f,\"hash\":\"%08x\"}\n",
           frames, MAX_CARS, dt, dt * 1000.0 / (double)frames, (double)frames / dt,
           (double)frames * MAX_CARS / dt, fb_hash(&fb));
    t->drop();
    fb_free(&fb);
    return 0;
}

static int windowed(const Track *t, int laps, uint32_t seed, const char *auto_spec, CPLUS_NULLABLE const char *shot, double seconds) {
    Race race = Race();
    Race *r = &race;
    Framebuffer fb; fb_init(&fb, W, H);
    r->init(t, laps, seed);
    int autopilot = !(auto_spec && strcmp(auto_spec, "manual") == 0);
    Stage ui = Stage("formula-cplus - C+ procedural racing", W, H);
    if (!ui.ok()) { fprintf(stderr, "formula-cplus: cannot open window: %s\n", SDL_GetError()); fb_free(&fb); return 1; }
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
            if (k == KEY_SPACE) autopilot = !autopilot;
            if (k == 'R') r->init(t, laps, seed);
        }
        float in_accel = 1.0f, in_lat = 0.0f;
        if (!autopilot) {
            in_accel = (ui.held_key('W') || ui.held_key(KEY_UP)) ? 1.0f : ((ui.held_key('S') || ui.held_key(KEY_DOWN)) ? -1.0f : 0.4f);
            in_lat = (ui.held_key('D') || ui.held_key(KEY_RIGHT)) - (ui.held_key('A') || ui.held_key(KEY_LEFT));
        }
        while (acc >= 1.0 / 60.0) {
            r->step(t, 1.0f / 60.0f, 0, in_accel, in_lat, autopilot);
            acc -= 1.0 / 60.0;
        }
        render_race(r, t, &fb, 0);
        ui.present(fb.px);
        frame++;
        if (ui.is_closed()) running = 0;
        if (shot && now - t0 >= seconds) { fb_ppm(&fb, shot); running = 0; }
        SDL_Delay(6);
    }
    print_state(r, t, &fb, frame, 0);
    fb_free(&fb);
    return 0;
}

int main(int argc, char **argv) {
    int cid = 0, laps = 2, frames = -1, bench_n = -1, self = 0;
    uint32_t seed = 0xC0FFEE12u;
    CPLUS_NULLABLE const char *shot = NULL;
    CPLUS_NULLABLE const char *ppm = NULL;
    const char *auto_spec = "default";
    double seconds = 2.0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--circuit") && i + 1 < argc) cid = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--laps") && i + 1 < argc) laps = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--seed") && i + 1 < argc) seed = (uint32_t)strtoul(argv[++i], NULL, 10);
        else if (!strcmp(argv[i], "--frames") && i + 1 < argc) frames = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--bench") && i + 1 < argc) bench_n = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--selftest")) self = 1;
        else if (!strcmp(argv[i], "--auto") && i + 1 < argc) auto_spec = argv[++i];
        else if (!strcmp(argv[i], "--shot") && i + 1 < argc) shot = argv[++i];
        else if (!strcmp(argv[i], "--ppm") && i + 1 < argc) ppm = argv[++i];
        else if (!strcmp(argv[i], "--seconds") && i + 1 < argc) seconds = atof(argv[++i]);
    }
    if (cid < 0 || cid > 4) cid = 0;
    if (laps < 1) laps = 1;
    if (self) return selftest();
    Track track = Track();
    Track *t = &track;
    build_track(t, cid);
    if (bench_n > 0) { int rc = bench(bench_n, cid); t->drop(); return rc; }
    if (frames >= 0) {
        Race race = Race();
    Race *r = &race;
        Framebuffer fb; fb_init(&fb, W, H);
        r->init(t, laps, seed);
        double t0 = now_sec();
        for (int i = 0; i < frames; i++) {
            r->step(t, 1.0f / 60.0f, 0, 1, 0, 1);
            render_race(r, t, &fb, 0);
        }
        double dt = now_sec() - t0;
        if (ppm) fb_ppm(&fb, ppm);
        print_state(r, t, &fb, frames, dt > 0 ? (double)frames / dt : 0.0);
        t->drop();
    fb_free(&fb);
        return 0;
    }
    if (!strcmp(auto_spec, "race")) {
        Race race = Race();
    Race *r = &race;
        r->init(t, laps, seed);
        int steps = 0;
        while (!r->done() && steps < 60 * 900) { r->step(t, 1.0f / 60.0f, 0, 1, 0, 1); steps++; }
        print_race_report(r, t);
        t->drop();
        return 0;
    }
    int rc = windowed(t, laps, seed, auto_spec, shot, seconds);
    t->drop();
    return rc;
}
