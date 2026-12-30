/*
 * neon-breakout — 2D arcade breakout in Modern C+, a faithful port of
 * haseeb-heaven/awesome-goose src/games2d/neon_breakout/neon_breakout.goose.
 *
 * Modes:
 *   neon-breakout                       SDL3 window (A/D or arrows, Space, R)
 *   neon-breakout --demo                SDL3 window driven by the demo AI
 *   neon-breakout --selftest | --test   headless deterministic self-test
 *   neon-breakout --bench N             headless N-frame demo benchmark (JSON)
 *   neon-breakout --shot out.ppm [...]  headless frame capture
 *   neon-breakout --screenshot out.png  headless PNG capture (same flags)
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

static double nb_now(void) {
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

/* the original's --demo setup: lively pre-cleared pocket + aimed ball */
static void setup_demo(BreakoutGame *g, uint64_t seed) {
    g->reset(seed);
    g->launched = 1;
    for (int r = 4; r < 6; r++) {
        for (int c = 3; c < 7; c++) {
            g->set_brick_hp(r * NB_COLS + c, 0);
            g->remaining_bricks--;
        }
    }
    g->score = 650;
    g->combo = 3;
    g->ball_x = 395.0f;
    g->ball_y = 265.0f;
    g->ball_vx = 185.0f;
    g->ball_vy = -295.0f;
}

static int selftest(void) {
    g_fails = 0;
    Framebuffer fb;
    if (!fb_init(&fb, NB_W, NB_H)) {
        printf("FAIL framebuffer allocation\n");
        return 1;
    }

    BreakoutGame g = BreakoutGame();
    g.reset(123);
    chk(g.remaining_bricks == 60, "initial brick count must be 60");
    chk(g.lives == 3 && g.level == 1 && g.score == 0 && g.combo == 0, "fresh game starts at level 1, 3 lives, score 0");
    chk(fabsf(g.brick(0).w - 64.8f) < 0.01f && fabsf(g.brick(0).x - 40.0f) < 0.01f &&
        fabsf(g.brick(0).y - 84.0f) < 0.01f && fabsf(g.brick(1).x - 112.8f) < 0.01f,
        "brick geometry: 64.8 wide, 8 gap, margin 40, start y 84");
    chk(g.brick(0).hp == 2 && g.brick(9).hp == 2 && g.brick(10).hp == 2 &&
        g.brick(19).hp == 2 && g.brick(20).hp == 1 && g.brick(59).hp == 1,
        "armored bricks: top two rows take 2 hits, lower four rows 1 hit");
    chk(fabsf(g.ball_r - 8.0f) < 0.001f && fabsf(g.paddle_w - 118.0f) < 0.001f &&
        fabsf(g.paddle_h - 14.0f) < 0.001f && !g.launched, "ball radius 8, paddle 118x14, unlaunched");

    /* the original --test: forced brick hit awards 50 pts, decrements count */
    g.launched = 1;
    g.ball_x = g.brick(55).x + g.brick(55).w * 0.5f;
    g.ball_y = g.brick(55).y + g.brick(55).h + g.ball_r - 1.0f;
    g.ball_vx = 0.0f;
    g.ball_vy = -100.0f;
    g.step(0.016f, 0.0f, 0);
    chk(g.hit_brick && g.score == 50 && g.remaining_bricks == 59,
        "brick hit must decrement brick count and award 50 pts");

    /* combo multiplies consecutive brick hits: 50 then 100 */
    BreakoutGame gc = BreakoutGame();
    gc.reset(456);
    gc.launched = 1;
    gc.ball_x = gc.brick(57).x + gc.brick(57).w * 0.5f;
    gc.ball_y = gc.brick(57).y + gc.brick(57).h + gc.ball_r - 1.0f;
    gc.ball_vx = 0.0f;
    gc.ball_vy = -100.0f;
    gc.step(0.016f, 0.0f, 0);
    int s1 = gc.score;
    gc.ball_x = gc.brick(58).x + gc.brick(58).w * 0.5f;
    gc.ball_y = gc.brick(58).y + gc.brick(58).h + gc.ball_r - 1.0f;
    gc.ball_vx = 0.0f;
    gc.ball_vy = -100.0f;
    gc.step(0.016f, 0.0f, 0);
    chk(s1 == 50 && gc.score == 150 && gc.combo == 2,
        "combo scoring: consecutive brick hits score 50 then 100 (150 total)");

    /* armored brick needs two hits; first hit keeps it on the board */
    BreakoutGame ga = BreakoutGame();
    ga.reset(789);
    ga.launched = 1;
    ga.ball_x = ga.brick(0).x + ga.brick(0).w * 0.5f;
    ga.ball_y = ga.brick(0).y + ga.brick(0).h + ga.ball_r - 1.0f;
    ga.ball_vx = 0.0f;
    ga.ball_vy = -100.0f;
    ga.step(0.016f, 0.0f, 0);
    int after1 = ga.brick(0).hp;
    int rem1 = ga.remaining_bricks;
    ga.ball_x = ga.brick(0).x + ga.brick(0).w * 0.5f;
    ga.ball_y = ga.brick(0).y + ga.brick(0).h + ga.ball_r - 1.0f;
    ga.ball_vx = 0.0f;
    ga.ball_vy = -100.0f;
    ga.step(0.016f, 0.0f, 0);
    chk(after1 == 1 && rem1 == 60 && ga.brick(0).hp == 0 && ga.remaining_bricks == 59 &&
        ga.score == 150 && ga.hit_brick, "armored brick: first hit chips to hp 1, second hit destroys it");

    /* the original --test: forced paddle bounce reverses vertical velocity */
    BreakoutGame gp = BreakoutGame();
    gp.reset(123);
    gp.launched = 1;
    gp.combo = 4;
    gp.ball_x = gp.paddle_x + 20.0f;
    gp.ball_y = (float)NB_H - 42.0f - gp.ball_r + 1.0f;
    gp.ball_vx = 0.0f;
    gp.ball_vy = 200.0f;
    gp.step(0.016f, 0.0f, 0);
    chk(gp.hit_paddle && gp.ball_vy < 0.0f && gp.combo == 0,
        "paddle bounce must reverse vertical velocity and reset the combo");

    /* angle-based paddle physics: centre hit is vertical, edge hit sends sideways */
    BreakoutGame ge = BreakoutGame();
    ge.reset(321);
    ge.launched = 1;
    ge.ball_x = ge.paddle_x + 50.0f;
    ge.ball_y = (float)NB_H - 42.0f - ge.ball_r + 1.0f;
    ge.ball_vx = 0.0f;
    ge.ball_vy = 260.0f;
    ge.step(0.016f, 0.0f, 0);
    chk(ge.hit_paddle && ge.ball_vx > 50.0f && ge.ball_vy < -50.0f,
        "paddle edge hit deflects the ball sideways (rel = 50/59, ang = rel * 1.05)");

    /* walls: left, right and top bounce */
    BreakoutGame gw = BreakoutGame();
    gw.reset(11);
    gw.launched = 1;
    gw.ball_x = 14.0f;
    gw.ball_y = 400.0f;
    gw.ball_vx = -200.0f;
    gw.ball_vy = 0.0f;
    gw.step(0.016f, 0.0f, 0);
    int left_ok = gw.hit_wall && gw.ball_vx > 0.0f && gw.ball_x >= 20.0f;
    gw.ball_x = (float)NB_W - 14.0f;
    gw.ball_y = 400.0f;
    gw.ball_vx = 200.0f;
    gw.ball_vy = 0.0f;
    gw.step(0.016f, 0.0f, 0);
    int right_ok = gw.hit_wall && gw.ball_vx < 0.0f && gw.ball_x <= (float)NB_W - 20.0f;
    gw.ball_x = 400.0f;
    gw.ball_y = 56.0f;
    gw.ball_vx = 0.0f;
    gw.ball_vy = -200.0f;
    gw.step(0.016f, 0.0f, 0);
    int top_ok = gw.hit_wall && gw.ball_vy > 0.0f && gw.ball_y >= 62.0f;
    chk(left_ok && right_ok && top_ok, "walls: left, right and top reflect the ball inside the arena");

    /* missing the ball costs a life, then ends the game on the last life */
    BreakoutGame gm = BreakoutGame();
    gm.reset(22);
    gm.launched = 1;
    gm.ball_y = (float)NB_H + 20.0f;
    gm.ball_x = 400.0f;
    gm.ball_vx = 0.0f;
    gm.ball_vy = 300.0f;
    gm.step(0.016f, 0.0f, 0);
    int miss_ok = gm.lives == 2 && !gm.game_over && !gm.launched;
    gm.launched = 1;
    gm.ball_y = (float)NB_H + 20.0f;
    gm.step(0.016f, 0.0f, 0);
    gm.launched = 1;
    gm.ball_y = (float)NB_H + 20.0f;
    gm.step(0.016f, 0.0f, 0);
    chk(miss_ok && gm.lives == 0 && gm.game_over == 1 && gm.combo == 0,
        "missed ball: lives 3 -> 2 -> 1 -> 0, GAME OVER on the last life");

    /* clearing the board advances the level, resets bricks and raises ball speed */
    BreakoutGame gl = BreakoutGame();
    gl.reset(33);
    gl.launched = 1;
    for (int i = 0; i < NB_BRICKS - 1; i++) gl.set_brick_hp(i, 0);
    gl.remaining_bricks = 1;
    gl.ball_x = gl.brick(59).x + gl.brick(59).w * 0.5f;
    gl.ball_y = gl.brick(59).y + gl.brick(59).h + gl.ball_r - 1.0f;
    gl.ball_vx = 0.0f;
    gl.ball_vy = -100.0f;
    gl.step(0.016f, 0.0f, 0);
    chk(gl.level == 2 && gl.score == 550 && gl.remaining_bricks == 60 && gl.brick(0).hp == 2 &&
        !gl.launched && fabsf(gl.ball_vx - 226.3f) < 0.1f && fabsf(gl.ball_vy + 284.7f) < 0.1f,
        "level clear: +500 bonus, level 2, fresh 60-brick grid, ball speed 365 (226.3, -284.7)");

    /* demo AI tracks the ball */
    BreakoutGame gd = BreakoutGame();
    gd.reset(44);
    gd.launched = 1;
    gd.ball_x = 200.0f;
    gd.ball_y = 300.0f;
    gd.ball_vx = 0.0f;
    gd.ball_vy = 0.0f;
    float before = gd.paddle_x;
    for (int i = 0; i < 60; i++) gd.step(1.0f / 60.0f, 0.0f, 1);
    chk(gd.paddle_x < before && fabsf(gd.paddle_x - gd.ball_x) < 10.0f,
        "demo AI moves the paddle towards the ball");

    /* deterministic 600-frame demo run: same seed -> same state and frame hash */
    vector<uint32_t> hashes;
    vector<int> scores;
    vector<int> bricks_left;
    for (int run = 0; run < 2; run++) {
        BreakoutGame run_g = BreakoutGame();
        run_g.reset(123);
        run_g.launched = 1;
        for (int i = 0; i < 600; i++) {
            run_g.step(1.0f / 60.0f, 0.0f, 1);
            run_g.render(&fb);
            run_g.draw_hud(&fb);
        }
        hashes.push(fb_hash(&fb));
        scores.push(run_g.score);
        bricks_left.push(run_g.remaining_bricks);
        run_g.drop();
    }
    chk(hashes.at(0) != 0 && hashes.at(0) == hashes.at(1) && scores.at(0) == scores.at(1) &&
        bricks_left.at(0) == bricks_left.at(1) && scores.at(0) > 0,
        "scripted 600-frame demo run is deterministic and breaks bricks");
    hashes.drop();
    scores.drop();
    bricks_left.drop();

    /* renderer: full quad batch and a colourful frame */
    BreakoutGame gr = BreakoutGame();
    setup_demo(&gr, 777);
    int quads = gr.render(&fb);
    gr.draw_hud(&fb);
    vector<unsigned char> seen;
    for (int i = 0; i < 8192; i++) {
        unsigned char zero = 0;
        seen.push(zero);
    }
    int colors = 0;
    for (int i = 0; i < NB_W * NB_H; i++) {
        uint32_t c = fb.pixels()[i];
        uint32_t k = ((c >> 16) & 255u) * 64u + ((c >> 8) & 255u);
        if (k < 8192 && seen.at(k) == 0) { seen.set(k, 1); colors++; }
    }
    chk(quads > 100 && quads <= 8192 / 6, "vertex batch size valid (quad count in range)");
    chk(colors > 8, "renderer produces a colourful non-empty framebuffer");
    seen.drop();

    fb_free(&fb);
    if (g_fails == 0) printf("SELFTEST PASSED (%d checks)\n", g_checks);
    return g_fails == 0 ? 0 : 1;
}

static int run_bench(int n) {
    Framebuffer fb;
    if (!fb_init(&fb, NB_W, NB_H)) return 1;
    BreakoutGame g = BreakoutGame();
    setup_demo(&g, 777);
    double t0 = nb_now();
    for (int i = 0; i < n; i++) {
        g.step(1.0f / 60.0f, 0.0f, 1);
        g.render(&fb);
        g.draw_hud(&fb);
    }
    double ms = (nb_now() - t0) * 1000.0 / (double)n;
    printf("{\"frames\": %d, \"ms_per_frame\": %.3f, \"fps\": %.1f, \"hash\": \"%08x\", "
           "\"score\": %d, \"level\": %d, \"lives\": %d, \"bricks\": %d}\n",
           n, ms, 1000.0 / ms, fb_hash(&fb), g.score, g.level, g.lives, g.remaining_bricks);
    fb_free(&fb);
    return 0;
}

static int run_shot(const char *path, int frames, int demo, unsigned held, unsigned pressed, uint64_t seed) {
    Framebuffer fb;
    if (!fb_init(&fb, NB_W, NB_H)) return 1;
    BreakoutGame g = BreakoutGame();
    if (demo) setup_demo(&g, seed);
    else g.reset(seed);
    for (int i = 0; i < frames; i++) {
        unsigned press = (i == 0) ? pressed : 0u;
        if (press & NB_KEY_R) setup_demo(&g, seed);
        if (press & NB_KEY_SPACE) {
            if (g.game_over) { if (demo) setup_demo(&g, seed); else g.reset(seed); g.launched = 1; }
            else if (!g.launched) g.launched = 1;
            else g.paused = !g.paused;
        }
        float move_dir = 0.0f;
        if (held & (NB_KEY_LEFT | NB_KEY_A)) move_dir -= 1.0f;
        if (held & (NB_KEY_RIGHT | NB_KEY_D)) move_dir += 1.0f;
        g.step(1.0f / 60.0f, move_dir, demo);
        g.render(&fb);
        g.draw_hud(&fb);
    }
    int ok = 0;
    size_t len = strlen(path);
    if (len >= 4 && strcmp(path + len - 4, ".png") == 0) ok = fb_png(&fb, path);
    else ok = fb_ppm(&fb, path);
    printf("{\"shot\": \"%s\", \"ok\": %d, \"frames\": %d, \"hash\": \"%08x\", \"score\": %d, "
           "\"level\": %d, \"lives\": %d, \"bricks\": %d, \"combo\": %d, \"launched\": %d, "
           "\"game_over\": %d, \"paused\": %d, \"paddle_x\": %.1f, \"ball_x\": %.1f, \"ball_y\": %.1f}\n",
           path, ok, frames, fb_hash(&fb), g.score, g.level, g.lives, g.remaining_bricks,
           g.combo, g.launched, g.game_over, g.paused, g.paddle_x, g.ball_x, g.ball_y);
    fb_free(&fb);
    return ok ? 0 : 1;
}

static void usage(void) {
    printf("usage: neon-breakout [--demo] [--selftest|--test] [--bench N]\n"
           "                     [--shot out.ppm|--screenshot out.png --frames N --demo]\n"
           "                     [--held B --press B --seed N]\n");
}

int main(int argc, char **argv) {
    int bench_n = 0;
    int demo = 0;
    int had_demo_flag = 0;
    int frames = 1;
    unsigned held = 0u, pressed = 0u;
    uint64_t seed = 777;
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
            had_demo_flag = 1;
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
        if (!seed_set) seed = demo ? 777 : 123;
        return run_shot(shot, frames, demo, held, pressed, seed);
    }

    Framebuffer fb;
    if (!fb_init(&fb, NB_W, NB_H)) {
        fprintf(stderr, "neon-breakout: out of memory\n");
        return 1;
    }
    BreakoutGame game = BreakoutGame();
    if (!seed_set) seed = (uint64_t)time(NULL) ^ 0x5bd1e995u;
    if (demo) setup_demo(&game, seed);
    else game.reset(seed);
    if (had_demo_flag && !shot) game.launched = game.launched ? game.launched : 0;
    Stage ui = Stage("C+ Neon Breakout", NB_W, NB_H);
    if (!ui.ok()) {
        fprintf(stderr, "neon-breakout: cannot open window: %s\n", SDL_GetError());
        fb_free(&fb);
        return 1;
    }
    double last = ui.time();
    int running = 1;
    while (running) {
        int k;
        while ((k = ui.poll()) != 0) {
            if (k == KEY_ESC) running = 0;
            else if (k == KEY_SPACE || k == ' ') {
                if (game.game_over) {
                    if (demo) setup_demo(&game, seed);
                    else game.reset(seed);
                    game.launched = 1;
                } else if (!game.launched) {
                    game.launched = 1;
                } else {
                    game.paused = !game.paused;
                }
            } else if (k == 'R') {
                if (demo) setup_demo(&game, seed);
                else game.reset(seed);
            }
        }
        float move_dir = 0.0f;
        if (ui.held_key(KEY_LEFT) || ui.held_key('A')) move_dir -= 1.0f;
        if (ui.held_key(KEY_RIGHT) || ui.held_key('D')) move_dir += 1.0f;
        double now = ui.time();
        float dt = (float)(now - last);
        last = now;
        if (demo) dt = 1.0f / 60.0f;
        if (dt > 0.04f) dt = 0.04f;
        game.step(dt, move_dir, demo);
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
