/*
 * retro-maze-3d — GameBoy-green first-person maze in Modern C+.
 *
 * The game core (src/game.hp) is shared by the native SDL3 window and the
 * WebAssembly canvas build in web/index.html.
 *
 * Modes:
 *   retro-maze-3d                    SDL3 window
 *   retro-maze-3d --selftest         headless deterministic self-test
 *   retro-maze-3d --bench N          headless N-frame render benchmark (JSON)
 *   retro-maze-3d --shot out.ppm     headless frame capture (--frames, --held, --press)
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

static double rm_now(void) {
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

static unsigned map_key(int k) {
    if (k == KEY_UP || k == 'W') return RM_KEY_UP;
    if (k == KEY_DOWN || k == 'S') return RM_KEY_DOWN;
    if (k == KEY_LEFT || k == 'A') return RM_KEY_LEFT;
    if (k == KEY_RIGHT || k == 'D') return RM_KEY_RIGHT;
    if (k == KEY_SPACE) return RM_KEY_SPACE;
    if (k == KEY_ENTER) return RM_KEY_ENTER;
    if (k == 'R') return RM_KEY_R;
    if (k == 'M') return RM_KEY_M;
    return 0u;
}

static int selftest(void) {
    g_fails = 0;
    Framebuffer fb;
    if (!fb_init(&fb, RETRO_W, RETRO_H)) {
        printf("FAIL framebuffer allocation\n");
        return 1;
    }
    RetroMazeGame a = RetroMazeGame();
    RetroMazeGame b = RetroMazeGame();
    a.reset();
    b.reset();
    chk(a.get_screen() == RM_SCREEN_TITLE, "fresh run opens on the TITLE screen");
    a.render(&fb);
    uint32_t h_title = fb_hash(&fb);
    b.render(&fb);
    chk(h_title != 0 && fb_hash(&fb) == h_title, "title screen render is deterministic");

    int s = 0;
    a.step(1.0f / 60.0f, 0, RM_KEY_DOWN, &s);
    a.step(1.0f / 60.0f, 0, RM_KEY_UP, &s);
    chk(a.get_screen() == RM_SCREEN_TITLE, "menu navigation stays on TITLE");

    a.step(1.0f / 60.0f, 0, RM_KEY_ENTER, &s);
    chk(a.get_screen() == RM_SCREEN_GAMEPLAY, "Enter on the first menu item starts GAMEPLAY");
    a.render(&fb);
    uint32_t h_play = fb_hash(&fb);
    chk(h_play != h_title, "gameplay view renders differently from the title");

    float x0 = a.get_x(), z0 = a.get_z();
    float st0 = a.get_stamina(), t0 = a.get_seconds_left();
    for (int i = 0; i < 30; i++) a.step(1.0f / 60.0f, RM_KEY_W, 0, &s);
    chk(a.get_x() != x0 || a.get_z() != z0, "holding forward moves the player");
    chk(a.get_stamina() < st0 && a.get_seconds_left() < t0, "walking drains stamina and the countdown ticks");

    float ang0 = a.get_angle();
    for (int i = 0; i < 30; i++) a.step(1.0f / 60.0f, RM_KEY_LEFT, 0, &s);
    a.render(&fb);
    chk(a.get_angle() != ang0 && fb_hash(&fb) != h_play, "turning changes the measured angle and the rendered view");

    /* walking into a wall never leaves the maze */
    float bx = a.get_x(), bz = a.get_z();
    int moved_beyond = 0;
    for (int i = 0; i < 240; i++) {
        a.step(1.0f / 60.0f, RM_KEY_RIGHT, 0, &s);
        a.step(1.0f / 60.0f, RM_KEY_W, 0, &s);
        if (a.get_x() < 1.0f || a.get_x() > 30.0f || a.get_z() < 1.0f || a.get_z() > 30.0f) moved_beyond = 1;
    }
    chk(!moved_beyond && a.get_screen() == RM_SCREEN_GAMEPLAY, "collision keeps the player inside the 32x32 maze");

    /* reaching the exit cell (19,9) ends the run as WON */
    a.reset();
    a.step(1.0f / 60.0f, 0, RM_KEY_ENTER, &s);
    a.dbg_warp(19.0f, 9.0f);
    int win_sound = 0;
    a.step(1.0f / 60.0f, 0, 0, &s);
    win_sound = s;
    a.render(&fb);
    chk(a.get_screen() == RM_SCREEN_ENDING && a.is_won() && win_sound == 4, "stepping onto the exit cell shows ENDING as WON");
    a.step(1.0f / 60.0f, 0, RM_KEY_ENTER, &s);
    chk(a.get_screen() == RM_SCREEN_TITLE, "Enter on the ending returns to TITLE");

    /* credits screen reachable from the menu */
    a.reset();
    a.step(1.0f / 60.0f, 0, RM_KEY_DOWN, &s);
    a.step(1.0f / 60.0f, 0, RM_KEY_ENTER, &s);
    chk(a.get_screen() == RM_SCREEN_CREDITS, "second menu item opens CREDITS");
    a.step(1.0f / 60.0f, 0, RM_KEY_ENTER, &s);
    chk(a.get_screen() == RM_SCREEN_TITLE, "Enter on credits returns to TITLE");

    /* the 300 s countdown ends the run as lost */
    a.reset();
    a.step(1.0f / 60.0f, 0, RM_KEY_ENTER, &s);
    for (int i = 0; i < 3100 && a.get_screen() == RM_SCREEN_GAMEPLAY; i++) a.step(0.1f, 0, 0, &s);
    chk(a.get_screen() == RM_SCREEN_ENDING && !a.is_won(), "the 300 s timer ends the run as lost");

    /* M toggles the minimap and changes the view */
    a.reset();
    a.step(1.0f / 60.0f, 0, RM_KEY_ENTER, &s);
    a.render(&fb);
    uint32_t h_map = fb_hash(&fb);
    a.step(1.0f / 60.0f, 0, RM_KEY_M, &s);
    a.render(&fb);
    chk(fb_hash(&fb) != h_map, "M toggles the minimap overlay");

    /* a scripted 240-frame gameplay run is deterministic */
    uint32_t hashes[2];
    for (int run = 0; run < 2; run++) {
        RetroMazeGame g = RetroMazeGame();
        g.reset();
        for (int i = 0; i < 240; i++) {
            int snd = 0;
            unsigned pressed = 0, held = 0;
            if (i == 0) pressed = RM_KEY_ENTER;
            else if (i > 30 && i < 80) held = RM_KEY_W;
            else if (i >= 80 && i < 120) held = RM_KEY_LEFT;
            else if (i >= 120 && i < 160) held = RM_KEY_W;
            else if (i >= 160) held = RM_KEY_D;
            g.step(1.0f / 60.0f, held, pressed, &snd);
            g.render(&fb);
        }
        hashes[run] = fb_hash(&fb);
    }
    chk(hashes[0] != 0 && hashes[0] == hashes[1], "scripted 240-frame run is deterministic");

    fb_free(&fb);
    int checks = 16;
    if (g_fails == 0) printf("SELFTEST PASSED (%d checks)\n", checks);
    return g_fails == 0 ? 0 : 1;
}

static int run_bench(int n) {
    Framebuffer fb;
    if (!fb_init(&fb, RETRO_W, RETRO_H)) return 1;
    RetroMazeGame g = RetroMazeGame();
    g.reset();
    double t0 = rm_now();
    for (int i = 0; i < n; i++) {
        int s = 0;
        unsigned pressed = 0, held = 0;
        if (i == 0) pressed = RM_KEY_ENTER;
        else if (i > 30 && i < 120) held = RM_KEY_W;
        else if (i >= 120 && i < 160) held = RM_KEY_LEFT;
        else if (i >= 160) held = RM_KEY_W;
        g.step(1.0f / 60.0f, held, pressed, &s);
        g.render(&fb);
    }
    double ms = (rm_now() - t0) * 1000.0 / (double)n;
    printf("{\"frames\": %d, \"ms_per_frame\": %.3f, \"fps\": %.1f, \"hash\": \"%08x\", \"screen\": %d}\n",
           n, ms, 1000.0 / ms, fb_hash(&fb), g.get_screen());
    fb_free(&fb);
    return 0;
}

static int run_shot(const char *path, int frames, unsigned held, unsigned pressed) {
    Framebuffer fb;
    if (!fb_init(&fb, RETRO_W, RETRO_H)) return 1;
    RetroMazeGame g = RetroMazeGame();
    g.reset();
    for (int i = 0; i < frames; i++) {
        int s = 0;
        g.step(1.0f / 60.0f, held, i == 0 ? pressed : 0u, &s);
        g.render(&fb);
    }
    int ok = fb_ppm(&fb, path);
    printf("{\"shot\": \"%s\", \"ok\": %d, \"frames\": %d, \"hash\": \"%08x\", \"screen\": %d}\n",
           path, ok, frames, fb_hash(&fb), g.get_screen());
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
            printf("usage: retro-maze-3d [--selftest] [--bench N] [--shot out.ppm --frames N --held B --press B]\n");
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
    if (!fb_init(&fb, RETRO_W, RETRO_H)) {
        fprintf(stderr, "retro-maze-3d: out of memory\n");
        return 1;
    }
    RetroMazeGame game = RetroMazeGame();
    RetroMazeGame *g = &game;
    g->reset();
    Stage ui = Stage("Retro Maze 3D - C+", RETRO_W, RETRO_H);
    if (!ui.ok()) {
        fprintf(stderr, "retro-maze-3d: cannot open window: %s\n", SDL_GetError());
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
        if (ui.held_key(KEY_UP) || ui.held_key('W')) held |= RM_KEY_UP;
        if (ui.held_key(KEY_DOWN) || ui.held_key('S')) held |= RM_KEY_DOWN;
        if (ui.held_key(KEY_LEFT)) held |= RM_KEY_LEFT;
        if (ui.held_key(KEY_RIGHT)) held |= RM_KEY_RIGHT;
        if (ui.held_key('A')) held |= RM_KEY_A;
        if (ui.held_key('D')) held |= RM_KEY_D;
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
