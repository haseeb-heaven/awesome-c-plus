/*
 * maze-3d — first-person maze in Modern C+.
 *
 * The game core (src/game.hp) is shared by the native SDL3 window and the
 * WebAssembly canvas build in web/index.html. WASD/arrows walk and turn,
 * find the green exit pillar, R resets.
 */
#include <stdio.h>
#include <stdint.h>
#include "game.hp"
#include "../../common/stage.hp"

int main(void) {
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
        ui.present(fb.px);
        if (ui.is_closed()) running = 0;
        SDL_Delay(6);
    }
    ui.drop();
    fb_free(&fb);
    return 0;
}
