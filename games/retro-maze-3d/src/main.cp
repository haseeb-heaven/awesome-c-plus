/*
 * retro-maze-3d — GameBoy-green first-person maze in Modern C+.
 *
 * The game core (src/game.hp) is shared by the native SDL3 window and the
 * WebAssembly canvas build in web/index.html.
 */
#include <stdio.h>
#include <stdint.h>
#include "game.hp"
#include "../../common/stage.hp"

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

int main(void) {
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
        ui.present(fb.px);
        if (ui.is_closed()) running = 0;
        SDL_Delay(6);
    }
    ui.drop();
    fb_free(&fb);
    return 0;
}
