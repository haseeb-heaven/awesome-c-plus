/* cb_extract_util.cp — element classification, text helpers, visibility. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "../include/cb_extract.hp"
#include "cb_extract_int.h"

int cbx_streq(const char *a, const char *b) {
    if (!a || !b) return 0;
    return strcmp(a, b) == 0;
}

static unsigned char cbx_lower_c(unsigned char c) {
    if (c >= 'A' && c <= 'Z') return (unsigned char)(c + 32);
    return c;
}

int cbx_is_ws(unsigned char c) {
    return c == ' ' || (c >= 9 && c <= 13 && c != 11);
}

int cbx_is_word_byte(unsigned char c) {
    return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c >= 128;
}

int cbx_streq_ci(const char *a, const char *b) {
    size_t i;
    if (!a || !b) return 0;
    for (i = 0; a[i] && b[i]; i++) {
        if (cbx_lower_c((unsigned char)a[i]) != cbx_lower_c((unsigned char)b[i])) return 0;
    }
    return a[i] == 0 && b[i] == 0;
}

int cbx_prefix_ci(const char *s, const char *prefix) {
    size_t i;
    if (!s || !prefix) return 0;
    for (i = 0; prefix[i]; i++) {
        if (!s[i]) return 0;
        if (cbx_lower_c((unsigned char)s[i]) != cbx_lower_c((unsigned char)prefix[i])) return 0;
    }
    return 1;
}

const char *cbx_attr(const CbDom *dom, uint32_t node, const char *name) {
    const char *v = cb_dom_attr(dom, node, name);
    return v ? v : "";
}

const char *cbx_tag_name(const CbDom *dom, uint32_t node) {
    const char *t = cb_dom_tag(dom, node);
    return t ? t : "";
}

static int cbx_name_in(const char *name, const char *const *list) {
    size_t i;
    for (i = 0; list[i]; i++) {
        if (strcmp(name, list[i]) == 0) return 1;
    }
    return 0;
}

static const char *const CBX_BLOCK_NAMES[] = {
    "html", "body", "article", "section", "nav", "aside", "hgroup", "header",
    "footer", "address", "figure", "main", "search", "div", "form", "fieldset",
    "legend", "details", "center", "multicol", "marquee", "frameset", NULL
};

static const char *const CBX_SKIP_NAMES[] = {
    "head", "title", "base", "link", "meta", "style", "template", "noscript",
    "datalist", "select", "progress", "meter", "canvas", "param", "source",
    "track", "area", "col", "colgroup", "noframes", "noembed", "frame",
    "bgsound", "basefont", "wbr", "textarea", "rp", NULL
};

static const char *const CBX_PRE_NAMES[] = {"pre", "listing", "xmp", "plaintext", NULL};
static const char *const CBX_UL_NAMES[] = {"ul", "menu", "dir", NULL};
static const char *const CBX_EM_NAMES[] = {"em", "i", "cite", "dfn", "var", NULL};
static const char *const CBX_STRONG_NAMES[] = {"strong", "b", NULL};
static const char *const CBX_DEL_NAMES[] = {"s", "del", "strike", NULL};
static const char *const CBX_CODE_NAMES[] = {"code", "tt", "samp", NULL};
static const char *const CBX_ABBR_NAMES[] = {"abbr", "acronym", NULL};
static const char *const CBX_RT_NAMES[] = {"rt", "rtc", NULL};
static const char *const CBX_MEDIA_NAMES[] = {"iframe", "embed", "object", "video", "audio", NULL};
static const char *const CBX_ROWGROUP_NAMES[] = {"tbody", "thead", "tfoot", NULL};
static const char *const CBX_CELL_NAMES[] = {"td", "th", NULL};

CbxTag cbx_tag_of(const CbDom *dom, uint32_t node) {
    const CbNode *n = cb_dom_node_const(dom, node);
    const char *name;
    if (!n || n->type != CB_NT_ELEMENT) return CBX_TAG_INLINE;
    name = cbx_tag_name(dom, node);
    if (cbx_name_in(name, CBX_SKIP_NAMES)) return CBX_TAG_SKIP;
    if (cbx_name_in(name, CBX_BLOCK_NAMES)) return CBX_TAG_BLOCK;
    if (strcmp(name, "p") == 0) return CBX_TAG_P;
    if (name[0] == 'h' && name[1] >= '1' && name[1] <= '6' && name[2] == 0) return CBX_TAG_HEADING;
    if (strcmp(name, "hr") == 0) return CBX_TAG_HR;
    if (strcmp(name, "br") == 0) return CBX_TAG_BR;
    if (cbx_name_in(name, CBX_PRE_NAMES)) return CBX_TAG_PRE;
    if (strcmp(name, "blockquote") == 0) return CBX_TAG_QUOTE;
    if (strcmp(name, "ol") == 0) return CBX_TAG_OL;
    if (cbx_name_in(name, CBX_UL_NAMES)) return CBX_TAG_UL;
    if (strcmp(name, "li") == 0) return CBX_TAG_LI;
    if (strcmp(name, "dl") == 0) return CBX_TAG_DL;
    if (strcmp(name, "dt") == 0) return CBX_TAG_DT;
    if (strcmp(name, "dd") == 0) return CBX_TAG_DD;
    if (strcmp(name, "figcaption") == 0) return CBX_TAG_FIGCAPTION;
    if (strcmp(name, "a") == 0) return CBX_TAG_A;
    if (cbx_name_in(name, CBX_EM_NAMES)) return CBX_TAG_EM;
    if (cbx_name_in(name, CBX_STRONG_NAMES)) return CBX_TAG_STRONG;
    if (cbx_name_in(name, CBX_DEL_NAMES)) return CBX_TAG_DEL;
    if (cbx_name_in(name, CBX_CODE_NAMES)) return CBX_TAG_CODE;
    if (strcmp(name, "sub") == 0) return CBX_TAG_SUB;
    if (strcmp(name, "sup") == 0) return CBX_TAG_SUP;
    if (strcmp(name, "kbd") == 0) return CBX_TAG_KBD;
    if (strcmp(name, "q") == 0) return CBX_TAG_Q;
    if (cbx_name_in(name, CBX_ABBR_NAMES)) return CBX_TAG_ABBR;
    if (strcmp(name, "ruby") == 0) return CBX_TAG_RUBY;
    if (cbx_name_in(name, CBX_RT_NAMES)) return CBX_TAG_RT;
    if (strcmp(name, "img") == 0) return CBX_TAG_IMG;
    if (cbx_name_in(name, CBX_MEDIA_NAMES)) return CBX_TAG_MEDIA;
    if (strcmp(name, "table") == 0) return CBX_TAG_TABLE;
    if (strcmp(name, "caption") == 0) return CBX_TAG_CAPTION;
    if (cbx_name_in(name, CBX_ROWGROUP_NAMES)) return CBX_TAG_ROWGROUP;
    if (strcmp(name, "tr") == 0) return CBX_TAG_TR;
    if (cbx_name_in(name, CBX_CELL_NAMES)) return CBX_TAG_CELL;
    if (strcmp(name, "summary") == 0) return CBX_TAG_SUMMARY;
    if (strcmp(name, "dialog") == 0) return CBX_TAG_DIALOG;
    if (strcmp(name, "input") == 0) return CBX_TAG_INPUT;
    if (strcmp(name, "button") == 0) return CBX_TAG_BUTTON;
    if (strcmp(name, "label") == 0) return CBX_TAG_LABEL;
    if (strcmp(name, "script") == 0) return CBX_TAG_SCRIPT;
    if (strcmp(name, "svg") == 0) return CBX_TAG_SVG;
    if (strcmp(name, "math") == 0) return CBX_TAG_MATH;
    if (strcmp(name, "mjx-container") == 0) return CBX_TAG_MJX;
    return CBX_TAG_INLINE;
}

int cbx_breaks_line(CbxTag t) {
    return t == CBX_TAG_BLOCK || t == CBX_TAG_P || t == CBX_TAG_LI || t == CBX_TAG_TR ||
           t == CBX_TAG_PRE || t == CBX_TAG_HEADING || t == CBX_TAG_UL || t == CBX_TAG_OL ||
           t == CBX_TAG_TABLE;
}

int cbx_breaks_any(CbxTag t) {
    if (cbx_breaks_line(t)) return 1;
    return t == CBX_TAG_QUOTE || t == CBX_TAG_DL || t == CBX_TAG_DT || t == CBX_TAG_DD ||
           t == CBX_TAG_FIGCAPTION || t == CBX_TAG_HR || t == CBX_TAG_SUMMARY ||
           t == CBX_TAG_CAPTION;
}

int cbx_is_block_tag(CbxTag t) {
    return t == CBX_TAG_BLOCK || t == CBX_TAG_P || t == CBX_TAG_HEADING || t == CBX_TAG_UL ||
           t == CBX_TAG_OL || t == CBX_TAG_TABLE || t == CBX_TAG_PRE || t == CBX_TAG_QUOTE ||
           t == CBX_TAG_DL || t == CBX_TAG_FIGCAPTION;
}

void cbx_collapse(const char *s, size_t len, CbBuf *out) {
    size_t i = 0;
    int any = 0;
    while (i < len) {
        while (i < len && cbx_is_ws((unsigned char)s[i])) i++;
        if (i >= len) break;
        if (any) cb_buf_putc(out, ' ');
        while (i < len && !cbx_is_ws((unsigned char)s[i])) {
            cb_buf_putc(out, s[i]);
            i++;
        }
        any = 1;
    }
}

void cbx_json_append(CbBuf *b, const char *s) {
    if (!s) s = "";
    cb_buf_append_json_string(b, s, strlen(s));
}

/* ------------------------------------------------------------------ */
/* Visibility                                                          */
/* ------------------------------------------------------------------ */

static int cbx_style_hides(const char *sty) {
    size_t i, j;
    if (!sty) return 0;
    for (i = 0; sty[i]; i++) {
        static const char *needles[] = {"display:none", "visibility:hidden", "content-visibility:hidden", NULL};
        int k;
        for (k = 0; needles[k]; k++) {
            const char *nd = needles[k];
            j = 0;
            while (nd[j] && sty[i + j]) {
                unsigned char c = (unsigned char)sty[i + j];
                if (cbx_is_ws(c)) {
                    if (!cbx_is_ws((unsigned char)nd[j]) && j > 0) {
                        j++;
                        continue;
                    }
                    j++;
                    continue;
                }
                if (cbx_lower_c(c) != (unsigned char)nd[j]) break;
                j++;
            }
            if (!nd[j]) return 1;
        }
    }
    return 0;
}

static int cbx_class_token_hit(const CbDom *dom, uint32_t node) {
    static const char *const hidden[] = {
        "sr-only", "visually-hidden", "visuallyhidden", "screen-reader-text",
        "screen-reader-only", "a11y-hidden", "katex-html", "MathJax_Preview",
        "MathJax", "MathJax_Display", "MathJax_SVG", "MathJax_CHTML",
        "MathJax_SVG_Display", "material-icons", "material-icons-outlined",
        "material-icons-round", "material-icons-sharp", "material-icons-two-tone",
        "material-symbols-outlined", "material-symbols-rounded", "material-symbols-sharp",
        NULL
    };
    const char *cls = cbx_attr(dom, node, "class");
    size_t i = 0, n = strlen(cls);
    while (i < n) {
        size_t start;
        char tok[128];
        size_t len;
        while (i < n && cbx_is_ws((unsigned char)cls[i])) i++;
        start = i;
        while (i < n && !cbx_is_ws((unsigned char)cls[i])) i++;
        len = i - start;
        if (len > 0 && len < sizeof(tok)) {
            int k;
            memcpy(tok, cls + start, len);
            tok[len] = 0;
            for (k = 0; hidden[k]; k++) {
                if (strcmp(tok, hidden[k]) == 0) return 1;
            }
        }
    }
    return 0;
}

int cbx_node_shows(const CbDom *dom, const CbStyleTable *styles, uint32_t node, CbxTag tag) {
    const CbNode *n = cb_dom_node_const(dom, node);
    if (!n) return CBX_VIS_NO;
    if (n->flags & CB_NF_HIDDEN) return CBX_VIS_NO;
    if (cb_dom_has_attr(dom, node, "hidden")) return CBX_VIS_NO;
    if (cbx_class_token_hit(dom, node)) return CBX_VIS_NO;
    if (strcmp(cbx_attr(dom, node, "aria-hidden"), "true") == 0) {
        if (!(tag == CBX_TAG_BLOCK || tag == CBX_TAG_P || tag == CBX_TAG_TABLE || tag == CBX_TAG_UL ||
              tag == CBX_TAG_OL || tag == CBX_TAG_PRE || tag == CBX_TAG_QUOTE || tag == CBX_TAG_HEADING)) {
            return CBX_VIS_MARK;
        }
    }
    if (styles) {
        if (cb_style_display_none(styles, node)) return CBX_VIS_NO;
        if (!cb_style_visible(styles, node)) return CBX_VIS_INVISIBLE;
        return CBX_VIS_YES;
    }
    if (cbx_style_hides(cbx_attr(dom, node, "style"))) return CBX_VIS_NO;
    return CBX_VIS_YES;
}

static int has_text_walk(const CbDom *dom, uint32_t node, int depth) {
    uint32_t c;
    if (depth > 64) return 0;
    c = cb_dom_first_child(dom, node);
    while (c != CB_NODE_NONE) {
        const CbNode *n = cb_dom_node_const(dom, c);
        if (!n) break;
        if (n->type == CB_NT_TEXT || n->type == CB_NT_CDATA) {
            const char *t = cb_dom_text(dom, c);
            size_t i;
            if (t) {
                for (i = 0; t[i]; i++) {
                    if (!cbx_is_ws((unsigned char)t[i])) return 1;
                }
            }
        } else if (n->type == CB_NT_ELEMENT) {
            if (has_text_walk(dom, c, depth + 1)) return 1;
        }
        c = cb_dom_next_sibling(dom, c);
    }
    return 0;
}

int cbx_has_visible_text(const CbDom *dom, uint32_t node) {
    if (!dom || node == CB_NODE_NONE) return 0;
    return has_text_walk(dom, node, 0);
}

/* ------------------------------------------------------------------ */
/* Boilerplate detection (readability)                                 */
/* ------------------------------------------------------------------ */

int cbx_noise(const CbDom *dom, uint32_t node) {
    const char *name = cbx_tag_name(dom, node);
    const char *role;
    static const char *const words[] = {
        "sidebar", "cookie", "breadcrumb", "newsletter", "share-buttons", "advert",
        "social-links", "related-posts", "navbar", "pagination", "paywall", NULL
    };
    int k;
    if (strcmp(name, "body") == 0 || strcmp(name, "main") == 0) return 0;
    if (strcmp(name, "nav") == 0 || strcmp(name, "aside") == 0 || strcmp(name, "footer") == 0) return 1;
    role = cbx_attr(dom, node, "role");
    if (strcmp(role, "navigation") == 0 || strcmp(role, "complementary") == 0 ||
        strcmp(role, "contentinfo") == 0 || strcmp(role, "banner") == 0) return 1;
    for (int key = 0; key < 2; key++) {
        const char *v = cbx_attr(dom, node, key == 0 ? "id" : "class");
        size_t i = 0, n = strlen(v);
        while (i < n) {
            size_t start, len;
            char tok[256];
            while (i < n && cbx_is_ws((unsigned char)v[i])) i++;
            start = i;
            while (i < n && !cbx_is_ws((unsigned char)v[i])) i++;
            len = i - start;
            if (len == 0 || len >= sizeof(tok)) continue;
            for (size_t c = 0; c < len; c++) tok[c] = (char)cbx_lower_c((unsigned char)v[start + c]);
            tok[len] = 0;
            if (strncmp(tok, "has-", 4) == 0 || strncmp(tok, "no-", 3) == 0) continue;
            for (k = 0; words[k]; k++) {
                if (strstr(tok, words[k]) != NULL) return 1;
            }
            if (strcmp(tok, "ads") == 0 || strcmp(tok, "comments") == 0 || strcmp(tok, "menu") == 0) return 1;
        }
    }
    return 0;
}
