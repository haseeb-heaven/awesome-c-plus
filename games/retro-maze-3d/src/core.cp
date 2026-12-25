/* core.cp — shared-state facade for the retro-maze-3d WebAssembly build. */
#include "game.hp"

static RetroMazeGame g_game;
static Framebuffer g_fb;
static uint8_t g_rgba[RETRO_W * RETRO_H * 4];
static int g_ready = 0;
static int g_pending_sound = 0;

static void retro_core_flush(void) {
    for (int i = 0; i < RETRO_W * RETRO_H; i++) {
        uint32_t c = g_fb.px[i];
        g_rgba[i * 4 + 0] = (uint8_t)((c >> 16) & 255);
        g_rgba[i * 4 + 1] = (uint8_t)((c >> 8) & 255);
        g_rgba[i * 4 + 2] = (uint8_t)(c & 255);
        g_rgba[i * 4 + 3] = 255;
    }
}

int retro_core_init(void) {
    if (g_ready)
        return RETRO_W * RETRO_H;
    if (!fb_init(&g_fb, RETRO_W, RETRO_H))
        return 0;
    g_game.reset();
    g_ready = 1;
    g_game.render(&g_fb);
    retro_core_flush();
    return RETRO_W * RETRO_H;
}

void retro_core_reset(void) {
    if (g_ready) {
        g_game.reset();
        g_pending_sound = 0;
    }
}

void retro_core_frame(float dt, unsigned held, unsigned pressed) {
    if (!g_ready && !retro_core_init())
        return;
    int sound = 0;
    g_game.step(dt, held, pressed, &sound);
    if (sound != 0)
        g_pending_sound = sound;
    g_game.render(&g_fb);
    retro_core_flush();
}

const uint8_t *retro_core_fb(void) { return g_rgba; }
int retro_core_w(void) { return RETRO_W; }
int retro_core_h(void) { return RETRO_H; }
unsigned retro_core_hash(void) { return g_ready ? fb_hash(&g_fb) : 0u; }
int retro_core_sound(void) {
    int s = g_pending_sound;
    g_pending_sound = 0;
    return s;
}
