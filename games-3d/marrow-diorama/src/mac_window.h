#ifndef MAC_WINDOW_H
#define MAC_WINDOW_H
#include <stdint.h>

typedef struct MacWindow MacWindow;

enum {
    KEY_UP = 256, KEY_DOWN = 257, KEY_LEFT = 258, KEY_RIGHT = 259,
    KEY_SHIFT = 260, KEY_ESC = 27, KEY_ENTER = 13, KEY_SPACE = 32,
    KEY_TAB = 9, KEY_BACKSPACE = 127
};

MacWindow *mac_window_open(const char *title, int w, int h);
void mac_window_present(MacWindow *win, const uint32_t *pixels);
int  mac_window_poll(MacWindow *win);
int  mac_window_held(MacWindow *win, int key);
int  mac_window_closed(MacWindow *win);
double mac_window_time(MacWindow *win);
void mac_window_close(MacWindow *win);
#endif
