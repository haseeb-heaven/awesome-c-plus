/*
 * formula-cplus — Formula Blood, ported to Modern C+.
 *
 * A 3D grand-prix game rendered entirely by code: five circuits whose
 * outlines spell B L O O D, 20 cars from 10 teams, per-tyre physics, AI
 * rivals, pit stops, slipstream, DRS, energy boost, tyre wear and damage,
 * a chase camera, a software 3D renderer and a five-round championship or
 * time trial.  Original game: https://github.com/robzilla1738/Formula-Blood
 * (MIT), by robzilla1738.
 *
 * Headless deterministic modes:
 *   --selftest                 prove circuits, race, wear, pit, championship, renderer
 *   --frames N [--warmup S]    render N frames of a race, JSON summary, optional --ppm
 *   --auto race [--circuit C]  a full AI race report as JSON
 *   --championship             a five-round championship table as JSON
 *   --bench N                  physics + renderer benchmark as JSON
 * Windowed: no flags (or --shot file --seconds S with SDL_VIDEODRIVER=dummy).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>
#include "cplus/cplus.h"
#include <cplus/stl.h>
#include "stdlib/vector.hp"
#include "audio.hp"
#include "ui.hp"
#include "stage.hp"

static double now_sec(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static void write_ppm(const uint32_t *px, int w, int h, const char *path) {
    FILE *f = fopen(path, "wb");
    if (f == NULL) { fprintf(stderr, "cannot write %s\n", path); return; }
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    for (int i = 0; i < w * h; i++) {
        unsigned char c[3];
        c[0] = (unsigned char)((px[i] >> 16) & 255);
        c[1] = (unsigned char)((px[i] >> 8) & 255);
        c[2] = (unsigned char)(px[i] & 255);
        if (fwrite(c, 1, 3, f) != 3) break;
    }
    fclose(f);
}

static uint32_t frame_hash(const uint32_t *px) {
    uint32_t h = 2166136261u;
    for (int i = 0; i < RW * RH; i += 3) {
        h ^= px[i];
        h *= 16777619u;
    }
    return h;
}

static int count_colors(const uint32_t *px) {
    uint32_t seen[512];
    int n = 0;
    for (int i = 0; i < RW * RH && n < 512; i += 29) {
        uint32_t c = px[i];
        int found = 0;
        for (int j = 0; j < n; j++) if (seen[j] == c) { found = 1; break; }
        if (!found) seen[n++] = c;
    }
    return n;
}

static uint32_t race_hash(Race *r) {
    uint32_t h = 2166136261u;
    for (int i = 0; i < r->n_cars; i++) {
        Driver *d = &r->cars[i];
        h ^= (uint32_t)(d->dist * 10.0f); h *= 16777619u;
        h ^= (uint32_t)d->lap; h *= 16777619u;
        h ^= (uint32_t)d->place; h *= 16777619u;
        h ^= (uint32_t)(machine_speed(&d->car) * 10.0f); h *= 16777619u;
    }
    return h;
}

static uint32_t layout_hash(Track *t) {
    uint32_t h = 2166136261u;
    for (int i = 0; i < t->n; i += 5) {
        int ix = (int)(t->p[i].x * 0.5f), iz = (int)(t->p[i].z * 0.5f), iy = (int)(t->p[i].y * 0.5f);
        h ^= (uint32_t)ix; h *= 16777619u;
        h ^= (uint32_t)iz; h *= 16777619u;
        h ^= (uint32_t)iy; h *= 16777619u;
    }
    for (int i = 0; i < t->n; i += 7) {
        h ^= (uint32_t)(t->wall[0][i] * 4.0f); h *= 16777619u;
        h ^= (uint32_t)(t->kerb[1][i] * 4.0f); h *= 16777619u;
    }
    return h;
}

/* ---- solo lap test for wear / pit stop -------------------------------- */

static float solo_run(Track *t, float forced_wear, int do_pit, int *out_stops) {
    static Race r;
    int order[20];
    for (int i = 0; i < 20; i++) order[i] = i;
    race_line_up(&r, t, 0, order, 20, 2, 0.0f, 0.95f, 1, 0x51A7u);
    r.t = -3.4f;
    int frames = 0;
    int called = 0;
    while (frames < 60 * 400) {
        if (forced_wear > 0.0f) r.cars[0].car.wear = forced_wear;
        if (do_pit && !called && r.cars[0].lap == 1 && r.cars[0].pit == 0 && r.cars[0].car.at > t->n / 5) {
            r.cars[0].pit = 1;
            called = 1;
        }
        race_step(&r, t, pedals0(), 1, 1.0f / 60.0f);
        frames++;
        if (r.cars[0].lap >= 3) break;
    }
    *out_stops = r.cars[0].stops;
    return r.t;
}

/* ---- --auto race ------------------------------------------------------- */

static int auto_race(int cid, int laps, uint32_t seed) {
    static Track st;
    static Race r;
    Venue v = venue_of(cid);
    track_build(&st, cid);
    int comp = v.wet > 0.8f ? C_WET : (v.wet > 0.35f ? C_INTER : C_MEDIUM);
    track_solve_speed(&st, rubber(comp, v.wet));
    int order[20];
    for (int i = 0; i < 20; i++) order[i] = i;
    race_line_up(&r, &st, 0, order, 20, laps, v.wet, 0.95f, 0, seed);
    r.t = -(6.4f + r.hold);
    int frames = 0;
    while (frames < 60 * 900) {
        race_step(&r, &st, pedals0(), 1, 1.0f / 60.0f);
        frames++;
        int all = 1;
        for (int i = 0; i < r.n_cars; i++) if (r.cars[i].done <= 0.0f) all = 0;
        if (all) break;
    }
    race_settle(&r, &st);
    int ord[20];
    for (int i = 0; i < 20; i++) ord[i] = i;
    for (int a = 0; a < 20; a++) for (int b = a + 1; b < 20; b++) if (r.cars[ord[b]].place < r.cars[ord[a]].place) { int tmp = ord[a]; ord[a] = ord[b]; ord[b] = tmp; }
    printf("{\"mode\":\"race\",\"circuit\":\"%s\",\"letter\":\"%s\",\"length\":%.0f,\"laps\":%d,\"time\":%.3f,\"cars\":[", track_name(cid), track_letter(cid), st.len, laps, r.t);
    for (int q = 0; q < 20; q++) {
        Driver *d = &r.cars[ord[q]];
        printf("%s{\"pos\":%d,\"driver\":\"%s\",\"code\":\"%s\",\"team\":\"%s\",\"total\":%.3f,\"best\":%.3f,\"stops\":%d,\"compound\":%d}",
               q ? "," : "", d->place, DRIVER_NAME[d->who], DRIVER_CODE[d->who], TEAM_NAME[d->who / 2], d->done, d->best, d->stops, d->car.compound);
    }
    printf("]}\n");
    return 0;
}

/* ---- championship simulation (shared by --championship and selftest) -- */

static void game_championship_run(Game *g, TriMesh *world) {
    int guard = 0;
    while (g->round < 5 && guard < 60 * 4000) {
        Pad p = pad0();
        if (g->mode == M_DONE && g->clock > 1.7f) p.ok = 1;
        game_update(g, p, 1.0f / 60.0f, world);
        guard++;
    }
}

static int championship_report(uint32_t seed) {
    static Game g;
    TriMesh world = TriMesh(260000);
    game_init(&g);
    g.mode = M_GARAGE;
    g.session = S_SEASON;
    g.team = 0;
    g.level = 1;
    g.auto_drive = 1;
    g.seed = seed;
    g.rng.s = seed | 1u;
    game_start_session(&g, &world);
    game_championship_run(&g, &world);
    int ord[20];
    for (int i = 0; i < 20; i++) ord[i] = i;
    for (int a = 0; a < 20; a++) for (int b = a + 1; b < 20; b++) {
        uint32_t pa = g.points[ord[a]], pb = g.points[ord[b]];
        if (pb > pa || (pb == pa && ord[b] < ord[a])) { int tmp = ord[a]; ord[a] = ord[b]; ord[b] = tmp; }
    }
    printf("{\"mode\":\"championship\",\"rounds\":%d,\"seed\":%u,\"champion\":\"%s\",\"champion_team\":\"%s\",\"standings\":[", g.round, seed, DRIVER_NAME[ord[0]], TEAM_NAME[ord[0] / 2]);
    for (int q = 0; q < 20; q++) {
        int who = ord[q];
        printf("%s{\"pos\":%d,\"driver\":\"%s\",\"team\":\"%s\",\"points\":%u}", q ? "," : "", q + 1, DRIVER_NAME[who], TEAM_NAME[who / 2], g.points[who]);
    }
    printf("]}\n");
    world.drop();
    return 0;
}

/* ---- --frames ----------------------------------------------------------- */

static void render_summary(Game *g, uint32_t *px, int frames, double dt_measure, CPLUS_NULLABLE const char *ppm) {
    uint32_t h = frame_hash(px);
    int cols = count_colors(px);
    if (ppm != NULL) write_ppm(px, RW, RH, ppm);
    int pos = 0, lap = 0;
    float rt = g->t;
    if (g->race.n_cars > 0) { pos = g->race.cars[0].place; lap = g->race.cars[0].lap; rt = g->race.t; }
    printf("{\"mode\":\"frames\",\"frames\":%d,\"screen\":\"%s\",\"circuit\":\"%s\",\"letter\":\"%s\",\"length\":%.0f,\"cars\":%d,"
           "\"player_pos\":%d,\"player_lap\":%d,\"race_time\":%.2f,\"hash\":\"%08x\",\"colors\":%d,\"fps\":%.1f}\n",
           frames, g->mode == M_GARAGE ? "garage" : (g->mode == M_TITLE ? "title" : "race"), track_name(g->circuit), track_letter(g->circuit), g->track.len, g->race.n_cars,
           pos, lap, rt, h, cols, dt_measure > 0.0 ? (double)frames / dt_measure : 0.0);
}

/* Render target: the RGBA pixel buffer of the headless / windowed renderers,
 * owned by a C+ stdlib vector and borrowed as a raw pointer for the raster. */
class RenderTarget {
    int w;
    int h;
    vector px;

public:
    RenderTarget(int width, int height) {
        this->w = width;
        this->h = height;
        size_t n = (size_t)width * (size_t)height;
        this->px.clear();
        if (this->px.reserve(n) == 0) {
            for (size_t i = 0; i < n; i++) {
                if (this->px.push_back(0) != 0) break;
            }
        }
    }
    uint32_t *pixels(void) {
        slice view = this->px.view();
        return (uint32_t *)view.data();
    }
    void drop(void) { this->px.drop(); }
};

static int headless_frames(int cid, int warm_frames, int frames, uint32_t seed, CPLUS_NULLABLE const char *ppm, int screen) {
    static Game g;
    TriMesh world = TriMesh(260000);
    TriMesh scratch = TriMesh(8192);
    RenderTarget rt = RenderTarget(RW, RH);
    uint32_t *px = rt.pixels();
    if (px == NULL) return 1;
    game_init(&g);
    g.mode = M_GARAGE;
    g.session = S_PRIX;
    g.circuit = cid;
    g.team = 0;
    g.level = 1;
    g.auto_drive = 1;
    g.seed = seed;
    g.rng.s = seed | 1u;
    if (screen == 1) {
        game_load_circuit(&g, &world, cid);
        g.mode = M_GARAGE;
        g.clock = 1.0f;
        g.t = 1.0f;
    } else if (screen == 2) {
        game_load_circuit(&g, &world, cid);
        g.mode = M_TITLE;
        g.clock = 2.0f;
        g.t = 2.0f;
    } else {
        game_start_session(&g, &world);
        for (int f = 0; f < warm_frames; f++) game_update(&g, pad0(), 1.0f / 60.0f, &world);
    }
    double t0 = now_sec();
    for (int f = 0; f < frames; f++) {
        if (screen > 0) g.t += 1.0f / 60.0f;
        else game_update(&g, pad0(), 1.0f / 60.0f, &world);
        game_render(&g, &world, &scratch, px, 1.0f / 60.0f);
    }
    double dt = now_sec() - t0;
    render_summary(&g, px, frames, dt, ppm);
    rt.drop();
    world.drop();
    scratch.drop();
    return 0;
}

/* ---- --bench ------------------------------------------------------------ */

static int bench_run(int cid, int frames) {
    static Game g;
    TriMesh world = TriMesh(260000);
    TriMesh scratch = TriMesh(8192);
    RenderTarget rt = RenderTarget(RW, RH);
    uint32_t *px = rt.pixels();
    if (px == NULL) return 1;
    game_init(&g);
    g.mode = M_GARAGE;
    g.session = S_PRIX;
    g.circuit = cid;
    g.team = 0;
    g.level = 1;
    g.auto_drive = 1;
    g.seed = 0xC0FFEE12u;
    g.rng.s = 0xBEEF0001u;
    game_start_session(&g, &world);
    for (int f = 0; f < 300; f++) game_update(&g, pad0(), 1.0f / 60.0f, &world);
    double t_phys = 0.0, t_draw = 0.0;
    for (int f = 0; f < frames; f++) {
        double a0 = now_sec();
        game_update(&g, pad0(), 1.0f / 60.0f, &world);
        double a1 = now_sec();
        game_render(&g, &world, &scratch, px, 1.0f / 60.0f);
        double a2 = now_sec();
        t_phys += a1 - a0;
        t_draw += a2 - a1;
    }
    double dt = t_phys + t_draw;
    printf("{\"mode\":\"bench\",\"frames\":%d,\"circuit\":\"%s\",\"cars\":%d,\"seconds\":%.4f,"
           "\"ms_per_frame\":%.3f,\"render_ms\":%.3f,\"physics_ms\":%.3f,\"fps\":%.1f,\"hash\":\"%08x\"}\n",
           frames, track_name(cid), g.race.n_cars, dt, dt * 1000.0 / (double)frames,
           t_draw * 1000.0 / (double)frames, t_phys * 1000.0 / (double)frames, (double)frames / dt, frame_hash(px));
    rt.drop();
    world.drop();
    scratch.drop();
    return 0;
}

/* ---- --selftest --------------------------------------------------------- */

static int selftest(void) {
    int fails = 0;
    printf("Formula Blood — C+ selftest\n");
    static Track st;
    static Race ra, rb;
    static Game g;
    TriMesh world = TriMesh(260000);
    TriMesh scratch = TriMesh(8192);
    RenderTarget rt = RenderTarget(RW, RH);
    uint32_t *px = rt.pixels();

    printf("-- 1. circuits: five distinct B L O O D layouts --\n");
    uint32_t sigs[5];
    for (int c = 0; c < 5; c++) {
        track_build(&st, c);
        Venue v = venue_of(c);
        int comp = v.wet > 0.8f ? C_WET : (v.wet > 0.35f ? C_INTER : C_MEDIUM);
        track_solve_speed(&st, rubber(comp, v.wet));
        sigs[c] = layout_hash(&st);
        float gap = vlen(vsub(st.p[0], st.p[st.n - 1]));
        int ok = st.len > 3000.0f && st.n > 1000 && st.n_apex >= 10 && gap < 4.0f;
        printf("%s circuit %d: %-13s letter=%s len=%.0f m samples=%d ds=%.2f apexes=%d drs=%d layout=%08x lap0=%.2fs\n",
               ok ? "PASS" : "FAIL", c, track_name(c), track_letter(c), st.len, st.n, st.ds, st.n_apex, st.n_drs, sigs[c], st.lap);
        if (!ok) fails++;
    }
    int distinct = 1;
    for (int a = 0; a < 5; a++) for (int b = a + 1; b < 5; b++) if (sigs[a] == sigs[b]) distinct = 0;
    printf("%s five distinct circuit layouts (all B L O O D signatures differ)\n", distinct ? "PASS" : "FAIL");
    if (!distinct) fails++;

    printf("-- 2. 20 cars race deterministic laps --\n");
    track_build(&st, 0);
    track_solve_speed(&st, 1.0f);
    uint32_t hashes[2];
    for (int pass = 0; pass < 2; pass++) {
        Race *r = pass == 0 ? &ra : &rb;
        int order[20];
        for (int i = 0; i < 20; i++) order[i] = i;
        race_line_up(r, &st, 0, order, 20, 2, 0.0f, 0.95f, 0, 0xC0FFEE12u);
        r->t = -(6.4f + r->hold);
        int frames = 0;
        while (frames < 60 * 700) {
            race_step(r, &st, pedals0(), 1, 1.0f / 60.0f);
            frames++;
            int all = 1;
            for (int i = 0; i < r->n_cars; i++) if (r->cars[i].done <= 0.0f) all = 0;
            if (all) break;
        }
        hashes[pass] = race_hash(r);
    }
    int fin = 0, spots[21], unique = 1;
    for (int i = 0; i < 21; i++) spots[i] = 0;
    float best_lap = 1.0e9f, worst_done = 0.0f, min_done = 1.0e9f;
    for (int i = 0; i < ra.n_cars; i++) {
        Driver *d = &ra.cars[i];
        if (d->done > 0.0f) fin++;
        if (d->place >= 1 && d->place <= 20) spots[d->place]++;
        if (d->best > 0.0f) best_lap = fminf(best_lap, d->best);
        worst_done = fmaxf(worst_done, d->done);
        min_done = fminf(min_done, d->done);
    }
    for (int i = 1; i <= 20; i++) if (spots[i] != 1) unique = 0;
    int det = hashes[0] == hashes[1];
    int ok2 = fin == 20 && unique && det && best_lap > 30.0f && best_lap < 150.0f && worst_done > min_done;
    printf("%s 20 cars finished 2 laps: finished=%d/20, positions 1..20 unique=%d, best_lap=%.2fs, winner=%.2fs, last=%.2fs\n",
           ok2 ? "PASS" : "FAIL", fin, unique, best_lap, min_done, worst_done);
    if (!ok2) fails++;
    printf("%s determinism: identical 2-lap race state hash %08x == %08x\n", det ? "PASS" : "FAIL", hashes[0], hashes[1]);
    if (!det) fails++;

    printf("-- 3. tyre wear and pit stop change lap time --\n");
    int stops = 0;
    float t_fresh = solo_run(&st, 0.0f, 0, &stops);
    float t_worn = solo_run(&st, 0.9f, 0, &stops);
    int wear_ok = t_worn > t_fresh * 1.005f;
    printf("%s tyre wear: fresh 2 laps %.2fs, 90%% worn 2 laps %.2fs (+%.2fs, +%.1f%%)\n",
           wear_ok ? "PASS" : "FAIL", t_fresh, t_worn, t_worn - t_fresh, (t_worn / t_fresh - 1.0f) * 100.0f);
    if (!wear_ok) fails++;
    float t_clean = solo_run(&st, 0.0f, 0, &stops);
    float t_pit = solo_run(&st, 0.0f, 1, &stops);
    int pit_ok = stops == 1 && t_pit > t_clean + 5.0f;
    printf("%s pit stop: clean 2 laps %.2fs, with one stop %.2fs (+%.2fs, stops=%d)\n",
           pit_ok ? "PASS" : "FAIL", t_clean, t_pit, t_pit - t_clean, stops);
    if (!pit_ok) fails++;

    printf("-- 4. championship accumulates a 5-round table --\n");
    game_init(&g);
    g.mode = M_GARAGE;
    g.session = S_SEASON;
    g.team = 0;
    g.level = 1;
    g.auto_drive = 1;
    g.seed = 0x5EA50Fu;
    g.rng.s = 0x5EA50Fu;
    game_start_session(&g, &world);
    game_championship_run(&g, &world);
    uint32_t total = 0;
    for (int i = 0; i < 20; i++) total += g.points[i];
    int ord[20];
    for (int i = 0; i < 20; i++) ord[i] = i;
    for (int a = 0; a < 20; a++) for (int b = a + 1; b < 20; b++) {
        uint32_t pa = g.points[ord[a]], pb = g.points[ord[b]];
        if (pb > pa || (pb == pa && ord[b] < ord[a])) { int tmp = ord[a]; ord[a] = ord[b]; ord[b] = tmp; }
    }
    int champ_ok = g.round == 5 && total == 505u && g.points[ord[0]] >= g.points[ord[1]];
    printf("%s championship: %d rounds, %u points awarded, champion %s (%s) with %u pts\n",
           champ_ok ? "PASS" : "FAIL", g.round, total, DRIVER_NAME[ord[0]], TEAM_NAME[ord[0] / 2], g.points[ord[0]]);
    printf("     top 5:");
    for (int q = 0; q < 5; q++) printf(" %s=%u", DRIVER_CODE[ord[q]], g.points[ord[q]]);
    printf("\n");
    if (!champ_ok) fails++;

    printf("-- 5. renderer emits frames on all five circuits --\n");
    uint32_t rh[5];
    for (int cid = 0; cid < 5; cid++) {
        game_init(&g);
        g.mode = M_GARAGE;
        g.session = S_PRIX;
        g.circuit = cid;
        g.team = 0;
        g.level = 1;
        g.auto_drive = 1;
        g.seed = 0xC0FFEE12u;
        g.rng.s = 0xC0FFEE12u + (uint32_t)cid;
        game_start_session(&g, &world);
        for (int f = 0; f < 420 + cid * 60; f++) game_update(&g, pad0(), 1.0f / 60.0f, &world);
        game_render(&g, &world, &scratch, px, 1.0f / 60.0f);
        rh[cid] = frame_hash(px);
        int cols = count_colors(px);
        int ok = cols >= 120 && rh[cid] != 0;
        printf("%s render %s: colors=%d hash=%08x tris=%d world_tris=%d\n",
               ok ? "PASS" : "FAIL", track_name(cid), cols, rh[cid], scratch.count(), world.count());
        if (!ok) fails++;
    }
    int rh_ok = 1;
    for (int a = 0; a < 5; a++) for (int b = a + 1; b < 5; b++) if (rh[a] == rh[b]) rh_ok = 0;
    printf("%s five rendered frames all differ (weather & scenery tint per circuit)\n", rh_ok ? "PASS" : "FAIL");
    if (!rh_ok) fails++;

    printf("SELFTEST %s (%d failures)\n", fails ? "FAILED" : "PASSED", fails);
    rt.drop();
    world.drop();
    scratch.drop();
    return fails ? 1 : 0;
}

/* ---- windowed game loop -------------------------------------------------- */

static int windowed(Game *g, TriMesh *world, TriMesh *scratch, uint32_t *px, CPLUS_NULLABLE const char *shot, double seconds, int mute) {
    Stage ui = Stage("Formula Blood — C+", RW, RH);
    if (!ui.ok()) { fprintf(stderr, "formula-cplus: cannot open window: %s\n", SDL_GetError()); return 1; }
    Audio snd = Audio();
    if (mute) g_synth.level = 0.0f;
    game_load_circuit(g, world, g->circuit);
    double t0 = ui.time();
    double last = t0;
    int running = 1;
    long frames = 0;
    while (running) {
        double now = ui.time();
        float dt = (float)(now - last);
        last = now;
        if (dt > 0.05f) dt = 0.05f;
        if (dt < 0.0001f) dt = 0.0001f;
        Pad p = pad0();
        int key = 0;
        while ((key = ui.poll()) != 0) {
            if (key == KEY_ESC) p.back = 1;
            if (key == KEY_ENTER || key == KEY_SPACE) p.ok = 1;
            if (key == KEY_UP || key == 'W') p.up = 1;
            if (key == KEY_DOWN || key == 'S') p.down = 1;
            if (key == KEY_LEFT || key == 'A') p.left = 1;
            if (key == KEY_RIGHT || key == 'D') p.right = 1;
            if (key == 'C') p.view = 1;
            if (key == 'R') p.reset = 1;
            if (key == 'P') p.pit = 1;
            if (key == 'F') p.kind = 1;
            if (key == 'T') p.level = 1;
            if (key == 'H') p.aid = 1;
            if (key == 'Q') running = 0;
        }
        /* held driving keys (menus use the edges above) */
        float steer = 0.0f;
        if (ui.held_key('D') || ui.held_key(KEY_RIGHT)) steer += 1.0f;
        if (ui.held_key('A') || ui.held_key(KEY_LEFT)) steer -= 1.0f;
        p.steer = steer;
        p.gas = (ui.held_key('W') || ui.held_key(KEY_UP)) ? 1.0f : 0.0f;
        p.brake = (ui.held_key('S') || ui.held_key(KEY_DOWN)) ? 1.0f : 0.0f;
        p.boost = ui.held_key(KEY_SHIFT) ? 1 : 0;

        game_update(g, p, dt, world);
        if (g->start_req) { g->start_req = 0; game_start_session(g, world); }
        if (g->mode == M_GARAGE && g->built != g->circuit) game_load_circuit(g, world, g->circuit);
        if ((g->mode == M_RACE || g->mode == M_GRID) && g->built != g->circuit) game_load_circuit(g, world, g->circuit);
        int active = (g->mode == M_RACE || g->mode == M_GRID) && !g->paused;
        if (g->race.n_cars > 0) {
            Machine *c = &g->race.cars[0].car;
            snd.update(c->rpm, c->gas, sat(machine_speed(c) / 90.0f), c->boosting ? 1.0f : 0.0f, active);
        }
        game_render(g, world, scratch, px, dt);
        ui.present(px);
        frames++;
        if (ui.is_closed()) running = 0;
        if (shot != NULL && (now - t0) >= seconds) {
            write_ppm(px, RW, RH, shot);
            running = 0;
        }
        if (shot == NULL) SDL_Delay(1);
    }
    printf("{\"mode\":\"window\",\"frames\":%ld,\"circuit\":\"%s\",\"audio\":%d}\n", frames, track_name(g->circuit), snd.working());
    snd.drop();
    ui.drop();
    return 0;
}

int main(int argc, char **argv) {
    int cid = 0, laps = 0, frames_n = -1, bench_n = -1, self = 0, champ = 0, warm = -1;
    int laps_given = 0, help = 0;
    uint32_t seed = 0xC0FFEE12u;
    int mute = 0;
    const char *auto_spec = "";
    const char *screen_name = "";
    CPLUS_NULLABLE const char *ppm = NULL;
    CPLUS_NULLABLE const char *shot = NULL;
    double seconds = 2.0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--circuit") && i + 1 < argc) cid = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--laps") && i + 1 < argc) { laps = atoi(argv[++i]); laps_given = 1; }
        else if (!strcmp(argv[i], "--seed") && i + 1 < argc) seed = (uint32_t)strtoul(argv[++i], NULL, 10);
        else if (!strcmp(argv[i], "--frames") && i + 1 < argc) frames_n = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--warmup") && i + 1 < argc) warm = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--bench") && i + 1 < argc) bench_n = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--selftest")) self = 1;
        else if (!strcmp(argv[i], "--championship")) champ = 1;
        else if (!strcmp(argv[i], "--auto") && i + 1 < argc) auto_spec = argv[++i];
        else if (!strcmp(argv[i], "--ppm") && i + 1 < argc) ppm = argv[++i];
        else if (!strcmp(argv[i], "--shot") && i + 1 < argc) shot = argv[++i];
        else if (!strcmp(argv[i], "--seconds") && i + 1 < argc) seconds = atof(argv[++i]);
        else if (!strcmp(argv[i], "--screen") && i + 1 < argc) screen_name = argv[++i];
        else if (!strcmp(argv[i], "--mute")) mute = 1;
        else if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h")) help = 1;
    }
    if (cid < 0 || cid > 4) cid = 0;
    if (help) {
        printf("formula-cplus — Formula Blood in C+ (a C+ port of robzilla1738/Formula-Blood, MIT)\n"
               "  no flags                     SDL3 window: title, garage, grand prix, season, time trial\n"
               "  --circuit C --laps N --seed S  pick circuit 0-4, lap count and RNG seed\n"
               "  --screen title|garage        start in a menu (for screenshots)\n"
               "  --shot FILE --seconds S      play S seconds headless, write one PPM frame\n"
               "  --mute                       no audio\n"
               "Headless reports (JSON on stdout):\n"
               "  --selftest                   circuits, 20-car race, wear, pit, championship, renderer\n"
               "  --auto race --circuit C      full 20-car AI race\n"
               "  --championship               five-round championship table\n"
               "  --frames N --warmup S --ppm FILE   render N frames and save a PPM snapshot\n"
               "  --bench N                    ms/frame and fps for physics + renderer\n");
        return 0;
    }
    if (self) return selftest();
    if (champ) return championship_report(seed);
    if (!strcmp(auto_spec, "race")) return auto_race(cid, laps_given ? laps : venue_of(cid).laps, seed);
    if (frames_n >= 0) {
        int wf = warm >= 0 ? warm : 480;
        int scr = 0;
        if (!strcmp(screen_name, "garage")) scr = 1;
        else if (!strcmp(screen_name, "title")) scr = 2;
        return headless_frames(cid, wf, frames_n, seed, ppm, scr);
    }
    if (bench_n > 0) return bench_run(cid, bench_n);

    static Game g;
    TriMesh world = TriMesh(260000);
    TriMesh scratch = TriMesh(8192);
    RenderTarget rt = RenderTarget(RW, RH);
    uint32_t *px = rt.pixels();
    if (px == NULL) return 1;
    game_init(&g);
    g.circuit = cid;
    int rc = windowed(&g, &world, &scratch, px, shot, seconds, mute);
    rt.drop();
    world.drop();
    scratch.drop();
    return rc;
}
