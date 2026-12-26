/* core.cp — shared-state facade for the tic-tac-toe WebAssembly build.
 * Includes only the pure game core + software renderer (no SDL3); the wasm
 * wrapper (wasm/ttt_wasm.cp) exports the cp_* canvas API on top of it.
 */
#include "game.hp"

static TicTacToeGame g_game;
static Framebuffer g_fb;
static uint8_t g_rgba[TTT_W * TTT_H * 4];
static int g_ready = 0;
static int g_pending_sound = 0;

static void ttt_core_flush(void) {
    for (int i = 0; i < TTT_W * TTT_H; i++) {
        uint32_t c = g_fb.px[i];
        g_rgba[i * 4 + 0] = (uint8_t)((c >> 16) & 255);
        g_rgba[i * 4 + 1] = (uint8_t)((c >> 8) & 255);
        g_rgba[i * 4 + 2] = (uint8_t)(c & 255);
        g_rgba[i * 4 + 3] = 255;
    }
}

int ttt_core_init(void) {
    if (g_ready) return TTT_W * TTT_H;
    if (!fb_init(&g_fb, TTT_W, TTT_H)) return 0;
    g_game = TicTacToeGame();
    g_game.reset_match();
    g_pending_sound = 0;
    g_ready = 1;
    g_game.render(&g_fb);
    ttt_core_flush();
    return TTT_W * TTT_H;
}

void ttt_core_reset(void) {
    if (!g_ready) return;
    g_game.reset_match();
    g_pending_sound = 0;
}

void ttt_core_pointer(int x, int y, int down) {
    if (!g_ready && !ttt_core_init()) return;
    if (down) g_game.pointer_click(x, y);
    else g_game.pointer_move(x, y);
}

void ttt_core_frame(float dt, unsigned held, unsigned pressed) {
    (void)held;
    if (!g_ready && !ttt_core_init()) return;
    if (pressed & CPK_UP) g_game.key(TTT_K_UP);
    if (pressed & CPK_DOWN) g_game.key(TTT_K_DOWN);
    if (pressed & CPK_LEFT) g_game.key(TTT_K_LEFT);
    if (pressed & CPK_RIGHT) g_game.key(TTT_K_RIGHT);
    if (pressed & CPK_ENTER) g_game.key(TTT_K_ENTER);
    if (pressed & CPK_SPACE) g_game.key(TTT_K_ENTER);
    if (pressed & CPK_R) g_game.key(TTT_K_R);
    if (pressed & CPK_1) g_game.key(TTT_K_ONE);
    if (pressed & CPK_2) g_game.key(TTT_K_TWO);
    if (pressed & CPK_3) g_game.key(TTT_K_THREE);
    g_game.step(dt);
    int s = g_game.take_sound();
    if (s != 0) g_pending_sound = s;
    g_game.render(&g_fb);
    ttt_core_flush();
}

const uint8_t *ttt_core_fb(void) { return g_rgba; }
int ttt_core_w(void) { return TTT_W; }
int ttt_core_h(void) { return TTT_H; }
unsigned ttt_core_hash(void) { return g_ready ? fb_hash(&g_fb) : 0u; }
int ttt_core_sound(void) {
    int s = g_pending_sound;
    g_pending_sound = 0;
    return s;
}
int ttt_core_state(void) { return g_ready ? g_game.get_state() : 0; }
int ttt_core_wins(void) { return g_ready ? g_game.get_wins() : 0; }
int ttt_core_draws(void) { return g_ready ? g_game.get_draws() : 0; }
int ttt_core_losses(void) { return g_ready ? g_game.get_losses() : 0; }
int ttt_core_difficulty(void) { return g_ready ? g_game.get_difficulty() : 0; }
