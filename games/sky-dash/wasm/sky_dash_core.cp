/* sky_dash_core.cp — shared-state facade for the sky-dash WebAssembly build.
 * Includes the same src/game.hp core as the SDL3 window (no SDL3).  The
 * runner scrolls by itself; the key bitmask maps Space/W/Up to jump
 * (double-jump), Down/S to slide, P to pause, R to restart.
 * Sound ids: 1 jump, 2 coin, 3 shield, 4 wipeout.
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


static DashGame g_game;
static Framebuffer g_fb;
static uint8_t g_rgba[SD_W * SD_H * 4];
static int g_ready = 0;
static int g_pending_sound = 0;
static uint64_t g_seed = 20260909u;
static int g_last_over = 0;

static void sd_core_flush(void) {
    for (int i = 0; i < SD_W * SD_H; i++) {
        uint32_t c = g_fb.pixels()[i];
        g_rgba[i * 4 + 0] = (uint8_t)((c >> 16) & 255);
        g_rgba[i * 4 + 1] = (uint8_t)((c >> 8) & 255);
        g_rgba[i * 4 + 2] = (uint8_t)(c & 255);
        g_rgba[i * 4 + 3] = 255;
    }
}

int sd_core_init(void) {
    if (g_ready)
        return SD_W * SD_H;
    if (!fb_init(&g_fb, SD_W, SD_H))
        return 0;
    g_game = DashGame();
    g_game.reset(g_seed, 0);
    g_last_over = 0;
    g_ready = 1;
    g_game.render(&g_fb);
    g_game.draw_hud(&g_fb);
    sd_core_flush();
    return SD_W * SD_H;
}

void sd_core_reset(void) {
    if (g_ready) {
        g_game.reset(g_seed, g_game.best);
        g_last_over = 0;
        g_pending_sound = 0;
    }
}

void sd_core_frame(float dt, unsigned held, unsigned pressed) {
    if (!g_ready && !sd_core_init())
        return;
    if (dt < 0.0f) dt = 0.0f;
    if (dt > 0.04f) dt = 0.04f;

    if (pressed & (WK_SPACE | WK_UP | WK_W)) {
        if (g_game.game_over) g_game.reset(g_seed, g_game.best);
        else g_game.trigger_jump();
    }
    if (pressed & (WK_DOWN | WK_S)) g_game.trigger_slide();
    if ((pressed & WK_P) && !g_game.game_over) g_game.paused = !g_game.paused;
    if (pressed & WK_R) g_game.reset(g_seed, g_game.best);

    g_game.step(dt, 0);

    if (g_game.sfx_jump) g_pending_sound = 1;
    else if (g_game.sfx_coin) g_pending_sound = 2;
    else if (g_game.sfx_shield) g_pending_sound = 3;
    if (g_game.game_over && !g_last_over) g_pending_sound = 4;
    g_last_over = g_game.game_over;

    g_game.render(&g_fb);
    g_game.draw_hud(&g_fb);
    sd_core_flush();
}

const uint8_t *sd_core_fb(void) { return g_rgba; }
int sd_core_w(void) { return SD_W; }
int sd_core_h(void) { return SD_H; }
unsigned sd_core_hash(void) { return g_ready ? fb_hash(&g_fb) : 0u; }
int sd_core_sound(void) {
    int s = g_pending_sound;
    g_pending_sound = 0;
    return s;
}
int sd_core_score(void) { return g_ready ? g_game.score : 0; }
