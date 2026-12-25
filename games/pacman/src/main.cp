/*
 * pacman — arcade Pac-Man in Modern C+.
 *
 * The game core (src/game.hp) is shared by the native SDL3 window and the
 * WebAssembly canvas build in web/index.html.  Arrows/WASD turn, P pauses,
 * R restarts.
 */
#include <stdio.h>
#include <stdint.h>
#include "game.hp"
#include "../../common/stage.hp"

int main(void) {
    Framebuffer fb;
    if (!fb_init(&fb, PAC_W, PAC_H)) {
        fprintf(stderr, "pacman: out of memory\n");
        return 1;
    }
    PacGame game = PacGame();
    PacGame *g = &game;
    g->reset();
    Stage ui = Stage("C+ Pac-Man", PAC_W, PAC_H);
    if (!ui.ok()) {
        fprintf(stderr, "pacman: cannot open window: %s\n", SDL_GetError());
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
            if (k == 'R') pressed |= PAC_KEY_R;
            if (k == 'P') pressed |= PAC_KEY_P;
        }
        unsigned held = 0;
        if (ui.held_key(KEY_UP) || ui.held_key('W')) held |= PAC_KEY_UP;
        if (ui.held_key(KEY_DOWN) || ui.held_key('S')) held |= PAC_KEY_DOWN;
        if (ui.held_key(KEY_LEFT) || ui.held_key('A')) held |= PAC_KEY_LEFT;
        if (ui.held_key(KEY_RIGHT) || ui.held_key('D')) held |= PAC_KEY_RIGHT;
        double now = ui.time();
        float dt = (float)(now - last);
        last = now;
        g->step(dt, held, pressed);
        g->render(&fb);
        ui.present(fb.px);
        if (ui.is_closed()) running = 0;
        SDL_Delay(6);
    }
    ui.drop();
    fb_free(&fb);
    return 0;
}
