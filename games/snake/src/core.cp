/* core.cp — shared-state facade for the snake WebAssembly build.
 * The lowered C defines one game, one framebuffer and RGBA conversion in
 * the wasm linear memory; wasm/snake_wasm.cp exports the cp_* API.
 */
#include "game.hp"

static SnakeGame g_snake;
static Framebuffer g_fb;
static uint8_t g_rgba[SNAKE_W * SNAKE_H * 4];
static int g_ready = 0;
static int g_pending_sound = 0;

static void snake_core_flush(void) {
    for (int i = 0; i < SNAKE_W * SNAKE_H; i++) {
        uint32_t c = g_fb.px[i];
        g_rgba[i * 4 + 0] = (uint8_t)((c >> 16) & 255);
        g_rgba[i * 4 + 1] = (uint8_t)((c >> 8) & 255);
        g_rgba[i * 4 + 2] = (uint8_t)(c & 255);
        g_rgba[i * 4 + 3] = 255;
    }
}

int snake_core_init(void) {
    if (g_ready)
        return SNAKE_W * SNAKE_H;
    if (!fb_init(&g_fb, SNAKE_W, SNAKE_H))
        return 0;
    g_snake.reset();
    g_ready = 1;
    g_snake.render(&g_fb);
    snake_core_flush();
    return SNAKE_W * SNAKE_H;
}

void snake_core_reset(void) {
    if (g_ready) {
        g_snake.reset();
        g_pending_sound = 0;
    }
}

void snake_core_frame(float dt, unsigned held, unsigned pressed) {
    if (!g_ready && !snake_core_init())
        return;
    int sound = 0;
    g_snake.step(dt, held, pressed, &sound);
    if (sound != 0)
        g_pending_sound = sound;
    g_snake.render(&g_fb);
    snake_core_flush();
}

const uint8_t *snake_core_fb(void) { return g_rgba; }
int snake_core_w(void) { return SNAKE_W; }
int snake_core_h(void) { return SNAKE_H; }
unsigned snake_core_hash(void) { return g_ready ? fb_hash(&g_fb) : 0u; }
int snake_core_sound(void) {
    int s = g_pending_sound;
    g_pending_sound = 0;
    return s;
}
