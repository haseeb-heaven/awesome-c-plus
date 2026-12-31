/* core.cp — shared-state facade for the pacman WebAssembly build. */
#include <cplus/vector.h>
#include "game.hp"

static PacGame g_game;
static Framebuffer g_fb;
static uint8_t g_rgba[PAC_W * PAC_H * 4];
static int g_ready = 0;

static void pac_core_flush(void) {
    for (int i = 0; i < PAC_W * PAC_H; i++) {
        uint32_t c = g_fb.pixels()[i];
        g_rgba[i * 4 + 0] = (uint8_t)((c >> 16) & 255);
        g_rgba[i * 4 + 1] = (uint8_t)((c >> 8) & 255);
        g_rgba[i * 4 + 2] = (uint8_t)(c & 255);
        g_rgba[i * 4 + 3] = 255;
    }
}

int pac_core_init(void) {
    if (g_ready)
        return PAC_W * PAC_H;
    if (!fb_init(&g_fb, PAC_W, PAC_H))
        return 0;
    g_game.reset();
    g_ready = 1;
    g_game.render(&g_fb);
    pac_core_flush();
    return PAC_W * PAC_H;
}

void pac_core_reset(void) {
    if (g_ready)
        g_game.reset();
}

void pac_core_frame(float dt, unsigned held, unsigned pressed) {
    if (!g_ready && !pac_core_init())
        return;
    g_game.step(dt, held, pressed);
    g_game.render(&g_fb);
    pac_core_flush();
}

const uint8_t *pac_core_fb(void) { return g_rgba; }
int pac_core_w(void) { return PAC_W; }
int pac_core_h(void) { return PAC_H; }
unsigned pac_core_hash(void) { return g_ready ? fb_hash(&g_fb) : 0u; }
int pac_core_sound(void) { return g_game.take_sound(); }
int pac_core_score(void) { return g_game.get_score(); }
int pac_core_state(void) { return g_game.get_state(); }
