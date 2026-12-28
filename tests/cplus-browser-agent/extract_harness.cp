/* extract_harness.cp — standalone test harness for the extract module.
 *
 * The Wave 1 dom/html/css modules are separate streams; until they land this
 * harness provides the minimal cb_dom / cb_html / cb_css surface the extract
 * module calls, plus a tiny HTML parser (good enough for the offline fixture
 * pages) and a CLI entry point:
 *
 *   extract_harness <mode> [--base URL] [--main-only] [--no-links] [--no-images]
 *                   [--format csv|json] [--spec FILE] <html-file>
 *
 * modes: text, links, metadata, markdown, tables, spec, main
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "../../apps/cplus-browser-agent/src/include/cb_base.hp"
#include "../../apps/cplus-browser-agent/src/include/cb_dom.hp"
#include "../../apps/cplus-browser-agent/src/include/cb_html.hp"
#include "../../apps/cplus-browser-agent/src/include/cb_css.hp"
#include "../../apps/cplus-browser-agent/src/include/cb_extract.hp"

/* ------------------------------------------------------------------ */
/* cb_dom implementation                                               */
/* ------------------------------------------------------------------ */

int cb_dom_init(CbDom *dom) {
    if (!dom) return -1;
    memset(dom, 0, sizeof(*dom));
    if (cb_intern_init(&dom->intern, 4096) != 0) return -1;
    dom->node_capacity = 64;
    dom->nodes = (CbNode *)calloc(dom->node_capacity, sizeof(CbNode));
    dom->attr_capacity = 64;
    dom->attrs = (CbAttr *)calloc(dom->attr_capacity, sizeof(CbAttr));
    if (!dom->nodes || !dom->attrs) {
        free(dom->nodes);
        free(dom->attrs);
        cb_intern_drop(&dom->intern);
        memset(dom, 0, sizeof(*dom));
        return -1;
    }
    dom->node_count = 1;
    dom->root = cb_dom_new_node(dom, CB_NT_DOCUMENT);
    return 0;
}

void cb_dom_clear(CbDom *dom) {
    uint32_t keep;
    if (!dom) return;
    free(dom->nodes);
    free(dom->attrs);
    dom->nodes = NULL;
    dom->attrs = NULL;
    dom->node_count = 0;
    dom->node_capacity = 0;
    dom->attr_count = 0;
    dom->attr_capacity = 0;
    cb_intern_clear(&dom->intern);
    keep = cb_dom_new_node(dom, CB_NT_DOCUMENT);
    dom->root = keep;
}

void cb_dom_drop(CbDom *dom) {
    if (!dom) return;
    free(dom->nodes);
    free(dom->attrs);
    cb_intern_drop(&dom->intern);
    memset(dom, 0, sizeof(*dom));
}

CbIntern *cb_dom_intern(CbDom *dom) {
    return dom ? &dom->intern : NULL;
}

CbNode *cb_dom_node(CbDom *dom, uint32_t id) {
    if (!dom || id == CB_NODE_NONE || id >= dom->node_count) return NULL;
    return &dom->nodes[id];
}

const CbNode *cb_dom_node_const(const CbDom *dom, uint32_t id) {
    if (!dom || id == CB_NODE_NONE || id >= dom->node_count) return NULL;
    return &dom->nodes[id];
}

uint32_t cb_dom_new_node(CbDom *dom, CbNodeType type) {
    uint32_t id;
    CbNode *n;
    if (!dom) return CB_NODE_NONE;
    if (dom->node_count == dom->node_capacity) {
        uint32_t nc = dom->node_capacity ? dom->node_capacity * 2 : 64;
        CbNode *nn = (CbNode *)realloc(dom->nodes, nc * sizeof(CbNode));
        if (!nn) return CB_NODE_NONE;
        dom->nodes = nn;
        dom->node_capacity = nc;
    }
    id = dom->node_count++;
    n = &dom->nodes[id];
    memset(n, 0, sizeof(*n));
    n->type = (uint32_t)type;
    n->parent = CB_NODE_NONE;
    n->first_child = CB_NODE_NONE;
    n->last_child = CB_NODE_NONE;
    n->next = CB_NODE_NONE;
    n->prev = CB_NODE_NONE;
    return id;
}

static void ascii_lower_copy(char *dst, const char *src) {
    size_t i;
    for (i = 0; src[i]; i++) {
        char c = src[i];
        if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
        dst[i] = c;
    }
    dst[i] = 0;
}

uint32_t cb_dom_new_element(CbDom *dom, const char *tag) {
    uint32_t id;
    char low[256];
    size_t n;
    if (!dom) return CB_NODE_NONE;
    if (!tag) tag = "";
    n = strlen(tag);
    if (n >= sizeof(low)) n = sizeof(low) - 1;
    memcpy(low, tag, n);
    low[n] = 0;
    for (size_t i = 0; i < n; i++) {
        if (low[i] >= 'A' && low[i] <= 'Z') low[i] = (char)(low[i] + 32);
    }
    id = cb_dom_new_node(dom, CB_NT_ELEMENT);
    if (id == CB_NODE_NONE) return id;
    dom->nodes[id].tag = cb_intern_get(&dom->intern, low);
    dom->nodes[id].flags = CB_NF_IN_HTML;
    return id;
}

uint32_t cb_dom_new_text(CbDom *dom, const char *utf8, size_t len) {
    uint32_t id;
    if (!dom) return CB_NODE_NONE;
    id = cb_dom_new_node(dom, CB_NT_TEXT);
    if (id == CB_NODE_NONE) return id;
    dom->nodes[id].text = cb_intern_getn(&dom->intern, utf8 ? utf8 : "", len);
    return id;
}

uint32_t cb_dom_new_comment(CbDom *dom, const char *utf8, size_t len) {
    uint32_t id;
    if (!dom) return CB_NODE_NONE;
    id = cb_dom_new_node(dom, CB_NT_COMMENT);
    if (id == CB_NODE_NONE) return id;
    dom->nodes[id].text = cb_intern_getn(&dom->intern, utf8 ? utf8 : "", len);
    return id;
}

uint32_t cb_dom_new_doctype(CbDom *dom, const char *name) {
    uint32_t id;
    if (!dom) return CB_NODE_NONE;
    id = cb_dom_new_node(dom, CB_NT_DOCTYPE);
    if (id == CB_NODE_NONE) return id;
    dom->nodes[id].text = cb_intern_get(&dom->intern, name ? name : "html");
    return id;
}

int cb_dom_detach(CbDom *dom, uint32_t node) {
    CbNode *n;
    if (!dom || node == CB_NODE_NONE || node >= dom->node_count) return -1;
    n = &dom->nodes[node];
    if (n->parent != CB_NODE_NONE) {
        CbNode *p = &dom->nodes[n->parent];
        if (n->prev != CB_NODE_NONE) dom->nodes[n->prev].next = n->next;
        else p->first_child = n->next;
        if (n->next != CB_NODE_NONE) dom->nodes[n->next].prev = n->prev;
        else p->last_child = n->prev;
        if (p->child_count > 0) p->child_count--;
        n->parent = CB_NODE_NONE;
        n->prev = CB_NODE_NONE;
        n->next = CB_NODE_NONE;
    }
    return 0;
}

int cb_dom_append_child(CbDom *dom, uint32_t parent, uint32_t child) {
    CbNode *p, *c;
    uint32_t at;
    if (!dom || parent == CB_NODE_NONE || child == CB_NODE_NONE) return -1;
    if (parent >= dom->node_count || child >= dom->node_count) return -1;
    at = parent;
    while (at != CB_NODE_NONE) {
        if (at == child) return -1;
        at = dom->nodes[at].parent;
    }
    cb_dom_detach(dom, child);
    p = &dom->nodes[parent];
    c = &dom->nodes[child];
    c->parent = parent;
    c->prev = p->last_child;
    c->next = CB_NODE_NONE;
    if (p->last_child != CB_NODE_NONE) dom->nodes[p->last_child].next = child;
    else p->first_child = child;
    p->last_child = child;
    p->child_count++;
    return 0;
}

int cb_dom_insert_before(CbDom *dom, uint32_t parent, uint32_t child, uint32_t ref) {
    CbNode *p, *c, *r;
    uint32_t at;
    if (!dom || parent == CB_NODE_NONE || child == CB_NODE_NONE) return -1;
    if (parent >= dom->node_count || child >= dom->node_count) return -1;
    if (ref == CB_NODE_NONE) return cb_dom_append_child(dom, parent, child);
    if (ref >= dom->node_count) return -1;
    at = parent;
    while (at != CB_NODE_NONE) {
        if (at == child) return -1;
        at = dom->nodes[at].parent;
    }
    cb_dom_detach(dom, child);
    p = &dom->nodes[parent];
    c = &dom->nodes[child];
    r = &dom->nodes[ref];
    c->parent = parent;
    c->next = ref;
    c->prev = r->prev;
    if (r->prev != CB_NODE_NONE) dom->nodes[r->prev].next = child;
    else p->first_child = child;
    r->prev = child;
    p->child_count++;
    return 0;
}

int cb_dom_remove_child(CbDom *dom, uint32_t parent, uint32_t child) {
    if (!dom || parent == CB_NODE_NONE || child == CB_NODE_NONE) return -1;
    if (parent >= dom->node_count || child >= dom->node_count) return -1;
    if (dom->nodes[child].parent != parent) return -1;
    return cb_dom_detach(dom, child);
}

uint32_t cb_dom_parent(const CbDom *dom, uint32_t node) {
    const CbNode *n = cb_dom_node_const(dom, node);
    return n ? n->parent : CB_NODE_NONE;
}

uint32_t cb_dom_first_child(const CbDom *dom, uint32_t node) {
    const CbNode *n = cb_dom_node_const(dom, node);
    return n ? n->first_child : CB_NODE_NONE;
}

uint32_t cb_dom_last_child(const CbDom *dom, uint32_t node) {
    const CbNode *n = cb_dom_node_const(dom, node);
    return n ? n->last_child : CB_NODE_NONE;
}

uint32_t cb_dom_next_sibling(const CbDom *dom, uint32_t node) {
    const CbNode *n = cb_dom_node_const(dom, node);
    return n ? n->next : CB_NODE_NONE;
}

uint32_t cb_dom_prev_sibling(const CbDom *dom, uint32_t node) {
    const CbNode *n = cb_dom_node_const(dom, node);
    return n ? n->prev : CB_NODE_NONE;
}

int cb_dom_is_element(const CbDom *dom, uint32_t node) {
    const CbNode *n = cb_dom_node_const(dom, node);
    return n && n->type == CB_NT_ELEMENT;
}

uint32_t cb_dom_next_element(const CbDom *dom, uint32_t node) {
    const CbNode *n = cb_dom_node_const(dom, node);
    while (n && n->next != CB_NODE_NONE) {
        node = n->next;
        n = cb_dom_node_const(dom, node);
        if (n && n->type == CB_NT_ELEMENT) return node;
    }
    return CB_NODE_NONE;
}

uint32_t cb_dom_prev_element(const CbDom *dom, uint32_t node) {
    const CbNode *n = cb_dom_node_const(dom, node);
    while (n && n->prev != CB_NODE_NONE) {
        node = n->prev;
        n = cb_dom_node_const(dom, node);
        if (n && n->type == CB_NT_ELEMENT) return node;
    }
    return CB_NODE_NONE;
}

uint32_t cb_dom_first_element_child(const CbDom *dom, uint32_t node) {
    const CbNode *n = cb_dom_node_const(dom, node);
    uint32_t c;
    if (!n) return CB_NODE_NONE;
    c = n->first_child;
    while (c != CB_NODE_NONE) {
        const CbNode *cn = cb_dom_node_const(dom, c);
        if (!cn) break;
        if (cn->type == CB_NT_ELEMENT) return c;
        c = cn->next;
    }
    return CB_NODE_NONE;
}

uint32_t cb_dom_last_element_child(const CbDom *dom, uint32_t node) {
    const CbNode *n = cb_dom_node_const(dom, node);
    uint32_t c;
    if (!n) return CB_NODE_NONE;
    c = n->last_child;
    while (c != CB_NODE_NONE) {
        const CbNode *cn = cb_dom_node_const(dom, c);
        if (!cn) break;
        if (cn->type == CB_NT_ELEMENT) return c;
        c = cn->prev;
    }
    return CB_NODE_NONE;
}

const char *cb_dom_tag(const CbDom *dom, uint32_t node) {
    const CbNode *n = cb_dom_node_const(dom, node);
    if (!n || n->type != CB_NT_ELEMENT) return "";
    {
        const char *s = cb_intern_str(&dom->intern, n->tag);
        return s ? s : "";
    }
}

const char *cb_dom_text(const CbDom *dom, uint32_t node) {
    const CbNode *n = cb_dom_node_const(dom, node);
    if (!n) return "";
    {
        const char *s = cb_intern_str(&dom->intern, n->text);
        return s ? s : "";
    }
}

const char *cb_dom_attr_name(const CbDom *dom, uint32_t node, uint32_t index) {
    const CbNode *n = cb_dom_node_const(dom, node);
    if (!n || index >= n->attr_count) return "";
    {
        const char *s = cb_intern_str(&dom->intern, dom->attrs[n->attr_offset + index].name);
        return s ? s : "";
    }
}

const char *cb_dom_attr_value_at(const CbDom *dom, uint32_t node, uint32_t index) {
    const CbNode *n = cb_dom_node_const(dom, node);
    if (!n || index >= n->attr_count) return "";
    {
        const char *s = cb_intern_str(&dom->intern, dom->attrs[n->attr_offset + index].value);
        return s ? s : "";
    }
}

const char *cb_dom_attr(const CbDom *dom, uint32_t node, const char *name) {
    const CbNode *n = cb_dom_node_const(dom, node);
    uint32_t i;
    if (!n || n->type != CB_NT_ELEMENT || !name) return "";
    for (i = 0; i < n->attr_count; i++) {
        const CbAttr *a = &dom->attrs[n->attr_offset + i];
        const char *an = cb_intern_str(&dom->intern, a->name);
        if (an && strcasecmp(an, name) == 0) {
            const char *v = cb_intern_str(&dom->intern, a->value);
            return v ? v : "";
        }
    }
    return "";
}

int cb_dom_has_attr(const CbDom *dom, uint32_t node, const char *name) {
    const CbNode *n = cb_dom_node_const(dom, node);
    uint32_t i;
    if (!n || n->type != CB_NT_ELEMENT || !name) return 0;
    for (i = 0; i < n->attr_count; i++) {
        const CbAttr *a = &dom->attrs[n->attr_offset + i];
        const char *an = cb_intern_str(&dom->intern, a->name);
        if (an && strcasecmp(an, name) == 0) return 1;
    }
    return 0;
}

int cb_dom_set_attr(CbDom *dom, uint32_t node, const char *name, const char *value) {
    CbNode *n;
    uint32_t i;
    char low[256];
    uint32_t name_id, val_id, offset;
    if (!dom || node == CB_NODE_NONE || node >= dom->node_count || !name) return -1;
    ascii_lower_copy(low, name);
    n = &dom->nodes[node];
    for (i = 0; i < n->attr_count; i++) {
        const char *an = cb_intern_str(&dom->intern, dom->attrs[n->attr_offset + i].name);
        if (an && strcasecmp(an, low) == 0) {
            dom->attrs[n->attr_offset + i].value = cb_intern_get(&dom->intern, value ? value : "");
            return 0;
        }
    }
    name_id = cb_intern_get(&dom->intern, low);
    val_id = cb_intern_get(&dom->intern, value ? value : "");
    while (dom->attr_count + n->attr_count + 1 > dom->attr_capacity) {
        uint32_t nc = dom->attr_capacity ? dom->attr_capacity * 2 : 64;
        CbAttr *na = (CbAttr *)realloc(dom->attrs, nc * sizeof(CbAttr));
        if (!na) return -1;
        dom->attrs = na;
        dom->attr_capacity = nc;
    }
    offset = dom->attr_count;
    for (i = 0; i < n->attr_count; i++) dom->attrs[offset + i] = dom->attrs[n->attr_offset + i];
    dom->attrs[offset + n->attr_count].name = name_id;
    dom->attrs[offset + n->attr_count].value = val_id;
    dom->attrs[offset + n->attr_count].ns = 0;
    n->attr_offset = offset;
    n->attr_count++;
    dom->attr_count = offset + n->attr_count;
    return 0;
}

int cb_dom_remove_attr(CbDom *dom, uint32_t node, const char *name) {
    (void)dom;
    (void)node;
    (void)name;
    return 0;
}

void cb_dom_text_content(const CbDom *dom, uint32_t node, CbBuf *out) {
    uint32_t child;
    if (!dom || !out) return;
    child = cb_dom_first_child(dom, node);
    while (child != CB_NODE_NONE) {
        const CbNode *n = cb_dom_node_const(dom, child);
        if (!n) break;
        if (n->type == CB_NT_TEXT || n->type == CB_NT_CDATA) {
            cb_buf_puts(out, cb_dom_text(dom, child));
        } else if (n->type == CB_NT_ELEMENT) {
            cb_dom_text_content(dom, child, out);
        }
        child = cb_dom_next_sibling(dom, child);
    }
}

uint32_t cb_dom_find_first_tag(const CbDom *dom, uint32_t root, const char *tag) {
    uint32_t child;
    if (!dom) return CB_NODE_NONE;
    if (root == CB_NODE_NONE) root = dom->root;
    if (dom->nodes[root].type == CB_NT_ELEMENT && strcmp(cb_dom_tag(dom, root), tag) == 0) return root;
    child = cb_dom_first_child(dom, root);
    while (child != CB_NODE_NONE) {
        const CbNode *n = cb_dom_node_const(dom, child);
        uint32_t hit;
        if (!n) break;
        if (n->type == CB_NT_ELEMENT) {
            hit = cb_dom_find_first_tag(dom, child, tag);
            if (hit != CB_NODE_NONE) return hit;
        }
        child = cb_dom_next_sibling(dom, child);
    }
    return CB_NODE_NONE;
}

uint32_t cb_dom_find_first_id(const CbDom *dom, uint32_t root, const char *id) {
    uint32_t child;
    if (!dom) return CB_NODE_NONE;
    if (root == CB_NODE_NONE) root = dom->root;
    if (dom->nodes[root].type == CB_NT_ELEMENT) {
        const char *v = cb_dom_attr(dom, root, "id");
        if (v && strcmp(v, id) == 0) return root;
    }
    child = cb_dom_first_child(dom, root);
    while (child != CB_NODE_NONE) {
        const CbNode *n = cb_dom_node_const(dom, child);
        uint32_t hit;
        if (!n) break;
        if (n->type == CB_NT_ELEMENT) {
            hit = cb_dom_find_first_id(dom, child, id);
            if (hit != CB_NODE_NONE) return hit;
        }
        child = cb_dom_next_sibling(dom, child);
    }
    return CB_NODE_NONE;
}

void cb_node_list_init(CbNodeList *list) {
    if (list) memset(list, 0, sizeof(*list));
}

void cb_node_list_drop(CbNodeList *list) {
    if (!list) return;
    free(list->items);
    memset(list, 0, sizeof(*list));
}

int cb_node_list_push(CbNodeList *list, uint32_t node) {
    if (!list) return -1;
    if (list->count == list->capacity) {
        uint32_t nc = list->capacity ? list->capacity * 2 : 16;
        uint32_t *ni = (uint32_t *)realloc(list->items, nc * sizeof(uint32_t));
        if (!ni) return -1;
        list->items = ni;
        list->capacity = nc;
    }
    list->items[list->count++] = node;
    return 0;
}

/* ------------------------------------------------------------------ */
/* Minimal HTML parser (fixture pages)                                 */
/* ------------------------------------------------------------------ */

static int is_void_tag(const char *tag) {
    static const char *const voids[] = {"area", "base", "br", "col", "embed", "hr", "img", "input",
                                        "link", "meta", "param", "source", "track", "wbr", NULL};
    int i;
    for (i = 0; voids[i]; i++) {
        if (strcmp(voids[i], tag) == 0) return 1;
    }
    return 0;
}

static int is_raw_tag(const char *tag) {
    return strcmp(tag, "script") == 0 || strcmp(tag, "style") == 0;
}

static void append_text(CbDom *dom, uint32_t parent, const char *s, size_t len, int decode) {
    CbBuf buf;
    if (len == 0) return;
    cb_buf_init(&buf);
    if (decode) {
        size_t i = 0;
        while (i < len) {
            if (s[i] == '&') {
                size_t consumed = cb_html_decode_entity(s + i, len - i, &buf);
                if (consumed > 0) {
                    i += consumed;
                    continue;
                }
            }
            cb_buf_putc(&buf, s[i]);
            i++;
        }
    } else {
        cb_buf_append(&buf, s, len);
    }
    if (buf.len > 0) {
        uint32_t t = cb_dom_new_text(dom, buf.data ? buf.data : "", buf.len);
        cb_dom_append_child(dom, parent, t);
    }
    cb_buf_drop(&buf);
}

int cb_html_parse(CbDom *dom, const char *bytes, size_t len, const CbHtmlOpts *opts) {
    uint32_t stack[512];
    int sp = 0;
    size_t i = 0;
    if (!dom || !bytes) return -1;
    stack[sp++] = dom->root;
    while (i < len) {
        if (bytes[i] == '<') {
            if (i + 4 <= len && strncmp(bytes + i, "<!--", 4) == 0) {
                size_t j = i + 4;
                while (j + 3 <= len && strncmp(bytes + j, "-->", 3) != 0) j++;
                {
                    uint32_t cm = cb_dom_new_comment(dom, bytes + i + 4, j - (i + 4));
                    cb_dom_append_child(dom, stack[sp - 1], cm);
                }
                i = (j + 3 <= len) ? j + 3 : len;
                continue;
            }
            if (i + 2 <= len && bytes[i + 1] == '!') {
                size_t j = i + 2;
                while (j < len && bytes[j] != '>') j++;
                if (i + 9 <= len && strncasecmp(bytes + i, "<!doctype", 9) == 0) {
                    uint32_t d = cb_dom_new_doctype(dom, "html");
                    cb_dom_append_child(dom, stack[sp - 1], d);
                }
                i = (j < len) ? j + 1 : len;
                continue;
            }
            if (i + 2 <= len && bytes[i + 1] == '/') {
                size_t j = i + 2;
                size_t ns = j;
                char tag[64];
                size_t tl;
                while (j < len && bytes[j] != '>') j++;
                while (ns < j && (bytes[ns] == ' ' || bytes[ns] == '\t' || bytes[ns] == '\n' || bytes[ns] == '\r')) ns++;
                tl = 0;
                while (ns < j && !(bytes[ns] == ' ' || bytes[ns] == '\t' || bytes[ns] == '\n' || bytes[ns] == '\r') &&
                       tl + 1 < 64) {
                    char c = bytes[ns];
                    if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
                    tag[tl++] = c;
                    ns++;
                }
                tag[tl] = 0;
                for (int k = sp - 1; k > 0; k--) {
                    if (strcmp(cb_dom_tag(dom, stack[k]), tag) == 0) {
                        sp = k;
                        break;
                    }
                }
                i = (j < len) ? j + 1 : len;
                continue;
            }
            if (i + 1 < len && ((bytes[i + 1] >= 'a' && bytes[i + 1] <= 'z') || (bytes[i + 1] >= 'A' && bytes[i + 1] <= 'Z'))) {
                size_t j = i + 1;
                char tag[64];
                size_t tl = 0;
                uint32_t el;
                int selfclose = 0;
                while (j < len && !(bytes[j] == ' ' || bytes[j] == '\t' || bytes[j] == '\n' || bytes[j] == '\r' || bytes[j] == '>' || bytes[j] == '/')) {
                    char c = bytes[j];
                    if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
                    if (tl + 1 < 64) tag[tl++] = c;
                    j++;
                }
                tag[tl] = 0;
                el = cb_dom_new_element(dom, tag);
                /* attributes */
                for (;;) {
                    while (j < len && (bytes[j] == ' ' || bytes[j] == '\t' || bytes[j] == '\n' || bytes[j] == '\r')) j++;
                    if (j >= len) break;
                    if (bytes[j] == '>') {
                        j++;
                        break;
                    }
                    if (bytes[j] == '/') {
                        if (j + 1 < len && bytes[j + 1] == '>') {
                            selfclose = 1;
                            j += 2;
                            break;
                        }
                        j++;
                        continue;
                    }
                    {
                        char an[128];
                        size_t al = 0;
                        char av[2048];
                        size_t vl = 0;
                        while (j < len && !(bytes[j] == '=' || bytes[j] == ' ' || bytes[j] == '\t' || bytes[j] == '\n' || bytes[j] == '\r' || bytes[j] == '>' || bytes[j] == '/')) {
                            char c = bytes[j];
                            if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
                            if (al + 1 < 128) an[al++] = c;
                            j++;
                        }
                        an[al] = 0;
                        while (j < len && (bytes[j] == ' ' || bytes[j] == '\t' || bytes[j] == '\n' || bytes[j] == '\r')) j++;
                        if (j < len && bytes[j] == '=') {
                            j++;
                            while (j < len && (bytes[j] == ' ' || bytes[j] == '\t' || bytes[j] == '\n' || bytes[j] == '\r')) j++;
                            if (j < len && (bytes[j] == '"' || bytes[j] == '\'')) {
                                char q = bytes[j];
                                j++;
                                while (j < len && bytes[j] != q) {
                                    if (vl + 1 < 2048) av[vl++] = bytes[j];
                                    j++;
                                }
                                if (j < len) j++;
                            } else {
                                while (j < len && !(bytes[j] == ' ' || bytes[j] == '\t' || bytes[j] == '\n' || bytes[j] == '\r' || bytes[j] == '>')) {
                                    if (vl + 1 < 2048) av[vl++] = bytes[j];
                                    j++;
                                }
                            }
                        }
                        av[vl] = 0;
                        if (al > 0) cb_dom_set_attr(dom, el, an, av);
                    }
                }
                cb_dom_append_child(dom, stack[sp - 1], el);
                if (is_raw_tag(tag) && !selfclose) {
                    /* raw text until matching close tag */
                    size_t start = j;
                    size_t end = j;
                    char close[80];
                    size_t cl;
                    snprintf(close, 80, "</%s", tag);
                    cl = strlen(close);
                    while (end + cl <= len && strncasecmp(bytes + end, close, cl) != 0) end++;
                    if (end > start) append_text(dom, el, bytes + start, end - start, 0);
                    if (end + cl <= len) {
                        while (end < len && bytes[end] != '>') end++;
                        end++;
                    }
                    i = end;
                    continue;
                }
                if (!selfclose && !is_void_tag(tag) && sp < 500) stack[sp++] = el;
                i = j;
                continue;
            }
        }
        {
            size_t j = i;
            while (j < len && bytes[j] != '<') j++;
            append_text(dom, stack[sp - 1], bytes + i, j - i, 1);
            i = j;
        }
    }
    (void)opts;
    return 0;
}

int cb_html_parse_fragment(CbDom *dom, uint32_t context, const char *bytes, size_t len, const CbHtmlOpts *opts) {
    (void)context;
    return cb_html_parse(dom, bytes, len, opts);
}

void cb_html_opts_init(CbHtmlOpts *opts) {
    if (!opts) return;
    memset(opts, 0, sizeof(*opts));
}

const char *cb_html_sniff_encoding(const char *bytes, size_t len) {
    (void)bytes;
    (void)len;
    return "utf-8";
}

const char *cb_html_encoding_canonical(const char *label) {
    (void)label;
    return "utf-8";
}

int cb_html_decode(const char *bytes, size_t len, const char *encoding, CbBuf *out) {
    (void)encoding;
    cb_buf_clear(out);
    return cb_buf_append(out, bytes, len);
}

void cb_html_serialize(const CbDom *dom, uint32_t node, CbBuf *out) {
    const CbNode *n = cb_dom_node_const(dom, node);
    uint32_t child;
    if (!n) return;
    if (n->type == CB_NT_TEXT || n->type == CB_NT_CDATA) {
        cb_html_escape_text(out, cb_dom_text(dom, node), strlen(cb_dom_text(dom, node)));
    } else if (n->type == CB_NT_ELEMENT) {
        cb_buf_putc(out, '<');
        cb_buf_puts(out, cb_dom_tag(dom, node));
        for (uint32_t i = 0; i < n->attr_count; i++) {
            cb_buf_putc(out, ' ');
            cb_buf_puts(out, cb_dom_attr_name(dom, node, i));
            cb_buf_puts(out, "=\"");
            cb_html_escape_attr(out, cb_dom_attr_value_at(dom, node, i), strlen(cb_dom_attr_value_at(dom, node, i)));
            cb_buf_putc(out, '"');
        }
        cb_buf_putc(out, '>');
        if (!is_void_tag(cb_dom_tag(dom, node))) {
            cb_html_serialize_children(dom, node, out);
            cb_buf_puts(out, "</");
            cb_buf_puts(out, cb_dom_tag(dom, node));
            cb_buf_putc(out, '>');
        }
    } else {
        child = n->first_child;
        while (child != CB_NODE_NONE) {
            cb_html_serialize(dom, child, out);
            child = cb_dom_next_sibling(dom, child);
        }
    }
}

void cb_html_serialize_children(const CbDom *dom, uint32_t node, CbBuf *out) {
    uint32_t child = cb_dom_first_child(dom, node);
    while (child != CB_NODE_NONE) {
        cb_html_serialize(dom, child, out);
        child = cb_dom_next_sibling(dom, child);
    }
}

void cb_html_serialize_xml(const CbDom *dom, uint32_t node, CbBuf *out) {
    cb_html_serialize(dom, node, out);
}

void cb_html_escape_text(CbBuf *out, const char *s, size_t len) {
    size_t i;
    for (i = 0; i < len; i++) {
        if (s[i] == '&') cb_buf_puts(out, "&amp;");
        else if (s[i] == '<') cb_buf_puts(out, "&lt;");
        else if (s[i] == '>') cb_buf_puts(out, "&gt;");
        else cb_buf_putc(out, s[i]);
    }
}

void cb_html_escape_attr(CbBuf *out, const char *s, size_t len) {
    size_t i;
    for (i = 0; i < len; i++) {
        if (s[i] == '&') cb_buf_puts(out, "&amp;");
        else if (s[i] == '"') cb_buf_puts(out, "&quot;");
        else if (s[i] == '<') cb_buf_puts(out, "&lt;");
        else cb_buf_putc(out, s[i]);
    }
}

size_t cb_html_decode_entity(const char *s, size_t len, CbBuf *out) {
    static const struct {
        const char *name;
        const char *bytes;
    } named[] = {
        {"amp", "&"}, {"lt", "<"}, {"gt", ">"}, {"quot", "\""}, {"apos", "'"}, {"nbsp", "\xc2\xa0"},
        {"eacute", "\xc3\xa9"}, {"iuml", "\xc3\xaf"}, {"mdash", "\xe2\x80\x94"}, {"ndash", "\xe2\x80\x93"},
        {"copy", "\xc2\xa9"}, {"hellip", "\xe2\x80\xa6"}, {"lsquo", "\xe2\x80\x98"}, {"rsquo", "\xe2\x80\x99"},
        {"ldquo", "\xe2\x80\x9c"}, {"rdquo", "\xe2\x80\x9d"}, {NULL, NULL}
    };
    size_t i = 0;
    if (len < 3 || s[0] != '&') return 0;
    if (s[1] == '#') {
        unsigned long cp = 0;
        size_t j = 2;
        int hex = 0, digits = 0;
        if (j < len && (s[j] == 'x' || s[j] == 'X')) {
            hex = 1;
            j++;
        }
        while (j < len) {
            char c = s[j];
            int v = -1;
            if (c >= '0' && c <= '9') v = c - '0';
            else if (hex && c >= 'a' && c <= 'f') v = c - 'a' + 10;
            else if (hex && c >= 'A' && c <= 'F') v = c - 'A' + 10;
            if (v < 0) break;
            cp = cp * (hex ? 16 : 10) + (unsigned long)v;
            digits++;
            j++;
        }
        if (digits == 0 || j >= len || s[j] != ';' || cp > 0x10FFFF) return 0;
        {
            uint32_t c32 = (uint32_t)cp;
            unsigned char utf8[4];
            size_t n = 0;
            if (c32 < 0x80) {
                utf8[0] = (unsigned char)c32;
                n = 1;
            } else if (c32 < 0x800) {
                utf8[0] = (unsigned char)(0xC0 | (c32 >> 6));
                utf8[1] = (unsigned char)(0x80 | (c32 & 0x3F));
                n = 2;
            } else if (c32 < 0x10000) {
                utf8[0] = (unsigned char)(0xE0 | (c32 >> 12));
                utf8[1] = (unsigned char)(0x80 | ((c32 >> 6) & 0x3F));
                utf8[2] = (unsigned char)(0x80 | (c32 & 0x3F));
                n = 3;
            } else {
                utf8[0] = (unsigned char)(0xF0 | (c32 >> 18));
                utf8[1] = (unsigned char)(0x80 | ((c32 >> 12) & 0x3F));
                utf8[2] = (unsigned char)(0x80 | ((c32 >> 6) & 0x3F));
                utf8[3] = (unsigned char)(0x80 | (c32 & 0x3F));
                n = 4;
            }
            cb_buf_append(out, (const char *)utf8, n);
        }
        return j + 1;
    }
    while (i + 1 < len && s[i + 1] != ';' && s[i + 1] != '&' && i < 16) i++;
    if (i + 1 < len && s[i + 1] == ';') {
        char name[32];
        size_t nl = i;
        if (nl >= sizeof(name)) return 0;
        memcpy(name, s + 1, nl);
        name[nl] = 0;
        for (int k = 0; named[k].name; k++) {
            if (strcmp(named[k].name, name) == 0) {
                cb_buf_puts(out, named[k].bytes);
                return nl + 2;
            }
        }
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* css stubs: simple selector matching + no style table                */
/* ------------------------------------------------------------------ */

struct CbStyleTable {
    int dummy;
};

int cb_style_has(const CbStyleTable *table, uint32_t node, uint32_t prop) {
    (void)table;
    (void)node;
    (void)prop;
    return 0;
}

uint32_t cb_style_keyword(const CbStyleTable *table, uint32_t node, uint32_t prop) {
    (void)table;
    (void)node;
    (void)prop;
    return 0;
}

int cb_style_keyword_is(const CbStyleTable *table, uint32_t node, uint32_t prop, const char *keyword) {
    (void)table;
    (void)node;
    (void)prop;
    (void)keyword;
    return 0;
}

int cb_style_display_none(const CbStyleTable *table, uint32_t node) {
    (void)table;
    (void)node;
    return 0;
}

int cb_style_visible(const CbStyleTable *table, uint32_t node) {
    (void)table;
    (void)node;
    return 1;
}

/* parses one compound selector at `sel[0..len)` and tests `node` */
static int compound_matches(const CbDom *dom, uint32_t node, const char *sel, size_t len) {
    size_t i = 0;
    if (!cb_dom_is_element(dom, node)) return 0;
    while (i < len) {
        char c = sel[i];
        if (c == '*') {
            i++;
        } else if (c == '.') {
            char cls[128];
            size_t cl = 0;
            const char *cv;
            i++;
            while (i < len && sel[i] != '.' && sel[i] != '#' && sel[i] != '[' && sel[i] != ':') {
                if (cl + 1 < sizeof(cls)) cls[cl++] = sel[i];
                i++;
            }
            cls[cl] = 0;
            cv = cb_dom_attr(dom, node, "class");
            if (!cv) return 0;
            {
                const char *p = cv;
                int hit = 0;
                while (*p) {
                    const char *q = p;
                    while (*q && *q != ' ' && *q != '\t' && *q != '\n' && *q != '\r') q++;
                    if ((size_t)(q - p) == cl && strncmp(p, cls, cl) == 0) {
                        hit = 1;
                        break;
                    }
                    p = q;
                    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
                }
                if (!hit) return 0;
            }
        } else if (c == '#') {
            char id[128];
            size_t il = 0;
            const char *iv;
            i++;
            while (i < len && sel[i] != '.' && sel[i] != '#' && sel[i] != '[' && sel[i] != ':') {
                if (il + 1 < sizeof(id)) id[il++] = sel[i];
                i++;
            }
            id[il] = 0;
            iv = cb_dom_attr(dom, node, "id");
            if (!iv || strcmp(iv, id) != 0) return 0;
        } else if (c == '[') {
            char an[128];
            size_t al = 0;
            i++;
            while (i < len && sel[i] != ']' && sel[i] != '=') {
                if (al + 1 < 128) an[al++] = sel[i];
                i++;
            }
            an[al] = 0;
            if (i < len && sel[i] == '=') {
                char av[128];
                size_t vl = 0;
                const char *got;
                i++;
                while (i < len && sel[i] != ']') {
                    if (vl + 1 < 2048) av[vl++] = sel[i];
                    i++;
                }
                av[vl] = 0;
                if (i < len) i++;
                got = cb_dom_attr(dom, node, an);
                if (!got || strcmp(got, av) != 0) return 0;
            } else {
                if (i < len) i++;
                if (!cb_dom_has_attr(dom, node, an)) return 0;
            }
        } else {
            char tag[128];
            size_t tl = 0;
            while (i < len && sel[i] != '.' && sel[i] != '#' && sel[i] != '[' && sel[i] != ':') {
                if (tl + 1 < 64) tag[tl++] = sel[i];
                i++;
            }
            tag[tl] = 0;
            if (!cb_dom_is_element(dom, node)) return 0;
            if (tl > 0 && strcmp(cb_dom_tag(dom, node), tag) != 0) return 0;
        }
    }
    return 1;
}

static int selector_matches(const CbDom *dom, uint32_t node, const char *sel, size_t len) {
    /* descendant combinator chain, right-to-left */
    size_t end = len;
    while (end > 0 && (sel[end - 1] == ' ' || sel[end - 1] == '>' || sel[end - 1] == '\t')) end--;
    if (end == 0) return 0;
    {
        size_t start = end;
        int saw_space = 0;
        while (start > 0) {
            if (sel[start - 1] == ' ' || sel[start - 1] == '\t' || sel[start - 1] == '>') saw_space = 1;
            else if (saw_space) break;
            start--;
        }
        while (start < end && (sel[start] == ' ' || sel[start] == '\t' || sel[start] == '>')) start++;
        if (!compound_matches(dom, node, sel + start, end - start)) return 0;
        if (start == 0) return 1;
        {
            uint32_t p = cb_dom_parent(dom, node);
            while (p != CB_NODE_NONE) {
                /* try matching the prefix against any ancestor */
                if (selector_matches(dom, p, sel, start)) return 1;
                p = cb_dom_parent(dom, p);
            }
        }
        return 0;
    }
}

static int select_walk(const CbDom *dom, uint32_t node, const char *sel, size_t sel_len, CbNodeList *out) {
    uint32_t child;
    if (node != dom->root && cb_dom_is_element(dom, node) && selector_matches(dom, node, sel, sel_len)) {
        if (cb_node_list_push(out, node) != 0) return -1;
    }
    child = cb_dom_first_child(dom, node);
    while (child != CB_NODE_NONE) {
        if (select_walk(dom, child, sel, sel_len, out) != 0) return -1;
        child = cb_dom_next_sibling(dom, child);
    }
    return 0;
}

int cb_css_select_all(const CbDom *dom, uint32_t root, const char *selector_text, CbNodeList *out) {
    const char *p;
    size_t len;
    if (!dom || !selector_text || !out) return -1;
    len = strlen(selector_text);
    if (len == 0) return -1;
    if (root == CB_NODE_NONE) root = dom->root;
    p = selector_text;
    while (*p) {
        const char *c = strchr(p, ',');
        size_t part = c ? (size_t)(c - p) : strlen(p);
        size_t a = 0;
        while (a < part && (p[a] == ' ' || p[a] == '\t')) a++;
        while (part > a && (p[part - 1] == ' ' || p[part - 1] == '\t')) part--;
        if (part > a) {
            if (select_walk(dom, root, p + a, part - a, out) != 0) return -1;
        }
        if (!c) break;
        p = c + 1;
    }
    return (int)out->count;
}

uint32_t cb_css_select_first(const CbDom *dom, uint32_t root, const char *selector_text) {
    CbNodeList list;
    uint32_t hit = CB_NODE_NONE;
    cb_node_list_init(&list);
    if (cb_css_select_all(dom, root, selector_text, &list) > 0) hit = list.items[0];
    cb_node_list_drop(&list);
    return hit;
}

/* ------------------------------------------------------------------ */
/* CLI entry                                                           */
/* ------------------------------------------------------------------ */

static CPLUS_NULLABLE char *read_file(const char *path, size_t *out_len) {
    FILE *f = fopen(path, "rb");
    long n;
    CPLUS_NULLABLE char *buf = NULL;
    size_t got = 0;
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n >= 0) {
        buf = (char *)malloc((size_t)n + 1);
        if (buf) {
            if (n > 0) got = fread(buf, 1, (size_t)n, f);
            buf[got] = 0;
            *out_len = got;
        }
    }
    fclose(f);
    return buf;
}

static int run_harness(const char *mode, CPLUS_NULLABLE char *html, size_t html_len,
                       CPLUS_NULLABLE const char *base, CPLUS_NULLABLE const char *spec_path,
                       const char *format, int main_only, int links, int images,
                       CPLUS_NULLABLE const char *selector);

int main(int argc, char **argv) {
    CPLUS_NULLABLE const char *mode = NULL;
    CPLUS_NULLABLE const char *base = NULL;
    CPLUS_NULLABLE const char *spec_path = NULL;
    const char *format = "json";
    CPLUS_NULLABLE const char *selector = NULL;
    CPLUS_NULLABLE const char *file = NULL;
    int main_only = 0, links = 1, images = 1;
    int i;
    CPLUS_NULLABLE char *html = NULL;
    size_t html_len = 0;

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--base") == 0 && i + 1 < argc) base = argv[++i];
        else if (strcmp(argv[i], "--spec") == 0 && i + 1 < argc) spec_path = argv[++i];
        else if (strcmp(argv[i], "--format") == 0 && i + 1 < argc) format = argv[++i];
        else if (strcmp(argv[i], "--selector") == 0 && i + 1 < argc) selector = argv[++i];
        else if (strcmp(argv[i], "--main-only") == 0) main_only = 1;
        else if (strcmp(argv[i], "--no-links") == 0) links = 0;
        else if (strcmp(argv[i], "--no-images") == 0) images = 0;
        else if (!mode) mode = argv[i];
        else file = argv[i];
    }
    if (!mode || !file) {
        fprintf(stderr, "usage: extract_harness MODE [options] HTML_FILE\n");
        return 2;
    }
    {
        const char *m_safe = mode ? mode : "";
        const char *f_safe = file ? file : "";
        html = read_file(f_safe, &html_len);
        if (!html) {
            fprintf(stderr, "cannot read %s\n", f_safe);
            return 3;
        }
        return run_harness(m_safe, html, html_len, base, spec_path, format, main_only, links, images, selector);
    }
}

static int run_harness(const char *mode, CPLUS_NULLABLE char *html, size_t html_len,
                       CPLUS_NULLABLE const char *base, CPLUS_NULLABLE const char *spec_path,
                       const char *format, int main_only, int links, int images,
                       CPLUS_NULLABLE const char *selector) {
    CbDom dom;
    CbBuf out;
    CbExtractOpts opts;
    int rc = 0;
    if (!html) return 3;
    if (cb_dom_init(&dom) != 0) {
        free(html);
        return 4;
    }
    dom.source_url = base ? base : "";
    {
        CbHtmlOpts hopts;
        memset(&hopts, 0, sizeof(hopts));
        if (cb_html_parse(&dom, html, html_len, &hopts) != 0) {
            cb_dom_drop(&dom);
            free(html);
            return 4;
        }
    }
    if (0) {
        cb_dom_drop(&dom);
        free(html);
        return 4;
    }
    cb_extract_opts_init(&opts);
    opts.base_url = base ? base : "";
    opts.main_only = main_only;
    opts.links = links;
    opts.images = images;
    if (selector && selector[0]) {
        uint32_t r = cb_css_select_first(&dom, CB_NODE_NONE, selector);
        if (r != CB_NODE_NONE) opts.root = r;
    }
    cb_buf_init(&out);
    if (strcmp(mode, "text") == 0) {
        rc = cb_extract_text(&dom, NULL, &opts, &out);
    } else if (strcmp(mode, "links") == 0) {
        rc = cb_extract_links(&dom, NULL, &opts, &out);
    } else if (strcmp(mode, "metadata") == 0) {
        rc = cb_extract_metadata(&dom, &out);
    } else if (strcmp(mode, "markdown") == 0) {
        rc = cb_extract_markdown(&dom, NULL, &opts, &out);
    } else if (strcmp(mode, "tables") == 0) {
        rc = cb_extract_tables(&dom, NULL, &opts, format, &out);
    } else if (strcmp(mode, "spec") == 0) {
        size_t slen = 0;
        char *spec = spec_path ? read_file(spec_path, &slen) : NULL;
        if (!spec) {
            fprintf(stderr, "spec mode needs --spec FILE\n");
            cb_buf_drop(&out);
            cb_dom_drop(&dom);
            free(html);
            return 2;
        }
        rc = cb_extract_spec(&dom, NULL, spec, &out);
        free(spec);
    } else if (strcmp(mode, "main") == 0) {
        uint32_t node = cb_extract_main_node(&dom, NULL);
        char num[32];
        snprintf(num, sizeof(num), "%u\n", node);
        cb_buf_puts(&out, num);
    } else {
        fprintf(stderr, "unknown mode %s\n", mode);
        rc = 2;
    }
    if (rc == 0 && out.data && out.len > 0) fwrite(out.data, 1, out.len, stdout);
    cb_buf_drop(&out);
    cb_dom_drop(&dom);
    free(html);
    return rc == 0 ? 0 : 4;
}
