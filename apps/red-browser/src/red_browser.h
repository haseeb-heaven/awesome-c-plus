/*
 * red_browser.h — public API of the red-browser C+ core: embedded start page,
 * address-bar URL normalization and the tab list handed to the native
 * AppKit + WKWebView engine (bridge.h / bridge.m).
 */
#ifndef RED_BROWSER_H
#define RED_BROWSER_H
#include <stddef.h>
#include "cplus/cplus.h"

const char *rb_start_page_html(void);
int rb_normalize_url(const char *input, char *out, size_t cap);
void rb_run(const char *const *urls, int count, const char *start_page_html);

#endif
