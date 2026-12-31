/*
 * snake — classic snake in Modern C+.
 *
 * The same game core (src/game.hp) drives the native SDL3 window and the
 * WebAssembly canvas build in web/index.html.  Arrows/WASD steer, P pauses,
 * R restarts.
 *
 * Modes:
 *   snake                         SDL3 window
 *   snake --selftest              headless deterministic self-test
 *   snake --bench N               headless N-frame render benchmark (JSON)
 *   snake --shot out.ppm [...]    headless frame capture (--frames, --held, --press)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include <time.h>
#include <cplus/vector.h>
#include "game.hp"
#include "../../common/stage.hp"

static double sn_now(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static int g_fails = 0;

static void chk(int ok, const char *msg) {
    if (ok) {
        printf("PASS %s\n", msg);
    } else {
        printf("FAIL %s\n", msg);
        g_fails++;
    }
}

static unsigned dir_key(int dx, int dy) {
    if (dx < 0) return SNAKE_KEY_LEFT;
    if (dx > 0) return SNAKE_KEY_RIGHT;
    if (dy < 0) return SNAKE_KEY_UP;
    return SNAKE_KEY_DOWN;
}

static int selftest(void) {
    g_fails = 0;
    Framebuffer fb;
    if (!fb_init(&fb, SNAKE_W, SNAKE_H)) {
        printf("FAIL framebuffer allocation\n");
        return 1;
    }
    SnakeGame a = SnakeGame();
    SnakeGame b = SnakeGame();
    a.reset();
    b.reset();
    chk(a.is_alive() && a.get_len() == 4 && a.get_score() == 0 && a.get_head_x() == 6 && a.get_head_y() == SNAKE_ROWS / 2,
        "fresh run starts at length 4, score 0, centred head");
    chk(a.get_food_x() >= 0 && a.get_food_x() < SNAKE_COLS && a.get_food_y() >= 0 && a.get_food_y() < SNAKE_ROWS,
        "food is placed inside the playfield");

    a.render(&fb);
    uint32_t h0 = fb_hash(&fb);
    b.render(&fb);
    chk(h0 != 0 && fb_hash(&fb) == h0, "initial render is deterministic");

    for (int i = 0; i < 8; i++) {
        int s0 = 0;
        a.step(1.0f / 60.0f, 0, 0, &s0);
    }
    chk(a.get_head_x() == 7 && a.get_head_y() == SNAKE_ROWS / 2, "one step interval advances the snake one cell right");

    int s1 = 0;
    a.step(SNAKE_STEP_INTERVAL + 0.001f, 0, SNAKE_KEY_UP, &s1);
    chk(a.get_head_y() == SNAKE_ROWS / 2 - 1, "steering up turns the snake on the next step");

    /* pause freezes the simulation until P is pressed again */
    b.reset();
    int sp = 0;
    b.step(1.0f / 60.0f, 0, SNAKE_KEY_P, &sp);
    int px = b.get_head_x(), py = b.get_head_y();
    for (int i = 0; i < 20; i++) b.step(SNAKE_STEP_INTERVAL, 0, 0, &sp);
    chk(b.is_paused() && b.get_head_x() == px && b.get_head_y() == py, "P pauses the snake in place");
    b.step(1.0f / 60.0f, 0, SNAKE_KEY_P, &sp);
    for (int i = 0; i < 5; i++) b.step(SNAKE_STEP_INTERVAL, 0, 0, &sp);
    chk(!b.is_paused() && (b.get_head_x() != px || b.get_head_y() != py), "P again resumes movement");

    /* steering toward the food eats it, grows the snake and scores */
    b.reset();
    int dx = 1, dy = 0;
    int eaten = 0;
    for (int i = 0; i < 200 && !eaten; i++) {
        int hx = b.get_head_x(), hy = b.get_head_y();
        int fx = b.get_food_x(), fy = b.get_food_y();
        if (dx != 0) {
            if (hx == fx) {
                dx = 0;
                dy = (fy < hy) ? -1 : 1;
            } else if ((hx < fx && dx < 0) || (hx > fx && dx > 0)) {
                dx = 0;
                dy = (hy > 0) ? -1 : 1;
            }
        } else {
            if (hy == fy) {
                dy = 0;
                dx = (fx < hx) ? -1 : 1;
            } else if ((hy < fy && dy < 0) || (hy > fy && dy > 0)) {
                dy = 0;
                dx = (hx > 0) ? -1 : 1;
            }
        }
        int s = 0;
        b.step(SNAKE_STEP_INTERVAL + 0.001f, 0, dir_key(dx, dy), &s);
        if (s == 1) eaten = 1;
        if (!b.is_alive()) break;
        dx = b.get_head_x() - hx;
        dy = b.get_head_y() - hy;
    }
    chk(eaten && b.get_score() == 1 && b.get_len() == 5, "steered path eats the food: score 1, length 5");

    /* running straight into the right wall ends the game */
    SnakeGame c = SnakeGame();
    c.reset();
    int alive_steps = 0;
    for (int i = 0; i < 60 && c.is_alive(); i++) {
        int s = 0;
        c.step(SNAKE_STEP_INTERVAL + 0.001f, SNAKE_KEY_RIGHT, 0, &s);
        alive_steps++;
    }
    chk(!c.is_alive() && alive_steps >= 10, "hitting the right wall ends the run");
    c.render(&fb);
    chk(fb_hash(&fb) != h0, "game-over screen renders differently from the start");

    /* R restarts a dead run */
    int sr = 0;
    c.step(1.0f / 60.0f, 0, SNAKE_KEY_R, &sr);
    chk(c.is_alive() && c.get_score() == 0 && c.get_len() == 4, "R restarts after a crash");

    /* a scripted 600-frame run is identical on two fresh games */
    uint32_t hashes[2];
    int scores[2];
    for (int run = 0; run < 2; run++) {
        SnakeGame g = SnakeGame();
        g.reset();
        for (int i = 0; i < 600; i++) {
            int s = 0;
            unsigned pressed = 0;
            if (i == 40) pressed = SNAKE_KEY_UP;
            if (i == 120) pressed = SNAKE_KEY_LEFT;
            if (i == 200) pressed = SNAKE_KEY_DOWN;
            if (i == 280) pressed = SNAKE_KEY_RIGHT;
            g.step(1.0f / 60.0f, 0, pressed, &s);
            g.render(&fb);
        }
        hashes[run] = fb_hash(&fb);
        scores[run] = g.get_score();
    }
    chk(hashes[0] != 0 && hashes[0] == hashes[1] && scores[0] == scores[1], "scripted 600-frame run is deterministic");

    fb_free(&fb);
    if (g_fails == 0) printf("SELFTEST PASSED (%d checks)\n", 12);
    return g_fails == 0 ? 0 : 1;
}

static int run_bench(int n) {
    Framebuffer fb;
    if (!fb_init(&fb, SNAKE_W, SNAKE_H)) return 1;
    SnakeGame g = SnakeGame();
    g.reset();
    double t0 = sn_now();
    unsigned loop_keys[4];
    loop_keys[0] = SNAKE_KEY_UP;
    loop_keys[1] = SNAKE_KEY_LEFT;
    loop_keys[2] = SNAKE_KEY_DOWN;
    loop_keys[3] = SNAKE_KEY_RIGHT;
    for (int i = 0; i < n; i++) {
        int s = 0;
        unsigned pressed = 0;
        if (i > 30 && (i - 30) % 30 == 0)
            pressed = loop_keys[((i - 30) / 30) % 4];
        g.step(1.0f / 60.0f, 0, pressed, &s);
        g.render(&fb);
    }
    double ms = (sn_now() - t0) * 1000.0 / (double)n;
    printf("{\"frames\": %d, \"ms_per_frame\": %.3f, \"fps\": %.1f, \"hash\": \"%08x\", \"score\": %d, \"len\": %d}\n",
           n, ms, 1000.0 / ms, fb_hash(&fb), g.get_score(), g.get_len());
    fb_free(&fb);
    return 0;
}

static int run_shot(const char *path, int frames, unsigned held, unsigned pressed) {
    Framebuffer fb;
    if (!fb_init(&fb, SNAKE_W, SNAKE_H)) return 1;
    SnakeGame g = SnakeGame();
    g.reset();
    for (int i = 0; i < frames; i++) {
        int s = 0;
        g.step(1.0f / 60.0f, held, i == 0 ? pressed : 0u, &s);
        g.render(&fb);
    }
    int ok = fb_ppm(&fb, path);
    printf("{\"shot\": \"%s\", \"ok\": %d, \"frames\": %d, \"hash\": \"%08x\", \"score\": %d}\n",
           path, ok, frames, fb_hash(&fb), g.get_score());
    fb_free(&fb);
    return ok ? 0 : 1;
}

static unsigned map_key(int k) {
    if (k == KEY_UP || k == 'W') return SNAKE_KEY_UP;
    if (k == KEY_DOWN || k == 'S') return SNAKE_KEY_DOWN;
    if (k == KEY_LEFT || k == 'A') return SNAKE_KEY_LEFT;
    if (k == KEY_RIGHT || k == 'D') return SNAKE_KEY_RIGHT;
    if (k == 'R') return SNAKE_KEY_R;
    if (k == 'P') return SNAKE_KEY_P;
    return 0u;
}

int main(int argc, char **argv) {
    int bench_n = 0;
    CPLUS_NULLABLE const char *shot = NULL;
    int frames = 1;
    unsigned held = 0, pressed = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--selftest")) {
            return selftest();
        } else if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h")) {
            printf("usage: snake [--selftest] [--bench N] [--shot out.ppm --frames N --held B --press B]\n");
            return 0;
        } else if (!strcmp(argv[i], "--bench") && i + 1 < argc) {
            bench_n = atoi(argv[++i]);
        } else if (!strcmp(argv[i], "--shot") && i + 1 < argc) {
            shot = argv[++i];
        } else if (!strcmp(argv[i], "--frames") && i + 1 < argc) {
            frames = atoi(argv[++i]);
        } else if (!strcmp(argv[i], "--held") && i + 1 < argc) {
            held = (unsigned)strtoul(argv[++i], NULL, 10);
        } else if (!strcmp(argv[i], "--press") && i + 1 < argc) {
            pressed = (unsigned)strtoul(argv[++i], NULL, 10);
        }
    }
    if (bench_n > 0) return run_bench(bench_n);
    if (shot) return run_shot(shot, frames, held, pressed);

    Framebuffer fb;
    if (!fb_init(&fb, SNAKE_W, SNAKE_H)) {
        fprintf(stderr, "snake: out of memory\n");
        return 1;
    }
    SnakeGame game = SnakeGame();
    SnakeGame *g = &game;
    g->reset();
    Stage ui = Stage("C+ Snake", SNAKE_W, SNAKE_H);
    if (!ui.ok()) {
        fprintf(stderr, "snake: cannot open window: %s\n", SDL_GetError());
        fb_free(&fb);
        return 1;
    }
    double last = ui.time();
    int running = 1;
    while (running) {
        unsigned pressed = 0;
        int k;
        while ((k = ui.poll()) != 0) {
            if (k == KEY_ESC) running = 0;
            pressed |= map_key(k);
        }
        unsigned held = 0;
        if (ui.held_key(KEY_UP) || ui.held_key('W')) held |= SNAKE_KEY_UP;
        if (ui.held_key(KEY_DOWN) || ui.held_key('S')) held |= SNAKE_KEY_DOWN;
        if (ui.held_key(KEY_LEFT) || ui.held_key('A')) held |= SNAKE_KEY_LEFT;
        if (ui.held_key(KEY_RIGHT) || ui.held_key('D')) held |= SNAKE_KEY_RIGHT;
        double now = ui.time();
        float dt = (float)(now - last);
        last = now;
        int sound = 0;
        g->step(dt, held, pressed, &sound);
        g->render(&fb);
        ui.present(fb.pixels());
        if (ui.is_closed()) running = 0;
        SDL_Delay(6);
    }
    ui.drop();
    fb_free(&fb);
    return 0;
}
