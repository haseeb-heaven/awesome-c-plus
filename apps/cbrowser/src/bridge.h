/*
 * bridge.h — C ABI of the native AppKit + WKWebView engine used by cbrowser.
 * The engine owns the windows, toolbar, bookmarks bar, tabs, find bar, JS
 * dialogs, downloads, history/settings panels and WebKit; the C+ side owns the
 * CLI, URL normalization, the start page and every persistence store (handed
 * in through the callbacks in cbrowser.h and cb_engine_set_normalizer).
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

/* Launch options for the windowed browser. */
#define CB_RUN_PRIVATE 1
#define CB_RUN_NO_RESTORE 2
#define CB_PANEL_NONE 0
#define CB_PANEL_HISTORY 1
#define CB_PANEL_SETTINGS 2
#define CB_PANEL_DOWNLOADS 3

typedef struct {
    int flags;
    int panel;
} CBOptions;

/* Open the browser window with one tab per URL (urls may be NULL). When no
 * URL is given the first tab restores the saved session or shows start_html.
 * Blocks until the app quits. Returns 0 on success, -1 on error (err filled). */
int cb_engine_run(const char *title, const char *const *urls, int count,
                  const char *start_html, char *err, int errcap);
int cb_engine_run_ex(const char *title, const char *const *urls, int count,
                     const char *start_html, const CBOptions *opts,
                     char *err, int errcap);

/* End-to-end engine autotest: drives a real window against base_url (a local
 * test server) covering navigation, tabs, dialogs, window.open, HTTP errors,
 * downloads, TLS errors, private windows and session persistence. Writes a
 * textual report into out and returns 0 when every check passed. */
int cb_engine_autotest(const char *base_url, const char *tls_url, int restore_only,
                       int hold_ms, char *out, int outcap, char *err, int errcap);

/* Offscreen snapshot: open the real window, load url (or the start page),
 * optionally open a panel ("main", "history", "settings", "downloads"), and
 * write a PNG of the rendering to out_path. For "downloads", download_url is
 * fetched first. Works without a live display. Returns 0 on success. */
int cb_engine_snapshot(const char *url, const char *panel, const char *download_url,
                       const char *out_path, char *err, int errcap);

/* Headless WebKit render: load url in an off-screen WKWebView, wait for the
 * load to finish and write "title\n<innerText>" (truncated to cap). HTTP
 * status >= 400 is reported as an error. Returns 0 on success, -1 otherwise. */
int cb_engine_fetch(const char *url, char *out, int cap, int timeout_ms,
                    char *err, int errcap);

/* 1 when a WKWebView can be created on this machine, 0 otherwise. */
int cb_engine_available(void);

#endif
