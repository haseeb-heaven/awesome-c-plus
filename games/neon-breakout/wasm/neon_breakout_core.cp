/* neon_breakout_core.cp — shared-state facade for the neon-breakout
 * WebAssembly build.  Includes the same src/game.hp core as the SDL3 window
 * (no SDL3), maps the browser key bitmask onto the game's paddle/pause
 * controls and renders into the RGBA framebuffer the canvas harness blits.
 * Sound ids: 1 brick hit, 2 paddle bounce, 3 wall bounce, 4 game over,
 * 5 level clear.
 */
#include "../src/types.hp"
#include "stdlib/ctl/vector.hp"
#include "../src/game.hp"

/* Key bit masks mirroring web/wasm_shim/game_keys.h (the wrapper passes the
 * browser key bitmask through; these defines keep the core self-contained). */
#define WK_UP (1u << 0)
#define WK_DOWN (1u << 1)
#define WK_LEFT (1u << 2)
#define WK_RIGHT (1u << 3)
#define WK_W (1u << 4)
#define WK_A (1u << 5)
#define WK_S (1u << 6)
#define WK_D (1u << 7)
#define WK_SPACE (1u << 8)
#define WK_R (1u << 12)
#define WK_1 (1u << 15)
#define WK_2 (1u << 16)
#define WK_3 (1u << 17)
#define WK_4 (1u << 18)
#define WK_P (1u << 21)
#define WK_N (1u << 28)


static BreakoutGame g_game;
static Framebuffer g_fb;
static uint8_t g_rgba[NB_W * NB_H * 4];
static int g_ready = 0;
static int g_pending_sound = 0;
static uint64_t g_seed = 20260777u;
static int g_last_level = 1;
static int g_last_over = 0;

static void nb_core_flush(void) {
    for (int i = 0; i < NB_W * NB_H; i++) {
        uint32_t c = g_fb.pixels()[i];
        g_rgba[i * 4 + 0] = (uint8_t)((c >> 16) & 255);
        g_rgba[i * 4 + 1] = (uint8_t)((c >> 8) & 255);
        g_rgba[i * 4 + 2] = (uint8_t)(c & 255);
        g_rgba[i * 4 + 3] = 255;
    }
}

int nb_core_init(void) {
    if (g_ready)
        return NB_W * NB_H;
    if (!fb_init(&g_fb, NB_W, NB_H))
        return 0;
    g_game = BreakoutGame();
    g_game.reset(g_seed);
    g_last_level = g_game.level;
    g_last_over = 0;
    g_ready = 1;
    g_game.render(&g_fb);
    g_game.draw_hud(&g_fb);
    nb_core_flush();
    return NB_W * NB_H;
}

void nb_core_reset(void) {
    if (g_ready) {
        g_game.reset(g_seed);
        g_last_level = g_game.level;
        g_last_over = 0;
        g_pending_sound = 0;
    }
}

void nb_core_frame(float dt, unsigned held, unsigned pressed) {
    if (!g_ready && !nb_core_init())
        return;
    if (dt < 0.0f) dt = 0.0f;
    if (dt > 0.04f) dt = 0.04f;

    if (pressed & WK_R) {
        g_game.reset(g_seed);
        g_last_level = g_game.level;
        g_last_over = 0;
    }
    if (pressed & WK_SPACE) {
        if (g_game.game_over) {
            g_game.reset(g_seed);
            g_game.launched = 1;
            g_last_level = g_game.level;
            g_last_over = 0;
        } else if (!g_game.launched) {
            g_game.launched = 1;
        } else {
            g_game.paused = !g_game.paused;
        }
    }

    float move_dir = 0.0f;
    if (held & (WK_LEFT | WK_A)) move_dir -= 1.0f;
    if (held & (WK_RIGHT | WK_D)) move_dir += 1.0f;

    g_game.step(dt, move_dir, 0);

    if (g_game.game_over && !g_last_over) g_pending_sound = 4;
    else if (g_game.level != g_last_level) g_pending_sound = 5;
    else if (g_game.hit_brick) g_pending_sound = 1;
    else if (g_game.hit_paddle) g_pending_sound = 2;
    else if (g_game.hit_wall) g_pending_sound = 3;
    g_last_level = g_game.level;
    g_last_over = g_game.game_over;

    g_game.render(&g_fb);
    g_game.draw_hud(&g_fb);
    nb_core_flush();
}

const uint8_t *nb_core_fb(void) { return g_rgba; }
int nb_core_w(void) { return NB_W; }
int nb_core_h(void) { return NB_H; }
unsigned nb_core_hash(void) { return g_ready ? fb_hash(&g_fb) : 0u; }
int nb_core_sound(void) {
    int s = g_pending_sound;
    g_pending_sound = 0;
    return s;
}
int nb_core_score(void) { return g_ready ? g_game.score : 0; }
