/* cedit: a FullBleed-style Markdown editor in modern C+.
 *
 * Real SDL3 window with three view modes (source, split, preview), live
 * Markdown syntax highlighting, a rendered preview, find and replace with
 * match-case, a heading outline, dark/light themes, slash commands on an
 * empty line, and HTML export.  The headless proof mode (--proof) drives the
 * same editing and action functions as the window and prints a single
 * machine-readable CEDIT_PROOF line.
 *
 * Build:  bash apps/cedit/build.sh  (produces apps/cedit/bin/cedit)
 * Run:    apps/cedit/bin/cedit [file.md]
 */
#include <SDL3/SDL.h>
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cedit_text.hp"
#include "cedit_md.hp"
#include "cedit_hl.hp"

#define LOG_W 720
#define LOG_H 460
#define WIN_SCALE 2.0f
#define TOPBAR_H 30
#define STATUSBAR_H 20
#define FIND_H 24
#define LINE_H 11
#define CHAR_W 8
#define CHAR_H 8
#define SIDEBAR_W 128
#define PAD 10
#define PSTYLE_HEAD 32
#define PSTYLE_QUOTE 64
#define PSTYLE_DIM 128

/* ---- colours and themes -------------------------------------------------- */

typedef struct Color {
    unsigned char r, g, b;
} Color;

typedef struct Theme {
    Color bg, panel, panel2, border, text, strong, italic, muted, accent;
    Color heading, code_bg, code_fg, sel, cursor, curline, line_num;
    Color button, button_hot, button_active, button_text;
    Color link, quote_bar, hl_comment, hl_string, hl_number, hl_keyword;
    Color alert_note, alert_tip, alert_important, alert_warning, alert_caution;
    Color shadow;
} Theme;

static Color rgb(unsigned char r, unsigned char g, unsigned char b) {
    Color c;
    c.r = r;
    c.g = g;
    c.b = b;
    return c;
}

static Theme theme_for(int light) {
    Theme t;
    if (!light) {
        t.bg = rgb(14, 17, 23);
        t.panel = rgb(20, 25, 35);
        t.panel2 = rgb(25, 32, 44);
        t.border = rgb(38, 48, 64);
        t.text = rgb(215, 224, 234);
        t.strong = rgb(240, 245, 250);
        t.italic = rgb(190, 205, 224);
        t.muted = rgb(120, 136, 158);
        t.accent = rgb(92, 200, 255);
        t.heading = rgb(123, 220, 255);
        t.code_bg = rgb(23, 31, 43);
        t.code_fg = rgb(240, 201, 135);
        t.sel = rgb(45, 90, 138);
        t.cursor = rgb(92, 200, 255);
        t.curline = rgb(22, 29, 41);
        t.line_num = rgb(78, 93, 115);
        t.button = rgb(30, 39, 54);
        t.button_hot = rgb(38, 50, 70);
        t.button_active = rgb(37, 99, 170);
        t.button_text = rgb(225, 233, 244);
        t.link = rgb(108, 182, 255);
        t.quote_bar = rgb(92, 200, 255);
        t.hl_comment = rgb(104, 122, 148);
        t.hl_string = rgb(152, 195, 121);
        t.hl_number = rgb(247, 165, 90);
        t.hl_keyword = rgb(198, 146, 234);
        t.alert_note = rgb(90, 169, 255);
        t.alert_tip = rgb(78, 201, 160);
        t.alert_important = rgb(199, 146, 234);
        t.alert_warning = rgb(230, 180, 80);
        t.alert_caution = rgb(240, 113, 120);
        t.shadow = rgb(8, 10, 15);
    } else {
        t.bg = rgb(251, 250, 247);
        t.panel = rgb(241, 237, 230);
        t.panel2 = rgb(233, 228, 219);
        t.border = rgb(216, 208, 195);
        t.text = rgb(35, 40, 47);
        t.strong = rgb(15, 20, 26);
        t.italic = rgb(63, 70, 80);
        t.muted = rgb(108, 117, 128);
        t.accent = rgb(9, 105, 218);
        t.heading = rgb(9, 105, 218);
        t.code_bg = rgb(243, 239, 232);
        t.code_fg = rgb(162, 87, 26);
        t.sel = rgb(184, 214, 250);
        t.cursor = rgb(9, 105, 218);
        t.curline = rgb(244, 240, 233);
        t.line_num = rgb(160, 152, 138);
        t.button = rgb(233, 227, 216);
        t.button_hot = rgb(222, 214, 200);
        t.button_active = rgb(9, 105, 218);
        t.button_text = rgb(35, 40, 47);
        t.link = rgb(9, 105, 218);
        t.quote_bar = rgb(9, 105, 218);
        t.hl_comment = rgb(139, 149, 162);
        t.hl_string = rgb(76, 128, 56);
        t.hl_number = rgb(176, 96, 26);
        t.hl_keyword = rgb(130, 71, 167);
        t.alert_note = rgb(9, 105, 218);
        t.alert_tip = rgb(24, 128, 96);
        t.alert_important = rgb(130, 71, 167);
        t.alert_warning = rgb(164, 112, 16);
        t.alert_caution = rgb(190, 64, 72);
        t.shadow = rgb(200, 192, 180);
    }
    return t;
}

/* ---- editor state -------------------------------------------------------- */

enum {
    ACT_NONE = 0,
    ACT_TOGGLE_SPLIT,
    ACT_MODE_SOURCE,
    ACT_MODE_SPLIT,
    ACT_MODE_PREVIEW,
    ACT_TOGGLE_THEME,
    ACT_TOGGLE_OUTLINE,
    ACT_FIND,
    ACT_REPLACE,
    ACT_EXPORT,
    ACT_SAVE,
    ACT_UNDO,
    ACT_REDO
};

typedef struct Rect {
    int x, y, w, h;
} Rect;

typedef struct SlashCmd {
    const char *label;
    const char *insert;
} SlashCmd;

static const SlashCmd SLASH_CMDS[] = {
    {"Heading 1", "# "},
    {"Heading 2", "## "},
    {"Heading 3", "### "},
    {"Bullet list", "- "},
    {"Numbered list", "1. "},
    {"Task list", "- [ ] "},
    {"Code block", "```\n"},
    {"Quote", "> "},
    {"Note alert", "> [!NOTE]\n> "},
    {"Table", "| Column 1 | Column 2 |\n| --- | --- |\n| Cell | Cell |\n"},
    {"Horizontal rule", "---\n"},
};
#define SLASH_COUNT ((int)(sizeof(SLASH_CMDS) / sizeof(SLASH_CMDS[0])))

typedef struct Editor {
    CeditDoc doc;
    MdDoc md;
    int rev;
    int md_rev;
    char path[600];
    char title[200];
    char export_path[600];
    int mode;      /* 0 source, 1 split, 2 preview */
    int theme;     /* 0 dark, 1 light */
    int sidebar;
    int sidebar_scroll;
    int src_top;
    int src_hscroll;
    int preview_scroll;
    int preview_content_h;
    int focus;     /* 0 source, 1 preview */
    int find_open;
    int find_field; /* 0 query, 1 replace */
    char find_query[128];
    int find_query_len;
    char find_repl[128];
    int find_repl_len;
    int match_case;
    int find_hits;
    char message[200];
    int message_ticks;
    int slash_open;
    int slash_pos;
    char slash_query[40];
    int slash_len;
    int slash_sel;
    int dragging;
    int button_down;
    int quit;
    int frames;
    Theme th;
} Editor;

typedef struct Layout {
    Rect topbar;
    Rect content;
    Rect sidebar;
    Rect source;
    Rect preview;
    Rect findbar;
    Rect statusbar;
    Rect mode_btn[3];
    Rect btn_outline;
    Rect btn_theme;
    Rect btn_export;
    Rect btn_save;
    Rect find_query;
    Rect find_repl;
    Rect find_case;
    Rect find_next;
    Rect find_repall;
    Rect find_close;
    int gutter;
    int editable;
} Layout;

/* ---- small SDL helpers --------------------------------------------------- */

static void set_color(SDL_Renderer *r, Color c) {
    SDL_SetRenderDrawColor(r, c.r, c.g, c.b, 255);
}

static void fill_rect(SDL_Renderer *r, int x, int y, int w, int h, Color c) {
    SDL_FRect fr;
    if (w <= 0 || h <= 0)
        return;
    fr.x = (float)x;
    fr.y = (float)y;
    fr.w = (float)w;
    fr.h = (float)h;
    set_color(r, c);
    SDL_RenderFillRect(r, &fr);
}

static void frame_rect(SDL_Renderer *r, int x, int y, int w, int h, Color c) {
    SDL_FRect fr;
    if (w <= 0 || h <= 0)
        return;
    fr.x = (float)x;
    fr.y = (float)y;
    fr.w = (float)w;
    fr.h = (float)h;
    set_color(r, c);
    SDL_RenderRect(r, &fr);
}

static void line_rect(SDL_Renderer *r, int x, int y, int w, Color c) {
    fill_rect(r, x, y, w, 1, c);
}

static void text_n(SDL_Renderer *r, int x, int y, const char *s, int len,
                   Color c) {
    char buf[512];
    if (s == (const char *)0 || len <= 0)
        return;
    if (len > 511)
        len = 511;
    memcpy(buf, s, (size_t)len);
    buf[len] = '\0';
    set_color(r, c);
    SDL_RenderDebugText(r, (float)x, (float)y, buf);
}

static void text_bold_n(SDL_Renderer *r, int x, int y, const char *s, int len,
                        Color c) {
    text_n(r, x, y, s, len, c);
    text_n(r, x + 1, y, s, len, c);
}

static void text_str(SDL_Renderer *r, int x, int y, const char *s, Color c) {
    if (s == (const char *)0)
        return;
    set_color(r, c);
    SDL_RenderDebugText(r, (float)x, (float)y, s);
}

static void text_bold(SDL_Renderer *r, int x, int y, const char *s, Color c) {
    text_str(r, x, y, s, c);
    text_str(r, x + 1, y, s, c);
}

static int hit(Rect a, int x, int y) {
    return x >= a.x && y >= a.y && x < a.x + a.w && y < a.y + a.h;
}

static int text_width(const char *s) {
    return s == (const char *)0 ? 0 : (int)strlen(s) * CHAR_W;
}

/* ---- editor lifecycle ---------------------------------------------------- */

static void editor_flash(Editor *ed, const char *msg) {
    if (msg == (const char *)0)
        return;
    snprintf(ed->message, sizeof(ed->message), "%s", msg);
    ed->message_ticks = 240;
}

static void editor_set_path(Editor *ed, const char *path) {
    const char *base;
    size_t n;
    snprintf(ed->path, sizeof(ed->path), "%s", path);
    base = strrchr(path, '/');
    base = base != (const char *)0 ? base + 1 : path;
    snprintf(ed->title, sizeof(ed->title), "%s", base);
    n = strlen(path);
    if (n > 3u && strcmp(path + n - 3u, ".md") == 0 && n < sizeof(ed->export_path) - 2u) {
        memcpy(ed->export_path, path, n - 3u);
        ed->export_path[n - 3u] = '.';
        ed->export_path[n - 2u] = 'h';
        ed->export_path[n - 1u] = 't';
        ed->export_path[n] = 'm';
        ed->export_path[n + 1u] = 'l';
        ed->export_path[n + 2u] = '\0';
    } else {
        snprintf(ed->export_path, sizeof(ed->export_path), "cedit-export.html");
    }
}

static void editor_init(Editor *ed) {
    cd_init(&ed->doc);
    md_init(&ed->md);
    ed->rev = 0;
    ed->md_rev = -1;
    ed->path[0] = '\0';
    snprintf(ed->title, sizeof(ed->title), "Untitled");
    snprintf(ed->export_path, sizeof(ed->export_path), "cedit-export.html");
    ed->mode = 1;
    ed->theme = 0;
    ed->sidebar = 1;
    ed->sidebar_scroll = 0;
    ed->src_top = 0;
    ed->src_hscroll = 0;
    ed->preview_scroll = 0;
    ed->preview_content_h = 0;
    ed->focus = 0;
    ed->find_open = 0;
    ed->find_field = 0;
    ed->find_query[0] = '\0';
    ed->find_query_len = 0;
    ed->find_repl[0] = '\0';
    ed->find_repl_len = 0;
    ed->match_case = 1;
    ed->find_hits = 0;
    ed->message[0] = '\0';
    ed->message_ticks = 0;
    ed->slash_open = 0;
    ed->slash_pos = 0;
    ed->slash_query[0] = '\0';
    ed->slash_len = 0;
    ed->slash_sel = 0;
    ed->dragging = 0;
    ed->button_down = 0;
    ed->quit = 0;
    ed->frames = 0;
    ed->th = theme_for(0);
}

static void editor_drop(Editor *ed) {
    cd_drop(&ed->doc);
    md_drop(&ed->md);
}

static void editor_touch(Editor *ed) {
    ed->rev++;
}

static void editor_parse(Editor *ed) {
    if (ed->md_rev == ed->rev)
        return;
    md_parse(&ed->md, cedit_doc_data(&ed->doc), cedit_doc_len(&ed->doc));
    ed->md_rev = ed->rev;
}

static int editor_open(Editor *ed, const char *path) {
    if (cd_load_file(&ed->doc, path) != 0)
        return 0;
    editor_set_path(ed, path);
    ed->src_top = 0;
    ed->src_hscroll = 0;
    ed->preview_scroll = 0;
    editor_touch(ed);
    editor_parse(ed);
    return 1;
}

static int editor_save(Editor *ed) {
    const char *path = ed->path[0] != '\0' ? ed->path : "untitled.md";
    if (cd_save_file(&ed->doc, path) != 0) {
        editor_flash(ed, "Save failed");
        return 0;
    }
    ed->doc.dirty = 0;
    editor_flash(ed, "Saved");
    return 1;
}

static int write_whole_file(const char *path, const char *data, size_t len) {
    FILE *fp = fopen(path, "wb");
    size_t wrote;
    int ok = 1;
    if (fp == (FILE *)0)
        return 0;
    wrote = len == 0u ? 0u : fwrite(data, 1u, len, fp);
    if (wrote != len)
        ok = 0;
    if (fclose(fp) != 0)
        ok = 0;
    return ok;
}

static int editor_export_to(Editor *ed, const char *override_path) {
    CeditBuf html;
    const char *path = override_path != (const char *)0 &&
                               override_path[0] != '\0'
                           ? override_path
                           : ed->export_path;
    int ok;
    editor_parse(ed);
    cb_init(&html);
    md_write_html_document(&ed->md, ed->title, ed->theme == 0, &html);
    ok = write_whole_file(path, html.data, html.len);
    cb_free(&html);
    if (ok)
        editor_flash(ed, "Exported HTML");
    else
        editor_flash(ed, "Export failed");
    return ok;
}

/* ---- layout -------------------------------------------------------------- */

static void compute_layout(Editor *ed, Layout *L) {
    int content_bottom;
    int px;
    int pw;
    memset(L, 0, sizeof(*L));
    L->topbar.x = 0;
    L->topbar.y = 0;
    L->topbar.w = LOG_W;
    L->topbar.h = TOPBAR_H;
    L->statusbar.x = 0;
    L->statusbar.y = LOG_H - STATUSBAR_H;
    L->statusbar.w = LOG_W;
    L->statusbar.h = STATUSBAR_H;
    content_bottom = LOG_H - STATUSBAR_H - (ed->find_open ? FIND_H + 2 : 0);
    L->content.x = 0;
    L->content.y = TOPBAR_H;
    L->content.w = LOG_W;
    L->content.h = content_bottom - TOPBAR_H;
    if (ed->sidebar) {
        L->sidebar.x = 0;
        L->sidebar.y = TOPBAR_H;
        L->sidebar.w = SIDEBAR_W;
        L->sidebar.h = L->content.h;
        px = SIDEBAR_W + 6;
    } else {
        px = 6;
    }
    pw = LOG_W - px - 6;
    if (ed->mode == 1) {
        int left_w = (pw - 6) / 2;
        L->source.x = px;
        L->source.y = TOPBAR_H;
        L->source.w = left_w;
        L->source.h = L->content.h;
        L->preview.x = px + left_w + 6;
        L->preview.y = TOPBAR_H;
        L->preview.w = pw - left_w - 6;
        L->preview.h = L->content.h;
    } else if (ed->mode == 0) {
        L->source.x = px;
        L->source.y = TOPBAR_H;
        L->source.w = pw;
        L->source.h = L->content.h;
    } else {
        L->preview.x = px;
        L->preview.y = TOPBAR_H;
        L->preview.w = pw;
        L->preview.h = L->content.h;
    }
    {
        int lines = cd_line_count(&ed->doc);
        int digits = 1;
        int n = lines;
        while (n >= 10) {
            digits++;
            n /= 10;
        }
        L->gutter = 8 + digits * CHAR_W + 8;
    }
    L->editable = ed->mode != 2;
    /* Top bar controls. */
    L->mode_btn[0] = (Rect){226, 6, 54, 18};
    L->mode_btn[1] = (Rect){282, 6, 48, 18};
    L->mode_btn[2] = (Rect){332, 6, 56, 18};
    L->btn_outline = (Rect){LOG_W - 246, 6, 66, 18};
    L->btn_theme = (Rect){LOG_W - 176, 6, 48, 18};
    L->btn_export = (Rect){LOG_W - 124, 6, 58, 18};
    L->btn_save = (Rect){LOG_W - 62, 6, 52, 18};
    /* Find bar sits above the status bar. */
    {
        int fy = LOG_H - STATUSBAR_H - FIND_H - 2;
        L->findbar = (Rect){0, fy, LOG_W, FIND_H + 2};
        L->find_query = (Rect){.x = 44, .y = fy + 2, .w = 170, .h = 20};
        L->find_repl = (Rect){.x = 290, .y = fy + 2, .w = 150, .h = 20};
        L->find_case = (Rect){.x = 448, .y = fy + 2, .w = 86, .h = 20};
        L->find_next = (Rect){.x = 540, .y = fy + 2, .w = 52, .h = 20};
        L->find_repall = (Rect){.x = 596, .y = fy + 2, .w = 78, .h = 20};
        L->find_close = (Rect){.x = 680, .y = fy + 2, .w = 24, .h = 20};
    }
}

static void ensure_cursor_visible(Editor *ed, Layout *L) {
    int visible = L->source.h / LINE_H - 1;
    int cline = (int)cd_line_of(&ed->doc, ed->doc.cursor);
    int ccol = (int)cd_col_of(&ed->doc, ed->doc.cursor);
    int vcols;
    if (labs(L->source.h) < 1)
        return;
    if (visible < 1)
        visible = 1;
    if (cline < ed->src_top)
        ed->src_top = cline;
    if (cline >= ed->src_top + visible)
        ed->src_top = cline - visible + 1;
    if (ed->src_top < 0)
        ed->src_top = 0;
    vcols = (L->source.w - L->gutter) / CHAR_W - 1;
    if (vcols < 4)
        vcols = 4;
    if (ccol < ed->src_hscroll)
        ed->src_hscroll = ccol;
    if (ccol >= ed->src_hscroll + vcols)
        ed->src_hscroll = ccol - vcols + 1;
    if (ed->src_hscroll < 0)
        ed->src_hscroll = 0;
}

/* ---- source pane --------------------------------------------------------- */

typedef struct HlState {
    int state; /* 0 normal, 1 in code, 2 fence marker line */
    char fence_ch;
    size_t fence_run;
    size_t lang_off;
    size_t lang_len;
    size_t line_start;
} HlState;

/* Walk to a line, tracking fence state so each visible row can be coloured
 * without a full-document highlight pass. */
static HlState hl_state_for_line(const CeditDoc *doc, int target) {
    HlState st;
    const char *d = cedit_doc_data(doc);
    size_t len = cedit_doc_len(doc);
    size_t pos = 0;
    int line = 0;
    char c = 0;
    size_t run = 0;
    size_t info = 0;
    memset(&st, 0, sizeof(st));
    while (line < target && pos <= len) {
        size_t le = pos;
        while (le < len && d[le] != '\n')
            le++;
        if (md_fence_of(d, pos, le, &c, &run, &info)) {
            if (st.state == 0) {
                st.state = 1;
                st.fence_ch = c;
                st.fence_run = run;
                st.lang_off = info;
                st.lang_len = md_trim_right(d, info, le) - info;
            } else if (c == st.fence_ch && run >= st.fence_run) {
                st.state = 0;
                st.lang_off = 0;
                st.lang_len = 0;
            }
        }
        pos = le < len ? le + 1u : le + 1u;
        line++;
    }
    if (pos > len)
        pos = len;
    st.line_start = pos;
    if (st.state == 0 || st.state == 1) {
        size_t le = pos;
        while (le < len && d[le] != '\n')
            le++;
        if (md_fence_of(d, pos, le, &c, &run, &info)) {
            if (st.state == 0 || (c == st.fence_ch && run >= st.fence_run)) {
                st.state = 2;
                if (st.state == 0) {
                    st.lang_off = info;
                    st.lang_len = md_trim_right(d, info, le) - info;
                }
            }
        }
    }
    return st;
}

static Color hl_color(const Theme *th, int style) {
    switch (style) {
        case HL_MARK: return th->muted;
        case HL_HEAD: return th->heading;
        case HL_BOLD: return th->strong;
        case HL_ITALIC: return th->italic;
        case HL_STRIKE: return th->muted;
        case HL_CODE: return th->code_fg;
        case HL_COMMENT: return th->hl_comment;
        case HL_STRING: return th->hl_string;
        case HL_NUMBER: return th->hl_number;
        case HL_KEYWORD: return th->hl_keyword;
        case HL_LINK: return th->link;
        default: return th->text;
    }
}

static int col_for_byte(const char *data, size_t line_start, size_t pos) {
    size_t i;
    int col = 0;
    if (pos <= line_start)
        return 0;
    for (i = line_start; i < pos; i++) {
        if ((((unsigned char)data[i]) & 0xc0u) != 0x80u)
            col++;
    }
    return col;
}

static void draw_source(Editor *ed, SDL_Renderer *r, Layout *L) {
    Theme *th = &ed->th;
    CeditDoc *doc = &ed->doc;
    int visible = L->source.h / LINE_H;
    int gutter = L->gutter;
    int text_x = L->source.x + gutter - ed->src_hscroll * CHAR_W;
    int text_y = L->source.y + 3;
    int cursor_line = (int)cd_line_of(doc, doc->cursor);
    int cursor_col = (int)cd_col_of(doc, doc->cursor);
    size_t sel_a = cd_sel_start(doc);
    size_t sel_b = cd_sel_end(doc);
    int row;
    size_t pos;
    SDL_Rect clip;
    int step;
    if (visible < 1)
        return;
    clip.x = L->source.x;
    clip.y = L->source.y;
    clip.w = L->source.w;
    clip.h = L->source.h;
    SDL_SetRenderClipRect(r, &clip);
    fill_rect(r, L->source.x, L->source.y, L->source.w, L->source.h, th->bg);
    frame_rect(r, L->source.x, L->source.y, L->source.w, L->source.h,
               th->border);
    pos = 0;
    for (step = 0; step < ed->src_top && pos < cedit_doc_len(doc); step++) {
        while (pos < cedit_doc_len(doc) && cedit_doc_data(doc)[pos] != '\n')
            pos++;
        if (pos < cedit_doc_len(doc))
            pos++;
    }
    for (row = 0; row < visible; row++) {
        int li = ed->src_top + row;
        size_t ls = pos;
        size_t le = ls;
        int y = text_y + row * LINE_H;
        HlState st;
        HlSeg segs[HL_MAX_SEGS];
        int nsegs = 0;
        int i;
        if (li >= cd_line_count(doc) || ls > cedit_doc_len(doc))
            break;
        while (le < cedit_doc_len(doc) && cedit_doc_data(doc)[le] != '\n')
            le++;
        if (li == cursor_line) {
            fill_rect(r, L->source.x + 1, y - 1, L->source.w - 2, LINE_H,
                      th->curline);
            fill_rect(r, L->source.x + 1, y - 1, 2, LINE_H, th->accent);
        }
        st = hl_state_for_line(doc, li);
        /* Selection band behind the text. */
        if (sel_a != sel_b && ls < sel_b && le > sel_a) {
            int ca = (int)(sel_a > ls ? col_for_byte(cedit_doc_data(doc), ls, sel_a)
                                      : 0);
            size_t end_off = sel_b < le ? sel_b : le;
            int cb = col_for_byte(cedit_doc_data(doc), ls, end_off);
            if (sel_b > le)
                cb++;
            if (cb > ca)
                fill_rect(r, text_x + ca * CHAR_W, y - 1,
                          (cb - ca) * CHAR_W, LINE_H, th->sel);
        }
        /* Line number. */
        {
            char num[16];
            int digits = 0;
            int n = li + 1;
            int nx;
            do {
                num[digits++] = (char)('0' + n % 10);
                n /= 10;
            } while (n > 0);
            nx = L->source.x + gutter - 10 - digits * CHAR_W;
            for (i = 0; i < digits; i++) {
                char ch = num[digits - 1 - i];
                text_n(r, nx + i * CHAR_W, y, &ch, 1,
                       li == cursor_line ? th->accent : th->line_num);
            }
        }
        /* Base text, then highlighted segments on top. */
        if (le > ls)
            text_n(r, text_x, y, cedit_doc_data(doc) + ls, (int)(le - ls),
                   th->text);
        hl_line(cedit_doc_data(doc) + ls, (int)(le - ls), st.state,
                cedit_doc_data(doc) + st.lang_off, (int)st.lang_len, segs, &nsegs);
        for (i = 0; i < nsegs; i++) {
            int sx = text_x + segs[i].start * CHAR_W;
            int sl = segs[i].len;
            Color c = hl_color(th, segs[i].style);
            if (segs[i].style == HL_CODE)
                fill_rect(r, sx - 1, y - 1, sl * CHAR_W + 2, LINE_H,
                          th->code_bg);
            if (segs[i].style == HL_BOLD || segs[i].style == HL_HEAD)
                text_bold_n(r, sx, y, cedit_doc_data(doc) + ls + segs[i].start, sl,
                            c);
            else
                text_n(r, sx, y, cedit_doc_data(doc) + ls + segs[i].start, sl, c);
        }
        if (li == cursor_line && ed->focus == 0 && ed->mode != 2) {
            int cx = text_x + cursor_col * CHAR_W;
            if (cx >= L->source.x && cx < L->source.x + L->source.w)
                fill_rect(r, cx, y - 1, 2, LINE_H, th->cursor);
        }
        if (li == cursor_line && ed->focus == 0 && ed->mode != 2 &&
            ed->find_open == 0) {
            /* caret is already drawn above */
        }
        pos = le < cedit_doc_len(doc) ? le + 1u : le;
        if (le >= cedit_doc_len(doc))
            pos = cedit_doc_len(doc) + 1u;
    }
    /* Scrollbar for the source pane. */
    {
        int total = cd_line_count(doc);
        if (total > visible) {
            int track_h = L->source.h - 8;
            int thumb_h = track_h * visible / total;
            int thumb_y = L->source.y + 4 +
                          (track_h - thumb_h) *
                              (total > visible ? ed->src_top : 0) /
                              (total - visible);
            if (thumb_h < 12)
                thumb_h = 12;
            fill_rect(r, L->source.x + L->source.w - 4, thumb_y, 2, thumb_h,
                      th->border);
        }
    }
    SDL_SetRenderClipRect(r, (SDL_Rect *)0);
}

/* ---- preview pane -------------------------------------------------------- */

typedef struct PChar {
    char c;
    unsigned char style;
} PChar;

typedef struct PRow {
    int start;
    int len;
} PRow;

typedef struct PRowVec {
    PRow *items;
    int count;
    int cap;
} PRowVec;

static int pr_push(PRowVec *v, int start, int len) {
    if (v->count == v->cap) {
        int ncap = v->cap == 0 ? 16 : v->cap * 2;
        PRow *next = (PRow *)realloc(v->items, (size_t)ncap * sizeof(PRow));
        if (next == (PRow *)0)
            return 0;
        v->items = next;
        v->cap = ncap;
    }
    v->items[v->count].start = start;
    v->items[v->count].len = len;
    v->count++;
    return 1;
}

typedef struct PCharBuf {
    PChar *items;
    int count;
    int cap;
} PCharBuf;

static void pcb_init(PCharBuf *b) {
    b->items = (PChar *)0;
    b->count = 0;
    b->cap = 0;
}

static void pcb_free(PCharBuf *b) {
    if (b->items != (PChar *)0)
        free(b->items);
    b->items = (PChar *)0;
    b->count = 0;
    b->cap = 0;
}

static int pcb_push(PCharBuf *b, char c, unsigned char style) {
    if (b->count == b->cap) {
        int ncap = b->cap == 0 ? 32 : b->cap * 2;
        PChar *next = (PChar *)realloc(b->items,
                                       (size_t)ncap * sizeof(PChar));
        if (next == (PChar *)0)
            return 0;
        b->items = next;
        b->cap = ncap;
    }
    b->items[b->count].c = c;
    b->items[b->count].style = style;
    b->count++;
    return 1;
}

static int preview_collect(MdDoc *doc, size_t off, size_t len, PCharBuf *out) {
    MdSpanVec v;
    int i;
    md_inline(doc, off, len, &v);
    for (i = 0; i < v.count; i++) {
        size_t j;
        for (j = 0; j < v.items[i].len; j++) {
            char c = doc->text.data[v.items[i].off + j];
            if (c == '\n' || c == '\r' || c == '\t')
                c = ' ';
            pcb_push(out, c, (unsigned char)v.items[i].style);
        }
    }
    md_spans_free(&v);
    return out->count;
}

static void pr_wrap(const PChar *chars, int n, int cols, PRowVec *rows) {
    int pos = 0;
    rows->count = 0;
    if (cols < 1)
        cols = 1;
    if (n <= 0) {
        pr_push(rows, 0, 0);
        return;
    }
    while (pos < n) {
        int avail = pos + cols;
        int br;
        if (avail >= n) {
            pr_push(rows, pos, n - pos);
            break;
        }
        br = avail;
        while (br > pos && chars[br].c != ' ')
            br--;
        if (br == pos) {
            pr_push(rows, pos, avail - pos);
            pos = avail;
        } else {
            pr_push(rows, pos, br - pos);
            pos = br;
            while (pos < n && chars[pos].c == ' ')
                pos++;
        }
    }
}

static Color prow_color(const Theme *th, int style) {
    if (style & MD_ST_CODE)
        return th->code_fg;
    if (style & MD_ST_LINK)
        return th->link;
    if (style & PSTYLE_HEAD)
        return th->heading;
    if (style & MD_ST_BOLD)
        return th->strong;
    if (style & MD_ST_ITALIC)
        return th->italic;
    if (style & MD_ST_STRIKE)
        return th->muted;
    if (style & PSTYLE_QUOTE)
        return th->italic;
    if (style & PSTYLE_DIM)
        return th->muted;
    return th->text;
}

static void draw_prow(SDL_Renderer *r, const Theme *th, int x, int y,
                      const PChar *chars, int start, int len, int extra) {
    int i = start;
    int end = start + len;
    while (i < end) {
        int style = (int)chars[i].style | extra;
        int j = i + 1;
        Color c;
        int bold;
        while (j < end && ((int)chars[j].style | extra) == style)
            j++;
        c = prow_color(th, style);
        if (style & MD_ST_CODE)
            fill_rect(r, x + (i - start) * CHAR_W - 1, y - 1,
                      (j - i) * CHAR_W + 2, LINE_H, th->code_bg);
        bold = (style & MD_ST_BOLD) || (style & PSTYLE_HEAD);
        {
            int n = j - i;
            int k;
            char buf[512];
            if (n > 511)
                n = 511;
            for (k = 0; k < n; k++)
                buf[k] = chars[i + k].c;
            buf[n] = '\0';
            if (bold)
                text_bold(r, x + (i - start) * CHAR_W, y, buf, c);
            else
                text_str(r, x + (i - start) * CHAR_W, y, buf, c);
        }
        if (style & MD_ST_LINK)
            fill_rect(r, x + (i - start) * CHAR_W, y + CHAR_H,
                      (j - i) * CHAR_W, 1, c);
        if (style & MD_ST_STRIKE)
            fill_rect(r, x + (i - start) * CHAR_W, y + 4, (j - i) * CHAR_W, 1,
                      th->muted);
        i = j;
    }
}

static int spans_height(MdDoc *doc, size_t off, size_t len, int cols, int extra) {
    PCharBuf pb;
    PRowVec rows;
    int height;
    if (cols < 1)
        cols = 1;
    pcb_init(&pb);
    preview_collect(doc, off, len, &pb);
    memset(&rows, 0, sizeof(rows));
    pr_wrap(pb.items, pb.count, cols, &rows);
    height = rows.count * LINE_H;
    if (rows.items != (PRow *)0)
        free(rows.items);
    pcb_free(&pb);
    (void)extra;
    return height;
}

static int draw_spans_wrapped(SDL_Renderer *r, const Theme *th, int x, int y,
                              int cols, MdDoc *doc, size_t off, size_t len,
                              int extra) {
    PCharBuf pb;
    PRowVec rows;
    int height;
    int i;
    if (cols < 1)
        cols = 1;
    pcb_init(&pb);
    preview_collect(doc, off, len, &pb);
    memset(&rows, 0, sizeof(rows));
    pr_wrap(pb.items, pb.count, cols, &rows);
    height = rows.count * LINE_H;
    for (i = 0; i < rows.count; i++)
        draw_prow(r, th, x, y + i * LINE_H, pb.items, rows.items[i].start,
                  rows.items[i].len, extra);
    if (rows.items != (PRow *)0)
        free(rows.items);
    pcb_free(&pb);
    return height;
}

static Color alert_color(const Theme *th, int kind) {
    switch (kind) {
        case MD_ALERT_NOTE: return th->alert_note;
        case MD_ALERT_TIP: return th->alert_tip;
        case MD_ALERT_IMPORTANT: return th->alert_important;
        case MD_ALERT_WARNING: return th->alert_warning;
        case MD_ALERT_CAUTION: return th->alert_caution;
        default: return th->quote_bar;
    }
}

static int draw_code_block(Editor *ed, SDL_Renderer *r, Layout *L, int x0,
                           int cols, int y, MdBlock *b) {
    MdDoc *doc = &ed->md;
    Theme *th = &ed->th;
    const char *text = doc->text.data + b->text_off;
    int tlen = (int)b->text_len;
    int lines = 1;
    int i;
    int box_h;
    int ty;
    int line = 0;
    size_t p = 0;
    const char *lang = doc->text.data + b->lang_off;
    int lang_len = (int)b->lang_len;
    for (i = 0; i < tlen; i++) {
        if (text[i] == '\n')
            lines++;
    }
    box_h = lines * LINE_H + 12;
    fill_rect(r, x0, y, cols * CHAR_W + 14, box_h, th->code_bg);
    fill_rect(r, x0, y, 3, box_h, th->accent);
    ty = y + 6;
    while (p <= (size_t)tlen && line < 400) {
        size_t le = p;
        HlSeg segs[HL_MAX_SEGS];
        int nsegs = 0;
        while (le < (size_t)tlen && text[le] != '\n')
            le++;
        hl_line(text + p, (int)(le - p), 1, lang, lang_len, segs, &nsegs);
        text_n(r, x0 + 10, ty, text + p, (int)(le - p),
               th->text);
        for (i = 0; i < nsegs; i++) {
            int sx = x0 + 10 + segs[i].start * CHAR_W;
            int sl = segs[i].len;
            int max_sl = cols - segs[i].start - 1;
            if (max_sl <= 0)
                continue;
            if (sl > max_sl)
                sl = max_sl;
            text_n(r, sx, ty, text + p + segs[i].start, sl,
                   hl_color(th, segs[i].style));
        }
        ty += LINE_H;
        line++;
        if (le >= (size_t)tlen)
            break;
        p = le + 1u;
    }
    return box_h;
}

static int draw_table(Editor *ed, SDL_Renderer *ren, Layout *L, int x0,
                      int cols, int y, MdBlock *b) {
    MdDoc *doc = &ed->md;
    Theme *th = &ed->th;
    MdTable *t = &doc->tables[b->table_index];
    int ncols = t->cols;
    int colw[16];
    int total = 0;
    int rr;
    int c;
    int cur;
    (void)L;
    if (ncols > 16)
        ncols = 16;
    for (c = 0; c < ncols; c++) {
        int maxlen = 3;
        for (rr = 0; rr < t->rows; rr++) {
            MdCell *cell = &t->cells[(size_t)rr * (size_t)t->cols + (size_t)c];
            PCharBuf pb;
            int w;
            pcb_init(&pb);
            preview_collect(doc, cell->off, cell->len, &pb);
            w = pb.count;
            pcb_free(&pb);
            if (w > maxlen)
                maxlen = w;
        }
        if (maxlen > 22)
            maxlen = 22;
        colw[c] = maxlen + 2;
        total += colw[c];
    }
    while (total > cols && ncols > 0) {
        int widest = 0;
        for (c = 1; c < ncols; c++) {
            if (colw[c] > colw[widest])
                widest = c;
        }
        if (colw[widest] <= 4)
            break;
        colw[widest]--;
        total--;
    }
    cur = y;
    for (rr = 0; rr < t->rows; rr++) {
        int rh = LINE_H + 6;
        int x = x0;
        for (c = 0; c < ncols; c++) {
            MdCell *cell = &t->cells[(size_t)rr * (size_t)t->cols + (size_t)c];
            int ch = spans_height(doc, cell->off, cell->len, colw[c] - 2, 0);
            if (ch + 6 > rh)
                rh = ch + 6;
        }
        for (c = 0; c < ncols; c++) {
            MdCell *cell = &t->cells[(size_t)rr * (size_t)t->cols + (size_t)c];
            Color cell_bg = rr == 0 ? th->panel : th->bg;
            fill_rect(ren, x, cur, colw[c] * CHAR_W, rh, cell_bg);
            draw_spans_wrapped(ren, th, x + 4, cur + 3, colw[c] - 2, doc,
                               cell->off, cell->len,
                               rr == 0 ? MD_ST_BOLD : 0);
            frame_rect(ren, x, cur, colw[c] * CHAR_W, rh, th->border);
            x += colw[c] * CHAR_W;
        }
        cur += rh;
    }
    return cur - y;
}

static void draw_preview(Editor *ed, SDL_Renderer *r, Layout *L) {
    Theme *th = &ed->th;
    MdDoc *doc = &ed->md;
    int x0 = L->preview.x + PAD;
    int cols = (L->preview.w - 2 * PAD) / CHAR_W;
    int y;
    int cur = 0;
    size_t i = 0;
    SDL_Rect clip;
    if (cols < 4)
        cols = 4;
    clip.x = L->preview.x;
    clip.y = L->preview.y;
    clip.w = L->preview.w;
    clip.h = L->preview.h;
    SDL_SetRenderClipRect(r, &clip);
    fill_rect(r, L->preview.x, L->preview.y, L->preview.w, L->preview.h,
              th->bg);
    frame_rect(r, L->preview.x, L->preview.y, L->preview.w, L->preview.h,
               th->border);
    y = L->preview.y + PAD - ed->preview_scroll;
    while (i < doc->nblocks) {
        MdBlock *b = &doc->blocks[i];
        if (b->type == MD_HEAD) {
            int level = b->level < 1 ? 1 : (b->level > 6 ? 6 : b->level);
            int h;
            if (cur > 0)
                cur += level <= 2 ? 8 : 5;
            h = draw_spans_wrapped(r, th, x0, y + cur, cols, doc, b->text_off,
                                   b->text_len, PSTYLE_HEAD);
            if (level <= 2)
                line_rect(r, x0, y + cur + h + 1, cols * CHAR_W, th->border);
            cur += h + (level <= 1 ? 8 : 5);
            i++;
            continue;
        }
        if (b->type == MD_PARA) {
            int h = draw_spans_wrapped(r, th, x0, y + cur, cols, doc,
                                       b->text_off, b->text_len, 0);
            cur += h + 7;
            i++;
            continue;
        }
        if (b->type == MD_HR) {
            cur += 6;
            line_rect(r, x0, y + cur, cols * CHAR_W, th->border);
            cur += 8;
            i++;
            continue;
        }
        if (b->type == MD_CODE) {
            int h = draw_code_block(ed, r, L, x0, cols, y + cur, b);
            cur += h + 9;
            i++;
            continue;
        }
        if (b->type == MD_ITEM) {
            while (i < doc->nblocks && doc->blocks[i].type == MD_ITEM) {
                MdBlock *it = &doc->blocks[i];
                int indent_px = 6 + (it->depth > 6 ? 6 : it->depth) * 12;
                int marker_w = 16;
                int text_cols = cols - indent_px / CHAR_W - 2;
                int tx = x0 + indent_px;
                int h;
                if (text_cols < 3)
                    text_cols = 3;
                if (it->checked >= 0) {
                    int bx = tx;
                    int by = y + cur + 2;
                    fill_rect(r, bx, by, 8, 8,
                              it->checked ? th->accent : th->bg);
                    frame_rect(r, bx, by, 8, 8,
                               it->checked ? th->accent : th->muted);
                    if (it->checked) {
                        fill_rect(r, bx + 2, by + 4, 2, 2, th->bg);
                        fill_rect(r, bx + 4, by + 2, 2, 2, th->bg);
                    }
                } else if (it->ordered) {
                    char num[16];
                    snprintf(num, sizeof(num), "%d.", it->number);
                    text_str(r, tx, y + cur + 1, num, th->accent);
                } else {
                    fill_rect(r, tx + 2, y + cur + 4, 4, 4, th->accent);
                }
                h = draw_spans_wrapped(r, th, tx + marker_w, y + cur,
                                       text_cols, doc, it->text_off,
                                       it->text_len, 0);
                cur += h + 3;
                i++;
            }
            cur += 5;
            continue;
        }
        if (b->type == MD_QUOTE) {
            size_t j = i + 1u;
            int alert = MD_ALERT_NONE;
            int start_cur = cur;
            Color bar = th->quote_bar;
            if (b->alert != MD_ALERT_NONE)
                alert = b->alert;
            while (j < doc->nblocks && doc->blocks[j].type == MD_QUOTE &&
                   doc->blocks[j].group_start == 0) {
                if (doc->blocks[j].alert != MD_ALERT_NONE)
                    alert = doc->blocks[j].alert;
                j++;
            }
            if (alert != MD_ALERT_NONE) {
                bar = alert_color(th, alert);
                text_bold(r, x0 + 10, y + cur + 1, md_alert_name(alert), bar);
                cur += LINE_H + 3;
            }
            while (i < j) {
                MdBlock *q = &doc->blocks[i];
                if (q->text_len > 0u) {
                    int h = draw_spans_wrapped(r, th, x0 + 10, y + cur,
                                               cols - 2, doc, q->text_off,
                                               q->text_len, PSTYLE_QUOTE);
                    cur += h + 2;
                }
                i++;
            }
            fill_rect(r, x0, y + start_cur, 3, cur - start_cur, bar);
            cur += 7;
            continue;
        }
        if (b->type == MD_TABLE) {
            int h = draw_table(ed, r, L, x0, cols, y + cur, b);
            cur += h + 9;
            i++;
            continue;
        }
        i++;
    }
    SDL_SetRenderClipRect(r, (SDL_Rect *)0);
    ed->preview_content_h = cur + 2 * PAD;
    /* Scrollbar. */
    if (ed->preview_content_h > L->preview.h) {
        int track_h = L->preview.h - 8;
        int thumb_h = track_h * L->preview.h / ed->preview_content_h;
        int max_scroll = ed->preview_content_h - L->preview.h;
        int off = max_scroll > 0
                      ? (track_h - thumb_h) * ed->preview_scroll / max_scroll
                      : 0;
        if (thumb_h < 12)
            thumb_h = 12;
        fill_rect(r, L->preview.x + L->preview.w - 4, L->preview.y + 4 + off,
                  2, thumb_h, th->border);
    }
}

/* ---- chrome: top bar, outline, find bar, slash palette, status bar -------- */

static void draw_topbar(Editor *ed, SDL_Renderer *r, Layout *L) {
    Theme *th = &ed->th;
    static const char *mode_names[3] = {"Source", "Split", "Preview"};
    int i;
    fill_rect(r, 0, 0, LOG_W, TOPBAR_H, th->panel);
    line_rect(r, 0, TOPBAR_H - 1, LOG_W, th->border);
    text_bold(r, 8, 9, "cedit", th->accent);
    {
        char title[40];
        size_t n = strlen(ed->title);
        if (n > 14u)
            n = 14u;
        memcpy(title, ed->title, n);
        title[n] = '\0';
        if (ed->doc.dirty && n < 38u) {
            title[n++] = '*';
            title[n] = '\0';
        }
        text_str(r, 54, 9, title, ed->doc.dirty ? th->alert_warning : th->muted);
    }
    for (i = 0; i < 3; i++) {
        Rect b = L->mode_btn[i];
        int active = ed->mode == i;
        fill_rect(r, b.x, b.y, b.w, b.h,
                  active ? th->button_active : th->button);
        text_str(r, b.x + 6, b.y + 5, mode_names[i],
                 active ? rgb(255, 255, 255) : th->button_text);
    }
    {
        struct {
            Rect rc;
            const char *label;
            int active;
        } btns[4];
        btns[0].rc = L->btn_outline;
        btns[0].label = "Outline";
        btns[0].active = ed->sidebar;
        btns[1].rc = L->btn_theme;
        btns[1].label = ed->theme ? "Light" : "Dark";
        btns[1].active = ed->theme;
        btns[2].rc = L->btn_export;
        btns[2].label = "Export";
        btns[2].active = 0;
        btns[3].rc = L->btn_save;
        btns[3].label = "Save";
        btns[3].active = 0;
        for (i = 0; i < 4; i++) {
            fill_rect(r, btns[i].rc.x, btns[i].rc.y, btns[i].rc.w,
                      btns[i].rc.h,
                      btns[i].active ? th->button_active : th->button);
            text_str(r, btns[i].rc.x + 7, btns[i].rc.y + 5, btns[i].label,
                     btns[i].active ? rgb(255, 255, 255) : th->button_text);
        }
    }
}

static void draw_outline(Editor *ed, SDL_Renderer *r, Layout *L) {
    Theme *th = &ed->th;
    MdOutlineEntry entries[128];
    int count;
    int i;
    int y;
    SDL_Rect clip;
    if (!ed->sidebar)
        return;
    clip.x = L->sidebar.x;
    clip.y = L->sidebar.y;
    clip.w = L->sidebar.w;
    clip.h = L->sidebar.h;
    fill_rect(r, L->sidebar.x, L->sidebar.y, L->sidebar.w, L->sidebar.h,
              th->panel);
    line_rect(r, L->sidebar.x + L->sidebar.w - 1, L->sidebar.y, 1, th->border);
    text_str(r, L->sidebar.x + 8, L->sidebar.y + 7, "OUTLINE", th->muted);
    line_rect(r, L->sidebar.x + 8, L->sidebar.y + 20, L->sidebar.w - 16,
              th->border);
    SDL_SetRenderClipRect(r, &clip);
    count = md_outline(&ed->md, entries, 128);
    y = L->sidebar.y + 28;
    if (count == 0)
        text_str(r, L->sidebar.x + 8, y, "No headings", th->muted);
    for (i = 0; i < count; i++) {
        MdOutlineEntry *e = &entries[i];
        int indent = (e->level - 1) * 6 + 8;
        char buf[26];
        int n = (int)e->text_len;
        int col = -1;
        size_t cline;
        if (n > 18)
            n = 18;
        if (n > 0)
            memcpy(buf, ed->md.text.data + e->text_off, (size_t)n);
        buf[n] = '\0';
        cline = cd_line_of(&ed->doc, ed->doc.cursor);
        if (e->src_off <= cedit_doc_len(&ed->doc)) {
            size_t l = 0;
            size_t off = 0;
            while (off < e->src_off && off < cedit_doc_len(&ed->doc)) {
                if (cedit_doc_data(&ed->doc)[off] == '\n')
                    l++;
                off++;
            }
            col = (int)l;
        }
        if (col >= 0 && (size_t)col == cline)
            fill_rect(r, L->sidebar.x + 4, y - 2, L->sidebar.w - 8, LINE_H,
                      th->curline);
        text_str(r, L->sidebar.x + indent, y, buf,
                 col >= 0 && (size_t)col == cline ? th->heading : th->text);
        y += 13;
        if (y > L->sidebar.y + L->sidebar.h - 10)
            break;
    }
    SDL_SetRenderClipRect(r, (SDL_Rect *)0);
}

static void draw_findbar(Editor *ed, SDL_Renderer *r, Layout *L) {
    Theme *th = &ed->th;
    if (!ed->find_open)
        return;
    fill_rect(r, 0, L->findbar.y, LOG_W, FIND_H + 2, th->panel);
    line_rect(r, 0, L->findbar.y, LOG_W, th->border);
    text_str(r, 8, L->findbar.y + 8, "Find", th->muted);
    text_str(r, 254, L->findbar.y + 8, "Replace", th->muted);
    fill_rect(r, L->find_query.x, L->find_query.y, L->find_query.w,
              L->find_query.h, th->bg);
    frame_rect(r, L->find_query.x, L->find_query.y, L->find_query.w,
               L->find_query.h, ed->find_field == 0 ? th->accent : th->border);
    text_n(r, L->find_query.x + 5, L->find_query.y + 6, ed->find_query,
           ed->find_query_len, th->text);
    fill_rect(r, L->find_repl.x, L->find_repl.y, L->find_repl.w,
              L->find_repl.h, th->bg);
    frame_rect(r, L->find_repl.x, L->find_repl.y, L->find_repl.w,
               L->find_repl.h, ed->find_field == 1 ? th->accent : th->border);
    text_n(r, L->find_repl.x + 5, L->find_repl.y + 6, ed->find_repl,
           ed->find_repl_len, th->text);
    {
        Rect ca = L->find_case;
        int checked = ed->match_case;
        fill_rect(r, ca.x + 5, ca.y + 5, 9, 9, checked ? th->accent : th->bg);
        frame_rect(r, ca.x + 5, ca.y + 5, 9, 9, th->muted);
        if (checked)
            fill_rect(r, ca.x + 7, ca.y + 8, 5, 3, rgb(255, 255, 255));
        text_str(r, ca.x + 18, ca.y + 6, "Match", th->button_text);
    }
    fill_rect(r, L->find_next.x, L->find_next.y, L->find_next.w,
              L->find_next.h, th->button);
    text_str(r, L->find_next.x + 6, L->find_next.y + 6, "Next",
             th->button_text);
    fill_rect(r, L->find_repall.x, L->find_repall.y, L->find_repall.w,
              L->find_repall.h, th->button);
    text_str(r, L->find_repall.x + 5, L->find_repall.y + 6, "All",
             th->button_text);
    fill_rect(r, L->find_close.x, L->find_close.y, L->find_close.w,
              L->find_close.h, th->button);
    text_str(r, L->find_close.x + 8, L->find_close.y + 6, "x", th->button_text);
}

static int slash_match(const SlashCmd *cmd, const char *query, int qlen) {
    char label[40];
    int i;
    int j;
    if (qlen <= 0)
        return 1;
    for (i = 0; cmd->label[i] != '\0' && i < 39; i++)
        label[i] = (char)tolower((unsigned char)cmd->label[i]);
    label[i] = '\0';
    for (j = 0; j + qlen <= i; j++) {
        if (memcmp(label + j, query, (size_t)qlen) == 0)
            return 1;
    }
    return 0;
}

static int slash_filter(Editor *ed, int *visible) {
    int i;
    int n = 0;
    for (i = 0; i < SLASH_COUNT; i++) {
        if (slash_match(&SLASH_CMDS[i], ed->slash_query, ed->slash_len))
            visible[n++] = i;
    }
    return n;
}

static void draw_slash(Editor *ed, SDL_Renderer *r, Layout *L) {
    Theme *th = &ed->th;
    int visible[SLASH_COUNT];
    int n;
    int i;
    int box_h;
    int bx;
    int by;
    int sel = 0;
    if (!ed->slash_open)
        return;
    n = slash_filter(ed, visible);
    if (n <= 0)
        return;
    box_h = n * 15 + 8;
    if (box_h > 180)
        box_h = 180;
    bx = L->source.x + 24;
    by = L->source.y + 60;
    if (by + box_h > L->content.y + L->content.h)
        by = L->content.y + L->content.h - box_h - 4;
    fill_rect(r, bx + 2, by + 2, 190, box_h, th->shadow);
    fill_rect(r, bx, by, 190, box_h, th->panel);
    frame_rect(r, bx, by, 190, box_h, th->border);
    for (i = 0; i < n; i++) {
        int cy = by + 4 + i * 15;
        if (cy + 14 > by + box_h)
            break;
        if (i == ed->slash_sel % n) {
            fill_rect(r, bx + 2, cy - 1, 186, 14, th->button_active);
            sel = i;
        }
        text_str(r, bx + 8, cy + 2, SLASH_CMDS[visible[i]].label,
                 i == sel ? rgb(255, 255, 255) : th->text);
    }
    (void)L;
}

static void draw_statusbar(Editor *ed, SDL_Renderer *r, Layout *L) {
    Theme *th = &ed->th;
    char buf[200];
    int line = (int)cd_line_of(&ed->doc, ed->doc.cursor) + 1;
    int col = (int)cd_col_of(&ed->doc, ed->doc.cursor) + 1;
    int lines = cd_line_count(&ed->doc);
    int sel = (int)(cd_sel_end(&ed->doc) - cd_sel_start(&ed->doc));
    const char *mode = ed->mode == 0 ? "SOURCE" : (ed->mode == 1 ? "SPLIT"
                                                                : "PREVIEW");
    CeditDoc *doc = &ed->doc;
    fill_rect(r, 0, LOG_H - STATUSBAR_H, LOG_W, STATUSBAR_H, th->panel);
    line_rect(r, 0, LOG_H - STATUSBAR_H, LOG_W, th->border);
    if (ed->message_ticks > 0 && ed->message[0] != '\0')
        snprintf(buf, sizeof(buf), "%s", ed->message);
    else if (sel > 0)
        snprintf(buf, sizeof(buf), "Ln %d, Col %d   %d lines   %d bytes   %d selected",
                 line, col, lines, (int)cedit_doc_len(doc), sel);
    else
        snprintf(buf, sizeof(buf), "Ln %d, Col %d   %d lines   %d bytes",
                 line, col, lines, (int)cedit_doc_len(doc));
    text_str(r, 8, LOG_H - STATUSBAR_H + 6, buf, th->muted);
    snprintf(buf, sizeof(buf), "%s  %s", mode, ed->theme ? "light" : "dark");
    text_str(r, LOG_W - (int)strlen(buf) * CHAR_W - 8,
             LOG_H - STATUSBAR_H + 6, buf, th->accent);
    (void)L;
}

static void render_frame(Editor *ed, SDL_Renderer *r) {
    Layout L;
    ed->th = theme_for(ed->theme);
    editor_parse(ed);
    compute_layout(ed, &L);
    ensure_cursor_visible(ed, &L);
    set_color(r, ed->th.bg);
    SDL_RenderClear(r);
    fill_rect(r, 0, 0, LOG_W, LOG_H, ed->th.bg);
    draw_outline(ed, r, &L);
    if (ed->mode != 2)
        draw_source(ed, r, &L);
    if (ed->mode != 0)
        draw_preview(ed, r, &L);
    draw_topbar(ed, r, &L);
    draw_findbar(ed, r, &L);
    draw_slash(ed, r, &L);
    draw_statusbar(ed, r, &L);
    ed->frames++;
}

/* ---- editing actions ----------------------------------------------------- */

static void editor_set_find_status(Editor *ed) {
    if (ed->find_query_len > 0)
        ed->find_hits = cd_count_matches(&ed->doc, ed->find_query,
                                         ed->match_case);
    else
        ed->find_hits = 0;
}

static int editor_find_next(Editor *ed) {
    size_t hit;
    if (ed->find_query_len <= 0)
        return 0;
    hit = cd_find_next(&ed->doc, ed->find_query, ed->doc.cursor, 1,
                       ed->match_case);
    if (hit == (size_t)-1) {
        editor_flash(ed, "No matches");
        return 0;
    }
    cd_move_to(&ed->doc, hit, 0);
    cd_move_to(&ed->doc, hit + (size_t)ed->find_query_len, 1);
    editor_flash(ed, "Match found");
    return 1;
}

static int editor_replace_all(Editor *ed) {
    int replaced;
    char msg[120];
    if (ed->find_query_len <= 0)
        return 0;
    replaced = cd_replace_all(&ed->doc, ed->find_query, ed->find_repl,
                              ed->match_case);
    if (replaced < 0) {
        editor_flash(ed, "Replace failed");
        return 0;
    }
    editor_touch(ed);
    ed->find_hits = 0;
    snprintf(msg, sizeof(msg), "Replaced %d", replaced);
    editor_flash(ed, msg);
    return replaced;
}

static void act_editor(Editor *ed, int action) {
    switch (action) {
        case ACT_TOGGLE_SPLIT:
            ed->mode = ed->mode == 1 ? 0 : 1;
            break;
        case ACT_MODE_SOURCE:
            ed->mode = 0;
            break;
        case ACT_MODE_SPLIT:
            ed->mode = 1;
            break;
        case ACT_MODE_PREVIEW:
            ed->mode = 2;
            break;
        case ACT_TOGGLE_THEME:
            ed->theme = ed->theme ? 0 : 1;
            break;
        case ACT_TOGGLE_OUTLINE:
            ed->sidebar = ed->sidebar ? 0 : 1;
            break;
        case ACT_FIND:
            ed->find_open = 1;
            ed->find_field = 0;
            editor_set_find_status(ed);
            break;
        case ACT_REPLACE:
            ed->find_open = 1;
            ed->find_field = 1;
            editor_set_find_status(ed);
            break;
        case ACT_EXPORT:
            editor_export_to(ed, nullptr);
            break;
        case ACT_SAVE:
            editor_save(ed);
            break;
        case ACT_UNDO:
            if (cd_undo(&ed->doc)) {
                editor_touch(ed);
                editor_flash(ed, "Undo");
            }
            break;
        case ACT_REDO:
            if (cd_redo(&ed->doc)) {
                editor_touch(ed);
                editor_flash(ed, "Redo");
            }
            break;
        default:
            break;
    }
}

static void editor_move_up(Editor *ed, int shift) {
    cd_move_vertical(&ed->doc, -1, shift);
}

static void editor_move_down(Editor *ed, int shift) {
    cd_move_vertical(&ed->doc, 1, shift);
}

static void editor_page(Editor *ed, int dir, int shift) {
    int page_lines = 24;
    int i;
    for (i = 0; i < page_lines; i++)
        cd_move_vertical(&ed->doc, dir, shift);
}

static void editor_insert_typed(Editor *ed, const char *text, size_t n) {
    if (n == 0u)
        return;
    if (!cd_insert_n(&ed->doc, text, n))
        return;
    editor_touch(ed);
}

static void editor_slash_apply(Editor *ed) {
    int visible[SLASH_COUNT];
    int n = slash_filter(ed, visible);
    int pick;
    const char *ins;
    size_t cursor_here = ed->doc.cursor;
    size_t from = (size_t)ed->slash_pos;
    if (n <= 0) {
        ed->slash_open = 0;
        return;
    }
    pick = ed->slash_sel % n;
    ins = SLASH_CMDS[visible[pick]].insert;
    if (from <= cursor_here && cursor_here <= cedit_doc_len(&ed->doc)) {
        cd_replace_range(&ed->doc, from, cursor_here, ins, strlen(ins), 1);
        editor_touch(ed);
    }
    ed->slash_open = 0;
    ed->slash_query[0] = '\0';
    ed->slash_len = 0;
    ed->slash_sel = 0;
}

/* Text input: the single funnel every typed character passes through, so
 * the slash-command state machine and plain editing share one bounded path. */
static void editor_type_text(Editor *ed, const char *text) {
    size_t n;
    if (text == (const char *)0)
        return;
    n = strlen(text);
    if (n == 0u)
        return;
    if (ed->find_open) {
        size_t i;
        for (i = 0; i < n; i++) {
            if (ed->find_field == 0) {
                if (ed->find_query_len < (int)sizeof(ed->find_query) - 1) {
                    ed->find_query[ed->find_query_len++] = text[i];
                    ed->find_query[ed->find_query_len] = '\0';
                }
            } else {
                if (ed->find_repl_len < (int)sizeof(ed->find_repl) - 1) {
                    ed->find_repl[ed->find_repl_len++] = text[i];
                    ed->find_repl[ed->find_repl_len] = '\0';
                }
            }
        }
        editor_set_find_status(ed);
        return;
    }
    if (ed->mode == 2 || ed->focus == 1)
        return;
    if (ed->slash_open) {
        if (n == 1u && text[0] == '\n') {
            editor_slash_apply(ed);
            return;
        }
        if (n <= (size_t)((int)sizeof(ed->slash_query) - 1 - ed->slash_len)) {
            size_t i;
            for (i = 0; i < n; i++) {
                ed->slash_query[ed->slash_len++] = (char)tolower(
                    (unsigned char)text[i]);
            }
            ed->slash_query[ed->slash_len] = '\0';
            ed->slash_sel = 0;
        }
        editor_insert_typed(ed, text, n);
        return;
    }
    {
        int trigger = 0;
        size_t line_start = cd_line_start_at(&ed->doc, ed->doc.cursor);
        size_t i;
        int only_spaces = 1;
        for (i = line_start; i < ed->doc.cursor; i++) {
            if (cedit_doc_data(&ed->doc)[i] != ' ' && cedit_doc_data(&ed->doc)[i] != '\t') {
                only_spaces = 0;
                break;
            }
        }
        if (n == 1u && text[0] == '/' && only_spaces)
            trigger = 1;
        editor_insert_typed(ed, text, n);
        if (trigger) {
            ed->slash_open = 1;
            ed->slash_pos = (int)(ed->doc.cursor - 1u);
            ed->slash_len = 0;
            ed->slash_query[0] = '\0';
            ed->slash_sel = 0;
        }
    }
}

static void editor_find_field_backspace(Editor *ed) {
    if (ed->find_field == 0) {
        if (ed->find_query_len > 0)
            ed->find_query[--ed->find_query_len] = '\0';
    } else {
        if (ed->find_repl_len > 0)
            ed->find_repl[--ed->find_repl_len] = '\0';
    }
    editor_set_find_status(ed);
}

static void editor_close_find(Editor *ed) {
    ed->find_open = 0;
}

/* Key handler shared by the window loop and the proof script. */
static void editor_handle_key(Editor *ed, SDL_Scancode sc, SDL_Keymod mod) {
    int cmd = (mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI)) != 0;
    int shift = (mod & SDL_KMOD_SHIFT) != 0;
    if (ed->slash_open) {
        int visible[SLASH_COUNT];
        int n = slash_filter(ed, visible);
        if (sc == SDL_SCANCODE_ESCAPE) {
            ed->slash_open = 0;
            ed->slash_query[0] = '\0';
            ed->slash_len = 0;
            return;
        }
        if (sc == SDL_SCANCODE_DOWN) {
            if (n > 0)
                ed->slash_sel = (ed->slash_sel + 1) % n;
            return;
        }
        if (sc == SDL_SCANCODE_UP) {
            if (n > 0)
                ed->slash_sel = (ed->slash_sel + n - 1) % n;
            return;
        }
        if (sc == SDL_SCANCODE_RETURN || sc == SDL_SCANCODE_KP_ENTER) {
            editor_slash_apply(ed);
            return;
        }
        if (sc == SDL_SCANCODE_BACKSPACE) {
            if (ed->slash_len > 0) {
                ed->slash_query[--ed->slash_len] = '\0';
               
                cd_backspace(&ed->doc);
                editor_touch(ed);
                ed->slash_sel = 0;
            } else {
                ed->slash_open = 0;
                cd_backspace(&ed->doc);
                editor_touch(ed);
            }
            return;
        }
    }
    if (ed->find_open) {
        if (sc == SDL_SCANCODE_ESCAPE) {
            editor_close_find(ed);
            return;
        }
        if (sc == SDL_SCANCODE_TAB) {
            ed->find_field = ed->find_field == 0 ? 1 : 0;
            return;
        }
        if (sc == SDL_SCANCODE_BACKSPACE) {
            editor_find_field_backspace(ed);
            return;
        }
        if (sc == SDL_SCANCODE_RETURN || sc == SDL_SCANCODE_KP_ENTER) {
            if (ed->find_field == 0)
                editor_find_next(ed);
            else
                editor_replace_all(ed);
            return;
        }
        if (sc == SDL_SCANCODE_LEFT || sc == SDL_SCANCODE_RIGHT) {
            if (sc == SDL_SCANCODE_LEFT)
                ed->find_field = 0;
            else
                ed->find_field = 1;
            return;
        }
        return;
    }
    if (cmd) {
        if (sc == SDL_SCANCODE_S) {
            act_editor(ed, ACT_SAVE);
            return;
        }
        if (sc == SDL_SCANCODE_E) {
            act_editor(ed, ACT_EXPORT);
            return;
        }
        if (sc == SDL_SCANCODE_F) {
            act_editor(ed, ACT_FIND);
            return;
        }
        if (sc == SDL_SCANCODE_H) {
            act_editor(ed, ACT_REPLACE);
            return;
        }
        if (sc == SDL_SCANCODE_T) {
            act_editor(ed, ACT_TOGGLE_THEME);
            return;
        }
        if (sc == SDL_SCANCODE_B) {
            act_editor(ed, ACT_TOGGLE_OUTLINE);
            return;
        }
        if (sc == SDL_SCANCODE_BACKSLASH) {
            act_editor(ed, ACT_TOGGLE_SPLIT);
            return;
        }
        if (sc == SDL_SCANCODE_1) {
            act_editor(ed, ACT_MODE_SOURCE);
            return;
        }
        if (sc == SDL_SCANCODE_2) {
            act_editor(ed, ACT_MODE_SPLIT);
            return;
        }
        if (sc == SDL_SCANCODE_3) {
            act_editor(ed, ACT_MODE_PREVIEW);
            return;
        }
        if (sc == SDL_SCANCODE_Z) {
            act_editor(ed, shift ? ACT_REDO : ACT_UNDO);
            return;
        }
        if (sc == SDL_SCANCODE_A) {
            ed->doc.anchor = 0;
            ed->doc.cursor = cedit_doc_len(&ed->doc);
            return;
        }
    }
    if (sc == SDL_SCANCODE_ESCAPE) {
        ed->doc.anchor = ed->doc.cursor;
        return;
    }
    if (ed->mode == 2) {
        Layout L;
        int page;
        compute_layout(ed, &L);
        page = L.preview.h / LINE_H * 2;
        if (sc == SDL_SCANCODE_DOWN || sc == SDL_SCANCODE_PAGEDOWN)
            ed->preview_scroll += page;
        else if (sc == SDL_SCANCODE_UP || sc == SDL_SCANCODE_PAGEUP)
            ed->preview_scroll -= page;
        if (ed->preview_scroll < 0)
            ed->preview_scroll = 0;
        return;
    }
    if (ed->focus == 1)
        return;
    switch (sc) {
        case SDL_SCANCODE_LEFT:
            cd_move_to(&ed->doc, cd_move_cp(&ed->doc, ed->doc.cursor, -1),
                       shift);
            break;
        case SDL_SCANCODE_RIGHT:
            cd_move_to(&ed->doc, cd_move_cp(&ed->doc, ed->doc.cursor, 1),
                       shift);
            break;
        case SDL_SCANCODE_UP:
            editor_move_up(ed, shift);
            break;
        case SDL_SCANCODE_DOWN:
            editor_move_down(ed, shift);
            break;
        case SDL_SCANCODE_PAGEUP:
            editor_page(ed, -1, shift);
            break;
        case SDL_SCANCODE_PAGEDOWN:
            editor_page(ed, 1, shift);
            break;
        case SDL_SCANCODE_HOME:
            if (cmd)
                cd_move_to(&ed->doc, 0, shift);
            else
                cd_move_home(&ed->doc, shift);
            break;
        case SDL_SCANCODE_END:
            if (cmd)
                cd_move_to(&ed->doc, cedit_doc_len(&ed->doc), shift);
            else
                cd_move_end(&ed->doc, shift);
            break;
        case SDL_SCANCODE_BACKSPACE:
            cd_backspace(&ed->doc);
            editor_touch(ed);
            break;
        case SDL_SCANCODE_DELETE:
            cd_delete_forward(&ed->doc);
            editor_touch(ed);
            break;
        case SDL_SCANCODE_RETURN:
        case SDL_SCANCODE_KP_ENTER:
            cd_insert_str(&ed->doc, "\n");
            editor_touch(ed);
            break;
        case SDL_SCANCODE_TAB:
            cd_insert_str(&ed->doc, "  ");
            editor_touch(ed);
            break;
        default:
            break;
    }
}

/* ---- mouse --------------------------------------------------------------- */

static size_t source_pos_at(Editor *ed, Layout *L, int mx, int my) {
    int line;
    int total = cd_line_count(&ed->doc);
    size_t pos = 0;
    size_t ls;
    size_t le;
    int col;
    int text_x = L->source.x + L->gutter - ed->src_hscroll * CHAR_W;
    int step;
    line = ed->src_top + (my - (L->source.y + 3)) / LINE_H;
    if (line < 0)
        line = 0;
    if (line >= total)
        line = total - 1;
    for (step = 0; step < line && pos < cedit_doc_len(&ed->doc); step++) {
        while (pos < cedit_doc_len(&ed->doc) && cedit_doc_data(&ed->doc)[pos] != '\n')
            pos++;
        if (pos < cedit_doc_len(&ed->doc))
            pos++;
    }
    ls = pos;
    le = ls;
    while (le < cedit_doc_len(&ed->doc) && cedit_doc_data(&ed->doc)[le] != '\n')
        le++;
    col = (mx - text_x) / CHAR_W;
    if (col < 0)
        col = 0;
    pos = ls;
    while (col > 0 && pos < le) {
        size_t next = cd_next_cp(cedit_doc_data(&ed->doc), cedit_doc_len(&ed->doc), pos, le);
        if (next == pos)
            break;
        pos = next;
        col--;
    }
    return pos;
}

static void outline_click(Editor *ed, Layout *L, int mx, int my) {
    MdOutlineEntry entries[128];
    int count = md_outline(&ed->md, entries, 128);
    int y = L->sidebar.y + 28;
    int i;
    for (i = 0; i < count; i++) {
        if (my >= y - 2 && my < y + 11 && mx >= L->sidebar.x &&
            mx < L->sidebar.x + L->sidebar.w) {
            size_t pos = entries[i].src_off;
            if (pos > cedit_doc_len(&ed->doc))
                pos = cedit_doc_len(&ed->doc);
            cd_move_to(&ed->doc, pos, 0);
            ed->focus = 0;
            ed->src_top = (int)cd_line_of(&ed->doc, pos) - 2;
            if (ed->src_top < 0)
                ed->src_top = 0;
            return;
        }
        y += 13;
        if (y > L->sidebar.y + L->sidebar.h - 10)
            break;
    }
}

static void mouse_press(Editor *ed, Layout *L, int mx, int my, int shift) {
    int i;
    if (hit(L->mode_btn[0], mx, my)) {
        act_editor(ed, ACT_MODE_SOURCE);
        return;
    }
    if (hit(L->mode_btn[1], mx, my)) {
        act_editor(ed, ACT_MODE_SPLIT);
        return;
    }
    if (hit(L->mode_btn[2], mx, my)) {
        act_editor(ed, ACT_MODE_PREVIEW);
        return;
    }
    if (hit(L->btn_outline, mx, my)) {
        act_editor(ed, ACT_TOGGLE_OUTLINE);
        return;
    }
    if (hit(L->btn_theme, mx, my)) {
        act_editor(ed, ACT_TOGGLE_THEME);
        return;
    }
    if (hit(L->btn_export, mx, my)) {
        act_editor(ed, ACT_EXPORT);
        return;
    }
    if (hit(L->btn_save, mx, my)) {
        act_editor(ed, ACT_SAVE);
        return;
    }
    if (ed->find_open) {
        if (hit(L->find_query, mx, my)) {
            ed->find_field = 0;
            return;
        }
        if (hit(L->find_repl, mx, my)) {
            ed->find_field = 1;
            return;
        }
        if (hit(L->find_case, mx, my)) {
            ed->match_case = ed->match_case ? 0 : 1;
            editor_set_find_status(ed);
            return;
        }
        if (hit(L->find_next, mx, my)) {
            editor_find_next(ed);
            return;
        }
        if (hit(L->find_repall, mx, my)) {
            editor_replace_all(ed);
            return;
        }
        if (hit(L->find_close, mx, my)) {
            editor_close_find(ed);
            return;
        }
    }
    if (ed->slash_open) {
        int visible[SLASH_COUNT];
        int n = slash_filter(ed, visible);
        int bx = L->source.x + 24;
        int by = L->source.y + 60;
        int box_h = n * 15 + 8;
        if (box_h > 180)
            box_h = 180;
        if (by + box_h > L->content.y + L->content.h)
            by = L->content.y + L->content.h - box_h - 4;
        if (mx >= bx && mx < bx + 190 && my >= by && my < by + box_h) {
            int idx = (my - by - 4) / 15;
            if (idx >= 0 && idx < n) {
                ed->slash_sel = idx;
                editor_slash_apply(ed);
                return;
            }
        }
    }
    if (ed->sidebar && hit(L->sidebar, mx, my)) {
        outline_click(ed, L, mx, my);
        return;
    }
    if (hit(L->source, mx, my) && ed->mode != 2) {
        size_t pos = source_pos_at(ed, L, mx, my);
        cd_move_to(&ed->doc, pos, shift);
        ed->focus = 0;
        ed->dragging = 1;
        return;
    }
    if (hit(L->preview, mx, my) && ed->mode != 0) {
        ed->focus = 1;
        return;
    }
    (void)i;
}

static void mouse_motion(Editor *ed, Layout *L, int mx, int my) {
    if (!ed->dragging || !(ed->button_down != 0))
        return;
    if (ed->mode != 2 && hit(L->source, mx, my)) {
        size_t pos = source_pos_at(ed, L, mx, my);
        if (pos <= cedit_doc_len(&ed->doc))
            ed->doc.cursor = pos;
    }
}

static void mouse_wheel(Editor *ed, Layout *L, float dx, float dy) {
    int delta = (int)(dy > 0.0f ? -dy : -dy);
    (void)dx;
    if (delta == 0)
        delta = dy > 0.0f ? -1 : 1;
    if (hit(L->source, (int)0, (int)0) && ed->mode != 2 &&
        ed->focus == 0) {
        /* wheel events carry the pointer; caller resolves which pane */
    }
    (void)delta;
}

/* ---- proof mode ---------------------------------------------------------- */

static int file_contains(const char *path, const char *needle) {
    FILE *fp;
    char *data;
    long size;
    int found = 0;
    if (path == (const char *)0 || needle == (const char *)0)
        return 0;
    fp = fopen(path, "rb");
    if (fp == (FILE *)0)
        return 0;
    fseek(fp, 0, SEEK_END);
    size = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    data = nullptr;
    if (size > 0 && size <= 8 * 1024 * 1024) {
        data = (char *)malloc((size_t)size + 1u);
        if (data != (char *)0) {
            size_t got = fread(data, 1u, (size_t)size, fp);
            if (got == (size_t)size) {
                size_t i;
                size_t nlen = strlen(needle);
                data[size] = '\0';
                for (i = 0; i + nlen <= (size_t)size; i++) {
                    if (memcmp(data + i, needle, nlen) == 0) {
                        found = 1;
                        break;
                    }
                }
            }
            free(data);
        }
    }
    fclose(fp);
    return found;
}

static int save_screenshot(SDL_Renderer *r, const char *path) {
    SDL_Surface *shot;
    int ok;
    if (path == (const char *)0 || path[0] == '\0')
        return 0;
    shot = SDL_RenderReadPixels(r, (const SDL_Rect *)0);
    if (shot == (SDL_Surface *)0)
        return 0;
    ok = SDL_SaveBMP(shot, path) ? 1 : 0;
    SDL_DestroySurface(shot);
    return ok;
}

typedef struct ProofArgs {
    const char *fixture;
    const char *html_path;
    const char *shot_split;
    const char *shot_preview;
    const char *shot_lower;
    const char *out_md;
} ProofArgs;

/* Scripted proof run: drives the same editing and action functions the window
 * uses, writes the export and two screenshots, and prints one machine line. */
static int run_proof(const ProofArgs *pa) {
    Editor ed;
    SDL_Window *win = (SDL_Window *)0;
    SDL_Renderer *ren = (SDL_Renderer *)0;
    int ok = 1;
    int replaced = 0;
    int case_ok = 0;
    int typed_ok = 0;
    int split_ok = 0;
    int theme_ok = 0;
    int slash_ok = 0;
    int undo_ok = 0;
    int html_bytes = 0;
    int html_checks = 0;
    int shots = 0;
    int headings_before = 0;
    int headings_after = 0;
    int outline_n = 0;
    int lines;
    int mode_before;
    MdOutlineEntry outline[128];
    static const char *const html_markers[] = {
        "<!DOCTYPE html>", "<h1>", "<h2>", "<strong>", "<em>", "<code>",
        "<table>", "type=\"checkbox\"", "alert-note", "<a href=", "<hr>",
        "<pre><code class=\"language-", "<blockquote>", "text-align:center",
        (const char *)0};
    const char *html_path =
        pa->html_path != (const char *)0 ? pa->html_path : "cedit-proof.html";
    editor_init(&ed);
    if (pa->fixture == (const char *)0 || !editor_open(&ed, pa->fixture)) {
        printf("CEDIT_PROOF ok=0 error=fixture\n");
        editor_drop(&ed);
        return 1;
    }
    editor_parse(&ed);
    md_outline(&ed.md, outline, 128);
    headings_before = md_outline(&ed.md, outline, 128);
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        printf("CEDIT_PROOF ok=0 error=sdl-init\n");
        editor_drop(&ed);
        return 1;
    }
    win = SDL_CreateWindow("cedit proof", (int)(LOG_W * WIN_SCALE),
                           (int)(LOG_H * WIN_SCALE), 0);
    if (win == (SDL_Window *)0) {
        printf("CEDIT_PROOF ok=0 error=window\n");
        SDL_Quit();
        editor_drop(&ed);
        return 1;
    }
    ren = SDL_CreateRenderer(win, (const char *)0);
    if (ren == (SDL_Renderer *)0) {
        printf("CEDIT_PROOF ok=0 error=renderer\n");
        SDL_DestroyWindow(win);
        SDL_Quit();
        editor_drop(&ed);
        return 1;
    }
    SDL_SetRenderScale(ren, WIN_SCALE, WIN_SCALE);
    /* 1. Scripted edit: type a heading at the top through the text-input path. */
    cd_move_to(&ed.doc, 0, 0);
    editor_type_text(&ed, "## Proof Edit\n");
    typed_ok = cedit_doc_len(&ed.doc) > strlen("## Proof Edit\n") &&
               memcmp(cedit_doc_data(&ed.doc), "## Proof Edit\n", 14u) == 0;
    editor_parse(&ed);
    headings_after = md_outline(&ed.md, outline, 128);
    if (headings_after != headings_before + 1)
        typed_ok = 0;
    /* 2. Find & replace (match case); the fixture has "alpha" twice and one
     * "Alpha" that must survive a case-sensitive replacement. */
    snprintf(ed.find_query, sizeof(ed.find_query), "alpha");
    ed.find_query_len = 5;
    snprintf(ed.find_repl, sizeof(ed.find_repl), "omega");
    ed.find_repl_len = 5;
    ed.match_case = 1;
    replaced = editor_replace_all(&ed);
    case_ok = (replaced == 2 && cd_count_matches(&ed.doc, "Alpha", 1) == 1 &&
               cd_count_matches(&ed.doc, "omega", 1) == 2)
                  ? 1
                  : 0;
    /* 3. Toggle split with the action key handler's action. */
    mode_before = ed.mode;
    act_editor(&ed, ACT_TOGGLE_SPLIT);
    split_ok = mode_before == 1 && ed.mode == 0;
    act_editor(&ed, ACT_TOGGLE_SPLIT);
    if (ed.mode != 1)
        split_ok = 0;
    /* 4. Screenshot the split view in the dark theme. */
    render_frame(&ed, ren);
    SDL_RenderPresent(ren);
    if (save_screenshot(ren, pa->shot_split))
        shots++;
    /* 5. Theme toggle and a preview-only screenshot in the light theme. */
    act_editor(&ed, ACT_TOGGLE_THEME);
    theme_ok = ed.theme == 1;
    act_editor(&ed, ACT_MODE_PREVIEW);
    render_frame(&ed, ren);
    SDL_RenderPresent(ren);
    if (save_screenshot(ren, pa->shot_preview))
        shots++;
    /* Light-theme preview scrolled down to the alerts and table. */
    if (pa->shot_lower != (const char *)0) {
        ed.preview_scroll = 400;
        render_frame(&ed, ren);
        SDL_RenderPresent(ren);
        if (save_screenshot(ren, pa->shot_lower))
            shots++;
    }
    /* 5b. Slash command on an empty line: "/" then "head", pick Heading 2. */
    act_editor(&ed, ACT_MODE_SPLIT);
    cd_move_to(&ed.doc, cedit_doc_len(&ed.doc), 0);
    editor_type_text(&ed, "\n");
    editor_type_text(&ed, "/");
    slash_ok = ed.slash_open == 1 ? 1 : 0;
    if (slash_ok) {
        size_t tail_len;
        const char *tail;
        editor_type_text(&ed, "head");
        ed.slash_sel = 1;
        editor_handle_key(&ed, SDL_SCANCODE_RETURN, (SDL_Keymod)0);
        editor_type_text(&ed, "Slash heading");
        tail = "## Slash heading";
        tail_len = strlen(tail);
        slash_ok = ed.slash_open == 0 && cedit_doc_len(&ed.doc) >= tail_len &&
                   memcmp(cedit_doc_data(&ed.doc) + cedit_doc_len(&ed.doc) -
                              tail_len,
                          tail, tail_len) == 0;
    }
    /* 5c. Undo/redo through the same action entry point as the shortcut. */
    {
        size_t len_before = cedit_doc_len(&ed.doc);
        act_editor(&ed, ACT_UNDO);
        undo_ok = cedit_doc_len(&ed.doc) != len_before ? 1 : 0;
        act_editor(&ed, ACT_REDO);
        if (cedit_doc_len(&ed.doc) != len_before)
            undo_ok = 0;
    }
    /* 6. HTML export (back in the dark theme, which is the document default). */
    act_editor(&ed, ACT_MODE_SPLIT);
    act_editor(&ed, ACT_TOGGLE_THEME);
    if (editor_export_to(&ed, html_path)) {
        FILE *fp = fopen(html_path, "rb");
        if (fp != (FILE *)0) {
            fseek(fp, 0, SEEK_END);
            html_bytes = (int)ftell(fp);
            fclose(fp);
        }
    }
    {
        int k;
        for (k = 0; html_markers[k] != (const char *)0; k++) {
            if (file_contains(html_path, html_markers[k]))
                html_checks++;
        }
    }
    if (pa->out_md != (const char *)0)
        cd_save_file(&ed.doc, pa->out_md);
    editor_parse(&ed);
    outline_n = md_outline(&ed.md, outline, 128);
    lines = cd_line_count(&ed.doc);
    if (headings_before <= 0 || !typed_ok || !case_ok || !split_ok ||
        !theme_ok || !slash_ok || !undo_ok || html_bytes <= 0 ||
        html_checks < 12 || shots < 2)
        ok = 0;
    printf("CEDIT_PROOF ok=%d fixture=%s lines=%d headings=%d outline=%d "
           "replaced=%d case_sensitive=%d typed=%d split_toggle=%d "
           "theme_toggle=%d html_bytes=%d html_checks=%d shots=%d slash=%d "
           "undo_redo=%d\n",
           ok, pa->fixture, lines, headings_after, outline_n, replaced,
           case_ok, typed_ok, split_ok, theme_ok, html_bytes, html_checks,
           shots, slash_ok, undo_ok);
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    editor_drop(&ed);
    return ok ? 0 : 1;
}

/* ---- headless export (no window, no SDL) --------------------------------- */

static int run_export(const char *in_path, const char *out_path, int light) {
    CeditDoc doc;
    MdDoc md;
    CeditBuf html;
    int ok = 0;
    char title[200];
    const char *base;
    cd_init(&doc);
    if (cd_load_file(&doc, in_path) != 0) {
        fprintf(stderr, "cedit: cannot read %s\n", in_path);
        cd_drop(&doc);
        return 1;
    }
    md_init(&md);
    md_parse(&md, doc.buf.data, doc.buf.len);
    base = strrchr(in_path, '/');
    base = base != (const char *)0 ? base + 1 : in_path;
    snprintf(title, sizeof(title), "%s", base);
    cb_init(&html);
    md_write_html_document(&md, title, light ? 0 : 1, &html);
    ok = write_whole_file(out_path, html.data, html.len);
    printf("CEDIT_EXPORT ok=%d in=%s out=%s bytes=%d\n", ok, in_path, out_path,
           (int)html.len);
    cb_free(&html);
    md_drop(&md);
    cd_drop(&doc);
    return ok ? 0 : 1;
}

static void print_usage(void) {
    printf("cedit - FullBleed-style Markdown editor in modern C+\n"
           "\n"
           "Usage:\n"
           "  cedit [file.md]              open the editor\n"
           "  cedit --export in.md out.html [--light]   headless HTML export\n"
           "  cedit --proof --fixture in.md [--html out.html]\n"
           "               [--shot-split split.bmp] [--shot-preview preview.bmp]\n"
           "               [--shot-lower lower.bmp] [--out-md edited.md]\n"
           "  cedit --version | --help\n"
           "\n"
           "Keys: Cmd/Ctrl+S save, Cmd/Ctrl+E export, Cmd/Ctrl+F find,\n"
           "      Cmd/Ctrl+H replace, Cmd/Ctrl+T theme, Cmd/Ctrl+B outline,\n"
           "      Cmd/Ctrl+\\ toggle split, Cmd/Ctrl+1/2/3 source/split/preview,\n"
           "      Cmd/Ctrl+Z undo, Cmd/Ctrl+Shift+Z redo.  Type / on an empty\n"
           "      line for slash commands.\n");
}

int main(int argc, char **argv) {
    int i;
    int proof = 0;
    int light = 0;
    int export_only = 0;
    const char *file = nullptr;
    const char *export_in = nullptr;
    const char *export_out = nullptr;
    ProofArgs pa;
    memset(&pa, 0, sizeof(pa));
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--proof") == 0) {
            proof = 1;
        } else if (strcmp(argv[i], "--fixture") == 0 && i + 1 < argc) {
            pa.fixture = argv[++i];
        } else if (strcmp(argv[i], "--html") == 0 && i + 1 < argc) {
            pa.html_path = argv[++i];
        } else if (strcmp(argv[i], "--shot-split") == 0 && i + 1 < argc) {
            pa.shot_split = argv[++i];
        } else if (strcmp(argv[i], "--shot-preview") == 0 && i + 1 < argc) {
            pa.shot_preview = argv[++i];
        } else if (strcmp(argv[i], "--shot-lower") == 0 && i + 1 < argc) {
            pa.shot_lower = argv[++i];
        } else if (strcmp(argv[i], "--out-md") == 0 && i + 1 < argc) {
            pa.out_md = argv[++i];
        } else if (strcmp(argv[i], "--export") == 0 && i + 2 < argc) {
            export_only = 1;
            export_in = argv[++i];
            export_out = argv[++i];
        } else if (strcmp(argv[i], "--light") == 0) {
            light = 1;
        } else if (strcmp(argv[i], "--version") == 0) {
            printf("cedit 0.1.0 (C+ %s)\n", "0.3.3-alpha");
            return 0;
        } else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            print_usage();
            return 0;
        } else if (argv[i][0] != '-') {
            file = argv[i];
        } else {
            fprintf(stderr, "cedit: unknown option %s\n", argv[i]);
            print_usage();
            return 2;
        }
    }
    if (export_only) {
        if (pa.fixture != (const char *)0)
            return run_proof(&pa);
        return run_export(export_in, export_out, light);
    }
    if (proof) {
        if (pa.shot_split == (const char *)0)
            pa.shot_split = "cedit-split.bmp";
        if (pa.shot_preview == (const char *)0)
            pa.shot_preview = "cedit-preview.bmp";
        return run_proof(&pa);
    }
    {
        SDL_Window *win;
        SDL_Renderer *ren;
        Editor ed;
        int running = 1;
        if (!SDL_Init(SDL_INIT_VIDEO)) {
            fprintf(stderr, "cedit: SDL_Init failed: %s\n", SDL_GetError());
            return 1;
        }
        win = SDL_CreateWindow("cedit - Markdown editor",
                               (int)(LOG_W * WIN_SCALE),
                               (int)(LOG_H * WIN_SCALE), 0);
        if (win == (SDL_Window *)0) {
            fprintf(stderr, "cedit: window failed: %s\n", SDL_GetError());
            SDL_Quit();
            return 1;
        }
        ren = SDL_CreateRenderer(win, (const char *)0);
        if (ren == (SDL_Renderer *)0) {
            fprintf(stderr, "cedit: renderer failed: %s\n", SDL_GetError());
            SDL_DestroyWindow(win);
            SDL_Quit();
            return 1;
        }
        SDL_SetRenderScale(ren, WIN_SCALE, WIN_SCALE);
        SDL_StartTextInput(win);
        editor_init(&ed);
        ed.th = theme_for(0);
        if (file != (const char *)0) {
            if (!editor_open(&ed, file))
                editor_flash(&ed, "Could not open file");
        } else {
            static const char *welcome =
                "# cedit\n\n"
                "A Markdown editor written in modern C+.\n\n"
                "## Try it\n\n"
                "- **Source**, **Split** and **Preview** modes\n"
                "- `Cmd/Ctrl+F` find, `Cmd/Ctrl+H` replace\n"
                "- `Cmd/Ctrl+T` theme, `Cmd/Ctrl+E` export HTML\n"
                "- Type `/` on an empty line for slash commands\n\n"
                "> Press `Cmd/Ctrl+S` to save this file.\n\n"
                "![cedit](https://example.com/cedit.png)\n";
            cd_set_doc(&ed.doc, welcome, strlen(welcome));
            editor_touch(&ed);
        }
        while (running && !ed.quit) {
            SDL_Event ev;
            Layout L;
            compute_layout(&ed, &L);
            while (SDL_PollEvent(&ev)) {
                if (ev.type == SDL_EVENT_QUIT) {
                    running = 0;
                } else if (ev.type == SDL_EVENT_TEXT_INPUT) {
                    editor_type_text(&ed, ev.text.text);
                } else if (ev.type == SDL_EVENT_KEY_DOWN) {
                    editor_handle_key(&ed, ev.key.scancode,
                                      (SDL_Keymod)ev.key.mod);
                } else if (ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
                    if (ev.button.button == SDL_BUTTON_LEFT) {
                        int mx = (int)(ev.button.x / WIN_SCALE);
                        int my = (int)(ev.button.y / WIN_SCALE);
                        compute_layout(&ed, &L);
                        ed.button_down = 1;
                        {
                            SDL_Keymod km = SDL_GetModState();
                            mouse_press(&ed, &L, mx, my,
                                        (km & SDL_KMOD_SHIFT) != 0);
                        }
                    }
                } else if (ev.type == SDL_EVENT_MOUSE_BUTTON_UP) {
                    ed.button_down = 0;
                    ed.dragging = 0;
                } else if (ev.type == SDL_EVENT_MOUSE_MOTION) {
                    int mx = (int)(ev.motion.x / WIN_SCALE);
                    int my = (int)(ev.motion.y / WIN_SCALE);
                    compute_layout(&ed, &L);
                    mouse_motion(&ed, &L, mx, my);
                } else if (ev.type == SDL_EVENT_MOUSE_WHEEL) {
                    float wmx = 0.0f;
                    float wmy = 0.0f;
                    int mx;
                    int my;
                    int step;
                    SDL_GetMouseState(&wmx, &wmy);
                    mx = (int)(wmx / WIN_SCALE);
                    my = (int)(wmy / WIN_SCALE);
                    step = (int)ev.wheel.y * -24;
                    compute_layout(&ed, &L);
                    if (hit(L.source, mx, my) && ed.mode != 2) {
                        ed.src_top -= (int)ev.wheel.y * 3;
                        if (ed.src_top < 0)
                            ed.src_top = 0;
                    } else if (hit(L.preview, mx, my) && ed.mode != 0) {
                        int max_scroll = ed.preview_content_h - L.preview.h;
                        ed.preview_scroll += step;
                        if (ed.preview_scroll < 0)
                            ed.preview_scroll = 0;
                        if (max_scroll < 0)
                            max_scroll = 0;
                        if (ed.preview_scroll > max_scroll)
                            ed.preview_scroll = max_scroll;
                    }
                }
            }
            if (ed.message_ticks > 0)
                ed.message_ticks--;
            render_frame(&ed, ren);
            SDL_RenderPresent(ren);
            SDL_Delay(8);
        }
        SDL_StopTextInput(win);
        SDL_DestroyRenderer(ren);
        SDL_DestroyWindow(win);
        SDL_Quit();
        editor_drop(&ed);
    }
    return 0;
}
