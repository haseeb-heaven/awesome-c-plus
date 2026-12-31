/* core.cp — shared-state facade for the maze-3d WebAssembly build. */
#include <cplus/vector.h>
#include "game.hp"

class Maze3DCore {
    Maze3DGame game;
    Framebuffer fb;
    uint8_t rgba[MAZE3D_W * MAZE3D_H * 4];
    int ready;
    int pending_sound;

    void flush(void) {
        uint32_t *pix = this->fb.pixels();
        for (int i = 0; i < MAZE3D_W * MAZE3D_H; i++) {
            uint32_t c = pix[i];
            this->rgba[i * 4 + 0] = (uint8_t)((c >> 16) & 255);
            this->rgba[i * 4 + 1] = (uint8_t)((c >> 8) & 255);
            this->rgba[i * 4 + 2] = (uint8_t)(c & 255);
            this->rgba[i * 4 + 3] = 255;
        }
    }

public:
    Maze3DCore(void) {
        this->ready = 0;
        this->pending_sound = 0;
    }

    int init(void) {
        if (this->ready)
            return MAZE3D_W * MAZE3D_H;
        if (!fb_init(&this->fb, MAZE3D_W, MAZE3D_H))
            return 0;
        this->game.reset();
        this->ready = 1;
        this->game.render(&this->fb);
        this->flush();
        return MAZE3D_W * MAZE3D_H;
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
    int width(void) { return MAZE3D_W; }
    int height(void) { return MAZE3D_H; }
    unsigned hash(void) { return this->ready ? fb_hash(&this->fb) : 0u; }

    int sound(void) {
        int s = this->pending_sound;
        this->pending_sound = 0;
        return s;
    }
};

static Maze3DCore g_core;

int maze3d_core_init(void) { return g_core.init(); }
void maze3d_core_reset(void) { g_core.reset(); }
void maze3d_core_frame(float dt, unsigned held, unsigned pressed) { g_core.frame(dt, held, pressed); }
const uint8_t *maze3d_core_fb(void) { return g_core.fb_bytes(); }
int maze3d_core_w(void) { return g_core.width(); }
int maze3d_core_h(void) { return g_core.height(); }
unsigned maze3d_core_hash(void) { return g_core.hash(); }
int maze3d_core_sound(void) { return g_core.sound(); }
