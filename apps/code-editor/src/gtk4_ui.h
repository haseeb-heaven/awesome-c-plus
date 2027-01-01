/* Plain-C ABI for the GTK4 + GtkSourceView editor shell.
 *
 * The whole editor window lives behind this thin boundary: the C+ application
 * includes only this header (through gtk_app.hp), so the C+ analyser never
 * parses gtk/gtk.h or gtksourceview/gtksource.h. Every handle is opaque, every
 * function tolerates a NULL handle, offsets are UTF-8 byte offsets into the
 * current document (converted internally to GTK character offsets), and
 * strings returned here stay valid until the next call that replaces them.
 */
#ifndef CODE_EDITOR_GTK4_UI_H
#define CODE_EDITOR_GTK4_UI_H

#ifdef __cplusplus
extern "C" {
#endif

/* Action ids reported to the ed_action_handler registered by the app. */
#define ED_ACTION_NEW 1
#define ED_ACTION_OPEN 2
#define ED_ACTION_SAVE 3
#define ED_ACTION_SAVE_AS 4
#define ED_ACTION_CLOSE_TAB 5
#define ED_ACTION_NEXT_TAB 6
#define ED_ACTION_PREV_TAB 7
#define ED_ACTION_UNDO 8
#define ED_ACTION_REDO 9
#define ED_ACTION_FIND 10
#define ED_ACTION_REPLACE 11
#define ED_ACTION_FIND_NEXT 12
#define ED_ACTION_FIND_PREV 13
#define ED_ACTION_REPLACE_ONE 14
#define ED_ACTION_REPLACE_ALL 15
#define ED_ACTION_GOTO_LINE 16
#define ED_ACTION_GOTO_APPLY 17
#define ED_ACTION_THEME 18
#define ED_ACTION_TOGGLE_EXPLORER 19
#define ED_ACTION_ABOUT 20
#define ED_ACTION_QUIT 21
/* Events raised by the shell after it changed state. */
#define ED_ACTION_FILE_LOADED 22
#define ED_ACTION_FILE_SAVED 23
#define ED_ACTION_TAB_CHANGED 24
#define ED_ACTION_CURSOR_MOVED 25
#define ED_ACTION_FIND_CHANGED 26
#define ED_ACTION_GOTO_CHANGED 27
#define ED_ACTION_DIRTY_CHANGED 28
#define ED_ACTION_CONFIRM_SAVE 29
#define ED_ACTION_CONFIRM_DISCARD 30
#define ED_ACTION_TAB_CLOSED 31

/* Capability bits returned by ed_parts(). */
#define ED_PART_WINDOW 1
#define ED_PART_MENUBAR 2
#define ED_PART_TOOLBAR 4
#define ED_PART_TABS 8
#define ED_PART_EXPLORER 16
#define ED_PART_EDITOR 32
#define ED_PART_FIND 64
#define ED_PART_STATUS 128
#define ED_PART_DIALOGS 256
#define ED_PARTS_ALL 511

typedef void (*ed_action_handler)(void *userdata, int action);

/* Lifecycle. ed_open returns NULL when the toolkit cannot start. */
void *ed_open(const char *title, int width, int height);
void ed_run(void *win, int argc, char **argv);
int ed_pump(void *win, int rounds);
void ed_quit(void *win);
void ed_close(void *win);
const char *ed_error(const void *win);
int ed_parts(const void *win);
void ed_set_action_handler(void *win, ed_action_handler handler, void *userdata);

/* Chrome: data directory (language-specs/, styles/), explorer, menus. */
int ed_set_data_dir(void *win, const char *dir);
int ed_set_explorer_root(void *win, const char *path);
void ed_toggle_explorer(void *win);
int ed_add_menu(void *win, const char *menu, const char *label, int action);
int ed_add_toolbar_button(void *win, const char *label, int action);

/* Documents and tabs. */
int ed_tab_count(const void *win);
int ed_current_tab(const void *win);
int ed_new_tab(void *win);
int ed_open_file(void *win, const char *path);
int ed_save_current(void *win);
int ed_save_as(void *win, const char *path);
int ed_close_current_tab(void *win);
void ed_request_close(void *win);
void ed_close_tab_at(void *win, int index);
int ed_next_tab(void *win);
int ed_prev_tab(void *win);
int ed_goto_tab(void *win, int index);
int ed_is_dirty(const void *win);
int ed_mark_clean(void *win);

/* Current document content and metadata. */
const char *ed_current_text(void *win);
int ed_current_length(void *win);
const char *ed_current_path(const void *win);
const char *ed_current_language_id(const void *win);
const char *ed_current_language_name(const void *win);
int ed_set_language(void *win, const char *lang_id);
int ed_set_text(void *win, const char *text, int length);
void ed_insert_at_cursor(void *win, const char *text);
int ed_replace_range(void *win, int start, int end, const char *replacement);
void ed_select_range(void *win, int start, int end);
void ed_goto_offset(void *win, int offset);
int ed_cursor_offset(void *win);
int ed_cursor_line(const void *win);
int ed_cursor_column(const void *win);
void ed_undo(void *win);
void ed_redo(void *win);
int ed_can_undo(const void *win);
int ed_can_redo(const void *win);
void ed_focus_editor(void *win);

/* Find/replace and go-to-line bars. */
void ed_show_find_bar(void *win, int mode);
int ed_set_find_query(void *win, const char *query);
const char *ed_find_query(void *win);
int ed_set_replace_query(void *win, const char *query);
const char *ed_replace_query(void *win);
void ed_set_find_status(void *win, const char *text);
int ed_find_case_sensitive(const void *win);
void ed_show_goto_bar(void *win, int show);
const char *ed_goto_query(void *win);

/* Theme, status bar, title, dialogs, screenshot. */
const char *ed_set_theme(void *win, const char *name);
const char *ed_current_theme(const void *win);
void ed_set_status(void *win, const char *left, const char *right);
void ed_set_output(void *win, const char *text);
void ed_append_output(void *win, const char *text);
void ed_set_title(void *win, const char *title);
void ed_show_open_dialog(void *win);
void ed_show_save_dialog(void *win);
void ed_show_about_dialog(void *win);
int ed_save_screenshot(void *win, const char *path);

#ifdef __cplusplus
}
#endif
#endif /* CODE_EDITOR_GTK4_UI_H */
