/* core.cp — shared-state facade for the retro-maze-3d WebAssembly build. */
#include <cplus/vector.h>
#include "game.hp"

class RetroMazeCore {
    RetroMazeGame game;
    Framebuffer fb;
    uint8_t rgba[RETRO_W * RETRO_H * 4];
    int ready;
    int pending_sound;

    void flush(void) {
        uint32_t *pix = this->fb.pixels();
        for (int i = 0; i < RETRO_W * RETRO_H; i++) {
            uint32_t c = pix[i];
            this->rgba[i * 4 + 0] = (uint8_t)((c >> 16) & 255);
            this->rgba[i * 4 + 1] = (uint8_t)((c >> 8) & 255);
            this->rgba[i * 4 + 2] = (uint8_t)(c & 255);
            this->rgba[i * 4 + 3] = 255;
        }
    }

public:
    RetroMazeCore(void) {
        this->ready = 0;
        this->pending_sound = 0;
    }

    int init(void) {
        if (this->ready)
            return RETRO_W * RETRO_H;
        if (!fb_init(&this->fb, RETRO_W, RETRO_H))
            return 0;
        this->game.reset();
        this->ready = 1;
        this->game.render(&this->fb);
        this->flush();
        return RETRO_W * RETRO_H;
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
    int width(void) { return RETRO_W; }
    int height(void) { return RETRO_H; }
    unsigned hash(void) { return this->ready ? fb_hash(&this->fb) : 0u; }

    int sound(void) {
        int s = this->pending_sound;
        this->pending_sound = 0;
        return s;
    }
};

static RetroMazeCore g_core;

int retro_core_init(void) { return g_core.init(); }
void retro_core_reset(void) { g_core.reset(); }
void retro_core_frame(float dt, unsigned held, unsigned pressed) { g_core.frame(dt, held, pressed); }
const uint8_t *retro_core_fb(void) { return g_core.fb_bytes(); }
int retro_core_w(void) { return g_core.width(); }
int retro_core_h(void) { return g_core.height(); }
unsigned retro_core_hash(void) { return g_core.hash(); }
int retro_core_sound(void) { return g_core.sound(); }
