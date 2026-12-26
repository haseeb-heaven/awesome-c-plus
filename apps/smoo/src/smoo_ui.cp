/*
 * smoo_ui.cp — SDL3 window, tabs, workspace sidebar, find/replace bar,
 * command palette and the highlighted editor view for smoo.
 * Included by smoo_core.cp (single translation unit).
 */
#include <SDL3/SDL.h>
#include "stdlib/gfx_sdl3.hp"
#include "smoo_font.h"

#if !defined(__APPLE__)
/* Non-macOS builds link no CoreText shim: report no atlas and let the
 * renderer fall back to SDL's built-in debug font. There are no native
 * panels either, so the UI falls back to its in-app path prompt. */
int smoo_font_build(int px, int bold, SmooFontMetrics *m, unsigned char *rgba, int cap) {
    (void)bold;
    (void)rgba;
    (void)cap;
    if (m == NULL) return 0;
    memset(m, 0, sizeof *m);
    m->px = px;
    m->line_h = px + 4;
    m->ascent = px;
    m->cell_w = (px * 3) / 5 + 2;
    return 0;
}
int smoo_native_supported(void) { return 0; }
int smoo_native_pick_file(char *out, int cap, int dir_only, const char *start_dir) {
    (void)out; (void)cap; (void)dir_only; (void)start_dir;
    return 0;
}
int smoo_native_pick_save(char *out, int cap, const char *suggested_path, const char *start_dir) {
    (void)out; (void)cap; (void)suggested_path; (void)start_dir;
    return 0;
}
#endif

#define SMOO_MAX_TABS 16
#define SMOO_MAX_ROWS 240
#define SMOO_MAX_TREE 400
#define SMOO_MAX_EXPANDED 96
#define SMOO_LINE_CAP 16384
#define SMOO_ROW_CAP 512
#define SMOO_PALETTE_MAX 64
#define SMOO_THEME_COUNT 3

typedef struct {
    SmooDoc *CPLUS_NULLABLE doc;
    char path[SMOO_PATH_MAX];
    int is_new;
    int read_only;
    uint32_t saved_version;
    uint32_t cursor;
    uint32_t anchor;
    uint32_t top_line;
    uint32_t top_sub;
    int hscroll;
    int lang;
    int typing;
    double last_type;
    CPLUS_NULLABLE int *hl_state;
    int hl_n;
} SmooTab;

typedef struct {
    uint32_t line;
    uint32_t ls;
    uint32_t off0;
    uint32_t off1;
    int cols;
    uint32_t tlen;
    char text[SMOO_ROW_CAP];
} VisRow;

typedef struct {
    char name[128];
    char path[SMOO_PATH_MAX];
    int is_dir;
    int depth;
    int expanded;
    int is_recent;
} TreeRow;

enum {
    DLG_NONE = 0,
    DLG_OPEN,
    DLG_SAVEAS,
    DLG_FOLDER,
    DLG_GOLINE,
    DLG_CONFIRM,
    DLG_PREFS
};

enum {
    CMD_NONE = 0,
    CMD_NEW,
    CMD_OPEN,
    CMD_OPEN_PATH,
    CMD_OPEN_FOLDER,
    CMD_SAVE,
    CMD_SAVE_AS,
    CMD_SAVE_AS_PATH,
    CMD_CLOSE_TAB,
    CMD_NEXT_TAB,
    CMD_PREV_TAB,
    CMD_MOVE_TAB_LEFT,
    CMD_MOVE_TAB_RIGHT,
    CMD_TOGGLE_SIDEBAR,
    CMD_TOGGLE_WRAP,
    CMD_FIND,
    CMD_REPLACE,
    CMD_FIND_NEXT,
    CMD_FIND_PREV,
    CMD_TOGGLE_REGEX,
    CMD_ZOOM_IN,
    CMD_ZOOM_OUT,
    CMD_ZOOM_RESET,
    CMD_GOTO_LINE,
    CMD_PALETTE,
    CMD_PREFERENCES,
    CMD_QUIT,
    CMD_UNDO,
    CMD_REDO,
    CMD_SELECT_ALL,
    CMD_COPY,
    CMD_CUT,
    CMD_PASTE,
    CMD_DUPLICATE_LINE,
    CMD_MOVE_LINE_UP,
    CMD_MOVE_LINE_DOWN,
    CMD_TOGGLE_COMMENT,
    CMD_INDENT,
    CMD_OUTDENT,
    CMD_DELETE_LINE,
    CMD_TRIM_WS,
    CMD_CYCLE_THEME,
    CMD_CLEAR_RECENT
};

typedef struct {
    const char *label;
    const char *keys;
    int cmd;
} PalEntry;

static const PalEntry SMOO_PALETTE[] = {
    { "New File", "Cmd+N", CMD_NEW },
    { "Open File...", "Cmd+O", CMD_OPEN },
    { "Open File Path...", "", CMD_OPEN_PATH },
    { "Open Folder...", "Cmd+Shift+O", CMD_OPEN_FOLDER },
    { "Save", "Cmd+S", CMD_SAVE },
    { "Save As...", "Cmd+Shift+S", CMD_SAVE_AS },
    { "Save As Path...", "", CMD_SAVE_AS_PATH },
    { "Close Tab", "Cmd+W", CMD_CLOSE_TAB },
    { "Next Tab", "Cmd+Shift+]", CMD_NEXT_TAB },
    { "Previous Tab", "Cmd+Shift+[", CMD_PREV_TAB },
    { "Move Tab Left", "Cmd+Shift+Alt+[", CMD_MOVE_TAB_LEFT },
    { "Move Tab Right", "Cmd+Shift+Alt+]", CMD_MOVE_TAB_RIGHT },
    { "Toggle Sidebar", "Cmd+B", CMD_TOGGLE_SIDEBAR },
    { "Toggle Word Wrap", "Alt+Z", CMD_TOGGLE_WRAP },
    { "Find", "Cmd+F", CMD_FIND },
    { "Find and Replace", "Cmd+H", CMD_REPLACE },
    { "Find Next", "Cmd+G", CMD_FIND_NEXT },
    { "Find Previous", "Cmd+Shift+G", CMD_FIND_PREV },
    { "Toggle Regex Search", "", CMD_TOGGLE_REGEX },
    { "Go to Line...", "Cmd+L", CMD_GOTO_LINE },
    { "Zoom In", "Cmd++", CMD_ZOOM_IN },
    { "Zoom Out", "Cmd+-", CMD_ZOOM_OUT },
    { "Reset Zoom", "Cmd+0", CMD_ZOOM_RESET },
    { "Preferences...", "Cmd+,", CMD_PREFERENCES },
    { "Cycle Theme", "", CMD_CYCLE_THEME },
    { "Select All", "Cmd+A", CMD_SELECT_ALL },
    { "Copy", "Cmd+C", CMD_COPY },
    { "Cut", "Cmd+X", CMD_CUT },
    { "Paste", "Cmd+V", CMD_PASTE },
    { "Undo", "Cmd+Z", CMD_UNDO },
    { "Redo", "Cmd+Shift+Z", CMD_REDO },
    { "Duplicate Line", "Cmd+Shift+D", CMD_DUPLICATE_LINE },
    { "Move Line Up", "Alt+Up", CMD_MOVE_LINE_UP },
    { "Move Line Down", "Alt+Down", CMD_MOVE_LINE_DOWN },
    { "Toggle Line Comment", "Cmd+/", CMD_TOGGLE_COMMENT },
    { "Indent Lines", "Cmd+]", CMD_INDENT },
    { "Outdent Lines", "Cmd+[", CMD_OUTDENT },
    { "Delete Line", "Cmd+Shift+K", CMD_DELETE_LINE },
    { "Trim Trailing Whitespace", "", CMD_TRIM_WS },
    { "Clear Recent Files", "", CMD_CLEAR_RECENT },
    { "Command Palette", "Cmd+Shift+P", CMD_PALETTE },
    { "Quit", "Cmd+Q", CMD_QUIT },
};
#define SMOO_PALETTE_N ((int)(sizeof(SMOO_PALETTE) / sizeof(SMOO_PALETTE[0])))

typedef struct {
    const char *name;
    int bg[3];
    int editor_bg[3];
    int panel[3];
    int panel_alt[3];
    int tabbar[3];
    int tab_active[3];
    int border[3];
    int gutter[3];
    int cur_line[3];
    int sel[3];
    int text[3];
    int muted[3];
    int dim[3];
    int accent[3];
    int input_bg[3];
    int button[3];
    int button_primary[3];
    int button_danger[3];
    int toast_bg[3];
    int toast_border[3];
    int toast_text[3];
    int sidebar_sel[3];
    int cursor[3];
    int syn[8][3];
} SmooTheme;

static const SmooTheme SMOO_THEMES[SMOO_THEME_COUNT] = {
    {
        "dark",
        { 30, 32, 40 }, { 30, 32, 40 }, { 24, 26, 33 }, { 36, 39, 50 }, { 22, 24, 30 }, { 33, 36, 45 },
        { 40, 44, 58 }, { 25, 27, 34 }, { 38, 41, 52 }, { 58, 82, 130 }, { 214, 220, 232 }, { 150, 158, 176 },
        { 110, 118, 138 }, { 97, 175, 239 }, { 22, 24, 30 }, { 46, 50, 66 }, { 52, 76, 116 }, { 120, 56, 56 },
        { 38, 66, 58 }, { 62, 132, 102 }, { 180, 232, 196 }, { 44, 55, 79 }, { 226, 232, 245 },
        {
            { 214, 220, 232 }, { 198, 120, 221 }, { 152, 195, 121 }, { 112, 122, 140 },
            { 209, 154, 102 }, { 97, 175, 239 }, { 229, 192, 123 }, { 240, 205, 130 }
        }
    },
    {
        "light",
        { 245, 246, 249 }, { 255, 255, 255 }, { 236, 238, 244 }, { 242, 244, 249 }, { 232, 234, 240 }, { 255, 255, 255 },
        { 210, 213, 222 }, { 244, 245, 248 }, { 236, 243, 255 }, { 196, 219, 255 }, { 28, 30, 38 }, { 90, 96, 112 },
        { 130, 136, 152 }, { 37, 99, 235 }, { 255, 255, 255 }, { 224, 227, 235 }, { 37, 99, 235 }, { 198, 54, 54 },
        { 220, 244, 230 }, { 88, 160, 120 }, { 24, 84, 48 }, { 214, 228, 255 }, { 28, 30, 38 },
        {
            { 28, 30, 38 }, { 150, 38, 162 }, { 30, 130, 60 }, { 130, 136, 150 },
            { 190, 105, 0 }, { 28, 100, 200 }, { 150, 105, 0 }, { 160, 110, 10 }
        }
    },
    {
        "contrast",
        { 0, 0, 0 }, { 0, 0, 0 }, { 10, 10, 12 }, { 16, 16, 20 }, { 8, 8, 10 }, { 20, 20, 26 },
        { 70, 70, 80 }, { 8, 8, 10 }, { 24, 30, 42 }, { 0, 70, 120 }, { 255, 255, 255 }, { 200, 204, 214 },
        { 150, 155, 165 }, { 0, 229, 255 }, { 0, 0, 0 }, { 40, 42, 52 }, { 0, 120, 160 }, { 200, 40, 40 },
        { 0, 60, 50 }, { 0, 210, 170 }, { 200, 255, 240 }, { 0, 60, 90 }, { 255, 255, 255 },
        {
            { 255, 255, 255 }, { 255, 140, 255 }, { 120, 255, 140 }, { 170, 180, 190 },
            { 255, 190, 90 }, { 120, 200, 255 }, { 255, 230, 100 }, { 255, 220, 120 }
        }
    }
};

static const SmooTheme *g_th = &SMOO_THEMES[0];
static char g_shot_out[SMOO_PATH_MAX];
static char g_shot_scene[32];
static char g_shot_files[8][SMOO_PATH_MAX];
static int g_shot_nfiles = 0;

void smoo_gui_set_screenshot(const char *out, const char *scene) {
    snprintf(g_shot_out, sizeof g_shot_out, "%s", out != NULL ? out : "");
    snprintf(g_shot_scene, sizeof g_shot_scene, "%s", scene != NULL && scene[0] != '\0' ? scene : "editor");
}

void smoo_gui_add_file(const char *path) {
    if (path == NULL || path[0] == '\0' || g_shot_nfiles >= 8) return;
    snprintf(g_shot_files[g_shot_nfiles], SMOO_PATH_MAX, "%s", path);
    g_shot_nfiles++;
}

typedef struct {
    SDL_Window *CPLUS_NULLABLE window;
    SDL_Renderer *CPLUS_NULLABLE renderer;
    int W;
    int H;
    int S;
    SmooFontMetrics fm;
    SmooFontMetrics fmb;
    SDL_Texture *CPLUS_NULLABLE atlas;
    SDL_Texture *CPLUS_NULLABLE atlas_b;
    int font_pt;
    int line_h;
    int cell_w;
    int theme;
    int tab_width;
    int restore_session;
    int find_regex;
    int find_len;
    int find_err;
    SmooTab tabs[SMOO_MAX_TABS];
    int ntab;
    int cur;
    char workspace[SMOO_PATH_MAX];
    int sidebar_on;
    int wrap_on;
    TreeRow tree[SMOO_MAX_TREE];
    int ntree;
    int tree_dirty;
    char expanded[SMOO_MAX_EXPANDED][SMOO_PATH_MAX];
    int nexpanded;
    char recent[12][SMOO_PATH_MAX];
    int nrecent;
    int find_open;
    int find_replace;
    int find_focus;
    int find_ic;
    char find_q[256];
    char find_r[256];
    int find_total;
    int find_index;
    int find_have;
    uint32_t find_pos;
    int pal_open;
    char pal_q[128];
    int pal_sel;
    int pal_off;
    int pal_count;
    int pal_cmd[SMOO_PALETTE_MAX];
    int dlg_kind;
    char dlg_input[SMOO_PATH_MAX];
    char dlg_title[256];
    char dlg_msg[512];
    int dlg_tab;
    int dlg_next;
    int pref_sel;
    int pref_bx, pref_by, pref_bw, pref_rh, pref_x0, pref_xw;
    int drag;
    int tab_drag;
    int tab_drag_x;
    int tab_drag_cur;
    int tab_drag_moved;
    int hover_row;
    int swallow_text;
    int quit_after_save;
    char shot_path[SMOO_PATH_MAX];
    int shot_active;
    char status_msg[256];
    double status_until;
    /* layout cache (device pixels) */
    int tabbar_h;
    int status_h;
    int sidebar_w;
    int findbar_h;
    int gutter_w;
    int ed_x;
    int ed_y;
    int ed_rows;
    int wrap_cols;
    /* find bar hit rectangles */
    int fb_case_x, fb_case_w;
    int fb_re_x, fb_re_w;
    int fb_prev_x, fb_next_x, fb_btn_w;
    int fb_rep_x, fb_rep_w, fb_all_x, fb_all_w;
    int fb_close_x;
    /* tab hit rectangles */
    int tab_x[SMOO_MAX_TABS];
    int tab_w[SMOO_MAX_TABS];
} SmooApp;

static SmooApp A;
static VisRow g_rows[SMOO_MAX_ROWS];
static int g_nrows = 0;
static char g_line[SMOO_LINE_CAP];
static int g_line_active = -1;
static uint8_t g_styles[SMOO_LINE_CAP];

/* -------------------------------------------------------------- helpers */

static void ui_set_theme(int theme) {
    theme = ((theme % SMOO_THEME_COUNT) + SMOO_THEME_COUNT) % SMOO_THEME_COUNT;
    A.theme = theme;
    g_th = &SMOO_THEMES[theme];
}

static void ui_collect_settings(SmooSettings *s) {
    memset(s, 0, sizeof *s);
    s->theme = A.theme;
    s->font_pt = A.font_pt;
    s->wrap = A.wrap_on;
    s->sidebar = A.sidebar_on;
    s->restore_session = A.restore_session;
    s->tab_width = A.tab_width;
    s->find_regex = A.find_regex;
    s->active_tab = A.cur < 0 ? 0 : A.cur;
    snprintf(s->workspace, sizeof s->workspace, "%s", A.workspace);
    for (int i = 0; i < A.ntab && s->nsession < SMOO_MAX_SESSION_FILES; i++) {
        if (A.tabs[i].path[0] != '\0') {
            snprintf(s->session[s->nsession], SMOO_PATH_MAX, "%s", A.tabs[i].path);
            s->nsession++;
        }
    }
}

static void ui_save_settings(void) {
    SmooSettings s;
    ui_collect_settings(&s);
    smoo_settings_save(&s);
}

static void ui_load_settings(SmooSettings *s) {
    smoo_settings_load(s);
    ui_set_theme(s->theme);
    A.font_pt = s->font_pt;
    A.wrap_on = s->wrap;
    A.sidebar_on = s->sidebar;
    A.restore_session = s->restore_session;
    A.tab_width = s->tab_width;
    A.find_regex = s->find_regex;
}

static int ui_file_ro(const char *path) {
    if (path == NULL || path[0] == '\0') return 0;
    struct stat st;
    if (stat(path, &st) != 0) return 0;
    return smoo_path_writable(path) ? 0 : 1;
}

/* -------------------------------------------------------------- helpers */

static double ui_now(void) {
    return (double)SDL_GetTicks() / 1000.0;
}

static void ui_toast(const char *msg) {
    snprintf(A.status_msg, sizeof A.status_msg, "%s", msg);
    A.status_until = ui_now() + 4.0;
}

static SmooTab *CPLUS_NULLABLE ui_tab(void) {
    if (A.ntab == 0 || A.cur < 0 || A.cur >= A.ntab) return NULL;
    return &A.tabs[A.cur];
}

static int ui_tab_dirty(const SmooTab *t) {
    return t->doc != NULL && t->doc->version != t->saved_version;
}

static const char *ui_tab_name(const SmooTab *t) {
    if (t->path[0] != '\0') return smoo_basename_ptr(t->path);
    return "untitled";
}

/* ----------------------------------------------------------------- font */

static void ui_font_free(void) {
    if (A.atlas != NULL) SDL_DestroyTexture(A.atlas);
    if (A.atlas_b != NULL) SDL_DestroyTexture(A.atlas_b);
    A.atlas = NULL;
    A.atlas_b = NULL;
}

static int ui_font_load(int pt) {
    int px = pt * A.S;
    int cap = 8 * 1024 * 1024;
    CPLUS_NULLABLE unsigned char *buf = (CPLUS_NULLABLE unsigned char *)malloc((size_t)cap);
    if (buf == NULL) return 0;
    int n = smoo_font_build(px, 0, &A.fm, buf, cap);
    if (n == 0) {
        /* no glyph atlas (non-macOS): keep the metrics, draw with SDL's font */
        ui_font_free();
        A.font_pt = pt;
        A.line_h = A.fm.line_h + 3 * A.S;
        A.cell_w = A.fm.cell_w;
        free(buf);
        return 1;
    }
    ui_font_free();
    A.atlas = SDL_CreateTexture(A.renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, A.fm.atlas_w, A.fm.atlas_h);
    if (A.atlas != NULL) {
        SDL_UpdateTexture(A.atlas, NULL, buf, A.fm.atlas_w * 4);
        SDL_SetTextureBlendMode(A.atlas, SDL_BLENDMODE_BLEND);
        SDL_SetTextureScaleMode(A.atlas, SDL_SCALEMODE_NEAREST);
    }
    int nb = smoo_font_build(px, 1, &A.fmb, buf, cap);
    if (nb > 0) {
        A.atlas_b = SDL_CreateTexture(A.renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, A.fmb.atlas_w, A.fmb.atlas_h);
        if (A.atlas_b != NULL) {
            SDL_UpdateTexture(A.atlas_b, NULL, buf, A.fmb.atlas_w * 4);
            SDL_SetTextureBlendMode(A.atlas_b, SDL_BLENDMODE_BLEND);
            SDL_SetTextureScaleMode(A.atlas_b, SDL_SCALEMODE_NEAREST);
        }
    }
    free(buf);
    A.font_pt = pt;
    A.line_h = A.fm.line_h + 3 * A.S;
    A.cell_w = A.fm.cell_w;
    return 1;
}

static void ui_font_zoom(int delta) {
    int pt = A.font_pt + delta;
    if (pt < 9) pt = 9;
    if (pt > 30) pt = 30;
    if (pt == A.font_pt) return;
    if (ui_font_load(pt)) {
        char msg[64];
        snprintf(msg, sizeof msg, "font size %d pt", A.font_pt);
        ui_toast(msg);
        ui_save_settings();
    }
}

/* ------------------------------------------------------------- drawing */

static void ui_rect(int x, int y, int w, int h, int r, int g, int b) {
    SDL_SetRenderDrawColor(A.renderer, (Uint8)r, (Uint8)g, (Uint8)b, 255);
    SDL_FRect fr;
    fr.x = (float)x;
    fr.y = (float)y;
    fr.w = (float)w;
    fr.h = (float)h;
    SDL_RenderFillRect(A.renderer, &fr);
}

static void ui_frame(int x, int y, int w, int h, int r, int g, int b) {
    ui_rect(x, y, w, 1, r, g, b);
    ui_rect(x, y + h - 1, w, 1, r, g, b);
    ui_rect(x, y, 1, h, r, g, b);
    ui_rect(x + w - 1, y, 1, h, r, g, b);
}

static int ui_text_font(SDL_Texture *tex, const SmooFontMetrics *fm, int x, int y, const char *s, int r, int g, int b) {
    if (s == NULL) return 0;
    int n = (int)strlen(s);
    if (n == 0) return 0;
    if (tex == NULL) {
        SDL_SetRenderDrawColor(A.renderer, (Uint8)r, (Uint8)g, (Uint8)b, 255);
        SDL_RenderDebugText(A.renderer, (float)x, (float)y, s);
        return n * fm->cell_w;
    }
    SDL_SetTextureColorMod(tex, (Uint8)r, (Uint8)g, (Uint8)b);
    int pen = x;
    for (int i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '\t') {
            pen += fm->cell_w * A.tab_width;
            continue;
        }
        if (c < 32 || c > 126) c = '?';
        int gi = (int)c - 32;
        if (fm->gw[gi] > 0) {
            SDL_FRect src;
            src.x = (float)fm->gx[gi];
            src.y = (float)fm->gy[gi];
            src.w = (float)fm->gw[gi];
            src.h = (float)fm->gh[gi];
            SDL_FRect dst;
            dst.x = (float)(pen + fm->gdx[gi]);
            dst.y = (float)(y + fm->gdy[gi]);
            dst.w = src.w;
            dst.h = src.h;
            SDL_RenderTexture(A.renderer, tex, &src, &dst);
        }
        pen += fm->cell_w;
    }
    return pen - x;
}

static int ui_text(int x, int y, const char *s, int r, int g, int b) {
    return ui_text_font(A.atlas, &A.fm, x, y, s, r, g, b);
}

static int ui_text_b(int x, int y, const char *s, int r, int g, int b) {
    return ui_text_font(A.atlas_b != NULL ? A.atlas_b : A.atlas, A.atlas_b != NULL ? &A.fmb : &A.fm, x, y, s, r, g, b);
}

static int ui_text_w(const char *s) {
    return (int)strlen(s) * A.cell_w;
}

/* draw a string clipped to [x0, x0+w) with a bg highlight */
static void ui_text_clip(int x, int y, const char *s, int max_chars, int bg_r, int bg_g, int bg_b, int r, int g, int b) {
    if (bg_r >= 0) ui_rect(x, y, max_chars * A.cell_w, A.line_h, bg_r, bg_g, bg_b);
    char tmp[SMOO_ROW_CAP + 1];
    size_t n = strlen(s);
    if ((int)n > max_chars) n = (size_t)max_chars;
    if (n > SMOO_ROW_CAP) n = SMOO_ROW_CAP;
    memcpy(tmp, s, n);
    tmp[n] = '\0';
    ui_text(x, y, tmp, r, g, b);
}

/* ---------------------------------------------------------- highlight cache */

static void ui_hl_reset(SmooTab *t) {
    if (t->hl_state != NULL) free((void *)t->hl_state);
    t->hl_state = NULL;
    t->hl_n = 0;
}

static void ui_hl_invalidate(SmooTab *t, uint32_t from_line) {
    if (t->hl_state == NULL) return;
    if ((int)from_line < 0) from_line = 0;
    if ((int)from_line > t->hl_n) return;
    for (int i = (int)from_line; i < t->hl_n; i++) t->hl_state[i] = -1;
    if (t->hl_n > 0) t->hl_state[0] = 0;
}

static int ui_hl_state_at(SmooTab *t, uint32_t line) {
    /* plain text and JSON have no multi-line carry state */
    if (t->lang == SMOO_LANG_TEXT || t->lang == SMOO_LANG_JSON) return 0;
    uint32_t nl = smoo_line_count(t->doc);
    if ((int)nl != t->hl_n || t->hl_state == NULL) {
        if (t->hl_state != NULL) free((void *)t->hl_state);
        t->hl_state = (CPLUS_NULLABLE int *)malloc((size_t)(nl > 0 ? nl : 1) * sizeof(int));
        if (t->hl_state == NULL) return 0;
        for (uint32_t i = 0; i < nl; i++) t->hl_state[i] = -1;
        t->hl_n = (int)nl;
        if (nl > 0) t->hl_state[0] = 0;
    }
    if ((int)line >= t->hl_n) line = (uint32_t)(t->hl_n > 0 ? t->hl_n - 1 : 0);
    if (t->hl_state[line] >= 0) return t->hl_state[line];
    int j = (int)line;
    while (j > 0 && t->hl_state[j] < 0) j--;
    int st = t->hl_state[j];
    for (; j < (int)line; j++) {
        uint32_t ls = smoo_line_start(t->doc, (uint32_t)j);
        uint32_t le = smoo_line_end(t->doc, (uint32_t)j);
        uint32_t len = le - ls;
        if (len > SMOO_LINE_CAP - 1) len = SMOO_LINE_CAP - 1;
        uint32_t n = smoo_copy_range(t->doc, ls, len, g_line, SMOO_LINE_CAP);
        int out = st;
        smoo_hl_line((SmooLang)t->lang, g_line, (int)n, st, g_styles, &out);
        st = out;
        t->hl_state[j + 1] = st;
    }
    return st;
}

/* ---------------------------------------------------------- doc / tabs */

static int ui_open_path(const char *path, int new_tab_only);
static void ui_tab_select(int idx);
static void ui_recent_refresh(void);
static const char *ui_open_error_text(const char *path);

static void ui_tab_init(SmooTab *t, SmooDoc *doc, const char *path, int is_new) {
    t->doc = doc;
    snprintf(t->path, sizeof t->path, "%s", path != NULL ? path : "");
    t->saved_version = doc->version;
    t->is_new = is_new;
    t->cursor = 0;
    t->anchor = 0;
    t->top_line = 0;
    t->top_sub = 0;
    t->hscroll = 0;
    t->lang = (int)smoo_lang_from_path(t->path);
    t->typing = 0;
    t->last_type = 0.0;
    t->read_only = ui_file_ro(t->path);
    t->hl_state = NULL;
    t->hl_n = 0;
}

static int ui_tab_add(const char *path, int is_new) {
    if (A.ntab >= SMOO_MAX_TABS) {
        ui_toast("too many tabs");
        return -1;
    }
    CPLUS_NULLABLE SmooDoc *doc = NULL;
    if (is_new || path == NULL || path[0] == '\0') {
        doc = smoo_doc_new();
    } else {
        doc = smoo_doc_from_file(path);
    }
    if (doc == NULL) return -1;
    int idx = A.ntab;
    ui_tab_init(&A.tabs[idx], doc, path, is_new);
    A.ntab++;
    A.cur = idx;
    return idx;
}

static void ui_tab_free(SmooTab *t) {
    if (t->doc != NULL) smoo_doc_free(t->doc);
    t->doc = NULL;
    ui_hl_reset(t);
}

static void ui_tab_move(int from, int to) {
    if (from < 0 || to < 0 || from >= A.ntab || to >= A.ntab || from == to) return;
    SmooTab tmp = A.tabs[from];
    if (from < to) {
        for (int i = from; i < to; i++) A.tabs[i] = A.tabs[i + 1];
    } else {
        for (int i = from; i > to; i--) A.tabs[i] = A.tabs[i - 1];
    }
    A.tabs[to] = tmp;
    A.cur = to;
    ui_save_settings();
}

static void ui_tab_close_now(int idx) {
    if (idx < 0 || idx >= A.ntab) return;
    ui_tab_free(&A.tabs[idx]);
    for (int i = idx + 1; i < A.ntab; i++) A.tabs[i - 1] = A.tabs[i];
    A.ntab--;
    if (A.cur > idx) A.cur--;
    if (A.cur >= A.ntab) A.cur = A.ntab - 1;
    if (A.cur < 0) A.cur = 0;
    if (A.ntab == 0) {
        A.cur = 0;
        ui_tab_add(NULL, 1);
    }
}

static int ui_save_tab(int idx, const char *path) {
    if (idx < 0 || idx >= A.ntab) return 0;
    SmooTab *t = &A.tabs[idx];
    const char *use = path != NULL && path[0] != '\0' ? path : (t->path[0] != '\0' ? t->path : NULL);
    if (use == NULL) return 0;
    char err[256];
    err[0] = '\0';
    if (!smoo_doc_save_file_ex(t->doc, use, 1, err, (int)sizeof err)) {
        char msg[384];
        snprintf(msg, sizeof msg, "save failed: %s", err[0] != '\0' ? err : "unknown error");
        ui_toast(msg);
        return 0;
    }
    if (strcmp(t->path, use) != 0) {
        snprintf(t->path, sizeof t->path, "%s", use);
        t->lang = (int)smoo_lang_from_path(t->path);
        t->is_new = 0;
    }
    t->read_only = ui_file_ro(t->path);
    t->saved_version = t->doc->version;
    smoo_recent_add(t->path);
    ui_recent_refresh();
    ui_toast("saved");
    return 1;
}

static int ui_any_dirty(void) {
    for (int i = 0; i < A.ntab; i++) if (ui_tab_dirty(&A.tabs[i])) return 1;
    return 0;
}

static int ui_first_dirty(void) {
    for (int i = 0; i < A.ntab; i++) if (ui_tab_dirty(&A.tabs[i])) return i;
    return -1;
}

static void ui_set_workspace(const char *dir) {
    snprintf(A.workspace, sizeof A.workspace, "%s", dir);
    A.tree_dirty = 1;
    A.nexpanded = 0;
    if (dir[0] != '\0') {
        snprintf(A.expanded[A.nexpanded], SMOO_PATH_MAX, "%s", dir);
        A.nexpanded++;
        A.sidebar_on = 1;
    }
}

static int ui_expand_row(const char *path) {
    A.tree_dirty = 1;
    int i = 0;
    while (i < A.nexpanded) {
        if (strcmp(A.expanded[i], path) == 0) {
            for (int k = i; k + 1 < A.nexpanded; k++) snprintf(A.expanded[k], SMOO_PATH_MAX, "%s", A.expanded[k + 1]);
            A.nexpanded--;
            return 0;
        }
        i++;
    }
    if (A.nexpanded >= SMOO_MAX_EXPANDED) return 0;
    snprintf(A.expanded[A.nexpanded], SMOO_PATH_MAX, "%s", path);
    A.nexpanded++;
    return 1;
}

static int ui_is_expanded(const char *path) {
    for (int i = 0; i < A.nexpanded; i++) {
        if (strcmp(A.expanded[i], path) == 0) return 1;
    }
    return 0;
}

static void ui_tree_walk(const char *dir, int depth, const char *cur_path) {
    if (A.ntree >= SMOO_MAX_TREE) return;
    SmooDirEntry *entries = (SmooDirEntry *)malloc(512 * sizeof(SmooDirEntry));
    int n = entries != NULL ? smoo_dir_list(dir, entries, 512) : 0;
    for (int i = 0; i < n && A.ntree < SMOO_MAX_TREE; i++) {
        TreeRow *r = &A.tree[A.ntree];
        snprintf(r->name, sizeof r->name, "%s", entries[i].name);
        snprintf(r->path, sizeof r->path, "%s", entries[i].path);
        r->is_dir = entries[i].is_dir;
        r->depth = depth;
        r->expanded = entries[i].is_dir ? ui_is_expanded(entries[i].path) : 0;
        r->is_recent = 0;
        A.ntree++;
        if (entries[i].is_dir && r->expanded && depth < 6) ui_tree_walk(entries[i].path, depth + 1, cur_path);
    }
    free(entries);
}

static void ui_tree_build(void) {
    A.tree_dirty = 0;
    A.ntree = 0;
    if (A.workspace[0] == '\0') {
        for (int i = 0; i < A.nrecent && i < 12; i++) {
            if (A.nrecent <= i) break;
            TreeRow *r = &A.tree[A.ntree];
            snprintf(r->name, sizeof r->name, "%s", smoo_basename_ptr(A.recent[i]));
            snprintf(r->path, sizeof r->path, "%s", A.recent[i]);
            r->is_dir = 0;
            r->depth = 0;
            r->expanded = 0;
            r->is_recent = 1;
            A.ntree++;
        }
    } else {
        ui_tree_walk(A.workspace, 0, "");
    }
}

static void ui_recent_refresh(void) {
    A.nrecent = smoo_recent_load(A.recent[0], SMOO_PATH_MAX, 12);
    A.tree_dirty = 1;
}

static const char *ui_open_error_text(const char *path) {
    static char msg[320];
    struct stat st;
    if (stat(path, &st) != 0) snprintf(msg, sizeof msg, "cannot open: file not found");
    else if (S_ISDIR(st.st_mode)) snprintf(msg, sizeof msg, "cannot open: is a directory");
    else if (access(path, R_OK) != 0) snprintf(msg, sizeof msg, "cannot open: permission denied");
    else snprintf(msg, sizeof msg, "cannot open: unsupported or unreadable file");
    return msg;
}

static void ui_open_folder(const char *dir) {
    if (!smoo_path_is_dir(dir)) {
        ui_toast("not a folder");
        return;
    }
    ui_set_workspace(dir);
    ui_toast("workspace opened");
}

static int ui_open_path(const char *path, int new_tab_only) {
    if (path == NULL || path[0] == '\0') return 0;
    if (smoo_path_is_dir(path)) {
        ui_open_folder(path);
        return 1;
    }
    char full[SMOO_PATH_MAX];
    snprintf(full, sizeof full, "%s", path);
    /* expand ~ */
    if (full[0] == '~' && (full[1] == '/' || full[1] == '\0')) {
        const char *home = getenv("HOME");
        char tmp[SMOO_PATH_MAX];
        snprintf(tmp, sizeof tmp, "%s%s", home != NULL ? home : "", full + 1);
        snprintf(full, sizeof full, "%s", tmp);
    }
    for (int i = 0; i < A.ntab; i++) {
        if (strcmp(A.tabs[i].path, full) == 0) {
            ui_tab_select(i);
            return 1;
        }
    }
    /* reuse an untouched untitled tab */
    if (!new_tab_only && A.ntab > 0) {
        SmooTab *t = ui_tab();
        if (t != NULL && t->path[0] == '\0' && t->doc->total_len == 0 && !ui_tab_dirty(t)) {
            CPLUS_NULLABLE SmooDoc *doc = smoo_doc_from_file(full);
            if (doc == NULL) {
                ui_toast(ui_open_error_text(full));
                return 0;
            }
            smoo_doc_free(t->doc);
            ui_tab_init(t, doc, full, 0);
            if (A.workspace[0] == '\0') {
                char parent[SMOO_PATH_MAX];
                smoo_parent_dir(full, parent, (int)sizeof parent);
                ui_set_workspace(parent);
            }
            smoo_recent_add(full);
            ui_recent_refresh();
            return 1;
        }
    }
    int idx = ui_tab_add(full, 0);
    if (idx < 0) {
        ui_toast(ui_open_error_text(full));
        return 0;
    }
    if (A.workspace[0] == '\0') {
        char parent[SMOO_PATH_MAX];
        smoo_parent_dir(full, parent, (int)sizeof parent);
        ui_set_workspace(parent);
    }
    smoo_recent_add(full);
    ui_recent_refresh();
    return 1;
}

static void ui_tab_select(int idx) {
    if (idx < 0 || idx >= A.ntab) return;
    A.cur = idx;
    A.dlg_kind = DLG_NONE;
}

static void ui_new_tab(void) {
    ui_tab_add(NULL, 1);
}

/* -------------------------------------------------------- editing helpers */

static uint32_t ui_sel_lo(const SmooTab *t) {
    return t->anchor < t->cursor ? t->anchor : t->cursor;
}

static uint32_t ui_sel_hi(const SmooTab *t) {
    return t->anchor > t->cursor ? t->anchor : t->cursor;
}

static int ui_has_sel(const SmooTab *t) {
    return t->anchor != t->cursor;
}

static void ui_clear_sel(SmooTab *t) {
    t->anchor = t->cursor;
}

static void ui_typing_end(SmooTab *t) {
    if (t->typing) {
        smoo_undo_end(t->doc);
        t->typing = 0;
    }
}

static void ui_after_edit(SmooTab *t, uint32_t first_changed_line) {
    ui_hl_invalidate(t, first_changed_line);
    t->last_type = ui_now();
}

static void ui_typing_begin(SmooTab *t) {
    if (!t->typing) {
        smoo_undo_begin(t->doc);
        t->typing = 1;
    }
}

static void ui_delete_selection(SmooTab *t) {
    if (!ui_has_sel(t)) return;
    uint32_t lo = ui_sel_lo(t);
    uint32_t hi = ui_sel_hi(t);
    uint32_t line = smoo_line_of(t->doc, lo);
    smoo_delete(t->doc, lo, hi - lo);
    t->cursor = lo;
    t->anchor = lo;
    ui_after_edit(t, line);
}

static void ui_insert_text(SmooTab *t, const char *text, uint32_t len) {
    if (len == 0) return;
    ui_typing_begin(t);
    uint32_t line = smoo_line_of(t->doc, t->cursor);
    if (ui_has_sel(t)) {
        uint32_t lo = ui_sel_lo(t);
        uint32_t hi = ui_sel_hi(t);
        line = smoo_line_of(t->doc, lo);
        smoo_delete(t->doc, lo, hi - lo);
        t->cursor = lo;
        t->anchor = lo;
    }
    smoo_insert(t->doc, t->cursor, text, len);
    t->cursor += len;
    t->anchor = t->cursor;
    ui_after_edit(t, line);
}

static void ui_backspace(SmooTab *t) {
    ui_typing_end(t);
    if (ui_has_sel(t)) {
        smoo_undo_begin(t->doc);
        ui_delete_selection(t);
        smoo_undo_end(t->doc);
        return;
    }
    if (t->cursor == 0) return;
    uint32_t line = smoo_line_of(t->doc, t->cursor);
    smoo_delete(t->doc, t->cursor - 1, 1);
    t->cursor--;
    t->anchor = t->cursor;
    ui_after_edit(t, line);
}

static void ui_delete_forward(SmooTab *t) {
    ui_typing_end(t);
    if (ui_has_sel(t)) {
        smoo_undo_begin(t->doc);
        ui_delete_selection(t);
        smoo_undo_end(t->doc);
        return;
    }
    if (t->cursor >= t->doc->total_len) return;
    uint32_t line = smoo_line_of(t->doc, t->cursor);
    smoo_delete(t->doc, t->cursor, 1);
    t->anchor = t->cursor;
    ui_after_edit(t, line);
}

static void ui_newline(SmooTab *t) {
    /* soft auto-indent: copy the leading whitespace of the current line */
    uint32_t line = smoo_line_of(t->doc, t->cursor);
    uint32_t ls = smoo_line_start(t->doc, line);
    char buf[128];
    uint32_t n = 0;
    uint32_t maxn = t->cursor > ls ? t->cursor - ls : 0;
    if (maxn > sizeof buf - 2) maxn = sizeof buf - 2;
    smoo_copy_range(t->doc, ls, maxn, buf, (uint32_t)sizeof buf - 1);
    while (n < maxn && (buf[n] == ' ' || buf[n] == '\t')) n++;
    buf[n++] = '\n';
    ui_insert_text(t, buf, n);
}

/* ------------------------------------------------------------ navigation */

static uint32_t ui_line_len(SmooTab *t, uint32_t line) {
    uint32_t ls = smoo_line_start(t->doc, line);
    uint32_t le = smoo_line_end(t->doc, line);
    return le - ls;
}

/* display column (tabs count as 4) of byte offset `bo` inside a line */
static int ui_disp_col(const char *text, uint32_t len, uint32_t bo) {
    int col = 0;
    for (uint32_t i = 0; i < bo && i < len; i++) col += (text[i] == '\t') ? A.tab_width : 1;
    return col;
}

static int ui_line_cols(SmooTab *t, uint32_t line, uint32_t *out_bytes, uint32_t *out_ls, char *outbuf) {
    uint32_t ls = smoo_line_start(t->doc, line);
    uint32_t le = smoo_line_end(t->doc, line);
    uint32_t len = le - ls;
    if (len > SMOO_LINE_CAP - 1) len = SMOO_LINE_CAP - 1;
    uint32_t n = smoo_copy_range(t->doc, ls, len, g_line, SMOO_LINE_CAP);
    if (outbuf != NULL) {
        memcpy(outbuf, g_line, n);
        outbuf[n] = '\0';
    }
    if (out_ls != NULL) *out_ls = ls;
    if (out_bytes != NULL) *out_bytes = n;
    return ui_disp_col(g_line, n, n);
}

static uint32_t ui_col_to_byte(const char *text, uint32_t len, int col) {
    int c = 0;
    for (uint32_t i = 0; i < len; i++) {
        int w = text[i] == '\t' ? A.tab_width : 1;
        if (c + w > col) {
            if (text[i] == '\t' && c < col) return i + 1;
            return i;
        }
        c += w;
    }
    return len;
}

static int ui_rows_of_line(SmooTab *t, uint32_t line) {
    uint32_t ls = smoo_line_start(t->doc, line);
    uint32_t le = smoo_line_end(t->doc, line);
    uint32_t len = le - ls;
    if (len > SMOO_LINE_CAP - 1) len = SMOO_LINE_CAP - 1;
    uint32_t n = smoo_copy_range(t->doc, ls, len, g_line, SMOO_LINE_CAP);
    int rows = 1;
    int cols = 0;
    for (uint32_t i = 0; i < n; i++) {
        int w = g_line[i] == '\t' ? A.tab_width : 1;
        if (cols + w > A.wrap_cols) {
            rows++;
            cols = 0;
        }
        cols += w;
    }
    return rows;
}

static void ui_cursor_line_col(SmooTab *t, uint32_t *out_line, uint32_t *out_bo, int *out_col) {
    uint32_t line = smoo_line_of(t->doc, t->cursor);
    uint32_t ls = smoo_line_start(t->doc, line);
    uint32_t bo = t->cursor - ls;
    uint32_t le = smoo_line_end(t->doc, line);
    uint32_t len = le - ls;
    if (len > SMOO_LINE_CAP - 1) len = SMOO_LINE_CAP - 1;
    uint32_t n = smoo_copy_range(t->doc, ls, len, g_line, SMOO_LINE_CAP);
    if (bo > n) bo = n;
    if (out_line != NULL) *out_line = line;
    if (out_bo != NULL) *out_bo = bo;
    if (out_col != NULL) *out_col = ui_disp_col(g_line, n, bo);
}

static void ui_move_vertical(SmooTab *t, int dir) {
    uint32_t line = 0;
    uint32_t bo = 0;
    int col = 0;
    ui_cursor_line_col(t, &line, &bo, &col);
    int nrows = ui_rows_of_line(t, line);
    int sub = A.wrap_cols > 0 ? col / A.wrap_cols : 0;
    int inrow = A.wrap_cols > 0 ? col % A.wrap_cols : 0;
    if (dir < 0) {
        if (sub > 0) {
            int target = (sub - 1) * A.wrap_cols + inrow;
            uint32_t len = 0;
            uint32_t ls = 0;
            int cols = ui_line_cols(t, line, &len, &ls, NULL);
            if (target > cols) target = cols;
            t->cursor = ls + ui_col_to_byte(g_line, len, target);
        } else if (line > 0) {
            uint32_t pl = line - 1;
            uint32_t len = 0;
            uint32_t ls = 0;
            int cols = ui_line_cols(t, pl, &len, &ls, NULL);
            int psub = cols == 0 ? 0 : (cols - 1) / A.wrap_cols;
            int target = psub * A.wrap_cols + inrow;
            if (target > cols) target = cols;
            t->cursor = ls + ui_col_to_byte(g_line, len, target);
        } else {
            t->cursor = 0;
        }
    } else {
        if (sub + 1 < nrows) {
            int target = (sub + 1) * A.wrap_cols + inrow;
            uint32_t len = 0;
            uint32_t ls = 0;
            (void)ui_line_cols(t, line, &len, &ls, NULL);
            int cols = 0;
            for (uint32_t i = 0; i < len; i++) cols += g_line[i] == '\t' ? A.tab_width : 1;
            if (target > cols) target = cols;
            t->cursor = ls + ui_col_to_byte(g_line, len, target);
        } else {
            uint32_t nl = smoo_line_count(t->doc);
            if (line + 1 < nl) {
                uint32_t len = 0;
                uint32_t ls = 0;
                int cols = ui_line_cols(t, line + 1, &len, &ls, NULL);
                int target = inrow;
                if (target > cols) target = cols;
                t->cursor = ls + ui_col_to_byte(g_line, len, target);
            } else {
                t->cursor = t->doc->total_len;
            }
        }
    }
}

static int ui_is_word_char(unsigned char c) {
    return isalnum(c) || c == '_';
}

static uint32_t ui_word_left(const SmooDoc *d, uint32_t pos) {
    if (pos == 0) return 0;
    uint32_t p = pos;
    while (p > 0 && !ui_is_word_char(smoo_char_at(d, p - 1))) p--;
    while (p > 0 && ui_is_word_char(smoo_char_at(d, p - 1))) p--;
    return p;
}

static uint32_t ui_word_right(const SmooDoc *d, uint32_t pos) {
    uint32_t n = d->total_len;
    uint32_t p = pos;
    while (p < n && !ui_is_word_char(smoo_char_at(d, p))) p++;
    while (p < n && ui_is_word_char(smoo_char_at(d, p))) p++;
    return p;
}

static void ui_move_home(SmooTab *t, int to_doc_start) {
    if (to_doc_start) {
        t->cursor = 0;
        return;
    }
    uint32_t line = smoo_line_of(t->doc, t->cursor);
    t->cursor = smoo_line_start(t->doc, line);
}

static void ui_move_end(SmooTab *t, int to_doc_end) {
    if (to_doc_end) {
        t->cursor = t->doc->total_len;
        return;
    }
    uint32_t line = smoo_line_of(t->doc, t->cursor);
    t->cursor = smoo_line_end(t->doc, line);
}

/* move caret, optionally extending the selection */
static void ui_caret(SmooTab *t, uint32_t pos, int extend) {
    if (pos > t->doc->total_len) pos = t->doc->total_len;
    if (!extend) t->anchor = pos;
    else if (!ui_has_sel(t)) t->anchor = t->cursor;
    t->cursor = pos;
}

/* ------------------------------------------------------------ row layout */

static void ui_layout(void) {
    A.tabbar_h = 38 * A.S;
    A.status_h = 26 * A.S;
    A.sidebar_w = 236 * A.S;
    A.findbar_h = A.find_open ? (A.find_replace ? 78 : 40) * A.S : 0;
    SmooTab *t = ui_tab();
    int digits = 3;
    if (t != NULL) {
        uint32_t nl = smoo_line_count(t->doc);
        while (nl >= 1000) {
            digits++;
            nl /= 10;
        }
    }
    A.gutter_w = digits * A.cell_w + 16 * A.S;
    A.ed_x = (A.sidebar_on ? A.sidebar_w : 0) + A.gutter_w + 10 * A.S;
    A.ed_y = A.tabbar_h + A.findbar_h + 6 * A.S;
    A.wrap_cols = A.wrap_on ? (A.W - 12 * A.S - A.ed_x) / A.cell_w : 100000;
    if (A.wrap_cols < 8) A.wrap_cols = 8;
    A.ed_rows = (A.H - A.status_h - A.ed_y) / A.line_h - 1;
    if (A.ed_rows < 3) A.ed_rows = 3;
}

static void ui_rows_build(void) {
    g_nrows = 0;
    SmooTab *t = ui_tab();
    if (t == NULL) return;
    uint32_t nl = smoo_line_count(t->doc);
    if (nl == 0) nl = 1;
    uint32_t start = t->top_line;
    if (start >= nl) start = nl - 1;
    uint32_t sub_skip = t->top_sub;
    for (uint32_t line = start; line < nl && g_nrows < A.ed_rows + 2; line++) {
        uint32_t ls = smoo_line_start(t->doc, line);
        uint32_t le = smoo_line_end(t->doc, line);
        uint32_t len = le - ls;
        if (len > SMOO_LINE_CAP - 1) len = SMOO_LINE_CAP - 1;
        uint32_t n = smoo_copy_range(t->doc, ls, len, g_line, SMOO_LINE_CAP);
        g_line_active = (int)line;
        uint32_t off = 0;
        int sub = 0;
        for (;;) {
            uint32_t s0 = off;
            int cols = 0;
            while (off < n) {
                int w = g_line[off] == '\t' ? A.tab_width : 1;
                if (cols + w > A.wrap_cols) break;
                cols += w;
                off++;
            }
            if (line == start && sub < sub_skip) {
                sub++;
                if (off >= n) break;
                continue;
            }
            if (g_nrows >= SMOO_MAX_ROWS) break;
            VisRow *r = &g_rows[g_nrows];
            r->line = line;
            r->ls = ls;
            r->off0 = s0;
            r->off1 = off;
            r->cols = cols;
            uint32_t tn = off - s0;
            if (tn > SMOO_ROW_CAP - 1) tn = SMOO_ROW_CAP - 1;
            memcpy(r->text, g_line + s0, tn);
            r->text[tn] = '\0';
            r->tlen = tn;
            g_nrows++;
            sub++;
            if (off >= n) break;
        }
    }
}

static void ui_scroll_rows(int delta) {
    SmooTab *t = ui_tab();
    if (t == NULL) return;
    uint32_t nl = smoo_line_count(t->doc);
    while (delta > 0) {
        if (t->top_line + 1 >= nl) break;
        int rows = ui_rows_of_line(t, t->top_line);
        t->top_sub++;
        if (t->top_sub >= (uint32_t)rows) {
            t->top_line++;
            t->top_sub = 0;
        }
        delta--;
    }
    while (delta < 0) {
        if (t->top_sub > 0) {
            t->top_sub--;
        } else if (t->top_line > 0) {
            t->top_line--;
            t->top_sub = (uint32_t)(ui_rows_of_line(t, t->top_line) - 1);
        } else {
            break;
        }
        delta++;
    }
}

static void ui_scroll_to_cursor(void) {
    SmooTab *t = ui_tab();
    if (t == NULL) return;
    uint32_t line = 0, bo = 0;
    int col = 0;
    ui_cursor_line_col(t, &line, &bo, &col);
    int sub = col / A.wrap_cols;
    if (line < t->top_line) {
        t->top_line = line;
        t->top_sub = 0;
    } else if (line == t->top_line && (uint32_t)sub < t->top_sub) {
        t->top_sub = (uint32_t)sub;
    }
    /* if the cursor row is past the bottom, pull it into view */
    ui_rows_build();
    int found = -1;
    for (int i = 0; i < g_nrows; i++) {
        if (g_rows[i].line == line && bo >= g_rows[i].off0 && bo <= g_rows[i].off1) {
            found = i;
            if (bo == g_rows[i].off1 && g_rows[i].off1 < ui_line_len(t, line)) continue;
            break;
        }
    }
    if (found < 0 || found >= A.ed_rows) {
        t->top_line = line;
        t->top_sub = (uint32_t)(sub > A.ed_rows - 2 ? sub - (A.ed_rows - 2) : 0);
    }
}

/* ------------------------------------------------------------- find bar */

static void ui_find_apply_match(SmooTab *t, uint32_t pos, uint32_t len, int index, int total) {
    A.find_pos = pos;
    A.find_len = (int)len;
    A.find_index = index;
    A.find_total = total;
    A.find_have = 1;
    A.find_err = 0;
    t->anchor = pos;
    t->cursor = pos + len;
    if (t->cursor > t->doc->total_len) t->cursor = t->doc->total_len;
    ui_scroll_to_cursor();
}

static void ui_find_refresh(int pick_next) {
    SmooTab *t = ui_tab();
    if (t == NULL) return;
    A.find_total = 0;
    A.find_have = 0;
    A.find_index = 0;
    A.find_len = 0;
    A.find_err = 0;
    if (A.find_q[0] == '\0') return;
    if (A.find_regex) {
        if (!smoo_regex_valid(A.find_q)) {
            A.find_err = 1;
            return;
        }
        A.find_total = smoo_regex_count(t->doc, A.find_q, A.find_ic);
        if (A.find_total == 0) return;
        uint32_t from = t->cursor;
        if (pick_next && A.find_have) from = A.find_pos + (A.find_len > 0 ? (uint32_t)A.find_len : 1);
        SmooRegexMatch rm;
        if (smoo_regex_find_from(t->doc, A.find_q, from, 0, 1, A.find_ic, &rm)) {
            ui_find_apply_match(t, rm.pos, rm.len, rm.index, A.find_total);
        }
        return;
    }
    A.find_total = smoo_count_matches(t->doc, A.find_q, A.find_ic);
    if (A.find_total == 0) return;
    SmooMatch m;
    uint32_t from = t->cursor;
    if (pick_next && A.find_have) from = A.find_pos + (A.find_len > 0 ? (uint32_t)A.find_len : 1);
    if (smoo_find_from(t->doc, A.find_q, from, 0, 1, A.find_ic, &m)) {
        ui_find_apply_match(t, m.pos, m.len, m.index, m.total);
        A.find_total = m.total;
    }
}

static void ui_find_step(int dir) {
    SmooTab *t = ui_tab();
    if (t == NULL || A.find_q[0] == '\0') return;
    uint32_t from = dir > 0 ? (A.find_have ? A.find_pos + (A.find_len > 0 ? (uint32_t)A.find_len : 1) : t->cursor) : (A.find_have ? A.find_pos : t->cursor);
    if (A.find_regex) {
        if (!smoo_regex_valid(A.find_q)) {
            A.find_err = 1;
            return;
        }
        SmooRegexMatch rm;
        if (smoo_regex_find_from(t->doc, A.find_q, from, dir < 0, 1, A.find_ic, &rm)) {
            ui_find_apply_match(t, rm.pos, rm.len, rm.index, rm.total);
        }
        return;
    }
    SmooMatch m;
    if (smoo_find_from(t->doc, A.find_q, from, dir < 0, 1, A.find_ic, &m)) {
        ui_find_apply_match(t, m.pos, m.len, m.index, m.total);
    }
}

static void ui_find_close(void) {
    A.find_open = 0;
    A.find_replace = 0;
    A.find_focus = 0;
    A.find_err = 0;
}

static void ui_find_do_replace(int all) {
    SmooTab *t = ui_tab();
    if (t == NULL || A.find_q[0] == '\0') return;
    ui_typing_end(t);
    if (A.find_regex && !smoo_regex_valid(A.find_q)) {
        A.find_err = 1;
        return;
    }
    if (all) {
        uint32_t line = smoo_line_of(t->doc, t->cursor);
        int n = A.find_regex ? smoo_regex_replace_all(t->doc, A.find_q, A.find_r, A.find_ic)
                             : smoo_replace_all(t->doc, A.find_q, A.find_r, A.find_ic);
        ui_hl_invalidate(t, line);
        char msg[96];
        snprintf(msg, sizeof msg, "replaced %d", n);
        ui_toast(msg);
        if (t->cursor > t->doc->total_len) t->cursor = t->doc->total_len;
        t->anchor = t->cursor;
        A.find_have = 0;
        ui_find_refresh(0);
        return;
    }
    if (A.find_have) {
        uint32_t line = smoo_line_of(t->doc, A.find_pos);
        if (A.find_regex) {
            smoo_undo_begin(t->doc);
            int ok = smoo_regex_replace_one(t->doc, A.find_pos, A.find_q, A.find_r, A.find_ic);
            smoo_undo_end(t->doc);
            if (!ok) return;
            ui_hl_invalidate(t, line);
            t->cursor = A.find_pos + (uint32_t)strlen(A.find_r);
            if (t->cursor > t->doc->total_len) t->cursor = t->doc->total_len;
            t->anchor = t->cursor;
            A.find_have = 0;
            ui_find_refresh(0);
        } else {
            uint32_t ql = A.find_len > 0 ? (uint32_t)A.find_len : (uint32_t)strlen(A.find_q);
            smoo_undo_begin(t->doc);
            smoo_replace_at(t->doc, A.find_pos, ql, A.find_r, (uint32_t)strlen(A.find_r));
            smoo_undo_end(t->doc);
            ui_hl_invalidate(t, line);
            t->cursor = A.find_pos + (uint32_t)strlen(A.find_r);
            t->anchor = t->cursor;
            A.find_have = 0;
            ui_find_refresh(0);
        }
    }
}

/* ------------------------------------------------------------- commands */

static void ui_dialog_open(int kind, const char *title, const char *initial, int tab, int next) {
    A.dlg_kind = kind;
    snprintf(A.dlg_title, sizeof A.dlg_title, "%s", title);
    snprintf(A.dlg_input, sizeof A.dlg_input, "%s", initial != NULL ? initial : "");
    A.dlg_tab = tab;
    A.dlg_next = next;
}

static void ui_quit_now(void) {
    ui_save_settings();
    A.quit_after_save = 1;
}

static void ui_pref_change(int row, int delta) {
    switch (row) {
        case 0: ui_set_theme(A.theme + (delta >= 0 ? 1 : -1)); break;
        case 1: ui_font_zoom(delta >= 0 ? 1 : -1); return;
        case 2: {
            int widths[3] = { 2, 4, 8 };
            int idx = 0;
            for (int i = 0; i < 3; i++) if (A.tab_width == widths[i]) idx = i;
            idx = (idx + (delta >= 0 ? 1 : 2)) % 3;
            A.tab_width = widths[idx];
            break;
        }
        case 3: A.wrap_on = !A.wrap_on; break;
        case 4: A.sidebar_on = !A.sidebar_on; break;
        case 5: A.restore_session = !A.restore_session; break;
        default: break;
    }
    ui_save_settings();
}

static void ui_request_quit(void) {
    int d = ui_first_dirty();
    if (d < 0) {
        ui_quit_now();
        return;
    }
    char msg[512];
    snprintf(msg, sizeof msg, "Save changes to \"%s\" before quitting?", ui_tab_name(&A.tabs[d]));
    snprintf(A.dlg_msg, sizeof A.dlg_msg, "%s", msg);
    ui_dialog_open(DLG_CONFIRM, "Unsaved changes", "", d, 2);
}

static int ui_request_close_tab(int idx) {
    if (idx < 0 || idx >= A.ntab) return 0;
    if (ui_tab_dirty(&A.tabs[idx])) {
        char msg[512];
        snprintf(msg, sizeof msg, "Save changes to \"%s\" before closing?", ui_tab_name(&A.tabs[idx]));
        snprintf(A.dlg_msg, sizeof A.dlg_msg, "%s", msg);
        ui_dialog_open(DLG_CONFIRM, "Unsaved changes", "", idx, 1);
        return 0;
    }
    ui_tab_close_now(idx);
    return 1;
}

static void ui_palette_refresh(void) {
    A.pal_count = 0;
    size_t ql = strlen(A.pal_q);
    for (int i = 0; i < SMOO_PALETTE_N && A.pal_count < SMOO_PALETTE_MAX; i++) {
        if (ql == 0) {
            A.pal_cmd[A.pal_count++] = i;
            continue;
        }
        /* case-insensitive substring match */
        const char *hay = SMOO_PALETTE[i].label;
        size_t hl = strlen(hay);
        int ok = 0;
        for (size_t s = 0; s + ql <= hl && !ok; s++) {
            size_t k = 0;
            while (k < ql && tolower((unsigned char)hay[s + k]) == tolower((unsigned char)A.pal_q[k])) k++;
            if (k == ql) ok = 1;
        }
        if (ok) A.pal_cmd[A.pal_count++] = i;
    }
    if (A.pal_sel >= A.pal_count) A.pal_sel = A.pal_count - 1;
    if (A.pal_sel < 0) A.pal_sel = 0;
    int visible = 12;
    if (A.pal_sel < A.pal_off) A.pal_off = A.pal_sel;
    if (A.pal_sel >= A.pal_off + visible) A.pal_off = A.pal_sel - visible + 1;
    if (A.pal_off < 0) A.pal_off = 0;
}

static void ui_palette_open(void) {
    A.pal_open = 1;
    A.pal_q[0] = '\0';
    A.pal_sel = 0;
    A.pal_off = 0;
    ui_palette_refresh();
}

static void ui_line_action(int op) {
    SmooTab *t = ui_tab();
    if (t == NULL) return;
    ui_typing_end(t);
    uint32_t lo = ui_has_sel(t) ? ui_sel_lo(t) : t->cursor;
    uint32_t hi = ui_has_sel(t) ? ui_sel_hi(t) : t->cursor;
    uint32_t out_lo = lo;
    uint32_t out_hi = hi;
    if (smoo_line_op(t->doc, op, lo, hi, smoo_comment_prefix(t->path), A.tab_width, &out_lo, &out_hi)) {
        if (out_lo > t->doc->total_len) out_lo = t->doc->total_len;
        if (out_hi > t->doc->total_len) out_hi = t->doc->total_len;
        t->anchor = out_lo;
        t->cursor = out_hi;
        ui_hl_invalidate(t, 0);
        ui_scroll_to_cursor();
    } else {
        ui_toast("that line operation does not apply here");
    }
}

static void ui_native_open_file(void) {
    char picked[SMOO_PATH_MAX];
    picked[0] = '\0';
    if (smoo_native_pick_file(picked, (int)sizeof picked, 0, A.workspace[0] != '\0' ? A.workspace : NULL)) {
        ui_open_path(picked, 0);
    }
}

static void ui_native_open_folder(void) {
    char picked[SMOO_PATH_MAX];
    picked[0] = '\0';
    if (smoo_native_pick_file(picked, (int)sizeof picked, 1, A.workspace[0] != '\0' ? A.workspace : NULL)) {
        ui_open_folder(picked);
    }
}

static void ui_native_save_as(void) {
    SmooTab *t = ui_tab();
    if (t == NULL) return;
    char picked[SMOO_PATH_MAX];
    picked[0] = '\0';
    const char *suggest = t->path[0] != '\0' ? t->path : "untitled.txt";
    if (smoo_native_pick_save(picked, (int)sizeof picked, suggest, A.workspace[0] != '\0' ? A.workspace : NULL)) {
        ui_save_tab(A.cur, picked);
    }
}

static void ui_command(int cmd) {
    SmooTab *t = ui_tab();
    A.pal_open = 0;
    if (t != NULL && cmd != CMD_UNDO && cmd != CMD_REDO) ui_typing_end(t);
    switch (cmd) {
        case CMD_NEW: ui_new_tab(); break;
        case CMD_OPEN:
            if (smoo_native_supported()) ui_native_open_file();
            else ui_dialog_open(DLG_OPEN, "Open file path", "", -1, 0);
            break;
        case CMD_OPEN_PATH: ui_dialog_open(DLG_OPEN, "Open file path", "", -1, 0); break;
        case CMD_OPEN_FOLDER:
            if (smoo_native_supported()) ui_native_open_folder();
            else ui_dialog_open(DLG_FOLDER, "Open folder path", A.workspace, -1, 0);
            break;
        case CMD_SAVE:
            if (t == NULL) break;
            if (t->path[0] == '\0') {
                if (smoo_native_supported()) ui_native_save_as();
                else ui_dialog_open(DLG_SAVEAS, "Save as path", "", A.cur, 0);
            } else ui_save_tab(A.cur, NULL);
            break;
        case CMD_SAVE_AS:
            if (t == NULL) break;
            if (smoo_native_supported()) ui_native_save_as();
            else ui_dialog_open(DLG_SAVEAS, "Save as path", t->path[0] != '\0' ? t->path : "untitled.txt", A.cur, 0);
            break;
        case CMD_SAVE_AS_PATH:
            if (t == NULL) break;
            ui_dialog_open(DLG_SAVEAS, "Save as path", t->path[0] != '\0' ? t->path : "untitled.txt", A.cur, 0);
            break;
        case CMD_CLOSE_TAB:
            if (t != NULL) ui_request_close_tab(A.cur);
            break;
        case CMD_NEXT_TAB:
            if (A.ntab > 1) ui_tab_select((A.cur + 1) % A.ntab);
            break;
        case CMD_PREV_TAB:
            if (A.ntab > 1) ui_tab_select((A.cur + A.ntab - 1) % A.ntab);
            break;
        case CMD_MOVE_TAB_LEFT:
            if (A.cur > 0) ui_tab_move(A.cur, A.cur - 1);
            break;
        case CMD_MOVE_TAB_RIGHT:
            if (A.cur + 1 < A.ntab) ui_tab_move(A.cur, A.cur + 1);
            break;
        case CMD_TOGGLE_SIDEBAR: A.sidebar_on = !A.sidebar_on; ui_save_settings(); break;
        case CMD_TOGGLE_WRAP:
            A.wrap_on = !A.wrap_on;
            ui_toast(A.wrap_on ? "word wrap on" : "word wrap off");
            ui_save_settings();
            break;
        case CMD_FIND:
            A.find_open = 1;
            A.find_replace = 0;
            A.find_focus = 0;
            A.find_have = 0;
            if (t != NULL && ui_has_sel(t) && t->cursor - t->anchor < 200) {
                uint32_t lo = ui_sel_lo(t);
                uint32_t n = ui_sel_hi(t) - lo;
                char sel[256];
                smoo_copy_range(t->doc, lo, n, sel, sizeof sel);
                int ok = 1;
                for (uint32_t i = 0; i < n; i++) if (sel[i] == '\n') ok = 0;
                if (ok) snprintf(A.find_q, sizeof A.find_q, "%s", sel);
            }
            ui_find_refresh(0);
            break;
        case CMD_REPLACE:
            A.find_open = 1;
            A.find_replace = 1;
            A.find_focus = 0;
            A.find_have = 0;
            ui_find_refresh(0);
            break;
        case CMD_FIND_NEXT:
            if (!A.find_open) ui_command(CMD_FIND);
            else ui_find_step(1);
            break;
        case CMD_FIND_PREV: ui_find_step(-1); break;
        case CMD_TOGGLE_REGEX:
            A.find_regex = !A.find_regex;
            ui_toast(A.find_regex ? "regex search on" : "regex search off");
            if (A.find_open) {
                A.find_have = 0;
                ui_find_refresh(0);
            }
            ui_save_settings();
            break;
        case CMD_ZOOM_IN: ui_font_zoom(1); break;
        case CMD_ZOOM_OUT: ui_font_zoom(-1); break;
        case CMD_ZOOM_RESET: ui_font_zoom(15 - A.font_pt); break;
        case CMD_GOTO_LINE:
            if (t != NULL) ui_dialog_open(DLG_GOLINE, "Go to line number", "", A.cur, 0);
            break;
        case CMD_PALETTE: ui_palette_open(); break;
        case CMD_PREFERENCES:
            A.dlg_kind = DLG_PREFS;
            A.pref_sel = 0;
            break;
        case CMD_QUIT:
            ui_request_quit();
            if (A.dlg_kind != DLG_CONFIRM) A.quit_after_save = 1;
            break;
        case CMD_DUPLICATE_LINE: ui_line_action(SMOO_LINEOP_DUPLICATE); break;
        case CMD_MOVE_LINE_UP: ui_line_action(SMOO_LINEOP_MOVE_UP); break;
        case CMD_MOVE_LINE_DOWN: ui_line_action(SMOO_LINEOP_MOVE_DOWN); break;
        case CMD_TOGGLE_COMMENT: ui_line_action(SMOO_LINEOP_COMMENT); break;
        case CMD_INDENT: ui_line_action(SMOO_LINEOP_INDENT); break;
        case CMD_OUTDENT: ui_line_action(SMOO_LINEOP_OUTDENT); break;
        case CMD_DELETE_LINE: ui_line_action(SMOO_LINEOP_DELETE); break;
        case CMD_TRIM_WS: ui_line_action(SMOO_LINEOP_TRIM); break;
        case CMD_CYCLE_THEME: {
            ui_set_theme(A.theme + 1);
            char msg[64];
            snprintf(msg, sizeof msg, "theme: %s", g_th->name);
            ui_toast(msg);
            ui_save_settings();
            break;
        }
        case CMD_CLEAR_RECENT:
            for (int i = 0; i < A.nrecent; i++) smoo_recent_remove(A.recent[i]);
            ui_recent_refresh();
            ui_toast("recent files cleared");
            break;
        case CMD_UNDO:
            if (t == NULL) break;
            ui_typing_end(t);
            if (smoo_undo(t->doc)) {
                if (t->cursor > t->doc->total_len) t->cursor = t->doc->total_len;
                t->anchor = t->cursor;
                ui_hl_invalidate(t, 0);
                ui_scroll_to_cursor();
            }
            break;
        case CMD_REDO:
            if (t == NULL) break;
            ui_typing_end(t);
            if (smoo_redo(t->doc)) {
                if (t->cursor > t->doc->total_len) t->cursor = t->doc->total_len;
                t->anchor = t->cursor;
                ui_hl_invalidate(t, 0);
                ui_scroll_to_cursor();
            }
            break;
        case CMD_SELECT_ALL:
            if (t == NULL) break;
            t->anchor = 0;
            t->cursor = t->doc->total_len;
            break;
        case CMD_COPY:
            if (t == NULL || !ui_has_sel(t)) break;
            {
                uint32_t lo = ui_sel_lo(t);
                uint32_t n = ui_sel_hi(t) - lo;
                char *copybuf = (char *)malloc((size_t)n + 1);
                if (copybuf == NULL) break;
                smoo_copy_range(t->doc, lo, n, copybuf, n + 1);
                SDL_SetClipboardText(copybuf);
                free(copybuf);
                ui_toast("copied");
            }
            break;
        case CMD_CUT:
            if (t == NULL || !ui_has_sel(t)) break;
            {
                uint32_t lo = ui_sel_lo(t);
                uint32_t n = ui_sel_hi(t) - lo;
                char *cutbuf = (char *)malloc((size_t)n + 1);
                if (cutbuf == NULL) break;
                smoo_copy_range(t->doc, lo, n, cutbuf, n + 1);
                SDL_SetClipboardText(cutbuf);
                free(cutbuf);
                uint32_t line = smoo_line_of(t->doc, lo);
                smoo_undo_begin(t->doc);
                smoo_delete(t->doc, lo, n);
                smoo_undo_end(t->doc);
                t->cursor = lo;
                t->anchor = lo;
                ui_after_edit(t, line);
            }
            break;
        case CMD_PASTE:
            if (t == NULL) break;
            {
                char *clip = SDL_GetClipboardText();
                if (clip == NULL) break;
                uint32_t n = (uint32_t)strlen(clip);
                if (n > 0) {
                    ui_typing_end(t);
                    smoo_undo_begin(t->doc);
                    ui_insert_text(t, clip, n);
                    smoo_undo_end(t->doc);
                    t->typing = 0;
                }
                SDL_free(clip);
            }
            break;
        default: break;
    }
}

/* ----------------------------------------------------------------- input */

static void ui_dialog_confirm_answer(int which) {
    /* which: 1 = save, 2 = discard, 0 = cancel */
    int tab = A.dlg_tab;
    int next = A.dlg_next;
    A.dlg_kind = DLG_NONE;
    if (which == 0) return;
    if (which == 1) {
        SmooTab *t = tab >= 0 && tab < A.ntab ? &A.tabs[tab] : NULL;
        if (t != NULL) {
            if (t->path[0] == '\0') {
                if (smoo_native_supported()) {
                    char picked[SMOO_PATH_MAX];
                    picked[0] = '\0';
                    if (!smoo_native_pick_save(picked, (int)sizeof picked, "untitled.txt", A.workspace[0] != '\0' ? A.workspace : NULL)) return;
                    if (!ui_save_tab(tab, picked)) return;
                } else {
                    ui_dialog_open(DLG_SAVEAS, "Save as path", "", tab, next);
                    return;
                }
            } else if (!ui_save_tab(tab, NULL)) {
                return;
            }
        }
    }
    if (next == 1) {
        ui_tab_close_now(tab);
    } else if (next == 2) {
        /* continue checking the next dirty tab, then quit */
        int d = -1;
        for (int i = 0; i < A.ntab; i++) {
            if (i == tab) continue;
            if (ui_tab_dirty(&A.tabs[i])) {
                d = i;
                break;
            }
        }
        if (d >= 0) {
            char msg[512];
            snprintf(msg, sizeof msg, "Save changes to \"%s\" before quitting?", ui_tab_name(&A.tabs[d]));
            snprintf(A.dlg_msg, sizeof A.dlg_msg, "%s", msg);
            ui_dialog_open(DLG_CONFIRM, "Unsaved changes", "", d, 2);
        } else {
            ui_quit_now();
        }
    }
}

static void ui_text_input(const char *raw) {
    if (raw == NULL || raw[0] == '\0') return;
    if (A.swallow_text) {
        A.swallow_text = 0;
        return;
    }
    if (A.dlg_kind == DLG_PREFS) return;
    /* single-line fields and the editor handle Return/Tab on key-down */
    char clean[256];
    size_t cn = 0;
    for (size_t i = 0; raw[i] != '\0' && cn < sizeof clean - 1; i++) {
        if (raw[i] == '\r' || raw[i] == '\n' || raw[i] == '\t') continue;
        clean[cn++] = raw[i];
    }
    clean[cn] = '\0';
    const char *text = clean;
    size_t n = cn;
    if (n == 0) return;
    if (A.pal_open) {
        size_t l = strlen(A.pal_q);
        if (l + n < sizeof A.pal_q - 1) {
            strcat(A.pal_q, text);
            A.pal_sel = 0;
            ui_palette_refresh();
        }
        return;
    }
    if (A.dlg_kind == DLG_OPEN || A.dlg_kind == DLG_SAVEAS || A.dlg_kind == DLG_FOLDER || A.dlg_kind == DLG_GOLINE) {
        size_t l = strlen(A.dlg_input);
        if (l + n < sizeof A.dlg_input - 1) strcat(A.dlg_input, text);
        return;
    }
    if (A.find_open) {
        char *field = A.find_focus == 0 ? A.find_q : A.find_r;
        size_t cap = A.find_focus == 0 ? sizeof A.find_q : sizeof A.find_r;
        size_t l = strlen(field);
        if (l + n < cap - 1) {
            /* a newline pasted into the search box becomes a space-less join; keep single line */
            strcat(field, text);
        }
        if (A.find_focus == 0) ui_find_refresh(0);
        return;
    }
    SmooTab *t = ui_tab();
    if (t == NULL) return;
    ui_insert_text(t, text, (uint32_t)n);
    ui_scroll_to_cursor();
}

static void ui_dialog_submit(void) {
    int kind = A.dlg_kind;
    char input[SMOO_PATH_MAX];
    snprintf(input, sizeof input, "%s", A.dlg_input);
    int tab = A.dlg_tab;
    int next = A.dlg_next;
    A.dlg_kind = DLG_NONE;
    if (kind == DLG_OPEN) {
        ui_open_path(input, 0);
    } else if (kind == DLG_FOLDER) {
        ui_open_folder(input);
    } else if (kind == DLG_SAVEAS) {
        if (input[0] == '\0') return;
        if (input[0] == '~' && (input[1] == '/' || input[1] == '\0')) {
            const char *home = getenv("HOME");
            char tmp[SMOO_PATH_MAX];
            snprintf(tmp, sizeof tmp, "%s%s", home != NULL ? home : "", input + 1);
            snprintf(input, sizeof input, "%s", tmp);
        }
        /* relative names go into the workspace */
        char full[SMOO_PATH_MAX];
        if (input[0] != '/' && A.workspace[0] != '\0') smoo_join_path(A.workspace, input, full, (int)sizeof full);
        else snprintf(full, sizeof full, "%s", input);
        if (ui_save_tab(tab, full)) {
            if (next == 2) ui_request_quit();
            else if (next == 1) ui_tab_close_now(tab);
        }
    } else if (kind == DLG_GOLINE) {
        int line = atoi(input);
        if (line < 1) line = 1;
        if (tab >= 0 && tab < A.ntab) {
            A.cur = tab;
            SmooTab *t = &A.tabs[tab];
            uint32_t nl = smoo_line_count(t->doc);
            if ((uint32_t)line > nl) line = (int)nl;
            t->cursor = smoo_line_start(t->doc, (uint32_t)(line - 1));
            t->anchor = t->cursor;
            ui_scroll_to_cursor();
        }
    }
}

static void ui_click_editor(int mx, int my, int clicks) {
    SmooTab *t = ui_tab();
    if (t == NULL || mx < A.ed_x) return;
    ui_typing_end(t);
    int row = (my - A.ed_y) / A.line_h;
    int col = (mx - A.ed_x) / A.cell_w;
    if (row < 0) row = 0;
    if (row >= g_nrows) row = g_nrows - 1;
    if (row < 0) return;
    const VisRow *r = &g_rows[row];
    if (col > r->cols) col = r->cols;
    uint32_t bo = ui_col_to_byte(r->text, r->tlen, col);
    uint32_t pos = r->ls + r->off0 + bo;
    if (clicks >= 2) {
        /* select word under cursor */
        uint32_t lo = pos;
        uint32_t hi = pos;
        while (lo > 0 && ui_is_word_char(smoo_char_at(t->doc, lo - 1))) lo--;
        while (hi < t->doc->total_len && ui_is_word_char(smoo_char_at(t->doc, hi))) hi++;
        if (lo == hi) {
            if (hi < t->doc->total_len) hi++;
            else if (lo > 0) lo--;
        }
        t->anchor = lo;
        t->cursor = hi;
        return;
    }
    if (pos > t->doc->total_len) pos = t->doc->total_len;
    t->cursor = pos;
    t->anchor = pos;
    A.drag = 1;
}

static void ui_handle_mouse_down(int mx, int my, int clicks) {
    /* dialogs are modal */
    if (A.dlg_kind == DLG_PREFS) {
        int y0 = A.pref_by + 58 * A.S;
        int rows = 6;
        int idx = (my - y0) / A.pref_rh;
        if (my >= y0 && idx >= 0 && idx < rows) {
            A.pref_sel = idx;
            int vx = A.pref_x0;
            if (mx >= vx - 34 * A.S && mx <= vx - 12 * A.S) ui_pref_change(idx, -1);
            else if (mx >= vx + A.pref_xw + 12 * A.S && mx <= vx + A.pref_xw + 34 * A.S) ui_pref_change(idx, 1);
            else if (idx == 3 || idx == 4 || idx == 5) ui_pref_change(idx, 1);
            return;
        }
        if (mx < A.pref_bx || mx > A.pref_bx + A.pref_bw || my < A.pref_by || my > A.pref_by + 300 * A.S) {
            A.dlg_kind = DLG_NONE;
            ui_save_settings();
        }
        return;
    }
    if (A.dlg_kind == DLG_CONFIRM) {
        int bw = 130 * A.S, bh = 34 * A.S, gap = 12 * A.S;
        int total = bw * 3 + gap * 2;
        int bx = (A.W - total) / 2;
        int by = A.H / 2 + 40 * A.S;
        if (my >= by && my <= by + bh) {
            if (mx >= bx && mx < bx + bw) ui_dialog_confirm_answer(1);
            else if (mx >= bx + bw + gap && mx < bx + 2 * bw + gap) ui_dialog_confirm_answer(2);
            else if (mx >= bx + 2 * (bw + gap) && mx < bx + 2 * (bw + gap) + bw) ui_dialog_confirm_answer(0);
        }
        return;
    }
    if (A.dlg_kind != DLG_NONE) return;
    if (A.pal_open) {
        int bw = 560 * A.S;
        if (bw > A.W - 40 * A.S) bw = A.W - 40 * A.S;
        int bx = (A.W - bw) / 2;
        int by = 90 * A.S;
        int rh = 26 * A.S;
        int list_y = by + 48 * A.S;
        int i = (my - list_y) / rh;
        int idx = A.pal_off + i;
        if (my >= list_y && i >= 0 && idx >= 0 && idx < A.pal_count) {
            A.pal_sel = idx;
            ui_command(SMOO_PALETTE[A.pal_cmd[idx]].cmd);
        } else if (mx < bx || mx > bx + bw || my < by) {
            A.pal_open = 0;
        }
        return;
    }
    /* find bar */
    if (A.find_open && my >= A.tabbar_h && my < A.tabbar_h + A.findbar_h) {
        int y = A.tabbar_h;
        int r1 = y + 6 * A.S;
        int r2 = y + 44 * A.S;
        if (my >= r1 && my < r1 + 28 * A.S) {
            if (mx >= A.fb_case_x && mx < A.fb_case_x + A.fb_case_w) {
                A.find_ic = !A.find_ic;
                ui_find_refresh(0);
                return;
            }
            if (mx >= A.fb_re_x && mx < A.fb_re_x + A.fb_re_w) {
                A.find_regex = !A.find_regex;
                A.find_have = 0;
                ui_find_refresh(0);
                return;
            }
            if (mx >= A.fb_prev_x && mx < A.fb_prev_x + A.fb_btn_w) {
                ui_find_step(-1);
                return;
            }
            if (mx >= A.fb_next_x && mx < A.fb_next_x + A.fb_btn_w) {
                ui_find_step(1);
                return;
            }
            if (mx >= A.fb_close_x && mx < A.fb_close_x + 28 * A.S) {
                ui_find_close();
                return;
            }
            int ex = A.sidebar_on ? A.sidebar_w : 0;
            int fx = ex + 12 * A.S;
            int fw = 260 * A.S;
            if (fw > (A.W - ex) / 3) fw = (A.W - ex) / 3;
            if (mx >= fx && mx < fx + fw) A.find_focus = 0;
            return;
        }
        if (A.find_replace && my >= r2 && my < r2 + 28 * A.S) {
            if (mx >= A.fb_rep_x && mx < A.fb_rep_x + A.fb_rep_w) {
                ui_find_do_replace(0);
                return;
            }
            if (mx >= A.fb_all_x && mx < A.fb_all_x + A.fb_all_w) {
                ui_find_do_replace(1);
                return;
            }
            A.find_focus = 1;
            return;
        }
        return;
    }
    /* tab bar */
    if (my < A.tabbar_h) {
        for (int i = 0; i < A.ntab; i++) {
            if (mx >= A.tab_x[i] && mx < A.tab_x[i] + A.tab_w[i]) {
                int close_w = 22 * A.S;
                if (mx >= A.tab_x[i] + A.tab_w[i] - close_w) {
                    ui_request_close_tab(i);
                } else {
                    ui_tab_select(i);
                    A.tab_drag = i;
                    A.tab_drag_x = mx;
                    A.tab_drag_cur = mx;
                    A.tab_drag_moved = 0;
                }
                return;
            }
        }
        int plus_x = A.tab_x[A.ntab > 0 ? A.ntab - 1 : 0] + (A.ntab > 0 ? A.tab_w[A.ntab - 1] : 0) + 6 * A.S;
        if (mx >= plus_x && mx < plus_x + 24 * A.S) ui_new_tab();
        return;
    }
    /* status bar */
    if (my >= A.H - A.status_h) return;
    /* sidebar */
    if (A.sidebar_on && mx < A.sidebar_w) {
        int row_h = 24 * A.S;
        int y0 = A.tabbar_h + 56 * A.S;
        if (A.workspace[0] == '\0') y0 += 44 * A.S;
        int idx = (my - y0) / row_h;
        if (my >= y0 && idx >= 0 && idx < A.ntree) {
            TreeRow *r = &A.tree[idx];
            if (r->is_dir) {
                ui_expand_row(r->path);
            } else {
                ui_open_path(r->path, 0);
            }
        }
        return;
    }
    /* editor */
    ui_click_editor(mx, my, clicks);
}

static void ui_delete_back_range(SmooTab *t, uint32_t from) {
    if (from >= t->cursor) return;
    uint32_t line = smoo_line_of(t->doc, from);
    smoo_undo_begin(t->doc);
    smoo_delete(t->doc, from, t->cursor - from);
    smoo_undo_end(t->doc);
    t->cursor = from;
    t->anchor = from;
    ui_after_edit(t, line);
}

static void ui_delete_word_back(SmooTab *t) {
    ui_typing_end(t);
    if (ui_has_sel(t)) {
        smoo_undo_begin(t->doc);
        ui_delete_selection(t);
        smoo_undo_end(t->doc);
        return;
    }
    if (t->cursor == 0) return;
    ui_delete_back_range(t, ui_word_left(t->doc, t->cursor));
}

static void ui_delete_to_line_start(SmooTab *t) {
    ui_typing_end(t);
    if (ui_has_sel(t)) {
        smoo_undo_begin(t->doc);
        ui_delete_selection(t);
        smoo_undo_end(t->doc);
        return;
    }
    if (t->cursor == 0) return;
    uint32_t line = smoo_line_of(t->doc, t->cursor);
    uint32_t ls = smoo_line_start(t->doc, line);
    uint32_t from = t->cursor > ls ? ls : t->cursor - 1;
    ui_delete_back_range(t, from);
}

static void ui_delete_word_forward(SmooTab *t) {
    ui_typing_end(t);
    if (ui_has_sel(t)) {
        smoo_undo_begin(t->doc);
        ui_delete_selection(t);
        smoo_undo_end(t->doc);
        return;
    }
    if (t->cursor >= t->doc->total_len) return;
    uint32_t to = ui_word_right(t->doc, t->cursor);
    if (to <= t->cursor) to = t->cursor + 1;
    uint32_t line = smoo_line_of(t->doc, t->cursor);
    smoo_undo_begin(t->doc);
    smoo_delete(t->doc, t->cursor, to - t->cursor);
    smoo_undo_end(t->doc);
    t->anchor = t->cursor;
    ui_after_edit(t, line);
}

static void ui_handle_key(const SDL_KeyboardEvent *k) {
    SDL_Keycode key = k->key;
    if (getenv("SMOO_DEBUG_KEYS") != NULL) fprintf(stderr, "[key] %d mod=%d\n", (int)key, (int)k->mod);
    SDL_Keymod mod = k->mod;
    int cmd = (mod & SDL_KMOD_GUI) != 0 || (mod & SDL_KMOD_CTRL) != 0;
    int shift = (mod & SDL_KMOD_SHIFT) != 0;
    int alt = (mod & SDL_KMOD_ALT) != 0;

    /* --- command palette --- */
    if (A.pal_open) {
        if (key == SDLK_ESCAPE || key == SDLK_UP || key == SDLK_DOWN || key == SDLK_RETURN || key == SDLK_KP_ENTER || key == SDLK_BACKSPACE) A.swallow_text = 1;
        if (key == SDLK_ESCAPE) {
            A.pal_open = 0;
        } else if (key == SDLK_UP) {
            if (A.pal_sel > 0) A.pal_sel--;
        } else if (key == SDLK_DOWN) {
            if (A.pal_sel + 1 < A.pal_count) A.pal_sel++;
        } else if (key == SDLK_RETURN || key == SDLK_KP_ENTER) {
            if (A.pal_count > 0) ui_command(SMOO_PALETTE[A.pal_cmd[A.pal_sel]].cmd);
        } else if (key == SDLK_BACKSPACE) {
            size_t l = strlen(A.pal_q);
            if (l > 0) { l--; A.pal_q[l] = '\0'; }
            ui_palette_refresh();
        }
        return;
    }

    /* --- preferences screen --- */
    if (A.dlg_kind == DLG_PREFS) {
        A.swallow_text = 1;
        if (key == SDLK_ESCAPE) {
            A.dlg_kind = DLG_NONE;
            ui_save_settings();
        } else if (key == SDLK_UP) {
            if (A.pref_sel > 0) A.pref_sel--;
        } else if (key == SDLK_DOWN) {
            if (A.pref_sel < 5) A.pref_sel++;
        } else if (key == SDLK_LEFT) {
            ui_pref_change(A.pref_sel, -1);
        } else if (key == SDLK_RIGHT || key == SDLK_RETURN || key == SDLK_KP_ENTER || key == SDLK_SPACE) {
            ui_pref_change(A.pref_sel, 1);
        }
        return;
    }

    /* --- modal dialogs --- */
    if (A.dlg_kind == DLG_CONFIRM) {
        A.swallow_text = 1;
        if (key == SDLK_RETURN || key == SDLK_KP_ENTER) ui_dialog_confirm_answer(1);
        else if (key == SDLK_ESCAPE) ui_dialog_confirm_answer(0);
        else if (key == SDLK_D || (key == SDLK_BACKSPACE && cmd)) ui_dialog_confirm_answer(2);
        return;
    }
    if (A.dlg_kind != DLG_NONE) {
        if (key == SDLK_ESCAPE || key == SDLK_RETURN || key == SDLK_KP_ENTER || key == SDLK_BACKSPACE) A.swallow_text = 1;
        if (key == SDLK_ESCAPE) {
            A.dlg_kind = DLG_NONE;
        } else if (key == SDLK_RETURN || key == SDLK_KP_ENTER) {
            ui_dialog_submit();
        } else if (key == SDLK_BACKSPACE) {
            size_t l = strlen(A.dlg_input);
            if (l > 0) { l--; A.dlg_input[l] = '\0'; }
        }
        return;
    }

    /* --- global shortcuts --- */
    if (cmd) {
        if (key == SDLK_P && shift) { ui_command(CMD_PALETTE); return; }
        if (key == SDLK_O && shift) { ui_command(CMD_OPEN_FOLDER); return; }
        if (key == SDLK_S && shift) { ui_command(CMD_SAVE_AS); return; }
        if (key == SDLK_S) { ui_command(CMD_SAVE); return; }
        if (key == SDLK_O) { ui_command(CMD_OPEN); return; }
        if (key == SDLK_N) { ui_command(CMD_NEW); return; }
        if (key == SDLK_W) { ui_command(CMD_CLOSE_TAB); return; }
        if (key == SDLK_Q) { ui_command(CMD_QUIT); return; }
        if (key == SDLK_B) { ui_command(CMD_TOGGLE_SIDEBAR); return; }
        if (key == SDLK_F) { ui_command(CMD_FIND); return; }
        if (key == SDLK_H) { ui_command(CMD_REPLACE); return; }
        if (key == SDLK_G) { ui_command(shift ? CMD_FIND_PREV : CMD_FIND_NEXT); return; }
        if (key == SDLK_L) { ui_command(CMD_GOTO_LINE); return; }
        if (key == SDLK_Z) { ui_command(shift ? CMD_REDO : CMD_UNDO); return; }
        if (key == SDLK_A) { ui_command(CMD_SELECT_ALL); return; }
        if (key == SDLK_C) { ui_command(CMD_COPY); return; }
        if (key == SDLK_X) { ui_command(CMD_CUT); return; }
        if (key == SDLK_V) { ui_command(CMD_PASTE); return; }
        if (key == SDLK_EQUALS || key == SDLK_PLUS || key == SDLK_KP_PLUS || key == SDLK_KP_EQUALS) { ui_command(CMD_ZOOM_IN); return; }
        if (key == SDLK_MINUS || key == SDLK_KP_MINUS) { ui_command(CMD_ZOOM_OUT); return; }
        if (key == SDLK_0 || key == SDLK_KP_0) { ui_command(CMD_ZOOM_RESET); return; }
        if (key == SDLK_RIGHTBRACKET) {
            if (shift && alt) ui_command(CMD_MOVE_TAB_RIGHT);
            else if (shift) ui_command(CMD_NEXT_TAB);
            else ui_command(CMD_INDENT);
            return;
        }
        if (key == SDLK_LEFTBRACKET) {
            if (shift && alt) ui_command(CMD_MOVE_TAB_LEFT);
            else if (shift) ui_command(CMD_PREV_TAB);
            else ui_command(CMD_OUTDENT);
            return;
        }
        if (key == SDLK_COMMA) { ui_command(CMD_PREFERENCES); return; }
        if (key == SDLK_SLASH) { ui_command(CMD_TOGGLE_COMMENT); return; }
        if (key == SDLK_D && shift) { ui_command(CMD_DUPLICATE_LINE); return; }
        if (key == SDLK_K && shift) { ui_command(CMD_DELETE_LINE); return; }
        if (key == SDLK_F && alt) { ui_command(CMD_REPLACE); return; }
        if (key == SDLK_R && A.find_open) {
            ui_find_do_replace(shift ? 1 : 0);
            return;
        }
    }
    if (alt && key == SDLK_Z) { ui_command(CMD_TOGGLE_WRAP); return; }
    if (alt && !cmd && shift && key == SDLK_DOWN) { ui_command(CMD_DUPLICATE_LINE); return; }
    if (alt && !cmd && key == SDLK_UP) { ui_command(CMD_MOVE_LINE_UP); return; }
    if (alt && !cmd && key == SDLK_DOWN) { ui_command(CMD_MOVE_LINE_DOWN); return; }

    /* --- find bar --- */
    if (A.find_open) {
        if (key == SDLK_ESCAPE || key == SDLK_RETURN || key == SDLK_KP_ENTER || key == SDLK_BACKSPACE || key == SDLK_TAB || key == SDLK_UP || key == SDLK_DOWN) A.swallow_text = 1;
        if (key == SDLK_ESCAPE) {
            ui_find_close();
        } else if (key == SDLK_TAB && A.find_replace) {
            A.find_focus = A.find_focus == 0 ? 1 : 0;
        } else if (key == SDLK_RETURN || key == SDLK_KP_ENTER) {
            if (A.find_focus == 1 && A.find_replace) ui_find_do_replace(0);
            else ui_find_step(shift ? -1 : 1);
        } else if (key == SDLK_BACKSPACE) {
            char *field = A.find_focus == 0 ? A.find_q : A.find_r;
            size_t l = strlen(field);
            if (l > 0) field[l - 1] = '\0';
            if (A.find_focus == 0) ui_find_refresh(0);
        } else if (key == SDLK_UP) {
            ui_find_step(-1);
        } else if (key == SDLK_DOWN) {
            ui_find_step(1);
        }
        return;
    }

    SmooTab *t = ui_tab();
    if (t == NULL) return;
    int extend = shift;
    uint32_t old_cursor = t->cursor;
    switch (key) {
        case SDLK_BACKSPACE:
            if (cmd) ui_delete_to_line_start(t);
            else if (alt) ui_delete_word_back(t);
            else ui_backspace(t);
            ui_scroll_to_cursor();
            return;
        case SDLK_DELETE:
            if (alt) ui_delete_word_forward(t);
            else ui_delete_forward(t);
            ui_scroll_to_cursor();
            return;
        case SDLK_RETURN:
        case SDLK_KP_ENTER:
            ui_typing_end(t);
            smoo_undo_begin(t->doc);
            ui_newline(t);
            smoo_undo_end(t->doc);
            t->typing = 0;
            ui_scroll_to_cursor();
            return;
        case SDLK_TAB:
            if (shift) {
                ui_line_action(SMOO_LINEOP_OUTDENT);
                ui_scroll_to_cursor();
                return;
            }
            if (ui_has_sel(t)) {
                ui_line_action(SMOO_LINEOP_INDENT);
                ui_scroll_to_cursor();
                return;
            }
            {
                ui_typing_end(t);
                smoo_undo_begin(t->doc);
                char pad[20];
                int pw = A.tab_width > 16 ? 16 : A.tab_width;
                if (pw < 1) pw = 4;
                for (int i = 0; i < pw; i++) pad[i] = ' ';
                ui_insert_text(t, pad, (uint32_t)pw);
                smoo_undo_end(t->doc);
                t->typing = 0;
                ui_scroll_to_cursor();
            }
            return;
        case SDLK_LEFT:
            ui_typing_end(t);
            if (cmd) {
                uint32_t line = smoo_line_of(t->doc, ui_has_sel(t) && !extend ? ui_sel_lo(t) : t->cursor);
                ui_caret(t, smoo_line_start(t->doc, line), extend);
            } else if (alt) {
                ui_caret(t, ui_word_left(t->doc, ui_has_sel(t) && !extend ? ui_sel_lo(t) : t->cursor), extend);
            } else if (ui_has_sel(t) && !extend) {
                ui_caret(t, ui_sel_lo(t), 0);
            } else {
                ui_caret(t, t->cursor > 0 ? t->cursor - 1 : 0, extend);
            }
            break;
        case SDLK_RIGHT:
            ui_typing_end(t);
            if (cmd) {
                uint32_t line = smoo_line_of(t->doc, ui_has_sel(t) && !extend ? ui_sel_hi(t) : t->cursor);
                ui_caret(t, smoo_line_end(t->doc, line), extend);
            } else if (alt) {
                ui_caret(t, ui_word_right(t->doc, ui_has_sel(t) && !extend ? ui_sel_hi(t) : t->cursor), extend);
            } else if (ui_has_sel(t) && !extend) {
                ui_caret(t, ui_sel_hi(t), 0);
            } else {
                ui_caret(t, t->cursor + 1, extend);
            }
            break;
        case SDLK_UP:
            ui_typing_end(t);
            if (cmd) ui_caret(t, 0, extend);
            else {
                ui_move_vertical(t, -1);
                if (!extend) t->anchor = t->cursor;
                else if (t->anchor == old_cursor) t->anchor = old_cursor;
            }
            break;
        case SDLK_DOWN:
            ui_typing_end(t);
            if (cmd) ui_caret(t, t->doc->total_len, extend);
            else {
                ui_move_vertical(t, 1);
                if (!extend) t->anchor = t->cursor;
            }
            break;
        case SDLK_HOME:
            ui_typing_end(t);
            if (cmd) ui_caret(t, 0, extend);
            else {
                uint32_t line = smoo_line_of(t->doc, t->cursor);
                uint32_t ls = smoo_line_start(t->doc, line);
                uint32_t le = smoo_line_end(t->doc, line);
                uint32_t first_ns = ls;
                while (first_ns < le && (smoo_char_at(t->doc, first_ns) == ' ' || smoo_char_at(t->doc, first_ns) == '\t')) first_ns++;
                uint32_t target = t->cursor == first_ns ? ls : first_ns;
                ui_caret(t, target, extend);
            }
            break;
        case SDLK_END:
            ui_typing_end(t);
            if (cmd) ui_caret(t, t->doc->total_len, extend);
            else {
                uint32_t line = smoo_line_of(t->doc, t->cursor);
                ui_caret(t, smoo_line_end(t->doc, line), extend);
            }
            break;
        case SDLK_PAGEUP:
        case SDLK_PAGEDOWN: {
            ui_typing_end(t);
            int dir = key == SDLK_PAGEUP ? -1 : 1;
            int steps = A.ed_rows > 1 ? A.ed_rows - 1 : 1;
            uint32_t before = t->cursor;
            for (int i = 0; i < steps; i++) ui_move_vertical(t, dir);
            if (extend && !ui_has_sel(t)) t->anchor = before;
            else if (!extend) t->anchor = t->cursor;
            if (dir < 0) ui_scroll_rows(-steps);
            else ui_scroll_rows(steps);
            break;
        }
        case SDLK_ESCAPE:
            ui_clear_sel(t);
            break;
        default: break;
    }
    ui_scroll_to_cursor();
}

/* -------------------------------------------------------------- drawing */

static void ui_draw_tabbar(void) {
    const SmooTheme *th = g_th;
    ui_rect(0, 0, A.W, A.tabbar_h, th->tabbar[0], th->tabbar[1], th->tabbar[2]);
    int x = 8 * A.S;
    int y = 0;
    for (int i = 0; i < A.ntab; i++) {
        const char *name = ui_tab_name(&A.tabs[i]);
        int tw = ui_text_w(name) + 56 * A.S;
        if (tw > 260 * A.S) tw = 260 * A.S;
        A.tab_x[i] = x;
        A.tab_w[i] = tw;
        int active = i == A.cur;
        const int *tc = active ? th->tab_active : th->panel_alt;
        if (active) {
            ui_rect(x, y, tw, A.tabbar_h, th->tab_active[0], th->tab_active[1], th->tab_active[2]);
            ui_rect(x, A.tabbar_h - 2 * A.S, tw, 2 * A.S, th->accent[0], th->accent[1], th->accent[2]);
        } else {
            ui_rect(x, y, tw, A.tabbar_h, th->panel_alt[0] - 4, th->panel_alt[1] - 4, th->panel_alt[2] - 4);
        }
        if (A.tab_drag == i && A.tab_drag_moved) {
            ui_frame(x, y, tw, A.tabbar_h, th->accent[0], th->accent[1], th->accent[2]);
            ui_frame(x + 1, y + 1, tw - 2, A.tabbar_h - 2, th->accent[0], th->accent[1], th->accent[2]);
        }
        int ty = (A.tabbar_h - A.line_h) / 2;
        int maxc = (tw - 52 * A.S) / A.cell_w;
        const int *tx = active ? th->text : th->muted;
        ui_text_clip(x + 10 * A.S, ty, name, maxc, -1, 0, 0, tx[0], tx[1], tx[2]);
        if (ui_tab_dirty(&A.tabs[i])) {
            int nx = x + 10 * A.S + (int)strlen(name) * A.cell_w;
            if (nx > x + tw - 44 * A.S) nx = x + tw - 44 * A.S;
            ui_rect(nx + 6 * A.S, ty + A.fm.ascent - A.fm.px / 4, A.fm.px / 3, A.fm.px / 3, 230, 166, 92);
        }
        /* close glyph */
        ui_text(x + tw - 22 * A.S, ty, "x", th->dim[0], th->dim[1], th->dim[2]);
        x += tw + 2 * A.S;
        (void)tc;
    }
    int px = x + 8 * A.S;
    int py = (A.tabbar_h - A.line_h) / 2;
    ui_text(px, py, "+", th->muted[0], th->muted[1], th->muted[2]);
    if (A.tab_drag >= 0 && A.tab_drag_moved) {
        int to = 0;
        for (int i = 0; i < A.ntab; i++) {
            if (A.tab_drag_cur >= A.tab_x[i] + A.tab_w[i] / 2) to = i + 1;
        }
        if (to > A.ntab) to = A.ntab;
        int mx = to < A.ntab ? A.tab_x[to] - A.S : A.tab_x[A.ntab - 1] + A.tab_w[A.ntab - 1] + A.S;
        ui_rect(mx, 2 * A.S, 2 * A.S, A.tabbar_h - 4 * A.S, th->accent[0], th->accent[1], th->accent[2]);
    }
}

static void ui_draw_sidebar(void) {
    if (!A.sidebar_on) return;
    const SmooTheme *th = g_th;
    ui_rect(0, A.tabbar_h, A.sidebar_w, A.H - A.tabbar_h - A.status_h, th->panel[0], th->panel[1], th->panel[2]);
    ui_rect(A.sidebar_w - 1, A.tabbar_h, 1, A.H - A.tabbar_h - A.status_h, th->border[0], th->border[1], th->border[2]);
    int hy = A.tabbar_h + 4 * A.S;
    if (A.workspace[0] != '\0') {
        ui_text(12 * A.S, hy, "EXPLORER", th->dim[0], th->dim[1], th->dim[2]);
        ui_text(12 * A.S, hy + 20 * A.S, smoo_basename_ptr(A.workspace), th->text[0], th->text[1], th->text[2]);
    } else {
        ui_text(12 * A.S, hy, "NO FOLDER OPEN", th->dim[0], th->dim[1], th->dim[2]);
        ui_text(12 * A.S, hy + 20 * A.S, "Cmd+Shift+O opens a folder", th->muted[0], th->muted[1], th->muted[2]);
        if (A.nrecent > 0) ui_text(12 * A.S, hy + 48 * A.S, "RECENT", th->dim[0], th->dim[1], th->dim[2]);
    }
    int row_h = 24 * A.S;
    int y0 = A.tabbar_h + 56 * A.S;
    if (A.workspace[0] == '\0') y0 += 44 * A.S;
    SmooTab *t = ui_tab();
    for (int i = 0; i < A.ntree; i++) {
        int y = y0 + i * row_h;
        if (y > A.H - A.status_h - row_h) break;
        TreeRow *r = &A.tree[i];
        int indent = 10 * A.S + r->depth * 14 * A.S;
        int is_cur = t != NULL && t->path[0] != '\0' && strcmp(r->path, t->path) == 0;
        if (is_cur) ui_rect(0, y, A.sidebar_w - 1, row_h, th->sidebar_sel[0], th->sidebar_sel[1], th->sidebar_sel[2]);
        if (r->is_dir) {
            ui_text(indent, y + (row_h - A.line_h) / 2, r->expanded ? "v" : ">", th->accent[0], th->accent[1], th->accent[2]);
            ui_text(indent + 14 * A.S, y + (row_h - A.line_h) / 2, r->name, th->text[0], th->text[1], th->text[2]);
        } else {
            ui_text(indent, y + (row_h - A.line_h) / 2, r->is_recent ? "*" : "-", th->dim[0], th->dim[1], th->dim[2]);
            const int *c = is_cur ? th->text : th->muted;
            ui_text(indent + 14 * A.S, y + (row_h - A.line_h) / 2, r->name, c[0], c[1], c[2]);
        }
    }
}

static void ui_draw_status(void) {
    const SmooTheme *th = g_th;
    int y = A.H - A.status_h;
    ui_rect(0, y, A.W, A.status_h, th->panel_alt[0], th->panel_alt[1], th->panel_alt[2]);
    ui_rect(0, y, A.W, 1, th->border[0], th->border[1], th->border[2]);
    SmooTab *t = ui_tab();
    int ty = y + (A.status_h - A.line_h) / 2 + A.S;
    if (t == NULL) return;
    char left[512];
    uint32_t line = smoo_line_of(t->doc, t->cursor);
    uint32_t ls = smoo_line_start(t->doc, line);
    uint32_t col = t->cursor >= ls ? t->cursor - ls : 0;
    snprintf(left, sizeof left, "%s%s%s  Ln %u, Col %u", ui_tab_name(t), ui_tab_dirty(t) ? " *" : "",
             t->read_only ? "  RO" : "", line + 1, col + 1);
    ui_text(12 * A.S, ty, left, th->text[0], th->text[1], th->text[2]);
    char right[512];
    int lines = 0, words = 0, chars = 0;
    smoo_doc_stats(t->doc, &lines, &words, &chars);
    snprintf(right, sizeof right, "%d lines  %d words  %d chars  UTF-8  %s  %s  Ln %u/%u  Wrap %s  %dpt  %s",
             lines, words, chars, t->doc->eol == SMOO_EOL_CRLF ? "CRLF" : "LF", smoo_lang_name((SmooLang)t->lang),
             line + 1, smoo_line_count(t->doc), A.wrap_on ? "on" : "off", A.font_pt, g_th->name);
    int rw = ui_text_w(right);
    ui_text(A.W - rw - 12 * A.S, ty, right, th->muted[0], th->muted[1], th->muted[2]);
    if (A.status_msg[0] != '\0' && ui_now() < A.status_until) {
        int mw = ui_text_w(A.status_msg) + 24 * A.S;
        int mx = (A.W - mw) / 2;
        ui_rect(mx, y + 2 * A.S, mw, A.status_h - 4 * A.S, th->toast_bg[0], th->toast_bg[1], th->toast_bg[2]);
        ui_frame(mx, y + 2 * A.S, mw, A.status_h - 4 * A.S, th->toast_border[0], th->toast_border[1], th->toast_border[2]);
        ui_text(mx + 12 * A.S, ty, A.status_msg, th->toast_text[0], th->toast_text[1], th->toast_text[2]);
    }
}

static void ui_draw_editor(void) {
    SmooTab *t = ui_tab();
    const SmooTheme *th = g_th;
    int ex = A.sidebar_on ? A.sidebar_w : 0;
    ui_rect(ex, A.tabbar_h, A.W - ex, A.H - A.tabbar_h - A.status_h, th->editor_bg[0], th->editor_bg[1], th->editor_bg[2]);
    if (t == NULL) {
        ui_text(ex + 40 * A.S, A.tabbar_h + 60 * A.S, "No file open — Cmd+N new file, Cmd+O open, Cmd+Shift+P command palette", th->muted[0], th->muted[1], th->muted[2]);
        return;
    }
    /* gutter background */
    ui_rect(ex, A.tabbar_h + A.findbar_h, A.gutter_w, A.H - A.tabbar_h - A.findbar_h - A.status_h, th->gutter[0], th->gutter[1], th->gutter[2]);

    uint32_t cur_line = smoo_line_of(t->doc, t->cursor);
    uint32_t cur_ls = smoo_line_start(t->doc, cur_line);
    uint32_t cur_bo = t->cursor >= cur_ls ? t->cursor - cur_ls : 0;

    /* selection columns per row (computed by scanning each row's text) */
    uint32_t sel_a = ui_sel_lo(t);
    uint32_t sel_b = ui_sel_hi(t);
    int has_sel = sel_a != sel_b;

    int cur_row = -1;
    int cur_col = 0;
    for (int i = 0; i < g_nrows; i++) {
        VisRow *r = &g_rows[i];
        int y = A.ed_y + i * A.line_h;
        if (y + A.line_h > A.H - A.status_h) break;
        int is_cur_line = (r->line == cur_line);
        if (is_cur_line) ui_rect(ex, y, A.W - ex, A.line_h, th->cur_line[0], th->cur_line[1], th->cur_line[2]);
        /* line number on the first row of a line */
        if (r->off0 == 0) {
            char num[16];
            snprintf(num, sizeof num, "%u", r->line + 1);
            int nw = ui_text_w(num);
            const int *gc = is_cur_line ? th->text : th->dim;
            ui_text(ex + A.gutter_w - nw - 8 * A.S, y, num, gc[0], gc[1], gc[2]);
        }
        /* current line indicator in the gutter */
        if (is_cur_line) ui_rect(ex + A.gutter_w - 2 * A.S, y, 2 * A.S, A.line_h, th->accent[0], th->accent[1], th->accent[2]);

        /* highlight styles for this row */
        uint32_t lstart = r->ls + r->off0;
        int st = ui_hl_state_at(t, r->line);
        /* classify the whole line once per frame */
        uint32_t full_len = ui_line_len(t, r->line);
        if (full_len > SMOO_LINE_CAP - 1) full_len = SMOO_LINE_CAP - 1;
        smoo_copy_range(t->doc, r->ls, full_len, g_line, SMOO_LINE_CAP);
        int dummy = st;
        smoo_hl_line((SmooLang)t->lang, g_line, (int)full_len, st, g_styles, &dummy);

        /* selection background */
        int selc0 = -1, selc1 = -1;
        if (has_sel) {
            uint32_t a = sel_a > r->ls ? sel_a : r->ls;
            uint32_t b = sel_b < r->ls + full_len ? sel_b : r->ls + full_len;
            uint32_t a2 = a > lstart ? a : lstart;
            uint32_t b2 = b > r->ls + r->off1 ? r->ls + r->off1 : b;
            if (b2 > a2) {
                selc0 = ui_disp_col(g_line, full_len, a2 - r->ls) - ui_disp_col(g_line, full_len, r->off0);
                selc1 = ui_disp_col(g_line, full_len, b2 - r->ls) - ui_disp_col(g_line, full_len, r->off0);
                if (selc0 < 0) selc0 = 0;
                if (selc1 > r->cols) selc1 = r->cols;
                if (selc1 > selc0) ui_rect(A.ed_x + selc0 * A.cell_w, y, (selc1 - selc0) * A.cell_w, A.line_h, th->sel[0], th->sel[1], th->sel[2]);
            }
        }
        /* cursor position inside this row */
        if (is_cur_line && cur_bo >= r->off0 && (cur_bo < r->off1 || (cur_bo == r->off1 && r->off1 >= full_len && (r->off1 == full_len)))) {
            if (cur_bo <= r->off1) {
                int c0 = ui_disp_col(g_line, full_len, r->off0);
                cur_col = ui_disp_col(g_line, full_len, cur_bo) - c0;
                if (cur_col < 0) cur_col = 0;
                cur_row = i;
            }
        }

        /* text: draw char by char, grouped by syntax style */
        int px = A.ed_x;
        int ty = y + (A.line_h - A.fm.line_h) / 2;
        int col = 0;
        if (A.atlas == NULL) {
            /* non-macOS fallback: SDL's built-in font, one colour per row */
            SDL_SetRenderDrawColor(A.renderer, (Uint8)th->syn[0][0], (Uint8)th->syn[0][1], (Uint8)th->syn[0][2], 255);
            SDL_RenderDebugText(A.renderer, (float)px, (float)ty, r->text);
        }
        const char *txt = r->text;
        uint32_t tlen = r->tlen;
        for (uint32_t k = 0; k < tlen && A.atlas != NULL; k++) {
            unsigned char ch = (unsigned char)txt[k];
            int stl = (int)(g_styles[r->off0 + k] & 7);
            if (ch == '\t') {
                col += A.tab_width;
                continue;
            }
            if (ch >= 32 && ch <= 126) {
                int gi = (int)ch - 32;
                if (A.atlas != NULL && A.fm.gw[gi] > 0) {
                    int bold = (stl == SMOO_ST_HEADING && A.atlas_b != NULL);
                    SDL_Texture *tex = bold ? A.atlas_b : A.atlas;
                    const SmooFontMetrics *fm = bold ? &A.fmb : &A.fm;
                    SDL_SetTextureColorMod(tex, (Uint8)th->syn[stl][0], (Uint8)th->syn[stl][1], (Uint8)th->syn[stl][2]);
                    SDL_FRect src;
                    src.x = (float)fm->gx[gi];
                    src.y = (float)fm->gy[gi];
                    src.w = (float)fm->gw[gi];
                    src.h = (float)fm->gh[gi];
                    SDL_FRect dst;
                    dst.x = (float)(px + col * A.cell_w + fm->gdx[gi]);
                    dst.y = (float)(ty + fm->gdy[gi]);
                    dst.w = src.w;
                    dst.h = src.h;
                    SDL_RenderTexture(A.renderer, tex, &src, &dst);
                }
            }
            col++;
            if (col > A.wrap_cols) break;
        }
    }
    /* caret (blinking) */
    if (cur_row >= 0) {
        double phase = ui_now();
        int blink = ((int)(phase * 1000.0) / 530) % 2 == 0;
        int idle = 0;
        if (A.tabs[A.cur].last_type > 0.0) idle = (int)((phase - A.tabs[A.cur].last_type) * 1000.0);
        if (blink || idle < 400) {
            int cy = A.ed_y + cur_row * A.line_h;
            int cx = A.ed_x + cur_col * A.cell_w;
            ui_rect(cx - A.S, cy + 1 * A.S, 2 * A.S, A.line_h - 2 * A.S, th->cursor[0], th->cursor[1], th->cursor[2]);
        }
    }
}

static void ui_draw_findbar(void) {
    if (!A.find_open) return;
    const SmooTheme *th = g_th;
    int ex = A.sidebar_on ? A.sidebar_w : 0;
    int y = A.tabbar_h;
    int h = A.findbar_h;
    ui_rect(ex, y, A.W - ex, h, th->panel_alt[0], th->panel_alt[1], th->panel_alt[2]);
    ui_rect(ex, y + h - 1, A.W - ex, 1, th->border[0], th->border[1], th->border[2]);
    int ih = 28 * A.S;
    int r1 = y + 6 * A.S;
    int r2 = y + 44 * A.S;
    int fx = ex + 12 * A.S;
    int fw = 260 * A.S;
    if (fw > (A.W - ex) / 3) fw = (A.W - ex) / 3;

    /* row 1: query field, count, case toggle, regex toggle, prev/next */
    int focus = A.find_focus == 0;
    ui_rect(fx, r1, fw, ih, th->input_bg[0], th->input_bg[1], th->input_bg[2]);
    ui_frame(fx, r1, fw, ih, focus ? th->accent[0] : th->border[0], focus ? th->accent[1] : th->border[1], focus ? th->accent[2] : th->border[2]);
    ui_text(fx + 8 * A.S, r1 + (ih - A.line_h) / 2 + A.S, A.find_q, th->text[0], th->text[1], th->text[2]);
    if (focus) {
        int cx = fx + 8 * A.S + ui_text_w(A.find_q);
        ui_rect(cx, r1 + 4 * A.S, 2 * A.S, ih - 8 * A.S, th->cursor[0], th->cursor[1], th->cursor[2]);
    }
    char cnt[64];
    if (A.find_q[0] == '\0') cnt[0] = '\0';
    else if (A.find_err) snprintf(cnt, sizeof cnt, "bad regex");
    else if (A.find_total == 0) snprintf(cnt, sizeof cnt, "no results");
    else snprintf(cnt, sizeof cnt, "%d of %d", A.find_index, A.find_total);
    int cx0 = fx + fw + 10 * A.S;
    int bad = A.find_err || (A.find_total == 0 && A.find_q[0] != '\0');
    const int *cntc = bad ? th->button_danger : th->muted;
    if (bad) ui_text(cx0, r1 + (ih - A.line_h) / 2 + A.S, cnt, 226, 130, 120);
    else ui_text(cx0, r1 + (ih - A.line_h) / 2 + A.S, cnt, cntc[0], cntc[1], cntc[2]);
    int cw = ui_text_w(cnt) + 10 * A.S;
    int bx = cx0 + cw;
    A.fb_case_x = bx;
    A.fb_case_w = 36 * A.S;
    const int *on = th->button_primary;
    const int *offc = th->button;
    const int *cb = A.find_ic ? on : offc;
    ui_rect(bx, r1, A.fb_case_w, ih, cb[0], cb[1], cb[2]);
    ui_text(bx + 7 * A.S, r1 + (ih - A.line_h) / 2 + A.S, "Aa", th->text[0], th->text[1], th->text[2]);
    A.fb_re_x = bx + A.fb_case_w + 4 * A.S;
    A.fb_re_w = 36 * A.S;
    const int *rb = A.find_regex ? on : offc;
    ui_rect(A.fb_re_x, r1, A.fb_re_w, ih, rb[0], rb[1], rb[2]);
    ui_text(A.fb_re_x + 6 * A.S, r1 + (ih - A.line_h) / 2 + A.S, ".*", th->text[0], th->text[1], th->text[2]);
    A.fb_btn_w = 30 * A.S;
    A.fb_prev_x = A.fb_re_x + A.fb_re_w + 6 * A.S;
    ui_rect(A.fb_prev_x, r1, A.fb_btn_w, ih, th->button[0], th->button[1], th->button[2]);
    ui_text(A.fb_prev_x + 10 * A.S, r1 + (ih - A.line_h) / 2 + A.S, "<", th->text[0], th->text[1], th->text[2]);
    A.fb_next_x = A.fb_prev_x + A.fb_btn_w + 4 * A.S;
    ui_rect(A.fb_next_x, r1, A.fb_btn_w, ih, th->button[0], th->button[1], th->button[2]);
    ui_text(A.fb_next_x + 10 * A.S, r1 + (ih - A.line_h) / 2 + A.S, ">", th->text[0], th->text[1], th->text[2]);

    /* close button on the right of row 1 */
    A.fb_close_x = A.W - 42 * A.S;
    ui_rect(A.fb_close_x, r1, 28 * A.S, ih, th->button[0], th->button[1], th->button[2]);
    ui_text(A.fb_close_x + 9 * A.S, r1 + (ih - A.line_h) / 2 + A.S, "x", th->text[0], th->text[1], th->text[2]);

    /* row 2: replacement field + Replace / All */
    if (A.find_replace) {
        ui_text(fx, r2 + (ih - A.line_h) / 2 + A.S, "Replace", th->muted[0], th->muted[1], th->muted[2]);
        int rfx = fx + ui_text_w("Replace") + 10 * A.S;
        int rfw = fw - (rfx - fx);
        if (rfw < 60 * A.S) rfw = 60 * A.S;
        focus = A.find_focus == 1;
        ui_rect(rfx, r2, rfw, ih, th->input_bg[0], th->input_bg[1], th->input_bg[2]);
        ui_frame(rfx, r2, rfw, ih, focus ? th->accent[0] : th->border[0], focus ? th->accent[1] : th->border[1], focus ? th->accent[2] : th->border[2]);
        ui_text(rfx + 8 * A.S, r2 + (ih - A.line_h) / 2 + A.S, A.find_r, th->text[0], th->text[1], th->text[2]);
        if (focus) {
            int cx = rfx + 8 * A.S + ui_text_w(A.find_r);
            ui_rect(cx, r2 + 4 * A.S, 2 * A.S, ih - 8 * A.S, th->cursor[0], th->cursor[1], th->cursor[2]);
        }
        int bx2 = rfx + rfw + 10 * A.S;
        A.fb_rep_x = bx2;
        A.fb_rep_w = ui_text_w("Replace") + 20 * A.S;
        ui_rect(A.fb_rep_x, r2, A.fb_rep_w, ih, th->button_primary[0], th->button_primary[1], th->button_primary[2]);
        ui_text(A.fb_rep_x + 10 * A.S, r2 + (ih - A.line_h) / 2 + A.S, "Replace", th->text[0], th->text[1], th->text[2]);
        A.fb_all_x = A.fb_rep_x + A.fb_rep_w + 8 * A.S;
        A.fb_all_w = ui_text_w("All") + 20 * A.S;
        ui_rect(A.fb_all_x, r2, A.fb_all_w, ih, th->button_primary[0], th->button_primary[1], th->button_primary[2]);
        ui_text(A.fb_all_x + 10 * A.S, r2 + (ih - A.line_h) / 2 + A.S, "All", th->text[0], th->text[1], th->text[2]);
    }
}

static void ui_draw_palette(void) {
    if (!A.pal_open) return;
    const SmooTheme *th = g_th;
    int bw = 600 * A.S;
    if (bw > A.W - 40 * A.S) bw = A.W - 40 * A.S;
    int bx = (A.W - bw) / 2;
    int by = 90 * A.S;
    int visible = 12;
    int rows = A.pal_count > visible ? visible : A.pal_count;
    int bh = (84 + rows * 26 + 12) * A.S;
    ui_frame(bx - 1, by - 1, bw + 2, bh + 2, th->border[0], th->border[1], th->border[2]);
    ui_rect(bx, by, bw, bh, th->panel_alt[0], th->panel_alt[1], th->panel_alt[2]);
    ui_rect(bx + 12 * A.S, by + 10 * A.S, bw - 24 * A.S, 30 * A.S, th->input_bg[0], th->input_bg[1], th->input_bg[2]);
    ui_frame(bx + 12 * A.S, by + 10 * A.S, bw - 24 * A.S, 30 * A.S, th->border[0], th->border[1], th->border[2]);
    ui_text(bx + 20 * A.S, by + 16 * A.S, A.pal_q[0] != '\0' ? A.pal_q : "Type a command...",
            A.pal_q[0] != '\0' ? th->text[0] : th->dim[0], A.pal_q[0] != '\0' ? th->text[1] : th->dim[1], A.pal_q[0] != '\0' ? th->text[2] : th->dim[2]);
    for (int i = 0; i < rows; i++) {
        int idx = A.pal_off + i;
        if (idx >= A.pal_count) break;
        int y = by + 48 * A.S + i * 26 * A.S;
        if (idx == A.pal_sel) ui_rect(bx + 8 * A.S, y, bw - 16 * A.S, 26 * A.S, th->sel[0], th->sel[1], th->sel[2]);
        const PalEntry *pe = &SMOO_PALETTE[A.pal_cmd[idx]];
        ui_text(bx + 20 * A.S, y + (26 * A.S - A.line_h) / 2, pe->label, th->text[0], th->text[1], th->text[2]);
        if (pe->keys[0] != '\0') {
            int kw = ui_text_w(pe->keys);
            ui_text(bx + bw - kw - 20 * A.S, y + (26 * A.S - A.line_h) / 2, pe->keys, th->muted[0], th->muted[1], th->muted[2]);
        }
    }
    if (A.pal_count == 0) ui_text(bx + 20 * A.S, by + 56 * A.S, "No matching commands", th->muted[0], th->muted[1], th->muted[2]);
    if (A.pal_count > visible) {
        char sc[32];
        snprintf(sc, sizeof sc, "%d/%d", A.pal_sel + 1, A.pal_count);
        int sw = ui_text_w(sc);
        ui_text(bx + bw - sw - 16 * A.S, by + 16 * A.S, sc, th->dim[0], th->dim[1], th->dim[2]);
    }
}

static void ui_draw_prefs(int bx, int by, int bw) {
    const SmooTheme *th = g_th;
    int bh = 300 * A.S;
    A.pref_bx = bx;
    A.pref_by = by;
    A.pref_bw = bw;
    A.pref_rh = 34 * A.S;
    A.pref_x0 = bx + bw - 150 * A.S;
    A.pref_xw = 90 * A.S;
    ui_rect(0, 0, A.W, A.H, th->bg[0], th->bg[1], th->bg[2]);
    ui_frame(bx - 1, by - 1, bw + 2, bh + 2, th->border[0], th->border[1], th->border[2]);
    ui_rect(bx, by, bw, bh, th->panel_alt[0], th->panel_alt[1], th->panel_alt[2]);
    ui_text_b(bx + 20 * A.S, by + 16 * A.S, "Preferences", th->text[0], th->text[1], th->text[2]);
    static const char *labels[6] = { "Theme", "Font size", "Tab width", "Word wrap", "Sidebar", "Restore session" };
    char vals[6][32];
    snprintf(vals[0], sizeof vals[0], "%s", g_th->name);
    snprintf(vals[1], sizeof vals[1], "%d pt", A.font_pt);
    snprintf(vals[2], sizeof vals[2], "%d", A.tab_width);
    snprintf(vals[3], sizeof vals[3], "%s", A.wrap_on ? "on" : "off");
    snprintf(vals[4], sizeof vals[4], "%s", A.sidebar_on ? "on" : "off");
    snprintf(vals[5], sizeof vals[5], "%s", A.restore_session ? "on" : "off");
    int y0 = by + 58 * A.S;
    for (int i = 0; i < 6; i++) {
        int y = y0 + i * A.pref_rh;
        if (i == A.pref_sel) {
            ui_rect(bx + 10 * A.S, y, bw - 20 * A.S, A.pref_rh - 2 * A.S, th->sel[0], th->sel[1], th->sel[2]);
        }
        int ty = y + (A.pref_rh - A.line_h) / 2;
        ui_text(bx + 24 * A.S, ty, labels[i], th->text[0], th->text[1], th->text[2]);
        int vx = A.pref_x0;
        ui_text(vx - 30 * A.S, ty, "<", th->muted[0], th->muted[1], th->muted[2]);
        int vw = ui_text_w(vals[i]);
        ui_text(vx + (A.pref_xw - vw) / 2, ty, vals[i], th->accent[0], th->accent[1], th->accent[2]);
        ui_text(vx + A.pref_xw + 12 * A.S, ty, ">", th->muted[0], th->muted[1], th->muted[2]);
    }
    ui_text(bx + 24 * A.S, by + bh - 30 * A.S, "Up/Down select   Left/Right change   Esc close", th->muted[0], th->muted[1], th->muted[2]);
}

static void ui_draw_dialog(void) {
    if (A.dlg_kind == DLG_NONE) return;
    const SmooTheme *th = g_th;
    int bw = 560 * A.S;
    if (bw > A.W - 40 * A.S) bw = A.W - 40 * A.S;
    int bx = (A.W - bw) / 2;
    if (A.dlg_kind == DLG_PREFS) {
        int bh = 300 * A.S;
        int by = A.H / 2 - bh / 2;
        ui_draw_prefs(bx, by, bw);
        return;
    }
    int bh = 180 * A.S;
    int by = A.H / 2 - bh / 2;
    ui_rect(0, 0, A.W, A.H, th->bg[0], th->bg[1], th->bg[2]);
    ui_frame(bx - 1, by - 1, bw + 2, bh + 2, th->border[0], th->border[1], th->border[2]);
    ui_rect(bx, by, bw, bh, th->panel_alt[0], th->panel_alt[1], th->panel_alt[2]);
    ui_text_b(bx + 20 * A.S, by + 16 * A.S, A.dlg_title, th->text[0], th->text[1], th->text[2]);
    if (A.dlg_kind == DLG_CONFIRM) {
        ui_text(bx + 20 * A.S, by + 52 * A.S, A.dlg_msg, th->text[0], th->text[1], th->text[2]);
        int bwn = 130 * A.S, bhn = 34 * A.S, gap = 12 * A.S;
        int bx0 = (A.W - (bwn * 3 + gap * 2)) / 2;
        int by0 = by + bh - bhn - 20 * A.S;
        ui_rect(bx0, by0, bwn, bhn, th->button_primary[0], th->button_primary[1], th->button_primary[2]);
        ui_text(bx0 + 28 * A.S, by0 + (bhn - A.line_h) / 2, "Save", 240, 244, 252);
        ui_rect(bx0 + bwn + gap, by0, bwn, bhn, th->button_danger[0], th->button_danger[1], th->button_danger[2]);
        ui_text(bx0 + bwn + gap + 24 * A.S, by0 + (bhn - A.line_h) / 2, "Discard", 240, 244, 252);
        ui_rect(bx0 + 2 * (bwn + gap), by0, bwn, bhn, th->button[0], th->button[1], th->button[2]);
        ui_text(bx0 + 2 * (bwn + gap) + 24 * A.S, by0 + (bhn - A.line_h) / 2, "Cancel", th->text[0], th->text[1], th->text[2]);
        ui_text(bx0, by0 - 20 * A.S, "Enter save   D discard   Esc cancel", th->muted[0], th->muted[1], th->muted[2]);
    } else {
        ui_text(bx + 20 * A.S, by + 56 * A.S, A.dlg_input, th->text[0], th->text[1], th->text[2]);
        int cx = bx + 20 * A.S + ui_text_w(A.dlg_input);
        ui_rect(cx, by + 54 * A.S, 2 * A.S, A.line_h, th->cursor[0], th->cursor[1], th->cursor[2]);
        ui_rect(bx + 20 * A.S, by + 56 * A.S + A.line_h + 2 * A.S, bw - 40 * A.S, 1, th->border[0], th->border[1], th->border[2]);
        ui_text(bx + 20 * A.S, by + bh - 32 * A.S, "Enter confirm   Esc cancel", th->muted[0], th->muted[1], th->muted[2]);
    }
}

/* ----------------------------------------------------------------- loop */

static void ui_draw(void) {
    ui_layout();
    ui_rows_build();
    if (A.tree_dirty) ui_tree_build();

    ui_rect(0, 0, A.W, A.H, g_th->bg[0], g_th->bg[1], g_th->bg[2]);
    ui_draw_sidebar();
    ui_draw_editor();
    ui_draw_tabbar();
    /* a thin separator under the tab bar */
    ui_rect(0, A.tabbar_h - 1, A.W, 1, g_th->border[0], g_th->border[1], g_th->border[2]);
    ui_draw_findbar();
    ui_draw_status();
    ui_draw_palette();
    ui_draw_dialog();
}

static void ui_update_title(void) {
    static char last[512];
    char title[512];
    SmooTab *t = ui_tab();
    if (t == NULL) snprintf(title, sizeof title, "smoo");
    else snprintf(title, sizeof title, "%s%s - smoo", ui_tab_name(t), ui_tab_dirty(t) ? " *" : "");
    if (strcmp(last, title) != 0) {
        snprintf(last, sizeof last, "%s", title);
        SDL_SetWindowTitle(A.window, title);
    }
}

static void ui_apply_events(void) {
    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
        switch (ev.type) {
            case SDL_EVENT_QUIT:
                ui_request_quit();
                break;
            case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
                ui_request_quit();
                break;
            case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
            case SDL_EVENT_WINDOW_RESIZED: {
                int w = 0, h = 0;
                SDL_GetWindowSizeInPixels(A.window, &w, &h);
                if (w > 0 && h > 0) {
                    A.W = w;
                    A.H = h;
                    int lw = 0;
                    SDL_GetWindowSize(A.window, &lw, NULL);
                    if (lw > 0 && w / lw != A.S) {
                        /* moved displays: rebuild font at the new scale */
                        int old_pt = A.font_pt;
                        A.S = w / lw;
                        ui_font_load(old_pt);
                    }
                }
                break;
            }
            case SDL_EVENT_TEXT_INPUT:
                ui_text_input(ev.text.text);
                break;
            case SDL_EVENT_KEY_DOWN:
                ui_handle_key(&ev.key);
                break;
            case SDL_EVENT_MOUSE_BUTTON_DOWN:
                if (ev.button.button == SDL_BUTTON_LEFT) {
                    /* SDL reports pointer positions in window points; the
                     * editor lays out in device pixels. */
                    ui_handle_mouse_down((int)(ev.button.x * (float)A.S), (int)(ev.button.y * (float)A.S), (int)ev.button.clicks);
                }
                break;
            case SDL_EVENT_MOUSE_BUTTON_UP:
                A.drag = 0;
                if (A.tab_drag >= 0) {
                    if (A.tab_drag_moved) {
                        int to = 0;
                        for (int i = 0; i < A.ntab; i++) {
                            if (A.tab_drag_cur >= A.tab_x[i] + A.tab_w[i] / 2) to = i;
                        }
                        if (to > A.ntab - 1) to = A.ntab - 1;
                        ui_tab_move(A.tab_drag, to);
                    }
                    A.tab_drag = -1;
                    A.tab_drag_moved = 0;
                }
                break;
            case SDL_EVENT_MOUSE_MOTION:
                if (A.tab_drag >= 0) {
                    int mx = (int)(ev.motion.x * (float)A.S);
                    A.tab_drag_cur = mx;
                    if (mx - A.tab_drag_x > 6 * A.S || A.tab_drag_x - mx > 6 * A.S) A.tab_drag_moved = 1;
                }
                if (A.drag && A.dlg_kind == DLG_NONE && !A.pal_open && !A.find_open) {
                    SmooTab *t = ui_tab();
                    if (t != NULL) {
                        int mx = (int)(ev.motion.x * (float)A.S);
                        int my = (int)(ev.motion.y * (float)A.S);
                        int row = (my - A.ed_y) / A.line_h;
                        int col = (mx - A.ed_x) / A.cell_w;
                        if (row < 0) row = 0;
                        if (row >= g_nrows) row = g_nrows - 1;
                        if (row >= 0) {
                            const VisRow *r = &g_rows[row];
                            if (col < 0) col = 0;
                            if (col > r->cols) col = r->cols;
                            uint32_t bo = ui_col_to_byte(r->text, r->tlen, col);
                            uint32_t pos = r->ls + r->off0 + bo;
                            if (pos > t->doc->total_len) pos = t->doc->total_len;
                            t->cursor = pos;
                        }
                    }
                }
                break;
            case SDL_EVENT_MOUSE_WHEEL: {
                int dy = (int)(ev.wheel.y * (ev.wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -1.0f : 1.0f));
                if (dy != 0) ui_scroll_rows(-dy * 3);
                break;
            }
            default:
                break;
        }
    }
}

/* SDL's macOS window menu turns Cmd+W into a close request + quit event.
 * smoo owns Cmd+W (close tab), so swallow the close/quit pair that arrives
 * right after a Cmd+W key press; a real window-close (red button) or Cmd+Q
 * still comes through. */
static Uint64 g_swallow_close_until = 0;

static bool smoo_event_filter(void *userdata, SDL_Event *ev) {
    (void)userdata;
    if (ev->type == SDL_EVENT_KEY_DOWN && ev->key.key == SDLK_W && (ev->key.mod & SDL_KMOD_GUI) != 0) {
        g_swallow_close_until = SDL_GetTicks() + 250;
    }
    if (ev->type == SDL_EVENT_WINDOW_CLOSE_REQUESTED || ev->type == SDL_EVENT_QUIT) {
        if (SDL_GetTicks() < g_swallow_close_until) return false;
    }
    return true;
}

static int ui_capture_png(const char *path) {
    SDL_Surface *surf = SDL_RenderReadPixels(A.renderer, NULL);
    if (surf == NULL) return 0;
    int w = surf->w;
    int h = surf->h;
    CPLUS_NULLABLE unsigned char *rgba = (CPLUS_NULLABLE unsigned char *)malloc((size_t)w * (size_t)h * 4);
    if (rgba == NULL) {
        SDL_DestroySurface(surf);
        return 0;
    }
    int ok = SDL_ConvertPixels(w, h, surf->format, surf->pixels, surf->pitch, SDL_PIXELFORMAT_RGBA32, rgba, w * 4) ? 1 : 0;
    if (ok) ok = smoo_write_png(path, w, h, rgba);
    free(rgba);
    SDL_DestroySurface(surf);
    return ok;
}

static void ui_setup_scene(void) {
    const char *sc = A.shot_active ? g_shot_scene : "";
    if (sc[0] == '\0') return;
    if (strcmp(sc, "light") == 0) ui_set_theme(1);
    else if (strcmp(sc, "contrast") == 0) ui_set_theme(2);
    if (strcmp(sc, "find") == 0 || strcmp(sc, "replace") == 0) {
        A.find_open = 1;
        A.find_replace = strcmp(sc, "replace") == 0;
        A.find_focus = 0;
        A.find_have = 0;
        A.find_regex = 0;
        snprintf(A.find_q, sizeof A.find_q, "%s", "piece");
        if (A.find_replace) snprintf(A.find_r, sizeof A.find_r, "%s", "chunk");
        ui_find_refresh(0);
    } else if (strcmp(sc, "regex") == 0) {
        A.find_open = 1;
        A.find_replace = 1;
        A.find_focus = 0;
        A.find_have = 0;
        A.find_regex = 1;
        snprintf(A.find_q, sizeof A.find_q, "%s", "[0-9]+");
        snprintf(A.find_r, sizeof A.find_r, "%s", "#");
        ui_find_refresh(0);
    } else if (strcmp(sc, "palette") == 0) {
        A.pal_open = 1;
        snprintf(A.pal_q, sizeof A.pal_q, "%s", "line");
        A.pal_sel = 0;
        A.pal_off = 0;
        ui_palette_refresh();
    } else if (strcmp(sc, "palette-all") == 0) {
        A.pal_open = 1;
        A.pal_q[0] = '\0';
        A.pal_sel = 0;
        A.pal_off = 0;
        ui_palette_refresh();
    } else if (strcmp(sc, "prefs") == 0) {
        A.dlg_kind = DLG_PREFS;
        A.pref_sel = 0;
    } else if (strcmp(sc, "confirm") == 0) {
        SmooTab *t = ui_tab();
        if (t != NULL) {
            smoo_insert(t->doc, t->doc->total_len, " ", 1);
            ui_hl_invalidate(t, 0);
            if (A.ntab > 1) ui_request_close_tab(A.cur);
            else ui_request_quit();
        }
    }
}

void smoo_run_gui(CPLUS_NULLABLE const char *path, CPLUS_NULLABLE const char *folder) {
    memset(&A, 0, sizeof A);
    A.font_pt = 15;
    A.wrap_on = 1;
    A.sidebar_on = 1;
    A.tab_width = 4;
    A.restore_session = 1;
    A.find_ic = 1;
    A.cur = -1;
    A.hover_row = -1;
    A.tab_drag = -1;
    A.tree_dirty = 1;

    if (!SDL_Init(SDL_INIT_VIDEO)) {
        fprintf(stderr, "smoo: SDL_Init failed: %s\n", SDL_GetError());
        return;
    }
    A.window = SDL_CreateWindow("smoo", 1280, 820, SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if (A.window == NULL) {
        fprintf(stderr, "smoo: window failed: %s\n", SDL_GetError());
        SDL_Quit();
        return;
    }
    if (g_shot_out[0] != '\0') SDL_SetHint(SDL_HINT_RENDER_DRIVER, "software");
    A.renderer = SDL_CreateRenderer(A.window, NULL);
    if (A.renderer == NULL) {
        fprintf(stderr, "smoo: renderer failed: %s\n", SDL_GetError());
        SDL_DestroyWindow(A.window);
        SDL_Quit();
        return;
    }
    {
        int lw = 0, lh = 0;
        SDL_GetWindowSize(A.window, &lw, &lh);
        SDL_GetWindowSizeInPixels(A.window, &A.W, &A.H);
        A.S = lw > 0 ? A.W / lw : 1;
        if (A.S < 1) A.S = 1;
    }
    SDL_SetEventFilter(smoo_event_filter, NULL);
    SmooSettings saved;
    ui_load_settings(&saved);
    ui_font_load(A.font_pt);
    SDL_StartTextInput(A.window);
    ui_recent_refresh();

    int had_cli = 0;
    if (folder != NULL && folder[0] != '\0') {
        ui_set_workspace(folder);
        had_cli = 1;
    }
    if (path != NULL && path[0] != '\0') {
        if (smoo_path_is_dir(path)) ui_set_workspace(path);
        else ui_open_path(path, 0);
        had_cli = 1;
    }
    for (int k = 0; k < g_shot_nfiles; k++) {
        if (g_shot_files[k][0] != '\0' && !smoo_path_is_dir(g_shot_files[k])) ui_open_path(g_shot_files[k], 0);
    }
    if (g_shot_out[0] != '\0') {
        snprintf(A.shot_path, sizeof A.shot_path, "%s", g_shot_out);
        A.shot_active = 1;
    }
    if (!had_cli && g_shot_out[0] == '\0' && A.restore_session) {
        if (saved.workspace[0] != '\0' && smoo_path_is_dir(saved.workspace)) ui_set_workspace(saved.workspace);
        for (int i = 0; i < saved.nsession; i++) {
            if (saved.session[i][0] != '\0' && access(saved.session[i], R_OK) == 0) ui_open_path(saved.session[i], 1);
        }
        if (A.ntab > 0 && saved.active_tab >= 0 && saved.active_tab < A.ntab) A.cur = saved.active_tab;
    }
    if (A.ntab == 0) ui_new_tab();
    ui_setup_scene();
    ui_layout();
    ui_rows_build();
    ui_scroll_to_cursor();

    int running = 1;
    int shot_wait = A.shot_active ? 3 : -1;
    while (running) {
        ui_apply_events();
        /* typing bursts end after an idle gap */
        SmooTab *t = ui_tab();
        if (t != NULL && t->typing && t->last_type > 0.0 && ui_now() - t->last_type > 0.7) ui_typing_end(t);
        ui_draw();
        ui_update_title();
        SDL_RenderPresent(A.renderer);
        if (shot_wait > 0) {
            shot_wait--;
        } else if (shot_wait == 0) {
            if (ui_capture_png(A.shot_path)) printf("SCREENSHOT %s %dx%d\n", A.shot_path, A.W, A.H);
            else fprintf(stderr, "smoo: screenshot failed: %s\n", SDL_GetError());
            fflush(stdout);
            A.quit_after_save = 1;
            shot_wait = -1;
        }
        if (A.quit_after_save) running = 0;
        SDL_Delay(8);
    }
    if (!A.shot_active) ui_save_settings();
    for (int i = 0; i < A.ntab; i++) ui_tab_free(&A.tabs[i]);
    ui_font_free();
    SDL_StopTextInput(A.window);
    SDL_DestroyRenderer(A.renderer);
    SDL_DestroyWindow(A.window);
    SDL_Quit();
}
