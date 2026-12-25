/* Non-macOS stub: headless modes work everywhere, the native window needs AppKit. */
#include <stdio.h>
#include "mac_window.h"
struct MacWindow { int dummy; };
MacWindow *mac_window_open(const char *title, int w, int h) {
    (void)title; (void)w; (void)h;
    fprintf(stderr, "windowed mode needs macOS/AppKit; use --frames/--selftest/--bench\n");
    return 0;
}
void mac_window_present(MacWindow *win, const uint32_t *pixels) { (void)win; (void)pixels; }
int mac_window_poll(MacWindow *win) { (void)win; return KEY_ESC; }
int mac_window_held(MacWindow *win, int key) { (void)win; (void)key; return 0; }
int mac_window_closed(MacWindow *win) { (void)win; return 1; }
double mac_window_time(MacWindow *win) { (void)win; return 0.0; }
void mac_window_close(MacWindow *win) { (void)win; }
