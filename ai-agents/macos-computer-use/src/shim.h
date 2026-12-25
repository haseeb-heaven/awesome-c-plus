/* C interface to the macOS Accessibility / CoreGraphics shim (shim.m). */
#ifndef MC_SHIM_H
#define MC_SHIM_H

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
