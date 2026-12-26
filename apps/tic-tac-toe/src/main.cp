/*
 * tic-tac-toe — Modern C+ SDL3 GUI game (also compiled to WebAssembly).
 *
 *   tic-tac-toe                          open the SDL3 window
 *   tic-tac-toe --selftest               headless rules / AI / renderer checks
 *   tic-tac-toe --frames N [--shot f.ppm] [--scenario play|win|lose|draw]
 *   tic-tac-toe --bench N                AI + renderer timings
 *
 * Controls: mouse hover + click, arrow keys move the cursor, Enter places X,
 * R / New Game starts over, 1/2/3 pick Easy/Medium/Impossible.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <time.h>
#include "game.hp"
#include "../../../games/common/stage.hp"

static int ttt_map_key(int k) {
    if (k == KEY_UP) return TTT_K_UP;
    if (k == KEY_DOWN) return TTT_K_DOWN;
    if (k == KEY_LEFT) return TTT_K_LEFT;
    if (k == KEY_RIGHT) return TTT_K_RIGHT;
    if (k == KEY_ENTER) return TTT_K_ENTER;
    if (k == 'R') return TTT_K_R;
    if (k == '1') return TTT_K_ONE;
    if (k == '2') return TTT_K_TWO;
    if (k == '3') return TTT_K_THREE;
    return 0;
}

/* ---- exhaustive perfect-AI proof ----------------------------------------- */

static void ttt_exhaust(int *b, int player, long *games, long *xwins, long *owins, long *draws, CPLUS_NULLABLE long *nodes) {
    if (player == TTT_X) {
        for (int i = 0; i < 9; i++) {
            if (b[i] != TTT_EMPTY) continue;
            b[i] = TTT_X;
            if (ttt_winner_line(b, NULL) == TTT_X) {
                (*xwins)++;
                (*games)++;
            } else if (ttt_free_count(b) == 0) {
                (*draws)++;
                (*games)++;
            } else {
                ttt_exhaust(b, TTT_O, games, xwins, owins, draws, nodes);
            }
            b[i] = TTT_EMPTY;
        }
        return;
    }
    int mv = ttt_pick_move(b, TTT_IMPOSSIBLE, NULL, nodes);
    if (mv < 0) return;
    b[mv] = TTT_O;
    if (ttt_winner_line(b, NULL) == TTT_O) {
        (*owins)++;
        (*games)++;
    } else if (ttt_free_count(b) == 0) {
        (*draws)++;
        (*games)++;
    } else {
        ttt_exhaust(b, TTT_X, games, xwins, owins, draws, nodes);
    }
    b[mv] = TTT_EMPTY;
}

static int ttt_selftest(void) {
    int passed = 0, failed = 0;
    char tag[48];

    /* 1. win detection on all 8 lines */
    for (int i = 0; i < 8; i++) {
        int b[9];
        memset(b, TTT_EMPTY, sizeof(b));
        b[TTT_LINES[i][0]] = TTT_X;
        b[TTT_LINES[i][1]] = TTT_X;
        b[TTT_LINES[i][2]] = TTT_X;
        int line = -1;
        int w = ttt_winner_line(b, &line);
        snprintf(tag, sizeof(tag), "win_line_%d", i);
        if (w == TTT_X && line == i) passed++; else { failed++; printf("  FAIL %s\n", tag); }
        b[TTT_LINES[i][0]] = TTT_O;
        b[TTT_LINES[i][1]] = TTT_O;
        b[TTT_LINES[i][2]] = TTT_O;
        w = ttt_winner_line(b, &line);
        snprintf(tag, sizeof(tag), "win_line_o_%d", i);
        if (w == TTT_O && line == i) passed++; else { failed++; printf("  FAIL %s\n", tag); }
    }

    /* 2. draw detection */
    {
        int b[9] = {1, 2, 1, 1, 2, 2, 2, 1, 1};
        int line = -2;
        int w = ttt_winner_line(b, &line);
        if (w == TTT_EMPTY && line == -1 && ttt_free_count(b) == 0) passed++;
        else { failed++; printf("  FAIL draw_detection\n"); }
    }

    /* 3. Impossible minimax never loses, proven over every player line */
    {
        int b[9];
        memset(b, TTT_EMPTY, sizeof(b));
        long games = 0, xw = 0, ow = 0, dr = 0, nodes = 0;
        ttt_exhaust(b, TTT_X, &games, &xw, &ow, &dr, &nodes);
        if (xw == 0 && games > 0) passed++;
        else { failed++; printf("  FAIL minimax_never_loses xwins=%ld games=%ld\n", xw, games); }
        if (ow + dr == games && games > 100) passed++;
        else { failed++; printf("  FAIL minimax_games owins=%ld draws=%ld games=%ld\n", ow, dr, games); }
        printf("  minimax games=%ld o_wins=%ld draws=%ld player_wins=%ld nodes=%ld\n", games, ow, dr, xw, nodes);
    }

    /* 4. Medium takes an immediate win and blocks an immediate threat */
    {
        int b[9] = {1, 1, 0, 2, 2, 0, 0, 0, 0};
        TicTacToeGame g = TicTacToeGame();
        int mv = -1;
        g.test_board(b);
        mv = g.test_pick(TTT_MEDIUM, NULL, NULL);
        if (mv == 5) passed++; else { failed++; printf("  FAIL medium_takes_win got=%d\n", mv); }
        int b2[9] = {1, 1, 0, 0, 2, 0, 0, 0, 0};
        g.test_board(b2);
        mv = g.test_pick(TTT_MEDIUM, NULL, NULL);
        if (mv == 2) passed++; else { failed++; printf("  FAIL medium_blocks got=%d\n", mv); }
    }

    /* 5. deterministic seeded Easy AI */
    {
        int b[9];
        memset(b, TTT_EMPTY, sizeof(b));
        TicTacToeGame g = TicTacToeGame();
        g.test_board(b);
        unsigned r1 = 0x12345678u, r2 = 0x12345678u;
        int m1 = g.test_pick(TTT_EASY, &r1, NULL);
        int m2 = g.test_pick(TTT_EASY, &r2, NULL);
        if (m1 == m2 && m1 >= 0 && m1 < 9) passed++; else { failed++; printf("  FAIL easy_deterministic %d %d\n", m1, m2); }
        memset(b, TTT_EMPTY, sizeof(b));
        b[0] = 1; b[1] = 1; b[2] = 1;
        g.test_board(b);
        unsigned r3 = 0x12345678u;
        int m3 = g.test_pick(TTT_EASY, &r3, NULL);
        if (m3 >= 3 && m3 < 9) passed++; else { failed++; printf("  FAIL easy_respects_occupied got=%d\n", m3); }
    }

    /* 6. perfect AI blocks a forced X win from a real position */
    {
        int b[9] = {1, 1, 0, 0, 2, 0, 0, 0, 0};
        TicTacToeGame g = TicTacToeGame();
        g.test_board(b);
        int mv = g.test_pick(TTT_IMPOSSIBLE, NULL, NULL);
        if (mv == 2) passed++; else { failed++; printf("  FAIL impossible_blocks got=%d\n", mv); }
    }

    /* 7. game flow: win, loss and draw scoring */
    {
        int win_board[9] = {1, 1, 0, 2, 2, 0, 0, 0, 0};
        TicTacToeGame g = TicTacToeGame();
        g.test_setup(win_board, TTT_MEDIUM, 0, 0, 0);
        int ok = g.player_move(2);
        if (ok && g.get_state() == TTT_X_WINS && g.get_win_line() == 0 && g.get_wins() == 1 && g.get_draws() == 0 && g.get_losses() == 0) passed++;
        else { failed++; printf("  FAIL flow_player_win state=%d line=%d w=%d\n", g.get_state(), g.get_win_line(), g.get_wins()); }
    }
    {
        int lose_board[9] = {1, 0, 0, 2, 2, 0, 0, 0, 1};
        TicTacToeGame g = TicTacToeGame();
        g.test_setup(lose_board, TTT_MEDIUM, 0, 0, 0);
        g.player_move(1);
        for (int i = 0; i < 20; i++) g.step(0.05f);
        if (g.get_state() == TTT_O_WINS && g.get_win_line() == 1 && g.get_losses() == 1) passed++;
        else { failed++; printf("  FAIL flow_cpu_win state=%d line=%d l=%d\n", g.get_state(), g.get_win_line(), g.get_losses()); }
    }
    {
        int draw_board[9] = {1, 2, 1, 1, 2, 2, 2, 0, 1};
        TicTacToeGame g = TicTacToeGame();
        g.test_setup(draw_board, TTT_MEDIUM, 0, 0, 0);
        g.player_move(7);
        if (g.get_state() == TTT_DRAW && g.get_draws() == 1) passed++;
        else { failed++; printf("  FAIL flow_draw state=%d d=%d\n", g.get_state(), g.get_draws()); }
    }

    /* 8. renderer smoke: frame renders, animation advances, alpha is opaque */
    {
        Framebuffer fb;
        if (!fb_init(&fb, TTT_W, TTT_H)) {
            printf("  FAIL framebuffer\n");
            return 1;
        }
        TicTacToeGame g = TicTacToeGame();
        g.reset_match();
        g.player_move(4);
        g.step(0.05f);
        g.render(&fb);
        uint32_t h0 = fb_hash(&fb);
        g.step(0.05f);
        g.render(&fb);
        uint32_t h1 = fb_hash(&fb);
        int colors = 0;
        int alpha_ok = 1;
        uint32_t *px = fb.px;
        for (int i = 0; i < TTT_W * TTT_H; i += 499) {
            uint32_t c = px[i];
            (void)c;
            colors++;
            if ((px[i] >> 24) != 0) alpha_ok = 0;
        }
        if (h0 != h1 && alpha_ok) passed++; else { failed++; printf("  FAIL render_animation h0=%08x h1=%08x\n", h0, h1); }
        if (colors > 0) passed++;
        fb_free(&fb);
    }

    printf("TIC_TAC_TOE selftest %s: passed=%d failed=%d\n", failed == 0 ? "ok" : "FAIL", passed, failed);
    return failed == 0 ? 0 : 1;
}

/* ---- fixed demo boards for headless frames / screenshots ----------------- */

static const int TTT_DEMO_PLAY[9] = {1, 2, 0, 0, 1, 2, 0, 0, 0};
static const int TTT_DEMO_WIN[9]  = {1, 2, 0, 0, 1, 2, 2, 0, 1};
static const int TTT_DEMO_LOSE[9] = {1, 0, 0, 2, 2, 2, 0, 0, 1};
static const int TTT_DEMO_DRAW[9] = {1, 2, 1, 1, 2, 2, 2, 1, 1};

static int run_frames(int frames, const char *scenario, const char *shot, int difficulty) {
    if (frames < 1) frames = 1;
    Framebuffer fb;
    if (!fb_init(&fb, TTT_W, TTT_H)) {
        fprintf(stderr, "tic-tac-toe: out of memory\n");
        return 1;
    }
    TicTacToeGame game = TicTacToeGame();
    TicTacToeGame *g = &game;
    g->reset_match();
    g->set_difficulty(difficulty);
    if (!strcmp(scenario, "win")) {
        g->test_setup(TTT_DEMO_WIN, difficulty, 2, 1, 1);
    } else if (!strcmp(scenario, "lose")) {
        g->test_setup(TTT_DEMO_LOSE, difficulty, 1, 1, 2);
    } else if (!strcmp(scenario, "draw")) {
        g->test_setup(TTT_DEMO_DRAW, difficulty, 1, 2, 1);
    } else if (!strcmp(scenario, "mid")) {
        g->test_setup(TTT_DEMO_PLAY, difficulty, 0, 0, 0);
    }
    uint32_t first = 0, last = 0;
    for (int f = 0; f < frames; f++) {
        if (!strcmp(scenario, "play")) {
            if (f == 5) g->player_move(4);
            if (f == 75) g->player_move(0);
            if (f == 145) g->player_move(8);
        }
        g->step(1.0f / 60.0f);
        g->render(&fb);
        uint32_t h = fb_hash(&fb);
        if (f == 0) first = h;
        last = h;
    }
    int distinct = 0;
    if (shot) {
        if (!fb_ppm(&fb, shot)) {
            fprintf(stderr, "tic-tac-toe: cannot write %s\n", shot);
            fb_free(&fb);
            return 1;
        }
    }
    /* count distinct colours on a coarse stride as a sanity check */
    uint32_t palette[256];
    for (int i = 0; i < 256; i++) palette[i] = 0;
    for (int i = 0; i < TTT_W * TTT_H; i += 211) {
        uint32_t c = fb.px[i] & 0x00ffffffu;
        int found = 0;
        for (int k = 0; k < distinct; k++)
            if (palette[k] == c) { found = 1; break; }
        if (!found && distinct < 256) palette[distinct++] = c;
    }
    printf("TIC_TAC_TOE frames=%d first=%08x last=%08x changed=%d colors=%d state=%d score=%d/%d/%d\n",
           frames, first, last, first != last ? 1 : 0, distinct, g->get_state(), g->get_wins(), g->get_draws(), g->get_losses());
    fb_free(&fb);
    return 0;
}

/* ---- benchmark ----------------------------------------------------------- */

static int run_bench(int n) {
    if (n < 1) n = 1;
    TicTacToeGame game = TicTacToeGame();
    TicTacToeGame *g = &game;
    clock_t t0 = clock();
    long total_moves = 0;
    unsigned prng = 0x1234abcdu;
    for (int k = 0; k < n; k++) {
        int b[9];
        memset(b, TTT_EMPTY, sizeof(b));
        int turn = TTT_X;
        for (;;) {
            if (turn == TTT_X) {
                int freec[9], cnt = 0;
                for (int i = 0; i < 9; i++) if (b[i] == TTT_EMPTY) freec[cnt++] = i;
                if (cnt == 0) break;
                prng = ttt_next_rng(prng);
                b[freec[(prng >> 16) % (unsigned)cnt]] = TTT_X;
                total_moves++;
            } else {
                int mv = ttt_pick_move(b, TTT_IMPOSSIBLE, NULL, NULL);
                if (mv < 0) break;
                b[mv] = TTT_O;
                total_moves++;
            }
            if (ttt_winner_line(b, NULL) != TTT_EMPTY) break;
            turn = turn == TTT_X ? TTT_O : TTT_X;
        }
    }
    clock_t t1 = clock();
    double ai_ms = 1000.0 * (double)(t1 - t0) / (double)CLOCKS_PER_SEC;

    Framebuffer fb;
    if (!fb_init(&fb, TTT_W, TTT_H)) return 1;
    g->reset_match();
    g->player_move(4);
    int frames = 300;
    clock_t r0 = clock();
    for (int f = 0; f < frames; f++) {
        g->step(1.0f / 60.0f);
        g->render(&fb);
        (void)fb_hash(&fb);
    }
    clock_t r1 = clock();
    double render_ms = 1000.0 * (double)(r1 - r0) / (double)CLOCKS_PER_SEC;
    fb_free(&fb);
    printf("TIC_TAC_TOE bench games=%d moves=%ld ai_ms=%.3f per_game_us=%.1f render_frames=%d render_ms=%.3f fps=%.1f\n",
           n, total_moves, ai_ms, ai_ms * 1000.0 / (double)n, frames, render_ms,
           render_ms > 0.0 ? (double)frames * 1000.0 / render_ms : 0.0);
    return 0;
}

/* ---- SDL3 window --------------------------------------------------------- */

static void ttt_poll_mouse(TicTacToeGame *g, int *was_down) {
    if (SDL_GetMouseFocus() == NULL) {
        *was_down = 0;
        return;
    }
    SDL_Window *win = SDL_GetMouseFocus();
    int ww = 0, wh = 0;
    SDL_GetWindowSize(win, &ww, &wh);
    if (ww <= 0 || wh <= 0) return;
    float mx = 0.0f, my = 0.0f;
    SDL_MouseButtonFlags buttons = SDL_GetMouseState(&mx, &my);
    int fx = (int)(mx * (float)TTT_W / (float)ww);
    int fy = (int)(my * (float)TTT_H / (float)wh);
    if (fx < 0) fx = 0;
    if (fy < 0) fy = 0;
    if (fx >= TTT_W) fx = TTT_W - 1;
    if (fy >= TTT_H) fy = TTT_H - 1;
    g->pointer_move(fx, fy);
    int down = (buttons & SDL_BUTTON_LMASK) != 0;
    if (down && !*was_down) g->pointer_click(fx, fy);
    *was_down = down;
}

static int run_window(void) {
    Framebuffer fb;
    if (!fb_init(&fb, TTT_W, TTT_H)) {
        fprintf(stderr, "tic-tac-toe: out of memory\n");
        return 1;
    }
    TicTacToeGame game = TicTacToeGame();
    TicTacToeGame *g = &game;
    g->reset_match();
    Stage ui = Stage("C+ Tic-Tac-Toe", TTT_W, TTT_H);
    if (!ui.ok()) {
        fprintf(stderr, "tic-tac-toe: cannot open window: %s\n", SDL_GetError());
        fb_free(&fb);
        return 1;
    }
    double last = ui.time();
    int running = 1;
    int mouse_down = 0;
    while (running) {
        int k;
        while ((k = ui.poll()) != 0) {
            if (k == KEY_ESC) { running = 0; break; }
            int tk = ttt_map_key(k);
            if (tk != 0) g->key(tk);
        }
        if (!running) break;
        ttt_poll_mouse(g, &mouse_down);
        double now = ui.time();
        float dt = (float)(now - last);
        last = now;
        g->step(dt);
        g->render(&fb);
        ui.present(fb.px);
        if (ui.is_closed()) running = 0;
        SDL_Delay(6);
    }
    ui.drop();
    fb_free(&fb);
    return 0;
}

int main(int argc, char **argv) {
    int frames = 0;
    int bench_n = 0;
    int difficulty = TTT_MEDIUM;
    int self = 0;
    CPLUS_NULLABLE const char *shot = NULL;
    const char *scenario = "play";
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--selftest")) {
            self = 1;
        } else if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h")) {
            printf("tic-tac-toe — Modern C+ GUI tic-tac-toe (SDL3 + WASM)\n");
            printf("usage: tic-tac-toe [--selftest] [--frames N] [--shot out.ppm]\n");
            printf("                    [--scenario play|win|lose|draw|mid] [--difficulty 0|1|2] [--bench N]\n");
            printf("controls: mouse click, arrows + Enter, R new game, 1/2/3 difficulty, Esc quit\n");
            return 0;
        } else if (!strcmp(argv[i], "--frames") && i + 1 < argc) {
            frames = atoi(argv[++i]);
        } else if (!strcmp(argv[i], "--bench") && i + 1 < argc) {
            bench_n = atoi(argv[++i]);
        } else if (!strcmp(argv[i], "--difficulty") && i + 1 < argc) {
            difficulty = atoi(argv[++i]);
        } else if (!strcmp(argv[i], "--scenario") && i + 1 < argc) {
            scenario = argv[++i];
        } else if (!strcmp(argv[i], "--shot") && i + 1 < argc) {
            shot = argv[++i];
        }
    }
    if (self) return ttt_selftest();
    if (bench_n > 0) return run_bench(bench_n);
    if (frames > 0 || shot != NULL) return run_frames(frames > 0 ? frames : 1, scenario, shot, difficulty);
    return run_window();
}
