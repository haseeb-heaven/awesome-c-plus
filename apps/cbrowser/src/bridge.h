/*
 * bridge.h — C ABI of the native AppKit + WKWebView engine used by cbrowser.
 * The engine owns the window, toolbar, bookmarks bar, tabs, find bar and
 * WebKit; the C+ side owns the CLI, URL normalization, the start page and the
 * bookmark/zoom persistence stores (it hands them in through the callbacks in
 * cbrowser.h and cb_engine_set_normalizer / cb_engine_run).
 */
#ifndef CB_BRIDGE_H
#define CB_BRIDGE_H
#include <stddef.h>

#if defined(__cplusplus) || defined(__OBJC__)
#define CB_NULLABLE _Nullable
#else
#define CB_NULLABLE
#endif

/* Called by the engine when the address bar is submitted. Returns 1 and
 * writes a loadable URL into out, 0 on failure. */
typedef int (*cb_normalize_fn)(const char *input, char *out, size_t cap);

void cb_engine_set_normalizer(cb_normalize_fn fn);

/* Open the browser window with one tab per URL (urls may be NULL). When no
 * URL is given the first tab shows start_html. Blocks until the app quits.
 * Returns 0 on success, -1 on error (err filled). */
int cb_engine_run(const char *title, const char *const *urls, int count,
                  const char *start_html, char *err, int errcap);

/* Headless WebKit render: load url in an off-screen WKWebView, wait for the
 * load to finish and write "title\n<innerText>" (truncated to cap). Returns
 * 0 on success, -1 on error/timeout. */
int cb_engine_fetch(const char *url, char *out, int cap, int timeout_ms,
                    char *err, int errcap);

/* 1 when a WKWebView can be created on this machine, 0 otherwise. */
int cb_engine_available(void);

#endif
