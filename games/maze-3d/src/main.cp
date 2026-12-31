/*
 * maze-3d — first-person maze in Modern C+.
 *
 * The game core (src/game.hp) is shared by the native SDL3 window and the
 * WebAssembly canvas build in web/index.html. WASD/arrows walk and turn,
 * find the green exit pillar, R resets.
 *
 * Modes:
 *   maze-3d                         SDL3 window
 *   maze-3d --selftest              headless deterministic self-test
 *   maze-3d --bench N               headless N-frame render benchmark (JSON)
 *   maze-3d --shot out.ppm [...]    headless frame capture (--frames, --held, --press)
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

static double m3_now(void) {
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

static int selftest(void) {
    g_fails = 0;
    Framebuffer fb;
    if (!fb_init(&fb, MAZE3D_W, MAZE3D_H)) {
        printf("FAIL framebuffer allocation\n");
        return 1;
    }
    Maze3DGame g1 = Maze3DGame();
    Maze3DGame g2 = Maze3DGame();
    g1.reset();
    g2.reset();
    chk(g1.get_steps() == 0 && !g1.is_won(), "fresh run starts at zero steps, not won");

    g1.render(&fb);
    uint32_t h0 = fb_hash(&fb);
    g2.render(&fb);
    chk(h0 != 0 && fb_hash(&fb) == h0, "initial raycast render is deterministic");

    /* turning changes the view; R returns to the start view */
    for (int i = 0; i < 30; i++) {
        int s = 0;
        g1.step(1.0f / 60.0f, MAZE3D_KEY_RIGHT, 0, &s);
    }
    g1.render(&fb);
    chk(fb_hash(&fb) != h0, "turning right changes the rendered view");
    int s0 = 0;
    g1.step(1.0f / 60.0f, 0, MAZE3D_KEY_R, &s0);
    g1.render(&fb);
    chk(fb_hash(&fb) == h0 && g1.get_steps() == 0, "R resets the player and view");

    /* walking forward moves the player and bumps into a wall */
    float sx = g1.get_x();
    int step_sound = 0;
    for (int i = 0; i < 600; i++) {
        int s = 0;
        g1.step(1.0f / 60.0f, MAZE3D_KEY_UP, 0, &s);
        if (s != 0) step_sound = s;
    }
    float bx = g1.get_x();
    chk(bx > sx, "holding forward walks down the corridor");
    chk(bx < 15.0f, "the east wall stops the player at cell 14");
    int steps_before = g1.get_steps();
    int bump = 0;
    for (int i = 0; i < 20; i++) {
        int s = 0;
        g1.step(1.0f / 60.0f, MAZE3D_KEY_UP, 0, &s);
        if (s == 2) bump = 1;
    }
    chk(g1.get_steps() == steps_before && bump, "walking into a wall produces a bump and no movement");
    chk(step_sound == 1 || step_sound == 2, "stepping emits a sound event");

    /* reaching the exit cell wins */
    g1.reset();
    g1.dbg_warp(13.2f, 14.5f);
    int win_sound = 0;
    for (int i = 0; i < 120 && !g1.is_won(); i++) {
        int s = 0;
        g1.step(1.0f / 60.0f, MAZE3D_KEY_UP, 0, &s);
        if (s != 0) win_sound = s;
    }
    g1.render(&fb);
    chk(g1.is_won() && win_sound == 3, "reaching the exit cell sets WON and plays the exit tone");

    /* scripted input produces an identical framebuffer hash on two runs */
    uint32_t hashes[2];
    for (int run = 0; run < 2; run++) {
        Maze3DGame g = Maze3DGame();
        g.reset();
        for (int i = 0; i < 240; i++) {
            int s = 0;
            unsigned held = MAZE3D_KEY_UP;
            if (i >= 90 && i < 130) held = MAZE3D_KEY_RIGHT;
            if (i >= 130) held = MAZE3D_KEY_UP;
            g.step(1.0f / 60.0f, held, 0, &s);
            g.render(&fb);
        }
        hashes[run] = fb_hash(&fb);
    }
    chk(hashes[0] != 0 && hashes[0] == hashes[1], "scripted 240-frame run is deterministic");

    fb_free(&fb);
    if (g_fails == 0) printf("SELFTEST PASSED (%d checks)\n", 10);
    return g_fails == 0 ? 0 : 1;
}

static int run_bench(int n) {
    Framebuffer fb;
    if (!fb_init(&fb, MAZE3D_W, MAZE3D_H)) return 1;
    Maze3DGame g = Maze3DGame();
    g.reset();
    double t0 = m3_now();
    for (int i = 0; i < n; i++) {
        int s = 0;
        unsigned held = MAZE3D_KEY_UP;
        if (i >= 120 && i < 160) held = MAZE3D_KEY_RIGHT;
        else if (i >= 160) held = MAZE3D_KEY_UP;
        g.step(1.0f / 60.0f, held, 0, &s);
        g.render(&fb);
    }
    double ms = (m3_now() - t0) * 1000.0 / (double)n;
    printf("{\"frames\": %d, \"ms_per_frame\": %.3f, \"fps\": %.1f, \"hash\": \"%08x\", \"steps\": %d, \"won\": %d}\n",
           n, ms, 1000.0 / ms, fb_hash(&fb), g.get_steps(), g.is_won());
    fb_free(&fb);
    return 0;
}

static int run_shot(const char *path, int frames, unsigned held, unsigned pressed) {
    Framebuffer fb;
    if (!fb_init(&fb, MAZE3D_W, MAZE3D_H)) return 1;
    Maze3DGame g = Maze3DGame();
    g.reset();
    for (int i = 0; i < frames; i++) {
        int s = 0;
        g.step(1.0f / 60.0f, held, i == 0 ? pressed : 0u, &s);
        g.render(&fb);
    }
    int ok = fb_ppm(&fb, path);
    printf("{\"shot\": \"%s\", \"ok\": %d, \"frames\": %d, \"hash\": \"%08x\", \"steps\": %d}\n",
           path, ok, frames, fb_hash(&fb), g.get_steps());
    fb_free(&fb);
    return ok ? 0 : 1;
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
            printf("usage: maze-3d [--selftest] [--bench N] [--shot out.ppm --frames N --held B --press B]\n");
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
    if (!fb_init(&fb, MAZE3D_W, MAZE3D_H)) {
        fprintf(stderr, "maze-3d: out of memory\n");
        return 1;
    }
    Maze3DGame game = Maze3DGame();
    Maze3DGame *g = &game;
    g->reset();
    Stage ui = Stage("C+ Maze 3D", MAZE3D_W, MAZE3D_H);
    if (!ui.ok()) {
        fprintf(stderr, "maze-3d: cannot open window: %s\n", SDL_GetError());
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
            if (k == 'R') pressed |= MAZE3D_KEY_R;
        }
        unsigned held = 0;
        if (ui.held_key(KEY_UP) || ui.held_key('W')) held |= MAZE3D_KEY_UP;
        if (ui.held_key(KEY_DOWN) || ui.held_key('S')) held |= MAZE3D_KEY_DOWN;
        if (ui.held_key(KEY_LEFT) || ui.held_key('A')) held |= MAZE3D_KEY_LEFT;
        if (ui.held_key(KEY_RIGHT) || ui.held_key('D')) held |= MAZE3D_KEY_RIGHT;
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
