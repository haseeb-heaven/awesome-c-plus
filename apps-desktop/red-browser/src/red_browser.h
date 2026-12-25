/*
 * red_browser.h — public API of the red-browser C+ core: embedded start page
 * and address-bar URL normalization. rb_run() opens the Modern C+ SDL3
 * window and page view from the same .cp source.
 */
#ifndef RED_BROWSER_H
#define RED_BROWSER_H
#include <stddef.h>
#include "cplus/cplus.h"

const char *rb_start_page_html(void);
int rb_normalize_url(const char *input, char *out, size_t cap);
void rb_run(CPLUS_NULLABLE const char *start_url, const char *start_page_html);

#endif
