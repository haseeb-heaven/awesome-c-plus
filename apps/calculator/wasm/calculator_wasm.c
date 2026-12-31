/*
 * calculator_wasm.c — WebAssembly wrapper for the Goose calculator port.
 *
 * Includes the lowered apps/calculator/src/main.cp (its main() renamed away)
 * and drives the same CalculatorApp state + UI every frame on the shim's
 * RGBA framebuffer. Mouse clicks reach the real buttons through cp_pointer(),
 * typed characters through cp_text(); cp_state() reports the display.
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

static CalculatorApp g_app;
static Cui g_cui;

static void cp_app_frame(double dt) {
    (void)dt;
    Cui_begin_frame(&g_cui);
    Cui_pump(&g_cui);
    Cui_sync_size(&g_cui);
    CalculatorApp_ui(&g_app, &g_cui);
    Cui_end_frame(&g_cui);
    g_cui.quit = 0;
}

static int cp_app_init(void) {
    g_app = CalculatorApp_ctor();
    g_app.demo = 0;
    Calculator_reset(&g_app.calc);
    g_cui = Cui_ctor();
    Cui_set_builtin_font(&g_cui, cp_ui_font_ttf, cp_ui_font_ttf_len);
    if (!Cui_open_mode(&g_cui, "C+ Calculator", 360, 480, 0, 0))
        return 0;
    g_cui.frames_limit = -1;
    g_cui.bench = 0;
    g_cui.on_command = calc_cmd;
    g_cui.cmd_ctx = &g_app;
    cp_app_frame(0.0);
    return cp_sdl_w() * cp_sdl_h();
}

static char g_state[512];

__attribute__((export_name("cp_state"))) const char *cp_wasm_state(void) {
    char disp[64];
    Calculator_display(&g_app.calc, disp, sizeof(disp));
    snprintf(g_state, sizeof(g_state), "display=%s;expr=%s;value=%.12g;error=%d",
             disp, __cplus_stl_string_data_stack_c_str(&g_app.calc.expr), g_app.calc.current, g_app.calc.has_error);
    return g_state;
}
