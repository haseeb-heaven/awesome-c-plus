/*
 * mac_shim.h — C ABI for the Apple framework calls the C+ launcher hands
 * actions to: window layouts through Accessibility, appearance toggle,
 * screen saver, sleep, opening an app, and reading the clipboard.
 */
#ifndef LCH_MAC_SHIM_H
#define LCH_MAC_SHIM_H
#include <stddef.h>

/* layout: 0 = Left half, 1 = Right half, 2 = Center, 3 = Maximize */
int lch_layout_window(int layout);
int lch_toggle_appearance(void);
int lch_screensaver(void);
int lch_sleep(void);
int lch_open_path(const char *path);
int lch_ax_trusted(void);
int lch_clipboard_get(char *out, int cap);
int lch_clipboard_set(const char *text);

#endif
