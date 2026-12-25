/* C interface to the macOS Accessibility / CoreGraphics shim (shim.m). */
#ifndef MC_SHIM_H
#define MC_SHIM_H
#ifndef CPLUS_NULLABLE
#define CPLUS_NULLABLE
#endif

#include <stddef.h>

typedef struct mc_window {
    int window_id;
    int pid;
    int layer;
    int on_screen;
    double x;
    double y;
    double w;
    double h;
    char app[256];
    char title[512];
} mc_window;

/* 1 = trusted/granted, 0 = missing. prompt != 0 shows the system permission prompt. */
int mc_permissions(int prompt, int *ax_trusted, int *screen_trusted);

/* Returns number of windows written (<= max), -1 on error. */
int mc_list_windows(mc_window *out, int max, char *err, int errcap);

/* window_id < 0 captures the main display; >= 0 captures that window. 0 on success. */
int mc_screenshot(const char *path, int window_id, char *err, int errcap);

int mc_mouse_move(double x, double y, char *err, int errcap);
int mc_click(double x, double y, int right_button, int double_click, char *err, int errcap);
int mc_type_text(const char *utf8, char *err, int errcap);
int mc_key(const char *combo, char *err, int errcap);
int mc_scroll(int lines, double x, double y, int has_xy, char *err, int errcap);
int mc_clipboard_get(char *out, int cap, char *err, int errcap);
int mc_clipboard_set(const char *text, char *err, int errcap);
int mc_activate(const char *target, char *err, int errcap);

#endif

/* ---- accessibility tree (view / act by ref) ---- */
typedef struct mc_ax_node {
    int ref;            /* e<ref> */
    int depth;
    int focused;
    int actions;        /* bit 1 = press, bit 2 = confirm, bit 4 = show menu */
    double x;
    double y;
    double w;
    double h;
    char role[48];
    char subrole[32];
    char name[256];
    char value[512];
    char identifier[128];
} mc_ax_node;

/* Dump the AX tree of app `pid` (depth <= max_depth). Fills `out` up to `max`
 * nodes and returns the count, or -1 on error (permission/AX failure).
 * Refs are kept in a per-process table for mc_ax_* operations. */
int mc_ax_dump(int pid, int max_depth, mc_ax_node *out, int max, char *err, int errcap);
void mc_ax_clear(void);
int mc_ax_press_ref(int ref, char *err, int errcap);
int mc_ax_click_ref(int ref, char *err, int errcap);
int mc_ax_set_text_ref(int ref, const char *text, char *err, int errcap);
int mc_ax_menu(int pid, const char *path, char *err, int errcap);
int mc_ax_focus_app(int pid, char *err, int errcap);
int mc_pid_for_window(int window_id);
int mc_open_app(const char *app, const char *const *files, int nfiles, char *err, int errcap);
int mc_run_script(const char *language, const char *code, char *out, int outcap, int timeout_s, char *err, int errcap);

/* ---- tiny JSON DOM (NSJSONSerialization backed) for tool arguments ---- */
typedef struct mc_json mc_json;
mc_json *mc_json_parse(const char *text);
void mc_json_free(mc_json *root);
mc_json *mc_json_member(mc_json *node, const char *key);
mc_json *mc_json_index(mc_json *node, int index);
int mc_json_count(mc_json *node);
int mc_json_is_array(mc_json *node);
const char *mc_json_str(mc_json *node, const char *key, CPLUS_NULLABLE const char *fallback);
const char *mc_json_as_str(mc_json *node, CPLUS_NULLABLE const char *fallback);
int mc_json_int(mc_json *node, const char *key, int fallback);
double mc_json_double(mc_json *node, const char *key, double fallback);
double mc_json_num(mc_json *node, double fallback);
int mc_json_bool(mc_json *node, const char *key, int fallback);
const char *mc_json_raw(mc_json *node);
