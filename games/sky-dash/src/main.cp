/*
 * sky-dash — 2D side-scrolling endless rooftop runner in Modern C+, a
 * faithful port of haseeb-heaven/awesome-goose
 * src/games2d/sky_dash/sky_dash.goose.
 *
 * Modes:
 *   sky-dash                        SDL3 window (Space/W/Up jump, Down/S slide, P pause, R restart)
 *   sky-dash --demo                 SDL3 window driven by the demo autopilot
 *   sky-dash --selftest | --test    headless deterministic self-test
 *   sky-dash --bench N              headless N-frame demo benchmark (JSON)
 *   sky-dash --shot out.ppm [...]   headless frame capture
 *   sky-dash --screenshot out.png   headless PNG capture (same flags)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include <time.h>
#include "types.hp"
#include "stdlib/ctl/vector.hp"
#include "game.hp"
#include "../../common/png.hp"
#include "../../common/stage.hp"

#define SD_KEY_DOWN (1u << 1)
#define SD_KEY_S (1u << 6)
#define SD_KEY_SPACE (1u << 8)
#define SD_KEY_R (1u << 12)
#define SD_KEY_P (1u << 21)

static double sd_now(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static int g_fails = 0;
static int g_checks = 0;

static void chk(int ok, const char *msg) {
    g_checks++;
    if (ok) {
        printf("PASS %s\n", msg);
    } else {
        printf("FAIL %s\n", msg);
        g_fails++;
    }
}

static int selftest(void) {
    g_fails = 0;
    g_checks = 0;
    Framebuffer fb;
    if (!fb_init(&fb, SD_W, SD_H)) {
        printf("FAIL framebuffer allocation\n");
        return 1;
    }

    /* the Goose --test checks, one-to-one */
    DashGame g = DashGame();
    g.reset(101, 0);
    chk(g.on_ground && g.jumps_left == 2, "runner starts on ground with 2 jumps");
    g.trigger_jump();
    chk(!g.on_ground && g.jumps_left == 1 && g.sfx_jump, "first jump state (vy -585, one jump left, sfx)");
    g.step(0.08f, 0);
    chk(g.player_y < 390.0f, "runner rises after jump");
    g.trigger_jump();
    chk(g.jumps_left == 0 && g.vy < -500.0f, "double jump consumes the second jump (vy -540)");
    int before = g.jumps_left;
    g.trigger_jump();
    chk(g.jumps_left == before, "no third jump while airborne");
    g.drop();

    DashGame g2 = DashGame();
    g2.reset(202, 0);
    g2.trigger_slide();
    chk(g2.slide_t > 0.0f && g2.player_height() < 30.0f, "slide shrinks the player height to 24");
    g2.drop();

    DashGame g3 = DashGame();
    g3.reset(303, 0);
    g3.clear_ents();
    SdEntity coin = SdEntity();
    coin.kind = SD_ENT_COIN;
    coin.x = g3.player_x; coin.y = g3.player_y - 25.0f;
    coin.w = 18.0f; coin.h = 18.0f; coin.phase = 0.0f;
    g3.set_ent(0, coin);
    SdEntity shield = SdEntity();
    shield.kind = SD_ENT_SHIELD;
    shield.x = g3.player_x; shield.y = g3.player_y - 25.0f;
    shield.w = 22.0f; shield.h = 22.0f; shield.phase = 0.0f;
    g3.set_ent(1, shield);
    g3.step(0.016f, 0);
    chk(g3.coins == 1 && g3.has_shield, "coin and shield pickup");
    SdEntity laser = SdEntity();
    laser.kind = SD_ENT_LASER;
    laser.x = g3.player_x; laser.y = g3.player_y - 46.0f;
    laser.w = 18.0f; laser.h = 46.0f; laser.phase = 0.0f;
    g3.set_ent(2, laser);
    g3.step(0.016f, 0);
    chk(!g3.game_over && !g3.has_shield && g3.invuln_t > 0.5f, "shield absorbs a laser hit (invulnerable 1s)");
    g3.drop();

    /* additional behaviour checks */
    DashGame gl = DashGame();
    gl.reset(404, 0);
    gl.clear_ents();
    SdEntity gl_laser = SdEntity();
    gl_laser.kind = SD_ENT_LASER;
    gl_laser.x = gl.player_x; gl_laser.y = gl.player_y - 46.0f;
    gl_laser.w = 18.0f; gl_laser.h = 46.0f; gl_laser.phase = 0.0f;
    gl.set_ent(0, gl_laser);
    gl.step(0.016f, 0);
    chk(gl.game_over, "laser hit without a shield ends the run");
    gl.drop();

    DashGame gs = DashGame();
    gs.reset(505, 0);
    chk(gs.roof(0).x == 0.0f && gs.roof(0).w == 520.0f && gs.roof(0).y == 390.0f &&
        gs.roof(0).accent_hue == 0 && fabsf(gs.roof(1).x - 602.0f) < 0.01f,
        "first rooftop 520 wide at y 390, next rooftop starts at x 602 (gap 82)");
    float roof_y = 0.0f;
    int under = gs.find_roof_under(190.0f, &roof_y);
    int on_spawn_roof = roof_y == 390.0f;
    int gap = gs.find_roof_under(560.0f, &roof_y);
    chk(under && on_spawn_roof && !gap, "find_roof_under: player spawn is on roof 0, x 560 is the gap");
    gs.drop();

    DashGame gf = DashGame();
    gf.reset(606, 0);
    gf.player_x = 560.0f;
    gf.player_y = (float)SD_H + 80.0f;
    gf.step(0.016f, 0);
    chk(gf.game_over, "falling below the rooftops ends the run");
    gf.drop();

    DashGame gsp = DashGame();
    gsp.reset(707, 0);
    gsp.trigger_slide();
    gsp.trigger_slide();
    chk(gsp.slide_t > 0.0f, "slide while grounded starts a 0.42s slide");
    gsp.drop();
    DashGame gff = DashGame();
    gff.reset(808, 0);
    gff.trigger_jump();
    gff.step(0.05f, 0);
    gff.vy = 100.0f;
    gff.trigger_slide();
    chk(gff.vy == 520.0f && gff.slide_t > 0.0f, "slide in the air fast-falls at vy 520");
    gff.drop();

    /* scoring: distance * 5 + coins * 25 */
    DashGame gsc = DashGame();
    gsc.reset(909, 0);
    gsc.clear_ents();
    gsc.distance = 40.0f;
    gsc.coins = 3;
    gsc.step(0.016f, 0);
    chk(gsc.score == (int)gsc.distance * 5 + 75 && gsc.best == gsc.score,
        "score = distance * 5 + coins * 25, best tracks the high score");
    gsc.drop();

    /* speed ramps with distance and is capped at 620 */
    DashGame gv = DashGame();
    gv.reset(111, 0);
    gv.distance = 1000.0f;
    gv.step(0.016f, 0);
    chk(fabsf(gv.speed - 365.0f) < 0.5f, "speed = 340 + distance * 0.025");
    gv.distance = 20000.0f;
    gv.step(0.016f, 0);
    chk(gv.speed == 620.0f, "speed caps at 620");
    gv.drop();

    /* the demo autopilot survives and collects coins */
    DashGame gd = DashGame();
    gd.reset(909, 0);
    for (int i = 0; i < 600; i++) gd.step(1.0f / 60.0f, 1);
    chk(!gd.game_over && gd.distance > 100.0f && gd.coins > 0,
        "demo autopilot survives 10 seconds of rooftops and collects coins");
    int quads = gd.render(&fb);
    gd.draw_hud(&fb);
    vector<unsigned char> seen;
    for (int i = 0; i < 8192; i++) {
        unsigned char zero = 0;
        seen.push(zero);
    }
    int colors = 0;
    for (int i = 0; i < SD_W * SD_H; i++) {
        uint32_t c = fb.pixels()[i];
        uint32_t k = ((c >> 16) & 255u) * 64u + ((c >> 8) & 255u);
        if (k < 8192 && seen.at(k) == 0) { seen.set(k, 1); colors++; }
    }
    chk(quads > 150 && quads <= 12288 / 6, "vertex batch size valid for the rendered scene");
    chk(colors > 16, "renderer produces a colourful non-empty framebuffer");
    seen.drop();
    gd.drop();

    /* deterministic 900-frame demo run: same seed -> same state + frame hash */
    vector<uint32_t> hashes;
    vector<int> scores;
    vector<int> coin_counts;
    for (int run = 0; run < 2; run++) {
        DashGame rg = DashGame();
        rg.reset(909, 0);
        for (int i = 0; i < 900; i++) {
            rg.step(1.0f / 60.0f, 1);
            rg.render(&fb);
            rg.draw_hud(&fb);
        }
        hashes.push(fb_hash(&fb));
        scores.push(rg.score);
        coin_counts.push(rg.coins);
        rg.drop();
    }
    chk(hashes.at(0) != 0 && hashes.at(0) == hashes.at(1) && scores.at(0) == scores.at(1) &&
        coin_counts.at(0) == coin_counts.at(1), "scripted 900-frame demo run is deterministic");
    hashes.drop();
    scores.drop();
    coin_counts.drop();

    fb_free(&fb);
    if (g_fails == 0) printf("SELFTEST PASSED (%d checks)\n", g_checks);
    return g_fails == 0 ? 0 : 1;
}

static int run_bench(int n) {
    Framebuffer fb;
    if (!fb_init(&fb, SD_W, SD_H)) return 1;
    DashGame g = DashGame();
    g.reset(909, 0);
    double t0 = sd_now();
    for (int i = 0; i < n; i++) {
        g.step(1.0f / 60.0f, 1);
        g.render(&fb);
        g.draw_hud(&fb);
    }
    double ms = (sd_now() - t0) * 1000.0 / (double)n;
    printf("{\"frames\": %d, \"ms_per_frame\": %.3f, \"fps\": %.1f, \"hash\": \"%08x\", "
           "\"score\": %d, \"coins\": %d, \"distance\": %.1f, \"best\": %d}\n",
           n, ms, 1000.0 / ms, fb_hash(&fb), g.score, g.coins, g.distance, g.best);
    g.drop();
    fb_free(&fb);
    return 0;
}

static int run_shot(const char *path, int frames, int demo, unsigned held, unsigned pressed, uint64_t seed) {
    Framebuffer fb;
    if (!fb_init(&fb, SD_W, SD_H)) return 1;
    DashGame g = DashGame();
    g.reset(seed, 0);
    for (int i = 0; i < frames; i++) {
        unsigned press = (i == 0) ? pressed : 0u;
        if (press & SD_KEY_R) { int best = g.best; g.reset(seed, best); }
        if (press & SD_KEY_P) g.paused = !g.paused;
        if (held & (SD_KEY_DOWN | SD_KEY_S)) g.trigger_slide();
        if ((press & SD_KEY_SPACE) || (held & SD_KEY_SPACE)) g.trigger_jump();
        g.step(1.0f / 60.0f, demo);
        g.render(&fb);
        g.draw_hud(&fb);
    }
    int ok = 0;
    size_t len = strlen(path);
    if (len >= 4 && strcmp(path + len - 4, ".png") == 0) ok = fb_png(&fb, path);
    else ok = fb_ppm(&fb, path);
    printf("{\"shot\": \"%s\", \"ok\": %d, \"frames\": %d, \"hash\": \"%08x\", \"score\": %d, "
           "\"coins\": %d, \"distance\": %.1f, \"best\": %d, \"game_over\": %d, "
           "\"has_shield\": %d, \"jumps_left\": %d, \"on_ground\": %d, \"vy\": %.1f, "
           "\"slide_t\": %.2f, \"paused\": %d}\n",
           path, ok, frames, fb_hash(&fb), g.score, g.coins, g.distance, g.best,
           g.game_over, g.has_shield, g.jumps_left, g.on_ground, g.vy, g.slide_t, g.paused);
    fb_free(&fb);
    return ok ? 0 : 1;
}

static void usage(void) {
    printf("usage: sky-dash [--demo] [--selftest|--test] [--bench N]\n"
           "                [--shot out.ppm|--screenshot out.png --frames N --demo]\n"
           "                [--held B --press B --seed N]\n");
}

int main(int argc, char **argv) {
    int bench_n = 0;
    int demo = 0;
    int frames = 1;
    unsigned held = 0u, pressed = 0u;
    uint64_t seed = 909;
    int seed_set = 0;
    CPLUS_NULLABLE const char *shot = NULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--selftest") || !strcmp(argv[i], "--test")) {
            return selftest();
        } else if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h")) {
            usage();
            return 0;
        } else if (!strcmp(argv[i], "--demo")) {
            demo = 1;
        } else if (!strcmp(argv[i], "--bench") && i + 1 < argc) {
            bench_n = atoi(argv[++i]);
        } else if ((!strcmp(argv[i], "--shot") || !strcmp(argv[i], "--screenshot")) && i + 1 < argc) {
            shot = argv[++i];
        } else if (!strcmp(argv[i], "--frames") && i + 1 < argc) {
            frames = atoi(argv[++i]);
        } else if (!strcmp(argv[i], "--held") && i + 1 < argc) {
            held = (unsigned)strtoul(argv[++i], NULL, 10);
        } else if (!strcmp(argv[i], "--press") && i + 1 < argc) {
            pressed = (unsigned)strtoul(argv[++i], NULL, 10);
        } else if (!strcmp(argv[i], "--seed") && i + 1 < argc) {
            seed = (uint64_t)strtoull(argv[++i], NULL, 10);
            seed_set = 1;
        }
    }
    if (bench_n > 0) return run_bench(bench_n);
    if (shot) {
        if (!seed_set) seed = demo ? 909 : 101;
        return run_shot(shot, frames, demo, held, pressed, seed);
    }

    Framebuffer fb;
    if (!fb_init(&fb, SD_W, SD_H)) {
        fprintf(stderr, "sky-dash: out of memory\n");
        return 1;
    }
    DashGame game = DashGame();
    if (!seed_set) seed = (uint64_t)time(NULL) ^ 0x5bd1e995u;
    game.reset(seed, 0);
    Stage ui = Stage("C+ Sky Dash", SD_W, SD_H);
    if (!ui.ok()) {
        fprintf(stderr, "sky-dash: cannot open window: %s\n", SDL_GetError());
        fb_free(&fb);
        return 1;
    }
    double last = ui.time();
    int running = 1;
    while (running) {
        int k;
        while ((k = ui.poll()) != 0) {
            if (k == KEY_ESC) running = 0;
            else if (k == KEY_SPACE || k == KEY_UP || k == 'W') {
                if (game.game_over) {
                    int best = game.best;
                    game.reset(seed, best);
                } else {
                    game.trigger_jump();
                }
            } else if (k == KEY_DOWN || k == 'S') {
                game.trigger_slide();
            } else if (k == 'P' && !game.game_over) {
                game.paused = !game.paused;
            } else if (k == 'R') {
                int best = game.best;
                game.reset((uint64_t)time(NULL), best);
            }
        }
        double now = ui.time();
        float dt = (float)(now - last);
        last = now;
        if (demo) dt = 1.0f / 60.0f;
        if (dt > 0.04f) dt = 0.04f;
        game.step(dt, demo);
        game.render(&fb);
        game.draw_hud(&fb);
        ui.present(fb.pixels());
        if (ui.is_closed()) running = 0;
        if (!demo) SDL_Delay(6);
    }
    ui.drop();
    fb_free(&fb);
    return 0;
}
