/*
 * e_journal_wasm.c — WebAssembly wrapper for the Goose e-journal port.
 *
 * Includes the lowered apps/e-journal/src/main.cp (main() renamed away) and
 * drives the same JournalApp store + ui_run() every frame on the shim's RGBA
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
    cui_begin_frame(&g_cui);
    cui_pump(&g_cui);
    cui_sync_size(&g_cui);
    ui_run(&g_app, &g_cui);
    cui_end_frame(&g_cui);
    g_cui.quit = 0;
}

static int cp_app_init(void) {
    memset(&g_app, 0, sizeof(g_app));
    g_app.store = (Store *)calloc(1, sizeof(Store));
    if (g_app.store == NULL)
        return 0;
    g_app.demo = 0;
    g_app.view = VIEW_JOURNAL;
    default_db_path(g_app.db_path, sizeof(g_app.db_path));
    cui_edit_init(&g_app.title_edit, 0);
    cui_edit_init(&g_app.tags_edit, 0);
    cui_edit_init(&g_app.body_edit, 1);
    cui_edit_init(&g_app.search_edit, 0);
    {
        char err[128];
        int have = 0;
        FILE *probe = fopen(g_app.db_path, "rb");
        if (probe != NULL) {
            fclose(probe);
            have = load_store_file(g_app.db_path, g_app.store, err, sizeof(err));
        }
        if (!have)
            seed_demo_store(g_app.store);
    }
    copy_bounded(g_app.notice, "Local journal ready.", sizeof(g_app.notice));
    g_app.notice_err = 0;
    if (g_app.store->n > 0) {
        g_app.selected_id = g_app.store->entries[0].id;
        load_entry_into_editors(&g_app, g_app.selected_id);
    } else {
        g_app.selected_id = -1;
    }
    cui_set_builtin_font(cp_ui_font_ttf, cp_ui_font_ttf_len);
    if (!cui_open_mode(&g_cui, "C+ E-Journal", 1020, 660, 0, 0))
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
    snprintf(g_state, sizeof(g_state),
             "entries=%d;visible=%d;selected=%ld;theme=%s;dirty=%d;view=%s;filter=%s;notice=%s",
             g_app.store->n, journal_visible_count(&g_app), g_app.selected_id,
             theme_key(g_app.store->theme), journal_dirty(&g_app),
             g_app.view == VIEW_SETTINGS ? "settings" : "journal",
             g_app.filter_tag, g_app.notice);
    return g_state;
}

__attribute__((export_name("cp_db_path"))) const char *cp_wasm_db_path(void) {
    if (g_app.db_path[0] == 0)
        default_db_path(g_app.db_path, sizeof(g_app.db_path));
    return g_app.db_path;
}
