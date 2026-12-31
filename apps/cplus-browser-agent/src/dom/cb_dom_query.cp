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

/* Trims ASCII whitespace from both ends of s[lo..hi). */
static void q_trim_range(const char *s, size_t *lo, size_t *hi) {
    while (*lo < *hi && q_isspace((unsigned char)s[*lo])) (*lo)++;
    while (*hi > *lo && q_isspace((unsigned char)s[*hi - 1])) (*hi)--;
}

/* Compares a[ao..ao+n) with b[bo..bo+n) byte for byte (index loops: the C+
 * pointer-formation check miscomputes the bound of a forwarded char
 * pointer, see cb_dom_query.cp notes). */
static int q_eq_at(const char *a, size_t ao, const char *b, size_t bo, size_t n) {
    size_t i;
    for (i = 0; i < n; i++) {
        if (a[ao + i] != b[bo + i]) return 0;
    }
    return 1;
}

static int q_ieqn_at(const char *a, const char *b, size_t bo, size_t n) {
    size_t i;
    for (i = 0; i < n; i++) {
        if (q_lower((unsigned char)a[i]) != q_lower((unsigned char)b[bo + i])) return 0;
    }
    return 1;
}

static void q_copy_at(char *dst, const char *src, size_t off, size_t n) {
    size_t i;
    for (i = 0; i < n; i++) dst[i] = src[off + i];
}

static int q_has_class(const CbDom *dom, uint32_t node, const char *s, size_t off, size_t len) {
    const char *cls = dom->attr(node, "class");
    size_t i = 0;
    while (cls[i]) {
        size_t start;
        while (cls[i] && q_isspace((unsigned char)cls[i])) i++;
        start = i;
        while (cls[i] && !q_isspace((unsigned char)cls[i])) i++;
        if (i - start == len && q_eq_at(cls, start, s, off, len)) return 1;
    }
    return 0;
}

/* Matches one compound selector (no combinators) over s[lo..hi). */
static int q_match_compound(const CbDom *dom, uint32_t node, const char *s, size_t lo, size_t hi) {
    size_t i;
    const char *tag;
    if (dom->node_const(node) == NULL || !dom->is_element(node)) return 0;
    q_trim_range(s, &lo, &hi);
    if (lo >= hi) return 0;
    i = lo;
    if (s[i] == '*') {
        i++;
    } else if (s[i] != '.' && s[i] != '#' && s[i] != '[') {
        size_t start = i;
        while (start < hi && s[start] != '.' && s[start] != '#' && s[start] != '[') start++;
        tag = dom->tag(node);
        if (strlen(tag) != start - lo || !q_ieqn_at(tag, s, lo, start - lo)) return 0;
        i = start;
    }
    while (i < hi) {
        if (s[i] == '.') {
            size_t start = ++i;
            while (i < hi && s[i] != '.' && s[i] != '#' && s[i] != '[') i++;
            if (!q_has_class(dom, node, s, start, i - start)) return 0;
        } else if (s[i] == '#') {
            size_t start = ++i;
            while (i < hi && s[i] != '.' && s[i] != '#' && s[i] != '[') i++;
            {
                const char *id = dom->attr(node, "id");
                if (strlen(id) != i - start || !q_eq_at(id, 0, s, start, i - start)) return 0;
            }
        } else if (s[i] == '[') {
            size_t start;
            size_t close;
            size_t j = i + 1;
            while (j < hi && s[j] != ']') j++;
            if (j >= hi) return 0;
            close = j;
            start = i + 1;
            {
                size_t eq = close;
                size_t k;
                for (k = start; k < close; k++) {
                    if (s[k] == '=' || s[k] == '~' || s[k] == '^' || s[k] == '$' || s[k] == '*') {
                        eq = k;
                        break;
                    }
                }
                if (eq == close) {
                    size_t nlo = start;
                    size_t nhi = close;
                    size_t nlen;
                    char name[128];
                    q_trim_range(s, &nlo, &nhi);
                    nlen = nhi - nlo;
                    if (nlen >= sizeof(name)) return 0;
                    q_copy_at(name, s, nlo, nlen);
                    name[nlen] = 0;
                    if (!dom->has_attr(node, name)) return 0;
                } else {
                    size_t nlo = start;
                    size_t nhi = eq;
                    size_t vlo;
                    size_t vhi;
                    size_t vlen;
                    size_t nlen;
                    int op;
                    char name[128];
                    const char *av;
                    size_t alen;
                    q_trim_range(s, &nlo, &nhi);
                    nlen = nhi - nlo;
                    if (nlen >= sizeof(name)) return 0;
                    q_copy_at(name, s, nlo, nlen);
                    name[nlen] = 0;
                    op = s[eq] == '=' ? '=' : (int)(unsigned char)s[eq];
                    vlo = eq + (op == '=' ? 1 : 2);
                    vhi = close;
                    q_trim_range(s, &vlo, &vhi);
                    if (vhi - vlo >= 2 && ((s[vlo] == '"' && s[vhi - 1] == '"') ||
                                           (s[vlo] == '\'' && s[vhi - 1] == '\''))) {
                        vlo++;
                        vhi--;
                    }
                    vlen = vhi - vlo;
                    if (!dom->has_attr(node, name)) return 0;
                    av = dom->attr(node, name);
                    alen = strlen(av);
                    if (op == '=') {
                        if (alen != vlen || !q_eq_at(av, 0, s, vlo, vlen)) return 0;
                    } else if (op == '~') {
                        size_t a = 0;
                        int ok = 0;
                        while (a < alen) {
                            size_t b;
                            while (a < alen && q_isspace((unsigned char)av[a])) a++;
                            b = a;
                            while (b < alen && !q_isspace((unsigned char)av[b])) b++;
                            if (b - a == vlen && q_eq_at(av, a, s, vlo, vlen)) {
                                ok = 1;
                                break;
                            }
                            a = b;
                        }
                        if (!ok) return 0;
                    } else if (op == '^') {
                        if (vlen > alen || !q_eq_at(av, 0, s, vlo, vlen)) return 0;
                    } else if (op == '$') {
                        if (vlen > alen || !q_eq_at(av, alen - vlen, s, vlo, vlen)) return 0;
                    } else if (op == '*') {
                        int found = 0;
                        size_t a;
                        if (vlen == 0) {
                            found = 1;
                        } else {
                            for (a = 0; a + vlen <= alen; a++) {
                                if (q_eq_at(av, a, s, vlo, vlen)) {
                                    found = 1;
                                    break;
                                }
                            }
                        }
                        if (!found) return 0;
                    }
                }
            }
            i = close + 1;
        } else if (q_isspace((unsigned char)s[i])) {
            /* shouldn't happen inside a compound, but tolerate */
            i++;
        } else {
            return 0;
        }
    }
    return 1;
}

/* Finds the rightmost top-level combinator (space or '>') inside s[lo..hi). */
static int q_split_complex(const char *s, size_t lo, size_t hi, size_t *left_len, char *comb,
                           size_t *right_start) {
    size_t depth = 0;
    size_t i;
    size_t split = hi;
    char split_comb = 0;
    for (i = lo; i < hi; i++) {
        if (s[i] == '[' || s[i] == '(') depth++;
        else if ((s[i] == ']' || s[i] == ')') && depth > 0) depth--;
        else if (depth == 0 && (s[i] == '>' || q_isspace((unsigned char)s[i]))) {
            /* Skip trailing whitespace: the split is the last combinator run. */
            size_t j = i;
            int has_gt = 0;
            while (j < hi && (s[j] == '>' || q_isspace((unsigned char)s[j]))) {
                if (s[j] == '>') has_gt = 1;
                j++;
            }
            if (j < hi) {
                split = i;
                split_comb = has_gt ? '>' : ' ';
                i = j - 1;
            }
        }
    }
    if (split == hi) return 0;
    *comb = split_comb;
    {
        size_t left_hi = split;
        while (left_hi > lo && q_isspace((unsigned char)s[left_hi - 1])) left_hi--;
        *left_len = left_hi - lo;
    }
    {
        size_t rs = split;
        while (rs < hi && (s[rs] == '>' || q_isspace((unsigned char)s[rs]))) rs++;
        *right_start = rs - lo;
    }
    return 1;
}

static int q_match_complex(const CbDom *dom, uint32_t node, const char *s, size_t lo, size_t hi) {
    size_t left_len = 0;
    size_t right_start = 0;
    char comb = 0;
    q_trim_range(s, &lo, &hi);
    if (lo >= hi) return 0;
    if (!q_split_complex(s, lo, hi, &left_len, &comb, &right_start)) {
        return q_match_compound(dom, node, s, lo, hi);
    }
    if (!q_match_compound(dom, node, s, lo + right_start, hi)) return 0;
    if (left_len == 0) return 0;
    if (comb == '>') {
        uint32_t parent = dom->parent(node);
        if (parent == CB_NODE_NONE) return 0;
        return q_match_complex(dom, parent, s, lo, lo + left_len);
    }
    {
        uint32_t anc = dom->parent(node);
        while (anc != CB_NODE_NONE) {
            if (q_match_complex(dom, anc, s, lo, lo + left_len)) return 1;
            anc = dom->parent(anc);
        }
    }
    return 0;
}

int cb_dom_matches_selector(const CbDom *dom, uint32_t node, const char *selector) {
    size_t depth = 0;
    size_t start = 0;
    size_t i = 0;
    if (!dom || !selector || node == CB_NODE_NONE || node >= dom->node_count) return 0;
    if (!dom->is_element(node)) return 0;
    while (selector[i]) {
        if (selector[i] == '[' || selector[i] == '(') depth++;
        else if ((selector[i] == ']' || selector[i] == ')') && depth > 0) depth--;
        else if (selector[i] == ',' && depth == 0) {
            if (q_match_complex(dom, node, selector, start, i)) return 1;
            start = i + 1;
        }
        i++;
    }
    if (q_match_complex(dom, node, selector, start, i)) return 1;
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
            out->push(id);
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
    list.init();
    cb_dom_query_selector(dom, root, selector, &list);
    if (list.count > 0) id = list.items[0];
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
    if (out->length() > 0 && out->cstr()[out->length() - 1] != '\n') {
        out->putc('\n');
    }
}

static void q_emit_text(CbBuf *out, const char *s) {
    size_t i = 0;
    int start_of_line = (out->length() == 0) || out->cstr()[out->length() - 1] == '\n';
    while (s[i]) {
        unsigned char c = (unsigned char)s[i];
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f') {
            if (!start_of_line) {
                out->putc(' ');
                start_of_line = 0;
            }
        } else {
            out->putc((char)c);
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
                const char *tag = dom->intern_str(n->tag);
                if (strcmp(tag, "br") == 0) {
                    q_emit_nl(out);
                } else if (q_is_block_tag(tag)) {
                    q_emit_nl(out);
                }
            }
            continue;
        }
        if (n->type == CB_NT_TEXT || n->type == CB_NT_CDATA) {
            q_emit_text(out, dom->intern_str(n->text));
            continue;
        }
        if (n->type == CB_NT_ELEMENT) {
            const char *tag = dom->intern_str(n->tag);
            if (q_skip_tag(tag) || dom->has_attr(f.node, "hidden")) continue;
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
