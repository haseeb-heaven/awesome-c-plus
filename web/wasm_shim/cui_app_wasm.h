/*
 * cui_app_wasm.h — shared WebAssembly entry points for the Goose GUI apps
 * (calculator, pomodoro, e-journal, pixel-studio).
 *
 * Each app's lowered main.cp is compiled behind a small wrapper that defines
 * cp_app_init() and cp_app_frame(dt); this header exports the canvas API the
 * page harness (web/cui.js) drives:
 *
 *   cp_init()               open the app on the software framebuffer
 *   cp_frame(dt)            one UI frame (pump input, draw, present)
 *   cp_fb() / cp_w() / cp_h() / cp_hash()
 *   cp_pointer(x, y, state) state 0 = move, 1 = left down, 2 = left up,
 *                           3 = right down, 4 = right up
 *   cp_key(code, mods, down) key code (ASCII or SDLK_* specials), SDL_KMOD_* mods
 *   cp_text(utf8, len)      typed text for focused editors
 *   cp_sound()              pending chime/beep event (1 = play)
 *   shim_vfs_*              in-memory virtual file system from wasm_libc.c
 */
#ifndef CP_CUI_APP_WASM_H
#define CP_CUI_APP_WASM_H

#include <stdint.h>

static int cp_app_init(void);
static void cp_app_frame(double dt);

static int g_cp_app_ready = 0;

__attribute__((export_name("cp_init"))) int cp_wasm_init(void) {
    if (g_cp_app_ready) return cp_sdl_w() * cp_sdl_h();
    g_cp_app_ready = cp_app_init() > 0 ? 1 : 0;
    return cp_sdl_w() * cp_sdl_h();
}

__attribute__((export_name("cp_frame"))) void cp_wasm_frame(double dt) {
    if (!g_cp_app_ready) cp_wasm_init();
    if (!g_cp_app_ready) return;
    cp_app_frame(dt);
}

__attribute__((export_name("cp_fb"))) const unsigned char *cp_wasm_fb(void) { return cp_sdl_fb(); }
__attribute__((export_name("cp_w"))) int cp_wasm_w(void) { return cp_sdl_w(); }
__attribute__((export_name("cp_h"))) int cp_wasm_h(void) { return cp_sdl_h(); }

__attribute__((export_name("cp_hash"))) uint32_t cp_wasm_hash(void) {
    const unsigned char *p = cp_sdl_fb();
    int n = cp_sdl_w() * cp_sdl_h() * 4;
    uint32_t h = 2166136261u;
    for (int i = 0; i < n; i++) {
        h ^= (uint32_t)p[i];
        h *= 16777619u;
    }
    return h;
}

__attribute__((export_name("cp_pointer"))) void cp_wasm_pointer(int x, int y, int state) {
    cp_sdl_pointer(x, y, state);
}

__attribute__((export_name("cp_key"))) void cp_wasm_key(int code, int mods, int down) {
    cp_sdl_key(code, mods, down);
}

__attribute__((export_name("cp_text"))) void cp_wasm_text(const char *s, int len) {
    cp_sdl_text(s, len);
}

__attribute__((export_name("cp_sound"))) int cp_wasm_sound(void) {
    return cp_sdl_take_sound();
}

#endif
