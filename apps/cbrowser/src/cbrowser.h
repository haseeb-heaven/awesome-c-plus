/*
 * cbrowser.h — public API of the cbrowser Modern C+ core: embedded start page,
 * address-bar URL normalization, the bookmarks + zoom JSON stores and the
 * command line. The AppKit + WKWebView engine (bridge.h / bridge.m) calls
 * back into these functions for persistence.
 */
#ifndef CBROWSER_H
#define CBROWSER_H
#include <stddef.h>

const char *cb_start_page_html(void);
int cb_normalize_url(const char *input, char *out, size_t cap);
void cb_run(const char *const *urls, int count, const char *start_page_html);

/* State directory: call once before bookmarks / zoom access. NULL picks
 * $CBROWSER_STATE_DIR, else ~/Library/Application Support/CBrowser. */
void cb_state_init(const char *dir);

int cb_bookmarks_count(void);
int cb_bookmark_at(int index, char *url, size_t urlcap, char *title, size_t titlecap);
int cb_bookmark_contains(const char *url);
int cb_bookmarks_add(const char *url, const char *title);
int cb_bookmarks_remove(const char *url);
int cb_bookmarks_toggle(const char *url, const char *title);

int cb_zoom_get(const char *url);
int cb_zoom_set(const char *url, int percent);
int cb_zoom_site(const char *url, char *out, size_t cap);

#endif
