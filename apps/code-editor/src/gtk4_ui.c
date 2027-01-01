/* GTK4 + GtkSourceView implementation of the code-editor shell.
 * Every gtk/gtk.h and gtksourceview/gtksource.h include lives here and nowhere
 * else: the C+ application only sees gtk4_ui.h (through gtk_app.hp). */
#include <gtk/gtk.h>
#include <gtksourceview/gtksource.h>
#include <glib/gstdio.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "gtk4_ui.h"

#define ED_MAX_FILE_BYTES (32 * 1024 * 1024)
#define ED_MAX_MENUS 8

#define ED_THEME_DARK "dark"
#define ED_THEME_LIGHT "light"

typedef struct {
    char *name;
    GMenu *menu;
} ed_menu;

typedef struct {
    struct ed_window *win;
    int action;
} ed_binding;

#define ED_UNDO_MAX 256

typedef struct {
    int kind; /* 0 = insert, 1 = erase, 2 = replace */
    int offset;
    int len;
    char *text;
    int len2;
    char *text2;
} ed_undo_entry;

typedef struct {
    struct ed_window *win;
    GtkSourceBuffer *buffer;
    GtkSourceView *view;
    GtkWidget *scroll;
    GtkWidget *tab_box;
    GtkWidget *tab_title;
    GtkWidget *tab_close;
    char *path;
    char *untitled;
    char *lang_id;
    char *lang_name;
    int dirty;
    int language_known;
    gulong modified_handler;
    gulong cursor_handler;
    ed_undo_entry undo[ED_UNDO_MAX];
    int undo_count;
    int undo_pos;
    int undo_suppress;
    int coalesce;
    gint64 last_edit_ms;
} ed_doc;

typedef struct ed_window {
    GtkApplication *application;
    GtkWindow *window;
    GtkWidget *menubar;
    GMenu *menubar_model;
    GPtrArray *menus;
    GtkWidget *toolbar;
    GtkWidget *notebook;
    GtkWidget *explorer_slot;
    GtkWidget *find_bar;
    GtkWidget *find_row;
    GtkWidget *replace_row;
    GtkWidget *find_entry;
    GtkWidget *replace_entry;
    GtkWidget *find_status;
    GtkWidget *case_toggle;
    GtkWidget *goto_bar;
    GtkWidget *goto_entry;
    GtkWidget *status_left;
    GtkWidget *status_right;
    GtkWidget *status_bar;
    GtkWidget *output_view;
    GtkTextBuffer *output_buffer;
    GtkCssProvider *css;
    GtkSourceLanguageManager *languages;
    GtkSourceStyleSchemeManager *schemes;
    GPtrArray *docs;
    int active;
    int untitled_seq;
    char *data_dir;
    char *theme;
    char *explorer_root;
    char *text_cache;
    char *error;
    int part_flags;
    int action_count;
    int last_action;
    int switching;
    int close_pending;
    ed_action_handler handler;
    void *handler_data;
} ed_window;

/* --- helpers --------------------------------------------------------- */

static void set_error(ed_window *win, const char *format, ...) {
    va_list args;
    if (!win)
        return;
    g_free(win->error);
    va_start(args, format);
    win->error = g_strdup_vprintf(format, args);
    va_end(args);
}

static void notify(ed_window *win, int action) {
    if (!win)
        return;
    win->last_action = action;
    win->action_count++;
    if (win->handler)
        win->handler(win->handler_data, action);
}

static ed_doc *active_doc(ed_window *win) {
    if (!win || !win->docs)
        return NULL;
    if (win->active < 0 || win->active >= (int)win->docs->len)
        return NULL;
    return (ed_doc *)g_ptr_array_index(win->docs, win->active);
}

/* UTF-8 byte offset <-> GTK character offset conversion. Offsets are clamped
 * to the text extent and to a character boundary so a stale index is safe. */
static int chars_to_bytes(const char *text, int chars) {
    const char *p;
    if (!text || chars <= 0)
        return 0;
    p = g_utf8_offset_to_pointer(text, (glong)chars);
    return (int)(p - text);
}

static int bytes_to_chars(const char *text, int bytes) {
    const char *p;
    const char *end;
    if (!text || bytes <= 0)
        return 0;
    end = text + strlen(text);
    p = text + (gsize)bytes;
    if (p > end)
        p = end;
    while (p > text && ((*p & 0xC0) == 0x80))
        p--;
    return (int)g_utf8_pointer_to_offset(text, p);
}

static void binding_free(gpointer data, GClosure *closure) {
    (void)closure;
    g_free(data);
}

static void on_action_activate(GSimpleAction *action, GVariant *parameter,
                               gpointer data) {
    ed_binding *binding = (ed_binding *)data;
    (void)action;
    (void)parameter;
    if (binding && binding->win)
        notify(binding->win, binding->action);
}

static int register_action(ed_window *win, int action, char *out_name,
                           size_t out_size) {
    char name[32];
    g_snprintf(name, sizeof name, "act-%d", action);
    g_snprintf(out_name, out_size, "win.%s", name);
    if (g_action_map_lookup_action(G_ACTION_MAP(win->window), name))
        return 1;
    GSimpleAction *simple = g_simple_action_new(name, NULL);
    if (!simple)
        return 0;
    ed_binding *binding = g_new0(ed_binding, 1);
    binding->win = win;
    binding->action = action;
    g_signal_connect_data(simple, "activate", G_CALLBACK(on_action_activate),
                          binding, binding_free, (GConnectFlags)0);
    g_action_map_add_action(G_ACTION_MAP(win->window), G_ACTION(simple));
    g_object_unref(simple);
    return 1;
}

static void rebuild_menubar(ed_window *win) {
    if (!win->menubar_model)
        win->menubar_model = g_menu_new();
    g_menu_remove_all(win->menubar_model);
    for (guint i = 0; i < win->menus->len; i++) {
        ed_menu *menu = (ed_menu *)g_ptr_array_index(win->menus, i);
        g_menu_append_submenu(win->menubar_model, menu->name,
                              G_MENU_MODEL(menu->menu));
    }
    gtk_popover_menu_bar_set_menu_model(GTK_POPOVER_MENU_BAR(win->menubar),
                                        G_MENU_MODEL(win->menubar_model));
#if defined(__APPLE__)
    if (win->application && win->menus->len > 0)
        gtk_application_set_menubar(win->application,
                                    G_MENU_MODEL(win->menubar_model));
#endif
}

static ed_menu *find_menu(ed_window *win, const char *name) {
    for (guint i = 0; i < win->menus->len; i++) {
        ed_menu *menu = (ed_menu *)g_ptr_array_index(win->menus, i);
        if (strcmp(menu->name, name) == 0)
            return menu;
    }
    return NULL;
}

int ed_add_menu(void *handle, const char *menu_name, const char *label,
                int action) {
    ed_window *win = (ed_window *)handle;
    char detailed[64];
    if (!win || !menu_name || !label || !*menu_name || !*label)
        return 0;
    if (!win->menubar || !win->menubar_model)
        return 0;
    ed_menu *menu = find_menu(win, menu_name);
    if (!menu) {
        if (win->menus->len >= ED_MAX_MENUS)
            return 0;
        menu = g_new0(ed_menu, 1);
        menu->name = g_strdup(menu_name);
        menu->menu = g_menu_new();
        g_ptr_array_add(win->menus, menu);
    }
    if (action != 0) {
        if (!register_action(win, action, detailed, sizeof detailed))
            return 0;
        g_menu_append(menu->menu, label, detailed);
    } else {
        g_menu_append(menu->menu, label, NULL);
    }
    rebuild_menubar(win);
    return 1;
}

static void on_toolbar_clicked(GtkButton *button, gpointer data) {
    ed_binding *binding = (ed_binding *)data;
    (void)button;
    if (binding && binding->win)
        notify(binding->win, binding->action);
}

int ed_add_toolbar_button(void *handle, const char *label, int action) {
    ed_window *win = (ed_window *)handle;
    if (!win || !win->toolbar || !label || !*label)
        return 0;
    GtkWidget *button = gtk_button_new_with_label(label);
    if (!button)
        return 0;
    gtk_widget_add_css_class(button, "flat");
    ed_binding *binding = g_new0(ed_binding, 1);
    binding->win = win;
    binding->action = action;
    g_signal_connect_data(button, "clicked", G_CALLBACK(on_toolbar_clicked),
                          binding, binding_free, (GConnectFlags)0);
    gtk_box_append(GTK_BOX(win->toolbar), button);
    return 1;
}

/* --- themes and languages --------------------------------------------- */

static const char *ED_CSS =
    "window.ed-dark { background-color: #1b1d26; color: #d7dae0; }\n"
    "window.ed-dark .ed-toolbar { background-color: #232633; }\n"
    "window.ed-dark .ed-toolbar button { color: #d7dae0; }\n"
    "window.ed-dark .ed-tabs > header { background-color: #161821; }\n"
    "window.ed-dark .ed-tabs > header > tabs > tab { background-color: #1f2230; color: #b9c0cc; }\n"
    "window.ed-dark .ed-tabs > header > tabs > tab:checked { background-color: #2f3550; color: #ffffff; }\n"
    "window.ed-dark .ed-tabs > header > tabs > tab button { color: #b9c0cc; }\n"
    "window.ed-dark .ed-status { background-color: #14161d; color: #b9c0cc; }\n"
    "window.ed-dark .ed-findbar { background-color: #232633; color: #d7dae0; }\n"
    "window.ed-dark .ed-findbar entry { background-color: #14161d; color: #e8edf9; }\n"
    "window.ed-dark .ed-explorer { background-color: #191b24; color: #c7cdd8; }\n"
    "window.ed-dark .ed-output { background-color: #14161d; color: #b9c0cc; }\n"
    "window.ed-dark .ed-gotobar { background-color: #232633; color: #d7dae0; }\n"
    "window.ed-dark .ed-gotobar entry { background-color: #14161d; color: #e8edf9; }\n"
    ".ed-status { padding: 3px 10px; font-size: 12px; }\n"
    ".ed-findbar { padding: 4px 6px; }\n"
    ".ed-output { padding: 4px 8px; font-size: 12px; }\n"
    ".ed-gotobar { padding: 4px 6px; }\n"
    ".ed-tab-title { font-size: 12px; }\n";

static GtkSourceStyleScheme *scheme_for_theme(ed_window *win, const char *theme) {
    if (!win->schemes)
        return NULL;
    if (theme && strcmp(theme, ED_THEME_LIGHT) == 0)
        return gtk_source_style_scheme_manager_get_scheme(win->schemes, "classic");
    return gtk_source_style_scheme_manager_get_scheme(win->schemes, "oblivion");
}

static void apply_theme_to_docs(ed_window *win, const char *theme) {
    GtkSourceStyleScheme *scheme = scheme_for_theme(win, theme);
    for (guint i = 0; i < win->docs->len; i++) {
        ed_doc *doc = (ed_doc *)g_ptr_array_index(win->docs, i);
        if (scheme)
            gtk_source_buffer_set_style_scheme(doc->buffer, scheme);
        if (theme && strcmp(theme, ED_THEME_DARK) == 0)
            gtk_widget_add_css_class(GTK_WIDGET(doc->view), "ed-dark-view");
        else
            gtk_widget_remove_css_class(GTK_WIDGET(doc->view), "ed-dark-view");
    }
    if (win->window) {
        if (theme && strcmp(theme, ED_THEME_DARK) == 0)
            gtk_widget_add_css_class(GTK_WIDGET(win->window), "ed-dark");
        else
            gtk_widget_remove_css_class(GTK_WIDGET(win->window), "ed-dark");
    }
}

const char *ed_set_theme(void *handle, const char *name) {
    ed_window *win = (ed_window *)handle;
    const char *chosen = ED_THEME_LIGHT;
    if (!win)
        return "";
    if (name && strcmp(name, ED_THEME_DARK) == 0)
        chosen = ED_THEME_DARK;
    g_free(win->theme);
    win->theme = g_strdup(chosen);
    apply_theme_to_docs(win, chosen);
    return win->theme;
}

const char *ed_current_theme(const void *handle) {
    const ed_window *win = (const ed_window *)handle;
    if (!win || !win->theme)
        return ED_THEME_LIGHT;
    return win->theme;
}

int ed_set_data_dir(void *handle, const char *dir) {
    ed_window *win = (ed_window *)handle;
    char *lang_dir;
    char *style_dir;
    if (!win || !dir || !*dir)
        return 0;
    g_free(win->data_dir);
    win->data_dir = g_strdup(dir);
    lang_dir = g_build_filename(dir, "language-specs", NULL);
    style_dir = g_build_filename(dir, "styles", NULL);
    win->languages = gtk_source_language_manager_get_default();
    gtk_source_language_manager_append_search_path(win->languages, lang_dir);
    win->schemes = gtk_source_style_scheme_manager_get_default();
    gtk_source_style_scheme_manager_append_search_path(win->schemes, style_dir);
    if (win->theme)
        apply_theme_to_docs(win, win->theme);
    g_free(lang_dir);
    g_free(style_dir);
    return 1;
}

static void doc_apply_language(ed_window *win, ed_doc *doc,
                               GtkSourceLanguage *language) {
    if (!doc || !language) {
        if (doc) {
            gtk_source_buffer_set_language(doc->buffer, NULL);
            g_free(doc->lang_id);
            g_free(doc->lang_name);
            doc->lang_id = g_strdup("plain");
            doc->lang_name = g_strdup("Plain Text");
            doc->language_known = 1;
        }
        return;
    }
    gtk_source_buffer_set_language(doc->buffer, language);
    gtk_source_buffer_set_highlight_syntax(doc->buffer, TRUE);
    g_free(doc->lang_id);
    g_free(doc->lang_name);
    doc->lang_id = g_strdup(gtk_source_language_get_id(language));
    doc->lang_name = g_strdup(gtk_source_language_get_name(language));
    doc->language_known = 1;
    (void)win;
}

static void doc_guess_language(ed_window *win, ed_doc *doc, const char *path) {
    GtkSourceLanguage *language = NULL;
    if (!win || !win->languages || !doc)
        return;
    if (path && *path)
        language = gtk_source_language_manager_guess_language(win->languages,
                                                              path, NULL);
    doc_apply_language(win, doc, language);
}

/* --- document management ---------------------------------------------- */

static char *doc_display_name(ed_doc *doc) {
    if (doc->path && *doc->path) {
        const char *base = strrchr(doc->path, '/');
        return g_strdup(base ? base + 1 : doc->path);
    }
    return g_strdup(doc->untitled ? doc->untitled : "Untitled");
}

static void doc_update_tab(ed_window *win, ed_doc *doc) {
    char *name;
    char *label;
    if (!doc)
        return;
    name = doc_display_name(doc);
    label = doc->dirty ? g_strdup_printf("%s *", name) : g_strdup(name);
    gtk_label_set_text(GTK_LABEL(doc->tab_title), label);
    g_free(label);
    g_free(name);
    (void)win;
}

static void doc_set_dirty(ed_window *win, ed_doc *doc, int dirty) {
    if (!doc)
        return;
    if (doc->dirty == dirty)
        return;
    doc->dirty = dirty;
    doc_update_tab(win, doc);
    if (doc == active_doc(win))
        notify(win, ED_ACTION_DIRTY_CHANGED);
}

static void doc_undo_push(ed_doc *doc, int kind, int offset, const char *text,
                          int len, const char *text2, int len2) {
    int i;
    ed_undo_entry *e;
    if (doc->undo_pos < doc->undo_count) {
        for (i = doc->undo_pos; i < doc->undo_count; i++) {
            g_free(doc->undo[i].text);
            g_free(doc->undo[i].text2);
            doc->undo[i].text = NULL;
            doc->undo[i].text2 = NULL;
        }
        doc->undo_count = doc->undo_pos;
    }
    if (doc->undo_count >= ED_UNDO_MAX) {
        g_free(doc->undo[0].text);
        g_free(doc->undo[0].text2);
        memmove(&doc->undo[0], &doc->undo[1],
                (size_t)(ED_UNDO_MAX - 1) * sizeof(ed_undo_entry));
        doc->undo_count = ED_UNDO_MAX - 1;
        doc->undo_pos = doc->undo_count;
    }
    e = &doc->undo[doc->undo_count];
    e->kind = kind;
    e->offset = offset;
    e->len = len;
    e->text = (len > 0 && text) ? g_strndup(text, (gsize)len) : NULL;
    e->len2 = len2;
    e->text2 = (len2 > 0 && text2) ? g_strndup(text2, (gsize)len2) : NULL;
    doc->undo_count++;
    doc->undo_pos = doc->undo_count;
}

static void doc_record_insert(ed_doc *doc, int offset, const char *text,
                              int bytes) {
    gint64 now = g_get_monotonic_time() / 1000;
    int chars = (int)g_utf8_strlen(text, bytes);
    if (doc->undo_suppress || bytes <= 0)
        return;
    if (doc->coalesce >= 0 && doc->undo_count > 0 &&
        doc->undo_pos == doc->undo_count && now - doc->last_edit_ms < 600 &&
        doc->undo[doc->undo_count - 1].kind == 0 &&
        doc->undo[doc->undo_count - 1].offset +
                (int)g_utf8_strlen(doc->undo[doc->undo_count - 1].text, -1) ==
            offset &&
        chars <= 4 && doc->coalesce == 0) {
        ed_undo_entry *e = &doc->undo[doc->undo_count - 1];
        char *joined = g_strconcat(e->text ? e->text : "", text, NULL);
        g_free(e->text);
        e->text = joined;
        e->len = (int)strlen(joined);
        doc->last_edit_ms = now;
        return;
    }
    doc_undo_push(doc, 0, offset, text, bytes, NULL, 0);
    doc->last_edit_ms = now;
    doc->coalesce = 0;
}

static void doc_record_erase(ed_doc *doc, int offset, const char *text,
                             int bytes) {
    gint64 now = g_get_monotonic_time() / 1000;
    if (doc->undo_suppress || bytes <= 0)
        return;
    if (doc->coalesce >= 0 && doc->undo_count > 0 &&
        doc->undo_pos == doc->undo_count && now - doc->last_edit_ms < 600 &&
        doc->undo[doc->undo_count - 1].kind == 1 &&
        doc->undo[doc->undo_count - 1].offset == offset && bytes <= 4 &&
        doc->coalesce == 1) {
        ed_undo_entry *e = &doc->undo[doc->undo_count - 1];
        char *joined = g_strconcat(text, e->text ? e->text : "", NULL);
        g_free(e->text);
        e->text = joined;
        e->len = (int)strlen(joined);
        doc->last_edit_ms = now;
        return;
    }
    doc_undo_push(doc, 1, offset, text, bytes, NULL, 0);
    doc->last_edit_ms = now;
    doc->coalesce = 1;
}

static void on_buffer_insert(GtkTextBuffer *buffer, GtkTextIter *location,
                             char *text, int len, gpointer data) {
    ed_doc *doc = (ed_doc *)data;
    (void)buffer;
    if (!doc || doc->undo_suppress || doc->win->switching)
        return;
    doc_record_insert(doc, gtk_text_iter_get_offset(location), text, len);
}

static void on_buffer_delete(GtkTextBuffer *buffer, GtkTextIter *start,
                             GtkTextIter *end, gpointer data) {
    ed_doc *doc = (ed_doc *)data;
    char *removed;
    int offset;
    if (!doc || doc->undo_suppress || doc->win->switching)
        return;
    offset = gtk_text_iter_get_offset(start);
    removed = gtk_text_buffer_get_text(buffer, start, end, TRUE);
    doc_record_erase(doc, offset, removed, (int)strlen(removed));
    g_free(removed);
}

static void on_modified_changed(GtkTextBuffer *buffer, gpointer data) {
    ed_doc *doc = (ed_doc *)data;
    ed_window *win;
    int dirty;
    if (!doc || !doc->win || !buffer)
        return;
    win = doc->win;
    if (win->switching)
        return;
    dirty = gtk_text_buffer_get_modified(buffer) ? 1 : 0;
    doc_set_dirty(win, doc, dirty);
}

static void on_cursor_moved(GObject *object, GParamSpec *pspec, gpointer data) {
    ed_doc *doc = (ed_doc *)data;
    ed_window *win;
    (void)object;
    (void)pspec;
    if (!doc || !doc->win)
        return;
    win = doc->win;
    if (win->switching)
        return;
    if (doc == active_doc(win))
        notify(win, ED_ACTION_CURSOR_MOVED);
}

static void on_tab_close_clicked(GtkButton *button, gpointer data) {
    ed_doc *doc = (ed_doc *)data;
    ed_window *win;
    int index;
    (void)button;
    if (!doc || !doc->win)
        return;
    win = doc->win;
    for (guint i = 0; i < win->docs->len; i++) {
        if ((ed_doc *)g_ptr_array_index(win->docs, i) == doc) {
            index = (int)i;
            if ((int)i != win->active)
                gtk_notebook_set_current_page(GTK_NOTEBOOK(win->notebook), (int)i);
            win->close_pending = index;
            notify(win, ED_ACTION_CLOSE_TAB);
            return;
        }
    }
}

static void on_switch_page(GtkNotebook *notebook, GtkWidget *page, guint num,
                           gpointer data) {
    ed_window *win = (ed_window *)data;
    (void)notebook;
    (void)page;
    win->active = (int)num;
    if (win->switching)
        return;
    notify(win, ED_ACTION_TAB_CHANGED);
}

static ed_doc *doc_create(ed_window *win, const char *untitled_name) {
    ed_doc *doc = g_new0(ed_doc, 1);
    doc->win = win;
    doc->untitled = g_strdup(untitled_name ? untitled_name : "Untitled");
    doc->lang_id = g_strdup("plain");
    doc->lang_name = g_strdup("Plain Text");
    doc->buffer = gtk_source_buffer_new(NULL);
    gtk_source_buffer_set_highlight_syntax(doc->buffer, TRUE);
    gtk_source_buffer_set_highlight_matching_brackets(doc->buffer, TRUE);
    doc->view = GTK_SOURCE_VIEW(gtk_source_view_new_with_buffer(doc->buffer));
    gtk_source_view_set_show_line_numbers(doc->view, TRUE);
    gtk_source_view_set_highlight_current_line(doc->view, TRUE);
    gtk_source_view_set_tab_width(doc->view, 4);
    gtk_source_view_set_insert_spaces_instead_of_tabs(doc->view, TRUE);
    gtk_source_view_set_auto_indent(doc->view, TRUE);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(doc->view), TRUE);
    gtk_widget_add_css_class(GTK_WIDGET(doc->view), "ed-editor");
    doc->scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(doc->scroll),
                                   GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(doc->scroll),
                                  GTK_WIDGET(doc->view));
    gtk_widget_set_hexpand(doc->scroll, TRUE);
    gtk_widget_set_vexpand(doc->scroll, TRUE);

    doc->tab_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    doc->tab_title = gtk_label_new("Untitled");
    gtk_widget_add_css_class(doc->tab_title, "ed-tab-title");
    doc->tab_close = gtk_button_new_from_icon_name("window-close-symbolic");
    gtk_button_set_has_frame(GTK_BUTTON(doc->tab_close), FALSE);
    gtk_widget_add_css_class(doc->tab_close, "flat");
    gtk_widget_set_tooltip_text(doc->tab_close, "Close tab");
    g_signal_connect(doc->tab_close, "clicked", G_CALLBACK(on_tab_close_clicked),
                     doc);
    gtk_box_append(GTK_BOX(doc->tab_box), doc->tab_title);
    gtk_box_append(GTK_BOX(doc->tab_box), doc->tab_close);

    doc->coalesce = -1;
    g_signal_connect(doc->buffer, "insert-text", G_CALLBACK(on_buffer_insert),
                     doc);
    g_signal_connect(doc->buffer, "delete-range", G_CALLBACK(on_buffer_delete),
                     doc);
    doc->modified_handler = g_signal_connect(doc->buffer, "modified-changed",
                                             G_CALLBACK(on_modified_changed),
                                             doc);
    doc->cursor_handler = g_signal_connect(doc->buffer, "notify::cursor-position",
                                           G_CALLBACK(on_cursor_moved), doc);

    if (win->theme) {
        GtkSourceStyleScheme *scheme = scheme_for_theme(win, win->theme);
        if (scheme)
            gtk_source_buffer_set_style_scheme(doc->buffer, scheme);
    }
    g_ptr_array_add(win->docs, doc);
    gtk_notebook_append_page(GTK_NOTEBOOK(win->notebook), doc->scroll,
                             doc->tab_box);
    gtk_notebook_set_tab_reorderable(GTK_NOTEBOOK(win->notebook), doc->scroll,
                                     TRUE);
    doc_update_tab(win, doc);
    return doc;
}

static void doc_undo_clear(ed_doc *doc) {
    int i;
    for (i = 0; i < doc->undo_count; i++) {
        g_free(doc->undo[i].text);
        g_free(doc->undo[i].text2);
        doc->undo[i].text = NULL;
        doc->undo[i].text2 = NULL;
    }
    doc->undo_count = 0;
    doc->undo_pos = 0;
    doc->coalesce = -1;
}

static void doc_free(ed_doc *doc) {
    if (!doc)
        return;
    doc_undo_clear(doc);
    g_free(doc->path);
    g_free(doc->untitled);
    g_free(doc->lang_id);
    g_free(doc->lang_name);
    g_free(doc);
}

static int doc_index_of_path(ed_window *win, const char *path) {
    char *canonical;
    int found = -1;
    if (!win || !path)
        return -1;
    canonical = g_canonicalize_filename(path, NULL);
    for (guint i = 0; i < win->docs->len; i++) {
        ed_doc *doc = (ed_doc *)g_ptr_array_index(win->docs, i);
        if (doc->path) {
            char *other = g_canonicalize_filename(doc->path, NULL);
            int same = strcmp(other, canonical) == 0;
            g_free(other);
            if (same) {
                found = (int)i;
                break;
            }
        }
    }
    g_free(canonical);
    return found;
}

int ed_tab_count(const void *handle) {
    const ed_window *win = (const ed_window *)handle;
    return win && win->docs ? (int)win->docs->len : 0;
}

int ed_current_tab(const void *handle) {
    const ed_window *win = (const ed_window *)handle;
    return win ? win->active : -1;
}

int ed_new_tab(void *handle) {
    ed_window *win = (ed_window *)handle;
    ed_doc *doc;
    char name[32];
    int index;
    if (!win || !win->notebook)
        return -1;
    win->untitled_seq++;
    g_snprintf(name, sizeof name, "Untitled-%d", win->untitled_seq);
    doc = doc_create(win, name);
    index = (int)win->docs->len - 1;
    gtk_notebook_set_current_page(GTK_NOTEBOOK(win->notebook), index);
    gtk_widget_grab_focus(GTK_WIDGET(doc->view));
    return index;
}

int ed_set_text(void *handle, const char *text, int length) {
    ed_window *win = (ed_window *)handle;
    ed_doc *doc = active_doc(win);
    if (!doc)
        return 0;
    win->switching = 1;
    gtk_text_buffer_set_text(GTK_TEXT_BUFFER(doc->buffer),
                             text ? text : "", length < 0 ? -1 : length);
    gtk_text_buffer_set_modified(GTK_TEXT_BUFFER(doc->buffer), FALSE);
    doc_undo_clear(doc);
    doc->dirty = 0;
    doc_update_tab(win, doc);
    win->switching = 0;
    return 1;
}

int ed_open_file(void *handle, const char *path) {
    ed_window *win = (ed_window *)handle;
    GStatBuf info;
    char *contents = NULL;
    gsize length = 0;
    GError *error = NULL;
    int existing;
    ed_doc *doc;
    int index;
    if (!win || !win->notebook || !path || !*path)
        return -1;
    existing = doc_index_of_path(win, path);
    if (existing >= 0) {
        gtk_notebook_set_current_page(GTK_NOTEBOOK(win->notebook), existing);
        return existing;
    }
    if (g_stat(path, &info) != 0) {
        set_error(win, "cannot stat %s", path);
        return -1;
    }
    if (!g_file_test(path, G_FILE_TEST_IS_REGULAR)) {
        set_error(win, "%s is not a regular file", path);
        return -1;
    }
    if (info.st_size > (gint64)ED_MAX_FILE_BYTES) {
        set_error(win, "%s is larger than the %d byte editor limit", path,
                  ED_MAX_FILE_BYTES);
        return -1;
    }
    if (!g_file_get_contents(path, &contents, &length, &error)) {
        set_error(win, "cannot read %s: %s", path,
                  error ? error->message : "unknown error");
        g_clear_error(&error);
        return -1;
    }
    doc = doc_create(win, "Untitled");
    doc->path = g_strdup(path);
    win->switching = 1;
    gtk_text_buffer_set_text(GTK_TEXT_BUFFER(doc->buffer), contents,
                             (int)length);
    gtk_text_buffer_set_modified(GTK_TEXT_BUFFER(doc->buffer), FALSE);
    win->switching = 0;
    g_free(contents);
    doc_undo_clear(doc);
    doc->dirty = 0;
    doc_guess_language(win, doc, path);
    doc_update_tab(win, doc);
    index = (int)win->docs->len - 1;
    gtk_notebook_set_current_page(GTK_NOTEBOOK(win->notebook), index);
    g_clear_error(&error);
    return index;
}

static int write_document(ed_window *win, ed_doc *doc, const char *path) {
    GtkTextIter start, end;
    char *contents;
    GError *error = NULL;
    if (!win || !doc || !path || !*path)
        return 0;
    gtk_text_buffer_get_bounds(GTK_TEXT_BUFFER(doc->buffer), &start, &end);
    contents = gtk_text_buffer_get_text(GTK_TEXT_BUFFER(doc->buffer), &start,
                                        &end, TRUE);
    if (!g_file_set_contents(path, contents ? contents : "", -1, &error)) {
        set_error(win, "cannot write %s: %s", path,
                  error ? error->message : "unknown error");
        g_clear_error(&error);
        g_free(contents);
        return 0;
    }
    g_free(contents);
    g_free(doc->path);
    doc->path = g_strdup(path);
    doc_guess_language(win, doc, path);
    win->switching = 1;
    gtk_text_buffer_set_modified(GTK_TEXT_BUFFER(doc->buffer), FALSE);
    win->switching = 0;
    doc->dirty = 0;
    doc_update_tab(win, doc);
    g_clear_pointer(&win->error, g_free);
    return 1;
}

int ed_save_current(void *handle) {
    ed_window *win = (ed_window *)handle;
    ed_doc *doc = active_doc(win);
    if (!doc)
        return 0;
    if (!doc->path || !*doc->path)
        return 0;
    if (!write_document(win, doc, doc->path))
        return 0;
    notify(win, ED_ACTION_FILE_SAVED);
    return 1;
}

int ed_save_as(void *handle, const char *path) {
    ed_window *win = (ed_window *)handle;
    ed_doc *doc = active_doc(win);
    if (!doc || !path || !*path)
        return 0;
    if (!write_document(win, doc, path))
        return 0;
    notify(win, ED_ACTION_FILE_SAVED);
    return 1;
}

int ed_mark_clean(void *handle) {
    ed_window *win = (ed_window *)handle;
    ed_doc *doc = active_doc(win);
    if (!doc)
        return 0;
    win->switching = 1;
    gtk_text_buffer_set_modified(GTK_TEXT_BUFFER(doc->buffer), FALSE);
    win->switching = 0;
    doc_set_dirty(win, doc, 0);
    return 1;
}

int ed_is_dirty(const void *handle) {
    const ed_window *win = (const ed_window *)handle;
    ed_doc *doc = active_doc((ed_window *)win);
    return doc ? doc->dirty : 0;
}

void ed_close_tab_at(void *handle, int index) {
    ed_window *win = (ed_window *)handle;
    ed_doc *doc;
    if (!win || index < 0 || index >= (int)win->docs->len)
        return;
    doc = (ed_doc *)g_ptr_array_index(win->docs, index);
    win->switching = 1;
    gtk_notebook_remove_page(GTK_NOTEBOOK(win->notebook), index);
    g_ptr_array_remove_index(win->docs, (guint)index);
    win->switching = 0;
    if ((int)win->docs->len == 0) {
        win->active = -1;
    } else {
        int page = gtk_notebook_get_current_page(GTK_NOTEBOOK(win->notebook));
        if (page < 0)
            page = 0;
        if (page >= (int)win->docs->len)
            page = (int)win->docs->len - 1;
        win->active = page;
    }
    doc_free(doc);
    notify(win, ED_ACTION_TAB_CHANGED);
}

static void on_close_response(GObject *source, GAsyncResult *result, gpointer data) {
    ed_window *win = (ed_window *)data;
    GError *error = NULL;
    int response = gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(source), result,
                                                  &error);
    if (response == 1)
        notify(win, ED_ACTION_CONFIRM_DISCARD);
    else if (response == 2)
        notify(win, ED_ACTION_CONFIRM_SAVE);
    g_clear_error(&error);
}

/* Closes the current tab straight away when it is clean; a dirty document
 * asks Save / Discard / Cancel first and reports the choice as an action. */
void ed_request_close(void *handle) {
    ed_window *win = (ed_window *)handle;
    ed_doc *doc = active_doc(win);
    GtkAlertDialog *dialog;
    static const char *const buttons[] = {"Cancel", "Discard", "Save", NULL};
    if (!win || !doc)
        return;
    if (!doc->dirty) {
        ed_close_current_tab(win);
        return;
    }
    dialog = gtk_alert_dialog_new("Save changes to this document before closing?");
    gtk_alert_dialog_set_buttons(dialog, buttons);
    gtk_alert_dialog_set_cancel_button(dialog, 0);
    gtk_alert_dialog_set_default_button(dialog, 2);
    gtk_alert_dialog_choose(dialog, win->window, NULL, on_close_response, win);
    g_object_unref(dialog);
}

int ed_close_current_tab(void *handle) {
    ed_window *win = (ed_window *)handle;
    if (!win || win->active < 0)
        return 0;
    ed_close_tab_at(win, win->active);
    return 1;
}

int ed_next_tab(void *handle) {
    ed_window *win = (ed_window *)handle;
    int n;
    if (!win || !win->docs || win->docs->len == 0)
        return 0;
    n = (int)win->docs->len;
    gtk_notebook_set_current_page(GTK_NOTEBOOK(win->notebook),
                                  (win->active + 1) % n);
    return 1;
}

int ed_prev_tab(void *handle) {
    ed_window *win = (ed_window *)handle;
    int n;
    if (!win || !win->docs || win->docs->len == 0)
        return 0;
    n = (int)win->docs->len;
    gtk_notebook_set_current_page(GTK_NOTEBOOK(win->notebook),
                                  (win->active + n - 1) % n);
    return 1;
}

int ed_goto_tab(void *handle, int index) {
    ed_window *win = (ed_window *)handle;
    if (!win || index < 0 || index >= (int)win->docs->len)
        return 0;
    gtk_notebook_set_current_page(GTK_NOTEBOOK(win->notebook), index);
    return 1;
}

/* --- current document content ----------------------------------------- */

const char *ed_current_text(void *handle) {
    ed_window *win = (ed_window *)handle;
    ed_doc *doc = active_doc(win);
    GtkTextIter start, end;
    if (!doc)
        return "";
    g_clear_pointer(&win->text_cache, g_free);
    gtk_text_buffer_get_bounds(GTK_TEXT_BUFFER(doc->buffer), &start, &end);
    win->text_cache = gtk_text_buffer_get_text(GTK_TEXT_BUFFER(doc->buffer),
                                               &start, &end, TRUE);
    return win->text_cache ? win->text_cache : "";
}

int ed_current_length(void *handle) {
    ed_window *win = (ed_window *)handle;
    ed_doc *doc = active_doc(win);
    if (!doc)
        return 0;
    return (int)strlen(ed_current_text(win));
}

const char *ed_current_path(const void *handle) {
    const ed_window *win = (const ed_window *)handle;
    ed_doc *doc = active_doc((ed_window *)win);
    if (!doc || !doc->path)
        return "";
    return doc->path;
}

const char *ed_current_language_id(const void *handle) {
    const ed_window *win = (const ed_window *)handle;
    ed_doc *doc = active_doc((ed_window *)win);
    if (!doc || !doc->lang_id)
        return "plain";
    return doc->lang_id;
}

const char *ed_current_language_name(const void *handle) {
    const ed_window *win = (const ed_window *)handle;
    ed_doc *doc = active_doc((ed_window *)win);
    if (!doc || !doc->lang_name)
        return "Plain Text";
    return doc->lang_name;
}

int ed_set_language(void *handle, const char *lang_id) {
    ed_window *win = (ed_window *)handle;
    ed_doc *doc = active_doc(win);
    GtkSourceLanguage *language;
    if (!doc || !lang_id || !*lang_id || !win->languages)
        return 0;
    language = gtk_source_language_manager_get_language(win->languages, lang_id);
    if (!language)
        return 0;
    doc_apply_language(win, doc, language);
    return 1;
}

/* --- editing ----------------------------------------------------------- */

void ed_insert_at_cursor(void *win_handle, const char *text) {
    ed_window *win = (ed_window *)win_handle;
    ed_doc *doc = active_doc(win);
    if (!doc || !text)
        return;
    gtk_text_buffer_begin_user_action(GTK_TEXT_BUFFER(doc->buffer));
    gtk_text_buffer_insert_at_cursor(GTK_TEXT_BUFFER(doc->buffer), text, -1);
    gtk_text_buffer_end_user_action(GTK_TEXT_BUFFER(doc->buffer));
}

int ed_replace_range(void *handle, int start, int end, const char *replacement) {
    ed_window *win = (ed_window *)handle;
    ed_doc *doc = active_doc(win);
    const char *text;
    GtkTextIter iter_start, iter_end;
    if (!doc || !replacement)
        return 0;
    text = ed_current_text(win);
    int cstart = bytes_to_chars(text, start);
    int cend = bytes_to_chars(text, end);
    if (cend < cstart)
        cend = cstart;
    gtk_text_buffer_get_iter_at_offset(GTK_TEXT_BUFFER(doc->buffer), &iter_start,
                                       cstart);
    gtk_text_buffer_get_iter_at_offset(GTK_TEXT_BUFFER(doc->buffer), &iter_end,
                                       cend);
    char *removed = gtk_text_buffer_get_text(GTK_TEXT_BUFFER(doc->buffer),
                                             &iter_start, &iter_end, TRUE);
    gtk_text_buffer_begin_user_action(GTK_TEXT_BUFFER(doc->buffer));
    gtk_text_buffer_delete(GTK_TEXT_BUFFER(doc->buffer), &iter_start, &iter_end);
    gtk_text_buffer_get_iter_at_offset(GTK_TEXT_BUFFER(doc->buffer), &iter_start,
                                       cstart);
    gtk_text_buffer_insert(GTK_TEXT_BUFFER(doc->buffer), &iter_start,
                           replacement, -1);
    gtk_text_buffer_end_user_action(GTK_TEXT_BUFFER(doc->buffer));
    doc_undo_push(doc, 2, cstart, removed, (int)strlen(removed), replacement,
                  (int)strlen(replacement));
    doc->coalesce = -1;
    g_free(removed);
    return 1;
}

void ed_select_range(void *handle, int start, int end) {
    ed_window *win = (ed_window *)handle;
    ed_doc *doc = active_doc(win);
    const char *text;
    GtkTextIter iter_start, iter_end;
    if (!doc)
        return;
    text = ed_current_text(win);
    int cstart = bytes_to_chars(text, start);
    int cend = bytes_to_chars(text, end);
    if (cend < cstart)
        cend = cstart;
    gtk_text_buffer_get_iter_at_offset(GTK_TEXT_BUFFER(doc->buffer), &iter_start,
                                       cstart);
    gtk_text_buffer_get_iter_at_offset(GTK_TEXT_BUFFER(doc->buffer), &iter_end,
                                       cend);
    gtk_text_buffer_select_range(GTK_TEXT_BUFFER(doc->buffer), &iter_end,
                                 &iter_start);
    GtkTextMark *mark =
        gtk_text_buffer_get_mark(GTK_TEXT_BUFFER(doc->buffer), "insert");
    gtk_text_view_scroll_to_mark(GTK_TEXT_VIEW(doc->view), mark, 0.2, FALSE,
                                 0.0, 0.2);
}

void ed_goto_offset(void *handle, int offset) {
    ed_window *win = (ed_window *)handle;
    ed_doc *doc = active_doc(win);
    const char *text;
    GtkTextIter iter;
    int chars;
    if (!doc)
        return;
    text = ed_current_text(win);
    chars = bytes_to_chars(text, offset);
    gtk_text_buffer_get_iter_at_offset(GTK_TEXT_BUFFER(doc->buffer), &iter,
                                       chars);
    gtk_text_buffer_place_cursor(GTK_TEXT_BUFFER(doc->buffer), &iter);
    GtkTextMark *mark =
        gtk_text_buffer_get_mark(GTK_TEXT_BUFFER(doc->buffer), "insert");
    gtk_text_view_scroll_to_mark(GTK_TEXT_VIEW(doc->view), mark, 0.2, FALSE,
                                 0.0, 0.3);
    gtk_widget_grab_focus(GTK_WIDGET(doc->view));
}

int ed_cursor_offset(void *handle) {
    ed_window *win = (ed_window *)handle;
    ed_doc *doc = active_doc(win);
    GtkTextIter iter;
    int chars;
    const char *text;
    if (!doc)
        return 0;
    gtk_text_buffer_get_iter_at_mark(GTK_TEXT_BUFFER(doc->buffer), &iter,
                                     gtk_text_buffer_get_insert(
                                         GTK_TEXT_BUFFER(doc->buffer)));
    chars = gtk_text_iter_get_offset(&iter);
    text = ed_current_text(win);
    return chars_to_bytes(text, chars);
}

int ed_cursor_line(const void *handle) {
    const ed_window *win = (const ed_window *)handle;
    ed_doc *doc = active_doc((ed_window *)win);
    GtkTextIter iter;
    if (!doc)
        return 0;
    gtk_text_buffer_get_iter_at_mark(GTK_TEXT_BUFFER(doc->buffer), &iter,
                                     gtk_text_buffer_get_insert(
                                         GTK_TEXT_BUFFER(doc->buffer)));
    return gtk_text_iter_get_line(&iter);
}

int ed_cursor_column(const void *handle) {
    const ed_window *win = (const ed_window *)handle;
    ed_doc *doc = active_doc((ed_window *)win);
    GtkTextIter iter;
    if (!doc)
        return 0;
    gtk_text_buffer_get_iter_at_mark(GTK_TEXT_BUFFER(doc->buffer), &iter,
                                     gtk_text_buffer_get_insert(
                                         GTK_TEXT_BUFFER(doc->buffer)));
    return gtk_text_iter_get_line_offset(&iter);
}

/* GtkSourceView 5.22 ships no undo manager, so the shell keeps its own
 * snapshot stack fed by the buffer's insert-text / delete-range signals. */
static void doc_apply_bounds(ed_doc *doc, int from, int to, const char *repl) {
    GtkTextIter start, end;
    doc->undo_suppress = 1;
    gtk_text_buffer_get_iter_at_offset(GTK_TEXT_BUFFER(doc->buffer), &start,
                                       from);
    gtk_text_buffer_get_iter_at_offset(GTK_TEXT_BUFFER(doc->buffer), &end, to);
    gtk_text_buffer_delete(GTK_TEXT_BUFFER(doc->buffer), &start, &end);
    gtk_text_buffer_get_iter_at_offset(GTK_TEXT_BUFFER(doc->buffer), &start,
                                       from);
    if (repl && *repl)
        gtk_text_buffer_insert(GTK_TEXT_BUFFER(doc->buffer), &start, repl, -1);
    doc->undo_suppress = 0;
}

void ed_undo(void *handle) {
    ed_window *win = (ed_window *)handle;
    ed_doc *doc = active_doc(win);
    ed_undo_entry *e;
    if (!doc || doc->undo_pos <= 0)
        return;
    e = &doc->undo[doc->undo_pos - 1];
    doc->undo_pos--;
    doc->coalesce = -1;
    if (e->kind == 0) {
        int chars = (int)g_utf8_strlen(e->text ? e->text : "", -1);
        doc_apply_bounds(doc, e->offset, e->offset + chars, "");
        ed_goto_offset(win, chars_to_bytes(ed_current_text(win), e->offset));
    } else if (e->kind == 1) {
        doc_apply_bounds(doc, e->offset, e->offset, e->text);
        ed_goto_offset(win, chars_to_bytes(ed_current_text(win), e->offset));
    } else {
        int chars2 = (int)g_utf8_strlen(e->text2 ? e->text2 : "", -1);
        doc_apply_bounds(doc, e->offset, e->offset + chars2, e->text);
        ed_goto_offset(win, chars_to_bytes(ed_current_text(win), e->offset));
    }
}

void ed_redo(void *handle) {
    ed_window *win = (ed_window *)handle;
    ed_doc *doc = active_doc(win);
    ed_undo_entry *e;
    if (!doc || doc->undo_pos >= doc->undo_count)
        return;
    e = &doc->undo[doc->undo_pos];
    doc->undo_pos++;
    doc->coalesce = -1;
    if (e->kind == 0) {
        doc_apply_bounds(doc, e->offset, e->offset, e->text);
    } else if (e->kind == 1) {
        int chars = (int)g_utf8_strlen(e->text ? e->text : "", -1);
        doc_apply_bounds(doc, e->offset, e->offset + chars, "");
    } else {
        int chars = (int)g_utf8_strlen(e->text ? e->text : "", -1);
        doc_apply_bounds(doc, e->offset, e->offset + chars, e->text2);
    }
    ed_goto_offset(win, chars_to_bytes(ed_current_text(win), e->offset));
}

int ed_can_undo(const void *handle) {
    const ed_window *win = (const ed_window *)handle;
    ed_doc *doc = active_doc((ed_window *)win);
    return doc ? doc->undo_pos > 0 : 0;
}

int ed_can_redo(const void *handle) {
    const ed_window *win = (const ed_window *)handle;
    ed_doc *doc = active_doc((ed_window *)win);
    return doc ? doc->undo_pos < doc->undo_count : 0;
}

void ed_focus_editor(void *handle) {
    ed_window *win = (ed_window *)handle;
    ed_doc *doc = active_doc(win);
    if (doc)
        gtk_widget_grab_focus(GTK_WIDGET(doc->view));
}

/* --- find / replace and go-to-line bars -------------------------------- */

static void on_find_changed(GtkEditable *editable, gpointer data) {
    ed_window *win = (ed_window *)data;
    (void)editable;
    if (win && !win->switching)
        notify(win, ED_ACTION_FIND_CHANGED);
}

static void on_find_activate(GtkEntry *entry, gpointer data) {
    ed_window *win = (ed_window *)data;
    (void)entry;
    if (win)
        notify(win, ED_ACTION_FIND_NEXT);
}

static void on_replace_activate(GtkEntry *entry, gpointer data) {
    ed_window *win = (ed_window *)data;
    (void)entry;
    if (win)
        notify(win, ED_ACTION_REPLACE_ONE);
}

static void on_find_next_clicked(GtkButton *b, gpointer data) {
    (void)b;
    notify((ed_window *)data, ED_ACTION_FIND_NEXT);
}

static void on_find_prev_clicked(GtkButton *b, gpointer data) {
    (void)b;
    notify((ed_window *)data, ED_ACTION_FIND_PREV);
}

static void on_replace_one_clicked(GtkButton *b, gpointer data) {
    (void)b;
    notify((ed_window *)data, ED_ACTION_REPLACE_ONE);
}

static void on_replace_all_clicked(GtkButton *b, gpointer data) {
    (void)b;
    notify((ed_window *)data, ED_ACTION_REPLACE_ALL);
}

static void on_find_close_clicked(GtkButton *b, gpointer data) {
    (void)b;
    ed_show_find_bar(data, 0);
}

static void on_case_toggled(GtkCheckButton *b, gpointer data) {
    (void)b;
    ed_window *win = (ed_window *)data;
    if (win && !win->switching)
        notify(win, ED_ACTION_FIND_CHANGED);
}

static gboolean on_entry_key(GtkEventControllerKey *controller, guint keyval,
                             guint keycode, GdkModifierType state,
                             gpointer data) {
    ed_window *win = (ed_window *)data;
    (void)controller;
    (void)keycode;
    if (keyval == GDK_KEY_Escape) {
        ed_show_find_bar(win, 0);
        ed_show_goto_bar(win, 0);
        ed_focus_editor(win);
        return TRUE;
    }
    if (keyval == GDK_KEY_Return || keyval == GDK_KEY_KP_Enter) {
        if (state & GDK_SHIFT_MASK) {
            notify(win, ED_ACTION_FIND_PREV);
            return TRUE;
        }
    }
    return FALSE;
}

static GtkWidget *make_label(const char *text, const char *cls) {
    GtkWidget *label = gtk_label_new(text);
    if (cls)
        gtk_widget_add_css_class(label, cls);
    return label;
}

static void build_find_bar(ed_window *win) {
    win->find_bar = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_add_css_class(win->find_bar, "ed-findbar");
    gtk_widget_set_visible(win->find_bar, FALSE);

    win->find_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    win->find_entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(win->find_entry), "Find");
    gtk_editable_set_width_chars(GTK_EDITABLE(win->find_entry), 26);
    gtk_widget_set_hexpand(win->find_entry, FALSE);
    g_signal_connect(win->find_entry, "changed", G_CALLBACK(on_find_changed), win);
    g_signal_connect(win->find_entry, "activate", G_CALLBACK(on_find_activate), win);
    win->case_toggle = gtk_check_button_new_with_label("Aa");
    gtk_check_button_set_active(GTK_CHECK_BUTTON(win->case_toggle), FALSE);
    gtk_widget_set_tooltip_text(win->case_toggle, "Match case");
    g_signal_connect(win->case_toggle, "toggled", G_CALLBACK(on_case_toggled), win);
    GtkWidget *prev = gtk_button_new_with_label("Prev");
    GtkWidget *next = gtk_button_new_with_label("Next");
    GtkWidget *close = gtk_button_new_from_icon_name("window-close-symbolic");
    gtk_button_set_has_frame(GTK_BUTTON(close), FALSE);
    g_signal_connect(prev, "clicked", G_CALLBACK(on_find_prev_clicked), win);
    g_signal_connect(next, "clicked", G_CALLBACK(on_find_next_clicked), win);
    g_signal_connect(close, "clicked", G_CALLBACK(on_find_close_clicked), win);
    win->find_status = gtk_label_new("");
    gtk_widget_add_css_class(win->find_status, "ed-find-status");

    gtk_box_append(GTK_BOX(win->find_row), win->find_entry);
    gtk_box_append(GTK_BOX(win->find_row), win->case_toggle);
    gtk_box_append(GTK_BOX(win->find_row), prev);
    gtk_box_append(GTK_BOX(win->find_row), next);
    gtk_box_append(GTK_BOX(win->find_row), win->find_status);
    gtk_box_append(GTK_BOX(win->find_row), close);

    win->replace_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    win->replace_entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(win->replace_entry), "Replace");
    gtk_editable_set_width_chars(GTK_EDITABLE(win->replace_entry), 26);
    g_signal_connect(win->replace_entry, "activate", G_CALLBACK(on_replace_activate),
                     win);
    GtkWidget *replace_one = gtk_button_new_with_label("Replace");
    GtkWidget *replace_all = gtk_button_new_with_label("Replace All");
    g_signal_connect(replace_one, "clicked", G_CALLBACK(on_replace_one_clicked),
                     win);
    g_signal_connect(replace_all, "clicked", G_CALLBACK(on_replace_all_clicked),
                     win);
    gtk_box_append(GTK_BOX(win->replace_row), win->replace_entry);
    gtk_box_append(GTK_BOX(win->replace_row), replace_one);
    gtk_box_append(GTK_BOX(win->replace_row), replace_all);

    gtk_box_append(GTK_BOX(win->find_bar), win->find_row);
    gtk_box_append(GTK_BOX(win->find_bar), win->replace_row);

    GtkEventController *key = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(key, GTK_PHASE_CAPTURE);
    g_signal_connect(key, "key-pressed", G_CALLBACK(on_entry_key), win);
    gtk_widget_add_controller(win->find_entry, key);
}

void ed_show_find_bar(void *handle, int mode) {
    ed_window *win = (ed_window *)handle;
    if (!win || !win->find_bar)
        return;
    if (mode <= 0) {
        gtk_widget_set_visible(win->find_bar, FALSE);
        ed_focus_editor(win);
        return;
    }
    gtk_widget_set_visible(win->find_bar, TRUE);
    gtk_widget_set_visible(win->replace_row, mode >= 2);
    gtk_widget_grab_focus(win->find_entry);
    if (mode >= 2)
        gtk_editable_select_region(GTK_EDITABLE(win->find_entry), 0, -1);
}

int ed_set_find_query(void *handle, const char *query) {
    ed_window *win = (ed_window *)handle;
    if (!win || !win->find_entry)
        return 0;
    win->switching = 1;
    gtk_editable_set_text(GTK_EDITABLE(win->find_entry), query ? query : "");
    win->switching = 0;
    return 1;
}

const char *ed_find_query(void *handle) {
    ed_window *win = (ed_window *)handle;
    if (!win || !win->find_entry)
        return "";
    return gtk_editable_get_text(GTK_EDITABLE(win->find_entry));
}

int ed_set_replace_query(void *handle, const char *query) {
    ed_window *win = (ed_window *)handle;
    if (!win || !win->replace_entry)
        return 0;
    win->switching = 1;
    gtk_editable_set_text(GTK_EDITABLE(win->replace_entry), query ? query : "");
    win->switching = 0;
    return 1;
}

const char *ed_replace_query(void *handle) {
    ed_window *win = (ed_window *)handle;
    if (!win || !win->replace_entry)
        return "";
    return gtk_editable_get_text(GTK_EDITABLE(win->replace_entry));
}

void ed_set_find_status(void *handle, const char *text) {
    ed_window *win = (ed_window *)handle;
    if (!win || !win->find_status)
        return;
    gtk_label_set_text(GTK_LABEL(win->find_status), text ? text : "");
}

int ed_find_case_sensitive(const void *handle) {
    const ed_window *win = (const ed_window *)handle;
    if (!win || !win->case_toggle)
        return 0;
    return gtk_check_button_get_active(GTK_CHECK_BUTTON(win->case_toggle)) ? 1 : 0;
}

static void on_goto_activate(GtkEntry *entry, gpointer data) {
    ed_window *win = (ed_window *)data;
    (void)entry;
    if (win)
        notify(win, ED_ACTION_GOTO_APPLY);
}

static void on_goto_changed(GtkEditable *editable, gpointer data) {
    ed_window *win = (ed_window *)data;
    (void)editable;
    if (win && !win->switching)
        notify(win, ED_ACTION_GOTO_CHANGED);
}

static void build_goto_bar(ed_window *win) {
    win->goto_bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_add_css_class(win->goto_bar, "ed-gotobar");
    gtk_box_append(GTK_BOX(win->goto_bar), make_label("Go to line:", NULL));
    win->goto_entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(win->goto_entry), "line number");
    gtk_editable_set_width_chars(GTK_EDITABLE(win->goto_entry), 10);
    g_signal_connect(win->goto_entry, "activate", G_CALLBACK(on_goto_activate),
                     win);
    g_signal_connect(win->goto_entry, "changed", G_CALLBACK(on_goto_changed), win);
    GtkEventController *key = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(key, GTK_PHASE_CAPTURE);
    g_signal_connect(key, "key-pressed", G_CALLBACK(on_entry_key), win);
    gtk_widget_add_controller(win->goto_entry, key);
    gtk_box_append(GTK_BOX(win->goto_bar), win->goto_entry);
    gtk_widget_set_visible(win->goto_bar, FALSE);
}

void ed_show_goto_bar(void *handle, int show) {
    ed_window *win = (ed_window *)handle;
    if (!win || !win->goto_bar)
        return;
    gtk_widget_set_visible(win->goto_bar, show ? TRUE : FALSE);
    if (show) {
        gtk_widget_grab_focus(win->goto_entry);
        gtk_editable_select_region(GTK_EDITABLE(win->goto_entry), 0, -1);
    } else {
        ed_focus_editor(win);
    }
}

const char *ed_goto_query(void *handle) {
    ed_window *win = (ed_window *)handle;
    if (!win || !win->goto_entry)
        return "";
    return gtk_editable_get_text(GTK_EDITABLE(win->goto_entry));
}

/* --- status bar, title, output ----------------------------------------- */

void ed_set_status(void *handle, const char *left, const char *right) {
    ed_window *win = (ed_window *)handle;
    if (!win)
        return;
    if (win->status_left)
        gtk_label_set_text(GTK_LABEL(win->status_left), left ? left : "");
    if (win->status_right)
        gtk_label_set_text(GTK_LABEL(win->status_right), right ? right : "");
}

void ed_set_output(void *handle, const char *text) {
    ed_window *win = (ed_window *)handle;
    if (!win || !win->output_buffer)
        return;
    gtk_text_buffer_set_text(win->output_buffer, text ? text : "", -1);
}

void ed_append_output(void *handle, const char *text) {
    ed_window *win = (ed_window *)handle;
    GtkTextIter end;
    if (!win || !win->output_buffer || !text)
        return;
    gtk_text_buffer_get_end_iter(win->output_buffer, &end);
    if (gtk_text_buffer_get_char_count(win->output_buffer) > 0) {
        GtkTextIter last = end;
        gunichar ch = 0;
        if (gtk_text_iter_backward_char(&last))
            ch = gtk_text_iter_get_char(&last);
        if (ch != '\n')
            gtk_text_buffer_insert(win->output_buffer, &end, "\n", -1);
    }
    gtk_text_buffer_get_end_iter(win->output_buffer, &end);
    gtk_text_buffer_insert(win->output_buffer, &end, text, -1);
}

void ed_set_title(void *handle, const char *title) {
    ed_window *win = (ed_window *)handle;
    if (!win || !win->window)
        return;
    gtk_window_set_title(win->window, title && *title ? title : "C+ code editor");
}

/* --- file explorer ------------------------------------------------------ */

static gint compare_paths(gconstpointer left, gconstpointer right) {
    const char *const *a = (const char *const *)left;
    const char *const *b = (const char *const *)right;
    return g_utf8_collate(*a, *b);
}

static GListModel *explorer_children(gpointer item, gpointer data) {
    GFileEnumerator *enumerator;
    GFile *directory;
    GPtrArray *directories;
    GPtrArray *files;
    GFileInfo *info;
    GtkStringList *children;
    const char *path;
    (void)data;
    if (!item || !GTK_IS_STRING_OBJECT(item))
        return NULL;
    path = gtk_string_object_get_string(GTK_STRING_OBJECT(item));
    if (!path || !*path)
        return NULL;
    directory = g_file_new_for_path(path);
    enumerator = g_file_enumerate_children(
        directory, "standard::name,standard::type", G_FILE_QUERY_INFO_NONE, NULL,
        NULL);
    g_object_unref(directory);
    if (!enumerator)
        return NULL;
    directories = g_ptr_array_new_with_free_func(g_free);
    files = g_ptr_array_new_with_free_func(g_free);
    while ((info = g_file_enumerator_next_file(enumerator, NULL, NULL)) != NULL) {
        const char *name = g_file_info_get_name(info);
        if (name && name[0] != '.') {
            char *child = g_build_filename(path, name, NULL);
            if (g_file_info_get_file_type(info) == G_FILE_TYPE_DIRECTORY)
                g_ptr_array_add(directories, child);
            else
                g_ptr_array_add(files, child);
        }
        g_object_unref(info);
    }
    g_file_enumerator_close(enumerator, NULL, NULL);
    g_object_unref(enumerator);
    if (directories->len == 0 && files->len == 0) {
        g_ptr_array_unref(directories);
        g_ptr_array_unref(files);
        return NULL;
    }
    g_ptr_array_sort(directories, compare_paths);
    g_ptr_array_sort(files, compare_paths);
    children = gtk_string_list_new(NULL);
    for (guint i = 0; i < directories->len; i++)
        gtk_string_list_append(children,
                               (const char *)g_ptr_array_index(directories, i));
    for (guint i = 0; i < files->len; i++)
        gtk_string_list_append(children,
                               (const char *)g_ptr_array_index(files, i));
    g_ptr_array_unref(directories);
    g_ptr_array_unref(files);
    return G_LIST_MODEL(children);
}

static void explorer_setup(GtkSignalListItemFactory *factory, GtkListItem *item,
                           gpointer data) {
    GtkWidget *label;
    GtkWidget *expander;
    (void)factory;
    (void)data;
    label = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
    gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_MIDDLE);
    expander = gtk_tree_expander_new();
    gtk_tree_expander_set_child(GTK_TREE_EXPANDER(expander), label);
    gtk_list_item_set_child(item, expander);
}

static void explorer_bind(GtkSignalListItemFactory *factory, GtkListItem *item,
                          gpointer data) {
    GtkTreeListRow *row;
    GtkWidget *expander;
    GObject *object;
    const char *path;
    const char *base;
    (void)factory;
    (void)data;
    row = (GtkTreeListRow *)gtk_list_item_get_item(item);
    expander = gtk_list_item_get_child(item);
    if (!row || !expander)
        return;
    gtk_tree_expander_set_list_row(GTK_TREE_EXPANDER(expander), row);
    object = gtk_tree_list_row_get_item(row);
    if (!object || !GTK_IS_STRING_OBJECT(object))
        return;
    path = gtk_string_object_get_string(GTK_STRING_OBJECT(object));
    base = strrchr(path, '/');
    gtk_label_set_text(
        GTK_LABEL(gtk_tree_expander_get_child(GTK_TREE_EXPANDER(expander))),
        base ? base + 1 : path);
}

static void on_explorer_activate(GtkListView *view, guint position,
                                 gpointer data) {
    ed_window *win = (ed_window *)data;
    GtkSelectionModel *selection = gtk_list_view_get_model(view);
    GtkTreeListRow *row;
    GObject *object;
    const char *path;
    (void)position;
    if (!win || !GTK_IS_SINGLE_SELECTION(selection))
        return;
    row = (GtkTreeListRow *)gtk_single_selection_get_selected_item(
        GTK_SINGLE_SELECTION(selection));
    if (!row)
        return;
    object = gtk_tree_list_row_get_item(row);
    if (!object || !GTK_IS_STRING_OBJECT(object))
        return;
    path = gtk_string_object_get_string(GTK_STRING_OBJECT(object));
    if (path && g_file_test(path, G_FILE_TEST_IS_REGULAR)) {
        if (ed_open_file(win, path) >= 0)
            notify(win, ED_ACTION_FILE_LOADED);
    }
}

int ed_set_explorer_root(void *handle, const char *path) {
    ed_window *win = (ed_window *)handle;
    GtkStringList *root;
    GtkTreeListModel *tree;
    GtkSingleSelection *selection;
    GtkListItemFactory *factory;
    GtkWidget *view;
    char *absolute;
    if (!win || !win->explorer_slot || !path || !*path)
        return 0;
    if (!g_file_test(path, G_FILE_TEST_IS_DIR)) {
        set_error(win, "%s is not a directory", path);
        return 0;
    }
    absolute = g_canonicalize_filename(path, NULL);
    root = gtk_string_list_new(NULL);
    gtk_string_list_append(root, absolute);
    g_free(absolute);
    tree = gtk_tree_list_model_new(G_LIST_MODEL(root), FALSE, TRUE,
                                   explorer_children, NULL, NULL);
    selection = gtk_single_selection_new(G_LIST_MODEL(tree));
    factory = gtk_signal_list_item_factory_new();
    g_signal_connect(factory, "setup", G_CALLBACK(explorer_setup), win);
    g_signal_connect(factory, "bind", G_CALLBACK(explorer_bind), win);
    view = gtk_list_view_new(GTK_SELECTION_MODEL(selection), factory);
    gtk_list_view_set_single_click_activate(GTK_LIST_VIEW(view), TRUE);
    g_signal_connect(view, "activate", G_CALLBACK(on_explorer_activate), win);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(win->explorer_slot), view);
    g_free(win->explorer_root);
    win->explorer_root = g_strdup(path);
    win->part_flags |= ED_PART_EXPLORER;
    return 1;
}

void ed_toggle_explorer(void *handle) {
    ed_window *win = (ed_window *)handle;
    if (!win || !win->explorer_slot)
        return;
    gtk_widget_set_visible(win->explorer_slot,
                           !gtk_widget_get_visible(win->explorer_slot));
}

/* --- dialogs ------------------------------------------------------------- */

static void on_open_ready(GObject *source, GAsyncResult *result, gpointer data) {
    ed_window *win = (ed_window *)data;
    GError *error = NULL;
    GFile *file = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(source), result, &error);
    char *path;
    if (!file) {
        if (error && !g_error_matches(error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED) &&
            !g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
            set_error(win, "open dialog: %s", error->message);
        g_clear_error(&error);
        return;
    }
    path = g_file_get_path(file);
    g_object_unref(file);
    if (path && ed_open_file(win, path) >= 0)
        notify(win, ED_ACTION_FILE_LOADED);
    else
        set_error(win, "cannot open %s", path ? path : "(non-local file)");
    g_free(path);
}

static void on_save_ready(GObject *source, GAsyncResult *result, gpointer data) {
    ed_window *win = (ed_window *)data;
    GError *error = NULL;
    GFile *file = gtk_file_dialog_save_finish(GTK_FILE_DIALOG(source), result, &error);
    char *path;
    if (!file) {
        if (error && !g_error_matches(error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED) &&
            !g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
            set_error(win, "save dialog: %s", error->message);
        g_clear_error(&error);
        return;
    }
    path = g_file_get_path(file);
    g_object_unref(file);
    if (path)
        ed_save_as(win, path);
    else
        set_error(win, "cannot save %s", path ? path : "(non-local file)");
    g_free(path);
}

static GtkFileDialog *make_file_dialog(ed_window *win, const char *title) {
    GtkFileDialog *dialog = gtk_file_dialog_new();
    GtkFileFilter *filter;
    if (!dialog)
        return NULL;
    gtk_file_dialog_set_title(dialog, title);
    filter = gtk_file_filter_new();
    gtk_file_filter_set_name(filter, "Source files");
    gtk_file_filter_add_pattern(filter, "*.cp");
    gtk_file_filter_add_pattern(filter, "*.hp");
    gtk_file_filter_add_pattern(filter, "*.c");
    gtk_file_filter_add_pattern(filter, "*.h");
    gtk_file_filter_add_pattern(filter, "*.py");
    gtk_file_filter_add_pattern(filter, "*.js");
    gtk_file_filter_add_pattern(filter, "*.json");
    gtk_file_filter_add_pattern(filter, "*.md");
    gtk_file_filter_add_pattern(filter, "*.sh");
    gtk_file_filter_add_pattern(filter, "*");
    gtk_file_dialog_set_default_filter(dialog, filter);
    g_object_unref(filter);
    ed_doc *doc = active_doc(win);
    if (doc && doc->path && *doc->path) {
        char *dir = g_path_get_dirname(doc->path);
        GFile *folder = g_file_new_for_path(dir);
        gtk_file_dialog_set_initial_folder(dialog, folder);
        g_object_unref(folder);
        g_free(dir);
    } else if (win->explorer_root && *win->explorer_root) {
        GFile *folder = g_file_new_for_path(win->explorer_root);
        gtk_file_dialog_set_initial_folder(dialog, folder);
        g_object_unref(folder);
    }
    return dialog;
}

void ed_show_open_dialog(void *handle) {
    ed_window *win = (ed_window *)handle;
    GtkFileDialog *dialog;
    if (!win || !win->window)
        return;
    dialog = make_file_dialog(win, "Open file");
    if (!dialog)
        return;
    gtk_file_dialog_open(dialog, win->window, NULL, on_open_ready, win);
    g_object_unref(dialog);
}

void ed_show_save_dialog(void *handle) {
    ed_window *win = (ed_window *)handle;
    GtkFileDialog *dialog;
    if (!win || !win->window)
        return;
    dialog = make_file_dialog(win, "Save file");
    if (!dialog)
        return;
    gtk_file_dialog_save(dialog, win->window, NULL, on_save_ready, win);
    g_object_unref(dialog);
}

void ed_show_about_dialog(void *handle) {
    ed_window *win = (ed_window *)handle;
    GtkWidget *dialog;
    if (!win || !win->window)
        return;
    dialog = gtk_about_dialog_new();
    gtk_about_dialog_set_program_name(GTK_ABOUT_DIALOG(dialog), "C+ code editor");
    gtk_about_dialog_set_version(GTK_ABOUT_DIALOG(dialog), "1.0");
    gtk_about_dialog_set_comments(
        GTK_ABOUT_DIALOG(dialog),
        "A GTK4 + GtkSourceView code editor written in Modern C+");
    gtk_window_set_transient_for(GTK_WINDOW(dialog), win->window);
    gtk_window_set_modal(GTK_WINDOW(dialog), TRUE);
    gtk_window_present(GTK_WINDOW(dialog));
}

/* --- shortcuts ------------------------------------------------------------ */

static gboolean on_shortcut_activated(GtkWidget *widget, GVariant *args,
                                      gpointer data) {
    ed_binding *binding = (ed_binding *)data;
    (void)widget;
    (void)args;
    if (binding && binding->win)
        notify(binding->win, binding->action);
    return TRUE;
}

static void add_shortcut(ed_window *win, GtkShortcutController *controller,
                         const char *accel, int action) {
    GtkShortcutTrigger *trigger = gtk_shortcut_trigger_parse_string(accel);
    GtkShortcut *shortcut;
    ed_binding *binding;
    if (!trigger)
        return;
    binding = g_new0(ed_binding, 1);
    binding->win = win;
    binding->action = action;
    shortcut = gtk_shortcut_new(trigger, gtk_callback_action_new(
        on_shortcut_activated, binding, g_free));
    gtk_shortcut_controller_add_shortcut(controller, shortcut);
}

static void install_shortcuts(ed_window *win) {
    GtkEventController *controller = gtk_shortcut_controller_new();
    GtkShortcutController *sc = GTK_SHORTCUT_CONTROLLER(controller);
    gtk_shortcut_controller_set_scope(sc, GTK_SHORTCUT_SCOPE_GLOBAL);
    static const char *const mods[] = {"<Control>", "<Meta>"};
    for (int i = 0; i < 2; i++) {
        char buf[64];
        const char *m = mods[i];
#define ACCEL(key, action)                                                   \
    do {                                                                     \
        g_snprintf(buf, sizeof buf, "%s%s", m, key);                         \
        add_shortcut(win, sc, buf, action);                                  \
    } while (0)
        ACCEL("n", ED_ACTION_NEW);
        ACCEL("o", ED_ACTION_OPEN);
        ACCEL("s", ED_ACTION_SAVE);
        ACCEL("<Shift>s", ED_ACTION_SAVE_AS);
        ACCEL("w", ED_ACTION_CLOSE_TAB);
        ACCEL("z", ED_ACTION_UNDO);
        ACCEL("<Shift>z", ED_ACTION_REDO);
        ACCEL("y", ED_ACTION_REDO);
        ACCEL("f", ED_ACTION_FIND);
        ACCEL("h", ED_ACTION_REPLACE);
        ACCEL("g", ED_ACTION_FIND_NEXT);
        ACCEL("<Shift>g", ED_ACTION_FIND_PREV);
        ACCEL("l", ED_ACTION_GOTO_LINE);
        ACCEL("b", ED_ACTION_TOGGLE_EXPLORER);
        ACCEL("<Shift>t", ED_ACTION_THEME);
        ACCEL("Page_Down", ED_ACTION_NEXT_TAB);
        ACCEL("Page_Up", ED_ACTION_PREV_TAB);
        ACCEL("<Shift>bracketright", ED_ACTION_NEXT_TAB);
        ACCEL("<Shift>bracketleft", ED_ACTION_PREV_TAB);
#undef ACCEL
    }
    gtk_widget_add_controller(GTK_WIDGET(win->window), controller);
}

/* --- window construction -------------------------------------------------- */

static GtkWidget *scrolled(GtkWidget *child, GtkPolicyType horizontal,
                           GtkPolicyType vertical) {
    GtkWidget *window = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(window), horizontal,
                                   vertical);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(window), child);
    return window;
}

static void on_activate(GtkApplication *application, gpointer data) {
    ed_window *win = (ed_window *)data;
    (void)application;
    if (win && win->window)
        gtk_window_present(win->window);
}

static ed_window *build_window(const char *title, int width, int height) {
    ed_window *win;
    GtkWidget *root;
    GtkWidget *paned;
    GtkWidget *editor_area;
    GtkWidget *output_scroll;
    GtkWidget *status_box;
    GError *error = NULL;

    win = g_new0(ed_window, 1);
    win->menus = g_ptr_array_new();
    win->docs = g_ptr_array_new();
    win->active = -1;
    win->theme = g_strdup(ED_THEME_LIGHT);
    win->application =
        gtk_application_new("ai.cplus.codeeditor", G_APPLICATION_NON_UNIQUE);
    if (!win->application) {
        set_error(win, "cannot create GtkApplication");
        return win;
    }
    if (!g_application_register(G_APPLICATION(win->application), NULL, &error)) {
        set_error(win, "cannot register application: %s",
                  error ? error->message : "unknown error");
        g_clear_error(&error);
        return win;
    }
    g_signal_connect(win->application, "activate", G_CALLBACK(on_activate), win);

    win->window = GTK_WINDOW(gtk_application_window_new(win->application));
    g_object_add_weak_pointer(G_OBJECT(win->window), (gpointer *)&win->window);
    gtk_window_set_title(win->window, title && *title ? title : "C+ code editor");
    gtk_window_set_default_size(win->window, width > 0 ? width : 1200,
                                height > 0 ? height : 760);

    win->css = gtk_css_provider_new();
    gtk_css_provider_load_from_string(win->css, ED_CSS);
    gtk_style_context_add_provider_for_display(
        gdk_display_get_default(), GTK_STYLE_PROVIDER(win->css),
        GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);

    win->menubar = gtk_popover_menu_bar_new_from_model(NULL);
    win->menubar_model = g_menu_new();

    win->toolbar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_widget_add_css_class(win->toolbar, "toolbar");
    gtk_widget_add_css_class(win->toolbar, "ed-toolbar");
    gtk_widget_set_margin_start(win->toolbar, 6);
    gtk_widget_set_margin_end(win->toolbar, 6);
    gtk_widget_set_margin_top(win->toolbar, 4);
    gtk_widget_set_margin_bottom(win->toolbar, 4);

    win->explorer_slot = scrolled(NULL, GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
    gtk_widget_add_css_class(win->explorer_slot, "ed-explorer");
    gtk_widget_set_size_request(win->explorer_slot, 220, -1);

    win->notebook = gtk_notebook_new();
    gtk_widget_add_css_class(win->notebook, "ed-tabs");
    gtk_notebook_set_scrollable(GTK_NOTEBOOK(win->notebook), TRUE);
    gtk_notebook_set_show_border(GTK_NOTEBOOK(win->notebook), FALSE);
    gtk_widget_set_hexpand(win->notebook, TRUE);
    gtk_widget_set_vexpand(win->notebook, TRUE);
    g_signal_connect(win->notebook, "switch-page", G_CALLBACK(on_switch_page), win);

    build_find_bar(win);
    build_goto_bar(win);

    win->output_view = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(win->output_view), FALSE);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(win->output_view), TRUE);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(win->output_view), GTK_WRAP_WORD_CHAR);
    gtk_text_view_set_top_margin(GTK_TEXT_VIEW(win->output_view), 4);
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(win->output_view), 8);
    gtk_widget_add_css_class(win->output_view, "ed-output");
    win->output_buffer =
        gtk_text_view_get_buffer(GTK_TEXT_VIEW(win->output_view));
    gtk_text_buffer_set_text(win->output_buffer,
                             "C+ code editor ready.", -1);
    output_scroll = scrolled(win->output_view, GTK_POLICY_AUTOMATIC,
                             GTK_POLICY_AUTOMATIC);
    gtk_widget_set_size_request(output_scroll, -1, 96);

    editor_area = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_box_append(GTK_BOX(editor_area), win->notebook);
    gtk_box_append(GTK_BOX(editor_area), win->goto_bar);
    gtk_box_append(GTK_BOX(editor_area), win->find_bar);
    gtk_widget_set_hexpand(editor_area, TRUE);
    gtk_widget_set_vexpand(editor_area, TRUE);

    paned = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_paned_set_start_child(GTK_PANED(paned), win->explorer_slot);
    gtk_paned_set_end_child(GTK_PANED(paned), editor_area);
    gtk_paned_set_resize_start_child(GTK_PANED(paned), FALSE);
    gtk_paned_set_shrink_start_child(GTK_PANED(paned), FALSE);
    gtk_paned_set_position(GTK_PANED(paned), 220);

    GtkWidget *split = gtk_paned_new(GTK_ORIENTATION_VERTICAL);
    gtk_paned_set_start_child(GTK_PANED(split), paned);
    gtk_paned_set_end_child(GTK_PANED(split), output_scroll);
    gtk_paned_set_resize_end_child(GTK_PANED(split), FALSE);
    gtk_paned_set_shrink_end_child(GTK_PANED(split), FALSE);
    gtk_paned_set_position(GTK_PANED(split), height > 200 ? height - 150 : 520);
    gtk_widget_set_vexpand(split, TRUE);

    status_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_widget_add_css_class(status_box, "ed-status");
    win->status_left = gtk_label_new("Ready");
    win->status_right = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(win->status_left), 0.0f);
    gtk_label_set_xalign(GTK_LABEL(win->status_right), 1.0f);
    gtk_widget_set_hexpand(win->status_left, TRUE);
    gtk_box_append(GTK_BOX(status_box), win->status_left);
    gtk_box_append(GTK_BOX(status_box), win->status_right);
    win->status_bar = status_box;

    root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_box_append(GTK_BOX(root), win->menubar);
    gtk_box_append(GTK_BOX(root), win->toolbar);
    gtk_box_append(GTK_BOX(root), split);
    gtk_box_append(GTK_BOX(root), status_box);
    gtk_window_set_child(win->window, root);

    win->part_flags = ED_PART_WINDOW | ED_PART_MENUBAR | ED_PART_TOOLBAR |
                      ED_PART_TABS | ED_PART_EDITOR | ED_PART_FIND |
                      ED_PART_STATUS | ED_PART_DIALOGS;
    install_shortcuts(win);
    return win;
}

void *ed_open(const char *title, int width, int height) {
    ed_window *win;
    if (!gtk_init_check())
        return NULL;
    win = build_window(title, width, height);
    if (!win->window) {
        g_free(win->error);
        g_free(win);
        return NULL;
    }
    gtk_window_present(win->window);
    return win;
}

void ed_run(void *handle, int argc, char **argv) {
    ed_window *win = (ed_window *)handle;
    (void)argc;
    (void)argv;
    if (!win || !win->application)
        return;
    g_application_run(G_APPLICATION(win->application), 0, NULL);
}

int ed_pump(void *handle, int rounds) {
    ed_window *win = (ed_window *)handle;
    int i;
    if (!win)
        return 0;
    if (rounds <= 0)
        rounds = 1;
    for (i = 0; i < rounds; i++) {
        while (g_main_context_iteration(NULL, FALSE)) {
        }
        g_usleep(5000);
    }
    return win->action_count;
}

int ed_save_screenshot(void *handle, const char *path) {
    ed_window *win = (ed_window *)handle;
    GdkPaintable *paintable;
    GtkSnapshot *snapshot;
    GskRenderNode *node;
    GskRenderer *renderer;
    GdkTexture *texture;
    GError *error = NULL;
    int width;
    int height;
    if (!win || !win->window || !path || !*path)
        return 0;
    width = gtk_widget_get_width(GTK_WIDGET(win->window));
    height = gtk_widget_get_height(GTK_WIDGET(win->window));
    if (width <= 0 || height <= 0) {
        set_error(win, "window has no allocated size yet");
        return 0;
    }
    paintable = gtk_widget_paintable_new(GTK_WIDGET(win->window));
    snapshot = gtk_snapshot_new();
    gdk_paintable_snapshot(paintable, snapshot, (double)width, (double)height);
    node = gtk_snapshot_free_to_node(snapshot);
    g_object_unref(paintable);
    if (!node) {
        set_error(win, "cannot snapshot window");
        return 0;
    }
    renderer = gsk_cairo_renderer_new();
    if (!gsk_renderer_realize(renderer, NULL, &error)) {
        set_error(win, "cannot realize renderer: %s",
                  error ? error->message : "unknown error");
        g_clear_error(&error);
        gsk_render_node_unref(node);
        g_object_unref(renderer);
        return 0;
    }
    texture = gsk_renderer_render_texture(
        renderer, node, &GRAPHENE_RECT_INIT(0, 0, (float)width, (float)height));
    gsk_renderer_unrealize(renderer);
    g_object_unref(renderer);
    gsk_render_node_unref(node);
    if (!texture) {
        set_error(win, "cannot render window to a texture");
        return 0;
    }
    gdk_texture_save_to_png(texture, path);
    g_object_unref(texture);
    return 1;
}

void ed_set_action_handler(void *handle, ed_action_handler handler,
                           void *userdata) {
    ed_window *win = (ed_window *)handle;
    if (!win)
        return;
    win->handler = handler;
    win->handler_data = userdata;
}

int ed_parts(const void *handle) {
    const ed_window *win = (const ed_window *)handle;
    return win ? win->part_flags : 0;
}

const char *ed_error(const void *handle) {
    const ed_window *win = (const ed_window *)handle;
    if (!win || !win->error)
        return "";
    return win->error;
}

void ed_quit(void *handle) {
    ed_window *win = (ed_window *)handle;
    if (!win || !win->window)
        return;
    gtk_window_destroy(win->window);
}

void ed_close(void *handle) {
    ed_window *win = (ed_window *)handle;
    if (!win)
        return;
    if (win->window) {
        g_object_remove_weak_pointer(G_OBJECT(win->window),
                                     (gpointer *)&win->window);
        gtk_window_destroy(win->window);
        win->window = NULL;
    }
    if (win->application) {
        g_object_unref(win->application);
        win->application = NULL;
    }
    if (win->menus) {
        for (guint i = 0; i < win->menus->len; i++) {
            ed_menu *menu = (ed_menu *)g_ptr_array_index(win->menus, i);
            g_free(menu->name);
            g_clear_object(&menu->menu);
            g_free(menu);
        }
        g_ptr_array_unref(win->menus);
    }
    if (win->docs) {
        for (guint i = 0; i < win->docs->len; i++) {
            ed_doc *doc = (ed_doc *)g_ptr_array_index(win->docs, i);
            doc_free(doc);
        }
        g_ptr_array_unref(win->docs);
    }
    g_clear_object(&win->menubar_model);
    g_clear_object(&win->css);
    g_clear_pointer(&win->text_cache, g_free);
    g_clear_pointer(&win->data_dir, g_free);
    g_clear_pointer(&win->theme, g_free);
    g_clear_pointer(&win->explorer_root, g_free);
    g_clear_pointer(&win->error, g_free);
    g_free(win);
}
