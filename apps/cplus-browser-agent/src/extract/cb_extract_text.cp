/* cb_extract_text.cp — visible text, options, readability main-content node. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "../include/cb_extract.hp"
#include "cb_extract_int.h"

void cb_extract_opts_init(CbExtractOpts *opts) {
    if (!opts) return;
    opts->root = CB_EXTRACT_ALL;
    opts->base_url = NULL;
    opts->main_only = 0;
    opts->links = 1;
    opts->images = 1;
    opts->prefer_markdown = 0;
}

/* ------------------------------------------------------------------ */
/* Visible text walker                                                 */
/* ------------------------------------------------------------------ */

typedef struct CbxPlain {
    CbBuf out;
    int gap;
    size_t lines;
    int tab;
} CbxPlain;

static void plain_flush(CbxPlain *p) {
    size_t i;
    if (p->lines > 0) {
        for (i = 0; i < p->lines; i++) cb_buf_putc(&p->out, '\n');
    } else if (p->tab) {
        cb_buf_putc(&p->out, '\t');
    } else if (p->gap && p->out.len > 0 && p->out.data[p->out.len - 1] != '\n') {
        cb_buf_putc(&p->out, ' ');
    }
    p->lines = 0;
    p->tab = 0;
    p->gap = 0;
}

static void plain_run(CbxPlain *p, const char *s, size_t len, int pre) {
    size_t i = 0;
    if (!s || len == 0) return;
    if (pre) {
        plain_flush(p);
        cb_buf_append(&p->out, s, len);
        return;
    }
    while (i < len) {
        if (cbx_is_ws((unsigned char)s[i])) {
            p->gap = 1;
            i++;
        } else {
            size_t a;
            plain_flush(p);
            a = i;
            while (i < len && !cbx_is_ws((unsigned char)s[i])) i++;
            cb_buf_append(&p->out, s + a, i - a);
        }
    }
}

static int node_flow_block(const CbDom *dom, const CbStyleTable *styles, uint32_t node, CbxTag tag) {
    if (styles) {
        CbIntern *in = cb_dom_intern((CbDom *)dom);
        uint32_t prop = cb_intern_get(in, "display");
        if (cb_style_has(styles, node, prop)) {
            if (cb_style_keyword_is(styles, node, prop, "block") ||
                cb_style_keyword_is(styles, node, prop, "flex") ||
                cb_style_keyword_is(styles, node, prop, "grid") ||
                cb_style_keyword_is(styles, node, prop, "list-item") ||
                cb_style_keyword_is(styles, node, prop, "flow-root") ||
                cb_style_keyword_is(styles, node, prop, "table")) {
                return 1;
            }
            if (cb_style_keyword_is(styles, node, prop, "inline") ||
                cb_style_keyword_is(styles, node, prop, "inline-block") ||
                cb_style_keyword_is(styles, node, prop, "inline-flex") ||
                cb_style_keyword_is(styles, node, prop, "inline-grid") ||
                cb_style_keyword_is(styles, node, prop, "contents")) {
                return 0;
            }
        }
    }
    return cbx_breaks_any(tag);
}

static void text_break_pending(CbxPlain *p, CbxTag tag) {
    size_t count = (tag == CBX_TAG_P) ? 2 : 1;
    if (p->out.len > 0 && count > p->lines) p->lines = count;
}

static void text_walk(const CbDom *dom, const CbStyleTable *styles, uint32_t node, int prune, int alt,
                      CbxPlain *p, int depth) {
    uint32_t child;
    if (depth > 400) return;
    child = cb_dom_first_child(dom, node);
    while (child != CB_NODE_NONE) {
        const CbNode *n = cb_dom_node_const(dom, child);
        if (!n) break;
        if (n->type == CB_NT_TEXT || n->type == CB_NT_CDATA) {
            const char *t = cb_dom_text(dom, child);
            if (t) plain_run(p, t, strlen(t), 0);
        } else if (n->type == CB_NT_ELEMENT) {
            CbxTag tag = cbx_tag_of(dom, child);
            if (tag == CBX_TAG_SKIP || tag == CBX_TAG_SCRIPT || tag == CBX_TAG_RP) {
                /* skipped */
            } else if (prune && cbx_noise(dom, child) && tag != CBX_TAG_P && tag != CBX_TAG_CELL) {
                /* boilerplate pruned */
            } else {
                int vis = cbx_node_shows(dom, styles, child, tag);
                if (vis == CBX_VIS_NO) {
                    /* hidden */
                } else if (vis == CBX_VIS_MARK) {
                    if (cbx_has_visible_text(dom, child)) p->gap = 1;
                } else {
                    int muted = (vis == CBX_VIS_INVISIBLE);
                    if (node_flow_block(dom, styles, child, tag)) text_break_pending(p, tag);
                    if (tag == CBX_TAG_BR && !muted) {
                        p->gap = 0;
                        plain_flush(p);
                        cb_buf_putc(&p->out, '\n');
                    }
                    if (alt && tag == CBX_TAG_IMG && !muted) {
                        const char *a = cbx_attr(dom, child, "alt");
                        plain_run(p, a, strlen(a), 0);
                    }
                    if (!muted) text_walk(dom, styles, child, prune, alt, p, depth + 1);
                    if (tag == CBX_TAG_CELL) {
                        p->tab = 1;
                    } else if (node_flow_block(dom, styles, child, tag)) {
                        text_break_pending(p, tag);
                    }
                }
            }
        }
        child = cb_dom_next_sibling(dom, child);
    }
}

int cbx_visible_text(const CbDom *dom, const CbStyleTable *styles, uint32_t top, int prune, int alt,
                     CbBuf *out) {
    CbxPlain p;
    if (!dom || !out) return -1;
    cb_buf_clear(out);
    if (top == CB_NODE_NONE || top >= dom->node_count) return 0;
    memset(&p, 0, sizeof(p));
    cb_buf_init(&p.out);
    {
        const CbNode *n = cb_dom_node_const(dom, top);
        if (n && n->type == CB_NT_TEXT) {
            plain_run(&p, cb_dom_text(dom, top), strlen(cb_dom_text(dom, top)), 0);
        } else {
            text_walk(dom, styles, top, prune, alt, &p, 0);
        }
    }
    if (p.out.data) cb_buf_append(out, p.out.data, p.out.len);
    cb_buf_drop(&p.out);
    return 0;
}

/* ------------------------------------------------------------------ */
/* Readability main-content node                                       */
/* ------------------------------------------------------------------ */

typedef struct CbxScore {
    uint64_t len;
    uint64_t anchors;
    uint64_t nodes;
    uint64_t paras;
    uint64_t position;
} CbxScore;

static void score_add_text(CbxScore *s, const char *t) {
    size_t i, len = strlen(t);
    uint64_t trimmed = 0;
    for (i = 0; i < len; i++) {
        if (!cbx_is_ws((unsigned char)t[i])) trimmed = i + 1;
    }
    if (trimmed > 0) {
        /* count UTF-8 bytes of the trimmed span */
        s->len += trimmed;
    }
}

static const char *name_or_empty(const CbDom *dom, uint32_t node) {
    return cbx_tag_name(dom, node);
}

static void main_visit(const CbDom *dom, const CbStyleTable *styles, uint32_t node, uint64_t *pos,
                       uint32_t *best, double *high, uint64_t *coverage, CbxScore *out, int root,
                       int depth) {
    uint32_t child;
    memset(out, 0, sizeof(*out));
    out->nodes = 1;
    out->position = *pos;
    if (depth > 300) return;
    child = cb_dom_first_child(dom, node);
    while (child != CB_NODE_NONE) {
        const CbNode *n = cb_dom_node_const(dom, child);
        if (!n) break;
        if (n->type == CB_NT_TEXT || n->type == CB_NT_CDATA) {
            const char *t = cb_dom_text(dom, child);
            if (t) score_add_text(out, t);
        } else if (n->type == CB_NT_ELEMENT) {
            CbxTag tag = cbx_tag_of(dom, child);
            if (tag != CBX_TAG_SKIP && tag != CBX_TAG_SCRIPT && tag != CBX_TAG_RP) {
                if (!cbx_noise(dom, child)) {
                    int vis = cbx_node_shows(dom, styles, child, tag);
                    if (vis != CBX_VIS_NO) {
                        CbxScore s;
                        uint32_t cpos = (uint32_t)(*pos);
                        (*pos)++;
                        main_visit(dom, styles, child, pos, best, high, coverage, &s, 0, depth + 1);
                        s.position = cpos;
                        if (tag == CBX_TAG_A) s.anchors = s.len;
                        if (tag == CBX_TAG_P && s.len >= 40) s.paras += 1;
                        if (tag == CBX_TAG_BLOCK || tag == CBX_TAG_P) {
                            const char *nm = name_or_empty(dom, child);
                            if (!(strcmp(nm, "html") == 0 || strcmp(nm, "body") == 0)) {
                                uint64_t prose = s.len > s.anchors ? s.len - s.anchors : 0;
                                if (prose > 0) {
                                    int semantic = strcmp(nm, "main") == 0 || strcmp(nm, "article") == 0 ||
                                                   strcmp(cbx_attr(dom, child, "role"), "main") == 0;
                                    uint64_t prose_lim = semantic ? prose * 3 : prose;
                                    if (!(s.anchors > prose_lim)) {
                                        int hint = 0, k;
                                        for (k = 0; k < 2; k++) {
                                            const char *v = cbx_attr(dom, child, k == 0 ? "class" : "id");
                                            char low[512];
                                            size_t j, vl = strlen(v);
                                            if (vl >= sizeof(low)) vl = sizeof(low) - 1;
                                            for (j = 0; j < vl; j++) {
                                                unsigned char c = (unsigned char)v[j];
                                                low[j] = (char)((c >= 'A' && c <= 'Z') ? c + 32 : c);
                                            }
                                            low[vl] = 0;
                                            if (strstr(low, "article") || strstr(low, "content") ||
                                                strstr(low, "post-body") || strstr(low, "story") ||
                                                strcmp(low, "main") == 0) {
                                                hint = 1;
                                            }
                                        }
                                        if (semantic || prose >= (uint64_t)(hint ? 60 : 200)) {
                                            double density = (double)prose / (double)(s.len + 8 * s.nodes);
                                            double score = ((double)prose + (double)s.paras * 50.0) * density;
                                            if (semantic) score *= 2.2;
                                            else if (hint) score *= 1.5;
                                            if (s.position > dom->node_count / 3) score *= 0.9;
                                            if (score > *high) {
                                                *high = score;
                                                *best = child;
                                                *coverage = prose;
                                            }
                                        }
                                    }
                                }
                            }
                        }
                        out->len += s.len;
                        out->nodes += s.nodes;
                        out->anchors += s.anchors;
                        out->paras += s.paras;
                    }
                }
            }
        }
        child = cb_dom_next_sibling(dom, child);
    }
    (void)root;
}

uint32_t cb_extract_main_node(const CbDom *dom, const CbStyleTable *styles) {
    uint64_t pos = 0, coverage = 0;
    uint32_t best;
    double high = 0.0;
    CbxScore total;
    uint64_t prose_total;
    if (!dom || dom->root == CB_NODE_NONE || dom->root >= dom->node_count) return CB_NODE_NONE;
    best = dom->root;
    memset(&total, 0, sizeof(total));
    main_visit(dom, styles, dom->root, &pos, &best, &high, &coverage, &total, 1, 0);
    prose_total = total.len > total.anchors ? total.len - total.anchors : 0;
    if (coverage < 120 && coverage * 4 < prose_total) return dom->root;
    return best;
}

/* ------------------------------------------------------------------ */
/* Public: text                                                        */
/* ------------------------------------------------------------------ */

static int node_excluded(const CbDom *dom, const CbStyleTable *styles, uint32_t root, CbxTag tag) {
    uint32_t p = cb_dom_parent(dom, root);
    if (tag == CBX_TAG_SKIP || tag == CBX_TAG_SCRIPT) return 1;
    if (cbx_node_shows(dom, styles, root, tag) == CBX_VIS_NO) return 1;
    while (p != CB_NODE_NONE) {
        const CbNode *pn = cb_dom_node_const(dom, p);
        if (pn && pn->type == CB_NT_ELEMENT) {
            CbxTag pt = cbx_tag_of(dom, p);
            int vis = cbx_node_shows(dom, styles, p, pt);
            if (pt == CBX_TAG_SKIP || pt == CBX_TAG_SCRIPT || vis == CBX_VIS_NO || vis == CBX_VIS_MARK) return 1;
        }
        p = cb_dom_parent(dom, p);
    }
    return 0;
}

int cb_extract_text(const CbDom *dom, const CbStyleTable *styles, const CbExtractOpts *opts,
                    CbBuf *out) {
    CbExtractOpts local;
    uint32_t root;
    if (!dom || !out) return -1;
    cb_extract_opts_init(&local);
    if (opts) local = *opts;
    cb_buf_clear(out);
    root = local.root;
    if (root == CB_NODE_NONE) root = dom->root;
    if (root == CB_NODE_NONE || root >= dom->node_count) return 0;
    if (root != dom->root) {
        CbxTag rt = cbx_tag_of(dom, root);
        if (node_excluded(dom, styles, root, rt)) return 0;
    }
    if (local.main_only) {
        uint32_t top = cb_extract_main_node(dom, styles);
        if (top != CB_NODE_NONE) root = top;
    }
    return cbx_visible_text(dom, styles, root, root != dom->root, 0, out);
}
