/* cb_extract_md.cp — Markdown conversion of a document subtree. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "../include/cb_extract.hp"
#include "cb_extract_int.h"

typedef struct CbxMd {
    CbBuf *out;
    const CbDom *dom;
    const CbStyleTable *styles;
    const CbExtractOpts *opts;
    const CbxBase *base;
    int pending; /* newlines wanted before the next content: 0, 1 or 2 */
    int space;   /* a collapsed space is due before the next content */
    int links;
    int images;
    int indent;
    int in_item;
} CbxMd;

static void md_walk_children(CbxMd *m, uint32_t node, int depth);

static void md_ready(CbxMd *m) {
    if (m->pending > 0) {
        if (m->out->len > 0) {
            size_t trailing = 0;
            size_t want = (size_t)m->pending;
            size_t newlen = m->out->len;
            while (newlen > 0 && m->out->data[newlen - 1] == ' ') newlen--;
            m->out->len = newlen;
            if (m->out->data) m->out->data[newlen] = 0;
            while (trailing < m->out->len && m->out->data[m->out->len - 1 - trailing] == '\n') trailing++;
            while (trailing < want) {
                cb_buf_putc(m->out, '\n');
                trailing++;
            }
        }
        m->pending = 0;
        m->space = 0;
    }
}

static void md_break(CbxMd *m, int n) {
    if (n > m->pending) m->pending = n;
    m->space = 0;
}

static void md_flush_space(CbxMd *m) {
    if (m->space) {
        if (m->out->len > 0) {
            char last = m->out->data[m->out->len - 1];
            if (last != ' ' && last != '\n') cb_buf_putc(m->out, ' ');
        }
        m->space = 0;
    }
}

static void md_mark(CbxMd *m, const char *s) {
    md_ready(m);
    md_flush_space(m);
    cb_buf_puts(m->out, s);
    m->space = 0;
}

static void md_emit_text(CbxMd *m, const char *s, size_t len) {
    size_t i = 0;
    if (!s) return;
    while (i < len) {
        if (cbx_is_ws((unsigned char)s[i])) {
            m->space = 1;
            i++;
            continue;
        }
        {
            size_t a = i;
            size_t j;
            md_ready(m);
            md_flush_space(m);
            while (i < len && !cbx_is_ws((unsigned char)s[i])) i++;
            for (j = a; j < i; j++) {
                if (s[j] == '<') cb_buf_putc(m->out, '\\');
                cb_buf_putc(m->out, s[j]);
            }
            m->space = 0;
        }
    }
}

static void md_escape_into(CbBuf *out, const char *s, size_t len) {
    size_t i;
    for (i = 0; i < len; i++) {
        if (s[i] == '<') cb_buf_putc(out, '\\');
        cb_buf_putc(out, s[i]);
    }
}

static void md_init(CbxMd *m, CbBuf *out, const CbDom *dom, const CbStyleTable *styles,
                    const CbExtractOpts *opts, const CbxBase *base) {
    memset(m, 0, sizeof(*m));
    m->out = out;
    m->dom = dom;
    m->styles = styles;
    m->opts = opts;
    m->base = base;
    m->links = opts ? opts->links : 1;
    m->images = opts ? opts->images : 1;
}

/* Render the children of `node` into a fresh buffer (used for inline markers,
 * link text, table cells and quotes). */
static void md_capture_children(CbxMd *m, uint32_t node, CbBuf *dst, int depth) {
    CbxMd sub;
    md_init(&sub, dst, m->dom, m->styles, m->opts, m->base);
    sub.indent = m->indent;
    sub.in_item = m->in_item;
    md_walk_children(&sub, node, depth + 1);
}

static void md_trim_buf(CbBuf *b, size_t *start, size_t *len) {
    size_t s = 0, e = b->len;
    const char *d = b->data ? b->data : "";
    while (s < e && cbx_is_ws((unsigned char)d[s])) s++;
    while (e > s && cbx_is_ws((unsigned char)d[e - 1])) e--;
    *start = s;
    *len = e - s;
}

static void md_wrapped(CbxMd *m, const char *open, CbBuf *inner, const char *close) {
    size_t start = 0, len = 0;
    if (!inner) return;
    md_trim_buf(inner, &start, &len);
    if (len == 0) return;
    md_ready(m);
    md_flush_space(m);
    cb_buf_puts(m->out, open);
    cb_buf_append(m->out, inner->data + start, len);
    cb_buf_puts(m->out, close);
    m->space = 0;
}

static void collect_raw_text(const CbDom *dom, uint32_t node, CbBuf *out, int depth) {
    uint32_t child;
    if (depth > 200) return;
    child = cb_dom_first_child(dom, node);
    while (child != CB_NODE_NONE) {
        const CbNode *n = cb_dom_node_const(dom, child);
        if (!n) break;
        if (n->type == CB_NT_TEXT || n->type == CB_NT_CDATA) {
            const char *t = cb_dom_text(dom, child);
            if (t) cb_buf_puts(out, t);
        } else if (n->type == CB_NT_ELEMENT) {
            const char *nm = cbx_tag_name(dom, child);
            if (strcmp(nm, "br") == 0) {
                cb_buf_putc(out, '\n');
            } else if (strcmp(nm, "script") != 0 && strcmp(nm, "style") != 0) {
                collect_raw_text(dom, child, out, depth + 1);
            }
        }
        child = cb_dom_next_sibling(dom, child);
    }
}

static void md_pre(CbxMd *m, uint32_t node, int depth) {
    CbBuf raw;
    char lang[64];
    size_t start = 0, len = 0, i;
    const char *cls;
    lang[0] = 0;
    cb_buf_init(&raw);
    collect_raw_text(m->dom, node, &raw, 0);
    cls = cbx_attr(m->dom, node, "class");
    if (!cls[0]) {
        uint32_t first = cb_dom_first_child(m->dom, node);
        while (first != CB_NODE_NONE) {
            const CbNode *fn = cb_dom_node_const(m->dom, first);
            if (fn && fn->type == CB_NT_ELEMENT) {
                cls = cbx_attr(m->dom, first, "class");
                break;
            }
            first = cb_dom_next_sibling(m->dom, first);
        }
    }
    if (cls && cls[0]) {
        const char *p = cls;
        while (*p && !lang[0]) {
            while (*p && cbx_is_ws((unsigned char)*p)) p++;
            if (strncmp(p, "language-", 9) == 0 || (strncmp(p, "lang-", 5) == 0)) {
                const char *q = p + (strncmp(p, "language-", 9) == 0 ? 9 : 5);
                size_t k = 0;
                while (q[k] && !cbx_is_ws((unsigned char)q[k]) && k + 1 < sizeof(lang)) {
                    lang[k] = q[k];
                    k++;
                }
                lang[k] = 0;
            }
            while (*p && !cbx_is_ws((unsigned char)*p)) p++;
        }
    }
    md_break(m, 2);
    md_ready(m);
    cb_buf_puts(m->out, "```");
    cb_buf_puts(m->out, lang);
    cb_buf_putc(m->out, '\n');
    md_trim_buf(&raw, &start, &len);
    if (len > 0) {
        cb_buf_append(m->out, raw.data + start, len);
        if (m->out->data[m->out->len - 1] != '\n') cb_buf_putc(m->out, '\n');
    }
    cb_buf_puts(m->out, "```");
    m->space = 0;
    m->pending = 0;
    md_break(m, 2);
    (void)i;
    cb_buf_drop(&raw);
    (void)depth;
}

static void md_inline_code(CbxMd *m, uint32_t node) {
    CbBuf raw, collapsed;
    size_t start = 0, len = 0;
    int backticks = 0;
    size_t i;
    cb_buf_init(&raw);
    cb_buf_init(&collapsed);
    collect_raw_text(m->dom, node, &raw, 0);
    cbx_collapse(raw.data ? raw.data : "", raw.len, &collapsed);
    md_trim_buf(&collapsed, &start, &len);
    if (len == 0) {
        cb_buf_drop(&raw);
        cb_buf_drop(&collapsed);
        return;
    }
    for (i = 0; i < len; i++) {
        if (collapsed.data[start + i] == '`') backticks++;
    }
    md_ready(m);
    md_flush_space(m);
    cb_buf_putc(m->out, '`');
    if (backticks) cb_buf_putc(m->out, '`');
    cb_buf_append(m->out, collapsed.data + start, len);
    if (backticks) cb_buf_putc(m->out, '`');
    cb_buf_putc(m->out, '`');
    m->space = 0;
    cb_buf_drop(&raw);
    cb_buf_drop(&collapsed);
}

static void md_link(CbxMd *m, uint32_t node, int depth) {
    const char *href = cbx_attr(m->dom, node, "href");
    CbBuf url, inner;
    size_t start = 0, len = 0;
    int kind;
    cb_buf_init(&url);
    cb_buf_init(&inner);
    if (m->links && href && href[0]) {
        kind = cbx_resolve_url(m->base, href, &url);
        if (kind == CBX_HREF_WEB || kind == CBX_HREF_OTHER || kind == CBX_HREF_FRAGMENT) {
            md_capture_children(m, node, &inner, depth);
            md_trim_buf(&inner, &start, &len);
            if (len > 0 && url.data) {
                md_ready(m);
                md_flush_space(m);
                cb_buf_putc(m->out, '[');
                cb_buf_append(m->out, inner.data + start, len);
                cb_buf_puts(m->out, "](");
                cb_buf_puts(m->out, url.data);
                cb_buf_putc(m->out, ')');
                m->space = 0;
                cb_buf_drop(&url);
                cb_buf_drop(&inner);
                return;
            }
        }
    }
    md_capture_children(m, node, &inner, depth);
    md_trim_buf(&inner, &start, &len);
    if (len > 0) {
        md_ready(m);
        md_flush_space(m);
        cb_buf_append(m->out, inner.data + start, len);
        m->space = 0;
    }
    cb_buf_drop(&url);
    cb_buf_drop(&inner);
}

static void md_image(CbxMd *m, uint32_t node) {
    const char *src;
    CbBuf url, alt;
    int kind;
    size_t start = 0, len = 0;
    if (!m->images) return;
    src = cbx_attr(m->dom, node, "src");
    if (!src[0]) return;
    cb_buf_init(&url);
    cb_buf_init(&alt);
    kind = cbx_resolve_url(m->base, src, &url);
    if (kind == CBX_HREF_INERT || kind == CBX_HREF_EMPTY || !url.data) {
        cb_buf_drop(&url);
        cb_buf_drop(&alt);
        return;
    }
    cbx_collapse(cbx_attr(m->dom, node, "alt"), strlen(cbx_attr(m->dom, node, "alt")), &alt);
    md_trim_buf(&alt, &start, &len);
    md_ready(m);
    md_flush_space(m);
    cb_buf_puts(m->out, "![");
    if (len > 0) cb_buf_append(m->out, alt.data + start, len);
    cb_buf_puts(m->out, "](");
    cb_buf_puts(m->out, url.data);
    cb_buf_putc(m->out, ')');
    m->space = 0;
    cb_buf_drop(&url);
    cb_buf_drop(&alt);
}

/* ------------------------------------------------------------------ */
/* Lists                                                               */
/* ------------------------------------------------------------------ */

typedef struct CbxMdList {
    int ordered;
    long start;
    long reversed;
} CbxMdList;

static void md_list(CbxMd *m, uint32_t node, int ordered, int depth);

static void md_li_children(CbxMd *m, uint32_t li, int depth) {
    uint32_t child = cb_dom_first_child(m->dom, li);
    int saved_item = m->in_item;
    m->in_item = 1;
    while (child != CB_NODE_NONE && depth < 400) {
        const CbNode *n = cb_dom_node_const(m->dom, child);
        if (!n) break;
        if (n->type == CB_NT_TEXT || n->type == CB_NT_CDATA) {
            const char *t = cb_dom_text(m->dom, child);
            if (t) md_emit_text(m, t, strlen(t));
        } else if (n->type == CB_NT_ELEMENT) {
            CbxTag tag = cbx_tag_of(m->dom, child);
            if (tag == CBX_TAG_UL || tag == CBX_TAG_OL) {
                int saved_indent = m->indent;
                m->indent = saved_indent + 2;
                md_break(m, 1);
                md_list(m, child, tag == CBX_TAG_OL, depth + 1);
                m->indent = saved_indent;
            } else {
                /* inline-ish content and occasional blocks inside an item */
                extern void cbx_md_node(CbxMd *m, uint32_t node, int depth);
                cbx_md_node(m, child, depth + 1);
            }
        }
        child = cb_dom_next_sibling(m->dom, child);
    }
    m->in_item = saved_item;
}

static void md_list(CbxMd *m, uint32_t node, int ordered, int depth) {
    uint32_t child;
    long num = 1;
    int indent = m->indent;
    if (depth > 400) return;
    if (indent == 0) md_break(m, 2);
    else md_break(m, 1);
    if (ordered) {
        const char *st = cbx_attr(m->dom, node, "start");
        if (st[0]) {
            long v = 0;
            int any = 0;
            for (; *st; st++) {
                if (*st >= '0' && *st <= '9') {
                    v = v * 10 + (*st - '0');
                    any = 1;
                } else if (any) {
                    break;
                }
            }
            if (any && v > -999999999L && v < 999999999L) num = v;
        }
    }
    child = cb_dom_first_child(m->dom, node);
    while (child != CB_NODE_NONE) {
        const CbNode *n = cb_dom_node_const(m->dom, child);
        if (!n) break;
        if (n->type == CB_NT_ELEMENT && cbx_tag_of(m->dom, child) == CBX_TAG_LI) {
            const char *val = cbx_attr(m->dom, child, "value");
            if (ordered && val[0]) {
                long v = 0;
                int any = 0;
                for (; *val; val++) {
                    if (*val >= '0' && *val <= '9') {
                        v = v * 10 + (*val - '0');
                        any = 1;
                    } else if (any) {
                        break;
                    }
                }
                if (any) num = v;
            }
            md_ready(m);
            md_flush_space(m);
            if (m->out->len > 0 && m->out->data[m->out->len - 1] != '\n') cb_buf_putc(m->out, '\n');
            for (int sp = 0; sp < indent; sp++) cb_buf_putc(m->out, ' ');
            if (ordered) {
                char numbuf[32];
                snprintf(numbuf, sizeof(numbuf), "%ld. ", num);
                cb_buf_puts(m->out, numbuf);
                num++;
            } else {
                cb_buf_puts(m->out, "- ");
            }
            m->space = 0;
            md_li_children(m, child, depth + 1);
            md_break(m, 1);
        }
        child = cb_dom_next_sibling(m->dom, child);
    }
    if (indent == 0) md_break(m, 2);
    else md_break(m, 1);
}

/* ------------------------------------------------------------------ */
/* Tables                                                              */
/* ------------------------------------------------------------------ */

typedef struct CbxMdTableCell {
    CbxCell cell;
    char *text;
} CbxMdTableCell;

static void md_table(CbxMd *m, uint32_t node, int depth) {
    CPLUS_NULLABLE CbxMdTableCell *cells = NULL;
    size_t cell_count = 0;
    uint32_t rows = 0;
    CPLUS_NULLABLE char *row_head = NULL;
    size_t cell_cap;
    size_t row_head_cap;
    CbxGrid grid;
    uint32_t cur;
    size_t i, j;
    int nested = 0;
    uint32_t visited = 0, limit = m->dom->node_count + 16;
    int heads = 0;

    memset(&grid, 0, sizeof(grid));
    if (depth > 400) return;
    cell_cap = (size_t)m->dom->node_count + 2;
    row_head_cap = cell_cap;
    cells = (CbxMdTableCell *)calloc(cell_cap, sizeof(CbxMdTableCell));
    row_head = (char *)calloc(row_head_cap, 1);
    if (!cells || !row_head) goto done;
    cur = cb_dom_first_child(m->dom, node);
    while (cur != CB_NODE_NONE && visited < limit) {
        const CbNode *n = cb_dom_node_const(m->dom, cur);
        if (!n) break;
        visited++;
        if (n->type == CB_NT_ELEMENT) {
            const char *nm = cbx_tag_name(m->dom, cur);
            if (strcmp(nm, "table") == 0 && cur != node) {
                nested++;
            } else if (nested == 0 && strcmp(nm, "tr") == 0) {
                if (rows >= row_head_cap) break;
                {
                    /* row is a header when in thead or every cell is th */
                    int in_head = 0, all_th = 1, th_seen = 0;
                    uint32_t p = cb_dom_parent(m->dom, cur);
                    while (p != CB_NODE_NONE) {
                        const CbNode *pn = cb_dom_node_const(m->dom, p);
                        if (!pn) break;
                        if (pn->type == CB_NT_ELEMENT && cbx_tag_of(m->dom, p) == CBX_TAG_ROWGROUP &&
                            strcmp(cbx_tag_name(m->dom, p), "thead") == 0) {
                            in_head = 1;
                            break;
                        }
                        if (pn->type == CB_NT_ELEMENT && strcmp(cbx_tag_name(m->dom, p), "table") == 0) break;
                        p = pn->parent;
                    }
                    {
                        uint32_t c = cb_dom_next_sibling(m->dom, cur);
                        (void)c;
                    }
                    if (row_head) row_head[rows] = (char)(in_head ? 4 : 0);
                    (void)all_th;
                    (void)th_seen;
                }
                rows++;
            } else if (nested == 0 && rows > 0 && (strcmp(nm, "td") == 0 || strcmp(nm, "th") == 0)) {
                CbxMdTableCell t;
                CbBuf content;
                size_t st = 0, ln = 0;
                uint32_t cols = cbx_num_attr(m->dom, cur, "colspan", 1);
                uint32_t rspan = cbx_num_attr(m->dom, cur, "rowspan", 1);
                if (cols == 0 || cols > 1000) cols = 1;
                if (rspan == 0 || rspan > 65534) rspan = 65534;
                t.cell.from = 0;
                t.cell.to = 0;
                t.cell.row = rows - 1;
                t.cell.cols = cols;
                t.cell.rows = rspan;
                t.cell.head = strcmp(nm, "th") == 0;
                t.cell.align = 0;
                if (row_head && rows >= 1 && rows <= row_head_cap) {
                    char *rh = &row_head[rows - 1];
                    if (t.cell.head) {
                        if (*rh == 0) *rh = 1;
                    } else {
                        *rh = 5;
                    }
                }
                cb_buf_init(&content);
                md_capture_children(m, cur, &content, depth);
                md_trim_buf(&content, &st, &ln);
                t.text = (char *)malloc(ln + 1);
                if (t.text) {
                    char *tp = t.text;
                    if (ln > 0) memcpy(tp, content.data + st, ln);
                    tp[ln] = 0;
                }
                cb_buf_drop(&content);
                if (cell_count >= cell_cap) {
                    if (t.text) free(t.text);
                    break;
                }
                if (cells) cells[cell_count++] = t;
            }
        }
        if (n->first_child != CB_NODE_NONE && depth < 400) {
            cur = n->first_child;
            continue;
        }
        while (cur != node) {
            const CbNode *c = cb_dom_node_const(m->dom, cur);
            if (c && strcmp(cbx_tag_name(m->dom, cur), "table") == 0 && cur != node) nested--;
            if (c && c->next != CB_NODE_NONE) {
                cur = c->next;
                break;
            }
            cur = c ? c->parent : CB_NODE_NONE;
        }
        if (cur == node) break;
    }
    /* header rows: in thead (2), all th (1); mixed (3) means not all th */
    if (rows > 0 && row_head) {
        uint32_t r;
        for (r = 0; r < rows; r++) {
            if (row_head && row_head[r] == 5) row_head[r] = 3;
            if (row_head && row_head[r] == 3) row_head[r] = 0;
        }
    }
    if (cell_count == 0 || rows == 0) goto done;
    {
        CbxCell *plain = (CbxCell *)malloc(cell_count * sizeof(CbxCell));
        int lay_rc;
        if (!plain) goto done;
        for (i = 0; i < cell_count; i++) {
            if (cells) plain[i] = cells[i].cell;
        }
        lay_rc = cbx_grid_lay_out(plain, cell_count, rows, &grid);
        free(plain);
        if (lay_rc != 0) goto done;
    }
    while (heads < (int)grid.row_count && heads < 3 && row_head && row_head[heads] > 0 && row_head[heads] != 3) heads++;
    if (heads == (int)grid.row_count) heads = 1;
    if (heads == 0 && grid.row_count > 1) heads = 1;

    if (!cells) goto done;
    md_break(m, 2);
    md_ready(m);
    /* header rows merged into one markdown header row */
    cb_buf_putc(m->out, '|');
    for (j = 0; j < grid.width; j++) {
        CbBuf merged;
        int any = 0;
        int h;
        cb_buf_init(&merged);
        for (h = 0; h < heads; h++) {
            uint32_t e = cbx_grid_entry(&grid, (uint32_t)h, j);
            uint32_t idx;
            const char *v;
            if (e == CBX_NO_CELL || (e & CBX_BY_COL) || (e & CBX_BY_ROW)) continue;
            idx = e & CBX_CELL_BITS;
            if (idx >= cell_count) continue;
            v = (cells && cells[idx].text) ? (cells[idx].text ? cells[idx].text : "") : "";
            if (!v[0]) continue;
            if (any) cb_buf_putc(&merged, ' ');
            cb_buf_puts(&merged, v);
            any = 1;
        }
        cb_buf_putc(m->out, ' ');
        if (merged.len > 0) {
            cb_buf_append(m->out, merged.data, merged.len);
            cb_buf_puts(m->out, " |");
        } else {
            cb_buf_putc(m->out, '|');
        }
        cb_buf_drop(&merged);
    }
    cb_buf_putc(m->out, '\n');
    cb_buf_putc(m->out, '|');
    for (j = 0; j < grid.width; j++) cb_buf_puts(m->out, " --- |");
    for (i = (size_t)heads; i < grid.row_count; i++) {
        cb_buf_putc(m->out, '\n');
        cb_buf_putc(m->out, '|');
        for (j = 0; j < grid.width; j++) {
            uint32_t e = cbx_grid_entry(&grid, (uint32_t)i, j);
            const char *v = "";
            if (e != CBX_NO_CELL && !(e & CBX_BY_COL) && !(e & CBX_BY_ROW)) {
                uint32_t idx = e & CBX_CELL_BITS;
                if (cells && idx < cell_count && cells[idx].text) v = cells[idx].text;
            }
            cb_buf_putc(m->out, ' ');
            if (v[0]) {
                cb_buf_puts(m->out, v);
                cb_buf_puts(m->out, " |");
            } else {
                cb_buf_putc(m->out, '|');
            }
        }
    }
    m->space = 0;
    m->pending = 0;
    md_break(m, 2);
done:
    cbx_grid_drop(&grid);
    if (cells) {
        for (i = 0; i < cell_count; i++) free(cells[i].text);
        free(cells);
    }
    if (row_head) free(row_head);
}

/* ------------------------------------------------------------------ */
/* Node dispatch                                                       */
/* ------------------------------------------------------------------ */

void cbx_md_node(CbxMd *m, uint32_t node, int depth) {
    const CbNode *n;
    CbxTag tag;
    if (depth > 400) return;
    n = cb_dom_node_const(m->dom, node);
    if (!n) return;
    if (n->type == CB_NT_TEXT || n->type == CB_NT_CDATA) {
        const char *t = cb_dom_text(m->dom, node);
        if (t) md_emit_text(m, t, strlen(t));
        return;
    }
    if (n->type != CB_NT_ELEMENT) {
        md_walk_children(m, node, depth);
        return;
    }
    tag = cbx_tag_of(m->dom, node);
    if (tag == CBX_TAG_SKIP || tag == CBX_TAG_SCRIPT || tag == CBX_TAG_RP) return;
    {
        int vis = cbx_node_shows(m->dom, m->styles, node, tag);
        if (vis == CBX_VIS_NO) return;
        if (vis == CBX_VIS_MARK) {
            if (cbx_has_visible_text(m->dom, node)) m->space = 1;
            return;
        }
        if (vis == CBX_VIS_INVISIBLE) return;
    }
    switch (tag) {
        case CBX_TAG_HEADING: {
            const char *nm = cbx_tag_name(m->dom, node);
            int level = nm[1] - '0';
            CbBuf inner;
            size_t st = 0, ln = 0;
            if (level < 1) level = 1;
            if (level > 6) level = 6;
            md_break(m, 2);
            md_ready(m);
            for (int k = 0; k < level; k++) cb_buf_putc(m->out, '#');
            cb_buf_putc(m->out, ' ');
            m->space = 0;
            cb_buf_init(&inner);
            md_capture_children(m, node, &inner, depth);
            md_trim_buf(&inner, &st, &ln);
            if (ln > 0) cb_buf_append(m->out, inner.data + st, ln);
            cb_buf_drop(&inner);
            m->space = 0;
            md_break(m, 2);
            return;
        }
        case CBX_TAG_P:
        case CBX_TAG_BLOCK:
        case CBX_TAG_FIGCAPTION:
        case CBX_TAG_SUMMARY:
        case CBX_TAG_DIALOG: {
            if (tag == CBX_TAG_DIALOG && !m->styles && !cb_dom_has_attr(m->dom, node, "open")) return;
            if (m->in_item) {
                md_break(m, 1);
                md_walk_children(m, node, depth);
                md_break(m, 1);
            } else {
                md_break(m, 2);
                md_walk_children(m, node, depth);
                md_break(m, 2);
            }
            return;
        }
        case CBX_TAG_PRE:
            md_pre(m, node, depth);
            return;
        case CBX_TAG_HR:
            md_break(m, 2);
            md_ready(m);
            cb_buf_puts(m->out, "---");
            m->space = 0;
            md_break(m, 2);
            return;
        case CBX_TAG_BR:
            md_ready(m);
            {
                size_t nl = m->out->len;
                while (nl > 0 && m->out->data[nl - 1] == ' ') nl--;
                m->out->len = nl;
                if (m->out->data) m->out->data[nl] = 0;
            }
            cb_buf_puts(m->out, "  \n");
            m->space = 0;
            m->pending = 0;
            return;
        case CBX_TAG_UL:
            md_list(m, node, 0, depth);
            return;
        case CBX_TAG_OL:
            md_list(m, node, 1, depth);
            return;
        case CBX_TAG_LI:
            /* a stray li outside a list */
            md_break(m, 1);
            md_ready(m);
            cb_buf_puts(m->out, "- ");
            md_walk_children(m, node, depth);
            md_break(m, 1);
            return;
        case CBX_TAG_QUOTE: {
            CbBuf inner;
            size_t i, line_start = 1;
            md_break(m, 2);
            cb_buf_init(&inner);
            md_capture_children(m, node, &inner, depth);
            md_ready(m);
            (void)i;
            for (i = 0; i < inner.len; i++) {
                if (line_start) {
                    cb_buf_puts(m->out, "> ");
                    line_start = 0;
                }
                cb_buf_putc(m->out, inner.data[i]);
                if (inner.data[i] == '\n') line_start = 1;
            }
            cb_buf_drop(&inner);
            m->space = 0;
            md_break(m, 2);
            return;
        }
        case CBX_TAG_A:
            md_link(m, node, depth);
            return;
        case CBX_TAG_IMG:
            md_image(m, node);
            return;
        case CBX_TAG_STRONG: {
            CbBuf inner;
            cb_buf_init(&inner);
            md_capture_children(m, node, &inner, depth);
            md_wrapped(m, "**", &inner, "**");
            cb_buf_drop(&inner);
            return;
        }
        case CBX_TAG_EM: {
            CbBuf inner;
            cb_buf_init(&inner);
            md_capture_children(m, node, &inner, depth);
            md_wrapped(m, "*", &inner, "*");
            cb_buf_drop(&inner);
            return;
        }
        case CBX_TAG_DEL: {
            CbBuf inner;
            cb_buf_init(&inner);
            md_capture_children(m, node, &inner, depth);
            md_wrapped(m, "~~", &inner, "~~");
            cb_buf_drop(&inner);
            return;
        }
        case CBX_TAG_CODE:
            md_inline_code(m, node);
            return;
        case CBX_TAG_Q: {
            CbBuf inner;
            cb_buf_init(&inner);
            md_capture_children(m, node, &inner, depth);
            md_wrapped(m, "\xe2\x80\x9c", &inner, "\xe2\x80\x9d");
            cb_buf_drop(&inner);
            return;
        }
        case CBX_TAG_RT: {
            CbBuf inner;
            cb_buf_init(&inner);
            md_capture_children(m, node, &inner, depth);
            md_wrapped(m, "(", &inner, ")");
            cb_buf_drop(&inner);
            return;
        }
        case CBX_TAG_TABLE:
            md_table(m, node, depth);
            return;
        case CBX_TAG_DL:
            md_break(m, 2);
            md_walk_children(m, node, depth);
            md_break(m, 2);
            return;
        case CBX_TAG_DT: {
            CbBuf inner;
            md_break(m, 2);
            cb_buf_init(&inner);
            md_capture_children(m, node, &inner, depth);
            md_wrapped(m, "**", &inner, "**");
            cb_buf_drop(&inner);
            md_break(m, 2);
            return;
        }
        case CBX_TAG_DD:
            md_break(m, 1);
            cb_buf_puts(m->out, ": ");
            md_walk_children(m, node, depth);
            md_break(m, 1);
            return;
        case CBX_TAG_MEDIA:
        case CBX_TAG_INPUT:
        case CBX_TAG_SVG:
            return;
        case CBX_TAG_MATH:
        case CBX_TAG_MJX:
            md_walk_children(m, node, depth);
            return;
        default:
            md_walk_children(m, node, depth);
            return;
    }
}

static void md_walk_children(CbxMd *m, uint32_t node, int depth) {
    uint32_t child;
    if (depth > 400) return;
    child = cb_dom_first_child(m->dom, node);
    while (child != CB_NODE_NONE) {
        const CbNode *n = cb_dom_node_const(m->dom, child);
        if (!n) break;
        if (n->type == CB_NT_TEXT || n->type == CB_NT_CDATA) {
            const char *t = cb_dom_text(m->dom, child);
            if (t) md_emit_text(m, t, strlen(t));
        } else if (n->type == CB_NT_ELEMENT) {
            cbx_md_node(m, child, depth + 1);
        }
        child = cb_dom_next_sibling(m->dom, child);
    }
}

static int node_excluded_md(const CbDom *dom, const CbStyleTable *styles, uint32_t root, CbxTag tag) {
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

int cbx_markdown_at(const CbDom *dom, const CbStyleTable *styles, const CbExtractOpts *opts,
                    uint32_t root, CbBuf *out) {
    CbxMd m;
    CbxBase base;
    CbExtractOpts local;
    if (!dom || !out) return -1;
    cb_extract_opts_init(&local);
    if (opts) local = *opts;
    if (root == CB_NODE_NONE) root = dom->root;
    if (root == CB_NODE_NONE || root >= dom->node_count) return 0;
    cbx_base_init(&base);
    cbx_base_of(dom, local.base_url, &base);
    md_init(&m, out, dom, styles, &local, &base);
    cbx_md_node(&m, root, 0);
    cbx_base_drop(&base);
    return 0;
}

int cb_extract_markdown(const CbDom *dom, const CbStyleTable *styles, const CbExtractOpts *opts,
                        CbBuf *out) {
    CbExtractOpts local;
    uint32_t root, top;
    CbxTag rt;
    int rc;
    if (!dom || !out) return -1;
    cb_extract_opts_init(&local);
    if (opts) local = *opts;
    cb_buf_clear(out);
    root = local.root;
    if (root == CB_NODE_NONE) root = dom->root;
    if (root == CB_NODE_NONE || root >= dom->node_count) return 0;
    if (root != dom->root) {
        rt = cbx_tag_of(dom, root);
        if (node_excluded_md(dom, styles, root, rt)) return 0;
    }
    top = root;
    if (local.main_only) {
        uint32_t main = cb_extract_main_node(dom, styles);
        if (main != CB_NODE_NONE) top = main;
    }
    {
        CbxMd m;
        CbxBase base;
        cbx_base_init(&base);
        cbx_base_of(dom, local.base_url, &base);
        md_init(&m, out, dom, styles, &local, &base);
        if (top != dom->root) {
            /* top may be an element; render it and its children */
            cbx_md_node(&m, top, 0);
        } else {
            cbx_md_node(&m, top, 0);
        }
        m.pending = 0;
        cbx_base_drop(&base);
    }
    if (out->len > 0) cb_buf_putc(out, '\n');
    rc = 0;
    return rc;
}
