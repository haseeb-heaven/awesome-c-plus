/* cb_extract_links.cp — anchor extraction as a JSON array. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "../include/cb_extract.hp"
#include "cb_extract_int.h"

typedef struct CbxStrSet {
    char **items;
    size_t count;
    size_t cap;
} CbxStrSet;

static void strset_init(CbxStrSet *s) {
    memset(s, 0, sizeof(*s));
}

static void strset_drop(CbxStrSet *s) {
    size_t i;
    for (i = 0; i < s->count; i++) free(s->items[i]);
    free(s->items);
    memset(s, 0, sizeof(*s));
}

/* Returns 1 when newly inserted, 0 when already present, -1 on OOM. */
static int strset_insert(CbxStrSet *s, const char *v) {
    size_t i, n = strlen(v);
    for (i = 0; i < s->count; i++) {
        if (strlen(s->items[i]) == n && memcmp(s->items[i], v, n) == 0) return 0;
    }
    if (s->count == s->cap) {
        size_t nc = s->cap ? s->cap * 2 : 16;
        char **ni = (char **)realloc(s->items, nc * sizeof(char *));
        if (!ni) return -1;
        s->items = ni;
        s->cap = nc;
    }
    {
        char *copy = (char *)malloc(n + 1);
        if (!copy) return -1;
        memcpy(copy, v, n + 1);
        s->items[s->count++] = copy;
    }
    return 1;
}

typedef struct CbxLinkCtx {
    const CbDom *dom;
    const CbStyleTable *styles;
    const CbxBase *base;
    const CbxBase *page;
    int prune;
    CbxStrSet *seen;
    CbBuf *out;
    size_t count;
} CbxLinkCtx;

static int links_walk(CbxLinkCtx *ctx, uint32_t node, int depth) {
    uint32_t child;
    if (depth > 400) return 0;
    child = cb_dom_first_child(ctx->dom, node);
    while (child != CB_NODE_NONE) {
        const CbNode *n = cb_dom_node_const(ctx->dom, child);
        if (!n) break;
        if (n->type == CB_NT_ELEMENT) {
            CbxTag tag = cbx_tag_of(ctx->dom, child);
            const char *nm = cbx_tag_name(ctx->dom, child);
            if (tag != CBX_TAG_SKIP && tag != CBX_TAG_SCRIPT && tag != CBX_TAG_RP) {
                if (!(ctx->prune && cbx_noise(ctx->dom, child))) {
                    int vis = cbx_node_shows(ctx->dom, ctx->styles, child, tag);
                    if (vis != CBX_VIS_NO && vis != CBX_VIS_MARK) {
                        if (tag == CBX_TAG_A || strcmp(nm, "area") == 0) {
                            const char *href = cbx_attr(ctx->dom, child, "href");
                            CbBuf url;
                            int kind;
                            cb_buf_init(&url);
                            kind = cbx_resolve_url(ctx->base, href, &url);
                            if (kind != CBX_HREF_INERT && kind != CBX_HREF_EMPTY && url.data) {
                                CbxStrSet *seen = ctx->seen;
                                int fresh = strset_insert(seen, url.data);
                                if (fresh == 1) {
                                    CbBuf label;
                                    CbBuf collapsed;
                                    CbxBase dest;
                                    int internal = 0;
                                    cb_buf_init(&label);
                                    cb_buf_init(&collapsed);
                                    cbx_visible_text(ctx->dom, ctx->styles, child, 0, 1, &label);
                                    cbx_collapse(label.data ? label.data : "", label.len, &collapsed);
                                    if (collapsed.len == 0) {
                                        static const char *const fallback[] = {"alt", "aria-label", "title", NULL};
                                        int k;
                                        for (k = 0; fallback[k] && collapsed.len == 0; k++) {
                                            const char *v = cbx_attr(ctx->dom, child, fallback[k]);
                                            cbx_collapse(v, strlen(v), &collapsed);
                                        }
                                    }
                                    if (cbx_parse_base(url.data, &dest)) {
                                        const CbxBase *cmp = ctx->page->ok ? ctx->page : ctx->base;
                                        if (cmp->ok && dest.host.len == cmp->host.len && dest.scheme.len == cmp->scheme.len &&
                                            strncmp(dest.host.data, cmp->host.data, dest.host.len) == 0 &&
                                            strncmp(dest.scheme.data, cmp->scheme.data, dest.scheme.len) == 0) {
                                            internal = 1;
                                        }
                                        cbx_base_drop(&dest);
                                    }
                                    if (ctx->count > 0) cb_buf_putc(ctx->out, ',');
                                    cb_buf_append(ctx->out, "{\"url\":", 7);
                                    cbx_json_append(ctx->out, url.data);
                                    cb_buf_append(ctx->out, ",\"text\":", 8);
                                    cbx_json_append(ctx->out, collapsed.data ? collapsed.data : "");
                                    cb_buf_append(ctx->out, ",\"rel\":", 7);
                                    cbx_json_append(ctx->out, cbx_attr(ctx->dom, child, "rel"));
                                    cb_buf_append(ctx->out, ",\"internal\":", 12);
                                    cb_buf_append(ctx->out, internal ? "true" : "false", internal ? 4 : 5);
                                    cb_buf_putc(ctx->out, '}');
                                    ctx->count++;
                                    cb_buf_drop(&label);
                                    cb_buf_drop(&collapsed);
                                } else if (fresh < 0) {
                                    cb_buf_drop(&url);
                                    return -1;
                                }
                            }
                            cb_buf_drop(&url);
                        } else {
                            if (links_walk(ctx, child, depth + 1) != 0) return -1;
                        }
                    }
                }
            }
        }
        child = cb_dom_next_sibling(ctx->dom, child);
    }
    return 0;
}

int cb_extract_links(const CbDom *dom, const CbStyleTable *styles, const CbExtractOpts *opts,
                     CbBuf *out) {
    CbExtractOpts local;
    uint32_t root;
    CbxBase base, page;
    CbxStrSet seen;
    CbxLinkCtx ctx;
    int rc;
    if (!dom || !out) return -1;
    cb_extract_opts_init(&local);
    if (opts) local = *opts;
    cb_buf_clear(out);
    root = local.root;
    if (root == CB_NODE_NONE) root = dom->root;
    if (root == CB_NODE_NONE || root >= dom->node_count) {
        cb_buf_append(out, "[]", 2);
        return 0;
    }
    cbx_base_init(&base);
    cbx_base_init(&page);
    cbx_base_of(dom, local.base_url, &base);
    if (dom->source_url) cbx_parse_base(dom->source_url, &page);
    strset_init(&seen);
    memset(&ctx, 0, sizeof(ctx));
    ctx.dom = dom;
    ctx.styles = styles;
    ctx.base = &base;
    ctx.page = &page;
    ctx.prune = 0;
    ctx.seen = &seen;
    ctx.out = out;
    cb_buf_putc(out, '[');
    rc = links_walk(&ctx, root, 0);
    cb_buf_putc(out, ']');
    strset_drop(&seen);
    cbx_base_drop(&base);
    cbx_base_drop(&page);
    return rc;
}
