/* cb_dom_query.cp — selector subset and innerText helper (see cb_dom_query.hp). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stddef.h>
#include "../include/cb_base.hp"
#include "../include/cb_dom.hp"
#include "cb_dom_query.hp"

static int q_isspace(int c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

static int q_lower(int c) {
    if (c >= 'A' && c <= 'Z') return c + 32;
    return c;
}

static int q_ieqn(const char *a, const char *b, size_t n) {
    size_t i;
    for (i = 0; i < n; i++) {
        if (q_lower((unsigned char)a[i]) != q_lower((unsigned char)b[i])) return 0;
    }
    return 1;
}

static const char *q_trim_left(const char *s, const char *end) {
    while (s < end && q_isspace((unsigned char)*s)) s++;
    return s;
}

static const char *q_trim_right(const char *s, const char *start) {
    while (start > s && q_isspace((unsigned char)start[-1])) start--;
    return start;
}

static int q_has_class(const CbDom *dom, uint32_t node, const char *name, size_t len) {
    const char *cls = cb_dom_attr(dom, node, "class");
    size_t i = 0;
    while (cls[i]) {
        size_t start;
        while (cls[i] && q_isspace((unsigned char)cls[i])) i++;
        start = i;
        while (cls[i] && !q_isspace((unsigned char)cls[i])) i++;
        if (i - start == len && memcmp(cls + start, name, len) == 0) return 1;
    }
    return 0;
}

/* Matches one compound selector (no combinators). */
static int q_match_compound(const CbDom *dom, uint32_t node, const char *s, size_t len) {
    size_t i = 0;
    const char *tag;
    if (cb_dom_node_const(dom, node) == NULL || !cb_dom_is_element(dom, node)) return 0;
    {
        const char *end = s + len;
        s = q_trim_left(s, end);
        end = q_trim_right(s, end);
        len = (size_t)(end - s);
    }
    if (len == 0) return 0;
    /* Leading tag name or '*' */
    if (s[0] == '*') {
        i = 1;
    } else if (s[0] != '.' && s[0] != '#' && s[0] != '[') {
        size_t start = 0;
        while (start < len && s[start] != '.' && s[start] != '#' && s[start] != '[') start++;
        tag = cb_dom_tag(dom, node);
        if (strlen(tag) != start || !q_ieqn(tag, s, start)) return 0;
        i = start;
    }
    while (i < len) {
        if (s[i] == '.') {
            size_t start = ++i;
            while (i < len && s[i] != '.' && s[i] != '#' && s[i] != '[') i++;
            if (!q_has_class(dom, node, s + start, i - start)) return 0;
        } else if (s[i] == '#') {
            size_t start = ++i;
            while (i < len && s[i] != '.' && s[i] != '#' && s[i] != '[') i++;
            {
                const char *id = cb_dom_attr(dom, node, "id");
                if (strlen(id) != i - start || memcmp(id, s + start, i - start) != 0) return 0;
            }
        } else if (s[i] == '[') {
            size_t start;
            const char *close;

            /* find the closing bracket */
            {
                size_t j = i + 1;
                while (j < len && s[j] != ']') j++;
                if (j >= len) return 0;
                close = s + j;
            }
            start = ++i;
            {
                CPLUS_NULLABLE const char *eq = NULL;
                size_t j;
                for (j = start; j < (size_t)(close - s); j++) {
                    if (s[j] == '=' || s[j] == '~' || s[j] == '^' || s[j] == '$' || s[j] == '*') {
                        eq = s + j;
                        break;
                    }
                }
                if (!eq) {
                    size_t nlen;
                    const char *nm = q_trim_left(s + start, close);
                    nlen = (size_t)(q_trim_right(nm, close) - nm);
                    {
                        char name[128];
                        if (nlen >= sizeof(name)) return 0;
                        memcpy(name, nm, nlen);
                        name[nlen] = 0;
                        if (!cb_dom_has_attr(dom, node, name)) return 0;
                    }
                } else {
                    int op = 0;
                    size_t nlen;
                    size_t vstart;
                    const char *nm = q_trim_left(s + start, eq);
                    const char *val;
                    size_t vlen;
                    char name[128];
                    nlen = (size_t)(q_trim_right(nm, eq) - nm);
                    if (nlen >= sizeof(name)) return 0;
                    memcpy(name, nm, nlen);
                    name[nlen] = 0;
                    if (*eq == '=') {
                        op = '=';
                    } else {
                        op = (int)(unsigned char)*eq;
                    }
                    vstart = (size_t)(eq - s) + (op == '=' ? 1 : 2);
                    val = q_trim_left(s + vstart, close);
                    val = q_trim_left(val, close);
                    vlen = (size_t)(q_trim_right(val, close) - val);
                    if (vlen >= 2 && ((val[0] == '"' && val[vlen - 1] == '"') ||
                                      (val[0] == '\'' && val[vlen - 1] == '\''))) {
                        val++;
                        vlen -= 2;
                    }
                    if (!cb_dom_has_attr(dom, node, name)) return 0;
                    {
                        const char *av = cb_dom_attr(dom, node, name);
                        size_t alen = strlen(av);
                        if (op == '=') {
                            if (alen != vlen || memcmp(av, val, vlen) != 0) return 0;
                        } else if (op == '~') {
                            size_t a = 0;
                            int ok = 0;
                            while (a < alen) {
                                size_t b;
                                while (a < alen && q_isspace((unsigned char)av[a])) a++;
                                b = a;
                                while (b < alen && !q_isspace((unsigned char)av[b])) b++;
                                if (b - a == vlen && memcmp(av + a, val, vlen) == 0) {
                                    ok = 1;
                                    break;
                                }
                                a = b;
                            }
                            if (!ok) return 0;
                        } else if (op == '^') {
                            if (vlen > alen || memcmp(av, val, vlen) != 0) return 0;
                        } else if (op == '$') {
                            if (vlen > alen || memcmp(av + alen - vlen, val, vlen) != 0) return 0;
                        } else if (op == '*') {
                            int found = 0;
                            size_t a;
                            if (vlen == 0) {
                                found = 1;
                            } else {
                                for (a = 0; a + vlen <= alen; a++) {
                                    if (memcmp(av + a, val, vlen) == 0) {
                                        found = 1;
                                        break;
                                    }
                                }
                            }
                            if (!found) return 0;
                        }
                    }
                }
            }
            i = (size_t)(close - s) + 1;
        } else if (q_isspace((unsigned char)s[i])) {
            /* shouldn't happen inside a compound, but tolerate */
            i++;
        } else {
            return 0;
        }
    }
    return 1;
}

/* Finds the rightmost top-level combinator (space or '>') in [s, s+len). */
static int q_split_complex(const char *s, size_t len, size_t *left_len, char *comb,
                           size_t *right_start) {
    size_t depth = 0;
    size_t i;
    size_t split = (size_t)-1;
    char split_comb = 0;
    for (i = 0; i < len; i++) {
        if (s[i] == '[' || s[i] == '(') depth++;
        else if ((s[i] == ']' || s[i] == ')') && depth > 0) depth--;
        else if (depth == 0 && (s[i] == '>' || q_isspace((unsigned char)s[i]))) {
            /* Skip trailing whitespace: the split is the last combinator run. */
            size_t j = i;
            int has_gt = 0;
            while (j < len && (s[j] == '>' || q_isspace((unsigned char)s[j]))) {
                if (s[j] == '>') has_gt = 1;
                j++;
            }
            if (j < len) {
                split = i;
                split_comb = has_gt ? '>' : ' ';
                i = j - 1;
            }
        }
    }
    if (split == (size_t)-1) return 0;
    *comb = split_comb;
    {
        const char *lend = q_trim_right(s, s + split);
        *left_len = (size_t)(lend - s);
    }
    {
        const char *rs = q_trim_left(s + split, s + len);
        /* skip over > and spaces */
        while (rs < s + len && (*rs == '>' || q_isspace((unsigned char)*rs))) rs++;
        *right_start = (size_t)(rs - s);
    }
    return 1;
}

static int q_match_complex(const CbDom *dom, uint32_t node, const char *s, size_t len) {
    size_t left_len = 0;
    size_t right_start = 0;
    char comb = 0;
    {
        const char *end = s + len;
        s = q_trim_left(s, end);
        end = q_trim_right(s, end);
        len = (size_t)(end - s);
    }
    if (len == 0) return 0;
    if (!q_split_complex(s, len, &left_len, &comb, &right_start)) {
        return q_match_compound(dom, node, s, len);
    }
    if (!q_match_compound(dom, node, s + right_start, len - right_start)) return 0;
    if (left_len == 0) return 0;
    if (comb == '>') {
        uint32_t parent = cb_dom_parent(dom, node);
        if (parent == CB_NODE_NONE) return 0;
        return q_match_complex(dom, parent, s, left_len);
    }
    {
        uint32_t anc = cb_dom_parent(dom, node);
        while (anc != CB_NODE_NONE) {
            if (q_match_complex(dom, anc, s, left_len)) return 1;
            anc = cb_dom_parent(dom, anc);
        }
    }
    return 0;
}

int cb_dom_matches_selector(const CbDom *dom, uint32_t node, const char *selector) {
    const char *s = selector;
    size_t depth = 0;
    const char *start;
    if (!dom || !selector || node == CB_NODE_NONE || node >= dom->node_count) return 0;
    if (!cb_dom_is_element(dom, node)) return 0;
    start = s;
    while (*s) {
        if (*s == '[' || *s == '(') depth++;
        else if ((*s == ']' || *s == ')') && depth > 0) depth--;
        else if (*s == ',' && depth == 0) {
            size_t len = (size_t)(s - start);
            if (q_match_complex(dom, node, start, len)) return 1;
            start = s + 1;
        }
        s++;
    }
    if (q_match_complex(dom, node, start, (size_t)(s - start))) return 1;
    return 0;
}

void cb_dom_query_selector(const CbDom *dom, uint32_t root, const char *selector, CbNodeList *out) {
    uint32_t *stack;
    size_t sp = 0;
    size_t cap = 64;
    if (!dom || !selector || !out || root == CB_NODE_NONE || root >= dom->node_count) return;
    stack = (uint32_t *)malloc(cap * sizeof(uint32_t));
    if (!stack) return;
    stack[sp++] = root;
    while (sp > 0) {
        uint32_t id = stack[--sp];
        const CbNode *n = &dom->nodes[id];
        if (n->type == CB_NT_ELEMENT && cb_dom_matches_selector(dom, id, selector)) {
            cb_node_list_push(out, id);
        }
        {
            uint32_t child = n->last_child;
            uint32_t count = n->child_count;
            if (sp + count > cap) {
                uint32_t *grown;
                size_t ncap = cap;
                while (ncap < sp + count) ncap *= 2;
                grown = (uint32_t *)realloc(stack, ncap * sizeof(uint32_t));
                if (!grown) break;
                stack = grown;
                cap = ncap;
            }
            while (child != CB_NODE_NONE) {
                stack[sp++] = child;
                child = dom->nodes[child].prev;
            }
        }
    }
    free(stack);
}

uint32_t cb_dom_query_first(const CbDom *dom, uint32_t root, const char *selector) {
    CbNodeList list;
    uint32_t id = CB_NODE_NONE;
    cb_node_list_init(&list);
    cb_dom_query_selector(dom, root, selector, &list);
    if (list.count > 0) id = list.items[0];
    cb_node_list_drop(&list);
    return id;
}

static int q_is_block_tag(const char *tag) {
    static const char *blocks[] = {
        "html", "body", "address", "article", "aside", "blockquote", "dd", "div", "dl",
        "dt", "fieldset", "figcaption", "figure", "footer", "form", "h1", "h2", "h3",
        "h4", "h5", "h6", "header", "hr", "li", "main", "nav", "ol", "p", "pre",
        "section", "table", "tbody", "td", "tfoot", "th", "thead", "tr", "ul", NULL};
    int i;
    for (i = 0; blocks[i] != NULL; i++) {
        if (strcmp(tag, blocks[i]) == 0) return 1;
    }
    return 0;
}

static int q_skip_tag(const char *tag) {
    return strcmp(tag, "script") == 0 || strcmp(tag, "style") == 0 ||
           strcmp(tag, "template") == 0 || strcmp(tag, "head") == 0 ||
           strcmp(tag, "noscript") == 0 || strcmp(tag, "title") == 0;
}

typedef struct QFrame {
    uint32_t node;
    int close;
} QFrame;

static void q_emit_nl(CbBuf *out) {
    if (cb_buf_len(out) > 0 && cb_buf_cstr(out)[cb_buf_len(out) - 1] != '\n') {
        cb_buf_putc(out, '\n');
    }
}

static void q_emit_text(CbBuf *out, const char *s) {
    size_t i = 0;
    int start_of_line = (cb_buf_len(out) == 0) || cb_buf_cstr(out)[cb_buf_len(out) - 1] == '\n';
    while (s[i]) {
        unsigned char c = (unsigned char)s[i];
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f') {
            if (!start_of_line) {
                cb_buf_putc(out, ' ');
                start_of_line = 0;
            }
        } else {
            cb_buf_putc(out, (char)c);
            start_of_line = 0;
        }
        i++;
    }
}

void cb_dom_inner_text(const CbDom *dom, uint32_t node, CbBuf *out) {
    QFrame *stack;
    size_t sp = 0;
    size_t cap = 64;
    if (!dom || !out || node == CB_NODE_NONE || node >= dom->node_count) return;
    stack = (QFrame *)malloc(cap * sizeof(QFrame));
    if (!stack) return;
    stack[sp].node = node;
    stack[sp].close = 0;
    sp++;
    while (sp > 0) {
        QFrame f = stack[--sp];
        const CbNode *n = &dom->nodes[f.node];
        if (f.close) {
            if (n->type == CB_NT_ELEMENT) {
                const char *tag = cb_intern_str(&dom->intern, n->tag);
                if (strcmp(tag, "br") == 0) {
                    q_emit_nl(out);
                } else if (q_is_block_tag(tag)) {
                    q_emit_nl(out);
                }
            }
            continue;
        }
        if (n->type == CB_NT_TEXT || n->type == CB_NT_CDATA) {
            q_emit_text(out, cb_intern_str(&dom->intern, n->text));
            continue;
        }
        if (n->type == CB_NT_ELEMENT) {
            const char *tag = cb_intern_str(&dom->intern, n->tag);
            if (q_skip_tag(tag) || cb_dom_has_attr(dom, f.node, "hidden")) continue;
            if (strcmp(tag, "br") == 0) {
                q_emit_nl(out);
                continue;
            }
            if (q_is_block_tag(tag)) q_emit_nl(out);
            if (sp + 2 > cap) {
                QFrame *grown;
                size_t ncap = cap;
                while (ncap < sp + 2) ncap *= 2;
                grown = (QFrame *)realloc(stack, ncap * sizeof(QFrame));
                if (!grown) break;
                stack = grown;
                cap = ncap;
            }
            stack[sp].node = f.node;
            stack[sp].close = 1;
            sp++;
            {
                /* Push children in reverse */
                uint32_t child = n->last_child;
                uint32_t count = 0;
                uint32_t cur;
                while (child != CB_NODE_NONE) {
                    count++;
                    child = dom->nodes[child].prev;
                }
                if (sp + count > cap) {
                    QFrame *grown;
                    size_t ncap = cap;
                    while (ncap < sp + count) ncap *= 2;
                    grown = (QFrame *)realloc(stack, ncap * sizeof(QFrame));
                    if (!grown) continue;
                    stack = grown;
                    cap = ncap;
                }
                child = n->last_child;
                for (cur = 0; cur < count; cur++) {
                    stack[sp].node = child;
                    stack[sp].close = 0;
                    sp++;
                    child = dom->nodes[child].prev;
                }
            }
            continue;
        }
        if (n->type == CB_NT_DOCUMENT) {
            uint32_t child = n->last_child;
            uint32_t count = 0;
            uint32_t cur;
            while (child != CB_NODE_NONE) {
                count++;
                child = dom->nodes[child].prev;
            }
            if (sp + count > cap) {
                QFrame *grown;
                size_t ncap = cap;
                while (ncap < sp + count) ncap *= 2;
                grown = (QFrame *)realloc(stack, ncap * sizeof(QFrame));
                if (!grown) break;
                stack = grown;
                cap = ncap;
            }
            child = n->last_child;
            for (cur = 0; cur < count; cur++) {
                stack[sp].node = child;
                stack[sp].close = 0;
                sp++;
                child = dom->nodes[child].prev;
            }
        }
    }
    free(stack);
}
