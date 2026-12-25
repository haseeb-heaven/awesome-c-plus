/* Modern C+ app driving a real Nuklear GUI through the C+ stdlib binding
 * (stdlib/gfx_nuklear.hp) over the vendored third_party/nuklear backend. */
#include "cplus/cplus.h"
#include "vendor/gfx_nuklear.hp"
#include <stdlib.h>
#include <string.h>

class NuklearApp {
    void *backend;
    int clicks;
    float value;
    int check;
    char name[64];
    int frames;

    NuklearApp(void) {
        this->backend = (void *)0;
        this->clicks = 0;
        this->value = 42.0f;
        this->check = 1;
        strcpy(this->name, "Haseeb");
        this->frames = 0;
    }

    int init(void) { this->backend = ng_init(); return this->backend != (void *)0; }
    void draw(int proof, const char *shot) {
        if (proof) { this->value = 42.0f + (float)this->frames * 5.0f; this->clicks = this->frames; }
        ng_ui(this->backend, this->frames, &this->clicks, &this->value, &this->check, this->name, 64);
        ng_render(this->backend, shot);
        this->frames++;
    }
    void drop(void) { ng_drop(this->backend); }
};

int main(void) {
    const int proof = getenv("GUI_PROOF") != (char *)0;
    NuklearApp app = NuklearApp();
    if (!app.init()) return 1;
    int running = 1;
    while (running) {
        int quit = 0;
        ng_poll(app.backend, &quit);
        if (quit) running = 0;
        if (proof && app.frames >= 4) break;
        const char *shot = (proof && app.frames == 3) ? "out/nuklear_gui.bmp" : (char *)0;
        app.draw(proof, shot);
    }
    print("NUKLEAR_GUI frames=", app.frames, " events=", ng_events_seen(app.backend),
          " clicks=", app.clicks);
    int rc = 0;
    if (app.frames < 4) rc = 1;
    app.drop();
    return rc;
}
