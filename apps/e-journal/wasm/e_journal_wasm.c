/*
 * e_journal_wasm.c — WebAssembly wrapper for the Goose e-journal port.
 *
 * Includes the lowered apps/e-journal/src/main.cp (main() renamed away) and
 * drives the same JournalApp store + UI every frame on the shim's RGBA
 * framebuffer. The journal database (/<HOME>/.heaven_e_journal.json) lives in
 * the shim's in-memory virtual file system, so the page can preload a saved
 * JSON file and persist the one the app writes back.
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

static JournalApp g_app;
static Cui g_cui;

static void cp_app_frame(double dt) {
    (void)dt;
    Cui_begin_frame(&g_cui);
    Cui_pump(&g_cui);
    Cui_sync_size(&g_cui);
    JournalApp_ui(&g_app, &g_cui);
    Cui_end_frame(&g_cui);
    g_cui.quit = 0;
}

static int cp_app_init(void) {
    g_app = JournalApp_ctor();
    g_app.demo = 0;
    g_app.view = VIEW_JOURNAL;
    JournalApp_default_db_path(&g_app);
    {
        char err[128];
        int have = 0;
        const char *db = __cplus_stl_string_data_stack_c_str(&g_app.db_path);
        FILE *probe = fopen(db, "rb");
        if (probe != NULL) {
            fclose(probe);
            have = JournalStore_load_file(&g_app.store, db, err, sizeof(err));
        }
        if (!have)
            JournalStore_seed_demo(&g_app.store);
    }
    JournalApp_set_notice(&g_app, "Local journal ready.", 0);
    if (g_app.store.n > 0) {
        g_app.selected_id = g_app.store.entries[0].id;
        JournalApp_load_entry_into_editors(&g_app, g_app.selected_id);
    } else {
        g_app.selected_id = -1;
    }
    g_cui = Cui_ctor();
    Cui_set_builtin_font(&g_cui, cp_ui_font_ttf, cp_ui_font_ttf_len);
    if (!Cui_open_mode(&g_cui, "C+ E-Journal", 1020, 660, 0, 0))
        return 0;
    g_cui.frames_limit = -1;
    g_cui.bench = 0;
    g_cui.on_command = journal_cmd;
    g_cui.cmd_ctx = &g_app;
    cp_app_frame(0.0);
    return cp_sdl_w() * cp_sdl_h();
}

static char g_state[512];

__attribute__((export_name("cp_state"))) const char *cp_wasm_state(void) {
    Palette pal;
    Palette_load(&pal, g_app.store.theme);
    snprintf(g_state, sizeof(g_state),
             "entries=%d;visible=%d;selected=%ld;theme=%s;dirty=%d;view=%s;filter=%s;notice=%s",
             g_app.store.n, JournalApp_visible_count(&g_app), g_app.selected_id,
             pal.key, JournalApp_dirty(&g_app),
             g_app.view == VIEW_SETTINGS ? "settings" : "journal",
             __cplus_stl_string_data_stack_c_str(&g_app.filter_tag),
             __cplus_stl_string_data_stack_c_str(&g_app.notice));
    return g_state;
}

__attribute__((export_name("cp_db_path"))) const char *cp_wasm_db_path(void) {
    const char *p = __cplus_stl_string_data_stack_c_str(&g_app.db_path);
    if (p == NULL || p[0] == 0) {
        JournalApp_default_db_path(&g_app);
        p = __cplus_stl_string_data_stack_c_str(&g_app.db_path);
    }
    return p;
}
