/* core.cp — shared-state facade for the tic-tac-toe WebAssembly build.
 * Includes only the pure game core + software renderer (no SDL3); the wasm
 * wrapper (wasm/ttt_wasm.cp) exports the cp_* canvas API on top of it.
 */
#include <cplus/vector.h>
#include "game.hp"

class TicTacToeCore {
    TicTacToeGame game;
    Framebuffer fb;
    uint8_t rgba[TTT_W * TTT_H * 4];
    int ready;
    int pending_sound;

    void flush(void) {
        uint32_t *pix = this->fb.pixels();
        for (int i = 0; i < TTT_W * TTT_H; i++) {
            uint32_t c = pix[i];
            this->rgba[i * 4 + 0] = (uint8_t)((c >> 16) & 255);
            this->rgba[i * 4 + 1] = (uint8_t)((c >> 8) & 255);
            this->rgba[i * 4 + 2] = (uint8_t)(c & 255);
            this->rgba[i * 4 + 3] = 255;
        }
    }

public:
    TicTacToeCore(void) {
        this->ready = 0;
        this->pending_sound = 0;
    }

    int init(void) {
        if (this->ready) return TTT_W * TTT_H;
        if (!fb_init(&this->fb, TTT_W, TTT_H)) return 0;
        this->game.reset_match();
        this->pending_sound = 0;
        this->ready = 1;
        this->game.render(&this->fb);
        this->flush();
        return TTT_W * TTT_H;
    }

    void reset(void) {
        if (!this->ready) return;
        this->game.reset_match();
        this->pending_sound = 0;
    }

    void pointer(int x, int y, int down) {
        if (!this->ready && !this->init()) return;
        if (down) this->game.pointer_click(x, y);
        else this->game.pointer_move(x, y);
    }

    void frame(float dt, unsigned held, unsigned pressed) {
        (void)held;
        if (!this->ready && !this->init()) return;
        if (pressed & CPK_UP) this->game.key(TTT_K_UP);
        if (pressed & CPK_DOWN) this->game.key(TTT_K_DOWN);
        if (pressed & CPK_LEFT) this->game.key(TTT_K_LEFT);
        if (pressed & CPK_RIGHT) this->game.key(TTT_K_RIGHT);
        if (pressed & CPK_ENTER) this->game.key(TTT_K_ENTER);
        if (pressed & CPK_SPACE) this->game.key(TTT_K_ENTER);
        if (pressed & CPK_R) this->game.key(TTT_K_R);
        if (pressed & CPK_1) this->game.key(TTT_K_ONE);
        if (pressed & CPK_2) this->game.key(TTT_K_TWO);
        if (pressed & CPK_3) this->game.key(TTT_K_THREE);
        this->game.step(dt);
        int s = this->game.take_sound();
        if (s != 0) this->pending_sound = s;
        this->game.render(&this->fb);
        this->flush();
    }

    const uint8_t *fb_bytes(void) { return this->rgba; }
    int width(void) { return TTT_W; }
    int height(void) { return TTT_H; }
    unsigned hash(void) { return this->ready ? fb_hash(&this->fb) : 0u; }

    int sound(void) {
        int s = this->pending_sound;
        this->pending_sound = 0;
        return s;
    }
    int state(void) { return this->ready ? this->game.get_state() : 0; }
    int wins(void) { return this->ready ? this->game.get_wins() : 0; }
    int draws(void) { return this->ready ? this->game.get_draws() : 0; }
    int losses(void) { return this->ready ? this->game.get_losses() : 0; }
    int difficulty(void) { return this->ready ? this->game.get_difficulty() : 0; }
};

static TicTacToeCore g_core;

int ttt_core_init(void) { return g_core.init(); }
void ttt_core_reset(void) { g_core.reset(); }
void ttt_core_pointer(int x, int y, int down) { g_core.pointer(x, y, down); }
void ttt_core_frame(float dt, unsigned held, unsigned pressed) { g_core.frame(dt, held, pressed); }
const uint8_t *ttt_core_fb(void) { return g_core.fb_bytes(); }
int ttt_core_w(void) { return g_core.width(); }
int ttt_core_h(void) { return g_core.height(); }
unsigned ttt_core_hash(void) { return g_core.hash(); }
int ttt_core_sound(void) { return g_core.sound(); }
int ttt_core_state(void) { return g_core.state(); }
int ttt_core_wins(void) { return g_core.wins(); }
int ttt_core_draws(void) { return g_core.draws(); }
int ttt_core_losses(void) { return g_core.losses(); }
int ttt_core_difficulty(void) { return g_core.difficulty(); }
