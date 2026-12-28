/* cb_html_tree.cp — HTML5-style tree construction.
 *
 * Builds the document tree with the standard implicit html/head/body
 * elements, insertion modes (head, body, table, table body, row, cell,
 * caption, colgroup, select, after body) and the common auto-closing rules
 * (p, li, dd/dt, option/optgroup, td/th/tr, headings). It also implements
 * fragment parsing (innerHTML contexts).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stddef.h>
#include "../include/cb_base.hp"
#include "../include/cb_dom.hp"
#include "../include/cb_html.hp"
#include "cb_html_internal.hp"

enum TbMode {
    M_INITIAL = 0,
    M_BEFORE_HTML,
    M_BEFORE_HEAD,
    M_IN_HEAD,
    M_AFTER_HEAD,
    M_IN_BODY,
    M_IN_TABLE,
    M_IN_TABLE_BODY,
    M_IN_ROW,
    M_IN_CELL,
    M_IN_CAPTION,
    M_IN_COLGROUP,
    M_IN_SELECT,
    M_IN_FRAMESET,
    M_AFTER_BODY,
    M_AFTER_AFTER_BODY
};

typedef struct Tb {
    CbDom *dom;
    CbTokenizer tk;
    CbToken tok;
    uint32_t *open;
    uint32_t open_len;
    uint32_t open_cap;
    uint32_t *af;
    uint32_t af_len;
    uint32_t af_cap;
    int mode;
    int fragment;
    uint32_t fragment_target;
    uint32_t root;
    uint32_t html;
    uint32_t head;
    uint32_t body;
    uint32_t form;
    int scripting;
    int drop_doctype;
    uint32_t max_depth;
    int foster;
    int skip_lf;
    int failed;
} Tb;

static void tb_generate_implied_and_pop(Tb *tb, const char *tag);

/* ------------------------------------------------------------------ */
/* Stack helpers                                                       */
/* ------------------------------------------------------------------ */

static const char *tb_tag(Tb *tb, uint32_t node) {
    return cb_dom_tag(tb->dom, node);
}

static int tb_is_tag(Tb *tb, uint32_t node, const char *tag) {
    return strcmp(tb_tag(tb, node), tag) == 0;
}

static uint32_t tb_current(Tb *tb) {
    if (tb->open_len == 0) return CB_NODE_NONE;
    return tb->open[tb->open_len - 1];
}

static int tb_push_open(Tb *tb, uint32_t node) {
    if (tb->open_len >= tb->max_depth) return 0;
    if (tb->open_len >= tb->open_cap) {
        uint32_t ncap = tb->open_cap ? tb->open_cap * 2 : 32;
        uint32_t *grown = (uint32_t *)realloc(tb->open, (size_t)ncap * sizeof(uint32_t));
        if (!grown) {
            tb->failed = 1;
            return 0;
        }
        tb->open = grown;
        tb->open_cap = ncap;
    }
    tb->open[tb->open_len++] = node;
    return 1;
}

static void tb_pop_open(Tb *tb) {
    if (tb->open_len > 0) tb->open_len--;
}

static void tb_pop_to(Tb *tb, uint32_t index) {
    /* Keeps stack entries [0..index-1], removing `index` and everything above. */
    if (index < tb->open_len) tb->open_len = index;
}

static int tb_find_in_scope(Tb *tb, const char *tag, int boundary_mode) {
    /* boundary_mode: 0 default scope, 1 button scope, 2 list item scope */
    int i;
    for (i = (int)tb->open_len - 1; i >= 0; i--) {
        const char *t = tb_tag(tb, tb->open[i]);
        if (strcmp(t, tag) == 0) return i;
        if (strcmp(t, "html") == 0 || strcmp(t, "table") == 0 || strcmp(t, "td") == 0 ||
            strcmp(t, "th") == 0 || strcmp(t, "caption") == 0 || strcmp(t, "template") == 0 ||
            strcmp(t, "svg") == 0 || strcmp(t, "math") == 0) {
            return -1;
        }
        if (boundary_mode == 1 && strcmp(t, "button") == 0) return -1;
        if (boundary_mode == 2 && (strcmp(t, "ol") == 0 || strcmp(t, "ul") == 0)) return -1;
    }
    return -1;
}

static int tb_find_table_scope(Tb *tb, const char *tag) {
    int i;
    for (i = (int)tb->open_len - 1; i >= 0; i--) {
        const char *t = tb_tag(tb, tb->open[i]);
        if (strcmp(t, tag) == 0) return i;
        if (strcmp(t, "html") == 0 || strcmp(t, "table") == 0 || strcmp(t, "template") == 0) {
            return -1;
        }
    }
    return -1;
}

static int tb_has_open(Tb *tb, const char *tag) {
    int i;
    for (i = (int)tb->open_len - 1; i >= 0; i--) {
        if (strcmp(tb_tag(tb, tb->open[i]), tag) == 0) return 1;
    }
    return 0;
}

static int tb_is_special(const char *t) {
    static const char *special[] = {
        "address", "applet", "area", "article", "aside", "base", "basefont", "bgsound",
        "blockquote", "body", "br", "button", "caption", "center", "col", "colgroup", "dd",
        "details", "dir", "div", "dl", "dt", "embed", "fieldset", "figcaption", "figure",
        "footer", "form", "frame", "frameset", "h1", "h2", "h3", "h4", "h5", "h6", "head",
        "header", "hgroup", "hr", "html", "iframe", "img", "input", "keygen", "li", "link",
        "listing", "main", "marquee", "menu", "meta", "nav", "noembed", "noframes",
        "noscript", "object", "ol", "p", "param", "plaintext", "pre", "script", "section",
        "select", "source", "style", "summary", "table", "tbody", "td", "template",
        "textarea", "tfoot", "th", "thead", "title", "tr", "track", "ul", "wbr", "xmp", NULL};
    int i;
    for (i = 0; special[i] != NULL; i++) {
        if (strcmp(t, special[i]) == 0) return 1;
    }
    return 0;
}

static int tb_is_implied_end(const char *t) {
    return strcmp(t, "dd") == 0 || strcmp(t, "dt") == 0 || strcmp(t, "li") == 0 ||
           strcmp(t, "optgroup") == 0 || strcmp(t, "option") == 0 || strcmp(t, "p") == 0 ||
           strcmp(t, "rb") == 0 || strcmp(t, "rp") == 0 || strcmp(t, "rt") == 0 ||
           strcmp(t, "rtc") == 0;
}

static void tb_implied_end_tags(Tb *tb, CPLUS_NULLABLE const char *except) {
    while (tb->open_len > 0) {
        const char *t = tb_tag(tb, tb_current(tb));
        if (!tb_is_implied_end(t)) break;
        if (except && strcmp(t, except) == 0) break;
        tb_pop_open(tb);
    }
}

/* ------------------------------------------------------------------ */
/* Insertion primitives                                                */
/* ------------------------------------------------------------------ */

static uint32_t tb_foster_parent(Tb *tb) {
    int i;
    for (i = (int)tb->open_len - 1; i >= 0; i--) {
        if (strcmp(tb_tag(tb, tb->open[i]), "table") == 0) {
            uint32_t table = tb->open[i];
            uint32_t parent = cb_dom_parent(tb->dom, table);
            if (parent != CB_NODE_NONE) return parent;
            break;
        }
    }
    return tb_current(tb);
}

static uint32_t tb_append_node(Tb *tb, uint32_t node) {
    uint32_t parent;
    if (tb->foster) {
        int i;
        for (i = (int)tb->open_len - 1; i >= 0; i--) {
            if (strcmp(tb_tag(tb, tb->open[i]), "table") == 0) {
                uint32_t table = tb->open[i];
                uint32_t tp = cb_dom_parent(tb->dom, table);
                if (tp != CB_NODE_NONE) {
                    cb_dom_insert_before(tb->dom, tp, node, table);
                    return node;
                }
                break;
            }
        }
    }
    parent = tb_current(tb);
    if (parent == CB_NODE_NONE) parent = tb->root;
    if (parent == CB_NODE_NONE) parent = tb->dom->root;
    cb_dom_append_child(tb->dom, parent, node);
    return node;
}

static void tb_af_push(Tb *tb, uint32_t node) {
    if (tb->af_len >= tb->af_cap) {
        uint32_t ncap = tb->af_cap ? tb->af_cap * 2 : 16;
        uint32_t *grown = (uint32_t *)realloc(tb->af, (size_t)ncap * sizeof(uint32_t));
        if (!grown) {
            tb->failed = 1;
            return;
        }
        tb->af = grown;
        tb->af_cap = ncap;
    }
    tb->af[tb->af_len++] = node;
}

static void tb_af_remove(Tb *tb, uint32_t node) {
    uint32_t i;
    for (i = 0; i < tb->af_len; i++) {
        if (tb->af[i] == node) {
            if (i + 1 < tb->af_len) {
                memmove(&tb->af[i], &tb->af[i + 1],
                        (size_t)(tb->af_len - i - 1) * sizeof(uint32_t));
            }
            tb->af_len--;
            return;
        }
    }
}

static int tb_on_stack(Tb *tb, uint32_t node) {
    uint32_t i;
    for (i = 0; i < tb->open_len; i++) {
        if (tb->open[i] == node) return 1;
    }
    return 0;
}

static void tb_af_marker(Tb *tb) {
    tb_af_push(tb, CB_NODE_NONE);
}

static void tb_af_clear_to_marker(Tb *tb) {
    while (tb->af_len > 0) {
        uint32_t v = tb->af[--tb->af_len];
        if (v == CB_NODE_NONE) break;
    }
}

static void tb_reconstruct_af(Tb *tb) {
    uint32_t i;
    uint32_t start;
    if (tb->af_len == 0) return;
    if (tb->af[tb->af_len - 1] == CB_NODE_NONE) return;
    if (tb_on_stack(tb, tb->af[tb->af_len - 1])) return;
    /* Find the first entry that needs recreating. */
    i = tb->af_len;
    while (i > 0) {
        uint32_t entry = tb->af[i - 1];
        if (entry == CB_NODE_NONE || tb_on_stack(tb, entry)) break;
        i--;
    }
    start = i;
    for (i = start; i < tb->af_len; i++) {
        uint32_t old = tb->af[i];
        const char *tag = cb_dom_tag(tb->dom, old);
        uint32_t fresh;
        uint32_t a;
        uint32_t count;
        if (old == CB_NODE_NONE) continue;
        fresh = cb_dom_new_element(tb->dom, tag);
        if (fresh == CB_NODE_NONE) {
            tb->failed = 1;
            return;
        }
        count = cb_dom_node_const(tb->dom, old)->attr_count;
        for (a = 0; a < count; a++) {
            cb_dom_set_attr(tb->dom, fresh, cb_dom_attr_name(tb->dom, old, a),
                            cb_dom_attr_value_at(tb->dom, old, a));
        }
        tb_append_node(tb, fresh);
        tb_push_open(tb, fresh);
        tb->af[i] = fresh;
    }
}

static void tb_adoption_agency(Tb *tb, const char *tag) {
    int af_idx = -1;
    uint32_t fmt;
    int stack_idx = -1;
    int i;
    for (i = (int)tb->af_len - 1; i >= 0; i--) {
        uint32_t entry = tb->af[i];
        if (entry != CB_NODE_NONE && strcmp(cb_dom_tag(tb->dom, entry), tag) == 0) {
            af_idx = i;
            break;
        }
    }
    if (af_idx < 0) {
        tb_generate_implied_and_pop(tb, tag);
        return;
    }
    fmt = tb->af[af_idx];
    for (i = (int)tb->open_len - 1; i >= 0; i--) {
        if (tb->open[i] == fmt) {
            stack_idx = i;
            break;
        }
    }
    if (stack_idx < 0) {
        tb_af_remove(tb, fmt);
        return;
    }
    if (tb_find_in_scope(tb, tag, 0) < 0) return;
    if (stack_idx == (int)tb->open_len - 1) {
        tb_implied_end_tags(tb, tag);
        tb_pop_open(tb);
        tb_af_remove(tb, fmt);
        return;
    }
    {
        int fb_idx = -1;
        for (i = stack_idx + 1; i < (int)tb->open_len; i++) {
            if (tb_is_special(cb_dom_tag(tb->dom, tb->open[i]))) {
                fb_idx = i;
                break;
            }
        }
        if (fb_idx < 0) {
            tb_implied_end_tags(tb, tag);
            tb_pop_to(tb, stack_idx);
            tb_af_remove(tb, fmt);
            return;
        }
        /* Furthest block: close the formatting element and remember the
         * formatting so reconstruction can reopen it after the block. */
        tb_implied_end_tags(tb, tag);
        tb_pop_to(tb, stack_idx);
        tb_af_remove(tb, fmt);
    }
}

static uint32_t tb_new_element(Tb *tb, const char *tag, int use_token_attrs) {
    uint32_t id = cb_dom_new_element(tb->dom, tag);
    uint32_t i;
    if (id == CB_NODE_NONE) {
        tb->failed = 1;
        return CB_NODE_NONE;
    }
    if (use_token_attrs) {
        for (i = 0; i < tb->tok.attr_count; i++) {
            cb_dom_set_attr(tb->dom, id, tb->tok.attrs[i].name, tb->tok.attrs[i].value);
        }
    }
    return id;
}

static uint32_t tb_insert_element(Tb *tb, const char *tag, int use_token_attrs, int push) {
    uint32_t id = tb_new_element(tb, tag, use_token_attrs);
    if (id == CB_NODE_NONE) return CB_NODE_NONE;
    tb_append_node(tb, id);
    if (push) tb_push_open(tb, id);
    return id;
}

static void tb_insert_text(Tb *tb, const char *text, size_t len) {
    uint32_t current;
    uint32_t last;
    if (tb->skip_lf) {
        tb->skip_lf = 0;
        if (len > 0 && text[0] == '\n') {
            text++;
            len--;
            if (len == 0) return;
        }
    }
    if (len == 0) return;
    if (tb->foster) {
        /* foster-parented text goes before the table as a text node */
        uint32_t id = cb_dom_new_text(tb->dom, text, len);
        if (id == CB_NODE_NONE) {
            tb->failed = 1;
            return;
        }
        tb_append_node(tb, id);
        return;
    }
    current = tb_current(tb);
    if (current == CB_NODE_NONE) current = tb->root;
    if (current == CB_NODE_NONE) current = tb->dom->root;
    last = cb_dom_last_child(tb->dom, current);
    if (last != CB_NODE_NONE) {
        const CbNode *ln = cb_dom_node_const(tb->dom, last);
        if (ln && ln->type == CB_NT_TEXT) {
            const char *old = cb_dom_text(tb->dom, last);
            size_t olen = strlen(old);
            CbBuf buf;
            cb_buf_init(&buf);
            cb_buf_append(&buf, old, olen);
            cb_buf_append(&buf, text, len);
            {
                uint32_t tid = cb_intern_getn(cb_dom_intern(tb->dom), cb_buf_data(&buf),
                                              cb_buf_len(&buf));
                if (tid != CB_INTERN_NONE) {
                    CbNode *ln2 = cb_dom_node(tb->dom, last);
                    if (ln2) ln2->text = tid;
                }
            }
            cb_buf_drop(&buf);
            return;
        }
    }
    {
        uint32_t id = cb_dom_new_text(tb->dom, text, len);
        if (id == CB_NODE_NONE) {
            tb->failed = 1;
            return;
        }
        cb_dom_append_child(tb->dom, current, id);
    }
}

static void tb_insert_comment(Tb *tb, uint32_t parent) {
    uint32_t id = cb_dom_new_comment(tb->dom, cb_buf_data(&tb->tok.text),
                                     cb_buf_len(&tb->tok.text));
    if (id == CB_NODE_NONE) {
        tb->failed = 1;
        return;
    }
    if (parent == CB_NODE_NONE) parent = tb->dom->root;
    cb_dom_append_child(tb->dom, parent, id);
}

static void tb_insert_doctype(Tb *tb) {
    uint32_t id;
    if (tb->drop_doctype) return;
    if (cb_buf_len(&tb->tok.name) == 0) return;
    id = cb_dom_new_doctype(tb->dom, cb_buf_data(&tb->tok.name));
    if (id == CB_NODE_NONE) {
        tb->failed = 1;
        return;
    }
    cb_dom_append_child(tb->dom, tb->dom->root, id);
}

static void tb_merge_attrs(Tb *tb, uint32_t node) {
    uint32_t i;
    if (node == CB_NODE_NONE) return;
    for (i = 0; i < tb->tok.attr_count; i++) {
        if (!cb_dom_has_attr(tb->dom, node, tb->tok.attrs[i].name)) {
            cb_dom_set_attr(tb->dom, node, tb->tok.attrs[i].name, tb->tok.attrs[i].value);
        }
    }
}

static int tb_text_is_ws(const char *s, size_t len) {
    size_t i;
    for (i = 0; i < len; i++) {
        char c = s[i];
        if (c != ' ' && c != '\t' && c != '\n' && c != '\r' && c != '\f') return 0;
    }
    return 1;
}

static void tb_close_p(Tb *tb) {
    int idx = tb_find_in_scope(tb, "p", 1);
    if (idx >= 0) {
        tb_implied_end_tags(tb, "p");
        tb_pop_to(tb, idx);
    }
}

static void tb_generate_implied_and_pop(Tb *tb, const char *tag) {
    int idx = tb_find_in_scope(tb, tag, 0);
    if (idx >= 0) {
        tb_implied_end_tags(tb, tag);
        tb_pop_to(tb, idx);
    }
}

static void tb_reset_mode(Tb *tb) {
    int i;
    for (i = (int)tb->open_len - 1; i >= 0; i--) {
        const char *t = tb_tag(tb, tb->open[i]);
        if (strcmp(t, "select") == 0) {
            tb->mode = M_IN_SELECT;
            return;
        }
        if (strcmp(t, "td") == 0 || strcmp(t, "th") == 0) {
            tb->mode = M_IN_CELL;
            return;
        }
        if (strcmp(t, "tr") == 0) {
            tb->mode = M_IN_ROW;
            return;
        }
        if (strcmp(t, "tbody") == 0 || strcmp(t, "thead") == 0 || strcmp(t, "tfoot") == 0) {
            tb->mode = M_IN_TABLE_BODY;
            return;
        }
        if (strcmp(t, "caption") == 0) {
            tb->mode = M_IN_CAPTION;
            return;
        }
        if (strcmp(t, "colgroup") == 0) {
            tb->mode = M_IN_COLGROUP;
            return;
        }
        if (strcmp(t, "table") == 0) {
            tb->mode = M_IN_TABLE;
            return;
        }
        if (strcmp(t, "head") == 0) {
            tb->mode = M_IN_HEAD;
            return;
        }
        if (strcmp(t, "body") == 0) {
            tb->mode = M_IN_BODY;
            return;
        }
        if (strcmp(t, "frameset") == 0) {
            tb->mode = M_IN_FRAMESET;
            return;
        }
        if (strcmp(t, "html") == 0) {
            tb->mode = (tb->head == CB_NODE_NONE) ? M_BEFORE_HEAD : M_AFTER_HEAD;
            return;
        }
    }
    tb->mode = M_IN_BODY;
}

static void tb_clear_to_table(Tb *tb) {
    while (tb->open_len > 1) {
        const char *t = tb_tag(tb, tb_current(tb));
        if (strcmp(t, "table") == 0 || strcmp(t, "template") == 0 || strcmp(t, "html") == 0) break;
        tb_pop_open(tb);
    }
}

static void tb_clear_to_table_body(Tb *tb) {
    while (tb->open_len > 1) {
        const char *t = tb_tag(tb, tb_current(tb));
        if (strcmp(t, "tbody") == 0 || strcmp(t, "tfoot") == 0 || strcmp(t, "thead") == 0 ||
            strcmp(t, "template") == 0 || strcmp(t, "html") == 0) {
            break;
        }
        tb_pop_open(tb);
    }
}

static void tb_clear_to_row(Tb *tb) {
    while (tb->open_len > 1) {
        const char *t = tb_tag(tb, tb_current(tb));
        if (strcmp(t, "tr") == 0 || strcmp(t, "template") == 0 || strcmp(t, "html") == 0) break;
        tb_pop_open(tb);
    }
}

/* ------------------------------------------------------------------ */
/* Forward declarations                                                */
/* ------------------------------------------------------------------ */

static void tb_process(Tb *tb);
static int tb_in_body(Tb *tb);
static int tb_in_head(Tb *tb);
static int tb_in_table(Tb *tb);
static void tb_close_cell(Tb *tb);

/* ------------------------------------------------------------------ */
/* Head                                                                 */
/* ------------------------------------------------------------------ */

static int tb_head_start_tag(Tb *tb, const char *tag) {
    if (strcmp(tag, "base") == 0 || strcmp(tag, "basefont") == 0 || strcmp(tag, "bgsound") == 0 ||
        strcmp(tag, "link") == 0 || strcmp(tag, "meta") == 0) {
        tb_insert_element(tb, tag, 1, 0);
        return 1;
    }
    if (strcmp(tag, "title") == 0 || strcmp(tag, "style") == 0 || strcmp(tag, "script") == 0 ||
        strcmp(tag, "noframes") == 0 || strcmp(tag, "template") == 0 ||
        strcmp(tag, "noscript") == 0) {
        tb_insert_element(tb, tag, 1, 1);
        return 1;
    }
    return 0;
}

static int tb_head_end_tag(Tb *tb, const char *tag) {
    if (tb->open_len == 0) return 0;
    if (strcmp(tb_tag(tb, tb_current(tb)), tag) == 0) {
        tb_pop_open(tb);
        return 1;
    }
    return 0;
}

static int tb_current_is_head_content(Tb *tb) {
    uint32_t cur = tb_current(tb);
    if (cur == CB_NODE_NONE) return 0;
    {
        const char *t = tb_tag(tb, cur);
        return strcmp(t, "title") == 0 || strcmp(t, "style") == 0 || strcmp(t, "script") == 0 ||
               strcmp(t, "noframes") == 0 || strcmp(t, "noscript") == 0 ||
               strcmp(t, "template") == 0 || strcmp(t, "textarea") == 0;
    }
}

static int tb_in_head(Tb *tb) {
    int guard = 0;
    while (guard++ < 16) {
        if (tb->tok.type == CB_TOK_TEXT) {
            const char *data = cb_buf_data(&tb->tok.text);
            size_t len = cb_buf_len(&tb->tok.text);
            if (len == 0) return 1;
            if (tb_current_is_head_content(tb) || tb_text_is_ws(data, len)) {
                tb_insert_text(tb, data, len);
                return 1;
            }
            /* Non-whitespace text directly in head closes the head. */
            if (tb->head != CB_NODE_NONE && tb_current(tb) == tb->head) {
                tb_pop_open(tb);
            }
            tb->mode = M_AFTER_HEAD;
            return 0;
        }
        if (tb->tok.type == CB_TOK_COMMENT) {
            tb_insert_comment(tb, tb_current(tb));
            return 1;
        }
        if (tb->tok.type == CB_TOK_DOCTYPE) return 1;
        if (tb->tok.type == CB_TOK_EOF) {
            if (tb->head != CB_NODE_NONE) {
                int idx = -1;
                int i;
                for (i = (int)tb->open_len - 1; i >= 0; i--) {
                    if (tb->open[i] == tb->head) {
                        idx = i;
                        break;
                    }
                }
                if (idx >= 0) tb_pop_to(tb, idx);
            }
            tb->mode = M_AFTER_HEAD;
            return 0;
        }
        if (tb->tok.type == CB_TOK_START) {
            const char *tag = cb_buf_data(&tb->tok.name);
            if (strcmp(tag, "html") == 0) {
                return tb_in_body(tb);
            }
            if (strcmp(tag, "head") == 0) return 1;
            if (tb_head_start_tag(tb, tag)) return 1;
            {
                /* Anything else: close head and reprocess in after head. */
                int idx = -1;
                int i;
                for (i = (int)tb->open_len - 1; i >= 0; i--) {
                    if (tb->open[i] == tb->head) {
                        idx = i;
                        break;
                    }
                }
                if (idx >= 0) tb_pop_to(tb, idx);
                tb->mode = M_AFTER_HEAD;
                return 0;
            }
        }
        if (tb->tok.type == CB_TOK_END) {
            const char *tag = cb_buf_data(&tb->tok.name);
            if (strcmp(tag, "head") == 0) {
                if (tb->head != CB_NODE_NONE) {
                    int idx = -1;
                    int i;
                    for (i = (int)tb->open_len - 1; i >= 0; i--) {
                        if (tb->open[i] == tb->head) {
                            idx = i;
                            break;
                        }
                    }
                    if (idx >= 0) tb_pop_to(tb, idx);
                }
                tb->mode = M_AFTER_HEAD;
                return 1;
            }
            if (strcmp(tag, "body") == 0 || strcmp(tag, "html") == 0 || strcmp(tag, "br") == 0) {
                if (tb->head != CB_NODE_NONE) {
                    int idx = -1;
                    int i;
                    for (i = (int)tb->open_len - 1; i >= 0; i--) {
                        if (tb->open[i] == tb->head) {
                            idx = i;
                            break;
                        }
                    }
                    if (idx >= 0) tb_pop_to(tb, idx);
                }
                tb->mode = M_AFTER_HEAD;
                return 0;
            }
            if (tb_head_end_tag(tb, tag)) return 1;
            if (strcmp(tag, "template") == 0) return 1;
            return 1;
        }
        return 1;
    }
}

static int tb_after_head(Tb *tb) {
    int guard = 0;
    while (guard++ < 16) {
        if (tb->tok.type == CB_TOK_TEXT) {
            const char *data = cb_buf_data(&tb->tok.text);
            size_t len = cb_buf_len(&tb->tok.text);
            if (len == 0) return 1;
            if (tb_current_is_head_content(tb)) {
                tb_insert_text(tb, data, len);
                return 1;
            }
            if (tb_text_is_ws(data, len)) {
                tb_insert_text(tb, data, len);
                return 1;
            }
            /* Anything else: implicit body, reprocess. */
            {
                uint32_t body = tb_insert_element(tb, "body", 0, 1);
                tb->body = body;
                tb->mode = M_IN_BODY;
                return 0;
            }
        }
        if (tb->tok.type == CB_TOK_COMMENT) {
            tb_insert_comment(tb, tb_current(tb));
            return 1;
        }
        if (tb->tok.type == CB_TOK_DOCTYPE) return 1;
        if (tb->tok.type == CB_TOK_EOF) {
            uint32_t body = tb_insert_element(tb, "body", 0, 1);
            tb->body = body;
            tb->mode = M_IN_BODY;
            return 0;
        }
        if (tb->tok.type == CB_TOK_START) {
            const char *tag = cb_buf_data(&tb->tok.name);
            if (strcmp(tag, "html") == 0) {
                return tb_in_body(tb);
            }
            if (strcmp(tag, "body") == 0) {
                uint32_t body = tb_insert_element(tb, "body", 1, 1);
                tb->body = body;
                tb->mode = M_IN_BODY;
                return 1;
            }
            if (strcmp(tag, "frameset") == 0) {
                tb_insert_element(tb, "frameset", 1, 1);
                tb->mode = M_IN_FRAMESET;
                return 1;
            }
            if (strcmp(tag, "base") == 0 || strcmp(tag, "basefont") == 0 ||
                strcmp(tag, "bgsound") == 0 || strcmp(tag, "link") == 0 ||
                strcmp(tag, "meta") == 0 || strcmp(tag, "noframes") == 0 ||
                strcmp(tag, "script") == 0 || strcmp(tag, "style") == 0 ||
                strcmp(tag, "template") == 0 || strcmp(tag, "title") == 0 ||
                strcmp(tag, "noscript") == 0) {
                /* Insert into the head element; keep the element on the stack
                 * while its contents tokenize. */
                uint32_t target = tb->head != CB_NODE_NONE ? tb->head : tb_current(tb);
                if (strcmp(tag, "base") == 0 || strcmp(tag, "basefont") == 0 ||
                    strcmp(tag, "bgsound") == 0 || strcmp(tag, "link") == 0 ||
                    strcmp(tag, "meta") == 0) {
                    uint32_t id = tb_new_element(tb, tag, 1);
                    if (id != CB_NODE_NONE) cb_dom_append_child(tb->dom, target, id);
                    return 1;
                }
                {
                    uint32_t id = tb_new_element(tb, tag, 1);
                    if (id != CB_NODE_NONE) {
                        cb_dom_append_child(tb->dom, target, id);
                        tb_push_open(tb, id);
                    }
                }
                return 1;
            }
            if (strcmp(tag, "head") == 0) return 1;
            {
                uint32_t body = tb_insert_element(tb, "body", 0, 1);
                tb->body = body;
                tb->mode = M_IN_BODY;
                return 0;
            }
        }
        if (tb->tok.type == CB_TOK_END) {
            const char *tag = cb_buf_data(&tb->tok.name);
            if (tb_head_end_tag(tb, tag)) return 1;
            if (strcmp(tag, "body") == 0 || strcmp(tag, "html") == 0 || strcmp(tag, "br") == 0) {
                uint32_t body = tb_insert_element(tb, "body", 0, 1);
                tb->body = body;
                tb->mode = M_IN_BODY;
                return 0;
            }
            return 1;
        }
        return 1;
    }
}

/* ------------------------------------------------------------------ */
/* Table modes                                                         */
/* ------------------------------------------------------------------ */

static int tb_is_table_context(Tb *tb) {
    uint32_t cur = tb_current(tb);
    const char *t;
    if (cur == CB_NODE_NONE) return 0;
    t = tb_tag(tb, cur);
    return strcmp(t, "table") == 0 || strcmp(t, "tbody") == 0 || strcmp(t, "tfoot") == 0 ||
           strcmp(t, "thead") == 0 || strcmp(t, "tr") == 0;
}

static void tb_insert_implicit_tbody(Tb *tb) {
    /* Only if there is no tbody/thead/tfoot on the stack above the table. */
    int i;
    for (i = (int)tb->open_len - 1; i >= 0; i--) {
        const char *t = tb_tag(tb, tb->open[i]);
        if (strcmp(t, "tbody") == 0 || strcmp(t, "thead") == 0 || strcmp(t, "tfoot") == 0) {
            return;
        }
        if (strcmp(t, "table") == 0) break;
    }
    tb_clear_to_table(tb);
    tb_insert_element(tb, "tbody", 0, 1);
}

static void tb_close_tr(Tb *tb) {
    int idx = tb_find_table_scope(tb, "tr");
    if (idx >= 0) {
        tb_clear_to_row(tb);
        tb_pop_to(tb, idx);
        tb->mode = M_IN_TABLE_BODY;
    }
}

static int tb_in_table(Tb *tb) {
    int guard = 0;
    while (guard++ < 16) {
        if (tb->tok.type == CB_TOK_TEXT) {
            const char *data = cb_buf_data(&tb->tok.text);
            size_t len = cb_buf_len(&tb->tok.text);
            if (len == 0) return 1;
            if (tb_is_table_context(tb)) {
                if (tb_text_is_ws(data, len)) {
                    tb_insert_text(tb, data, len);
                    return 1;
                }
                {
                    int old = tb->foster;
                    tb->foster = 1;
                    tb_insert_text(tb, data, len);
                    tb->foster = old;
                }
                return 1;
            }
            return tb_in_body(tb);
        }
        if (tb->tok.type == CB_TOK_COMMENT) {
            tb_insert_comment(tb, tb_current(tb));
            return 1;
        }
        if (tb->tok.type == CB_TOK_DOCTYPE) return 1;
        if (tb->tok.type == CB_TOK_EOF) return 1;
        if (tb->tok.type == CB_TOK_START) {
            const char *tag = cb_buf_data(&tb->tok.name);
            if (strcmp(tag, "caption") == 0) {
                tb_clear_to_table(tb);
                tb_insert_element(tb, "caption", 1, 1);
                tb_af_marker(tb);
                tb->mode = M_IN_CAPTION;
                return 1;
            }
            if (strcmp(tag, "colgroup") == 0) {
                tb_clear_to_table(tb);
                tb_insert_element(tb, "colgroup", 1, 1);
                tb->mode = M_IN_COLGROUP;
                return 1;
            }
            if (strcmp(tag, "col") == 0) {
                tb_clear_to_table(tb);
                tb_insert_element(tb, "colgroup", 0, 1);
                tb->mode = M_IN_COLGROUP;
                return 0;
            }
            if (strcmp(tag, "tbody") == 0 || strcmp(tag, "tfoot") == 0 ||
                strcmp(tag, "thead") == 0) {
                tb_clear_to_table(tb);
                tb_insert_element(tb, tag, 1, 1);
                tb->mode = M_IN_TABLE_BODY;
                return 1;
            }
            if (strcmp(tag, "td") == 0 || strcmp(tag, "th") == 0 || strcmp(tag, "tr") == 0) {
                tb_insert_implicit_tbody(tb);
                tb->mode = M_IN_TABLE_BODY;
                return 0;
            }
            if (strcmp(tag, "table") == 0) {
                int idx = tb_find_table_scope(tb, "table");
                if (idx >= 0) {
                    tb_pop_to(tb, idx);
                    tb_reset_mode(tb);
                    return 0;
                }
                return 1;
            }
            if (strcmp(tag, "style") == 0 || strcmp(tag, "script") == 0 ||
                strcmp(tag, "template") == 0) {
                tb_head_start_tag(tb, tag);
                return 1;
            }
            if (strcmp(tag, "input") == 0) {
                int hidden = 0;
                uint32_t i;
                for (i = 0; i < tb->tok.attr_count; i++) {
                    if (strcmp(tb->tok.attrs[i].name, "type") == 0) {
                        const char *v = tb->tok.attrs[i].value;
                        if ((v[0] == 'h' || v[0] == 'H') && (v[1] == 'i' || v[1] == 'I') &&
                            (v[2] == 'd' || v[2] == 'D') && (v[3] == 'd' || v[3] == 'D') &&
                            (v[4] == 'e' || v[4] == 'E') && (v[5] == 'n' || v[5] == 'N') &&
                            v[6] == 0) {
                            hidden = 1;
                        }
                    }
                }
                if (hidden) {
                    int old = tb->foster;
                    tb->foster = 0;
                    tb_insert_element(tb, "input", 1, 0);
                    tb->foster = old;
                    return 1;
                }
            }
            if (strcmp(tag, "form") == 0) {
                if (tb->form == CB_NODE_NONE) {
                    uint32_t f = tb_insert_element(tb, "form", 1, 0);
                    tb->form = f;
                }
                return 1;
            }
            /* Anything else: process using in-body rules with foster parenting. */
            {
                int old = tb->foster;
                int done;
                tb->foster = 1;
                done = tb_in_body(tb);
                tb->foster = old;
                return done;
            }
            return 1;
        }
        if (tb->tok.type == CB_TOK_END) {
            const char *tag = cb_buf_data(&tb->tok.name);
            if (strcmp(tag, "table") == 0) {
                int idx = tb_find_table_scope(tb, "table");
                if (idx >= 0) {
                    tb_pop_to(tb, idx);
                    tb_reset_mode(tb);
                }
                return 1;
            }
            if (strcmp(tag, "body") == 0 || strcmp(tag, "caption") == 0 ||
                strcmp(tag, "col") == 0 || strcmp(tag, "colgroup") == 0 ||
                strcmp(tag, "html") == 0 || strcmp(tag, "tbody") == 0 ||
                strcmp(tag, "td") == 0 || strcmp(tag, "tfoot") == 0 ||
                strcmp(tag, "th") == 0 || strcmp(tag, "thead") == 0 ||
                strcmp(tag, "tr") == 0) {
                return 1;
            }
            {
                int old = tb->foster;
                int done;
                tb->foster = 1;
                done = tb_in_body(tb);
                tb->foster = old;
                return done;
            }
            return 1;
        }
        return 1;
    }
}

static int tb_in_table_body(Tb *tb) {
    int guard = 0;
    while (guard++ < 16) {
        if (tb->tok.type == CB_TOK_START) {
            const char *tag = cb_buf_data(&tb->tok.name);
            if (strcmp(tag, "tr") == 0) {
                tb_clear_to_table_body(tb);
                tb_insert_element(tb, "tr", 1, 1);
                tb->mode = M_IN_ROW;
                return 1;
            }
            if (strcmp(tag, "th") == 0 || strcmp(tag, "td") == 0) {
                tb_clear_to_table_body(tb);
                tb_insert_element(tb, "tr", 0, 1);
                tb->mode = M_IN_ROW;
                return 0;
            }
            if (strcmp(tag, "caption") == 0 || strcmp(tag, "col") == 0 ||
                strcmp(tag, "colgroup") == 0 || strcmp(tag, "tbody") == 0 ||
                strcmp(tag, "tfoot") == 0 || strcmp(tag, "thead") == 0) {
                if (tb_find_table_scope(tb, "tbody") >= 0 ||
                    tb_find_table_scope(tb, "thead") >= 0 ||
                    tb_find_table_scope(tb, "tfoot") >= 0) {
                    tb_clear_to_table_body(tb);
                    tb_pop_open(tb);
                    tb->mode = M_IN_TABLE;
                    return 0;
                }
                return 1;
            }
        }
        if (tb->tok.type == CB_TOK_END) {
            const char *tag = cb_buf_data(&tb->tok.name);
            if (strcmp(tag, "tbody") == 0 || strcmp(tag, "tfoot") == 0 ||
                strcmp(tag, "thead") == 0) {
                int idx = tb_find_table_scope(tb, tag);
                if (idx >= 0) {
                    tb_clear_to_table_body(tb);
                    tb_pop_to(tb, idx);
                    tb->mode = M_IN_TABLE;
                }
                return 1;
            }
            if (strcmp(tag, "table") == 0) {
                if (tb_find_table_scope(tb, "tbody") >= 0 ||
                    tb_find_table_scope(tb, "thead") >= 0 ||
                    tb_find_table_scope(tb, "tfoot") >= 0) {
                    tb_clear_to_table_body(tb);
                    tb_pop_open(tb);
                    tb->mode = M_IN_TABLE;
                    return 0;
                }
                return 1;
            }
            if (strcmp(tag, "body") == 0 || strcmp(tag, "caption") == 0 ||
                strcmp(tag, "col") == 0 || strcmp(tag, "colgroup") == 0 ||
                strcmp(tag, "html") == 0 || strcmp(tag, "td") == 0 ||
                strcmp(tag, "th") == 0 || strcmp(tag, "tr") == 0) {
                return 1;
            }
        }
        if (tb->tok.type == CB_TOK_EOF) return 1;
        tb_in_table(tb);
        return 1;
    }
}

static int tb_in_row(Tb *tb) {
    int guard = 0;
    while (guard++ < 16) {
        if (tb->tok.type == CB_TOK_START) {
            const char *tag = cb_buf_data(&tb->tok.name);
            if (strcmp(tag, "th") == 0 || strcmp(tag, "td") == 0) {
                tb_clear_to_row(tb);
                tb_insert_element(tb, tag, 1, 1);
                tb_af_marker(tb);
                tb->mode = M_IN_CELL;
                return 1;
            }
            if (strcmp(tag, "caption") == 0 || strcmp(tag, "col") == 0 ||
                strcmp(tag, "colgroup") == 0 || strcmp(tag, "tbody") == 0 ||
                strcmp(tag, "tfoot") == 0 || strcmp(tag, "thead") == 0 ||
                strcmp(tag, "tr") == 0) {
                if (tb_find_table_scope(tb, "tr") >= 0) {
                    tb_clear_to_row(tb);
                    tb_pop_open(tb);
                    tb->mode = M_IN_TABLE_BODY;
                    return 0;
                }
                return 1;
            }
        }
        if (tb->tok.type == CB_TOK_END) {
            const char *tag = cb_buf_data(&tb->tok.name);
            if (strcmp(tag, "tr") == 0) {
                if (tb_find_table_scope(tb, "tr") >= 0) {
                    tb_clear_to_row(tb);
                    tb_pop_open(tb);
                    tb->mode = M_IN_TABLE_BODY;
                }
                return 1;
            }
            if (strcmp(tag, "table") == 0) {
                if (tb_find_table_scope(tb, "tr") >= 0) {
                    tb_clear_to_row(tb);
                    tb_pop_open(tb);
                    tb->mode = M_IN_TABLE_BODY;
                    return 0;
                }
                return 1;
            }
            if (strcmp(tag, "tbody") == 0 || strcmp(tag, "tfoot") == 0 ||
                strcmp(tag, "thead") == 0) {
                if (tb_find_table_scope(tb, tag) >= 0) {
                    if (tb_find_table_scope(tb, "tr") >= 0) {
                        tb_clear_to_row(tb);
                        tb_pop_open(tb);
                        tb->mode = M_IN_TABLE_BODY;
                        return 0;
                    }
                }
                return 1;
            }
            if (strcmp(tag, "body") == 0 || strcmp(tag, "caption") == 0 ||
                strcmp(tag, "col") == 0 || strcmp(tag, "colgroup") == 0 ||
                strcmp(tag, "html") == 0 || strcmp(tag, "td") == 0 ||
                strcmp(tag, "th") == 0) {
                return 1;
            }
        }
        if (tb->tok.type == CB_TOK_EOF) return 1;
        tb_in_table(tb);
        return 1;
    }
}

static void tb_close_cell(Tb *tb) {
    int idx_td = tb_find_table_scope(tb, "td");
    int idx_th = tb_find_table_scope(tb, "th");
    int idx = idx_td >= 0 ? idx_td : idx_th;
    if (idx >= 0) {
        tb_implied_end_tags(tb, NULL);
        tb_pop_to(tb, idx);
        tb_af_clear_to_marker(tb);
        tb->mode = M_IN_ROW;
    }
}

static int tb_in_cell(Tb *tb) {
    int guard = 0;
    while (guard++ < 16) {
        if (tb->tok.type == CB_TOK_END) {
            const char *tag = cb_buf_data(&tb->tok.name);
            if (strcmp(tag, "td") == 0 || strcmp(tag, "th") == 0) {
                if (tb_find_table_scope(tb, tag) >= 0) {
                    tb_implied_end_tags(tb, NULL);
                    {
                        int idx = tb_find_table_scope(tb, tag);
                        if (idx >= 0) tb_pop_to(tb, idx);
                    }
                    tb->mode = M_IN_ROW;
                }
                return 1;
            }
            if (strcmp(tag, "table") == 0 || strcmp(tag, "tbody") == 0 ||
                strcmp(tag, "tfoot") == 0 || strcmp(tag, "thead") == 0 ||
                strcmp(tag, "tr") == 0) {
                if (tb_find_table_scope(tb, "td") >= 0 || tb_find_table_scope(tb, "th") >= 0) {
                    tb_close_cell(tb);
                    return 0;
                }
                return 1;
            }
            if (strcmp(tag, "body") == 0 || strcmp(tag, "caption") == 0 ||
                strcmp(tag, "col") == 0 || strcmp(tag, "colgroup") == 0 ||
                strcmp(tag, "html") == 0) {
                return 1;
            }
        }
        if (tb->tok.type == CB_TOK_START) {
            const char *tag = cb_buf_data(&tb->tok.name);
            if (strcmp(tag, "caption") == 0 || strcmp(tag, "col") == 0 ||
                strcmp(tag, "colgroup") == 0 || strcmp(tag, "tbody") == 0 ||
                strcmp(tag, "td") == 0 || strcmp(tag, "tfoot") == 0 ||
                strcmp(tag, "th") == 0 || strcmp(tag, "thead") == 0 ||
                strcmp(tag, "tr") == 0) {
                if (tb_find_table_scope(tb, "td") >= 0 || tb_find_table_scope(tb, "th") >= 0) {
                    tb_close_cell(tb);
                    return 0;
                }
                return 1;
            }
        }
        return tb_in_body(tb);
    }
}

static int tb_in_caption(Tb *tb) {
    int guard = 0;
    while (guard++ < 16) {
        if (tb->tok.type == CB_TOK_END) {
            const char *tag = cb_buf_data(&tb->tok.name);
            if (strcmp(tag, "caption") == 0) {
                if (tb_find_table_scope(tb, "caption") >= 0) {
                    tb_implied_end_tags(tb, NULL);
                    {
                        int idx = tb_find_table_scope(tb, "caption");
                        if (idx >= 0) tb_pop_to(tb, idx);
                    }
                    tb->mode = M_IN_TABLE;
                }
                return 1;
            }
            if (strcmp(tag, "table") == 0) {
                if (tb_find_table_scope(tb, "caption") >= 0) {
                    tb_implied_end_tags(tb, NULL);
                    {
                        int idx = tb_find_table_scope(tb, "caption");
                        if (idx >= 0) tb_pop_to(tb, idx);
                    }
                    tb->mode = M_IN_TABLE;
                    return 0;
                }
                return 1;
            }
            if (strcmp(tag, "body") == 0 || strcmp(tag, "col") == 0 ||
                strcmp(tag, "colgroup") == 0 || strcmp(tag, "html") == 0 ||
                strcmp(tag, "tbody") == 0 || strcmp(tag, "td") == 0 ||
                strcmp(tag, "tfoot") == 0 || strcmp(tag, "th") == 0 ||
                strcmp(tag, "thead") == 0 || strcmp(tag, "tr") == 0) {
                return 1;
            }
        }
        if (tb->tok.type == CB_TOK_START) {
            const char *tag = cb_buf_data(&tb->tok.name);
            if (strcmp(tag, "caption") == 0 || strcmp(tag, "col") == 0 ||
                strcmp(tag, "colgroup") == 0 || strcmp(tag, "tbody") == 0 ||
                strcmp(tag, "td") == 0 || strcmp(tag, "tfoot") == 0 ||
                strcmp(tag, "th") == 0 || strcmp(tag, "thead") == 0 ||
                strcmp(tag, "tr") == 0) {
                if (tb_find_table_scope(tb, "caption") >= 0) {
                    tb_implied_end_tags(tb, NULL);
                    {
                        int idx = tb_find_table_scope(tb, "caption");
                        if (idx >= 0) tb_pop_to(tb, idx);
                    }
                    tb->mode = M_IN_TABLE;
                    return 0;
                }
                return 1;
            }
        }
        return tb_in_body(tb);
    }
}

static int tb_in_colgroup(Tb *tb) {
    int guard = 0;
    while (guard++ < 16) {
        if (tb->tok.type == CB_TOK_TEXT) {
            const char *data = cb_buf_data(&tb->tok.text);
            size_t len = cb_buf_len(&tb->tok.text);
            if (tb_text_is_ws(data, len)) {
                tb_insert_text(tb, data, len);
                return 1;
            }
        }
        if (tb->tok.type == CB_TOK_COMMENT) {
            tb_insert_comment(tb, tb_current(tb));
            return 1;
        }
        if (tb->tok.type == CB_TOK_DOCTYPE) return 1;
        if (tb->tok.type == CB_TOK_EOF) return 1;
        if (tb->tok.type == CB_TOK_START) {
            const char *tag = cb_buf_data(&tb->tok.name);
            if (strcmp(tag, "col") == 0) {
                tb_insert_element(tb, "col", 1, 0);
                return 1;
            }
            if (strcmp(tag, "template") == 0) {
                tb_head_start_tag(tb, tag);
                return 1;
            }
        }
        if (tb->tok.type == CB_TOK_END) {
            const char *tag = cb_buf_data(&tb->tok.name);
            if (strcmp(tag, "colgroup") == 0) {
                if (tb_current(tb) != CB_NODE_NONE &&
                    strcmp(tb_tag(tb, tb_current(tb)), "colgroup") == 0) {
                    tb_pop_open(tb);
                    tb->mode = M_IN_TABLE;
                }
                return 1;
            }
            if (strcmp(tag, "col") == 0) return 1;
            if (strcmp(tag, "template") == 0) {
                tb_head_end_tag(tb, tag);
                return 1;
            }
        }
        if (tb_current(tb) != CB_NODE_NONE && strcmp(tb_tag(tb, tb_current(tb)), "colgroup") == 0) {
            tb_pop_open(tb);
            tb->mode = M_IN_TABLE;
            return 0;
        }
        tb->mode = M_IN_TABLE;
        return 0;
    }
}

static int tb_in_select(Tb *tb) {
    int guard = 0;
    while (guard++ < 16) {
        if (tb->tok.type == CB_TOK_TEXT) {
            tb_insert_text(tb, cb_buf_data(&tb->tok.text), cb_buf_len(&tb->tok.text));
            return 1;
        }
        if (tb->tok.type == CB_TOK_COMMENT) {
            tb_insert_comment(tb, tb_current(tb));
            return 1;
        }
        if (tb->tok.type == CB_TOK_DOCTYPE) return 1;
        if (tb->tok.type == CB_TOK_EOF) return 1;
        if (tb->tok.type == CB_TOK_START) {
            const char *tag = cb_buf_data(&tb->tok.name);
            if (strcmp(tag, "option") == 0) {
                if (tb_current(tb) != CB_NODE_NONE &&
                    strcmp(tb_tag(tb, tb_current(tb)), "option") == 0) {
                    tb_pop_open(tb);
                }
                tb_insert_element(tb, "option", 1, 1);
                return 1;
            }
            if (strcmp(tag, "optgroup") == 0) {
                if (tb_current(tb) != CB_NODE_NONE &&
                    strcmp(tb_tag(tb, tb_current(tb)), "option") == 0) {
                    tb_pop_open(tb);
                }
                if (tb_current(tb) != CB_NODE_NONE &&
                    strcmp(tb_tag(tb, tb_current(tb)), "optgroup") == 0) {
                    tb_pop_open(tb);
                }
                tb_insert_element(tb, "optgroup", 1, 1);
                return 1;
            }
            if (strcmp(tag, "select") == 0) {
                int idx = tb_find_in_scope(tb, "select", 0);
                if (idx >= 0) {
                    tb_pop_to(tb, idx);
                    tb_reset_mode(tb);
                }
                return 1;
            }
            if (strcmp(tag, "input") == 0 || strcmp(tag, "keygen") == 0 ||
                strcmp(tag, "textarea") == 0) {
                int idx = tb_find_in_scope(tb, "select", 0);
                if (idx >= 0) {
                    tb_pop_to(tb, idx);
                    tb_reset_mode(tb);
                    return 0;
                }
                return 1;
            }
            if (strcmp(tag, "script") == 0 || strcmp(tag, "template") == 0) {
                tb_head_start_tag(tb, tag);
                return 1;
            }
            if (strcmp(tag, "html") == 0) {
                return tb_in_body(tb);
            }
            return 1;
        }
        if (tb->tok.type == CB_TOK_END) {
            const char *tag = cb_buf_data(&tb->tok.name);
            if (strcmp(tag, "option") == 0) {
                if (tb_current(tb) != CB_NODE_NONE &&
                    strcmp(tb_tag(tb, tb_current(tb)), "option") == 0) {
                    tb_pop_open(tb);
                }
                return 1;
            }
            if (strcmp(tag, "optgroup") == 0) {
                if (tb_current(tb) != CB_NODE_NONE &&
                    strcmp(tb_tag(tb, tb_current(tb)), "option") == 0) {
                    tb_pop_open(tb);
                }
                if (tb_current(tb) != CB_NODE_NONE &&
                    strcmp(tb_tag(tb, tb_current(tb)), "optgroup") == 0) {
                    tb_pop_open(tb);
                }
                return 1;
            }
            if (strcmp(tag, "select") == 0) {
                int idx = tb_find_in_scope(tb, "select", 0);
                if (idx >= 0) {
                    tb_pop_to(tb, idx);
                    tb_reset_mode(tb);
                }
                return 1;
            }
            if (strcmp(tag, "template") == 0) {
                tb_head_end_tag(tb, tag);
                return 1;
            }
            return 1;
        }
        return 1;
    }
}

/* ------------------------------------------------------------------ */
/* In body                                                             */
/* ------------------------------------------------------------------ */

static void tb_close_list_item(Tb *tb, const char *tag) {
    int i;
    for (i = (int)tb->open_len - 1; i >= 0; i--) {
        const char *t = tb_tag(tb, tb->open[i]);
        if (strcmp(t, tag) == 0) {
            tb_implied_end_tags(tb, tag);
            tb_pop_to(tb, i);
            return;
        }
        if (strcmp(t, "dd") == 0 || strcmp(t, "dt") == 0 || strcmp(t, "li") == 0) {
            /* keep scanning: another list item may be above */
            continue;
        }
        if (tb_is_special(t) && strcmp(t, "address") != 0 && strcmp(t, "div") != 0 &&
            strcmp(t, "p") != 0) {
            return;
        }
    }
}

static int tb_is_block_start(const char *tag) {
    return strcmp(tag, "address") == 0 || strcmp(tag, "article") == 0 ||
           strcmp(tag, "aside") == 0 || strcmp(tag, "blockquote") == 0 ||
           strcmp(tag, "center") == 0 || strcmp(tag, "details") == 0 ||
           strcmp(tag, "dialog") == 0 || strcmp(tag, "dir") == 0 || strcmp(tag, "div") == 0 ||
           strcmp(tag, "dl") == 0 || strcmp(tag, "fieldset") == 0 ||
           strcmp(tag, "figcaption") == 0 || strcmp(tag, "figure") == 0 ||
           strcmp(tag, "footer") == 0 || strcmp(tag, "header") == 0 ||
           strcmp(tag, "hgroup") == 0 || strcmp(tag, "main") == 0 ||
           strcmp(tag, "menu") == 0 || strcmp(tag, "nav") == 0 || strcmp(tag, "ol") == 0 ||
           strcmp(tag, "p") == 0 || strcmp(tag, "section") == 0 ||
           strcmp(tag, "summary") == 0 || strcmp(tag, "ul") == 0;
}

static int tb_is_heading(const char *tag) {
    return (tag[0] == 'h' && tag[1] >= '1' && tag[1] <= '6' && tag[2] == 0);
}

static int tb_is_void_body_tag(const char *tag) {
    return strcmp(tag, "area") == 0 || strcmp(tag, "br") == 0 || strcmp(tag, "embed") == 0 ||
           strcmp(tag, "img") == 0 || strcmp(tag, "keygen") == 0 || strcmp(tag, "wbr") == 0 ||
           strcmp(tag, "input") == 0 || strcmp(tag, "param") == 0 ||
           strcmp(tag, "source") == 0 || strcmp(tag, "track") == 0;
}

static int tb_is_formatting(const char *tag) {
    return strcmp(tag, "b") == 0 || strcmp(tag, "big") == 0 || strcmp(tag, "code") == 0 ||
           strcmp(tag, "em") == 0 || strcmp(tag, "font") == 0 || strcmp(tag, "i") == 0 ||
           strcmp(tag, "s") == 0 || strcmp(tag, "small") == 0 || strcmp(tag, "strike") == 0 ||
           strcmp(tag, "strong") == 0 || strcmp(tag, "tt") == 0 || strcmp(tag, "u") == 0 ||
           strcmp(tag, "nobr") == 0 || strcmp(tag, "a") == 0;
}

static int tb_in_body(Tb *tb) {
    int guard = 0;
    while (guard++ < 32) {
        if (tb->tok.type == CB_TOK_TEXT) {
            const char *data = cb_buf_data(&tb->tok.text);
            size_t len = cb_buf_len(&tb->tok.text);
            if (len == 0) return 1;
            tb_reconstruct_af(tb);
            tb_insert_text(tb, data, len);
            return 1;
        }
        if (tb->tok.type == CB_TOK_COMMENT) {
            tb_insert_comment(tb, tb_current(tb));
            return 1;
        }
        if (tb->tok.type == CB_TOK_DOCTYPE) return 1;
        if (tb->tok.type == CB_TOK_EOF) return 1;
        if (tb->tok.type == CB_TOK_CDATA) {
            tb_insert_text(tb, cb_buf_data(&tb->tok.text), cb_buf_len(&tb->tok.text));
            return 1;
        }
        if (tb->tok.type == CB_TOK_START) {
            const char *tag = cb_buf_data(&tb->tok.name);
            if (strcmp(tag, "html") == 0) {
                tb_merge_attrs(tb, tb->html);
                return 1;
            }
            if (strcmp(tag, "head") == 0) return 1;
            if (strcmp(tag, "base") == 0 || strcmp(tag, "basefont") == 0 ||
                strcmp(tag, "bgsound") == 0 || strcmp(tag, "link") == 0 ||
                strcmp(tag, "meta") == 0) {
                tb_insert_element(tb, tag, 1, 0);
                return 1;
            }
            if (strcmp(tag, "title") == 0 || strcmp(tag, "style") == 0 ||
                strcmp(tag, "script") == 0 || strcmp(tag, "noframes") == 0 ||
                strcmp(tag, "template") == 0) {
                tb_insert_element(tb, tag, 1, 1);
                return 1;
            }
            if (strcmp(tag, "body") == 0) {
                tb_merge_attrs(tb, tb->body);
                return 1;
            }
            if (strcmp(tag, "frameset") == 0) return 1;
            if (strcmp(tag, "caption") == 0 || strcmp(tag, "col") == 0 ||
                strcmp(tag, "colgroup") == 0 || strcmp(tag, "frame") == 0 ||
                strcmp(tag, "tbody") == 0 || strcmp(tag, "td") == 0 ||
                strcmp(tag, "tfoot") == 0 || strcmp(tag, "th") == 0 ||
                strcmp(tag, "thead") == 0 || strcmp(tag, "tr") == 0) {
                return 1;
            }
            if (tb_is_block_start(tag)) {
                tb_close_p(tb);
                tb_insert_element(tb, tag, 1, 1);
                return 1;
            }
            if (tb_is_heading(tag)) {
                tb_close_p(tb);
                if (tb_current(tb) != CB_NODE_NONE && tb_is_heading(tb_tag(tb, tb_current(tb)))) {
                    tb_pop_open(tb);
                }
                tb_insert_element(tb, tag, 1, 1);
                return 1;
            }
            if (strcmp(tag, "pre") == 0 || strcmp(tag, "listing") == 0) {
                tb_close_p(tb);
                tb_insert_element(tb, tag, 1, 1);
                tb->skip_lf = 1;
                return 1;
            }
            if (strcmp(tag, "form") == 0) {
                if (tb->form != CB_NODE_NONE && !tb_has_open(tb, "template")) return 1;
                tb_close_p(tb);
                {
                    uint32_t f = tb_insert_element(tb, "form", 1, 1);
                    if (tb->form == CB_NODE_NONE) tb->form = f;
                }
                return 1;
            }
            if (strcmp(tag, "li") == 0) {
                tb_close_list_item(tb, "li");
                tb_close_p(tb);
                tb_insert_element(tb, "li", 1, 1);
                return 1;
            }
            if (strcmp(tag, "dd") == 0 || strcmp(tag, "dt") == 0) {
                tb_close_list_item(tb, "dd");
                tb_close_list_item(tb, "dt");
                tb_close_p(tb);
                tb_insert_element(tb, tag, 1, 1);
                return 1;
            }
            if (strcmp(tag, "button") == 0) {
                if (tb_find_in_scope(tb, "button", 1) >= 0) {
                    tb_implied_end_tags(tb, NULL);
                    {
                        int idx = tb_find_in_scope(tb, "button", 1);
                        if (idx >= 0) tb_pop_to(tb, idx);
                    }
                }
                tb_insert_element(tb, "button", 1, 1);
                return 1;
            }
            if (strcmp(tag, "a") == 0) {
                int idx = tb_find_in_scope(tb, "a", 1);
                if (idx >= 0) {
                    uint32_t old_a = tb->open[idx];
                    tb_implied_end_tags(tb, NULL);
                    tb_pop_to(tb, idx);
                    tb_af_remove(tb, old_a);
                }
                {
                    uint32_t a = tb_insert_element(tb, "a", 1, 1);
                    tb_af_push(tb, a);
                }
                return 1;
            }
            if (tb_is_formatting(tag)) {
                uint32_t f = tb_insert_element(tb, tag, 1, 1);
                tb_af_push(tb, f);
                return 1;
            }
            if (strcmp(tag, "table") == 0) {
                tb_close_p(tb);
                tb_insert_element(tb, "table", 1, 1);
                tb->mode = M_IN_TABLE;
                return 1;
            }
            if (strcmp(tag, "area") == 0 || strcmp(tag, "br") == 0 ||
                strcmp(tag, "embed") == 0 || strcmp(tag, "img") == 0 ||
                strcmp(tag, "keygen") == 0 || strcmp(tag, "wbr") == 0 ||
                strcmp(tag, "input") == 0 || strcmp(tag, "param") == 0 ||
                strcmp(tag, "source") == 0 || strcmp(tag, "track") == 0) {
                tb_insert_element(tb, tag, 1, 0);
                return 1;
            }
            if (strcmp(tag, "image") == 0) {
                tb_insert_element(tb, "img", 1, 0);
                return 1;
            }
            if (strcmp(tag, "hr") == 0) {
                tb_close_p(tb);
                tb_insert_element(tb, "hr", 1, 0);
                return 1;
            }
            if (strcmp(tag, "textarea") == 0) {
                tb_insert_element(tb, "textarea", 1, 1);
                tb->skip_lf = 1;
                return 1;
            }
            if (strcmp(tag, "xmp") == 0) {
                tb_close_p(tb);
                tb_insert_element(tb, "xmp", 1, 1);
                return 1;
            }
            if (strcmp(tag, "iframe") == 0 || strcmp(tag, "noembed") == 0 ||
                strcmp(tag, "noscript") == 0) {
                tb_insert_element(tb, tag, 1, 1);
                return 1;
            }
            if (strcmp(tag, "select") == 0) {
                tb_insert_element(tb, "select", 1, 1);
                tb->mode = M_IN_SELECT;
                return 1;
            }
            if (strcmp(tag, "option") == 0) {
                if (tb_current(tb) != CB_NODE_NONE &&
                    strcmp(tb_tag(tb, tb_current(tb)), "option") == 0) {
                    tb_pop_open(tb);
                }
                tb_insert_element(tb, "option", 1, 1);
                return 1;
            }
            if (strcmp(tag, "optgroup") == 0) {
                if (tb_current(tb) != CB_NODE_NONE &&
                    strcmp(tb_tag(tb, tb_current(tb)), "option") == 0) {
                    tb_pop_open(tb);
                }
                if (tb_current(tb) != CB_NODE_NONE &&
                    strcmp(tb_tag(tb, tb_current(tb)), "optgroup") == 0) {
                    tb_pop_open(tb);
                }
                tb_insert_element(tb, "optgroup", 1, 1);
                return 1;
            }
            if (strcmp(tag, "rb") == 0 || strcmp(tag, "rtc") == 0) {
                if (tb_find_in_scope(tb, "ruby", 0) >= 0) tb_implied_end_tags(tb, NULL);
                tb_insert_element(tb, tag, 1, 1);
                return 1;
            }
            if (strcmp(tag, "rp") == 0 || strcmp(tag, "rt") == 0) {
                if (tb_find_in_scope(tb, "ruby", 0) >= 0) tb_implied_end_tags(tb, "rtc");
                tb_insert_element(tb, tag, 1, 1);
                return 1;
            }
            if (strcmp(tag, "plaintext") == 0) {
                tb_close_p(tb);
                tb_insert_element(tb, tag, 1, 1);
                return 1;
            }
            if (strcmp(tag, "marquee") == 0 || strcmp(tag, "object") == 0 ||
                strcmp(tag, "applet") == 0) {
                tb_insert_element(tb, tag, 1, 1);
                return 1;
            }
            /* Default: any other start tag. */
            tb_reconstruct_af(tb);
            tb_insert_element(tb, tag, 1, 1);
            return 1;
        }
        if (tb->tok.type == CB_TOK_END) {
            const char *tag = cb_buf_data(&tb->tok.name);
            if (strcmp(tag, "body") == 0) {
                if (tb_has_open(tb, "body")) tb->mode = M_AFTER_BODY;
                return 1;
            }
            if (strcmp(tag, "html") == 0) {
                if (tb_has_open(tb, "body")) tb->mode = M_AFTER_BODY;
                return 0;
            }
            if (strcmp(tag, "p") == 0) {
                int idx = tb_find_in_scope(tb, "p", 1);
                if (idx < 0) {
                    tb_insert_element(tb, "p", 0, 1);
                    idx = tb_find_in_scope(tb, "p", 1);
                }
                if (idx >= 0) {
                    tb_implied_end_tags(tb, "p");
                    tb_pop_to(tb, idx);
                }
                return 1;
            }
            if (strcmp(tag, "li") == 0) {
                int idx = tb_find_in_scope(tb, "li", 2);
                if (idx >= 0) {
                    tb_implied_end_tags(tb, "li");
                    tb_pop_to(tb, idx);
                }
                return 1;
            }
            if (strcmp(tag, "dd") == 0 || strcmp(tag, "dt") == 0) {
                int idx = tb_find_in_scope(tb, tag, 0);
                if (idx >= 0) {
                    tb_implied_end_tags(tb, tag);
                    tb_pop_to(tb, idx);
                }
                return 1;
            }
            if (tb_is_heading(tag)) {
                int i;
                int idx = -1;
                for (i = (int)tb->open_len - 1; i >= 0; i--) {
                    if (tb_is_heading(tb_tag(tb, tb->open[i]))) {
                        idx = i;
                        break;
                    }
                    if (strcmp(tb_tag(tb, tb->open[i]), "html") == 0 ||
                        strcmp(tb_tag(tb, tb->open[i]), "body") == 0) {
                        break;
                    }
                }
                if (idx >= 0) {
                    tb_implied_end_tags(tb, NULL);
                    tb_pop_to(tb, idx);
                }
                return 1;
            }
            if (strcmp(tag, "br") == 0) {
                tb_insert_element(tb, "br", 0, 0);
                return 1;
            }
            if (strcmp(tag, "template") == 0) {
                tb_generate_implied_and_pop(tb, "template");
                return 1;
            }
            if (tb_is_block_start(tag) || strcmp(tag, "button") == 0 ||
                strcmp(tag, "listing") == 0 || strcmp(tag, "pre") == 0) {
                int idx = tb_find_in_scope(tb, tag, 0);
                if (idx >= 0) {
                    tb_implied_end_tags(tb, tag);
                    tb_pop_to(tb, idx);
                }
                return 1;
            }
            if (tb_is_formatting(tag)) {
                tb_adoption_agency(tb, tag);
                return 1;
            }
            /* Any other end tag: walk the stack for a match. */
            {
                int i;
                for (i = (int)tb->open_len - 1; i >= 0; i--) {
                    const char *t = tb_tag(tb, tb->open[i]);
                    if (strcmp(t, tag) == 0) {
                        tb_implied_end_tags(tb, tag);
                        tb_pop_to(tb, i);
                        return 1;
                    }
                    if (tb_is_special(t)) return 1;
                }
                return 1;
            }
        }
        return 1;
    }
}

/* ------------------------------------------------------------------ */
/* Full-document modes                                                 */
/* ------------------------------------------------------------------ */

static int tb_after_body(Tb *tb) {
    int guard = 0;
    while (guard++ < 8) {
        if (tb->tok.type == CB_TOK_TEXT) {
            const char *data = cb_buf_data(&tb->tok.text);
            size_t len = cb_buf_len(&tb->tok.text);
            if (tb_text_is_ws(data, len)) {
                return tb_in_body(tb);
            }
            tb->mode = M_IN_BODY;
            return 0;
        }
        if (tb->tok.type == CB_TOK_COMMENT) {
            uint32_t target = tb->html != CB_NODE_NONE ? tb->html : tb_current(tb);
            tb_insert_comment(tb, target);
            return 1;
        }
        if (tb->tok.type == CB_TOK_DOCTYPE) return 1;
        if (tb->tok.type == CB_TOK_EOF) return 1;
        if (tb->tok.type == CB_TOK_START) {
            const char *tag = cb_buf_data(&tb->tok.name);
            if (strcmp(tag, "html") == 0) {
                return tb_in_body(tb);
            }
            tb->mode = M_IN_BODY;
            return 0;
        }
        if (tb->tok.type == CB_TOK_END) {
            const char *tag = cb_buf_data(&tb->tok.name);
            if (strcmp(tag, "html") == 0) {
                tb->mode = M_AFTER_AFTER_BODY;
                return 1;
            }
            tb->mode = M_IN_BODY;
            return 0;
        }
        return 1;
    }
}

static int tb_after_after_body(Tb *tb) {
    int guard = 0;
    while (guard++ < 8) {
        if (tb->tok.type == CB_TOK_COMMENT) {
            tb_insert_comment(tb, tb->dom->root);
            return 1;
        }
        if (tb->tok.type == CB_TOK_DOCTYPE) return 1;
        if (tb->tok.type == CB_TOK_EOF) return 1;
        if (tb->tok.type == CB_TOK_TEXT) {
            const char *data = cb_buf_data(&tb->tok.text);
            size_t len = cb_buf_len(&tb->tok.text);
            if (tb_text_is_ws(data, len)) {
                return tb_in_body(tb);
            }
            tb->mode = M_IN_BODY;
            return 0;
        }
        if (tb->tok.type == CB_TOK_START) {
            const char *tag = cb_buf_data(&tb->tok.name);
            if (strcmp(tag, "html") == 0) {
                return tb_in_body(tb);
            }
            tb->mode = M_IN_BODY;
            return 0;
        }
        tb->mode = M_IN_BODY;
        return 0;
    }
}

static void tb_process(Tb *tb) {
    int guard = 0;
    while (guard++ < 32) {
        int before = tb->mode;
        switch (tb->mode) {
            case M_INITIAL:
                if (tb->tok.type == CB_TOK_COMMENT) {
                    tb_insert_comment(tb, tb->dom->root);
                    return;
                }
                if (tb->tok.type == CB_TOK_DOCTYPE) {
                    tb_insert_doctype(tb);
                    tb->mode = M_BEFORE_HTML;
                    return;
                }
                if (tb->tok.type == CB_TOK_TEXT) {
                    const char *data = cb_buf_data(&tb->tok.text);
                    size_t len = cb_buf_len(&tb->tok.text);
                    if (tb_text_is_ws(data, len)) return;
                }
                tb->mode = M_BEFORE_HTML;
                break;
            case M_BEFORE_HTML:
                if (tb->tok.type == CB_TOK_DOCTYPE) return;
                if (tb->tok.type == CB_TOK_COMMENT) {
                    tb_insert_comment(tb, tb->dom->root);
                    return;
                }
                if (tb->tok.type == CB_TOK_TEXT) {
                    const char *data = cb_buf_data(&tb->tok.text);
                    size_t len = cb_buf_len(&tb->tok.text);
                    if (tb_text_is_ws(data, len)) return;
                }
                if (tb->tok.type == CB_TOK_START &&
                    strcmp(cb_buf_data(&tb->tok.name), "html") == 0) {
                    uint32_t html = tb_insert_element(tb, "html", 1, 1);
                    tb->html = html;
                    tb->mode = M_BEFORE_HEAD;
                    return;
                }
                if (tb->tok.type == CB_TOK_END) {
                    const char *tag = cb_buf_data(&tb->tok.name);
                    if (strcmp(tag, "head") != 0 && strcmp(tag, "body") != 0 &&
                        strcmp(tag, "html") != 0 && strcmp(tag, "br") != 0) {
                        return;
                    }
                }
                {
                    uint32_t html = tb_insert_element(tb, "html", 0, 1);
                    tb->html = html;
                    tb->mode = M_BEFORE_HEAD;
                }
                break;
            case M_BEFORE_HEAD:
                if (tb->tok.type == CB_TOK_TEXT) {
                    const char *data = cb_buf_data(&tb->tok.text);
                    size_t len = cb_buf_len(&tb->tok.text);
                    if (tb_text_is_ws(data, len)) return;
                }
                if (tb->tok.type == CB_TOK_COMMENT) {
                    tb_insert_comment(tb, tb_current(tb));
                    return;
                }
                if (tb->tok.type == CB_TOK_DOCTYPE) return;
                if (tb->tok.type == CB_TOK_START &&
                    strcmp(cb_buf_data(&tb->tok.name), "html") == 0) {
                    tb_in_body(tb);
                    return;
                }
                if (tb->tok.type == CB_TOK_START &&
                    strcmp(cb_buf_data(&tb->tok.name), "head") == 0) {
                    uint32_t head = tb_insert_element(tb, "head", 1, 1);
                    tb->head = head;
                    tb->mode = M_IN_HEAD;
                    return;
                }
                if (tb->tok.type == CB_TOK_END) {
                    const char *tag = cb_buf_data(&tb->tok.name);
                    if (strcmp(tag, "head") != 0 && strcmp(tag, "body") != 0 &&
                        strcmp(tag, "html") != 0 && strcmp(tag, "br") != 0) {
                        return;
                    }
                }
                {
                    uint32_t head = tb_insert_element(tb, "head", 0, 1);
                    tb->head = head;
                    tb->mode = M_IN_HEAD;
                }
                break;
            case M_IN_HEAD:
                if (tb_in_head(tb)) return;
                continue;
            case M_AFTER_HEAD:
                if (tb_after_head(tb)) return;
                continue;
            case M_IN_BODY:
                if (tb_in_body(tb)) return;
                continue;
            case M_IN_TABLE:
                if (tb_in_table(tb)) return;
                continue;
            case M_IN_TABLE_BODY:
                if (tb_in_table_body(tb)) return;
                continue;
            case M_IN_ROW:
                if (tb_in_row(tb)) return;
                continue;
            case M_IN_CELL:
                if (tb_in_cell(tb)) return;
                continue;
            case M_IN_CAPTION:
                if (tb_in_caption(tb)) return;
                continue;
            case M_IN_COLGROUP:
                if (tb_in_colgroup(tb)) return;
                continue;
            case M_IN_SELECT:
                if (tb_in_select(tb)) return;
                continue;
            case M_AFTER_BODY:
                if (tb_after_body(tb)) return;
                continue;
            case M_AFTER_AFTER_BODY:
                if (tb_after_after_body(tb)) return;
                continue;
            case M_IN_FRAMESET:
                if (tb->tok.type == CB_TOK_EOF) return;
                if (tb->tok.type == CB_TOK_TEXT) {
                    tb_insert_text(tb, cb_buf_data(&tb->tok.text), cb_buf_len(&tb->tok.text));
                    return;
                }
                if (tb->tok.type == CB_TOK_COMMENT) {
                    tb_insert_comment(tb, tb_current(tb));
                    return;
                }
                if (tb->tok.type == CB_TOK_START) {
                    const char *tag = cb_buf_data(&tb->tok.name);
                    if (strcmp(tag, "frame") == 0) {
                        tb_insert_element(tb, "frame", 1, 0);
                        return;
                    }
                    if (strcmp(tag, "frameset") == 0) {
                        tb_insert_element(tb, "frameset", 1, 1);
                        return;
                    }
                    if (strcmp(tag, "noframes") == 0) {
                        tb_insert_element(tb, tag, 1, 1);
                        return;
                    }
                }
                if (tb->tok.type == CB_TOK_END &&
                    strcmp(cb_buf_data(&tb->tok.name), "frameset") == 0) {
                    tb_pop_open(tb);
                    tb->mode = M_AFTER_BODY;
                }
                return;
            default:
                tb->mode = M_IN_BODY;
                break;
        }
        if (tb->mode == before) return;
    }
}

/* ------------------------------------------------------------------ */
/* Entry points                                                        */
/* ------------------------------------------------------------------ */

static uint32_t tb_for_context_mode(const char *tag) {
    if (strcmp(tag, "table") == 0) return M_IN_TABLE;
    if (strcmp(tag, "tbody") == 0 || strcmp(tag, "thead") == 0 || strcmp(tag, "tfoot") == 0) {
        return M_IN_TABLE_BODY;
    }
    if (strcmp(tag, "tr") == 0) return M_IN_ROW;
    if (strcmp(tag, "td") == 0 || strcmp(tag, "th") == 0) return M_IN_CELL;
    if (strcmp(tag, "caption") == 0) return M_IN_CAPTION;
    if (strcmp(tag, "colgroup") == 0) return M_IN_COLGROUP;
    if (strcmp(tag, "select") == 0) return M_IN_SELECT;
    return M_IN_BODY;
}

int cb_html_tree_parse(CbDom *dom, const char *utf8, size_t len, const CbHtmlOpts *opts,
                       uint32_t fragment_context, int fragment_mode) {
    Tb tb;
    uint32_t max_depth = 512;
    int scripting = 0;
    int guard;
    memset(&tb, 0, sizeof(tb));
    tb.dom = dom;
    tb.fragment = fragment_mode ? 1 : 0;
    if (opts) {
        if (opts->max_depth > 0) max_depth = (uint32_t)opts->max_depth;
        scripting = opts->scripting ? 1 : 0;
        tb.drop_doctype = opts->drop_doctype ? 1 : 0;
    }
    tb.max_depth = max_depth;
    tb.scripting = scripting;
    tb.form = CB_NODE_NONE;
    cb_tokenizer_init(&tb.tk, utf8, len, scripting);
    cb_token_init(&tb.tok);

    if (fragment_mode) {
        const char *ctx_tag = "body";
        uint32_t ctx = CB_NODE_NONE;
        if (fragment_context != CB_NODE_NONE &&
            fragment_context < dom->node_count &&
            dom->nodes[fragment_context].type == CB_NT_ELEMENT) {
            ctx = fragment_context;
            ctx_tag = cb_dom_tag(dom, fragment_context);
        }
        tb.root = cb_dom_new_element(dom, "html");
        if (tb.root == CB_NODE_NONE) {
            cb_token_drop(&tb.tok);
            cb_tokenizer_drop(&tb.tk);
            return -1;
        }
        tb.html = tb.root;
        tb_push_open(&tb, tb.root);
        tb.fragment_target = (ctx != CB_NODE_NONE) ? ctx : dom->root;
        tb.mode = tb_for_context_mode(ctx_tag);
        if (strcmp(ctx_tag, "plaintext") == 0) {
            cb_tokenizer_force_state(&tb.tk, "plaintext", 0);
            tb.tk.state = 3;
        } else if (cb_html_is_rcdata_tag(ctx_tag)) {
            cb_tokenizer_force_state(&tb.tk, ctx_tag, 1);
        } else if (cb_html_is_rawtext_tag(ctx_tag)) {
            if (strcmp(ctx_tag, "noscript") == 0) {
                if (scripting) cb_tokenizer_force_state(&tb.tk, ctx_tag, 0);
            } else {
                cb_tokenizer_force_state(&tb.tk, ctx_tag, 0);
            }
        }
    } else {
        tb.mode = M_INITIAL;
        dom->parsing = 1;
    }

    guard = 0;
    while (guard++ < 20000000) {
        if (cb_tokenizer_next(&tb.tk, &tb.tok)) {
            if (tb.tok.type == CB_TOK_EOF) break;
            tb_process(&tb);
        } else {
            tb.tok.type = CB_TOK_EOF;
            cb_buf_clear(&tb.tok.name);
            cb_buf_clear(&tb.tok.text);
            tb_process(&tb);
            break;
        }
        if (tb.failed) break;
    }

    if (fragment_mode) {
        uint32_t target = tb.fragment_target;
        uint32_t child = cb_dom_first_child(dom, tb.root);
        while (child != CB_NODE_NONE) {
            uint32_t next = cb_dom_next_sibling(dom, child);
            cb_dom_append_child(dom, target, child);
            child = next;
        }
    }
    dom->parsing = 0;
    if (tb.open) free(tb.open);
    if (tb.af) free(tb.af);
    cb_token_drop(&tb.tok);
    cb_tokenizer_drop(&tb.tk);
    return tb.failed ? -1 : 0;
}

/* ------------------------------------------------------------------ */
/* Public entry points (cb_html.hp)                                    */
/* ------------------------------------------------------------------ */

void cb_html_opts_init(CbHtmlOpts *opts) {
    if (!opts) return;
    opts->scripting = 0;
    opts->encoding = NULL;
    opts->base_url = NULL;
    opts->drop_doctype = 0;
    opts->max_depth = 0;
}

int cb_html_parse(CbDom *dom, const char *bytes, size_t len, const CbHtmlOpts *opts) {
    CbBuf decoded;
    const char *enc;
    int rc;
    if (!dom) return -1;
    if (!bytes) {
        bytes = "";
        len = 0;
    }
    cb_dom_clear(dom);
    dom->source_url = NULL;
    if (opts && opts->base_url) dom->source_url = opts->base_url;
    if (opts && opts->encoding) {
        enc = cb_html_encoding_canonical(opts->encoding);
        if (!enc) return -1;
    } else {
        enc = cb_html_sniff_encoding(bytes, len);
    }
    cb_buf_init(&decoded);
    if (cb_html_decode(bytes, len, enc, &decoded) != 0) {
        cb_buf_drop(&decoded);
        return -1;
    }
    rc = cb_html_tree_parse(dom, cb_buf_data(&decoded), cb_buf_len(&decoded), opts, CB_NODE_NONE, 0);
    cb_buf_drop(&decoded);
    return rc;
}

int cb_html_parse_fragment(CbDom *dom, uint32_t context, const char *bytes, size_t len,
                           const CbHtmlOpts *opts) {
    CbBuf decoded;
    const char *enc;
    int rc;
    if (!dom) return -1;
    if (!bytes) {
        bytes = "";
        len = 0;
    }
    if (opts && opts->encoding) {
        enc = cb_html_encoding_canonical(opts->encoding);
        if (!enc) return -1;
    } else {
        enc = cb_html_sniff_encoding(bytes, len);
    }
    cb_buf_init(&decoded);
    if (cb_html_decode(bytes, len, enc, &decoded) != 0) {
        cb_buf_drop(&decoded);
        return -1;
    }
    rc = cb_html_tree_parse(dom, cb_buf_data(&decoded), cb_buf_len(&decoded), opts, context, 1);
    cb_buf_drop(&decoded);
    return rc;
}
