/* cb_dom.cp — document tree arena implementing the frozen cb_dom.hp contract.
 *
 * Nodes live in a flat array addressed by uint32_t ids (0 is CB_NODE_NONE and
 * slot 0 is reserved). Attributes of node N are the contiguous slice
 * attrs[attr_offset .. attr_offset + attr_count). All strings are owned by the
 * dom's CbIntern table.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stddef.h>
#include "../include/cb_base.hp"
#include "../include/cb_dom.hp"

/* ------------------------------------------------------------------ */
/* Small ASCII helpers                                                 */
/* ------------------------------------------------------------------ */

static int cb_ascii_lower(int c) {
    if (c >= 'A' && c <= 'Z') return c + 32;
    return c;
}

static int cb_ieq(const char *a, const char *b) {
    if (!a || !b) return 0;
    while (*a && *b) {
        if (cb_ascii_lower((unsigned char)*a) != cb_ascii_lower((unsigned char)*b)) return 0;
        a++;
        b++;
    }
    return *a == 0 && *b == 0;
}

static uint32_t cb_intern_lower(CbIntern *in, const char *s, size_t len) {
    char stack[128];
    char *tmp;
    uint32_t id;
    size_t i;
    if (!in || !s || len == 0) return CB_INTERN_NONE;
    if (len < sizeof(stack)) {
        tmp = stack;
    } else {
        tmp = (char *)malloc(len + 1);
        if (!tmp) return CB_INTERN_NONE;
    }
    for (i = 0; i < len; i++) tmp[i] = (char)cb_ascii_lower((unsigned char)s[i]);
    tmp[len] = 0;
    id = cb_intern_getn(in, tmp, len);
    if (tmp != stack) free(tmp);
    return id;
}

/* ------------------------------------------------------------------ */
/* Lifecycle                                                           */
/* ------------------------------------------------------------------ */

int cb_dom_init(CbDom *dom) {
    uint32_t root_id;
    if (!dom) return -1;
    dom->nodes = (CbNode *)calloc(64, sizeof(CbNode));
    if (!dom->nodes) return -1;
    dom->node_capacity = 64;
    dom->node_count = 1;
    dom->attrs = NULL;
    dom->attr_count = 0;
    dom->attr_capacity = 0;
    dom->root = CB_NODE_NONE;
    dom->source_url = NULL;
    dom->parsing = 0;
    if (cb_intern_init(&dom->intern, 1024) != 0) {
        free(dom->nodes);
        dom->nodes = NULL;
        dom->node_capacity = 0;
        dom->node_count = 0;
        return -1;
    }
    root_id = cb_dom_new_node(dom, CB_NT_DOCUMENT);
    if (root_id == CB_NODE_NONE) {
        cb_intern_drop(&dom->intern);
        free(dom->nodes);
        dom->nodes = NULL;
        dom->node_capacity = 0;
        dom->node_count = 0;
        return -1;
    }
    dom->root = root_id;
    return 0;
}

void cb_dom_clear(CbDom *dom) {
    uint32_t root_id;
    if (!dom) return;
    cb_intern_clear(&dom->intern);
    dom->node_count = 1;
    dom->attr_count = 0;
    dom->root = CB_NODE_NONE;
    dom->parsing = 0;
    if (dom->nodes) memset(dom->nodes, 0, sizeof(CbNode));
    root_id = cb_dom_new_node(dom, CB_NT_DOCUMENT);
    dom->root = root_id;
}

void cb_dom_drop(CbDom *dom) {
    if (!dom) return;
    if (dom->nodes) free(dom->nodes);
    if (dom->attrs) free(dom->attrs);
    cb_intern_drop(&dom->intern);
    dom->nodes = NULL;
    dom->attrs = NULL;
    dom->node_count = 0;
    dom->node_capacity = 0;
    dom->attr_count = 0;
    dom->attr_capacity = 0;
    dom->root = CB_NODE_NONE;
    dom->source_url = NULL;
    dom->parsing = 0;
}

CbIntern *cb_dom_intern(CbDom *dom) {
    if (!dom) return NULL;
    return &dom->intern;
}

/* ------------------------------------------------------------------ */
/* Node access and creation                                            */
/* ------------------------------------------------------------------ */

CPLUS_NULLABLE CbNode *cb_dom_node(CbDom *dom, uint32_t id) {
    if (!dom || id == CB_NODE_NONE || id >= dom->node_count) return NULL;
    return &dom->nodes[id];
}

CPLUS_NULLABLE const CbNode *cb_dom_node_const(const CbDom *dom, uint32_t id) {
    if (!dom || id == CB_NODE_NONE || id >= dom->node_count) return NULL;
    return &dom->nodes[id];
}

static int cb_dom_grow_nodes(CbDom *dom, uint32_t wanted) {
    uint32_t ncap;
    CbNode *grown;
    if (wanted <= dom->node_capacity) return 0;
    ncap = dom->node_capacity ? dom->node_capacity : 64;
    while (ncap < wanted) {
        if (ncap > 0x3fffffffu) {
            ncap = wanted;
            break;
        }
        ncap *= 2;
    }
    grown = (CbNode *)realloc(dom->nodes, (size_t)ncap * sizeof(CbNode));
    if (!grown) return -1;
    memset(grown + dom->node_capacity, 0,
           (size_t)(ncap - dom->node_capacity) * sizeof(CbNode));
    dom->nodes = grown;
    dom->node_capacity = ncap;
    return 0;
}

uint32_t cb_dom_new_node(CbDom *dom, CbNodeType type) {
    uint32_t id;
    CbNode *n;
    if (!dom) return CB_NODE_NONE;
    if (dom->node_count + 1 > dom->node_capacity) {
        if (cb_dom_grow_nodes(dom, dom->node_count + 1) != 0) return CB_NODE_NONE;
    }
    id = dom->node_count++;
    n = &dom->nodes[id];
    memset(n, 0, sizeof(CbNode));
    n->type = (uint32_t)type;
    return id;
}

uint32_t cb_dom_new_element(CbDom *dom, const char *tag) {
    uint32_t id;
    uint32_t tag_id;
    if (!dom) return CB_NODE_NONE;
    tag_id = cb_intern_lower(&dom->intern, tag ? tag : "", tag ? strlen(tag) : 0);
    id = cb_dom_new_node(dom, CB_NT_ELEMENT);
    if (id == CB_NODE_NONE) return CB_NODE_NONE;
    dom->nodes[id].tag = tag_id;
    dom->nodes[id].ns = CB_INTERN_NONE;
    return id;
}

uint32_t cb_dom_new_text(CbDom *dom, const char *utf8, size_t len) {
    uint32_t id;
    uint32_t text_id;
    if (!dom) return CB_NODE_NONE;
    text_id = cb_intern_getn(&dom->intern, utf8 ? utf8 : "", utf8 ? len : 0);
    id = cb_dom_new_node(dom, CB_NT_TEXT);
    if (id == CB_NODE_NONE) return CB_NODE_NONE;
    dom->nodes[id].text = text_id;
    return id;
}

uint32_t cb_dom_new_comment(CbDom *dom, const char *utf8, size_t len) {
    uint32_t id;
    uint32_t text_id;
    if (!dom) return CB_NODE_NONE;
    text_id = cb_intern_getn(&dom->intern, utf8 ? utf8 : "", utf8 ? len : 0);
    id = cb_dom_new_node(dom, CB_NT_COMMENT);
    if (id == CB_NODE_NONE) return CB_NODE_NONE;
    dom->nodes[id].text = text_id;
    return id;
}

uint32_t cb_dom_new_doctype(CbDom *dom, const char *name) {
    uint32_t id;
    uint32_t name_id;
    if (!dom) return CB_NODE_NONE;
    name_id = cb_intern_lower(&dom->intern, name ? name : "", name ? strlen(name) : 0);
    id = cb_dom_new_node(dom, CB_NT_DOCTYPE);
    if (id == CB_NODE_NONE) return CB_NODE_NONE;
    dom->nodes[id].tag = name_id;
    return id;
}

/* ------------------------------------------------------------------ */
/* Tree surgery                                                        */
/* ------------------------------------------------------------------ */

int cb_dom_detach(CbDom *dom, uint32_t node) {
    CbNode *n;
    if (!dom || node == CB_NODE_NONE || node >= dom->node_count) return -1;
    n = &dom->nodes[node];
    if (n->parent != CB_NODE_NONE) {
        uint32_t parent = n->parent;
        CbNode *p = &dom->nodes[parent];
        if (n->prev != CB_NODE_NONE) {
            dom->nodes[n->prev].next = n->next;
        } else {
            p->first_child = n->next;
        }
        if (n->next != CB_NODE_NONE) {
            dom->nodes[n->next].prev = n->prev;
        } else {
            p->last_child = n->prev;
        }
        if (p->child_count > 0) p->child_count--;
        n->parent = CB_NODE_NONE;
    }
    n->prev = CB_NODE_NONE;
    n->next = CB_NODE_NONE;
    return 0;
}

static int cb_dom_contains_ancestor(const CbDom *dom, uint32_t start, uint32_t needle) {
    uint32_t at = start;
    uint32_t guard = 0;
    while (at != CB_NODE_NONE && at < dom->node_count && guard <= dom->node_count) {
        if (at == needle) return 1;
        at = dom->nodes[at].parent;
        guard++;
    }
    return 0;
}

int cb_dom_append_child(CbDom *dom, uint32_t parent, uint32_t child) {
    CbNode *p;
    CbNode *c;
    if (!dom || parent == CB_NODE_NONE || child == CB_NODE_NONE) return -1;
    if (parent >= dom->node_count || child >= dom->node_count) return -1;
    if (parent == child) return -1;
    if (cb_dom_contains_ancestor(dom, parent, child)) return -1;
    if (cb_dom_detach(dom, child) != 0) return -1;
    p = &dom->nodes[parent];
    c = &dom->nodes[child];
    c->parent = parent;
    c->prev = p->last_child;
    c->next = CB_NODE_NONE;
    if (p->last_child != CB_NODE_NONE) {
        dom->nodes[p->last_child].next = child;
    } else {
        p->first_child = child;
    }
    p->last_child = child;
    p->child_count++;
    return 0;
}

int cb_dom_insert_before(CbDom *dom, uint32_t parent, uint32_t child, uint32_t ref) {
    CbNode *p;
    CbNode *c;
    CbNode *r;
    if (!dom || parent == CB_NODE_NONE || child == CB_NODE_NONE) return -1;
    if (parent >= dom->node_count || child >= dom->node_count) return -1;
    if (parent == child) return -1;
    if (ref == CB_NODE_NONE) return cb_dom_append_child(dom, parent, child);
    if (ref >= dom->node_count) return -1;
    r = &dom->nodes[ref];
    if (r->parent != parent) return cb_dom_append_child(dom, parent, child);
    if (ref == child) return 0;
    if (cb_dom_contains_ancestor(dom, parent, child)) return -1;
    if (cb_dom_detach(dom, child) != 0) return -1;
    p = &dom->nodes[parent];
    r = &dom->nodes[ref];
    c = &dom->nodes[child];
    c->parent = parent;
    c->next = ref;
    c->prev = r->prev;
    if (r->prev != CB_NODE_NONE) {
        dom->nodes[r->prev].next = child;
    } else {
        p->first_child = child;
    }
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

/* ------------------------------------------------------------------ */
/* Navigation                                                          */
/* ------------------------------------------------------------------ */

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

uint32_t cb_dom_next_element(const CbDom *dom, uint32_t node) {
    uint32_t at = cb_dom_next_sibling(dom, node);
    while (at != CB_NODE_NONE) {
        if (dom->nodes[at].type == CB_NT_ELEMENT) return at;
        at = dom->nodes[at].next;
    }
    return CB_NODE_NONE;
}

uint32_t cb_dom_prev_element(const CbDom *dom, uint32_t node) {
    uint32_t at = cb_dom_prev_sibling(dom, node);
    while (at != CB_NODE_NONE) {
        if (dom->nodes[at].type == CB_NT_ELEMENT) return at;
        at = dom->nodes[at].prev;
    }
    return CB_NODE_NONE;
}

uint32_t cb_dom_first_element_child(const CbDom *dom, uint32_t node) {
    uint32_t at = cb_dom_first_child(dom, node);
    while (at != CB_NODE_NONE) {
        if (dom->nodes[at].type == CB_NT_ELEMENT) return at;
        at = dom->nodes[at].next;
    }
    return CB_NODE_NONE;
}

uint32_t cb_dom_last_element_child(const CbDom *dom, uint32_t node) {
    uint32_t at = cb_dom_last_child(dom, node);
    while (at != CB_NODE_NONE) {
        if (dom->nodes[at].type == CB_NT_ELEMENT) return at;
        at = dom->nodes[at].prev;
    }
    return CB_NODE_NONE;
}

int cb_dom_is_element(const CbDom *dom, uint32_t node) {
    const CbNode *n = cb_dom_node_const(dom, node);
    return n && n->type == CB_NT_ELEMENT;
}

const char *cb_dom_tag(const CbDom *dom, uint32_t node) {
    const CbNode *n = cb_dom_node_const(dom, node);
    if (!n || n->type != CB_NT_ELEMENT) return "";
    return cb_intern_str(&dom->intern, n->tag);
}

const char *cb_dom_text(const CbDom *dom, uint32_t node) {
    const CbNode *n = cb_dom_node_const(dom, node);
    if (!n) return "";
    if (n->type != CB_NT_TEXT && n->type != CB_NT_COMMENT && n->type != CB_NT_CDATA &&
        n->type != CB_NT_PI) {
        return "";
    }
    return cb_intern_str(&dom->intern, n->text);
}

const char *cb_dom_attr_name(const CbDom *dom, uint32_t node, uint32_t index) {
    const CbNode *n = cb_dom_node_const(dom, node);
    if (!n || index >= n->attr_count) return "";
    if ((size_t)n->attr_offset + index >= dom->attr_count) return "";
    return cb_intern_str(&dom->intern, dom->attrs[n->attr_offset + index].name);
}

const char *cb_dom_attr_value_at(const CbDom *dom, uint32_t node, uint32_t index) {
    const CbNode *n = cb_dom_node_const(dom, node);
    if (!n || index >= n->attr_count) return "";
    if ((size_t)n->attr_offset + index >= dom->attr_count) return "";
    return cb_intern_str(&dom->intern, dom->attrs[n->attr_offset + index].value);
}

/* ------------------------------------------------------------------ */
/* Attributes                                                          */
/* ------------------------------------------------------------------ */

static int cb_dom_attr_index(const CbDom *dom, const CbNode *n, const char *name) {
    uint32_t i;
    if (!n || !name) return -1;
    for (i = 0; i < n->attr_count; i++) {
        if ((size_t)n->attr_offset + i >= dom->attr_count) break;
        if (cb_ieq(cb_intern_str(&dom->intern, dom->attrs[n->attr_offset + i].name), name)) {
            return (int)i;
        }
    }
    return -1;
}

const char *cb_dom_attr(const CbDom *dom, uint32_t node, const char *name) {
    const CbNode *n = cb_dom_node_const(dom, node);
    int idx;
    if (!n || !name) return "";
    idx = cb_dom_attr_index(dom, n, name);
    if (idx < 0) return "";
    return cb_intern_str(&dom->intern, dom->attrs[n->attr_offset + (uint32_t)idx].value);
}

int cb_dom_has_attr(const CbDom *dom, uint32_t node, const char *name) {
    const CbNode *n = cb_dom_node_const(dom, node);
    if (!n || !name) return 0;
    return cb_dom_attr_index(dom, n, name) >= 0;
}

static int cb_dom_grow_attrs(CbDom *dom, uint32_t wanted) {
    uint32_t ncap;
    CbAttr *grown;
    if (wanted <= dom->attr_capacity) return 0;
    ncap = dom->attr_capacity ? dom->attr_capacity : 32;
    while (ncap < wanted) {
        if (ncap > 0x3fffffffu) {
            ncap = wanted;
            break;
        }
        ncap *= 2;
    }
    grown = (CbAttr *)realloc(dom->attrs, (size_t)ncap * sizeof(CbAttr));
    if (!grown) return -1;
    memset(grown + dom->attr_capacity, 0, (size_t)(ncap - dom->attr_capacity) * sizeof(CbAttr));
    dom->attrs = grown;
    dom->attr_capacity = ncap;
    return 0;
}

int cb_dom_set_attr(CbDom *dom, uint32_t node, const char *name, const char *value) {
    CbNode *n;
    int idx;
    uint32_t name_id;
    uint32_t value_id;
    if (!dom || node == CB_NODE_NONE || node >= dom->node_count || !name) return -1;
    n = &dom->nodes[node];
    if (n->type != CB_NT_ELEMENT) return -1;
    value_id = cb_intern_get(&dom->intern, value ? value : "");
    idx = cb_dom_attr_index(dom, n, name);
    if (idx >= 0) {
        dom->attrs[n->attr_offset + (uint32_t)idx].value = value_id;
        return 0;
    }
    name_id = cb_intern_lower(&dom->intern, name, strlen(name));
    if (cb_dom_grow_attrs(dom, dom->attr_count + 1) != 0) return -1;
    {
        uint32_t pos = n->attr_offset + n->attr_count;
        uint32_t i;
        if (pos > dom->attr_count) pos = dom->attr_count;
        if (pos < dom->attr_count) {
            memmove(&dom->attrs[pos + 1], &dom->attrs[pos],
                    (size_t)(dom->attr_count - pos) * sizeof(CbAttr));
        }
        for (i = 1; i < dom->node_count; i++) {
            if (i == node) continue;
            if (dom->nodes[i].attr_count > 0 && dom->nodes[i].attr_offset >= pos) {
                dom->nodes[i].attr_offset++;
            } else if (dom->nodes[i].attr_count == 0 && dom->nodes[i].attr_offset > pos) {
                dom->nodes[i].attr_offset++;
            }
        }
        memset(&dom->attrs[pos], 0, sizeof(CbAttr));
        dom->attrs[pos].name = name_id;
        dom->attrs[pos].value = value_id;
        dom->attrs[pos].ns = CB_INTERN_NONE;
        dom->attr_count++;
        if (n->attr_count == 0) n->attr_offset = pos;
        n->attr_count++;
    }
    return 0;
}

int cb_dom_remove_attr(CbDom *dom, uint32_t node, const char *name) {
    CbNode *n;
    int idx;
    uint32_t pos;
    uint32_t i;
    if (!dom || node == CB_NODE_NONE || node >= dom->node_count || !name) return -1;
    n = &dom->nodes[node];
    idx = cb_dom_attr_index(dom, n, name);
    if (idx < 0) return -1;
    pos = n->attr_offset + (uint32_t)idx;
    if (pos + 1 < dom->attr_count) {
        memmove(&dom->attrs[pos], &dom->attrs[pos + 1],
                (size_t)(dom->attr_count - pos - 1) * sizeof(CbAttr));
    }
    dom->attr_count--;
    for (i = 1; i < dom->node_count; i++) {
        if (i == node) continue;
        if (dom->nodes[i].attr_count > 0 && dom->nodes[i].attr_offset > pos) {
            dom->nodes[i].attr_offset--;
        }
    }
    if (n->attr_count > 0) n->attr_count--;
    return 0;
}

/* ------------------------------------------------------------------ */
/* Text content and lookups                                            */
/* ------------------------------------------------------------------ */

void cb_dom_text_content(const CbDom *dom, uint32_t node, CbBuf *out) {
    uint32_t *stack;
    size_t sp = 0;
    size_t cap = 64;
    const CbNode *n;
    if (!dom || !out || node == CB_NODE_NONE || node >= dom->node_count) return;
    stack = (uint32_t *)malloc(cap * sizeof(uint32_t));
    if (!stack) return;
    stack[sp++] = node;
    while (sp > 0) {
        uint32_t id = stack[--sp];
        n = &dom->nodes[id];
        if (n->type == CB_NT_TEXT || n->type == CB_NT_CDATA) {
            const char *t = cb_intern_str(&dom->intern, n->text);
            cb_buf_puts(out, t);
            continue;
        }
        if (n->type == CB_NT_ELEMENT || n->type == CB_NT_DOCUMENT) {
            uint32_t child = n->first_child;
            uint32_t count = 0;
            uint32_t i;
            while (child != CB_NODE_NONE) {
                count++;
                child = dom->nodes[child].next;
            }
            if (sp + count > cap) {
                uint32_t *grown;
                size_t ncap = cap;
                while (ncap < sp + count) ncap *= 2;
                grown = (uint32_t *)realloc(stack, ncap * sizeof(uint32_t));
                if (!grown) break;
                stack = grown;
                cap = ncap;
            }
            /* Push children in reverse so the first child pops first. */
            child = n->last_child;
            for (i = 0; i < count; i++) {
                stack[sp++] = child;
                child = dom->nodes[child].prev;
            }
        }
    }
    free(stack);
}

uint32_t cb_dom_find_first_tag(const CbDom *dom, uint32_t root, const char *tag) {
    uint32_t *stack;
    size_t sp = 0;
    size_t cap = 64;
    uint32_t found = CB_NODE_NONE;
    if (!dom || !tag || root == CB_NODE_NONE || root >= dom->node_count) return CB_NODE_NONE;
    stack = (uint32_t *)malloc(cap * sizeof(uint32_t));
    if (!stack) return CB_NODE_NONE;
    stack[sp++] = root;
    while (sp > 0) {
        uint32_t id = stack[--sp];
        const CbNode *n = &dom->nodes[id];
        if (n->type == CB_NT_ELEMENT && cb_ieq(cb_intern_str(&dom->intern, n->tag), tag)) {
            found = id;
            break;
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
    return found;
}

uint32_t cb_dom_find_first_id(const CbDom *dom, uint32_t root, const char *id) {
    uint32_t *stack;
    size_t sp = 0;
    size_t cap = 64;
    uint32_t found = CB_NODE_NONE;
    if (!dom || !id || root == CB_NODE_NONE || root >= dom->node_count) return CB_NODE_NONE;
    stack = (uint32_t *)malloc(cap * sizeof(uint32_t));
    if (!stack) return CB_NODE_NONE;
    stack[sp++] = root;
    while (sp > 0) {
        uint32_t cur = stack[--sp];
        const CbNode *n = &dom->nodes[cur];
        if (n->type == CB_NT_ELEMENT) {
            int idx = cb_dom_attr_index(dom, n, "id");
            if (idx >= 0) {
                const char *v = cb_intern_str(&dom->intern, dom->attrs[n->attr_offset + (uint32_t)idx].value);
                if (strcmp(v, id) == 0) {
                    found = cur;
                    break;
                }
            }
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
    return found;
}

/* ------------------------------------------------------------------ */
/* Node list                                                           */
/* ------------------------------------------------------------------ */

void cb_node_list_init(CbNodeList *list) {
    if (!list) return;
    list->items = NULL;
    list->count = 0;
    list->capacity = 0;
}

void cb_node_list_drop(CbNodeList *list) {
    if (!list) return;
    if (list->items) free(list->items);
    list->items = NULL;
    list->count = 0;
    list->capacity = 0;
}

int cb_node_list_push(CbNodeList *list, uint32_t node) {
    if (!list) return -1;
    if (list->count >= list->capacity) {
        uint32_t ncap = list->capacity ? list->capacity * 2 : 16;
        uint32_t *grown = (uint32_t *)realloc(list->items, (size_t)ncap * sizeof(uint32_t));
        if (!grown) return -1;
        list->items = grown;
        list->capacity = ncap;
    }
    list->items[list->count++] = node;
    return 0;
}
