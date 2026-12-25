/* C+ 2D GUI game: snake, built entirely on the C+ standard library.
 *
 * Demonstrates the first-party libraries (no external game toolkit):
 *   stdlib/gfx_sdl3.hp - real SDL3 window, rect/line/circle/text primitives
 *   stdlib/input.hp    - SDL3 keyboard events and state
 *   stdlib/audio.hp    - miniaudio eat/crash sound effects
 *
 * Game rules follow the classic snake: eat the food, grow, avoid the walls
 * and your own tail.  Arrow keys or WASD steer, P pauses, R restarts.
 *
 * Build & run (from repo root):
 *   sh examples/apps/build.sh snake_gui
 *   ./examples/apps/out/snake_gui
 *
 * Deterministic screenshot mode (no display required):
 *   GUI_PROOF=1 SDL_VIDEODRIVER=dummy ./examples/apps/out/snake_gui
 */
#include "stdlib/gfx_sdl3.hp"
#include "gui_common.hp"

#define WIN_W 700
#define WIN_H 560
#define CELL 28
#define COLS 24
#define ROWS 16
#define GRID_X 14
#define GRID_Y 64
#define MAX_SNAKE (COLS * ROWS)

static int snake_x[MAX_SNAKE];
static int snake_y[MAX_SNAKE];
static int snake_len;
static int dir_x;
static int dir_y;
static int next_x;
static int next_y;
static int food_x;
static int food_y;
static int score;
static int alive;
static int paused;
static int tick;
static unsigned int rng_state;

static unsigned int next_random(void) {
    rng_state = rng_state * 1664525u + 1013904223u;
    return rng_state;
}

static int body_at(int x, int y) {
    int i;
    for (i = 0; i < snake_len; i++)
        if (snake_x[i] == x && snake_y[i] == y)
            return 1;
    return 0;
}

static void place_food(void) {
    int guard = 0;
    do {
        food_x = (int)(next_random() % (unsigned int)COLS);
        food_y = (int)(next_random() % (unsigned int)ROWS);
        guard++;
    } while (body_at(food_x, food_y) && guard < 512);
}

static void reset_game(void) {
    int i;
    snake_len = 4;
    dir_x = 1;
    dir_y = 0;
    next_x = 1;
    next_y = 0;
    score = 0;
    alive = 1;
    paused = 0;
    tick = 0;
    rng_state = 0x5eed1234u;
    for (i = 0; i < snake_len; i++) {
        snake_x[i] = 6 - i;
        snake_y[i] = ROWS / 2;
    }
    place_food();
}

static void step_game(void) {
    int head_x;
    int head_y;
    int i;
    if (!alive || paused)
        return;

    dir_x = next_x;
    dir_y = next_y;
    head_x = snake_x[0] + dir_x;
    head_y = snake_y[0] + dir_y;

    if (head_x < 0 || head_x >= COLS || head_y < 0 || head_y >= ROWS) {
        alive = 0;
        return;
    }
    for (i = 0; i < snake_len - 1; i++) {
        if (snake_x[i] == head_x && snake_y[i] == head_y) {
            alive = 0;
            return;
        }
    }

    for (i = snake_len - 1; i > 0; i--) {
        snake_x[i] = snake_x[i - 1];
        snake_y[i] = snake_y[i - 1];
    }
    snake_x[0] = head_x;
    snake_y[0] = head_y;

    if (head_x == food_x && head_y == food_y) {
        if (snake_len < MAX_SNAKE - 1) {
            snake_x[snake_len] = snake_x[snake_len - 1];
            snake_y[snake_len] = snake_y[snake_len - 1];
            snake_len++;
        }
        score++;
        place_food();
    }
}

/* Deterministic auto-player used by GUI_PROOF so screenshots show a live game. */
static void auto_play(void) {
    int dx;
    int dy;
    if (!alive)
        return;
    dx = food_x - snake_x[0];
    dy = food_y - snake_y[0];
    if (dx != 0 && dir_x == 0) {
        next_x = dx > 0 ? 1 : -1;
        next_y = 0;
    } else if (dy != 0 && dir_y == 0) {
        next_x = 0;
        next_y = dy > 0 ? 1 : -1;
    }
}

static void draw_game(cplus_gfx_window *g, int proof) {
    int i;
    char hud[64];
    cplus_gfx_clear(g, 12, 16, 26);

    cplus_gfx_rect(g, 0, 0, WIN_W, 46, 20, 28, 44);
    cplus_gfx_color(g, 120, 220, 255);
    cplus_gfx_text(g, 14, 14, "C+ SNAKE - gfx_sdl3 + audio.hp");
    gui_int_text(score, hud, (int)sizeof(hud));
    cplus_gfx_color(g, 110, 225, 150);
    cplus_gfx_text(g, WIN_W - 120, 14, "SCORE");
    cplus_gfx_text(g, WIN_W - 60, 14, hud);

    /* Playfield. */
    cplus_gfx_rect(g, GRID_X - 2, GRID_Y - 2, COLS * CELL + 4, ROWS * CELL + 4,
                   40, 52, 74);
    cplus_gfx_rect(g, GRID_X, GRID_Y, COLS * CELL, ROWS * CELL, 16, 22, 34);
    for (i = 1; i < COLS; i++)
        cplus_gfx_line(g, GRID_X + i * CELL, GRID_Y, GRID_X + i * CELL,
                       GRID_Y + ROWS * CELL, 24, 32, 48);
    for (i = 1; i < ROWS; i++)
        cplus_gfx_line(g, GRID_X, GRID_Y + i * CELL, GRID_X + COLS * CELL,
                       GRID_Y + i * CELL, 24, 32, 48);

    for (i = snake_len - 1; i >= 0; i--) {
        int px = GRID_X + snake_x[i] * CELL;
        int py = GRID_Y + snake_y[i] * CELL;
        if (i == 0)
            cplus_gfx_rect(g, px + 2, py + 2, CELL - 4, CELL - 4, 120, 235, 255);
        else
            cplus_gfx_rect(g, px + 3, py + 3, CELL - 6, CELL - 6, 60, 160,
                           210);
    }
    cplus_gfx_circle(g, GRID_X + food_x * CELL + CELL / 2,
                     GRID_Y + food_y * CELL + CELL / 2, CELL / 2 - 4, 250, 190,
                     70);

    if (!alive) {
        cplus_gfx_rect(g, WIN_W / 2 - 150, WIN_H / 2 - 40, 300, 80, 20, 24, 36);
        cplus_gfx_color(g, 250, 120, 120);
        cplus_gfx_text(g, WIN_W / 2 - 120, WIN_H / 2 - 22, "GAME OVER");
        cplus_gfx_color(g, 200, 210, 230);
        cplus_gfx_text(g, WIN_W / 2 - 120, WIN_H / 2 + 2, "Press R to restart");
    } else if (paused) {
        cplus_gfx_color(g, 230, 220, 120);
        cplus_gfx_text(g, WIN_W / 2 - 50, WIN_H / 2, "PAUSED");
    }

    cplus_gfx_color(g, 120, 130, 155);
    cplus_gfx_text(g, 14, WIN_H - 26,
                   proof ? "proof run: deterministic auto-play"
                         : "Arrows/WASD steer  P pause  R restart  Esc quit");
    cplus_gfx_present(g);
}

int main(void) {
    const int proof = gui_proof_mode();
    cplus_gfx_window g = {0};
    error err = error();
    audio_context actx = audio_context(proof ? 1 : 0, &err);
    audio_engine engine = audio_engine(actx.native(), &err);
    audio_sound eat_sound;
    audio_sound crash_sound;
    int previous_mask = 0;
    int frames = 0;
    int running = 1;

    gui_write_tone("/tmp/cplus_snake_eat.wav", 880u, 50u);
    gui_write_tone("/tmp/cplus_snake_crash.wav", 150u, 180u);
    eat_sound = engine.load("/tmp/cplus_snake_eat.wav", &err);
    crash_sound = engine.load("/tmp/cplus_snake_crash.wav", &err);

    reset_game();
    if (!cplus_gfx_open(&g, "C+ Snake - stdlib gfx_sdl3", WIN_W, WIN_H)) {
        print("SNAKE_GUI no-window");
        eat_sound.drop();
        crash_sound.drop();
        engine.drop();
        actx.drop();
        return 1;
    }

    while (running) {
        SDL_Event ev;
        int was_alive = alive;
        int score_before = score;
        while (poll_event(&ev)) {
            if (event_is_quit(&ev)) {
                running = 0;
                continue;
            }
            if (!event_is_key_down(&ev))
                continue;
            {
                SDL_Scancode key = event_scancode(&ev);
                if (key == SDL_SCANCODE_ESCAPE) {
                    running = 0;
                } else if (key == SDL_SCANCODE_P) {
                    paused = !paused;
                } else if (key == SDL_SCANCODE_R) {
                    reset_game();
                } else if (key == SDL_SCANCODE_UP || key == SDL_SCANCODE_W) {
                    if (dir_y == 0) {
                        next_x = 0;
                        next_y = -1;
                    }
                } else if (key == SDL_SCANCODE_DOWN || key == SDL_SCANCODE_S) {
                    if (dir_y == 0) {
                        next_x = 0;
                        next_y = 1;
                    }
                } else if (key == SDL_SCANCODE_LEFT || key == SDL_SCANCODE_A) {
                    if (dir_x == 0) {
                        next_x = -1;
                        next_y = 0;
                    }
                } else if (key == SDL_SCANCODE_RIGHT || key == SDL_SCANCODE_D) {
                    if (dir_x == 0) {
                        next_x = 1;
                        next_y = 0;
                    }
                }
            }
        }

        if (proof)
            auto_play();

        tick++;
        if (tick % 7 == 0)
            step_game();

        if (was_alive && !alive)
            crash_sound.play(&err);
        if (score > score_before)
            eat_sound.play(&err);

        draw_game(&g, proof);
        frames++;
        if (proof && frames >= 150) {
            cplus_gfx_screenshot(&g, "examples/apps/out/snake_gui.bmp");
            break;
        }
        SDL_Delay(16);
    }

    print("SNAKE_GUI frames=", frames, " score=", score, " alive=", alive,
          " audio=", engine.valid() ? 1 : 0);
    eat_sound.drop();
    crash_sound.drop();
    engine.drop();
    actx.drop();
    cplus_gfx_close(&g);
    return frames > 0 ? 0 : 1;
}
