/* cb_layout_box.cp — layout lifecycle, computed-style intake, box tree
 * construction, public lookups and hit testing.
 *
 * Box indexes are 1-based: index 0 is reserved so CB_INDEX_NONE (0) can
 * never name a real box. Every CbBox.rect is in page coordinates.
 *
 * The layout state is CbLayout (class in cb_layout.hp); the engine state
 * and algorithms are CbLayoutCtx methods inlined in cb_layout_internal.hp.
 * This translation unit keeps the string helpers and the public cb_layout_*
 * wrappers that delegate to the class methods.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "../include/cb_layout.hp"
#include "cb_layout_internal.hp"

/* ------------------------------------------------------------------ */
/* Small parsing helpers                                               */
/* ------------------------------------------------------------------ */

void cb_lay_trim_copy(const char *raw, char *dst, size_t cap) {
    size_t len;
    size_t start = 0;
    size_t end;
    if (!dst || cap == 0) return;
    dst[0] = '\0';
    if (!raw) return;
    len = strlen(raw);
    while (start < len && (raw[start] == ' ' || raw[start] == '\t' || raw[start] == '\n' ||
                           raw[start] == '\r' || raw[start] == '\f'))
        start++;
    end = len;
    while (end > start && (raw[end - 1] == ' ' || raw[end - 1] == '\t' || raw[end - 1] == '\n' ||
                           raw[end - 1] == '\r' || raw[end - 1] == '\f'))
        end--;
    len = end - start;
    if (len >= cap) len = cap - 1;
    memcpy(dst, raw + start, len);
    dst[len] = '\0';
}

int cb_lay_parse_number(const char *raw, float *out) {
    char buf[64];
    char *endp = buf;
    double v;
    cb_lay_trim_copy(raw, buf, sizeof(buf));
    if (buf[0] == '\0') return 0;
    v = strtod(buf, &endp);
    if (endp == buf) return 0;
    if (out) *out = (float)v;
    return 1;
}

/* ------------------------------------------------------------------ */
/* Lifecycle wrappers and compute entry point                          */
/* ------------------------------------------------------------------ */

void cb_viewport_init(CbViewport *vp, float width, float height, float dpr) {
    if (!vp) return;
    if (width < 0.0f) width = 0.0f;
    if (height < 0.0f) height = 0.0f;
    if (dpr < 0.1f) dpr = 1.0f;
    vp->width = width;
    vp->height = height;
    vp->dpr = dpr;
}

void cb_layout_init(CbLayout *layout) {
    layout->init();
}

void cb_layout_drop(CbLayout *layout) {
    layout->drop();
}

void cb_layout_clear(CbLayout *layout) {
    layout->clear();
}

int cb_layout_compute(CbLayout *layout, const CbDom *dom, const CbStyleTable *styles,
                      const CbViewport *viewport, CbFontDb *fonts, CbImageLoader load_image,
                      void *loader_ctx) {
    CbLayoutCtx ctx;
    return ctx.compute(layout, dom, styles, viewport, fonts, load_image, loader_ctx);
}

/* ------------------------------------------------------------------ */
/* Public lookup wrappers                                              */
/* ------------------------------------------------------------------ */

const CbBox *cb_layout_box(const CbLayout *layout, uint32_t box_index) {
    CbLayout *m = (CbLayout *)layout;
    return m->box(box_index);
}

uint32_t cb_layout_box_index_for_node(const CbLayout *layout, uint32_t node) {
    CbLayout *m = (CbLayout *)layout;
    return m->box_index_for_node(node);
}

const CbBox *cb_layout_box_for_node(const CbLayout *layout, uint32_t node) {
    CbLayout *m = (CbLayout *)layout;
    return m->box_for_node(node);
}

const CbTextRun *cb_layout_run(const CbLayout *layout, uint32_t index) {
    CbLayout *m = (CbLayout *)layout;
    return m->run(index);
}

float cb_layout_full_height(const CbLayout *layout) {
    CbLayout *m = (CbLayout *)layout;
    return m->full_height();
}

uint32_t cb_layout_hit_test(const CbLayout *layout, float x, float y) {
    CbLayout *m = (CbLayout *)layout;
    return m->hit_test(x, y);
}
