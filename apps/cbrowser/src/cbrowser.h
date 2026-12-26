/*
 * cbrowser.h — public API of the cbrowser Modern C+ core: embedded start page,
 * address-bar URL normalization, the persisted JSON stores (bookmarks, zoom,
 * settings, history, session, downloads) and the command line. The AppKit +
 * WKWebView engine (bridge.h / bridge.m) calls back into these functions for
 * persistence.
 */
#ifndef CBROWSER_H
#define CBROWSER_H
#include <stddef.h>

const char *cb_start_page_html(void);
int cb_normalize_url(const char *input, char *out, size_t cap);
void cb_run(const char *const *urls, int count, const char *start_page_html);

/* State directory: call once before any store access. NULL picks
 * $CBROWSER_STATE_DIR, else ~/Library/Application Support/CBrowser. */
void cb_state_init(const char *dir);
const char *cb_state_dir(void);

/* Bookmarks */
int cb_bookmarks_count(void);
int cb_bookmark_at(int index, char *url, size_t urlcap, char *title, size_t titlecap);
int cb_bookmark_contains(const char *url);
int cb_bookmarks_add(const char *url, const char *title);
int cb_bookmarks_remove(const char *url);
int cb_bookmarks_toggle(const char *url, const char *title);

/* Per-site zoom */
int cb_zoom_get(const char *url);
int cb_zoom_set(const char *url, int percent);
int cb_zoom_site(const char *url, char *out, size_t cap);

/* Settings: key/value pairs persisted in settings.json.
 * Keys: homepage, search_engine (duckduckgo|google|bing|brave|startpage),
 * download_dir, restore_session (1|0), default_zoom. */
int cb_setting_get(const char *key, char *out, size_t cap);
int cb_setting_set(const char *key, const char *value);
int cb_setting_int(const char *key, int fallback);

/* Browsing history (most recent first, de-duplicated by URL, capped). */
int cb_history_count(void);
int cb_history_at(int index, char *url, size_t urlcap, char *title, size_t titlecap, long long *visited);
int cb_history_add(const char *url, const char *title);
int cb_history_remove(const char *url);
int cb_history_clear(void);
int cb_history_search(const char *query, int nth);

/* Session: newline-separated URLs + active tab index persisted in session.json. */
int cb_session_save(const char *const *urls, int count, int active);
int cb_session_load(char *out, size_t outcap, int *active);
int cb_session_clear(void);

/* Downloads ledger persisted in downloads.json. */
int cb_download_add(const char *url, const char *filename, const char *path, long long total);
int cb_download_update(const char *path, long long received, long long total, const char *state);
int cb_download_remove(const char *path);
int cb_downloads_clear_finished(void);
int cb_download_count(void);
int cb_download_at(int index, char *url, size_t urlcap, char *filename, size_t fncap,
                   char *path, size_t pathcap, char *state, size_t statecap,
                   long long *received, long long *total);

#endif
