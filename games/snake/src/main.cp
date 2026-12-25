/*
 * snake — classic snake in Modern C+.
 *
 * The same game core (src/game.hp) drives the native SDL3 window and the
 * WebAssembly canvas build in web/index.html.  Arrows/WASD steer, P pauses,
 * R restarts.
 */
#include <stdio.h>
#include <stdint.h>
#include "game.hp"
#include "../../common/stage.hp"

static unsigned map_key(int k) {
    if (k == KEY_UP || k == 'W') return SNAKE_KEY_UP;
    if (k == KEY_DOWN || k == 'S') return SNAKE_KEY_DOWN;
    if (k == KEY_LEFT || k == 'A') return SNAKE_KEY_LEFT;
    if (k == KEY_RIGHT || k == 'D') return SNAKE_KEY_RIGHT;
    if (k == 'R') return SNAKE_KEY_R;
    if (k == 'P') return SNAKE_KEY_P;
    return 0u;
}

int main(void) {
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
        ui.present(fb.px);
        if (ui.is_closed()) running = 0;
        SDL_Delay(6);
    }
    ui.drop();
    fb_free(&fb);
    return 0;
}
