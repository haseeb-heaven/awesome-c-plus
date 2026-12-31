/* core.cp — shared-state facade for the snake WebAssembly build.
 * The lowered C defines one game, one framebuffer and RGBA conversion in
 * the wasm linear memory; wasm/snake_wasm.cp exports the cp_* API.
 */
#include <cplus/vector.h>
#include "game.hp"

class SnakeCore {
    SnakeGame game;
    Framebuffer fb;
    uint8_t rgba[SNAKE_W * SNAKE_H * 4];
    int ready;
    int pending_sound;

    void flush(void) {
        uint32_t *pix = this->fb.pixels();
        for (int i = 0; i < SNAKE_W * SNAKE_H; i++) {
            uint32_t c = pix[i];
            this->rgba[i * 4 + 0] = (uint8_t)((c >> 16) & 255);
            this->rgba[i * 4 + 1] = (uint8_t)((c >> 8) & 255);
            this->rgba[i * 4 + 2] = (uint8_t)(c & 255);
            this->rgba[i * 4 + 3] = 255;
        }
    }

public:
    SnakeCore(void) {
        this->ready = 0;
        this->pending_sound = 0;
    }

    int init(void) {
        if (this->ready)
            return SNAKE_W * SNAKE_H;
        if (!fb_init(&this->fb, SNAKE_W, SNAKE_H))
            return 0;
        this->game.reset();
        this->ready = 1;
        this->game.render(&this->fb);
        this->flush();
        return SNAKE_W * SNAKE_H;
    }

    void reset(void) {
        if (this->ready) {
            this->game.reset();
            this->pending_sound = 0;
        }
    }

    void frame(float dt, unsigned held, unsigned pressed) {
        if (!this->ready && !this->init())
            return;
        int sound = 0;
        this->game.step(dt, held, pressed, &sound);
        if (sound != 0)
            this->pending_sound = sound;
        this->game.render(&this->fb);
        this->flush();
    }

    const uint8_t *fb_bytes(void) { return this->rgba; }
    int width(void) { return SNAKE_W; }
    int height(void) { return SNAKE_H; }
    unsigned hash(void) { return this->ready ? fb_hash(&this->fb) : 0u; }

    int sound(void) {
        int s = this->pending_sound;
        this->pending_sound = 0;
        return s;
    }
};

static SnakeCore g_core;

int snake_core_init(void) { return g_core.init(); }
void snake_core_reset(void) { g_core.reset(); }
void snake_core_frame(float dt, unsigned held, unsigned pressed) { g_core.frame(dt, held, pressed); }
const uint8_t *snake_core_fb(void) { return g_core.fb_bytes(); }
int snake_core_w(void) { return g_core.width(); }
int snake_core_h(void) { return g_core.height(); }
unsigned snake_core_hash(void) { return g_core.hash(); }
int snake_core_sound(void) { return g_core.sound(); }
