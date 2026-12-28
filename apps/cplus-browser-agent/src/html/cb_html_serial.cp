/* cb_html_serial.cp — HTML and XML serialization plus escaping helpers. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stddef.h>
#include "../include/cb_base.hp"
#include "../include/cb_dom.hp"
#include "../include/cb_html.hp"
#include "cb_html_internal.hp"

int cb_html_is_void_tag(const char *tag) {
    static const char *voids[] = {"area", "base", "basefont", "bgsound", "br", "col",
                                  "embed", "frame", "hr", "img", "input", "keygen",
                                  "link", "meta", "param", "source", "track", "wbr", NULL};
    int i;
    if (!tag) return 0;
    for (i = 0; voids[i] != NULL; i++) {
        if (strcmp(tag, voids[i]) == 0) return 1;
    }
    return 0;
}

int cb_html_is_rawtext_tag(const char *tag) {
    static const char *raw[] = {"script", "style", "xmp", "iframe", "noembed",
                                "noframes", "plaintext", "noscript", NULL};
    int i;
    if (!tag) return 0;
    for (i = 0; raw[i] != NULL; i++) {
        if (strcmp(tag, raw[i]) == 0) return 1;
    }
    return 0;
}

int cb_html_is_rcdata_tag(const char *tag) {
    if (!tag) return 0;
    return strcmp(tag, "title") == 0 || strcmp(tag, "textarea") == 0;
}

int cb_html_is_block_tag(const char *tag) {
    static const char *blocks[] = {
        "html", "body", "address", "article", "aside", "blockquote", "dd", "div", "dl", "dt",
        "fieldset", "figcaption", "figure", "footer", "form", "h1", "h2", "h3", "h4", "h5",
        "h6", "header", "hr", "li", "main", "nav", "ol", "p", "pre", "section", "table",
        "tbody", "td", "tfoot", "th", "thead", "tr", "ul", NULL};
    int i;
    if (!tag) return 0;
    for (i = 0; blocks[i] != NULL; i++) {
        if (strcmp(tag, blocks[i]) == 0) return 1;
    }
    return 0;
}

int cb_dom_is_tag(const CbDom *dom, uint32_t node, const char *tag) {
    const char *t;
    if (!dom || !tag) return 0;
    t = cb_dom_tag(dom, node);
    return strcmp(t, tag) == 0;
}

/* ------------------------------------------------------------------ */
/* Escaping                                                            */
/* ------------------------------------------------------------------ */

static void esc_common(CbBuf *out, const char *s, size_t len, int attr, int xml) {
    size_t i = 0;
    size_t start = 0;
    if (!s) return;
    while (i < len) {
        unsigned char c = (unsigned char)s[i];
        CPLUS_NULLABLE const char *rep = NULL;
        size_t skip = 1;
        if (c == '&') rep = "&amp;";
        else if (c == '<') rep = "&lt;";
        else if (c == '>') rep = "&gt;";
        else if (c == '"' && attr) rep = "&quot;";
        else if (c == '\r' && xml) rep = "&#13;";
        else if (c == '\n' && xml && attr) rep = "&#10;";
        else if (c == '\t' && xml && attr) rep = "&#9;";
        else if (c == 0xC2 && !xml && i + 1 < len && (unsigned char)s[i + 1] == 0xA0) {
            rep = "&nbsp;";
            skip = 2;
        }
        if (rep) {
            if (i > start) cb_buf_append(out, s + start, i - start);
            cb_buf_puts(out, rep);
            i += skip;
            start = i;
        } else {
            i++;
        }
    }
    if (start < len) cb_buf_append(out, s + start, len - start);
}

void cb_html_escape_text(CbBuf *out, const char *s, size_t len) {
    esc_common(out, s, len, 0, 0);
}

void cb_html_escape_attr(CbBuf *out, const char *s, size_t len) {
    esc_common(out, s, len, 1, 0);
}

/* ------------------------------------------------------------------ */
/* Serialization                                                       */
/* ------------------------------------------------------------------ */

static int ser_is_literal_parent(const CbDom *dom, uint32_t parent) {
    const CbNode *n;
    const char *tag;
    if (parent == CB_NODE_NONE) return 0;
    n = cb_dom_node_const(dom, parent);
    if (!n || n->type != CB_NT_ELEMENT) return 0;
    tag = cb_dom_tag(dom, parent);
    return cb_html_is_rawtext_tag(tag);
}

static int ser_is_void(const CbDom *dom, uint32_t node) {
    const char *tag;
    if (!cb_dom_is_element(dom, node)) return 0;
    tag = cb_dom_tag(dom, node);
    return cb_html_is_void_tag(tag);
}

static void ser_leaf(const CbDom *dom, uint32_t node, CbBuf *out, int xml) {
    const CbNode *n = cb_dom_node_const(dom, node);
    const char *text;
    if (!n) return;
    switch (n->type) {
        case CB_NT_TEXT:
            text = cb_dom_text(dom, node);
            if (!xml && ser_is_literal_parent(dom, n->parent)) {
                cb_buf_puts(out, text);
            } else {
                esc_common(out, text, strlen(text), 0, xml);
            }
            break;
        case CB_NT_CDATA:
            text = cb_dom_text(dom, node);
            if (xml) {
                cb_buf_puts(out, "<![CDATA[");
                cb_buf_puts(out, text);
                cb_buf_puts(out, "]]>");
            } else if (ser_is_literal_parent(dom, n->parent)) {
                cb_buf_puts(out, text);
            } else {
                esc_common(out, text, strlen(text), 0, xml);
            }
            break;
        case CB_NT_COMMENT:
            cb_buf_puts(out, "<!--");
            cb_buf_puts(out, cb_dom_text(dom, node));
            cb_buf_puts(out, "-->");
            break;
        case CB_NT_PI:
            cb_buf_puts(out, "<?");
            cb_buf_puts(out, cb_intern_str(&dom->intern, n->tag));
            if (cb_intern_len(&dom->intern, n->text) > 0) {
                cb_buf_putc(out, ' ');
                cb_buf_puts(out, cb_dom_text(dom, node));
            }
            cb_buf_puts(out, "?>");
            break;
        case CB_NT_DOCTYPE:
            cb_buf_puts(out, "<!DOCTYPE ");
            cb_buf_puts(out, cb_intern_str(&dom->intern, n->tag));
            cb_buf_putc(out, '>');
            break;
        default:
            break;
    }
}

typedef struct SerFrame {
    uint32_t node;
    int closing;
} SerFrame;

static void ser_push(CbBuf *out, uint32_t node) {
    (void)out;
    (void)node;
}

static void ser_open_tag(const CbDom *dom, uint32_t node, CbBuf *out, int xml) {
    const CbNode *n = cb_dom_node_const(dom, node);
    uint32_t i;
    const char *tag;
    const char *ns;
    if (!n) return;
    tag = cb_dom_tag(dom, node);
    ns = cb_intern_str(&dom->intern, n->ns);
    cb_buf_putc(out, '<');
    if (ns && ns[0]) {
        cb_buf_puts(out, ns);
        cb_buf_putc(out, ':');
    }
    cb_buf_puts(out, tag);
    for (i = 0; i < n->attr_count; i++) {
        const char *an = cb_dom_attr_name(dom, node, i);
        const char *av = cb_dom_attr_value_at(dom, node, i);
        cb_buf_putc(out, ' ');
        cb_buf_puts(out, an);
        cb_buf_puts(out, "=\"");
        esc_common(out, av, strlen(av), 1, xml);
        cb_buf_putc(out, '"');
    }
}

static void ser_node(const CbDom *dom, uint32_t root, CbBuf *out, int xml, int include_root) {
    SerFrame *stack;
    size_t sp = 0;
    size_t cap = 64;
    const CbNode *rn;
    if (!dom || !out || root == CB_NODE_NONE || root >= dom->node_count) return;
    rn = &dom->nodes[root];
    stack = (SerFrame *)malloc(cap * sizeof(SerFrame));
    if (!stack) return;
    if (rn->type == CB_NT_DOCUMENT || !include_root) {
        /* Push root as a "siblings" container by using a virtual frame: we
         * push its children in reverse so they drain in document order. */
        uint32_t child = rn->last_child;
        uint32_t count = 0;
        while (child != CB_NODE_NONE) {
            count++;
            child = dom->nodes[child].prev;
        }
        if (sp + count > cap) {
            SerFrame *grown;
            size_t ncap = cap;
            while (ncap < sp + count) ncap *= 2;
            grown = (SerFrame *)realloc(stack, ncap * sizeof(SerFrame));
            if (!grown) {
                free(stack);
                return;
            }
            stack = grown;
            cap = ncap;
        }
        child = rn->last_child;
        while (child != CB_NODE_NONE) {
            stack[sp].node = child;
            stack[sp].closing = 0;
            sp++;
            child = dom->nodes[child].prev;
        }
    } else {
        stack[sp].node = root;
        stack[sp].closing = 0;
        sp++;
    }
    while (sp > 0) {
        SerFrame f = stack[--sp];
        const CbNode *n = &dom->nodes[f.node];
        if (f.closing) {
            cb_buf_puts(out, "</");
            cb_buf_puts(out, cb_dom_tag(dom, f.node));
            cb_buf_putc(out, '>');
            continue;
        }
        if (n->type == CB_NT_ELEMENT) {
            ser_open_tag(dom, f.node, out, xml);
            if (xml && n->first_child == CB_NODE_NONE) {
                cb_buf_puts(out, "/>");
                continue;
            }
            cb_buf_putc(out, '>');
            if (!xml && ser_is_void(dom, f.node)) continue;
            {
                uint32_t child = n->last_child;
                uint32_t count = n->child_count + 1;
                if (sp + count > cap) {
                    SerFrame *grown;
                    size_t ncap = cap;
                    while (ncap < sp + count) ncap *= 2;
                    grown = (SerFrame *)realloc(stack, ncap * sizeof(SerFrame));
                    if (!grown) break;
                    stack = grown;
                    cap = ncap;
                }
                if (!xml || n->first_child != CB_NODE_NONE) {
                    stack[sp].node = f.node;
                    stack[sp].closing = 1;
                    sp++;
                }
                while (child != CB_NODE_NONE) {
                    stack[sp].node = child;
                    stack[sp].closing = 0;
                    sp++;
                    child = dom->nodes[child].prev;
                }
            }
            continue;
        }
        if (n->type == CB_NT_DOCUMENT) {
            uint32_t child = n->last_child;
            uint32_t count = n->child_count;
            if (sp + count > cap) {
                SerFrame *grown;
                size_t ncap = cap;
                while (ncap < sp + count) ncap *= 2;
                grown = (SerFrame *)realloc(stack, ncap * sizeof(SerFrame));
                if (!grown) break;
                stack = grown;
                cap = ncap;
            }
            while (child != CB_NODE_NONE) {
                stack[sp].node = child;
                stack[sp].closing = 0;
                sp++;
                child = dom->nodes[child].prev;
            }
            continue;
        }
        ser_leaf(dom, f.node, out, xml);
    }
    free(stack);
}

void cb_html_serialize(const CbDom *dom, uint32_t node, CbBuf *out) {
    ser_node(dom, node, out, 0, 1);
}

void cb_html_serialize_children(const CbDom *dom, uint32_t node, CbBuf *out) {
    const CbNode *n;
    uint32_t child;
    uint32_t *list;
    uint32_t count = 0;
    uint32_t i;
    if (!dom || !out || node == CB_NODE_NONE || node >= dom->node_count) return;
    n = &dom->nodes[node];
    if (n->child_count == 0) return;
    list = (uint32_t *)malloc((size_t)n->child_count * sizeof(uint32_t));
    if (!list) return;
    child = n->first_child;
    while (child != CB_NODE_NONE && count < n->child_count) {
        list[count++] = child;
        child = dom->nodes[child].next;
    }
    for (i = 0; i < count; i++) {
        cb_html_serialize(dom, list[i], out);
    }
    free(list);
}

void cb_html_serialize_xml(const CbDom *dom, uint32_t node, CbBuf *out) {
    ser_node(dom, node, out, 1, 1);
}
