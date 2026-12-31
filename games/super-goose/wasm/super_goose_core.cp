/* super_goose_core.cp — shared-state facade for the super-goose WebAssembly
 * build.  Includes the same src/game.hp core as the SDL3 window (no SDL3 and
 * no save file: progress lives in the module for the session).  Arrows/WASD
 * move, Space/W/Up jumps, P pauses, R retries the world, 1-4 picks a world.
 * Sound ids: 1 jump, 2 coin, 3 stomp, 4 feather power, 5 level clear,
 * 6 checkpoint.
 */
#include <cplus/cplus.h>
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


static PlatformGame g_game;
static Framebuffer g_fb;
static uint8_t g_rgba[SG_W * SG_H * 4];
static int g_ready = 0;
static int g_pending_sound = 0;
static uint64_t g_seed = 20260226u;
static uint64_t g_seed_cursor = 20260226u;
static int g_last_over = 0;

static void sg_core_flush(void) {
    for (int i = 0; i < SG_W * SG_H; i++) {
        uint32_t c = g_fb.pixels()[i];
        g_rgba[i * 4 + 0] = (uint8_t)((c >> 16) & 255);
        g_rgba[i * 4 + 1] = (uint8_t)((c >> 8) & 255);
        g_rgba[i * 4 + 2] = (uint8_t)(c & 255);
        g_rgba[i * 4 + 3] = 255;
    }
}

int sg_core_init(void) {
    if (g_ready)
        return SG_W * SG_H;
    if (!fb_init(&g_fb, SG_W, SG_H))
        return 0;
    g_game = PlatformGame();
    g_game.reset(g_seed);
    g_last_over = 0;
    g_ready = 1;
    g_game.render(&g_fb);
    g_game.draw_hud(&g_fb);
    sg_core_flush();
    return SG_W * SG_H;
}

void sg_core_reset(void) {
    if (g_ready) {
        g_game.reset(g_seed);
        g_last_over = 0;
        g_pending_sound = 0;
    }
}

void sg_core_frame(float dt, unsigned held, unsigned pressed) {
    if (!g_ready && !sg_core_init())
        return;
    if (dt < 0.0f) dt = 0.0f;
    if (dt > 0.04f) dt = 0.04f;

    int jump_p = 0;
    if ((pressed & WK_P) && !g_game.game_over && !g_game.won_level) g_game.paused = !g_game.paused;
    if (pressed & WK_N) {
        g_seed_cursor += 7919u;
        g_game.reset(g_seed_cursor);
        g_last_over = 0;
    }
    if (pressed & WK_R) {
        if (g_game.won_game) {
            int max_u = g_game.unlocked_world;
            g_game.reset(g_seed);
            g_game.unlocked_world = max_u;
        } else {
            g_game.retry_current_world();
        }
    }
    if (pressed & WK_1) {
        g_game.load_level_at(1, 0);
        g_game.lives = 3;
        g_game.game_over = 0;
        g_game.paused = 0;
    } else if (pressed & WK_2) {
        g_game.load_level_at(2, 0);
        g_game.lives = 3;
        g_game.game_over = 0;
        g_game.paused = 0;
    } else if (pressed & WK_3) {
        g_game.load_level_at(3, 0);
        g_game.lives = 3;
        g_game.game_over = 0;
        g_game.paused = 0;
    } else if (pressed & WK_4) {
        g_game.load_level_at(4, 0);
        g_game.lives = 3;
        g_game.game_over = 0;
        g_game.paused = 0;
    }
    if (pressed & (WK_SPACE | WK_UP | WK_W)) jump_p = 1;

    float move_x = 0.0f;
    if (held & (WK_LEFT | WK_A)) move_x -= 1.0f;
    if (held & (WK_RIGHT | WK_D)) move_x += 1.0f;
    int jump_h = (held & (WK_SPACE | WK_W | WK_UP)) ? 1 : 0;

    if (g_game.won_game && jump_p) {
        int max_u = g_game.unlocked_world;
        g_game.reset(g_seed);
        g_game.unlocked_world = max_u;
        jump_p = 0;
        jump_h = 0;
    } else if (g_game.game_over && jump_p) {
        g_game.retry_current_world();
        jump_p = 0;
        jump_h = 0;
    }

    g_game.step(dt, move_x, jump_p, jump_h, 0);

    if (g_game.sfx_jump) g_pending_sound = 1;
    else if (g_game.sfx_coin) g_pending_sound = 2;
    else if (g_game.sfx_stomp) g_pending_sound = 3;
    else if (g_game.sfx_power) g_pending_sound = 4;
    else if (g_game.sfx_clear) g_pending_sound = 5;
    else if (g_game.sfx_checkpoint) g_pending_sound = 6;
    if (g_game.game_over && !g_last_over) g_pending_sound = 7;
    g_last_over = g_game.game_over;

    g_game.render(&g_fb);
    g_game.draw_hud(&g_fb);
    sg_core_flush();
}

const uint8_t *sg_core_fb(void) { return g_rgba; }
int sg_core_w(void) { return SG_W; }
int sg_core_h(void) { return SG_H; }
unsigned sg_core_hash(void) { return g_ready ? fb_hash(&g_fb) : 0u; }
int sg_core_sound(void) {
    int s = g_pending_sound;
    g_pending_sound = 0;
    return s;
}
int sg_core_score(void) { return g_ready ? g_game.score : 0; }
int sg_core_world(void) { return g_ready ? g_game.world_num : 0; }
