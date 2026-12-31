/*
 * pomodoro_wasm.c — WebAssembly wrapper for the Goose pomodoro port.
 *
 * Includes the lowered apps/pomodoro/src/main.cp (main() renamed away) and
 * runs the same PomodoroApp + Chime every frame on the shim's RGBA
 * framebuffer. The SDL3 audio stream becomes a pending cp_sound() event the
 * page plays through WebAudio; cp_state() reports mode/time/running.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "SDL3/SDL.h"
#include "cui_app_wasm.h"

#define main cp_native_main
#include CP_LOWERED_SOURCE
#undef main

extern unsigned char cp_ui_font_ttf[];
extern int cp_ui_font_ttf_len;

static PomodoroApp g_app;
static Cui g_cui;
static Chime g_chime;
static double g_prev_time;

static void cp_app_frame(double dt) {
    (void)dt;
    Cui_begin_frame(&g_cui);
    Cui_pump(&g_cui);
    Cui_sync_size(&g_cui);
    double now = g_cui.now;
    if (g_prev_time < 0.0)
        g_app.dt = 0.0;
    else
        g_app.dt = now - g_prev_time;
    g_prev_time = now;
    PomodoroApp_ui(&g_app, &g_cui, &g_chime);
    Cui_end_frame(&g_cui);
    g_cui.quit = 0;
}

static int cp_app_init(void) {
    g_app = PomodoroApp_ctor();
    PomodoroTimer_set_mode(&g_app.timer, MODE_FOCUS);
    g_prev_time = -1.0;
    g_cui = Cui_ctor();
    Cui_set_builtin_font(&g_cui, cp_ui_font_ttf, cp_ui_font_ttf_len);
    if (!Cui_open_mode(&g_cui, "C+ Pomodoro", 420, 520, 0, 0))
        return 0;
    g_cui.frames_limit = -1;
    g_cui.bench = 0;
    g_cui.on_command = pom_cmd;
    g_cui.cmd_ctx = &g_app;
    g_chime = Chime_ctor();
    Chime_open(&g_chime);
    cp_app_frame(0.0);
    return cp_sdl_w() * cp_sdl_h();
}

static char g_state[256];

__attribute__((export_name("cp_state"))) const char *cp_wasm_state(void) {
    char tbuf[32];
    if (g_app.timer.mode == MODE_STOPWATCH)
        PomodoroTimer_fmt_mmss(&g_app.timer, g_app.timer.elapsed, tbuf, sizeof(tbuf));
    else
        PomodoroTimer_fmt_mmss(&g_app.timer, g_app.timer.remaining, tbuf, sizeof(tbuf));
    snprintf(g_state, sizeof(g_state), "mode=%s;time=%s;running=%d;sessions=%d;remaining=%.3f",
             PomodoroTimer_mode_name(&g_app.timer, g_app.timer.mode), tbuf, g_app.timer.running,
             g_app.timer.sessions, g_app.timer.remaining);
    return g_state;
}
