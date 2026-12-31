/* fc_dom.cp — arena DOM for cplus-browser (Wave 1 W1-2).
 *
 * Implements fc_dom.hp: nodes live in doc->nodes (fc_node records indexed by
 * fc_node_id), attributes live in doc->attrs as contiguous per-node slices of
 * fc_attr, and all strings (attribute values, text, comment text) live in
 * doc->text as NUL-terminated UTF-8 bytes.  Tree surgery keeps
 * parent/first_child/last_child/next_sibling/prev_sibling consistent and ids
 * are stable for the lifetime of the document.
 */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "../include/fc_dom.hp"

/* ---- internal helpers (also used by fc_html) ---- */

static fc_node *fc_dom_mut(const fc_document *doc, fc_node_id id) {
    FCArena *fc_ref_0 = &doc->nodes;
    uint32_t off;
    if (doc == (const fc_document *)0 || id == FC_NONE_ID)
        return (fc_node *)0;
    off = id * (uint32_t)sizeof(fc_node);
    if (off > doc->nodes.len || (uint32_t)sizeof(fc_node) > doc->nodes.len - off)
        return (fc_node *)0;
    return (fc_node *)fc_ref_0->ptr( off);
}

static uint32_t fc_dom_new_node(fc_document *doc, uint32_t kind, uint32_t tag_id) {
    FCArena *fc_ref_0 = &doc->nodes;
    uint32_t off = fc_ref_0->alloc( (uint32_t)sizeof(fc_node));
    fc_node *n;
    if (off == FC_NONE_ID)
        return FC_NONE_ID;
    n = (fc_node *)fc_ref_0->ptr( off);
    if (n == (fc_node *)0)
        return FC_NONE_ID;
    n->kind = kind;
    n->tag_id = tag_id;
    n->parent = FC_NONE_ID;
    n->first_child = FC_NONE_ID;
    n->last_child = FC_NONE_ID;
    n->prev_sibling = FC_NONE_ID;
    n->next_sibling = FC_NONE_ID;
    n->attrs_off = FC_NONE_ID;
    n->attr_count = 0u;
    n->text_off = FC_NONE_ID;
    n->text_len = 0u;
    return off / (uint32_t)sizeof(fc_node);
}

static uint32_t fc_dom_store_text(fc_document *doc, const char *text, uint32_t len) {
    FCArena *fc_ref_0 = &doc->text;
    uint32_t off;
    char *p;
    if (len == 0u)
        return FC_NONE_ID;
    off = fc_ref_0->alloc( len + 1u);
    if (off == FC_NONE_ID)
        return FC_NONE_ID;
    p = (char *)fc_ref_0->ptr( off);
    if (p == (char *)0)
        return FC_NONE_ID;
    if (text != (const char *)0)
        memcpy(p, text, len);
    p[len] = '\0';
    return off;
}

int fc_dom_init(fc_document *doc, FCIntern *intern) {
    FCArena *fc_ref_0 = &doc->nodes;
    FCArena *fc_ref_1 = &doc->attrs;
    FCArena *fc_ref_2 = &doc->text;
    if (doc == (fc_document *)0)
        return -1;
    memset(doc, 0, sizeof(*doc));
    doc->intern = intern;
    doc->root = FC_NONE_ID;
    if (fc_ref_0->init( 4096u) != 0)
        return -1;
    if (fc_ref_1->init( 1024u) != 0) {
        fc_ref_0->drop();
        return -1;
    }
    if (fc_ref_2->init( 4096u) != 0) {
        fc_ref_0->drop();
        fc_ref_1->drop();
        return -1;
    }
    return 0;
}

void fc_dom_drop(fc_document *doc) {
    FCArena *fc_ref_0 = &doc->nodes;
    FCArena *fc_ref_1 = &doc->attrs;
    FCArena *fc_ref_2 = &doc->text;
    if (doc == (fc_document *)0)
        return;
    fc_ref_0->drop();
    fc_ref_1->drop();
    fc_ref_2->drop();
    doc->intern = (FCIntern *)0;
    doc->root = FC_NONE_ID;
}

/* Reset a document to an empty arena set while keeping the intern table. */
int fc_dom_reset(fc_document *doc) {
    FCIntern *keep;
    if (doc == (fc_document *)0)
        return -1;
    keep = doc->intern;
    fc_dom_drop(doc);
    return fc_dom_init(doc, keep);
}

fc_node_id fc_dom_create(fc_document *doc, uint32_t kind, uint32_t tag_id) {
    if (doc == (fc_document *)0 || doc->nodes.data == (unsigned char *)0)
        return FC_NONE_ID;
    return fc_dom_new_node(doc, kind, tag_id);
}

fc_node_id fc_dom_create_text(fc_document *doc, const char *text, uint32_t len) {
    fc_node_id id = fc_dom_create(doc, FC_NODE_TEXT, 0u);
    if (id == FC_NONE_ID)
        return FC_NONE_ID;
    if (len > 0u && text != (const char *)0) {
        uint32_t off = fc_dom_store_text(doc, text, len);
        fc_node *n = fc_dom_mut(doc, id);
        if (n != (fc_node *)0) {
            n->text_off = off;
            n->text_len = len;
        }
    }
    return id;
}

fc_node_id fc_dom_create_element(fc_document *doc, const char *tag) {
    FCIntern *fc_ref_0 = doc->intern;
    fc_node_id id;
    uint32_t tag_id = fc_ref_0->cstr( tag == (const char *)0 ? "" : tag);
    if (tag_id == FC_NONE_ID)
        return FC_NONE_ID;
    id = fc_dom_create(doc, FC_NODE_ELEMENT, tag_id);
    return id;
}

int fc_dom_append(fc_document *doc, fc_node_id parent, fc_node_id child) {
    fc_node *p;
    fc_node *c;
    if (doc == (fc_document *)0 || parent == FC_NONE_ID || child == FC_NONE_ID || parent == child)
        return -1;
    p = fc_dom_mut(doc, parent);
    c = fc_dom_mut(doc, child);
    if (p == (fc_node *)0 || c == (fc_node *)0)
        return -1;
    if (c->parent != FC_NONE_ID) {
        if (fc_dom_remove(doc, child) != 0)
            return -1;
        p = fc_dom_mut(doc, parent);
        c = fc_dom_mut(doc, child);
        if (p == (fc_node *)0 || c == (fc_node *)0)
            return -1;
    }
    c->parent = parent;
    c->next_sibling = FC_NONE_ID;
    c->prev_sibling = p->last_child;
    if (p->last_child != FC_NONE_ID) {
        fc_node *last = fc_dom_mut(doc, p->last_child);
        if (last != (fc_node *)0)
            last->next_sibling = child;
    } else {
        p->first_child = child;
    }
    p->last_child = child;
    return 0;
}

int fc_dom_insert_before(fc_document *doc, fc_node_id parent, fc_node_id child, fc_node_id ref) {
    fc_node *p;
    fc_node *c;
    fc_node *r;
    if (doc == (fc_document *)0 || parent == FC_NONE_ID || child == FC_NONE_ID || parent == child)
        return -1;
    if (ref == FC_NONE_ID)
        return fc_dom_append(doc, parent, child);
    p = fc_dom_mut(doc, parent);
    c = fc_dom_mut(doc, child);
    r = fc_dom_mut(doc, ref);
    if (p == (fc_node *)0 || c == (fc_node *)0 || r == (fc_node *)0)
        return -1;
    if (r->parent != parent)
        return -1;
    if (c->parent != FC_NONE_ID) {
        if (fc_dom_remove(doc, child) != 0)
            return -1;
        p = fc_dom_mut(doc, parent);
        c = fc_dom_mut(doc, child);
        r = fc_dom_mut(doc, ref);
        if (p == (fc_node *)0 || c == (fc_node *)0 || r == (fc_node *)0)
            return -1;
    }
    c->parent = parent;
    c->prev_sibling = r->prev_sibling;
    c->next_sibling = ref;
    if (r->prev_sibling != FC_NONE_ID) {
        fc_node *prev = fc_dom_mut(doc, r->prev_sibling);
        if (prev != (fc_node *)0)
            prev->next_sibling = child;
    } else {
        p->first_child = child;
    }
    r->prev_sibling = child;
    return 0;
}

int fc_dom_remove(fc_document *doc, fc_node_id node) {
    fc_node *n;
    fc_node *p;
    if (doc == (fc_document *)0 || node == FC_NONE_ID)
        return -1;
    n = fc_dom_mut(doc, node);
    if (n == (fc_node *)0)
        return -1;
    if (n->parent == FC_NONE_ID)
        return 0;
    p = fc_dom_mut(doc, n->parent);
    if (p != (fc_node *)0) {
        if (n->prev_sibling != FC_NONE_ID) {
            fc_node *prev = fc_dom_mut(doc, n->prev_sibling);
            if (prev != (fc_node *)0)
                prev->next_sibling = n->next_sibling;
        } else {
            p->first_child = n->next_sibling;
        }
        if (n->next_sibling != FC_NONE_ID) {
            fc_node *next = fc_dom_mut(doc, n->next_sibling);
            if (next != (fc_node *)0)
                next->prev_sibling = n->prev_sibling;
        } else {
            p->last_child = n->prev_sibling;
        }
    }
    n = fc_dom_mut(doc, node);
    if (n != (fc_node *)0) {
        n->parent = FC_NONE_ID;
        n->prev_sibling = FC_NONE_ID;
        n->next_sibling = FC_NONE_ID;
    }
    return 0;
}

/* Set (replace) the text of a text/comment/doctype node. */
int fc_dom_set_text(fc_document *doc, fc_node_id node, const char *text, uint32_t len) {
    fc_node *n = fc_dom_mut(doc, node);
    uint32_t off;
    if (n == (fc_node *)0)
        return -1;
    if (text == (const char *)0 || len == 0u) {
        n->text_off = FC_NONE_ID;
        n->text_len = 0u;
        return 0;
    }
    off = fc_dom_store_text(doc, text, len);
    if (off == FC_NONE_ID)
        return -1;
    n = fc_dom_mut(doc, node);
    if (n == (fc_node *)0)
        return -1;
    n->text_off = off;
    n->text_len = len;
    return 0;
}

/* Append bytes to a text/comment node. */
int fc_dom_append_text(fc_document *doc, fc_node_id node, const char *text, uint32_t len) {
    FCArena *fc_ref_0 = &doc->text;
    fc_node *n = fc_dom_mut(doc, node);
    uint32_t old_len;
    uint32_t off;
    char *p;
    if (n == (fc_node *)0 || text == (const char *)0 || len == 0u)
        return 0;
    old_len = (n->text_off == FC_NONE_ID) ? 0u : n->text_len;
    off = fc_ref_0->alloc( old_len + len + 1u);
    if (off == FC_NONE_ID)
        return -1;
    p = (char *)fc_ref_0->ptr( off);
    if (p == (char *)0)
        return -1;
    if (old_len > 0u) {
        const char *old = (const char *)fc_ref_0->ptr( n->text_off);
        if (old != (const char *)0)
            memcpy(p, old, old_len);
    }
    memcpy(p + old_len, text, len);
    p[old_len + len] = '\0';
    n = fc_dom_mut(doc, node);
    if (n == (fc_node *)0)
        return -1;
    n->text_off = off;
    n->text_len = old_len + len;
    return 0;
}

static const fc_attr *fc_dom_attrs(const fc_document *doc, const fc_node *n) {
    FCArena *fc_ref_0 = &doc->attrs;
    if (n == (fc_node *)0 || n->attrs_off == FC_NONE_ID || n->attr_count == 0u)
        return (const fc_attr *)0;
    return (const fc_attr *)fc_ref_0->ptr( n->attrs_off);
}

int fc_dom_set_attr(fc_document *doc, fc_node_id node, const char *name, const char *value) {
    FCIntern *fc_ref_0 = doc->intern;
    FCArena *fc_ref_1 = &doc->attrs;
    fc_node *n;
    uint32_t name_id;
    uint32_t vlen;
    uint32_t voff;
    uint32_t i;
    const fc_attr *attrs;
    char *lower;
    size_t nlen;
    if (doc == (fc_document *)0 || name == (const char *)0 || value == (const char *)0)
        return -1;
    n = fc_dom_mut(doc, node);
    if (n == (fc_node *)0 || doc->intern == (FCIntern *)0)
        return -1;
    nlen = strlen(name);
    lower = (char *)malloc(nlen + 1u);
    if (lower == (char *)0)
        return -1;
    for (i = 0; i < (uint32_t)nlen; i++)
        ((unsigned char *)lower)[i] = (unsigned char)tolower((unsigned char)name[i]);
    lower[nlen] = '\0';
    name_id = fc_ref_0->put( lower, (uint32_t)nlen);
    free(lower);
    if (name_id == FC_NONE_ID)
        return -1;
    vlen = (uint32_t)strlen(value);
    voff = fc_dom_store_text(doc, value, vlen);
    if (vlen > 0u && voff == FC_NONE_ID)
        return -1;

    n = fc_dom_mut(doc, node);
    if (n == (fc_node *)0)
        return -1;
    attrs = fc_dom_attrs(doc, n);
    for (i = 0; i < n->attr_count; i++) {
        if (attrs[i].name_id == name_id) {
            fc_attr *w = (fc_attr *)fc_ref_1->ptr( n->attrs_off);
            if (w != (fc_attr *)0) {
                w[i].value_off = voff;
                w[i].value_len = vlen;
            }
            return 0;
        }
    }
    {
        uint32_t new_off;
        uint32_t new_count = n->attr_count + 1u;
        fc_attr *dst;
        new_off = fc_ref_1->alloc( new_count * (uint32_t)sizeof(fc_attr));
        if (new_off == FC_NONE_ID)
            return -1;
        dst = (fc_attr *)fc_ref_1->ptr( new_off);
        if (dst == (fc_attr *)0)
            return -1;
        if (n->attr_count > 0u && attrs != (const fc_attr *)0)
            memcpy(dst, attrs, n->attr_count * (uint32_t)sizeof(fc_attr));
        dst[n->attr_count].name_id = name_id;
        dst[n->attr_count].value_off = voff;
        dst[n->attr_count].value_len = vlen;
        n = fc_dom_mut(doc, node);
        if (n == (fc_node *)0)
            return -1;
        n->attrs_off = new_off;
        n->attr_count = new_count;
    }
    return 0;
}

/* XML/XHTML variant: attribute names keep their original case. */
int fc_dom_set_attr_exact(fc_document *doc, fc_node_id node, const char *name, const char *value) {
    FCIntern *fc_ref_0 = doc->intern;
    FCArena *fc_ref_1 = &doc->attrs;
    fc_node *n;
    uint32_t name_id;
    uint32_t vlen;
    uint32_t voff;
    uint32_t i;
    const fc_attr *attrs;
    if (doc == (fc_document *)0 || name == (const char *)0 || value == (const char *)0)
        return -1;
    n = fc_dom_mut(doc, node);
    if (n == (fc_node *)0 || doc->intern == (FCIntern *)0)
        return -1;
    name_id = fc_ref_0->cstr( name);
    if (name_id == FC_NONE_ID)
        return -1;
    vlen = (uint32_t)strlen(value);
    voff = fc_dom_store_text(doc, value, vlen);
    if (vlen > 0u && voff == FC_NONE_ID)
        return -1;
    n = fc_dom_mut(doc, node);
    if (n == (fc_node *)0)
        return -1;
    attrs = fc_dom_attrs(doc, n);
    for (i = 0u; i < n->attr_count; i++) {
        if (attrs[i].name_id == name_id) {
            fc_attr *w = (fc_attr *)fc_ref_1->ptr( n->attrs_off);
            if (w != (fc_attr *)0) {
                w[i].value_off = voff;
                w[i].value_len = vlen;
            }
            return 0;
        }
    }
    {
        uint32_t new_off = fc_ref_1->alloc( (n->attr_count + 1u) * (uint32_t)sizeof(fc_attr));
        fc_attr *dst;
        if (new_off == FC_NONE_ID)
            return -1;
        dst = (fc_attr *)fc_ref_1->ptr( new_off);
        if (dst == (fc_attr *)0)
            return -1;
        if (n->attr_count > 0u && attrs != (const fc_attr *)0)
            memcpy(dst, attrs, n->attr_count * (uint32_t)sizeof(fc_attr));
        dst[n->attr_count].name_id = name_id;
        dst[n->attr_count].value_off = voff;
        dst[n->attr_count].value_len = vlen;
        n = fc_dom_mut(doc, node);
        if (n == (fc_node *)0)
            return -1;
        n->attrs_off = new_off;
        n->attr_count = n->attr_count + 1u;
    }
    return 0;
}

const char *fc_dom_get_attr(const fc_document *doc, fc_node_id node, const char *name) {
    FCIntern *fc_ref_0 = doc->intern;
    FCArena *fc_ref_1 = &doc->text;
    const fc_node *n;
    const fc_attr *attrs;
    uint32_t name_id;
    uint32_t i;
    if (doc == (const fc_document *)0 || name == (const char *)0)
        return "";
    n = fc_dom_node(doc, node);
    if (n == (const fc_node *)0)
        return "";
    if (n->attrs_off == FC_NONE_ID || n->attr_count == 0u || doc->intern == (FCIntern *)0)
        return "";
    attrs = fc_dom_attrs(doc, n);
    if (attrs == (const fc_attr *)0)
        return "";
    if (doc->intern != (FCIntern *)0 && name[0] != '\0') {
        char lower[64];
        size_t i2;
        size_t nlen = strlen(name);
        if (nlen < sizeof(lower)) {
            for (i2 = 0; i2 < nlen; i2++)
                ((unsigned char *)lower)[i2] = (unsigned char)tolower((unsigned char)name[i2]);
            lower[nlen] = '\0';
            name_id = fc_ref_0->id( lower, (uint32_t)nlen);
            if (name_id == FC_NONE_ID)
                return "";
            for (i = 0; i < n->attr_count; i++) {
                if (attrs[i].name_id == name_id) {
                    if (attrs[i].value_len == 0u)
                        return "";
                    return (const char *)fc_ref_1->ptr( attrs[i].value_off);
                }
            }
            return "";
        }
    }
    for (i = 0; i < n->attr_count; i++) {
        const char *an = fc_ref_0->str( attrs[i].name_id);
        if (an != (const char *)0 && strcmp(an, name) == 0) {
            if (attrs[i].value_len == 0u)
                return "";
            return (const char *)fc_ref_1->ptr( attrs[i].value_off);
        }
    }
    return "";
}

int fc_dom_remove_attr(fc_document *doc, fc_node_id node, const char *name) {
    FCIntern *fc_ref_0 = doc->intern;
    FCArena *fc_ref_1 = &doc->attrs;
    fc_node *n;
    fc_attr *attrs;
    uint32_t name_id;
    uint32_t i;
    char lower[64];
    size_t nlen;
    size_t i2;
    if (doc == (fc_document *)0 || name == (const char *)0)
        return -1;
    n = fc_dom_mut(doc, node);
    if (n == (fc_node *)0)
        return -1;
    nlen = strlen(name);
    if (nlen >= sizeof(lower))
        return -1;
    for (i2 = 0; i2 < nlen; i2++)
        ((unsigned char *)lower)[i2] = (unsigned char)tolower((unsigned char)name[i2]);
    lower[nlen] = '\0';
    if (doc->intern == (FCIntern *)0)
        return -1;
    name_id = fc_ref_0->id( lower, (uint32_t)nlen);
    if (name_id == FC_NONE_ID)
        return -1;
    attrs = (fc_attr *)fc_ref_1->ptr( n->attrs_off);
    if (attrs == (fc_attr *)0)
        return -1;
    for (i = 0; i < n->attr_count; i++) {
        if (attrs[i].name_id == name_id) {
            if (i + 1u < n->attr_count)
                memmove(&attrs[i], &attrs[i + 1u], (n->attr_count - i - 1u) * (uint32_t)sizeof(fc_attr));
            n->attr_count--;
            if (n->attr_count == 0u)
                n->attrs_off = FC_NONE_ID;
            return 0;
        }
    }
    return -1;
}

const fc_node *fc_dom_node(const fc_document *doc, fc_node_id id) {
    return fc_dom_mut(doc, id);
}

const char *fc_dom_tag(const fc_document *doc, fc_node_id id) {
    FCIntern *fc_ref_0 = doc->intern;
    const fc_node *n;
    if (doc == (const fc_document *)0 || doc->intern == (FCIntern *)0)
        return "";
    n = fc_dom_node(doc, id);
    if (n == (const fc_node *)0)
        return "";
    return fc_ref_0->str( n->tag_id);
}

const char *fc_dom_text(const fc_document *doc, fc_node_id id, uint32_t *len) {
    FCArena *fc_ref_0 = &doc->text;
    const fc_node *n;
    const char *p;
    if (len != (uint32_t *)0)
        *len = 0u;
    if (doc == (const fc_document *)0)
        return "";
    n = fc_dom_node(doc, id);
    if (n == (fc_node *)0 || n->text_off == FC_NONE_ID || n->text_len == 0u)
        return "";
    p = (const char *)fc_ref_0->ptr( n->text_off);
    if (p == (const char *)0)
        return "";
    if (len != (uint32_t *)0)
        *len = n->text_len;
    return p;
}

static fc_node_id fc_dom_find_rec(const fc_document *doc, fc_node_id id, const char *want) {
    const fc_node *n = fc_dom_node(doc, id);
    fc_node_id cur;
    if (n == (const fc_node *)0)
        return FC_NONE_ID;
    if (n->kind == FC_NODE_ELEMENT) {
        const char *aid = fc_dom_get_attr(doc, id, "id");
        if (aid != (const char *)0 && strcmp(aid, want) == 0)
            return id;
    }
    cur = n->first_child;
    while (cur != FC_NONE_ID) {
        fc_node_id found = fc_dom_find_rec(doc, cur, want);
        if (found != FC_NONE_ID)
            return found;
        n = fc_dom_node(doc, cur);
        if (n == (const fc_node *)0)
            break;
        cur = n->next_sibling;
    }
    return FC_NONE_ID;
}

fc_node_id fc_dom_find_by_id(const fc_document *doc, const char *id) {
    fc_node_id count;
    fc_node_id i;
    if (doc == (const fc_document *)0 || id == (const char *)0)
        return FC_NONE_ID;
    count = fc_dom_count(doc);
    if (count > 0u) {
        fc_node_id found = fc_dom_find_rec(doc, 0u, id);
        if (found != FC_NONE_ID)
            return found;
    }
    for (i = 0u; i < count; i++) {
        const fc_node *n = fc_dom_node(doc, i);
        if (n != (const fc_node *)0 && n->kind == FC_NODE_ELEMENT) {
            const char *aid = fc_dom_get_attr(doc, i, "id");
            if (aid != (const char *)0 && strcmp(aid, id) == 0)
                return i;
        }
    }
    return FC_NONE_ID;
}

uint32_t fc_dom_count(const fc_document *doc) {
    uint32_t result = 0u;
    if (doc != (const fc_document *)0 && doc->nodes.data != (unsigned char *)0)
        result = doc->nodes.len / (uint32_t)sizeof(fc_node);
    return result;
}


/* Clone an element (same tag + attributes) into a fresh unattached node.
 * Used by the HTML tree builder's active formatting reconstruction and
 * adoption agency algorithm. */
fc_node_id fc_dom_clone_element(fc_document *doc, fc_node_id src_id) {
    FCIntern *fc_ref_0 = doc->intern;
    FCArena *fc_ref_1 = &doc->text;
    const fc_node *src;
    fc_node_id dst_id;
    uint32_t i;
    const fc_attr *attrs;
    if (doc == (fc_document *)0)
        return FC_NONE_ID;
    src = fc_dom_node(doc, src_id);
    if (src == (const fc_node *)0 || src->kind != FC_NODE_ELEMENT)
        return FC_NONE_ID;
    dst_id = fc_dom_create(doc, FC_NODE_ELEMENT, src->tag_id);
    if (dst_id == FC_NONE_ID)
        return FC_NONE_ID;
    src = fc_dom_node(doc, src_id);
    if (src == (const fc_node *)0)
        return dst_id;
    attrs = fc_dom_attrs(doc, src);
    if (attrs == (const fc_attr *)0 || src->attr_count == 0u)
        return dst_id;
    for (i = 0u; i < src->attr_count; i++) {
        const char *nm = fc_ref_0->str( attrs[i].name_id);
        const char *vl = "";
        if (attrs[i].value_len > 0u) {
            const char *p = (const char *)fc_ref_1->ptr( attrs[i].value_off);
            if (p != (const char *)0)
                vl = p;
        }
        if (nm != (const char *)0)
            fc_dom_set_attr(doc, dst_id, nm, vl);
    }
    return dst_id;
}

/* ---- selftest (called by tests / integration owner) ---- */

static int fc_dom_check(const char *name, int ok) {
    fprintf(stderr, "fc_dom: %-38s %s\n", name, ok ? "ok" : "FAIL");
    return ok ? 0 : 1;
}

int fc_dom_selftest(void) {
    int fails = 0;
    FCIntern intern;
    fc_document doc;
    fc_node_id root, body, div, span, text, comment;
    const fc_node *dn;
    const char *s;
    uint32_t len = 0u;

    memset(&intern, 0, sizeof(intern));
    memset(&doc, 0, sizeof(doc));
    if (intern.init() != 0)
        return 1;
    fails += fc_dom_check("init", fc_dom_init(&doc, &intern) == 0);
    root = fc_dom_create(&doc, FC_NODE_DOCUMENT, 0u);
    body = fc_dom_create_element(&doc, "body");
    fails += fc_dom_check("create document/element", root == 0u && body != FC_NONE_ID);
    fails += fc_dom_check("tag name", strcmp(fc_dom_tag(&doc, body), "body") == 0);
    fails += fc_dom_check("append", fc_dom_append(&doc, root, body) == 0);
    dn = fc_dom_node(&doc, body);
    fails += fc_dom_check("parent link", dn != (const fc_node *)0 && dn->parent == root);
    fails += fc_dom_check("first/last link", fc_dom_node(&doc, root)->first_child == body &&
                          fc_dom_node(&doc, root)->last_child == body);

    div = fc_dom_create_element(&doc, "div");
    span = fc_dom_create_element(&doc, "span");
    fails += fc_dom_check("append children", fc_dom_append(&doc, body, div) == 0 &&
                          fc_dom_append(&doc, body, span) == 0);
    fails += fc_dom_check("prev sibling", fc_dom_node(&doc, span)->prev_sibling == div);
    fails += fc_dom_check("next sibling", fc_dom_node(&doc, div)->next_sibling == span);

    fails += fc_dom_check("set attr", fc_dom_set_attr(&doc, div, "id", "main") == 0 &&
                          fc_dom_set_attr(&doc, div, "class", "a b") == 0);
    s = fc_dom_get_attr(&doc, div, "id");
    fails += fc_dom_check("get attr", s != (const char *)0 && strcmp(s, "main") == 0);
    s = fc_dom_get_attr(&doc, div, "CLASS");
    fails += fc_dom_check("get attr case-insensitive", s != (const char *)0 && strcmp(s, "a b") == 0);
    fails += fc_dom_check("overwrite attr", fc_dom_set_attr(&doc, div, "id", "top") == 0 &&
                          strcmp(fc_dom_get_attr(&doc, div, "id"), "top") == 0);
    fails += fc_dom_check("missing attr", fc_dom_get_attr(&doc, div, "nope")[0] == '\0');
    fails += fc_dom_check("remove attr", fc_dom_remove_attr(&doc, div, "class") == 0 &&
                          fc_dom_get_attr(&doc, div, "class")[0] == '\0' &&
                          fc_dom_node(&doc, div)->attr_count == 1u);

    text = fc_dom_create_text(&doc, "hello", 5u);
    fails += fc_dom_check("create text", text != FC_NONE_ID && fc_dom_append(&doc, div, text) == 0);
    s = fc_dom_text(&doc, text, &len);
    fails += fc_dom_check("text content", len == 5u && memcmp(s, "hello", 5u) == 0);
    fails += fc_dom_check("append text", fc_dom_append_text(&doc, text, " world", 6u) == 0);
    s = fc_dom_text(&doc, text, &len);
    fails += fc_dom_check("appended text", len == 11u && memcmp(s, "hello world", 11u) == 0);

    comment = fc_dom_create(&doc, FC_NODE_COMMENT, 0u);
    fails += fc_dom_check("comment node", comment != FC_NONE_ID &&
                          fc_dom_set_text(&doc, comment, "note", 4u) == 0 &&
                          fc_dom_append(&doc, body, comment) == 0);

    fails += fc_dom_check("find by id", fc_dom_find_by_id(&doc, "top") == div &&
                          fc_dom_find_by_id(&doc, "missing") == FC_NONE_ID);

    fails += fc_dom_check("remove", fc_dom_remove(&doc, span) == 0 &&
                          fc_dom_node(&doc, div)->next_sibling == comment &&
                          fc_dom_node(&doc, body)->last_child == comment);
    fails += fc_dom_check("remove reparent keeps sibling links",
                          fc_dom_append(&doc, span, text) == 0 &&
                          fc_dom_node(&doc, text)->parent == span &&
                          fc_dom_node(&doc, div)->first_child == FC_NONE_ID);
    fails += fc_dom_check("insert before", fc_dom_insert_before(&doc, body, div, comment) == 0 &&
                          fc_dom_node(&doc, body)->first_child == div &&
                          fc_dom_node(&doc, div)->next_sibling == comment);
    fails += fc_dom_check("count nodes", fc_dom_count(&doc) == 6u);

    fc_dom_drop(&doc);
    intern.drop();
    fprintf(stderr, "fc_dom: %s (%d failure%s)\n", fails == 0 ? "PASS" : "FAIL", fails, fails == 1 ? "" : "s");
    return fails == 0 ? 0 : 1;
}

