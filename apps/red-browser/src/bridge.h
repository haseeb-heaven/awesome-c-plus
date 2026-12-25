/*
 * bridge.h — C ABI of the native AppKit + WKWebView engine used by
 * red-browser. The engine owns windows, tabs and WebKit; the C+ side owns
 * the CLI, URL normalization and the start page (it hands them in through
 * rb_engine_set_normalizer and rb_engine_run).
 */
#ifndef RED_BRIDGE_H
#define RED_BRIDGE_H
#include <stddef.h>

#if defined(__cplusplus) || defined(__OBJC__)
#define RB_NULLABLE _Nullable
#else
#define RB_NULLABLE
#endif

/* Called by the engine when the address bar is submitted. Returns 1 and
 * writes a loadable URL into out, 0 on failure. */
typedef int (*rb_normalize_fn)(const char *input, char *out, size_t cap);

void rb_engine_set_normalizer(rb_normalize_fn fn);

/* Open the browser window with one tab per URL (urls may be NULL). When no
 * URL is given the first tab shows start_html. Blocks until the app quits.
 * Returns 0 on success, -1 on error (err filled). */
int rb_engine_run(const char *title, const char *const *urls, int count,
                  const char *start_html, char *err, int errcap);

/* Headless WebKit render: load url in an off-screen WKWebView, wait for the
 * load to finish and write "title\n<innerText>" (truncated to cap). Returns
 * 0 on success, -1 on error/timeout. */
int rb_engine_fetch(const char *url, char *out, int cap, int timeout_ms,
                    char *err, int errcap);

/* 1 when a WKWebView can be created on this machine, 0 otherwise. */
int rb_engine_available(void);

#endif
