/* fc_html_tree.cp — WHATWG §13.2.6 tree construction (insertion modes).
 *
 * Implements the insertion-mode state machine over the fc_dom arena:
 * implicit html/head/body, auto-closing (p, li, dd/dt, option, table cells),
 * rawtext/RCDATA switching for script/style/title/textarea, table insertion
 * with implicit tbody/tr, foster parenting, active formatting elements with
 * reconstruction and the adoption agency algorithm, fragment parsing for
 * innerHTML, and foreign-element tolerant insertion for svg/math.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "fc_html_internal.hp"

enum {
    M_INITIAL = 0,
    M_BEFORE_HTML,
    M_BEFORE_HEAD,
    M_IN_HEAD,
    M_IN_HEAD_NOSCRIPT,
    M_AFTER_HEAD,
    M_IN_BODY,
    M_TEXT,
    M_IN_TABLE,
    M_IN_CAPTION,
    M_IN_COLUMN_GROUP,
    M_IN_TABLE_BODY,
    M_IN_ROW,
    M_IN_CELL,
    M_IN_SELECT,
    M_IN_SELECT_IN_TABLE,
    M_IN_TEMPLATE,
    M_AFTER_BODY,
    M_IN_FRAMESET,
    M_AFTER_FRAMESET,
    M_AFTER_AFTER_BODY,
    M_AFTER_AFTER_FRAMESET
};

typedef struct fc_tb {
    fc_document *doc;
    fc_html_tok tok;
    fc_node_id *stack;
    uint32_t stack_len;
    uint32_t stack_cap;
    fc_node_id *fmt;
    uint32_t fmt_len;
    uint32_t fmt_cap;
    fc_node_id head;
    fc_node_id form;
    fc_node_id root;
    fc_node_id override_target;
    int mode;
    int original_mode;
    int fragment;
    int frameset_ok;
    int foster;
    int has_err;
    uint32_t err_line;
    uint32_t err_col;
    const char *err_msg;
} fc_tb;

static int tb_is_ws_byte(unsigned char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

static int tb_text_all_ws(const char *s, uint32_t len) {
    uint32_t i;
    for (i = 0u; i < len; i++) {
        if (!tb_is_ws_byte((unsigned char)s[i]))
            return 0;
    }
    return 1;
}

static int tb_is_special_tag(const char *t) {
    static const char *special[] = {
        "address", "applet", "area", "article", "aside", "base", "basefont", "bgsound",
        "blockquote", "body", "br", "button", "caption", "center", "col", "colgroup",
        "dd", "details", "dir", "div", "dl", "dt", "embed", "fieldset", "figcaption",
        "figure", "footer", "form", "frame", "frameset", "h1", "h2", "h3", "h4", "h5",
        "h6", "head", "header", "hgroup", "hr", "html", "iframe", "img", "input",
        "keygen", "li", "link", "listing", "main", "marquee", "menu", "meta", "nav",
        "noembed", "noframes", "noscript", "object", "ol", "p", "param", "plaintext",
        "pre", "script", "search", "section", "select", "source", "style", "summary",
        "table", "tbody", "td", "template", "textarea", "tfoot", "th", "thead",
        "title", "tr", "track", "ul", "wbr", "xmp", (const char *)0
    };
    int i;
    for (i = 0; special[i] != (const char *)0; i++) {
        if (strcmp(special[i], t) == 0)
            return 1;
    }
    return 0;
}

static int tb_is_void_tag(const char *t) {
    static const char *voids[] = {
        "area", "base", "basefont", "bgsound", "br", "col", "embed", "frame", "hr",
        "img", "input", "keygen", "link", "meta", "param", "source", "track", "wbr",
        (const char *)0
    };
    int i;
    for (i = 0; voids[i] != (const char *)0; i++) {
        if (strcmp(voids[i], t) == 0)
            return 1;
    }
    return 0;
}

static int tb_is_implied_end(const char *t) {
    return strcmp(t, "dd") == 0 || strcmp(t, "dt") == 0 || strcmp(t, "li") == 0 ||
           strcmp(t, "optgroup") == 0 || strcmp(t, "option") == 0 || strcmp(t, "p") == 0 ||
           strcmp(t, "rb") == 0 || strcmp(t, "rp") == 0 || strcmp(t, "rt") == 0 ||
           strcmp(t, "rtc") == 0;
}

static int tb_is_formatting_tag(const char *t) {
    return strcmp(t, "a") == 0 || strcmp(t, "b") == 0 || strcmp(t, "big") == 0 ||
           strcmp(t, "code") == 0 || strcmp(t, "em") == 0 || strcmp(t, "font") == 0 ||
           strcmp(t, "i") == 0 || strcmp(t, "nobr") == 0 || strcmp(t, "s") == 0 ||
           strcmp(t, "small") == 0 || strcmp(t, "strike") == 0 || strcmp(t, "strong") == 0 ||
           strcmp(t, "tt") == 0 || strcmp(t, "u") == 0;
}

static int tb_is_heading(const char *t) {
    return t[0] == 'h' && t[1] >= '1' && t[1] <= '6' && t[2] == '\0';
}

static int tb_is_block_start(const char *t) {
    static const char *blocks[] = {
        "address", "article", "aside", "blockquote", "center", "details", "dialog",
        "dir", "div", "dl", "fieldset", "figcaption", "figure", "footer", "header",
        "hgroup", "main", "menu", "nav", "ol", "p", "search", "section", "summary",
        "ul", (const char *)0
    };
    int i;
    for (i = 0; blocks[i] != (const char *)0; i++) {
        if (strcmp(blocks[i], t) == 0)
            return 1;
    }
    return 0;
}

static int tb_is_scope_boundary(const char *t, int scope_kind) {
    if (scope_kind == 3)
        return strcmp(t, "html") == 0 || strcmp(t, "table") == 0 || strcmp(t, "template") == 0;
    if (strcmp(t, "applet") == 0 || strcmp(t, "caption") == 0 || strcmp(t, "html") == 0 ||
        strcmp(t, "table") == 0 || strcmp(t, "td") == 0 || strcmp(t, "th") == 0 ||
        strcmp(t, "marquee") == 0 || strcmp(t, "object") == 0 || strcmp(t, "template") == 0)
        return 1;
    if (scope_kind == 1 && strcmp(t, "button") == 0)
        return 1;
    if (scope_kind == 2 && (strcmp(t, "ol") == 0 || strcmp(t, "ul") == 0))
        return 1;
    return 0;
}

static const char *tb_tag(fc_tb *tb, fc_node_id id) {
    return fc_dom_tag(tb->doc, id);
}

static int tb_in_foreign(fc_tb *tb) {
    uint32_t i;
    for (i = tb->stack_len; i > 0u; i--) {
        const char *t = tb_tag(tb, tb->stack[i - 1u]);
        if (t != (const char *)0 && (strcmp(t, "svg") == 0 || strcmp(t, "math") == 0))
            return 1;
    }
    return 0;
}

static int tb_is_tag(fc_tb *tb, fc_node_id id, const char *tag) {
    const fc_node *n;
    if (id == FC_NONE_ID)
        return 0;
    n = fc_dom_node(tb->doc, id);
    if (n == (const fc_node *)0 || n->kind != FC_NODE_ELEMENT)
        return 0;
    return strcmp(fc_dom_tag(tb->doc, id), tag) == 0;
}

static void tb_parse_error(fc_tb *tb, const char *msg) {
    if (!tb->has_err) {
        tb->has_err = 1;
        tb->err_msg = msg;
        tb->err_line = 1u;
        tb->err_col = tb->tok.pos;
    }
}

static fc_node_id tb_current(fc_tb *tb) {
    if (tb->stack_len == 0u)
        return FC_NONE_ID;
    return tb->stack[tb->stack_len - 1u];
}

static void tb_push(fc_tb *tb, fc_node_id id) {
    if (tb->stack_len >= tb->stack_cap) {
        uint32_t ncap = tb->stack_cap == 0u ? 32u : tb->stack_cap * 2u;
        fc_node_id *grown = (fc_node_id *)realloc(tb->stack, ncap * sizeof(fc_node_id));
        if (grown == (fc_node_id *)0)
            return;
        tb->stack = grown;
        tb->stack_cap = ncap;
    }
    tb->stack[tb->stack_len++] = id;
}

static void tb_pop(fc_tb *tb) {
    if (tb->stack_len > 1u)
        tb->stack_len--;
}

static int tb_stack_index(fc_tb *tb, fc_node_id id) {
    uint32_t i;
    for (i = tb->stack_len; i > 0u; i--) {
        if (tb->stack[i - 1u] == id)
            return (int)(i - 1u);
    }
    return -1;
}

static void tb_stack_remove_at(fc_tb *tb, uint32_t idx) {
    if (idx >= tb->stack_len)
        return;
    if (idx + 1u < tb->stack_len)
        memmove(&tb->stack[idx], &tb->stack[idx + 1u], (tb->stack_len - idx - 1u) * sizeof(fc_node_id));
    tb->stack_len--;
}

static void tb_stack_remove_id(fc_tb *tb, fc_node_id id) {
    int idx = tb_stack_index(tb, id);
    if (idx >= 0)
        tb_stack_remove_at(tb, (uint32_t)idx);
}

static void tb_pop_until_id(fc_tb *tb, fc_node_id id) {
    while (tb->stack_len > 0u) {
        fc_node_id top = tb->stack[tb->stack_len - 1u];
        tb->stack_len--;
        if (top == id)
            break;
    }
    if (tb->stack_len == 0u)
        tb->stack_len = 1u;
}

static void tb_pop_until_tag(fc_tb *tb, const char *tag) {
    while (tb->stack_len > 1u) {
        const char *t = tb_tag(tb, tb_current(tb));
        tb->stack_len--;
        if (strcmp(t, tag) == 0)
            break;
    }
}

/* Return the node id of the first element with this tag in scope, or NONE. */
static fc_node_id tb_find_in_scope(fc_tb *tb, const char *tag, int scope_kind) {
    uint32_t i;
    for (i = tb->stack_len; i > 0u; i--) {
        fc_node_id id = tb->stack[i - 1u];
        const char *t = tb_tag(tb, id);
        if (strcmp(t, tag) == 0)
            return id;
        if (tb_is_scope_boundary(t, scope_kind))
            return FC_NONE_ID;
    }
    return FC_NONE_ID;
}

static int tb_in_scope(fc_tb *tb, const char *tag) {
    return tb_find_in_scope(tb, tag, 0) != FC_NONE_ID;
}

static int tb_in_select_scope(fc_tb *tb, const char *tag) {
    uint32_t i;
    for (i = tb->stack_len; i > 0u; i--) {
        const char *t = tb_tag(tb, tb->stack[i - 1u]);
        if (strcmp(t, tag) == 0)
            return 1;
        if (strcmp(t, "optgroup") != 0 && strcmp(t, "option") != 0)
            return 0;
    }
    return 0;
}

static void tb_clear_stack_to_table(fc_tb *tb) {
    while (tb->stack_len > 1u) {
        const char *t = tb_tag(tb, tb_current(tb));
        if (strcmp(t, "table") == 0 || strcmp(t, "template") == 0 || strcmp(t, "html") == 0)
            break;
        tb->stack_len--;
    }
}

static void tb_clear_to_table_body(fc_tb *tb) {
    while (tb->stack_len > 1u) {
        const char *t = tb_tag(tb, tb_current(tb));
        if (strcmp(t, "tbody") == 0 || strcmp(t, "tfoot") == 0 || strcmp(t, "thead") == 0 ||
            strcmp(t, "template") == 0 || strcmp(t, "html") == 0)
            break;
        tb->stack_len--;
    }
}

static void tb_clear_to_table_row(fc_tb *tb) {
    while (tb->stack_len > 1u) {
        const char *t = tb_tag(tb, tb_current(tb));
        if (strcmp(t, "tr") == 0 || strcmp(t, "template") == 0 || strcmp(t, "html") == 0)
            break;
        tb->stack_len--;
    }
}

/* ---- insertion ---- */

static void tb_foster_location(fc_tb *tb, fc_node_id *parent_out, fc_node_id *before_out) {
    uint32_t i;
    fc_node_id table = FC_NONE_ID;
    *parent_out = FC_NONE_ID;
    *before_out = FC_NONE_ID;
    for (i = tb->stack_len; i > 0u; i--) {
        if (tb_is_tag(tb, tb->stack[i - 1u], "table")) {
            table = tb->stack[i - 1u];
            break;
        }
    }
    if (table != FC_NONE_ID) {
        const fc_node *tn = fc_dom_node(tb->doc, table);
        if (tn != (const fc_node *)0 && tn->parent != FC_NONE_ID) {
            *parent_out = tn->parent;
            *before_out = table;
            return;
        }
    }
    *parent_out = tb->stack_len > 0u ? tb->stack[0] : FC_NONE_ID;
    *before_out = FC_NONE_ID;
}

static int tb_current_needs_foster(fc_tb *tb) {
    fc_node_id cur = tb_current(tb);
    return tb_is_tag(tb, cur, "table") || tb_is_tag(tb, cur, "tbody") ||
           tb_is_tag(tb, cur, "tfoot") || tb_is_tag(tb, cur, "thead") ||
           tb_is_tag(tb, cur, "tr");
}

static int tb_insert_node(fc_tb *tb, fc_node_id node, int foster) {
    fc_node_id parent = FC_NONE_ID;
    if (tb->override_target != FC_NONE_ID && !foster && !tb->foster) {
        parent = tb->override_target;
        return fc_dom_append(tb->doc, parent, node);
    }
    if ((foster || tb->foster) && tb_current_needs_foster(tb)) {
        fc_node_id before = FC_NONE_ID;
        tb_foster_location(tb, &parent, &before);
        if (parent == FC_NONE_ID)
            parent = tb->stack_len > 0u ? tb->stack[0] : FC_NONE_ID;
        if (before != FC_NONE_ID)
            return fc_dom_insert_before(tb->doc, parent, node, before);
        return fc_dom_append(tb->doc, parent, node);
    }
    parent = tb_current(tb);
    return fc_dom_append(tb->doc, parent, node);
}

static void tb_apply_attrs(fc_tb *tb, fc_node_id node, const fc_html_token *tc) {
    uint32_t i;
    for (i = 0u; i < tc->attr_count; i++) {
        const char *nm = tc->attrs[i].name;
        const char *vl = tc->attrs[i].value;
        if (nm == (const char *)0)
            continue;
        if (vl == (const char *)0)
            vl = "";
        fc_dom_set_attr(tb->doc, node, nm, vl);
    }
}

static void tb_merge_attrs(fc_tb *tb, fc_node_id node, const fc_html_token *tc) {
    uint32_t i;
    if (node == FC_NONE_ID)
        return;
    for (i = 0u; i < tc->attr_count; i++) {
        const char *nm = tc->attrs[i].name;
        const char *vl = tc->attrs[i].value;
        if (nm == (const char *)0)
            continue;
        if (fc_dom_get_attr(tb->doc, node, nm)[0] == '\0')
            fc_dom_set_attr(tb->doc, node, nm, vl == (const char *)0 ? "" : vl);
    }
}

static fc_node_id tb_insert_element(fc_tb *tb, const fc_html_token *tc, int push, int foster) {
    const char *tag = tc->name == (const char *)0 ? "" : tc->name;
    fc_node_id id = fc_dom_create_element(tb->doc, tag);
    if (id == FC_NONE_ID)
        return FC_NONE_ID;
    tb_apply_attrs(tb, id, tc);
    tb_insert_node(tb, id, foster);
    if (push)
        tb_push(tb, id);
    return id;
}

static int tb_insert_text(fc_tb *tb, const char *text, uint32_t len, int foster) {
    fc_node_id parent = FC_NONE_ID;
    fc_node_id last;
    const fc_node *pn;
    if (len == 0u || text == (const char *)0)
        return 0;
    if ((foster || tb->foster) && tb_current_needs_foster(tb)) {
        fc_node_id before = FC_NONE_ID;
        tb_foster_location(tb, &parent, &before);
        if (parent == FC_NONE_ID)
            parent = tb->stack_len > 0u ? tb->stack[0] : FC_NONE_ID;
        if (before != FC_NONE_ID) {
            fc_node_id tn = fc_dom_create_text(tb->doc, text, len);
            return fc_dom_insert_before(tb->doc, parent, tn, before);
        }
        last = FC_NONE_ID;
    } else if (tb->override_target != FC_NONE_ID) {
        parent = tb->override_target;
    } else {
        parent = tb_current(tb);
    }
    if (parent == FC_NONE_ID)
        return -1;
    pn = fc_dom_node(tb->doc, parent);
    if (pn == (const fc_node *)0)
        return -1;
    last = pn->last_child;
    if (last != FC_NONE_ID) {
        const fc_node *ln = fc_dom_node(tb->doc, last);
        if (ln != (const fc_node *)0 && ln->kind == FC_NODE_TEXT)
            return fc_dom_append_text(tb->doc, last, text, len);
    }
    {
        fc_node_id tn = fc_dom_create_text(tb->doc, text, len);
        if (tn == FC_NONE_ID)
            return -1;
        return fc_dom_append(tb->doc, parent, tn);
    }
}

static void tb_insert_comment(fc_tb *tb, const char *text, uint32_t len) {
    fc_node_id id = fc_dom_create(tb->doc, FC_NODE_COMMENT, 0u);
    if (id == FC_NONE_ID)
        return;
    if (len > 0u && text != (const char *)0)
        fc_dom_set_text(tb->doc, id, text, len);
    tb_insert_node(tb, id, 0);
}

/* ---- formatting list ---- */

static void tb_fmt_push(fc_tb *tb, fc_node_id id) {
    if (tb->fmt_len >= tb->fmt_cap) {
        uint32_t ncap = tb->fmt_cap == 0u ? 16u : tb->fmt_cap * 2u;
        fc_node_id *grown = (fc_node_id *)realloc(tb->fmt, ncap * sizeof(fc_node_id));
        if (grown == (fc_node_id *)0)
            return;
        tb->fmt = grown;
        tb->fmt_cap = ncap;
    }
    tb->fmt[tb->fmt_len++] = id;
}

static void tb_fmt_push_marker(fc_tb *tb) {
    tb_fmt_push(tb, FC_NONE_ID);
}

static void tb_fmt_clear_to_marker(fc_tb *tb) {
    while (tb->fmt_len > 0u) {
        fc_node_id id = tb->fmt[tb->fmt_len - 1u];
        tb->fmt_len--;
        if (id == FC_NONE_ID)
            break;
    }
}

static int tb_fmt_index(fc_tb *tb, fc_node_id id) {
    uint32_t i;
    for (i = tb->fmt_len; i > 0u; i--) {
        if (tb->fmt[i - 1u] == FC_NONE_ID)
            break;
        if (tb->fmt[i - 1u] == id)
            return (int)(i - 1u);
    }
    return -1;
}

static void tb_fmt_remove_at(fc_tb *tb, uint32_t idx) {
    if (idx >= tb->fmt_len)
        return;
    if (idx + 1u < tb->fmt_len)
        memmove(&tb->fmt[idx], &tb->fmt[idx + 1u], (tb->fmt_len - idx - 1u) * sizeof(fc_node_id));
    tb->fmt_len--;
}

static void tb_fmt_insert_at(fc_tb *tb, uint32_t idx, fc_node_id id) {
    if (idx > tb->fmt_len)
        idx = tb->fmt_len;
    if (tb->fmt_len >= tb->fmt_cap) {
        uint32_t ncap = tb->fmt_cap == 0u ? 16u : tb->fmt_cap * 2u;
        fc_node_id *grown = (fc_node_id *)realloc(tb->fmt, ncap * sizeof(fc_node_id));
        if (grown == (fc_node_id *)0)
            return;
        tb->fmt = grown;
        tb->fmt_cap = ncap;
    }
    if (idx < tb->fmt_len)
        memmove(&tb->fmt[idx + 1u], &tb->fmt[idx], (tb->fmt_len - idx) * sizeof(fc_node_id));
    tb->fmt[idx] = id;
    tb->fmt_len++;
}

static void tb_reconstruct_formatting(fc_tb *tb) {
    uint32_t i;
    if (tb->fmt_len == 0u)
        return;
    i = tb->fmt_len;
    if (tb->fmt[i - 1u] == FC_NONE_ID || tb_stack_index(tb, tb->fmt[i - 1u]) >= 0)
        return;
    while (i > 0u) {
        fc_node_id id = tb->fmt[i - 1u];
        if (id == FC_NONE_ID || tb_stack_index(tb, id) >= 0)
            break;
        i--;
    }
    while (i < tb->fmt_len) {
        fc_node_id old_id = tb->fmt[i];
        fc_node_id new_id = fc_dom_clone_element(tb->doc, old_id);
        if (new_id == FC_NONE_ID)
            return;
        tb_insert_node(tb, new_id, 0);
        tb_push(tb, new_id);
        tb->fmt[i] = new_id;
        i++;
    }
}

static void tb_generate_implied_end_tags(fc_tb *tb, const char *except) {
    while (tb->stack_len > 1u) {
        const char *t = tb_tag(tb, tb_current(tb));
        if (!tb_is_implied_end(t))
            break;
        if (except[0] != '\0' && strcmp(t, except) == 0)
            break;
        tb_pop(tb);
    }
}

static void tb_close_p_if_in_button_scope(fc_tb *tb) {
    fc_node_id p = tb_find_in_scope(tb, "p", 1);
    if (p != FC_NONE_ID) {
        tb_generate_implied_end_tags(tb, "p");
        tb_pop_until_id(tb, p);
    }
}

/* Process an end tag that has no special rule: pop to the matching element
 * unless a special element is hit first. */
static void tb_end_other(fc_tb *tb, const char *tag) {
    uint32_t i;
    for (i = tb->stack_len; i > 0u; i--) {
        fc_node_id id = tb->stack[i - 1u];
        const char *t = tb_tag(tb, id);
        if (strcmp(t, tag) == 0) {
            tb_generate_implied_end_tags(tb, tag);
            tb_pop_until_id(tb, id);
            return;
        }
        if (tb_is_special_tag(t))
            return;
    }
}

static void tb_adoption_agency(fc_tb *tb, const char *subject) {
    fc_node_id current = tb_current(tb);
    int outer;
    /* Step 1 */
    if (tb_is_tag(tb, current, subject) && tb_fmt_index(tb, current) < 0) {
        tb_pop(tb);
        return;
    }
    for (outer = 0; outer < 8; outer++) {
        int fi = -1;
        uint32_t i;
        fc_node_id fe;
        int fe_stack;
        int fb_idx = -1;
        fc_node_id common;
        uint32_t bookmark;
        fc_node_id node;
        fc_node_id last_node;
        fc_node_id farthest;
        fc_node_id new_fe;
        int inner = 0;
        for (i = tb->fmt_len; i > 0u; i--) {
            fc_node_id id = tb->fmt[i - 1u];
            if (id == FC_NONE_ID)
                break;
            if (tb_is_tag(tb, id, subject)) {
                fi = (int)(i - 1u);
                break;
            }
        }
        if (fi < 0) {
            tb_end_other(tb, subject);
            return;
        }
        fe = tb->fmt[fi];
        if (tb_stack_index(tb, fe) < 0) {
            tb_fmt_remove_at(tb, (uint32_t)fi);
            return;
        }
        if (!(tb_in_scope(tb, subject)))
            return;
        fe_stack = tb_stack_index(tb, fe);
        for (i = (uint32_t)fe_stack + 1u; i < tb->stack_len; i++) {
            if (tb_is_special_tag(tb_tag(tb, tb->stack[i])))
                fb_idx = (int)i;
        }
        if (fb_idx < 0) {
            fi = tb_fmt_index(tb, fe);
            if (fi >= 0)
                tb_fmt_remove_at(tb, (uint32_t)fi);
            tb_pop_until_id(tb, fe);
            return;
        }
        common = tb->stack[fe_stack - 1];
        bookmark = (uint32_t)fi;
        node = tb->stack[fb_idx];
        last_node = node;
        farthest = node;
        for (;;) {
            int ni;
            int nfi;
            fc_node_id new_node;
            inner++;
            if (inner > 16)
                break;
            ni = tb_stack_index(tb, node);
            if (ni <= 0)
                break;
            node = tb->stack[ni - 1];
            if (node == fe)
                break;
            nfi = tb_fmt_index(tb, node);
            if (nfi < 0) {
                tb_stack_remove_at(tb, (uint32_t)ni);
                continue;
            }
            new_node = fc_dom_clone_element(tb->doc, node);
            if (new_node == FC_NONE_ID)
                break;
            tb->fmt[nfi] = new_node;
            tb->stack[ni] = new_node;
            if (last_node == farthest)
                bookmark = (uint32_t)nfi + 1u;
            fc_dom_remove(tb->doc, last_node);
            fc_dom_append(tb->doc, new_node, last_node);
            last_node = new_node;
            node = new_node;
        }
        /* insert last_node at the appropriate place for common ancestor */
        fc_dom_remove(tb->doc, last_node);
        if (tb_is_tag(tb, common, "table") || tb_is_tag(tb, common, "tbody") ||
            tb_is_tag(tb, common, "tfoot") || tb_is_tag(tb, common, "thead") ||
            tb_is_tag(tb, common, "tr")) {
            fc_node_id parent = FC_NONE_ID;
            fc_node_id before = FC_NONE_ID;
            fc_node_id table = FC_NONE_ID;
            for (i = tb->stack_len; i > 0u; i--) {
                if (tb_is_tag(tb, tb->stack[i - 1u], "table")) {
                    table = tb->stack[i - 1u];
                    break;
                }
            }
            if (table != FC_NONE_ID) {
                const fc_node *tn = fc_dom_node(tb->doc, table);
                if (tn != (const fc_node *)0 && tn->parent != FC_NONE_ID) {
                    parent = tn->parent;
                    before = table;
                }
            }
            if (parent == FC_NONE_ID) {
                parent = common;
                before = FC_NONE_ID;
            }
            if (before != FC_NONE_ID)
                fc_dom_insert_before(tb->doc, parent, last_node, before);
            else
                fc_dom_append(tb->doc, parent, last_node);
        } else {
            fc_dom_append(tb->doc, common, last_node);
        }
        new_fe = fc_dom_clone_element(tb->doc, fe);
        if (new_fe == FC_NONE_ID)
            return;
        for (;;) {
            const fc_node *fen = fc_dom_node(tb->doc, fe);
            fc_node_id child;
            if (fen == (const fc_node *)0)
                break;
            child = fen->first_child;
            if (child == FC_NONE_ID)
                break;
            fc_dom_remove(tb->doc, child);
            fc_dom_append(tb->doc, new_fe, child);
        }
        fc_dom_append(tb->doc, last_node, new_fe);
        fi = tb_fmt_index(tb, fe);
        if (fi >= 0)
            tb_fmt_remove_at(tb, (uint32_t)fi);
        if (bookmark > tb->fmt_len)
            bookmark = tb->fmt_len;
        tb_fmt_insert_at(tb, bookmark, new_fe);
        fe_stack = tb_stack_index(tb, fe);
        if (fe_stack >= 0)
            tb->stack[fe_stack] = new_fe;
        else
            tb_push(tb, new_fe);
    }
}

static void tb_reset_insertion_mode(fc_tb *tb) {
    uint32_t i;
    for (i = tb->stack_len; i > 0u; i--) {
        const char *t = tb_tag(tb, tb->stack[i - 1u]);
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
            tb->mode = M_IN_COLUMN_GROUP;
            return;
        }
        if (strcmp(t, "table") == 0) {
            tb->mode = M_IN_TABLE;
            return;
        }
        if (strcmp(t, "template") == 0) {
            tb->mode = M_IN_TEMPLATE;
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
            tb->mode = tb->head == FC_NONE_ID ? M_BEFORE_HEAD : M_AFTER_HEAD;
            return;
        }
    }
    tb->mode = M_IN_BODY;
}

static void tb_enter_text_mode(fc_tb *tb, int content_model) {
    tb->original_mode = tb->mode;
    tb->mode = M_TEXT;
    fc_html_tok_set_content(&tb->tok, content_model);
}

/* Handle the start tags that belong in <head> (used by InHead and as a
 * delegated head handler from AfterHead and InBody).  Returns 1 if the tag
 * was consumed, 0 if it is not a head tag. */
static int tb_head_start_tag(fc_tb *tb, fc_html_token *tc) {
    const char *name = tc->name == (const char *)0 ? "" : tc->name;
    if (strcmp(name, "base") == 0 || strcmp(name, "basefont") == 0 ||
        strcmp(name, "bgsound") == 0 || strcmp(name, "link") == 0 ||
        strcmp(name, "meta") == 0) {
        tb_insert_element(tb, tc, 0, 0);
        return 1;
    }
    if (strcmp(name, "title") == 0) {
        tb_insert_element(tb, tc, 1, 0);
        tb_enter_text_mode(tb, FC_CM_RCDATA);
        return 1;
    }
    if (strcmp(name, "noframes") == 0 || strcmp(name, "style") == 0) {
        tb_insert_element(tb, tc, 1, 0);
        tb_enter_text_mode(tb, FC_CM_RAWTEXT);
        return 1;
    }
    if (strcmp(name, "script") == 0) {
        tb_insert_element(tb, tc, 1, 0);
        tb_enter_text_mode(tb, FC_CM_SCRIPT);
        return 1;
    }
    if (strcmp(name, "noscript") == 0) {
        tb_insert_element(tb, tc, 1, 0);
        tb->mode = M_IN_HEAD_NOSCRIPT;
        return 1;
    }
    if (strcmp(name, "template") == 0) {
        tb_insert_element(tb, tc, 1, 0);
        tb_fmt_push_marker(tb);
        tb->mode = M_IN_TEMPLATE;
        return 1;
    }
    return 0;
}

/* Forward declarations for mode handlers. */
static int tb_in_body(fc_tb *tb, fc_html_token *tc);
static int tb_in_head(fc_tb *tb, fc_html_token *tc);
static int tb_process_in_head_at(fc_tb *tb, fc_html_token *tc);
static int tb_in_table(fc_tb *tb, fc_html_token *tc);
static int tb_in_select(fc_tb *tb, fc_html_token *tc);

static int tb_handle_text(fc_tb *tb, fc_html_token *tc, int ws_only_mode) {
    uint32_t len = tc->text_len;
    if (len == 0u)
        return 0;
    if (ws_only_mode && tb_text_all_ws(tc->text, len))
        return 1;
    tb_reconstruct_formatting(tb);
    tb_insert_text(tb, tc->text, len, 0);
    if (!tb_text_all_ws(tc->text, len))
        tb->frameset_ok = 0;
    return 0;
}

static int tb_mode_initial(fc_tb *tb, fc_html_token *tc) {
    if (tc->type == FC_HTOK_TEXT && tb_text_all_ws(tc->text, tc->text_len))
        return 0;
    if (tc->type == FC_HTOK_COMMENT) {
        tb_insert_comment(tb, tc->text, tc->text_len);
        return 0;
    }
    if (tc->type == FC_HTOK_DOCTYPE) {
        fc_node_id id = fc_dom_create(tb->doc, FC_NODE_DOCTYPE, 0u);
        if (id != FC_NONE_ID) {
            const char *nm = (tc->has_name && tc->name != (char *)0) ? tc->name : "html";
            fc_dom_set_text(tb->doc, id, nm, (uint32_t)strlen(nm));
            fc_dom_append(tb->doc, tb->stack[0], id);
        }
        tb->mode = M_BEFORE_HTML;
        return 0;
    }
    tb->mode = M_BEFORE_HTML;
    return 1;
}

static void tb_ensure_html(fc_tb *tb) {
    fc_node_id id;
    if (tb->root != FC_NONE_ID)
        return;
    id = fc_dom_create_element(tb->doc, "html");
    if (id == FC_NONE_ID)
        return;
    fc_dom_append(tb->doc, tb->stack[0], id);
    tb_push(tb, id);
    tb->root = id;
}

static int tb_mode_before_html(fc_tb *tb, fc_html_token *tc) {
    if (tc->type == FC_HTOK_DOCTYPE)
        return 0;
    if (tc->type == FC_HTOK_COMMENT) {
        tb_insert_comment(tb, tc->text, tc->text_len);
        return 0;
    }
    if (tc->type == FC_HTOK_TEXT && tb_text_all_ws(tc->text, tc->text_len))
        return 0;
    if (tc->type == FC_HTOK_START && strcmp(tc->name, "html") == 0) {
        fc_node_id id = tb_insert_element(tb, tc, 1, 0);
        tb->root = id;
        tb->mode = M_BEFORE_HEAD;
        return 0;
    }
    tb_ensure_html(tb);
    tb->mode = M_BEFORE_HEAD;
    return 1;
}

static int tb_mode_before_head(fc_tb *tb, fc_html_token *tc) {
    if (tc->type == FC_HTOK_TEXT && tb_text_all_ws(tc->text, tc->text_len))
        return 0;
    if (tc->type == FC_HTOK_COMMENT) {
        tb_insert_comment(tb, tc->text, tc->text_len);
        return 0;
    }
    if (tc->type == FC_HTOK_DOCTYPE)
        return 0;
    if (tc->type == FC_HTOK_START && strcmp(tc->name, "html") == 0) {
        tb_merge_attrs(tb, tb->root, tc);
        return 0;
    }
    if (tc->type == FC_HTOK_START && strcmp(tc->name, "head") == 0) {
        fc_node_id id = tb_insert_element(tb, tc, 1, 0);
        tb->head = id;
        tb->mode = M_IN_HEAD;
        return 0;
    }
    {
        fc_node_id id = fc_dom_create_element(tb->doc, "head");
        if (id != FC_NONE_ID) {
            fc_dom_append(tb->doc, tb_current(tb), id);
            tb_push(tb, id);
            tb->head = id;
        }
    }
    tb->mode = M_IN_HEAD;
    return 1;
}

static int tb_in_head_noscript(fc_tb *tb, fc_html_token *tc);

static int tb_in_head(fc_tb *tb, fc_html_token *tc) {
    if (tc->type == FC_HTOK_TEXT) {
        if (tb_text_all_ws(tc->text, tc->text_len)) {
            tb_insert_text(tb, tc->text, tc->text_len, 0);
            return 0;
        }
        tb_pop(tb);
        tb->mode = M_AFTER_HEAD;
        return 1;
    }
    if (tc->type == FC_HTOK_COMMENT) {
        tb_insert_comment(tb, tc->text, tc->text_len);
        return 0;
    }
    if (tc->type == FC_HTOK_DOCTYPE)
        return 0;
    if (tc->type == FC_HTOK_START) {
        const char *name = tc->name;
        if (strcmp(name, "html") == 0) {
            tb_merge_attrs(tb, tb->root, tc);
            return 0;
        }
        if (tb_head_start_tag(tb, tc))
            return 0;
        if (strcmp(name, "head") == 0)
            return 0;
        tb_pop(tb);
        tb->mode = M_AFTER_HEAD;
        return 1;
    }
    if (tc->type == FC_HTOK_END) {
        const char *name = tc->name;
        if (strcmp(name, "head") == 0) {
            tb_pop(tb);
            tb->mode = M_AFTER_HEAD;
            return 0;
        }
        if (strcmp(name, "body") == 0 || strcmp(name, "html") == 0 || strcmp(name, "br") == 0) {
            tb_pop(tb);
            tb->mode = M_AFTER_HEAD;
            return 1;
        }
        if (strcmp(name, "template") == 0) {
            if (tb_in_scope(tb, "template")) {
                tb_generate_implied_end_tags(tb, "");
                tb_pop_until_tag(tb, "template");
                tb_fmt_clear_to_marker(tb);
                tb_reset_insertion_mode(tb);
            }
            return 0;
        }
        return 0;
    }
    if (tc->type == FC_HTOK_EOF) {
        tb_pop(tb);
        tb->mode = M_AFTER_HEAD;
        return 1;
    }
    return 0;
}

static int tb_in_head_noscript(fc_tb *tb, fc_html_token *tc) {
    if (tc->type == FC_HTOK_DOCTYPE)
        return 0;
    if (tc->type == FC_HTOK_START && strcmp(tc->name, "html") == 0)
        return tb_in_body(tb, tc);
    if (tc->type == FC_HTOK_END && strcmp(tc->name, "noscript") == 0) {
        tb_pop(tb);
        tb->mode = M_IN_HEAD;
        return 0;
    }
    if (tc->type == FC_HTOK_TEXT && tb_text_all_ws(tc->text, tc->text_len))
        return tb_in_head(tb, tc);
    if (tc->type == FC_HTOK_COMMENT)
        return tb_in_head(tb, tc);
    if (tc->type == FC_HTOK_START &&
        (strcmp(tc->name, "basefont") == 0 || strcmp(tc->name, "bgsound") == 0 ||
         strcmp(tc->name, "link") == 0 || strcmp(tc->name, "meta") == 0 ||
         strcmp(tc->name, "noframes") == 0 || strcmp(tc->name, "style") == 0))
        return tb_in_head(tb, tc);
    tb_pop(tb);
    tb->mode = M_IN_HEAD;
    return 1;
}

static int tb_mode_after_head(fc_tb *tb, fc_html_token *tc) {
    if (tc->type == FC_HTOK_TEXT && tb_text_all_ws(tc->text, tc->text_len)) {
        tb_insert_text(tb, tc->text, tc->text_len, 0);
        return 0;
    }
    if (tc->type == FC_HTOK_COMMENT) {
        tb_insert_comment(tb, tc->text, tc->text_len);
        return 0;
    }
    if (tc->type == FC_HTOK_DOCTYPE)
        return 0;
    if (tc->type == FC_HTOK_START) {
        const char *name = tc->name;
        if (strcmp(name, "html") == 0) {
            tb_merge_attrs(tb, tb->root, tc);
            return 0;
        }
        if (strcmp(name, "body") == 0) {
            fc_node_id id = tb_insert_element(tb, tc, 1, 0);
            if (id != FC_NONE_ID)
                tb->frameset_ok = 0;
            tb->mode = M_IN_BODY;
            return 0;
        }
        if (strcmp(name, "frameset") == 0) {
            tb_insert_element(tb, tc, 1, 0);
            tb->mode = M_IN_FRAMESET;
            return 0;
        }
        if (strcmp(name, "base") == 0 || strcmp(name, "basefont") == 0 ||
            strcmp(name, "bgsound") == 0 || strcmp(name, "link") == 0 ||
            strcmp(name, "meta") == 0 || strcmp(name, "noframes") == 0 ||
            strcmp(name, "script") == 0 || strcmp(name, "style") == 0 ||
            strcmp(name, "template") == 0 || strcmp(name, "title") == 0) {
            tb_process_in_head_at(tb, tc);
            return 0;
        }
    }
    if (tc->type == FC_HTOK_END && strcmp(tc->name, "template") == 0) {
        tb_process_in_head_at(tb, tc);
        return 0;
    }
    {
        fc_node_id body = fc_dom_create_element(tb->doc, "body");
        if (body != FC_NONE_ID) {
            fc_dom_append(tb->doc, tb_current(tb), body);
            tb_push(tb, body);
        }
    }
    tb->mode = M_IN_BODY;
    return 1;
}

/* Process a token with the "in head" rules while the head element is
 * temporarily on the stack (AfterHead / InBody head-only tags). */
static int tb_process_in_head_at(fc_tb *tb, fc_html_token *tc) {
    int rc;
    fc_node_id head = tb->head;
    if (head != FC_NONE_ID && tb_stack_index(tb, head) < 0)
        tb_push(tb, head);
    rc = tb_in_head(tb, tc);
    if (head != FC_NONE_ID)
        tb_stack_remove_id(tb, head);
    return rc;
}

static int tb_is_head_only_start(const char *name) {
    return strcmp(name, "base") == 0 || strcmp(name, "basefont") == 0 ||
           strcmp(name, "bgsound") == 0 || strcmp(name, "link") == 0 ||
           strcmp(name, "meta") == 0 || strcmp(name, "noframes") == 0 ||
           strcmp(name, "script") == 0 || strcmp(name, "style") == 0 ||
           strcmp(name, "template") == 0 || strcmp(name, "title") == 0;
}

static int tb_in_body(fc_tb *tb, fc_html_token *tc) {
    if (tc->type == FC_HTOK_TEXT) {
        if (tc->text_len == 0u)
            return 0;
        tb_reconstruct_formatting(tb);
        tb_insert_text(tb, tc->text, tc->text_len, 0);
        if (!tb_text_all_ws(tc->text, tc->text_len))
            tb->frameset_ok = 0;
        return 0;
    }
    if (tc->type == FC_HTOK_COMMENT) {
        tb_insert_comment(tb, tc->text, tc->text_len);
        return 0;
    }
    if (tc->type == FC_HTOK_DOCTYPE)
        return 0;
    if (tc->type == FC_HTOK_START) {
        const char *name = tc->name;
        if (strcmp(name, "html") == 0) {
            tb_merge_attrs(tb, tb->root, tc);
            return 0;
        }
        if (tb_is_head_only_start(name)) {
            tb_process_in_head_at(tb, tc);
            return 0;
        }
        if (strcmp(name, "body") == 0) {
            fc_node_id body = FC_NONE_ID;
            uint32_t i;
            for (i = tb->stack_len; i > 0u; i--) {
                if (tb_is_tag(tb, tb->stack[i - 1u], "body")) {
                    body = tb->stack[i - 1u];
                    break;
                }
            }
            if (body != FC_NONE_ID) {
                tb_merge_attrs(tb, body, tc);
                tb->frameset_ok = 0;
            }
            return 0;
        }
        if (strcmp(name, "frameset") == 0)
            return 0;
        if (tb_is_block_start(name)) {
            tb_close_p_if_in_button_scope(tb);
            tb_insert_element(tb, tc, 1, 0);
            return 0;
        }
        if (tb_is_heading(name)) {
            tb_close_p_if_in_button_scope(tb);
            if (tb_is_heading(tb_tag(tb, tb_current(tb))))
                tb_pop(tb);
            tb_insert_element(tb, tc, 1, 0);
            return 0;
        }
        if (strcmp(name, "pre") == 0 || strcmp(name, "listing") == 0) {
            tb_close_p_if_in_button_scope(tb);
            tb_insert_element(tb, tc, 1, 0);
            tb->frameset_ok = 0;
            return 0;
        }
        if (strcmp(name, "form") == 0) {
            int in_tmpl = tb_in_scope(tb, "template");
            if (tb->form != FC_NONE_ID && !in_tmpl)
                return 0;
            tb_close_p_if_in_button_scope(tb);
            {
                fc_node_id id = tb_insert_element(tb, tc, 1, 0);
                if (!in_tmpl)
                    tb->form = id;
            }
            return 0;
        }
        if (strcmp(name, "li") == 0) {
            uint32_t i = tb->stack_len;
            while (i > 0u) {
                const char *t = tb_tag(tb, tb->stack[i - 1u]);
                if (strcmp(t, "li") == 0) {
                    tb_generate_implied_end_tags(tb, "li");
                    tb_pop_until_tag(tb, "li");
                    break;
                }
                if (tb_is_special_tag(t) && strcmp(t, "address") != 0 &&
                    strcmp(t, "div") != 0 && strcmp(t, "p") != 0)
                    break;
                i--;
            }
            tb_close_p_if_in_button_scope(tb);
            tb_insert_element(tb, tc, 1, 0);
            return 0;
        }
        if (strcmp(name, "dd") == 0 || strcmp(name, "dt") == 0) {
            uint32_t i = tb->stack_len;
            while (i > 0u) {
                const char *t = tb_tag(tb, tb->stack[i - 1u]);
                if (strcmp(t, "dd") == 0 || strcmp(t, "dt") == 0) {
                    tb_generate_implied_end_tags(tb, t);
                    tb_pop_until_tag(tb, t);
                    break;
                }
                if (tb_is_special_tag(t) && strcmp(t, "address") != 0 &&
                    strcmp(t, "div") != 0 && strcmp(t, "p") != 0)
                    break;
                i--;
            }
            tb_close_p_if_in_button_scope(tb);
            tb_insert_element(tb, tc, 1, 0);
            return 0;
        }
        if (strcmp(name, "plaintext") == 0) {
            tb_close_p_if_in_button_scope(tb);
            tb_insert_element(tb, tc, 1, 0);
            fc_html_tok_set_content(&tb->tok, FC_CM_PLAINTEXT);
            return 0;
        }
        if (strcmp(name, "button") == 0) {
            if (tb_in_scope(tb, "button")) {
                tb_generate_implied_end_tags(tb, "");
                tb_pop_until_tag(tb, "button");
            }
            tb_reconstruct_formatting(tb);
            tb_insert_element(tb, tc, 1, 0);
            tb->frameset_ok = 0;
            return 0;
        }
        if (strcmp(name, "a") == 0) {
            uint32_t i;
            for (i = tb->fmt_len; i > 0u; i--) {
                fc_node_id id = tb->fmt[i - 1u];
                if (id == FC_NONE_ID)
                    break;
                if (tb_is_tag(tb, id, "a")) {
                    tb_adoption_agency(tb, "a");
                    if (tb_fmt_index(tb, id) >= 0) {
                        int fi = tb_fmt_index(tb, id);
                        tb_fmt_remove_at(tb, (uint32_t)fi);
                    }
                    tb_stack_remove_id(tb, id);
                    break;
                }
            }
            tb_reconstruct_formatting(tb);
            {
                fc_node_id id = tb_insert_element(tb, tc, 1, 0);
                tb_fmt_push(tb, id);
            }
            return 0;
        }
        if (strcmp(name, "nobr") == 0) {
            tb_reconstruct_formatting(tb);
            if (tb_in_scope(tb, "nobr")) {
                tb_adoption_agency(tb, "nobr");
                tb_reconstruct_formatting(tb);
            }
            {
                fc_node_id id = tb_insert_element(tb, tc, 1, 0);
                tb_fmt_push(tb, id);
            }
            return 0;
        }
        if (strcmp(name, "applet") == 0 || strcmp(name, "marquee") == 0 ||
            strcmp(name, "object") == 0) {
            tb_reconstruct_formatting(tb);
            tb_insert_element(tb, tc, 1, 0);
            tb_fmt_push_marker(tb);
            tb->frameset_ok = 0;
            return 0;
        }
        if (strcmp(name, "table") == 0) {
            tb_close_p_if_in_button_scope(tb);
            tb_insert_element(tb, tc, 1, 0);
            tb->frameset_ok = 0;
            tb->mode = M_IN_TABLE;
            return 0;
        }
        if (strcmp(name, "br") == 0 || strcmp(name, "embed") == 0 ||
            strcmp(name, "img") == 0 || strcmp(name, "keygen") == 0 ||
            strcmp(name, "wbr") == 0 || strcmp(name, "area") == 0) {
            tb_reconstruct_formatting(tb);
            tb_insert_element(tb, tc, 0, 0);
            tb->frameset_ok = 0;
            return 0;
        }
        if (strcmp(name, "input") == 0) {
            tb_reconstruct_formatting(tb);
            tb_insert_element(tb, tc, 0, 0);
            tb->frameset_ok = 0;
            return 0;
        }
        if (strcmp(name, "param") == 0 || strcmp(name, "source") == 0 ||
            strcmp(name, "track") == 0) {
            tb_insert_element(tb, tc, 0, 0);
            return 0;
        }
        if (strcmp(name, "hr") == 0) {
            tb_close_p_if_in_button_scope(tb);
            tb_insert_element(tb, tc, 0, 0);
            tb->frameset_ok = 0;
            return 0;
        }
        if (strcmp(name, "image") == 0) {
            fc_html_token fake = *tc;
            fake.name = (char *)"img";
            fake.name_len = 3u;
            tb_reconstruct_formatting(tb);
            tb_insert_element(tb, &fake, 0, 0);
            tb->frameset_ok = 0;
            return 0;
        }
        if (strcmp(name, "textarea") == 0) {
            tb_insert_element(tb, tc, 1, 0);
            tb->frameset_ok = 0;
            tb_enter_text_mode(tb, FC_CM_RCDATA);
            return 0;
        }
        if (strcmp(name, "xmp") == 0) {
            tb_close_p_if_in_button_scope(tb);
            tb_reconstruct_formatting(tb);
            tb->frameset_ok = 0;
            tb_insert_element(tb, tc, 1, 0);
            tb_enter_text_mode(tb, FC_CM_RAWTEXT);
            return 0;
        }
        if (strcmp(name, "iframe") == 0) {
            tb->frameset_ok = 0;
            tb_insert_element(tb, tc, 1, 0);
            tb_enter_text_mode(tb, FC_CM_RAWTEXT);
            return 0;
        }
        if (strcmp(name, "noembed") == 0) {
            tb_insert_element(tb, tc, 1, 0);
            tb_enter_text_mode(tb, FC_CM_RAWTEXT);
            return 0;
        }
        if (strcmp(name, "noscript") == 0) {
            tb_reconstruct_formatting(tb);
            tb_insert_element(tb, tc, 1, 0);
            return 0;
        }
        if (strcmp(name, "select") == 0) {
            tb_reconstruct_formatting(tb);
            tb_insert_element(tb, tc, 1, 0);
            tb->frameset_ok = 0;
            tb->mode = M_IN_SELECT;
            return 0;
        }
        if (strcmp(name, "optgroup") == 0) {
            if (tb_is_tag(tb, tb_current(tb), "option"))
                tb_pop(tb);
            tb_reconstruct_formatting(tb);
            tb_insert_element(tb, tc, 1, 0);
            return 0;
        }
        if (strcmp(name, "option") == 0) {
            if (tb_is_tag(tb, tb_current(tb), "option"))
                tb_pop(tb);
            tb_reconstruct_formatting(tb);
            tb_insert_element(tb, tc, 1, 0);
            return 0;
        }
        if (strcmp(name, "rb") == 0 || strcmp(name, "rtc") == 0) {
            if (tb_in_scope(tb, "ruby"))
                tb_generate_implied_end_tags(tb, "");
            tb_insert_element(tb, tc, 1, 0);
            return 0;
        }
        if (strcmp(name, "rp") == 0 || strcmp(name, "rt") == 0) {
            if (tb_in_scope(tb, "ruby"))
                tb_generate_implied_end_tags(tb, "rtc");
            tb_insert_element(tb, tc, 1, 0);
            return 0;
        }
        if (strcmp(name, "math") == 0 || strcmp(name, "svg") == 0) {
            tb_reconstruct_formatting(tb);
            tb_insert_element(tb, tc, tc->self_closing ? 0 : 1, 0);
            return 0;
        }
        if (strcmp(name, "caption") == 0 || strcmp(name, "col") == 0 ||
            strcmp(name, "colgroup") == 0 || strcmp(name, "frame") == 0 ||
            strcmp(name, "head") == 0 || strcmp(name, "tbody") == 0 ||
            strcmp(name, "td") == 0 || strcmp(name, "tfoot") == 0 ||
            strcmp(name, "th") == 0 || strcmp(name, "thead") == 0 ||
            strcmp(name, "tr") == 0) {
            return 0;
        }
        if (tb_is_formatting_tag(name)) {
            tb_reconstruct_formatting(tb);
            {
                fc_node_id id = tb_insert_element(tb, tc, 1, 0);
                tb_fmt_push(tb, id);
            }
            return 0;
        }
        tb_reconstruct_formatting(tb);
        tb_insert_element(tb, tc,
                          (tb_is_void_tag(name) || (tc->self_closing && tb_in_foreign(tb))) ? 0 : 1,
                          0);
        return 0;
    }
    if (tc->type == FC_HTOK_END) {
        const char *name = tc->name;
        if (strcmp(name, "template") == 0) {
            if (tb_in_scope(tb, "template")) {
                tb_generate_implied_end_tags(tb, "");
                tb_pop_until_tag(tb, "template");
                tb_fmt_clear_to_marker(tb);
                tb_reset_insertion_mode(tb);
            }
            return 0;
        }
        if (strcmp(name, "body") == 0) {
            if (tb_in_scope(tb, "body"))
                tb->mode = M_AFTER_BODY;
            return 0;
        }
        if (strcmp(name, "html") == 0) {
            if (tb_in_scope(tb, "body")) {
                tb->mode = M_AFTER_BODY;
                return 1;
            }
            return 0;
        }
        if (strcmp(name, "p") == 0) {
            if (!tb_find_in_scope(tb, "p", 1)) {
                fc_html_token fake;
                memset(&fake, 0, sizeof(fake));
                fake.type = FC_HTOK_START;
                fake.name = (char *)"p";
                fake.name_len = 1u;
                tb_in_body(tb, &fake);
            }
            tb_generate_implied_end_tags(tb, "p");
            tb_pop_until_tag(tb, "p");
            return 0;
        }
        if (strcmp(name, "li") == 0) {
            if (tb_find_in_scope(tb, "li", 2) == FC_NONE_ID)
                return 0;
            tb_generate_implied_end_tags(tb, "li");
            tb_pop_until_tag(tb, "li");
            return 0;
        }
        if (strcmp(name, "dd") == 0 || strcmp(name, "dt") == 0) {
            if (!tb_in_scope(tb, name))
                return 0;
            tb_generate_implied_end_tags(tb, name);
            tb_pop_until_tag(tb, name);
            return 0;
        }
        if (strcmp(name, "form") == 0) {
            fc_node_id node = tb->form;
            tb->form = FC_NONE_ID;
            if (node == FC_NONE_ID || !tb_in_scope(tb, "form"))
                return 0;
            tb_generate_implied_end_tags(tb, "");
            tb_stack_remove_id(tb, node);
            return 0;
        }
        if (tb_is_block_start(name) || strcmp(name, "button") == 0 ||
            strcmp(name, "listing") == 0 || strcmp(name, "pre") == 0) {
            if (!tb_in_scope(tb, name))
                return 0;
            tb_generate_implied_end_tags(tb, "");
            tb_pop_until_tag(tb, name);
            return 0;
        }
        if (tb_is_heading(name)) {
            uint32_t i;
            int found = 0;
            for (i = 0u; i < tb->stack_len; i++) {
                const char *t = tb_tag(tb, tb->stack[i]);
                if (tb_is_heading(t)) {
                    found = 1;
                    break;
                }
            }
            if (!found)
                return 0;
            for (i = 0u; i < 6u; i++)
                tb_generate_implied_end_tags(tb, "");
            while (tb->stack_len > 1u) {
                const char *t = tb_tag(tb, tb_current(tb));
                tb->stack_len--;
                if (tb_is_heading(t))
                    break;
            }
            return 0;
        }
        if (strcmp(name, "br") == 0) {
            fc_html_token fake = *tc;
            fake.type = FC_HTOK_START;
            return tb_in_body(tb, &fake);
        }
        if (tb_is_formatting_tag(name)) {
            tb_adoption_agency(tb, name);
            return 0;
        }
        tb_end_other(tb, name);
        return 0;
    }
    if (tc->type == FC_HTOK_EOF) {
        return 0;
    }
    return 0;
}

static int tb_in_text(fc_tb *tb, fc_html_token *tc) {
    if (tc->type == FC_HTOK_TEXT) {
        tb_insert_text(tb, tc->text, tc->text_len, 0);
        return 0;
    }
    if (tc->type == FC_HTOK_EOF) {
        tb_pop(tb);
        tb->mode = tb->original_mode;
        return 1;
    }
    if (tc->type == FC_HTOK_END) {
        tb_pop(tb);
        tb->mode = tb->original_mode;
        return 0;
    }
    return 0;
}

static int tb_attr_is_hidden(const fc_html_token *tc) {
    uint32_t i;
    for (i = 0u; i < tc->attr_count; i++) {
        if (tc->attrs[i].name != (char *)0 && strcmp(tc->attrs[i].name, "type") == 0 &&
            tc->attrs[i].value != (char *)0) {
            const char *v = tc->attrs[i].value;
            if ((v[0] == 'h' || v[0] == 'H') && (v[1] == 'i' || v[1] == 'I') &&
                (v[2] == 'd' || v[2] == 'D') && (v[3] == 'd' || v[3] == 'D') &&
                (v[4] == 'e' || v[4] == 'E') && (v[5] == 'n' || v[5] == 'N') && v[6] == '\0')
                return 1;
        }
    }
    return 0;
}

static int tb_in_table(fc_tb *tb, fc_html_token *tc) {
    if (tc->type == FC_HTOK_TEXT) {
        if (tb_text_all_ws(tc->text, tc->text_len)) {
            tb_insert_text(tb, tc->text, tc->text_len, 0);
        } else {
            tb->foster = 1;
            tb_in_body(tb, tc);
            tb->foster = 0;
        }
        return 0;
    }
    if (tc->type == FC_HTOK_COMMENT) {
        tb_insert_comment(tb, tc->text, tc->text_len);
        return 0;
    }
    if (tc->type == FC_HTOK_DOCTYPE)
        return 0;
    if (tc->type == FC_HTOK_START) {
        const char *name = tc->name;
        if (strcmp(name, "caption") == 0) {
            tb_clear_stack_to_table(tb);
            tb_fmt_push_marker(tb);
            tb_insert_element(tb, tc, 1, 0);
            tb->mode = M_IN_CAPTION;
            return 0;
        }
        if (strcmp(name, "colgroup") == 0) {
            tb_clear_stack_to_table(tb);
            tb_insert_element(tb, tc, 1, 0);
            tb->mode = M_IN_COLUMN_GROUP;
            return 0;
        }
        if (strcmp(name, "col") == 0) {
            tb_clear_stack_to_table(tb);
            {
                fc_node_id cg = fc_dom_create_element(tb->doc, "colgroup");
                if (cg != FC_NONE_ID) {
                    fc_dom_append(tb->doc, tb_current(tb), cg);
                    tb_push(tb, cg);
                }
            }
            tb->mode = M_IN_COLUMN_GROUP;
            return 1;
        }
        if (strcmp(name, "tbody") == 0 || strcmp(name, "tfoot") == 0 || strcmp(name, "thead") == 0) {
            tb_clear_stack_to_table(tb);
            tb_insert_element(tb, tc, 1, 0);
            tb->mode = M_IN_TABLE_BODY;
            return 0;
        }
        if (strcmp(name, "td") == 0 || strcmp(name, "th") == 0 || strcmp(name, "tr") == 0) {
            tb_clear_stack_to_table(tb);
            {
                fc_node_id tbody = fc_dom_create_element(tb->doc, "tbody");
                if (tbody != FC_NONE_ID) {
                    fc_dom_append(tb->doc, tb_current(tb), tbody);
                    tb_push(tb, tbody);
                }
            }
            tb->mode = M_IN_TABLE_BODY;
            return 1;
        }
        if (strcmp(name, "table") == 0) {
            if (tb_find_in_scope(tb, "table", 3) != FC_NONE_ID) {
                tb_pop_until_tag(tb, "table");
                tb_reset_insertion_mode(tb);
                return 1;
            }
            return 0;
        }
        if (strcmp(name, "style") == 0 || strcmp(name, "script") == 0 ||
            strcmp(name, "template") == 0) {
            tb_process_in_head_at(tb, tc);
            return 0;
        }
        if (strcmp(name, "input") == 0 && tb_attr_is_hidden(tc)) {
            tb_insert_element(tb, tc, 0, 0);
            return 0;
        }
        if (strcmp(name, "form") == 0) {
            if (tb->form == FC_NONE_ID && !tb_in_scope(tb, "template")) {
                fc_node_id id = tb_insert_element(tb, tc, 1, 0);
                tb->form = id;
                tb_pop(tb);
            }
            return 0;
        }
        if (strcmp(name, "select") == 0) {
            fc_node_id id;
            tb->foster = 1;
            tb_in_body(tb, tc);
            tb->foster = 0;
            id = tb_current(tb);
            (void)id;
            return 0;
        }
        tb->foster = 1;
        tb_in_body(tb, tc);
        tb->foster = 0;
        return 0;
    }
    if (tc->type == FC_HTOK_END) {
        const char *name = tc->name;
        if (strcmp(name, "table") == 0) {
            if (tb_find_in_scope(tb, "table", 3) != FC_NONE_ID) {
                tb_pop_until_tag(tb, "table");
                tb_reset_insertion_mode(tb);
            }
            return 0;
        }
        if (strcmp(name, "body") == 0 || strcmp(name, "caption") == 0 ||
            strcmp(name, "col") == 0 || strcmp(name, "colgroup") == 0 ||
            strcmp(name, "html") == 0 || strcmp(name, "tbody") == 0 ||
            strcmp(name, "td") == 0 || strcmp(name, "tfoot") == 0 ||
            strcmp(name, "th") == 0 || strcmp(name, "thead") == 0 ||
            strcmp(name, "tr") == 0)
            return 0;
        if (strcmp(name, "template") == 0) {
            tb_process_in_head_at(tb, tc);
            return 0;
        }
        tb->foster = 1;
        tb_in_body(tb, tc);
        tb->foster = 0;
        return 0;
    }
    if (tc->type == FC_HTOK_EOF)
        return tb_in_body(tb, tc);
    return 0;
}

static int tb_in_caption(fc_tb *tb, fc_html_token *tc) {
    if (tc->type == FC_HTOK_END && strcmp(tc->name, "caption") == 0) {
        if (tb_find_in_scope(tb, "caption", 3) != FC_NONE_ID) {
            tb_generate_implied_end_tags(tb, "");
            tb_pop_until_tag(tb, "caption");
            tb_fmt_clear_to_marker(tb);
            tb->mode = M_IN_TABLE;
        }
        return 0;
    }
    if ((tc->type == FC_HTOK_START &&
         (strcmp(tc->name, "caption") == 0 || strcmp(tc->name, "col") == 0 ||
          strcmp(tc->name, "colgroup") == 0 || strcmp(tc->name, "tbody") == 0 ||
          strcmp(tc->name, "td") == 0 || strcmp(tc->name, "tfoot") == 0 ||
          strcmp(tc->name, "th") == 0 || strcmp(tc->name, "thead") == 0 ||
          strcmp(tc->name, "tr") == 0)) ||
        (tc->type == FC_HTOK_END && strcmp(tc->name, "table") == 0)) {
        if (tb_find_in_scope(tb, "caption", 3) == FC_NONE_ID)
            return 0;
        tb_generate_implied_end_tags(tb, "");
        tb_pop_until_tag(tb, "caption");
        tb_fmt_clear_to_marker(tb);
        tb->mode = M_IN_TABLE;
        return 1;
    }
    if (tc->type == FC_HTOK_END &&
        (strcmp(tc->name, "body") == 0 || strcmp(tc->name, "col") == 0 ||
         strcmp(tc->name, "colgroup") == 0 || strcmp(tc->name, "html") == 0 ||
         strcmp(tc->name, "tbody") == 0 || strcmp(tc->name, "td") == 0 ||
         strcmp(tc->name, "tfoot") == 0 || strcmp(tc->name, "th") == 0 ||
         strcmp(tc->name, "thead") == 0 || strcmp(tc->name, "tr") == 0))
        return 0;
    return tb_in_body(tb, tc);
}

static int tb_in_column_group(fc_tb *tb, fc_html_token *tc) {
    if (tc->type == FC_HTOK_TEXT && tb_text_all_ws(tc->text, tc->text_len)) {
        tb_insert_text(tb, tc->text, tc->text_len, 0);
        return 0;
    }
    if (tc->type == FC_HTOK_COMMENT) {
        tb_insert_comment(tb, tc->text, tc->text_len);
        return 0;
    }
    if (tc->type == FC_HTOK_DOCTYPE)
        return 0;
    if (tc->type == FC_HTOK_START && strcmp(tc->name, "html") == 0)
        return tb_in_body(tb, tc);
    if (tc->type == FC_HTOK_START && strcmp(tc->name, "col") == 0) {
        tb_insert_element(tb, tc, 0, 0);
        return 0;
    }
    if (tc->type == FC_HTOK_END && strcmp(tc->name, "colgroup") == 0) {
        if (tb_is_tag(tb, tb_current(tb), "colgroup")) {
            tb_pop(tb);
            tb->mode = M_IN_TABLE;
        }
        return 0;
    }
    if (tc->type == FC_HTOK_END && strcmp(tc->name, "col") == 0)
        return 0;
    if (tc->type == FC_HTOK_START && strcmp(tc->name, "template") == 0)
        return tb_process_in_head_at(tb, tc);
    if (tc->type == FC_HTOK_END && strcmp(tc->name, "template") == 0)
        return tb_process_in_head_at(tb, tc);
    if (tc->type == FC_HTOK_EOF)
        return tb_in_body(tb, tc);
    if (tb_is_tag(tb, tb_current(tb), "colgroup")) {
        tb_pop(tb);
        tb->mode = M_IN_TABLE;
        return 1;
    }
    return 0;
}

static int tb_in_table_body(fc_tb *tb, fc_html_token *tc) {
    if (tc->type == FC_HTOK_START) {
        const char *name = tc->name;
        if (strcmp(name, "tr") == 0) {
            tb_clear_to_table_body(tb);
            tb_insert_element(tb, tc, 1, 0);
            tb->mode = M_IN_ROW;
            return 0;
        }
        if (strcmp(name, "th") == 0 || strcmp(name, "td") == 0) {
            tb_clear_to_table_body(tb);
            {
                fc_node_id tr = fc_dom_create_element(tb->doc, "tr");
                if (tr != FC_NONE_ID) {
                    fc_dom_append(tb->doc, tb_current(tb), tr);
                    tb_push(tb, tr);
                }
            }
            tb->mode = M_IN_ROW;
            return 1;
        }
        if (strcmp(name, "caption") == 0 || strcmp(name, "col") == 0 ||
            strcmp(name, "colgroup") == 0 || strcmp(name, "tbody") == 0 ||
            strcmp(name, "tfoot") == 0 || strcmp(name, "thead") == 0) {
            if (tb_find_in_scope(tb, "tbody", 3) != FC_NONE_ID ||
                tb_find_in_scope(tb, "thead", 3) != FC_NONE_ID ||
                tb_find_in_scope(tb, "tfoot", 3) != FC_NONE_ID) {
                tb_clear_to_table_body(tb);
                tb_pop(tb);
                tb->mode = M_IN_TABLE;
                return 1;
            }
            return 0;
        }
    }
    if (tc->type == FC_HTOK_END) {
        const char *name = tc->name;
        if (strcmp(name, "tbody") == 0 || strcmp(name, "tfoot") == 0 || strcmp(name, "thead") == 0) {
            if (tb_find_in_scope(tb, name, 3) == FC_NONE_ID)
                return 0;
            tb_clear_to_table_body(tb);
            tb_pop(tb);
            tb->mode = M_IN_TABLE;
            return 0;
        }
        if (strcmp(name, "table") == 0) {
            if (tb_find_in_scope(tb, "tbody", 3) == FC_NONE_ID &&
                tb_find_in_scope(tb, "thead", 3) == FC_NONE_ID &&
                tb_find_in_scope(tb, "tfoot", 3) == FC_NONE_ID)
                return 0;
            tb_clear_to_table_body(tb);
            tb_pop(tb);
            tb->mode = M_IN_TABLE;
            return 1;
        }
        if (strcmp(name, "body") == 0 || strcmp(name, "caption") == 0 ||
            strcmp(name, "col") == 0 || strcmp(name, "colgroup") == 0 ||
            strcmp(name, "html") == 0 || strcmp(name, "td") == 0 ||
            strcmp(name, "th") == 0 || strcmp(name, "tr") == 0)
            return 0;
    }
    return tb_in_table(tb, tc);
}

static int tb_in_row(fc_tb *tb, fc_html_token *tc) {
    if (tc->type == FC_HTOK_START) {
        const char *name = tc->name;
        if (strcmp(name, "th") == 0 || strcmp(name, "td") == 0) {
            tb_clear_to_table_row(tb);
            tb_insert_element(tb, tc, 1, 0);
            tb->mode = M_IN_CELL;
            tb_fmt_push_marker(tb);
            return 0;
        }
        if (strcmp(name, "caption") == 0 || strcmp(name, "col") == 0 ||
            strcmp(name, "colgroup") == 0 || strcmp(name, "tbody") == 0 ||
            strcmp(name, "tfoot") == 0 || strcmp(name, "thead") == 0 ||
            strcmp(name, "tr") == 0) {
            if (tb_find_in_scope(tb, "tr", 3) == FC_NONE_ID)
                return 0;
            tb_clear_to_table_row(tb);
            tb_pop(tb);
            tb->mode = M_IN_TABLE_BODY;
            return 1;
        }
    }
    if (tc->type == FC_HTOK_END) {
        const char *name = tc->name;
        if (strcmp(name, "tr") == 0) {
            if (tb_find_in_scope(tb, "tr", 3) == FC_NONE_ID)
                return 0;
            tb_clear_to_table_row(tb);
            tb_pop(tb);
            tb->mode = M_IN_TABLE_BODY;
            return 0;
        }
        if (strcmp(name, "table") == 0) {
            if (tb_find_in_scope(tb, "tr", 3) == FC_NONE_ID)
                return 0;
            tb_clear_to_table_row(tb);
            tb_pop(tb);
            tb->mode = M_IN_TABLE_BODY;
            return 1;
        }
        if (strcmp(name, "tbody") == 0 || strcmp(name, "tfoot") == 0 || strcmp(name, "thead") == 0) {
            if (tb_find_in_scope(tb, name, 3) == FC_NONE_ID)
                return 0;
            if (tb_find_in_scope(tb, "tr", 3) == FC_NONE_ID)
                return 0;
            tb_clear_to_table_row(tb);
            tb_pop(tb);
            tb->mode = M_IN_TABLE_BODY;
            return 1;
        }
        if (strcmp(name, "body") == 0 || strcmp(name, "caption") == 0 ||
            strcmp(name, "col") == 0 || strcmp(name, "colgroup") == 0 ||
            strcmp(name, "html") == 0 || strcmp(name, "td") == 0 ||
            strcmp(name, "th") == 0)
            return 0;
    }
    return tb_in_table(tb, tc);
}

static int tb_close_cell(fc_tb *tb) {
    uint32_t i;
    for (i = tb->stack_len; i > 0u; i--) {
        const char *t = tb_tag(tb, tb->stack[i - 1u]);
        if (strcmp(t, "td") == 0 || strcmp(t, "th") == 0) {
            fc_node_id cell = tb->stack[i - 1u];
            tb_generate_implied_end_tags(tb, "");
            tb_pop_until_id(tb, cell);
            tb_fmt_clear_to_marker(tb);
            tb->mode = M_IN_ROW;
            return 1;
        }
        if (strcmp(t, "table") == 0 || strcmp(t, "template") == 0 || strcmp(t, "html") == 0)
            break;
    }
    return 0;
}

static int tb_in_cell(fc_tb *tb, fc_html_token *tc) {
    if (tc->type == FC_HTOK_END &&
        (strcmp(tc->name, "td") == 0 || strcmp(tc->name, "th") == 0)) {
        if (tb_find_in_scope(tb, tc->name, 3) == FC_NONE_ID)
            return 0;
        tb_generate_implied_end_tags(tb, "");
        tb_pop_until_tag(tb, tc->name);
        tb_fmt_clear_to_marker(tb);
        tb->mode = M_IN_ROW;
        return 0;
    }
    if (tc->type == FC_HTOK_START &&
        (strcmp(tc->name, "caption") == 0 || strcmp(tc->name, "col") == 0 ||
         strcmp(tc->name, "colgroup") == 0 || strcmp(tc->name, "tbody") == 0 ||
         strcmp(tc->name, "td") == 0 || strcmp(tc->name, "tfoot") == 0 ||
         strcmp(tc->name, "th") == 0 || strcmp(tc->name, "thead") == 0 ||
         strcmp(tc->name, "tr") == 0)) {
        if (tb_find_in_scope(tb, "td", 3) == FC_NONE_ID &&
            tb_find_in_scope(tb, "th", 3) == FC_NONE_ID)
            return 0;
        if (tb_close_cell(tb))
            return 1;
        return 0;
    }
    if (tc->type == FC_HTOK_END &&
        (strcmp(tc->name, "body") == 0 || strcmp(tc->name, "caption") == 0 ||
         strcmp(tc->name, "col") == 0 || strcmp(tc->name, "colgroup") == 0 ||
         strcmp(tc->name, "html") == 0))
        return 0;
    if (tc->type == FC_HTOK_END &&
        (strcmp(tc->name, "table") == 0 || strcmp(tc->name, "tbody") == 0 ||
         strcmp(tc->name, "tfoot") == 0 || strcmp(tc->name, "thead") == 0 ||
         strcmp(tc->name, "tr") == 0)) {
        if (tb_find_in_scope(tb, tc->name, 3) == FC_NONE_ID)
            return 0;
        if (tb_close_cell(tb))
            return 1;
        return 0;
    }
    return tb_in_body(tb, tc);
}

static int tb_in_select(fc_tb *tb, fc_html_token *tc) {
    if (tc->type == FC_HTOK_TEXT) {
        tb_insert_text(tb, tc->text, tc->text_len, 0);
        return 0;
    }
    if (tc->type == FC_HTOK_COMMENT) {
        tb_insert_comment(tb, tc->text, tc->text_len);
        return 0;
    }
    if (tc->type == FC_HTOK_DOCTYPE)
        return 0;
    if (tc->type == FC_HTOK_START) {
        const char *name = tc->name;
        if (strcmp(name, "html") == 0)
            return tb_in_body(tb, tc);
        if (strcmp(name, "option") == 0) {
            if (tb_is_tag(tb, tb_current(tb), "option"))
                tb_pop(tb);
            tb_insert_element(tb, tc, 1, 0);
            return 0;
        }
        if (strcmp(name, "optgroup") == 0) {
            if (tb_is_tag(tb, tb_current(tb), "option"))
                tb_pop(tb);
            if (tb_is_tag(tb, tb_current(tb), "optgroup"))
                tb_pop(tb);
            tb_insert_element(tb, tc, 1, 0);
            return 0;
        }
        if (strcmp(name, "select") == 0) {
            if (tb_in_select_scope(tb, "select")) {
                tb_pop_until_tag(tb, "select");
                tb_reset_insertion_mode(tb);
            }
            return 0;
        }
        if (strcmp(name, "input") == 0 || strcmp(name, "keygen") == 0 ||
            strcmp(name, "textarea") == 0) {
            if (!tb_in_select_scope(tb, "select"))
                return 0;
            tb_pop_until_tag(tb, "select");
            tb_reset_insertion_mode(tb);
            return 1;
        }
        if (strcmp(name, "script") == 0 || strcmp(name, "template") == 0) {
            tb_process_in_head_at(tb, tc);
            return 0;
        }
        return 0;
    }
    if (tc->type == FC_HTOK_END) {
        const char *name = tc->name;
        if (strcmp(name, "optgroup") == 0) {
            if (tb_is_tag(tb, tb_current(tb), "option") && tb->stack_len >= 2u &&
                tb_is_tag(tb, tb->stack[tb->stack_len - 2u], "optgroup"))
                tb_pop(tb);
            if (tb_is_tag(tb, tb_current(tb), "optgroup"))
                tb_pop(tb);
            return 0;
        }
        if (strcmp(name, "option") == 0) {
            if (tb_is_tag(tb, tb_current(tb), "option"))
                tb_pop(tb);
            return 0;
        }
        if (strcmp(name, "select") == 0) {
            if (tb_in_select_scope(tb, "select")) {
                tb_pop_until_tag(tb, "select");
                tb_reset_insertion_mode(tb);
            }
            return 0;
        }
        if (strcmp(name, "template") == 0) {
            tb_process_in_head_at(tb, tc);
            return 0;
        }
        return 0;
    }
    if (tc->type == FC_HTOK_EOF)
        return 0;
    return 0;
}

static int tb_in_select_in_table(fc_tb *tb, fc_html_token *tc) {
    if ((tc->type == FC_HTOK_START &&
         (strcmp(tc->name, "caption") == 0 || strcmp(tc->name, "table") == 0 ||
          strcmp(tc->name, "tbody") == 0 || strcmp(tc->name, "tfoot") == 0 ||
          strcmp(tc->name, "thead") == 0 || strcmp(tc->name, "tr") == 0 ||
          strcmp(tc->name, "td") == 0 || strcmp(tc->name, "th") == 0)) ||
        (tc->type == FC_HTOK_END &&
         (strcmp(tc->name, "caption") == 0 || strcmp(tc->name, "table") == 0 ||
          strcmp(tc->name, "tbody") == 0 || strcmp(tc->name, "tfoot") == 0 ||
          strcmp(tc->name, "thead") == 0 || strcmp(tc->name, "tr") == 0 ||
          strcmp(tc->name, "td") == 0 || strcmp(tc->name, "th") == 0))) {
        if (tb_in_select_scope(tb, "select")) {
            tb_pop_until_tag(tb, "select");
            tb_reset_insertion_mode(tb);
            return 1;
        }
        return 0;
    }
    return tb_in_select(tb, tc);
}

static int tb_mode_after_body(fc_tb *tb, fc_html_token *tc) {
    if (tc->type == FC_HTOK_TEXT && tb_text_all_ws(tc->text, tc->text_len)) {
        return tb_in_body(tb, tc);
    }
    if (tc->type == FC_HTOK_COMMENT) {
        if (tb->root != FC_NONE_ID)
            fc_dom_append(tb->doc, tb->root, fc_dom_create(tb->doc, FC_NODE_COMMENT, 0u));
        return 0;
    }
    if (tc->type == FC_HTOK_DOCTYPE)
        return 0;
    if (tc->type == FC_HTOK_START && strcmp(tc->name, "html") == 0)
        return tb_in_body(tb, tc);
    if (tc->type == FC_HTOK_END && strcmp(tc->name, "html") == 0) {
        tb->mode = M_AFTER_AFTER_BODY;
        return 0;
    }
    if (tc->type == FC_HTOK_EOF)
        return 0;
    tb->mode = M_IN_BODY;
    return 1;
}

static int tb_mode_in_frameset(fc_tb *tb, fc_html_token *tc) {
    if (tc->type == FC_HTOK_TEXT && tb_text_all_ws(tc->text, tc->text_len)) {
        tb_insert_text(tb, tc->text, tc->text_len, 0);
        return 0;
    }
    if (tc->type == FC_HTOK_COMMENT) {
        tb_insert_comment(tb, tc->text, tc->text_len);
        return 0;
    }
    if (tc->type == FC_HTOK_DOCTYPE)
        return 0;
    if (tc->type == FC_HTOK_START) {
        if (strcmp(tc->name, "html") == 0)
            return tb_in_body(tb, tc);
        if (strcmp(tc->name, "frameset") == 0) {
            tb_insert_element(tb, tc, 1, 0);
            return 0;
        }
        if (strcmp(tc->name, "frame") == 0) {
            tb_insert_element(tb, tc, 0, 0);
            return 0;
        }
        if (strcmp(tc->name, "noframes") == 0)
            return tb_process_in_head_at(tb, tc);
        return 0;
    }
    if (tc->type == FC_HTOK_END && strcmp(tc->name, "frameset") == 0) {
        if (tb_is_tag(tb, tb_current(tb), "frameset")) {
            tb_pop(tb);
            if (!tb->fragment && !tb_is_tag(tb, tb_current(tb), "frameset"))
                tb->mode = M_AFTER_FRAMESET;
        }
        return 0;
    }
    return 0;
}

static int tb_mode_after_frameset(fc_tb *tb, fc_html_token *tc) {
    if (tc->type == FC_HTOK_TEXT && tb_text_all_ws(tc->text, tc->text_len)) {
        tb_insert_text(tb, tc->text, tc->text_len, 0);
        return 0;
    }
    if (tc->type == FC_HTOK_COMMENT) {
        tb_insert_comment(tb, tc->text, tc->text_len);
        return 0;
    }
    if (tc->type == FC_HTOK_DOCTYPE)
        return 0;
    if (tc->type == FC_HTOK_START && strcmp(tc->name, "html") == 0)
        return tb_in_body(tb, tc);
    if (tc->type == FC_HTOK_START && strcmp(tc->name, "noframes") == 0)
        return tb_process_in_head_at(tb, tc);
    if (tc->type == FC_HTOK_END && strcmp(tc->name, "html") == 0) {
        tb->mode = M_AFTER_AFTER_FRAMESET;
        return 0;
    }
    return 0;
}

static int tb_mode_after_after_body(fc_tb *tb, fc_html_token *tc) {
    if (tc->type == FC_HTOK_COMMENT) {
        if (tb->root != FC_NONE_ID) {
            fc_node_id id = fc_dom_create(tb->doc, FC_NODE_COMMENT, 0u);
            if (id != FC_NONE_ID) {
                if (tc->text_len > 0u && tc->text != (char *)0)
                    fc_dom_set_text(tb->doc, id, tc->text, tc->text_len);
                fc_dom_append(tb->doc, tb->root, id);
            }
        }
        return 0;
    }
    if (tc->type == FC_HTOK_DOCTYPE)
        return 0;
    if (tc->type == FC_HTOK_TEXT && tb_text_all_ws(tc->text, tc->text_len))
        return tb_in_body(tb, tc);
    if (tc->type == FC_HTOK_START && strcmp(tc->name, "html") == 0)
        return tb_in_body(tb, tc);
    if (tc->type == FC_HTOK_EOF)
        return 0;
    tb->mode = M_IN_BODY;
    return 1;
}

static int tb_mode_after_after_frameset(fc_tb *tb, fc_html_token *tc) {
    if (tc->type == FC_HTOK_COMMENT) {
        if (tb->root != FC_NONE_ID) {
            fc_node_id id = fc_dom_create(tb->doc, FC_NODE_COMMENT, 0u);
            if (id != FC_NONE_ID) {
                if (tc->text_len > 0u && tc->text != (char *)0)
                    fc_dom_set_text(tb->doc, id, tc->text, tc->text_len);
                fc_dom_append(tb->doc, tb->root, id);
            }
        }
        return 0;
    }
    if (tc->type == FC_HTOK_DOCTYPE)
        return 0;
    if (tc->type == FC_HTOK_TEXT && tb_text_all_ws(tc->text, tc->text_len))
        return tb_in_body(tb, tc);
    if (tc->type == FC_HTOK_START && strcmp(tc->name, "html") == 0)
        return tb_in_body(tb, tc);
    if (tc->type == FC_HTOK_START && strcmp(tc->name, "noframes") == 0)
        return tb_process_in_head_at(tb, tc);
    return 0;
}

static int tb_step(fc_tb *tb, fc_html_token *tc) {
    switch (tb->mode) {
    case M_INITIAL: return tb_mode_initial(tb, tc);
    case M_BEFORE_HTML: return tb_mode_before_html(tb, tc);
    case M_BEFORE_HEAD: return tb_mode_before_head(tb, tc);
    case M_IN_HEAD: return tb_in_head(tb, tc);
    case M_IN_HEAD_NOSCRIPT: return tb_in_head_noscript(tb, tc);
    case M_AFTER_HEAD: return tb_mode_after_head(tb, tc);
    case M_IN_BODY: return tb_in_body(tb, tc);
    case M_TEXT: return tb_in_text(tb, tc);
    case M_IN_TABLE: return tb_in_table(tb, tc);
    case M_IN_CAPTION: return tb_in_caption(tb, tc);
    case M_IN_COLUMN_GROUP: return tb_in_column_group(tb, tc);
    case M_IN_TABLE_BODY: return tb_in_table_body(tb, tc);
    case M_IN_ROW: return tb_in_row(tb, tc);
    case M_IN_CELL: return tb_in_cell(tb, tc);
    case M_IN_SELECT: return tb_in_select(tb, tc);
    case M_IN_SELECT_IN_TABLE: return tb_in_select_in_table(tb, tc);
    case M_IN_TEMPLATE: return tb_in_body(tb, tc);
    case M_AFTER_BODY: return tb_mode_after_body(tb, tc);
    case M_IN_FRAMESET: return tb_mode_in_frameset(tb, tc);
    case M_AFTER_FRAMESET: return tb_mode_after_frameset(tb, tc);
    case M_AFTER_AFTER_BODY: return tb_mode_after_after_body(tb, tc);
    case M_AFTER_AFTER_FRAMESET: return tb_mode_after_after_frameset(tb, tc);
    default: return 0;
    }
}

static void tb_run(fc_tb *tb) {
    fc_html_token tc;
    int guard;
    fc_html_token_init(&tc);
    for (;;) {
        int type;
        if (!fc_html_tok_next(&tb->tok, &tc))
            break;
        guard = 0;
        for (;;) {
            int again;
            type = tc.type;
            if (type == FC_HTOK_EOF) {
                if (tb->mode == M_TEXT) {
                    tb_pop(tb);
                    tb->mode = tb->original_mode;
                    continue;
                }
                if (tb->mode == M_IN_BODY || tb->mode == M_IN_TABLE ||
                    tb->mode == M_IN_TABLE_BODY || tb->mode == M_IN_ROW ||
                    tb->mode == M_IN_CELL || tb->mode == M_IN_CAPTION ||
                    tb->mode == M_IN_COLUMN_GROUP || tb->mode == M_IN_SELECT ||
                    tb->mode == M_IN_TEMPLATE) {
                    /* stop parsing */
                }
                break;
            }
            again = tb_step(tb, &tc);
            if (!again)
                break;
            guard++;
            if (guard > 64)
                break;
        }
        if (type == FC_HTOK_EOF)
            break;
    }
    fc_html_token_free(&tc);
}

static void tb_init(fc_tb *tb, fc_document *doc, const unsigned char *src, uint32_t len) {
    memset(tb, 0, sizeof(*tb));
    tb->doc = doc;
    tb->head = FC_NONE_ID;
    tb->form = FC_NONE_ID;
    tb->root = FC_NONE_ID;
    tb->override_target = FC_NONE_ID;
    tb->mode = M_INITIAL;
    tb->original_mode = M_INITIAL;
    tb->frameset_ok = 1;
    fc_html_tok_init(&tb->tok, src, len);
}

static void tb_free(fc_tb *tb) {
    fc_html_tok_free(&tb->tok);
    if (tb->stack != (fc_node_id *)0)
        free(tb->stack);
    if (tb->fmt != (fc_node_id *)0)
        free(tb->fmt);
    tb->stack = (fc_node_id *)0;
    tb->fmt = (fc_node_id *)0;
}

static fc_node_id tb_first_element_child(fc_tb *tb, fc_node_id parent) {
    const fc_node *pn = fc_dom_node(tb->doc, parent);
    fc_node_id cur;
    if (pn == (const fc_node *)0)
        return FC_NONE_ID;
    cur = pn->first_child;
    while (cur != FC_NONE_ID) {
        const fc_node *cn = fc_dom_node(tb->doc, cur);
        if (cn == (const fc_node *)0)
            break;
        if (cn->kind == FC_NODE_ELEMENT)
            return cur;
        cur = cn->next_sibling;
    }
    return FC_NONE_ID;
}

/* Parse decoded UTF-8 HTML bytes into doc. */
static int tb_parse_utf8(fc_document *doc, const char *utf8, uint32_t len,
                         int fragment, const char *context_tag,
                         fc_node_id *out_fragment, fc_html_error *err) {
    fc_tb tb;
    fc_node_id doc_node;
    if (fc_dom_reset(doc) != 0)
        return -1;
    doc_node = fc_dom_create(doc, FC_NODE_DOCUMENT, 0u);
    if (doc_node == FC_NONE_ID)
        return -1;
    tb_init(&tb, doc, (const unsigned char *)utf8, len);
    tb_push(&tb, doc_node);
    tb.fragment = fragment;
    if (fragment) {
        const char *ctx = context_tag == (const char *)0 ? "body" : context_tag;
        fc_node_id frag = fc_dom_create(doc, FC_NODE_FRAGMENT, 0u);
        if (frag == FC_NONE_ID) {
            tb_free(&tb);
            return -1;
        }
        tb.stack[0] = frag;
        tb.fragment = 1;
        tb.mode = M_IN_BODY;
        if (strcmp(ctx, "table") == 0)
            tb.mode = M_IN_TABLE;
        else if (strcmp(ctx, "tbody") == 0 || strcmp(ctx, "thead") == 0 || strcmp(ctx, "tfoot") == 0)
            tb.mode = M_IN_TABLE_BODY;
        else if (strcmp(ctx, "tr") == 0)
            tb.mode = M_IN_ROW;
        else if (strcmp(ctx, "td") == 0 || strcmp(ctx, "th") == 0)
            tb.mode = M_IN_CELL;
        else if (strcmp(ctx, "caption") == 0)
            tb.mode = M_IN_CAPTION;
        else if (strcmp(ctx, "colgroup") == 0)
            tb.mode = M_IN_COLUMN_GROUP;
        else if (strcmp(ctx, "select") == 0)
            tb.mode = M_IN_SELECT;
        else if (strcmp(ctx, "template") == 0)
            tb.mode = M_IN_TEMPLATE;
        fc_html_tok_set_last_start(&tb.tok, ctx);
        if (strcmp(ctx, "title") == 0 || strcmp(ctx, "textarea") == 0)
            fc_html_tok_set_content(&tb.tok, FC_CM_RCDATA);
        else if (strcmp(ctx, "style") == 0 || strcmp(ctx, "xmp") == 0 ||
                 strcmp(ctx, "iframe") == 0 || strcmp(ctx, "noembed") == 0 ||
                 strcmp(ctx, "noframes") == 0)
            fc_html_tok_set_content(&tb.tok, FC_CM_RAWTEXT);
        else if (strcmp(ctx, "script") == 0)
            fc_html_tok_set_content(&tb.tok, FC_CM_SCRIPT);
        else if (strcmp(ctx, "plaintext") == 0)
            fc_html_tok_set_content(&tb.tok, FC_CM_PLAINTEXT);
        if (out_fragment != (fc_node_id *)0)
            *out_fragment = frag;
    }
    tb_run(&tb);
    if (!fragment) {
        if (tb.root == FC_NONE_ID) {
            fc_node_id html = tb_first_element_child(&tb, doc_node);
            tb.root = html;
        }
        doc->root = tb.root;
    } else {
        doc->root = FC_NONE_ID;
    }
    if (err != (fc_html_error *)0) {
        err->line = tb.err_line;
        err->column = tb.err_col;
        err->message = tb.err_msg;
    }
    tb_free(&tb);
    return 0;
}

/* ---- public parse entry points (implemented here) ---- */

int fc_html_parse(fc_document *doc, const unsigned char *bytes, uint32_t len,
                  const char *content_type, fc_html_error *err) {
    char * CPLUS_NULLABLE utf8 = (char *)0;
    uint32_t ulen = 0u;
    int rc;
    if (doc == (fc_document *)0 || bytes == (const unsigned char *)0)
        return -1;
    if (err != (fc_html_error *)0) {
        err->line = 0u;
        err->column = 0u;
        err->message = (const char *)0;
    }
    if (fc_html_decode(bytes, len, content_type, &utf8, &ulen) != 0)
        return -1;
    rc = tb_parse_utf8(doc, utf8, ulen, 0, "", (fc_node_id *)0, err);
    if (utf8 != (char *)0)
        free(utf8);
    return rc;
}

int fc_html_parse_fragment(fc_document *doc, const char *context_tag,
                           const unsigned char *bytes, uint32_t len,
                           fc_node_id *out_fragment) {
    char * CPLUS_NULLABLE utf8 = (char *)0;
    uint32_t ulen = 0u;
    int rc;
    if (doc == (fc_document *)0 || bytes == (const unsigned char *)0)
        return -1;
    if (fc_utf8_decode_lossy(bytes, len, &utf8, &ulen) == 0u && utf8 == (char *)0)
        return -1;
    rc = tb_parse_utf8(doc, utf8, ulen, 1, context_tag, out_fragment, (fc_html_error *)0);
    if (utf8 != (char *)0)
        free(utf8);
    return rc;
}

/* ---- selftest (called by tests / integration owner) ---- */

static int fc_html_check(const char *name, int ok) {
    fprintf(stderr, "fc_html: %-36s %s\n", name, ok ? "ok" : "FAIL");
    return ok ? 0 : 1;
}

static uint32_t fc_html_ser_tmp(const fc_document *doc, fc_node_id node, fc_arena *a) {
    uint32_t n;
    fc_arena_reset(a);
    n = fc_html_serialize(doc, node, a);
    return n;
}

int fc_html_selftest(void) {
    int fails = 0;
    fc_intern intern;
    fc_document doc;
    fc_html_error err;
    fc_arena out;
    fc_node_id frag = FC_NONE_ID;
    const char *src;
    char decoded[128];
    char styles[256];
    char * CPLUS_NULLABLE utf8 = (char *)0;
    uint32_t ulen = 0u;
    uint32_t n = 0u;

    memset(&intern, 0, sizeof(intern));
    memset(&doc, 0, sizeof(doc));
    if (fc_intern_init(&intern) != 0)
        return 1;
    if (fc_dom_init(&doc, &intern) != 0)
        return 1;
    if (fc_arena_init(&out, 256u) != 0)
        return 1;

    src = "<!DOCTYPE html><html><head><title>T</title></head><body id=\"b\"><p>Hello <b>world</b></p><br><img src=\"x.png\"></body></html>";
    fails += fc_html_check("parse simple document",
                           fc_html_parse(&doc, (const unsigned char *)src, (uint32_t)strlen(src), "text/html", &err) == 0);
    fails += fc_html_check("root is html", doc.root != FC_NONE_ID && strcmp(fc_dom_tag(&doc, doc.root), "html") == 0);
    fails += fc_html_check("find_by_id body", fc_dom_find_by_id(&doc, "b") != FC_NONE_ID);
    n = fc_html_ser_tmp(&doc, 0u, &out);
    fails += fc_html_check("serialize round-trip",
                           n > 40u && strstr((const char *)out.data, "<title>T</title>") != (const char *)0 &&
                           strstr((const char *)out.data, "<p>Hello <b>world</b></p>") != (const char *)0 &&
                           strstr((const char *)out.data, "<img src=\"x.png\">") != (const char *)0);

    src = "<ul><li>one<li>two</ul><style>p{color:red}</style><script>if (a<b) x();</script>";
    fails += fc_html_check("parse auto-close + rawtext",
                           fc_html_parse(&doc, (const unsigned char *)src, (uint32_t)strlen(src), "text/html", &err) == 0);
    n = fc_html_ser_tmp(&doc, 0u, &out);
    fails += fc_html_check("li auto-close",
                           strstr((const char *)out.data, "<li>one</li><li>two</li>") != (const char *)0);
    fails += fc_html_check("rawtext script kept verbatim",
                           strstr((const char *)out.data, "<script>if (a<b) x();</script>") != (const char *)0);
    fails += fc_html_check("style text kept",
                           strstr((const char *)out.data, "<style>p{color:red}</style>") != (const char *)0);
    memset(styles, 0, sizeof(styles));
    n = fc_html_collect_style(&doc, styles, sizeof(styles));
    fails += fc_html_check("collect_style", n == 12u && strcmp(styles, "p{color:red}") == 0);

    src = "<table><tr><td>a<td>b</table>";
    fails += fc_html_check("parse table",
                           fc_html_parse(&doc, (const unsigned char *)src, (uint32_t)strlen(src), "text/html", &err) == 0);
    n = fc_html_ser_tmp(&doc, 0u, &out);
    fails += fc_html_check("implicit tbody/tr and cell auto-close",
                           strstr((const char *)out.data, "<tbody><tr><td>a</td><td>b</td></tr></tbody>") != (const char *)0);

    src = "<b>a<i>b</b>c</i>";
    fails += fc_html_check("parse misnesting",
                           fc_html_parse(&doc, (const unsigned char *)src, (uint32_t)strlen(src), "text/html", &err) == 0);
    n = fc_html_ser_tmp(&doc, 0u, &out);
    fails += fc_html_check("adoption agency repairs",
                           strstr((const char *)out.data, "<b>a<i>b</i></b><i>c</i>") != (const char *)0);

    src = "<!-- c --><p x=\"&amp;\">a &amp; b &lt; c &#65; &#x42; &copy;</p>";
    fails += fc_html_check("parse entities/comment",
                           fc_html_parse(&doc, (const unsigned char *)src, (uint32_t)strlen(src), "text/html", &err) == 0);
    n = fc_html_ser_tmp(&doc, 0u, &out);
    fails += fc_html_check("entity decoding",
                           strstr((const char *)out.data, "<!-- c -->") != (const char *)0 &&
                           strstr((const char *)out.data, "a &amp; b &lt; c A B \xC2\xA9") != (const char *)0 &&
                           strstr((const char *)out.data, "x=\"&amp;\"") != (const char *)0);

    n = fc_html_decode_entities("&amp;&lt;&gt;&quot;&copy;&eacute;&#65;&#x42;", 44u, decoded, sizeof(decoded));
    fails += fc_html_check("decode_entities", n == 10u && strcmp(decoded, "&<>\"\xC2\xA9\xC3\xA9" "AB") == 0);

    {
        unsigned char utf16[12] = {0xFF, 0xFE, 'h', 0, 'i', 0, 0xE9, 0, 0, 0, 0, 0};
        if (fc_html_decode(utf16, 8u, (const char *)0, &utf8, &ulen) == 0) {
            fails += fc_html_check("decode utf-16le BOM", ulen == 4u && strcmp(utf8, "hi\xC3\xA9") == 0);
            free(utf8);
            utf8 = (char *)0;
        } else {
            fails += fc_html_check("decode utf-16le BOM", 0);
        }
    }
    {
        src = "<meta charset=\"windows-1252\"><p>caf\xE9 \x80</p>";
        if (fc_html_decode((const unsigned char *)src, (uint32_t)strlen(src), (const char *)0, &utf8, &ulen) == 0) {
            fails += fc_html_check("decode meta windows-1252",
                                   strstr(utf8, "caf\xC3\xA9 \xE2\x82\xAC") != (char *)0);
            free(utf8);
            utf8 = (char *)0;
        } else {
            fails += fc_html_check("decode meta windows-1252", 0);
        }
    }
    {
        src = "text/html; charset=utf-8";
        if (fc_html_decode((const unsigned char *)"\xEF\xBB\xBFhi", 5u, src, &utf8, &ulen) == 0) {
            fails += fc_html_check("decode utf-8 BOM strip", ulen == 2u && strcmp(utf8, "hi") == 0);
            free(utf8);
            utf8 = (char *)0;
        } else {
            fails += fc_html_check("decode utf-8 BOM strip", 0);
        }
    }

    src = "a<em>b</em>";
    fails += fc_html_check("parse_fragment",
                           fc_html_parse_fragment(&doc, "div", (const unsigned char *)src, (uint32_t)strlen(src), &frag) == 0 &&
                           frag != FC_NONE_ID);
    n = fc_html_ser_tmp(&doc, frag, &out);
    fails += fc_html_check("fragment serialize", n == 11u && strcmp((const char *)out.data, "a<em>b</em>") == 0);

    src = "<svg xmlns=\"http://www.w3.org/2000/svg\"><path d=\"M0 0L10 10\"/><title>i</title></svg>";
    fails += fc_html_check("parse_xml",
                           fc_html_parse_xml(&doc, src, (uint32_t)strlen(src)) == 0 && doc.root != FC_NONE_ID &&
                           strcmp(fc_dom_tag(&doc, doc.root), "svg") == 0);
    n = fc_html_ser_tmp(&doc, 0u, &out);
    fails += fc_html_check("xml serialize",
                           strstr((const char *)out.data, "<path d=\"M0 0L10 10\"></path>") != (const char *)0);
    fails += fc_html_check("parse_xml rejects mismatch",
                           fc_html_parse_xml(&doc, "<a><b></a></b>", 13u) != 0);

    fc_arena_drop(&out);
    fc_dom_drop(&doc);
    fc_intern_drop(&intern);
    fprintf(stderr, "fc_html: %s (%d failure%s)\n", fails == 0 ? "PASS" : "FAIL", fails, fails == 1 ? "" : "s");
    return fails == 0 ? 0 : 1;
}
