/* core.cp — shared-state facade for the maze-3d WebAssembly build. */
#include "game.hp"

static Maze3DGame g_game;
static Framebuffer g_fb;
static uint8_t g_rgba[MAZE3D_W * MAZE3D_H * 4];
static int g_ready = 0;
static int g_pending_sound = 0;

static void maze3d_core_flush(void) {
    for (int i = 0; i < MAZE3D_W * MAZE3D_H; i++) {
        uint32_t c = g_fb.px[i];
        g_rgba[i * 4 + 0] = (uint8_t)((c >> 16) & 255);
        g_rgba[i * 4 + 1] = (uint8_t)((c >> 8) & 255);
        g_rgba[i * 4 + 2] = (uint8_t)(c & 255);
        g_rgba[i * 4 + 3] = 255;
    }
}

int maze3d_core_init(void) {
    if (g_ready)
        return MAZE3D_W * MAZE3D_H;
    if (!fb_init(&g_fb, MAZE3D_W, MAZE3D_H))
        return 0;
    g_game.reset();
    g_ready = 1;
    g_game.render(&g_fb);
    maze3d_core_flush();
    return MAZE3D_W * MAZE3D_H;
}

void maze3d_core_reset(void) {
    if (g_ready) {
        g_game.reset();
        g_pending_sound = 0;
    }
}

void maze3d_core_frame(float dt, unsigned held, unsigned pressed) {
    if (!g_ready && !maze3d_core_init())
        return;
    int sound = 0;
    g_game.step(dt, held, pressed, &sound);
    if (sound != 0)
        g_pending_sound = sound;
    g_game.render(&g_fb);
    maze3d_core_flush();
}

const uint8_t *maze3d_core_fb(void) { return g_rgba; }
int maze3d_core_w(void) { return MAZE3D_W; }
int maze3d_core_h(void) { return MAZE3D_H; }
unsigned maze3d_core_hash(void) { return g_ready ? fb_hash(&g_fb) : 0u; }
int maze3d_core_sound(void) {
    int s = g_pending_sound;
    g_pending_sound = 0;
    return s;
}
