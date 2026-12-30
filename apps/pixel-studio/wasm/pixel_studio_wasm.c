/*
 * pixel_studio_wasm.c — WebAssembly wrapper for the Goose pixel-studio port.
 *
 * Includes the lowered apps/pixel-studio/src/main.cp (main() renamed away) and
 * runs the same StudioState + ui_run() every frame on the shim's RGBA
 * framebuffer. Painting, tools, palette, undo/redo and export all run the
 * native code; exported PNG/PPM files land in the shim's virtual file system
 * where web/cui.js hands them to the browser as downloads.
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

static StudioApp g_app;
static Cui g_cui_store;
static Cui *g_cui = &g_cui_store;

static void cp_app_frame(double dt) {
    (void)dt;
    cui_begin_frame(g_cui);
    cui_pump(g_cui);
    cui_sync_size(g_cui);
    ui_run(&g_app, g_cui);
    if (g_app.pending_export) {
        g_app.pending_export = 0;
        do_export(&g_app);
    }
    cui_end_frame(g_cui);
    g_cui->quit = 0;
}

static int cp_app_init(void) {
    memset(&g_app, 0, sizeof(g_app));
    memset(g_cui, 0, sizeof(*g_cui));
    studio_init(&g_app.studio);
    cui_edit_init(&g_app.export_name, 0);
    cui_edit_set(&g_app.export_name, "goose_sprite");
    g_app.export_fmt = FMT_PNG_16X;
    g_app.export_to_desktop = 1;
    default_export_dir(g_app.desktop_dir, sizeof(g_app.desktop_dir));
    cui_set_builtin_font(cp_ui_font_ttf, cp_ui_font_ttf_len);
    if (!cui_open_mode(g_cui, "C+ Pixel Studio", 980, 640, 0, 0))
        return 0;
    g_cui->frames_limit = -1;
    g_cui->bench = 0;
    g_cui->on_command = studio_cmd;
    g_cui->cmd_ctx = &g_app;
    cp_app_frame(0.0);
    return cp_sdl_w() * cp_sdl_h();
}

static char g_state[512];

__attribute__((export_name("cp_state"))) const char *cp_wasm_state(void) {
    StudioState *st = &g_app.studio;
    int painted = 0;
    int n = st->grid_n * st->grid_n;
    for (int i = 0; i < n; i++) {
        if (st->pixels[i].a > 0)
            painted++;
    }
    snprintf(g_state, sizeof(g_state),
             "grid=%d;tool=%s;brush=%d;mirror=%d;grid_overlay=%d;r=%d;g=%d;b=%d;"
             "hist_pos=%d;hist_len=%d;painted=%d;dialog=%d;fmt=%s;status=%s",
             st->grid_n, tool_name(st->tool), st->brush_size, st->mirror_x,
             st->show_grid, st->col_r, st->col_g, st->col_b, st->hist_pos,
             st->hist_len, painted, g_app.show_export_dialog,
             fmt_name(g_app.export_fmt), st->status);
    return g_state;
}
