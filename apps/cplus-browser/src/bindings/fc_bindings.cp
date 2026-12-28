/* fc_bindings.cp — JS <-> DOM bridge for cplus-browser (Wave 2).
 *
 * Minimal but functional document bindings on top of the frozen
 * fc_bindings.hp contract: window/document/console globals, element lookup
 * (getElementById, querySelector(All), getElementsByTagName/ClassName),
 * innerText / textContent / innerHTML accessors, attribute and tree
 * mutation, document.write, createElement/createTextNode, and ordered
 * execution of inline and external <script> tags.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "../include/fc_base.hp"
#include "../include/fc_bindings.hp"
#include "../include/fc_html.hp"
#include "../js/fc_js_internal.hp"

int fc_dom_insert_before(fc_document *doc, fc_node_id parent, fc_node_id child, fc_node_id ref);

typedef struct fcjs_bind {
    fc_binding_ctx *pub;
    fc_js_value doc_obj;
    fc_js_value window_obj;
    fc_js_value location_obj;
    fc_node_id write_parent;
    int script_depth;
} fcjs_bind;

static CPLUS_NULLABLE fcjs_bind *g_bind = (fcjs_bind *)0;

/* ---- small string builder ---------------------------------------------- */

typedef struct bbuf {
    char *data;
    uint32_t len;
    uint32_t cap;
    int bad;
} bbuf;

static void bb_init(bbuf *b) {
    b->data = (char *)fcjs_zone_get(64u);
    b->len = 0u;
    b->cap = 64u;
    b->bad = 0;
    if (b->data == (char *)0) {
        b->bad = 1;
        b->cap = 0u;
        return;
    }
    b->data[0] = '\0';
}

static void bb_put(bbuf *b, const char *s, uint32_t n) {
    if (b->bad || b->data == (char *)0)
        return;
    if (b->len + n + 1u > b->cap) {
        uint32_t ncap = b->cap * 2u;
        char *nd;
        while (ncap < b->len + n + 1u) ncap *= 2u;
        nd = (char *)fcjs_zone_grow(b->data, ncap);
        if (nd == (char *)0) {
            b->bad = 1;
            return;
        }
        b->data = nd;
        b->cap = ncap;
    }
    if (n > 0u)
        memcpy(b->data + b->len, s, n);
    b->len += n;
    b->data[b->len] = '\0';
}

static void bb_puts(bbuf *b, const char *s) { bb_put(b, s, (uint32_t)strlen(s)); }

static const char *bb_cstr(bbuf *b) {
    return (b->data != (char *)0) ? b->data : "";
}

/* ---- DOM helpers -------------------------------------------------------- */

static fc_node_id bind_first_by_tag(const fc_document *doc, fc_node_id root, const char *tag) {
    const fc_node *n;
    fc_node_id child;
    if (root == FC_NONE_ID)
        return FC_NONE_ID;
    n = fc_dom_node(doc, root);
    if (n == (const fc_node *)0)
        return FC_NONE_ID;
    if (n->kind == FC_NODE_ELEMENT) {
        const char *t = fc_dom_tag(doc, root);
        if (t != (const char *)0 && strcmp(t, tag) == 0)
            return root;
    }
    child = n->first_child;
    while (child != FC_NONE_ID) {
        fc_node_id found = bind_first_by_tag(doc, child, tag);
        if (found != FC_NONE_ID)
            return found;
        {
            const fc_node *cn = fc_dom_node(doc, child);
            if (cn == (const fc_node *)0)
                break;
            child = cn->next_sibling;
        }
    }
    return FC_NONE_ID;
}

static void bind_text_walk(const fc_document *doc, fc_node_id node, bbuf *out) {
    const fc_node *n = fc_dom_node(doc, node);
    fc_node_id child;
    if (n == (const fc_node *)0)
        return;
    if (n->kind == FC_NODE_TEXT) {
        uint32_t len = 0u;
        const char *t = fc_dom_text(doc, node, &len);
        if (t != (const char *)0 && len > 0u)
            bb_put(out, t, len);
        return;
    }
    if (n->kind == FC_NODE_COMMENT || n->kind == FC_NODE_DOCTYPE)
        return;
    child = n->first_child;
    while (child != FC_NONE_ID) {
        const fc_node *cn;
        bind_text_walk(doc, child, out);
        cn = fc_dom_node(doc, child);
        if (cn == (const fc_node *)0)
            break;
        child = cn->next_sibling;
    }
}

static fc_js_value bind_text_value(fcjs_bind *bd, fc_node_id node) {
    bbuf b;
    bb_init(&b);
    bind_text_walk(bd->pub->doc, node, &b);
    {
        fc_js_value v = fcjs_str(bd->pub->vm, bb_cstr(&b), b.len);
        fcjs_zone_drop(b.data);
        return v;
    }
}

static void bind_clear_children(fc_document *doc, fc_node_id node) {
    const fc_node *n = fc_dom_node(doc, node);
    while (n != (const fc_node *)0 && n->first_child != FC_NONE_ID) {
        if (fc_dom_remove(doc, n->first_child) != 0)
            break;
        n = fc_dom_node(doc, node);
    }
}

static void bind_set_text(fc_document *doc, fc_node_id node, const char *text, uint32_t len) {
    bind_clear_children(doc, node);
    if (len > 0u) {
        fc_node_id tn = fc_dom_create_text(doc, text, len);
        if (tn != FC_NONE_ID)
            fc_dom_append(doc, node, tn);
    }
}

static fc_node_id bind_import_node(fc_document *dst, const fc_document *src, fc_node_id sid) {
    const fc_node *sn = fc_dom_node(src, sid);
    fc_node_id out = FC_NONE_ID;
    fc_node_id ch;
    uint32_t i;
    if (sn == (const fc_node *)0)
        return FC_NONE_ID;
    if (sn->kind == FC_NODE_TEXT) {
        uint32_t tl = 0u;
        const char *t = fc_dom_text(src, sid, &tl);
        return fc_dom_create_text(dst, t != (const char *)0 ? t : "", tl);
    }
    if (sn->kind != FC_NODE_ELEMENT)
        return FC_NONE_ID;
    out = fc_dom_create_element(dst, fc_dom_tag(src, sid));
    if (out == FC_NONE_ID)
        return FC_NONE_ID;
    for (i = 0; i < sn->attr_count; i++) {
        const fc_attr *at = (const fc_attr *)fc_arena_ptr(&src->attrs,
                               sn->attrs_off + i * (uint32_t)sizeof(fc_attr));
        const char *nm;
        const char *val;
        if (at == (const fc_attr *)0)
            break;
        nm = fc_intern_str(src->intern, at->name_id);
        val = (const char *)fc_arena_ptr(&src->text, at->value_off);
        if (nm != (const char *)0)
            fc_dom_set_attr(dst, out, nm, val != (const char *)0 ? val : "");
    }
    ch = sn->first_child;
    while (ch != FC_NONE_ID) {
        const fc_node *cn;
        fc_node_id imp;
        imp = bind_import_node(dst, src, ch);
        if (imp != FC_NONE_ID)
            fc_dom_append(dst, out, imp);
        cn = fc_dom_node(src, ch);
        if (cn == (const fc_node *)0)
            break;
        ch = cn->next_sibling;
    }
    return out;
}

static void bind_append_fragment(fc_document *doc, fc_node_id parent, const char *html, uint32_t len) {
    fc_document tmp;
    fc_node_id frag = FC_NONE_ID;
    const fc_node *f;
    fc_node_id child;
    if (len == 0u)
        return;
    if (fc_dom_init(&tmp, doc->intern) != 0)
        return;
    if (fc_html_parse_fragment(&tmp, "div", (const unsigned char *)html, len, &frag) == 0 &&
        frag != FC_NONE_ID) {
        f = fc_dom_node(&tmp, frag);
        if (f != (const fc_node *)0) {
            child = f->first_child;
            while (child != FC_NONE_ID) {
                const fc_node *cn = fc_dom_node(&tmp, child);
                fc_node_id next;
                fc_node_id imp;
                if (cn == (const fc_node *)0)
                    break;
                next = cn->next_sibling;
                imp = bind_import_node(doc, &tmp, child);
                if (imp != FC_NONE_ID)
                    fc_dom_append(doc, parent, imp);
                child = next;
            }
        }
    }
    fc_dom_drop(&tmp);
}

static fc_js_value bind_inner_html(fcjs_bind *bd, fc_node_id node) {
    fc_arena arena;
    uint32_t n;
    fc_js_value out;
    if (fc_arena_init(&arena, 256u) != 0)
        return fcjs_cstr(bd->pub->vm, "");
    n = fc_html_serialize(bd->pub->doc, node, &arena);
    if (n == 0u) {
        fc_arena_drop(&arena);
        return fcjs_cstr(bd->pub->vm, "");
    }
    {
        const char *p = (const char *)fc_arena_ptr(&arena, 0u);
        out = fcjs_str(bd->pub->vm, p != (const char *)0 ? p : "", n);
    }
    fc_arena_drop(&arena);
    return out;
}

static int bind_has_class(fc_document *doc, fc_node_id node, const char *cls) {
    const char *c = fc_dom_get_attr(doc, node, "class");
    uint32_t clen;
    size_t nlen;
    if (c == (const char *)0 || *c == '\0')
        return 0;
    clen = (uint32_t)strlen(c);
    nlen = strlen(cls);
    if (nlen == 0 || nlen > clen)
        return 0;
    {
        uint32_t i = 0u;
        while (i + nlen <= clen) {
            int left_ok = (i == 0u) || c[i - 1u] == ' ' || c[i - 1u] == '\t' || c[i - 1u] == '\n';
            int right_ok = (i + (uint32_t)nlen == clen) || c[i + (uint32_t)nlen] == ' ' ||
                           c[i + (uint32_t)nlen] == '\t' || c[i + (uint32_t)nlen] == '\n';
            if (left_ok && right_ok && memcmp(c + i, cls, nlen) == 0)
                return 1;
            i++;
        }
    }
    return 0;
}

/* match a single compound selector (tag, #id, .class compositions) */
static int bind_match_compound(fc_document *doc, fc_node_id node, const char *sel, uint32_t slen) {
    uint32_t i = 0u;
    const fc_node *n = fc_dom_node(doc, node);
    if (n == (const fc_node *)0 || n->kind != FC_NODE_ELEMENT)
        return 0;
    if (slen == 0u)
        return 1;
    while (i < slen) {
        uint32_t start = i;
        if (sel[i] == '#') {
            const char *id;
            i++;
            start = i;
            while (i < slen && sel[i] != '#' && sel[i] != '.') i++;
            id = fc_dom_get_attr(doc, node, "id");
            if (id == (const char *)0)
                return 0;
            if (strlen(id) != (size_t)(i - start) || memcmp(id, sel + start, i - start) != 0)
                return 0;
        } else if (sel[i] == '.') {
            char cls[128];
            uint32_t cl;
            const char *c;
            i++;
            start = i;
            while (i < slen && sel[i] != '#' && sel[i] != '.') i++;
            cl = i - start;
            if (cl == 0u || cl >= sizeof(cls))
                return 0;
            memcpy(cls, sel + start, cl);
            cls[cl] = '\0';
            c = fc_dom_get_attr(doc, node, "class");
            if (c == (const char *)0)
                return 0;
            {
                const char *hit = strstr(c, cls);
                if (hit == (const char *)0)
                    return 0;
            }
        } else {
            const char *tag = fc_dom_tag(doc, node);
            i++;
            while (i < slen && sel[i] != '#' && sel[i] != '.') i++;
            if (tag == (const char *)0)
                return 0;
            if (strlen(tag) != (size_t)(i - start) || memcmp(tag, sel + start, i - start) != 0)
                return 0;
        }
    }
    return 1;
}

static int bind_match_selector(fc_document *doc, fc_node_id node, const char *sel, uint32_t slen) {
    /* supports descendant combinators separated by spaces */
    uint32_t end = slen;
    uint32_t start;
    int matched;
    while (end > 0u && (sel[end - 1u] == ' ' || sel[end - 1u] == '\t'))
        end--;
    if (end == 0u)
        return 0;
    start = end;
    while (start > 0u && sel[start - 1u] != ' ' && sel[start - 1u] != '\t')
        start--;
    matched = bind_match_compound(doc, node, sel + start, end - start);
    if (!matched)
        return 0;
    if (start == 0u)
        return 1;
    {
        const fc_node *n = fc_dom_node(doc, node);
        fc_node_id p = n != (const fc_node *)0 ? n->parent : FC_NONE_ID;
        uint32_t pstart = start;
        while (pstart > 0u && (sel[pstart - 1u] == ' ' || sel[pstart - 1u] == '\t'))
            pstart--;
        if (pstart == 0u)
            return 1;
        while (p != FC_NONE_ID) {
            const fc_node *pn = fc_dom_node(doc, p);
            if (pn == (const fc_node *)0)
                break;
            if (bind_match_selector(doc, p, sel, pstart))
                return 1;
            p = pn->parent;
        }
    }
    return 0;
}

static int bind_match_any_selector(fc_document *doc, fc_node_id node, const char *sel, uint32_t slen) {
    uint32_t i = 0u, start = 0u;
    while (i <= slen) {
        if (i == slen || sel[i] == ',') {
            uint32_t s = start, e = i;
            while (s < e && (sel[s] == ' ' || sel[s] == '\t')) s++;
            while (e > s && (sel[e - 1u] == ' ' || sel[e - 1u] == '\t')) e--;
            if (e > s && bind_match_selector(doc, node, sel + s, e - s))
                return 1;
            start = i + 1u;
        }
        i++;
    }
    return 0;
}

/* collected matches */
typedef struct bind_matches {
    fc_node_id ids[512];
    uint32_t count;
} bind_matches;

static void bind_query_collect(fc_document *doc, fc_node_id node, const char *sel, uint32_t slen,
                               bind_matches *out) {
    const fc_node *n = fc_dom_node(doc, node);
    fc_node_id child;
    if (n == (const fc_node *)0)
        return;
    if (n->kind == FC_NODE_ELEMENT && bind_match_any_selector(doc, node, sel, slen)) {
        if (out->count < 512u)
            out->ids[out->count++] = node;
    }
    child = n->first_child;
    while (child != FC_NONE_ID) {
        const fc_node *cn;
        bind_query_collect(doc, child, sel, slen, out);
        cn = fc_dom_node(doc, child);
        if (cn == (const fc_node *)0)
            break;
        child = cn->next_sibling;
    }
}

static fc_node_id bind_query_first(fc_document *doc, fc_node_id root, const char *sel, uint32_t slen) {
    bind_matches m;
    m.count = 0u;
    bind_query_collect(doc, root, sel, slen, &m);
    return m.count > 0u ? m.ids[0] : FC_NONE_ID;
}

static fc_js_value bind_matches_to_array(fcjs_bind *bd, const bind_matches *m) {
    fc_js_value arr = fcjs_new_array(bd->pub->vm);
    uint32_t i;
    for (i = 0; i < m->count; i++)
        fcjs_array_push(bd->pub->vm, arr, fcjs_new_host(bd->pub->vm, FCJS_HOST_NODE, (int)m->ids[i]));
    return arr;
}

static fc_js_value bind_node_obj(fcjs_bind *bd, fc_node_id node) {
    if (node == FC_NONE_ID)
        return fcjs_null();
    return fcjs_new_host(bd->pub->vm, FCJS_HOST_NODE, (int)node);
}

/* ---- style attribute manipulation -------------------------------------- */

static void bind_kebab_name(const char *camel, char *out, uint32_t cap) {
    uint32_t i = 0u, k = 0u;
    while (camel[i] != '\0' && k + 2u < cap) {
        char c = camel[i];
        if (c >= 'A' && c <= 'Z') {
            if (k > 0u)
                out[k++] = '-';
            out[k++] = (char)(c - 'A' + 'a');
        } else {
            out[k++] = c;
        }
        i++;
    }
    out[k] = '\0';
}

static int bind_style_get(fc_document *doc, fc_node_id node, const char *prop, char *out, uint32_t cap) {
    const char *st = fc_dom_get_attr(doc, node, "style");
    char kebab[64];
    uint32_t klen;
    if (st == (const char *)0)
        return 0;
    bind_kebab_name(prop, kebab, sizeof(kebab));
    klen = (uint32_t)strlen(kebab);
    {
        const char *p = st;
        while (*p != '\0') {
            while (*p == ' ' || *p == ';' || *p == '\t') p++;
            {
                const char *colon = strchr(p, ':');
                const char *semi = strchr(p, ';');
                if (colon == (const char *)0)
                    break;
                if (colon > p) {
                    uint32_t nlen = (uint32_t)(colon - p);
                    while (nlen > 0u && (p[nlen - 1u] == ' ' || p[nlen - 1u] == '\t')) nlen--;
                    if (nlen == klen && strncmp(p, kebab, klen) == 0) {
                        const char *v = colon + 1;
                        const char *vend = semi != (const char *)0 ? semi : v + strlen(v);
                        uint32_t vl;
                        while (v < vend && (*v == ' ' || *v == '\t')) v++;
                        while (vend > v && (vend[-1] == ' ' || vend[-1] == '\t')) vend--;
                        vl = (uint32_t)(vend - v);
                        if (vl >= cap) vl = cap - 1u;
                        memcpy(out, v, vl);
                        out[vl] = '\0';
                        return 1;
                    }
                }
                if (semi == (const char *)0)
                    break;
                p = semi + 1;
            }
        }
    }
    return 0;
}

static void bind_style_set(fcjs_bind *bd, fc_node_id node, const char *prop, const char *value) {
    fc_document *doc = bd->pub->doc;
    const char *old = fc_dom_get_attr(doc, node, "style");
    char kebab[64];
    bbuf nb;
    uint32_t klen;
    bind_kebab_name(prop, kebab, sizeof(kebab));
    klen = (uint32_t)strlen(kebab);
    bb_init(&nb);
    if (old != (const char *)0 && *old != '\0') {
        const char *p = old;
        while (*p != '\0') {
            const char *semi = strchr(p, ';');
            const char *seg_end = semi != (const char *)0 ? semi : p + strlen(p);
            const char *colon = strchr(p, ':');
            uint32_t nlen;
            while (p < seg_end && (*p == ' ' || *p == '\t')) p++;
            while (seg_end > p && (seg_end[-1] == ' ' || seg_end[-1] == '\t')) seg_end--;
            if (colon != (const char *)0 && colon < seg_end) {
                nlen = (uint32_t)(colon - p);
                while (nlen > 0u && (p[nlen - 1u] == ' ' || p[nlen - 1u] == '\t')) nlen--;
                if (!(nlen == klen && strncmp(p, kebab, klen) == 0) && seg_end > p) {
                    if (nb.len > 0u) bb_puts(&nb, "; ");
                    bb_put(&nb, p, (uint32_t)(seg_end - p));
                }
            } else if (seg_end > p) {
                if (nb.len > 0u) bb_puts(&nb, "; ");
                bb_put(&nb, p, (uint32_t)(seg_end - p));
            }
            if (semi == (const char *)0)
                break;
            p = semi + 1;
        }
    }
    if (value != (const char *)0 && *value != '\0') {
        if (nb.len > 0u) bb_puts(&nb, "; ");
        bb_puts(&nb, kebab);
        bb_puts(&nb, ": ");
        bb_puts(&nb, value);
    }
    fc_dom_set_attr(doc, node, "style", bb_cstr(&nb));
    fcjs_zone_drop(nb.data);
}

/* ---- DOM property access ------------------------------------------------ */

static int bind_node_get(fcjs_bind *bd, fc_node_id node, const char *name, fc_js_value *out) {
    fc_document *doc = bd->pub->doc;
    fc_js_vm *vm = bd->pub->vm;
    const fc_node *n = fc_dom_node(doc, node);
    if (n == (const fc_node *)0)
        return 0;
    if (strcmp(name, "innerText") == 0 || strcmp(name, "textContent") == 0) {
        *out = bind_text_value(bd, node);
        return 1;
    }
    if (strcmp(name, "innerHTML") == 0) {
        *out = bind_inner_html(bd, node);
        return 1;
    }
    if (strcmp(name, "outerHTML") == 0) {
        *out = bind_inner_html(bd, node);
        return 1;
    }
    if (strcmp(name, "id") == 0) {
        const char *v = fc_dom_get_attr(doc, node, "id");
        *out = fcjs_cstr(vm, v != (const char *)0 ? v : "");
        return 1;
    }
    if (strcmp(name, "className") == 0) {
        const char *v = fc_dom_get_attr(doc, node, "class");
        *out = fcjs_cstr(vm, v != (const char *)0 ? v : "");
        return 1;
    }
    if (strcmp(name, "value") == 0 || strcmp(name, "href") == 0 || strcmp(name, "src") == 0 ||
        strcmp(name, "title") == 0 || strcmp(name, "name") == 0 || strcmp(name, "type") == 0) {
        const char *v = fc_dom_get_attr(doc, node, name);
        *out = fcjs_cstr(vm, v != (const char *)0 ? v : "");
        return 1;
    }
    if (strcmp(name, "tagName") == 0 || strcmp(name, "nodeName") == 0) {
        const char *t = fc_dom_tag(doc, node);
        char up[64];
        uint32_t i = 0u;
        if (t == (const char *)0)
            t = "";
        while (t[i] != '\0' && i + 1u < sizeof(up)) {
            char c = t[i];
            up[i] = (c >= 'a' && c <= 'z') ? (char)(c - 'a' + 'A') : c;
            i++;
        }
        up[i] = '\0';
        *out = fcjs_cstr(vm, up);
        return 1;
    }
    if (strcmp(name, "children") == 0 || strcmp(name, "childNodes") == 0) {
        fc_js_value arr = fcjs_new_array(vm);
        fc_node_id child = n->first_child;
        while (child != FC_NONE_ID) {
            const fc_node *cn = fc_dom_node(doc, child);
            if (cn == (const fc_node *)0)
                break;
            if (strcmp(name, "children") != 0 || cn->kind == FC_NODE_ELEMENT)
                fcjs_array_push(vm, arr, fcjs_new_host(vm, FCJS_HOST_NODE, (int)child));
            child = cn->next_sibling;
        }
        *out = arr;
        return 1;
    }
    if (strcmp(name, "parentNode") == 0 || strcmp(name, "parentElement") == 0) {
        *out = bind_node_obj(bd, n->parent);
        return 1;
    }
    if (strcmp(name, "firstChild") == 0 || strcmp(name, "firstElementChild") == 0) {
        *out = bind_node_obj(bd, n->first_child);
        return 1;
    }
    if (strcmp(name, "lastChild") == 0 || strcmp(name, "lastElementChild") == 0) {
        *out = bind_node_obj(bd, n->last_child);
        return 1;
    }
    if (strcmp(name, "nextSibling") == 0 || strcmp(name, "nextElementSibling") == 0) {
        *out = bind_node_obj(bd, n->next_sibling);
        return 1;
    }
    if (strcmp(name, "previousSibling") == 0) {
        *out = bind_node_obj(bd, n->prev_sibling);
        return 1;
    }
    if (strcmp(name, "style") == 0) {
        *out = fcjs_new_host(vm, FCJS_HOST_STYLE, (int)node);
        return 1;
    }
    if (strcmp(name, "checked") == 0 || strcmp(name, "disabled") == 0 || strcmp(name, "hidden") == 0) {
        const char *v = fc_dom_get_attr(doc, node, name);
        *out = fcjs_bool(v != (const char *)0);
        return 1;
    }
    if (strcmp(name, "dataset") == 0) {
        *out = fcjs_new_object(vm);
        return 1;
    }
    /* methods */
    if (strcmp(name, "appendChild") == 0 || strcmp(name, "removeChild") == 0 ||
        strcmp(name, "insertBefore") == 0 || strcmp(name, "replaceChild") == 0 ||
        strcmp(name, "setAttribute") == 0 || strcmp(name, "getAttribute") == 0 ||
        strcmp(name, "removeAttribute") == 0 || strcmp(name, "addEventListener") == 0 ||
        strcmp(name, "removeEventListener") == 0 || strcmp(name, "querySelector") == 0 ||
        strcmp(name, "querySelectorAll") == 0 || strcmp(name, "getElementsByTagName") == 0 ||
        strcmp(name, "getElementsByClassName") == 0 || strcmp(name, "click") == 0 ||
        strcmp(name, "focus") == 0 || strcmp(name, "blur") == 0 || strcmp(name, "remove") == 0 ||
        strcmp(name, "contains") == 0 || strcmp(name, "matches") == 0 ||
        strcmp(name, "insertAdjacentHTML") == 0 || strcmp(name, "getBoundingClientRect") == 0) {
        *out = fcjs_new_host_method(vm, FCJS_HOST_NODE, (int)node, name);
        return 1;
    }
    return 0;
}

static int bind_node_set(fcjs_bind *bd, fc_node_id node, const char *name, fc_js_value value) {
    fc_document *doc = bd->pub->doc;
    fc_js_vm *vm = bd->pub->vm;
    if (strcmp(name, "innerText") == 0 || strcmp(name, "textContent") == 0) {
        uint32_t sid = fcjs_to_string_id(vm, value);
        bind_set_text(doc, node, fcjs_str_data(vm, sid), fcjs_str_len(vm, sid));
        return 1;
    }
    if (strcmp(name, "innerHTML") == 0) {
        uint32_t sid = fcjs_to_string_id(vm, value);
        bind_clear_children(doc, node);
        bind_append_fragment(doc, node, fcjs_str_data(vm, sid), fcjs_str_len(vm, sid));
        return 1;
    }
    if (strcmp(name, "outerHTML") == 0) {
        uint32_t sid = fcjs_to_string_id(vm, value);
        fc_node_id parent;
        const fc_node *pn = fc_dom_node(doc, node);
        if (pn == (const fc_node *)0)
            return 1;
        parent = pn->parent;
        if (parent != FC_NONE_ID) {
            fc_node_id after = pn->next_sibling;
            fc_node_id tmp_parent = parent;
            fc_document tmp;
            fc_node_id frag = FC_NONE_ID;
            if (fc_dom_init(&tmp, doc->intern) == 0) {
                if (fc_html_parse_fragment(&tmp, "div", (const unsigned char *)fcjs_str_data(vm, sid),
                                           fcjs_str_len(vm, sid), &frag) == 0 && frag != FC_NONE_ID) {
                    const fc_node *f = fc_dom_node(&tmp, frag);
                    fc_node_id child = f != (const fc_node *)0 ? f->first_child : FC_NONE_ID;
                    fc_dom_remove(doc, node);
                    while (child != FC_NONE_ID) {
                        const fc_node *cn = fc_dom_node(&tmp, child);
                        fc_node_id next = cn != (const fc_node *)0 ? cn->next_sibling : FC_NONE_ID;
                        fc_node_id imp = bind_import_node(doc, &tmp, child);
                        if (imp != FC_NONE_ID)
                            fc_dom_insert_before(doc, tmp_parent, imp, after);
                        child = next;
                    }
                }
                fc_dom_drop(&tmp);
            }
        }
        return 1;
    }
    if (strcmp(name, "id") == 0 || strcmp(name, "className") == 0 || strcmp(name, "value") == 0 ||
        strcmp(name, "href") == 0 || strcmp(name, "src") == 0 || strcmp(name, "title") == 0 ||
        strcmp(name, "type") == 0) {
        const char *attr = strcmp(name, "className") == 0 ? "class" : name;
        uint32_t sid = fcjs_to_string_id(vm, value);
        fc_dom_set_attr(doc, node, attr, fcjs_str_data(vm, sid));
        return 1;
    }
    if (strcmp(name, "checked") == 0 || strcmp(name, "disabled") == 0 || strcmp(name, "hidden") == 0) {
        if (fcjs_truthy(vm, value))
            fc_dom_set_attr(doc, node, name, "");
        else
            fc_dom_remove_attr(doc, node, name);
        return 1;
    }
    if (strcmp(name, "style") == 0) {
        if (fcjs_is_string(value)) {
            fc_dom_set_attr(doc, node, "style", fcjs_str_data(vm, fcjs_str_id_of(value)));
            return 1;
        }
        if (fcjs_is_object_val(value)) {
            fc_js_value keys = fcjs_get_prop_cstr(vm, value, "cssText");
            if (fcjs_is_string(keys)) {
                fc_dom_set_attr(doc, node, "style", fcjs_str_data(vm, fcjs_str_id_of(keys)));
                return 1;
            }
        }
        return 1;
    }
    if (strcmp(name, "textContent") == 0 || strcmp(name, "innerText") == 0)
        return 1;
    return 0;
}

/* ---- method calls ------------------------------------------------------- */

static fc_js_value bind_dom_write(fcjs_bind *bd, const char *html, uint32_t len) {
    fc_document *doc = bd->pub->doc;
    fc_node_id parent = bd->write_parent;
    if (parent == FC_NONE_ID) {
        fc_node_id body = bind_first_by_tag(doc, doc->root, "body");
        parent = body != FC_NONE_ID ? body : doc->root;
    }
    if (parent != FC_NONE_ID)
        bind_append_fragment(doc, parent, html, len);
    return fcjs_undef();
}

static fc_js_value bind_doc_call(fcjs_bind *bd, const char *name, fc_js_value *args, uint32_t argc,
                                 fc_js_value *out) {
    fc_document *doc = bd->pub->doc;
    fc_js_vm *vm = bd->pub->vm;
    if (strcmp(name, "getElementById") == 0) {
        uint32_t sid = fcjs_to_string_id(vm, arg_at(args, argc, 0));
        fc_node_id id = fc_dom_find_by_id(doc, fcjs_str_data(vm, sid));
        *out = bind_node_obj(bd, id);
        return 1;
    }
    if (strcmp(name, "querySelector") == 0) {
        uint32_t sid = fcjs_to_string_id(vm, arg_at(args, argc, 0));
        fc_node_id id = bind_query_first(doc, doc->root, fcjs_str_data(vm, sid), fcjs_str_len(vm, sid));
        *out = bind_node_obj(bd, id);
        return 1;
    }
    if (strcmp(name, "querySelectorAll") == 0) {
        uint32_t sid = fcjs_to_string_id(vm, arg_at(args, argc, 0));
        bind_matches m;
        m.count = 0u;
        bind_query_collect(doc, doc->root, fcjs_str_data(vm, sid), fcjs_str_len(vm, sid), &m);
        *out = bind_matches_to_array(bd, &m);
        return 1;
    }
    if (strcmp(name, "getElementsByTagName") == 0) {
        uint32_t sid = fcjs_to_string_id(vm, arg_at(args, argc, 0));
        fc_js_value arr = fcjs_new_array(vm);
        bind_matches m;
        uint32_t i;
        /* walk all nodes and filter by tag */
        {
            fc_node_id stack[512];
            uint32_t sp = 0u;
            m.count = 0u;
            if (doc->root != FC_NONE_ID)
                stack[sp++] = doc->root;
            while (sp > 0u) {
                fc_node_id cur = stack[--sp];
                const fc_node *cn = fc_dom_node(doc, cur);
                if (cn == (const fc_node *)0)
                    continue;
                if (cn->kind == FC_NODE_ELEMENT && fc_dom_tag(doc, cur) != (const char *)0 &&
                    strcmp(fc_dom_tag(doc, cur), fcjs_str_data(vm, sid)) == 0) {
                    if (m.count < 512u)
                        m.ids[m.count++] = cur;
                }
                {
                    fc_node_id ch = cn->first_child;
                    while (ch != FC_NONE_ID && sp < 512u) {
                        const fc_node *ccn = fc_dom_node(doc, ch);
                        if (ccn == (const fc_node *)0)
                            break;
                        stack[sp++] = ch;
                        ch = ccn->next_sibling;
                    }
                }
            }
        }
        for (i = 0; i < m.count; i++)
            fcjs_array_push(vm, arr, bind_node_obj(bd, m.ids[i]));
        *out = arr;
        return 1;
    }
    if (strcmp(name, "getElementsByClassName") == 0) {
        uint32_t sid = fcjs_to_string_id(vm, arg_at(args, argc, 0));
        fc_js_value arr = fcjs_new_array(vm);
        bind_matches m;
        uint32_t i;
        m.count = 0u;
        {
            fc_node_id stack[512];
            uint32_t sp = 0u;
            if (doc->root != FC_NONE_ID)
                stack[sp++] = doc->root;
            while (sp > 0u) {
                fc_node_id cur = stack[--sp];
                const fc_node *cn = fc_dom_node(doc, cur);
                if (cn == (const fc_node *)0)
                    continue;
                if (cn->kind == FC_NODE_ELEMENT && bind_has_class(doc, cur, fcjs_str_data(vm, sid))) {
                    if (m.count < 512u)
                        m.ids[m.count++] = cur;
                }
                {
                    fc_node_id ch = cn->first_child;
                    while (ch != FC_NONE_ID && sp < 512u) {
                        const fc_node *ccn = fc_dom_node(doc, ch);
                        if (ccn == (const fc_node *)0)
                            break;
                        stack[sp++] = ch;
                        ch = ccn->next_sibling;
                    }
                }
            }
        }
        for (i = 0; i < m.count; i++)
            fcjs_array_push(vm, arr, bind_node_obj(bd, m.ids[i]));
        *out = arr;
        return 1;
    }
    if (strcmp(name, "createElement") == 0) {
        uint32_t sid = fcjs_to_string_id(vm, arg_at(args, argc, 0));
        fc_node_id id = fc_dom_create_element(doc, fcjs_str_data(vm, sid));
        *out = bind_node_obj(bd, id);
        return 1;
    }
    if (strcmp(name, "createTextNode") == 0) {
        uint32_t sid = fcjs_to_string_id(vm, arg_at(args, argc, 0));
        fc_node_id id = fc_dom_create_text(doc, fcjs_str_data(vm, sid), fcjs_str_len(vm, sid));
        *out = bind_node_obj(bd, id);
        return 1;
    }
    if (strcmp(name, "write") == 0 || strcmp(name, "writeln") == 0) {
        uint32_t i;
        for (i = 0; i < argc; i++) {
            uint32_t sid = fcjs_to_string_id(vm, args[i]);
            bind_dom_write(bd, fcjs_str_data(vm, sid), fcjs_str_len(vm, sid));
        }
        *out = fcjs_undef();
        return 1;
    }
    if (strcmp(name, "addEventListener") == 0 || strcmp(name, "removeEventListener") == 0) {
        *out = fcjs_undef();
        return 1;
    }
    return 0;
}

static fc_js_value bind_node_call(fcjs_bind *bd, fc_node_id node, const char *name,
                                  fc_js_value *args, uint32_t argc, fc_js_value *out) {
    fc_document *doc = bd->pub->doc;
    fc_js_vm *vm = bd->pub->vm;
    if (strcmp(name, "appendChild") == 0) {
        fc_js_value av = arg_at(args, argc, 0);
        int tag = 0, handle = 0;
        if (fcjs_is_host_object(vm, av, &tag, &handle) && tag == FCJS_HOST_NODE) {
            fc_dom_append(doc, node, (fc_node_id)handle);
            *out = av;
            return 1;
        }
        *out = av;
        return 1;
    }
    if (strcmp(name, "insertBefore") == 0) {
        fc_js_value av = arg_at(args, argc, 0);
        fc_js_value rv = arg_at(args, argc, 1);
        int tag = 0, handle = 0, rtag = 0, rhandle = 0;
        if (fcjs_is_host_object(vm, av, &tag, &handle) && tag == FCJS_HOST_NODE) {
            fc_node_id ref = FC_NONE_ID;
            if (fcjs_is_host_object(vm, rv, &rtag, &rhandle) && rtag == FCJS_HOST_NODE)
                ref = (fc_node_id)rhandle;
            fc_dom_insert_before(doc, node, (fc_node_id)handle, ref);
            *out = av;
            return 1;
        }
        *out = av;
        return 1;
    }
    if (strcmp(name, "removeChild") == 0) {
        fc_js_value av = arg_at(args, argc, 0);
        int tag = 0, handle = 0;
        if (fcjs_is_host_object(vm, av, &tag, &handle) && tag == FCJS_HOST_NODE)
            fc_dom_remove(doc, (fc_node_id)handle);
        *out = av;
        return 1;
    }
    if (strcmp(name, "setAttribute") == 0) {
        uint32_t sid = fcjs_to_string_id(vm, arg_at(args, argc, 0));
        uint32_t vsid = fcjs_to_string_id(vm, arg_at(args, argc, 1));
        fc_dom_set_attr(doc, node, fcjs_str_data(vm, sid), fcjs_str_data(vm, vsid));
        *out = fcjs_undef();
        return 1;
    }
    if (strcmp(name, "getAttribute") == 0) {
        uint32_t sid = fcjs_to_string_id(vm, arg_at(args, argc, 0));
        const char *v = fc_dom_get_attr(doc, node, fcjs_str_data(vm, sid));
        *out = v != (const char *)0 ? fcjs_cstr(vm, v) : fcjs_null();
        return 1;
    }
    if (strcmp(name, "removeAttribute") == 0) {
        uint32_t sid = fcjs_to_string_id(vm, arg_at(args, argc, 0));
        fc_dom_remove_attr(doc, node, fcjs_str_data(vm, sid));
        *out = fcjs_undef();
        return 1;
    }
    if (strcmp(name, "remove") == 0) {
        fc_dom_remove(doc, node);
        *out = fcjs_undef();
        return 1;
    }
    if (strcmp(name, "querySelector") == 0) {
        uint32_t sid = fcjs_to_string_id(vm, arg_at(args, argc, 0));
        fc_node_id id = bind_query_first(doc, node, fcjs_str_data(vm, sid), fcjs_str_len(vm, sid));
        *out = bind_node_obj(bd, id);
        return 1;
    }
    if (strcmp(name, "querySelectorAll") == 0) {
        uint32_t sid = fcjs_to_string_id(vm, arg_at(args, argc, 0));
        bind_matches m;
        m.count = 0u;
        bind_query_collect(doc, node, fcjs_str_data(vm, sid), fcjs_str_len(vm, sid), &m);
        *out = bind_matches_to_array(bd, &m);
        return 1;
    }
    if (strcmp(name, "getElementsByTagName") == 0) {
        uint32_t sid = fcjs_to_string_id(vm, arg_at(args, argc, 0));
        bind_matches m;
        uint32_t i;
        const char *want = fcjs_str_data(vm, sid);
        m.count = 0u;
        if (node != FC_NONE_ID) {
            fc_node_id stack[256];
            uint32_t sp = 0u;
            stack[sp++] = node;
            while (sp > 0u) {
                fc_node_id cur = stack[--sp];
                const fc_node *cn = fc_dom_node(doc, cur);
                if (cn == (const fc_node *)0)
                    continue;
                if (cn->kind == FC_NODE_ELEMENT && fc_dom_tag(doc, cur) != (const char *)0 &&
                    strcmp(fc_dom_tag(doc, cur), want) == 0) {
                    if (m.count < 512u)
                        m.ids[m.count++] = cur;
                }
                {
                    fc_node_id ch = cn->first_child;
                    while (ch != FC_NONE_ID && sp < 256u) {
                        const fc_node *ccn = fc_dom_node(doc, ch);
                        if (ccn == (const fc_node *)0)
                            break;
                        stack[sp++] = ch;
                        ch = ccn->next_sibling;
                    }
                }
            }
        }
        {
            fc_js_value arr = fcjs_new_array(vm);
            for (i = 0; i < m.count; i++)
                fcjs_array_push(vm, arr, bind_node_obj(bd, m.ids[i]));
            *out = arr;
        }
        return 1;
    }
    if (strcmp(name, "getElementsByClassName") == 0) {
        uint32_t sid = fcjs_to_string_id(vm, arg_at(args, argc, 0));
        bind_matches m;
        uint32_t i;
        const char *want = fcjs_str_data(vm, sid);
        m.count = 0u;
        if (node != FC_NONE_ID) {
            fc_node_id stack[256];
            uint32_t sp = 0u;
            stack[sp++] = node;
            while (sp > 0u) {
                fc_node_id cur = stack[--sp];
                const fc_node *cn = fc_dom_node(doc, cur);
                if (cn == (const fc_node *)0)
                    continue;
                if (cn->kind == FC_NODE_ELEMENT && bind_has_class(doc, cur, want)) {
                    if (m.count < 512u)
                        m.ids[m.count++] = cur;
                }
                {
                    fc_node_id ch = cn->first_child;
                    while (ch != FC_NONE_ID && sp < 256u) {
                        const fc_node *ccn = fc_dom_node(doc, ch);
                        if (ccn == (const fc_node *)0)
                            break;
                        stack[sp++] = ch;
                        ch = ccn->next_sibling;
                    }
                }
            }
        }
        {
            fc_js_value arr = fcjs_new_array(vm);
            for (i = 0; i < m.count; i++)
                fcjs_array_push(vm, arr, bind_node_obj(bd, m.ids[i]));
            *out = arr;
        }
        return 1;
    }
    if (strcmp(name, "contains") == 0) {
        fc_js_value av = arg_at(args, argc, 0);
        int tag = 0, handle = 0;
        fc_node_id cur;
        int found = 0;
        if (!fcjs_is_host_object(vm, av, &tag, &handle) || tag != FCJS_HOST_NODE) {
            *out = fcjs_bool(0);
            return 1;
        }
        cur = (fc_node_id)handle;
        while (cur != FC_NONE_ID) {
            const fc_node *cn = fc_dom_node(doc, cur);
            if (cur == node) { found = 1; break; }
            if (cn == (const fc_node *)0)
                break;
            cur = cn->parent;
        }
        *out = fcjs_bool(found);
        return 1;
    }
    if (strcmp(name, "matches") == 0) {
        uint32_t sid = fcjs_to_string_id(vm, arg_at(args, argc, 0));
        *out = fcjs_bool(bind_match_any_selector(doc, node, fcjs_str_data(vm, sid), fcjs_str_len(vm, sid)));
        return 1;
    }
    if (strcmp(name, "insertAdjacentHTML") == 0) {
        uint32_t sid = fcjs_to_string_id(vm, arg_at(args, argc, 1));
        const fc_node *cn = fc_dom_node(doc, node);
        fc_node_id parent = cn != (const fc_node *)0 ? cn->parent : FC_NONE_ID;
        if (parent != FC_NONE_ID)
            bind_append_fragment(doc, parent, fcjs_str_data(vm, sid), fcjs_str_len(vm, sid));
        *out = fcjs_undef();
        return 1;
    }
    if (strcmp(name, "addEventListener") == 0 || strcmp(name, "removeEventListener") == 0 ||
        strcmp(name, "click") == 0 || strcmp(name, "focus") == 0 || strcmp(name, "blur") == 0) {
        *out = fcjs_undef();
        return 1;
    }
    if (strcmp(name, "getBoundingClientRect") == 0) {
        fc_js_value r = fcjs_new_object(vm);
        fcjs_def_prop(vm, fcjs_obj_id_of(r), "x", fcjs_num(0.0));
        fcjs_def_prop(vm, fcjs_obj_id_of(r), "y", fcjs_num(0.0));
        fcjs_def_prop(vm, fcjs_obj_id_of(r), "width", fcjs_num(0.0));
        fcjs_def_prop(vm, fcjs_obj_id_of(r), "height", fcjs_num(0.0));
        fcjs_def_prop(vm, fcjs_obj_id_of(r), "top", fcjs_num(0.0));
        fcjs_def_prop(vm, fcjs_obj_id_of(r), "left", fcjs_num(0.0));
        *out = r;
        return 1;
    }
    return 0;
}

static fc_js_value bind_doc_get(fcjs_bind *bd, const char *name, fc_js_value *out) {
    fc_document *doc = bd->pub->doc;
    fc_js_vm *vm = bd->pub->vm;
    if (strcmp(name, "body") == 0) {
        *out = bind_node_obj(bd, bind_first_by_tag(doc, doc->root, "body"));
        return 1;
    }
    if (strcmp(name, "head") == 0) {
        *out = bind_node_obj(bd, bind_first_by_tag(doc, doc->root, "head"));
        return 1;
    }
    if (strcmp(name, "documentElement") == 0) {
        *out = bind_node_obj(bd, doc->root);
        return 1;
    }
    if (strcmp(name, "title") == 0) {
        fc_node_id t = bind_first_by_tag(doc, doc->root, "title");
        *out = t != FC_NONE_ID ? bind_text_value(bd, t) : fcjs_cstr(vm, "");
        return 1;
    }
    if (strcmp(name, "cookie") == 0) {
        *out = fcjs_cstr(vm, "");
        return 1;
    }
    if (strcmp(name, "readyState") == 0) {
        *out = fcjs_cstr(vm, "complete");
        return 1;
    }
    if (strcmp(name, "URL") == 0 || strcmp(name, "documentURI") == 0) {
        *out = fcjs_cstr(vm, bd->pub->base_url != (const char *)0 ? bd->pub->base_url : "");
        return 1;
    }
    if (strcmp(name, "location") == 0) {
        *out = bd->location_obj;
        return 1;
    }
    if (strcmp(name, "getElementById") == 0 || strcmp(name, "querySelector") == 0 ||
        strcmp(name, "querySelectorAll") == 0 || strcmp(name, "getElementsByTagName") == 0 ||
        strcmp(name, "getElementsByClassName") == 0 || strcmp(name, "createElement") == 0 ||
        strcmp(name, "createTextNode") == 0 || strcmp(name, "write") == 0 ||
        strcmp(name, "writeln") == 0 || strcmp(name, "addEventListener") == 0 ||
        strcmp(name, "removeEventListener") == 0) {
        *out = fcjs_new_host_method(vm, FCJS_HOST_DOCUMENT, 0, name);
        return 1;
    }
    return 0;
}

static fc_js_value bind_win_get(fcjs_bind *bd, const char *name, fc_js_value *out) {
    fc_js_vm *vm = bd->pub->vm;
    if (strcmp(name, "document") == 0) {
        *out = bd->doc_obj;
        return 1;
    }
    if (strcmp(name, "location") == 0) {
        *out = bd->location_obj;
        return 1;
    }
    if (strcmp(name, "console") == 0) {
        *out = fcjs_global_get(vm, "console");
        return 1;
    }
    if (strcmp(name, "innerWidth") == 0 || strcmp(name, "outerWidth") == 0) {
        *out = fcjs_num(1200.0);
        return 1;
    }
    if (strcmp(name, "innerHeight") == 0 || strcmp(name, "outerHeight") == 0) {
        *out = fcjs_num(800.0);
        return 1;
    }
    if (strcmp(name, "navigator") == 0) {
        fc_js_value nav = fcjs_new_object(vm);
        fcjs_def_prop(vm, fcjs_obj_id_of(nav), "userAgent", fcjs_cstr(vm, "cplus-browser/0.1"));
        fcjs_def_prop(vm, fcjs_obj_id_of(nav), "language", fcjs_cstr(vm, "en-US"));
        *out = nav;
        return 1;
    }
    if (strcmp(name, "addEventListener") == 0 || strcmp(name, "removeEventListener") == 0 ||
        strcmp(name, "setTimeout") == 0 || strcmp(name, "clearTimeout") == 0 ||
        strcmp(name, "setInterval") == 0 || strcmp(name, "clearInterval") == 0 ||
        strcmp(name, "requestAnimationFrame") == 0 || strcmp(name, "alert") == 0 ||
        strcmp(name, "scrollTo") == 0 || strcmp(name, "open") == 0) {
        *out = fcjs_new_host_method(vm, FCJS_HOST_WINDOW, 0, name);
        return 1;
    }
    return 0;
}

static int bind_win_call(fcjs_bind *bd, const char *name, fc_js_value *args, uint32_t argc,
                         fc_js_value *out) {
    fc_js_vm *vm = bd->pub->vm;
    if (strcmp(name, "setTimeout") == 0 || strcmp(name, "requestAnimationFrame") == 0) {
        fc_js_value fn = arg_at(args, argc, 0);
        if (fcjs_is_function(vm, fn)) {
            fc_js_value fargs[8];
            uint32_t n = 0u, i;
            if (strcmp(name, "setTimeout") == 0) {
                for (i = 2u; i < argc && n < 8u; i++)
                    fargs[n++] = args[i];
            }
            fcjs_call(vm, fn, fcjs_undef(), fargs, n);
        }
        *out = fcjs_num(0.0);
        return 1;
    }
    if (strcmp(name, "alert") == 0) {
        *out = fcjs_undef();
        return 1;
    }
    if (strcmp(name, "addEventListener") == 0 || strcmp(name, "removeEventListener") == 0 ||
        strcmp(name, "clearTimeout") == 0 || strcmp(name, "clearInterval") == 0 ||
        strcmp(name, "setInterval") == 0 || strcmp(name, "scrollTo") == 0 || strcmp(name, "open") == 0) {
        *out = fcjs_undef();
        return 1;
    }
    return 0;
}

/* ---- host hooks --------------------------------------------------------- */

static int bind_hook_get(void *ctx, fc_js_vm *vm, int tag, int handle, const char *name,
                         fc_js_value *out) {
    fcjs_bind *bd = (fcjs_bind *)ctx;
    (void)vm;
    if (bd == (fcjs_bind *)0)
        return 0;
    if (tag == FCJS_HOST_DOCUMENT)
        return bind_doc_get(bd, name, out);
    if (tag == FCJS_HOST_NODE)
        return bind_node_get(bd, (fc_node_id)handle, name, out);
    if (tag == FCJS_HOST_WINDOW)
        return bind_win_get(bd, name, out);
    if (tag == FCJS_HOST_LOCATION) {
        if (strcmp(name, "href") == 0) {
            *out = fcjs_cstr(bd->pub->vm, bd->pub->base_url != (const char *)0 ? bd->pub->base_url : "");
            return 1;
        }
        if (strcmp(name, "protocol") == 0 || strcmp(name, "host") == 0 ||
            strcmp(name, "pathname") == 0 || strcmp(name, "search") == 0 ||
            strcmp(name, "hash") == 0 || strcmp(name, "origin") == 0) {
            *out = fcjs_cstr(bd->pub->vm, "");
            return 1;
        }
        return 0;
    }
    if (tag == FCJS_HOST_STYLE) {
        char val[256];
        const char *nm = name;
        if (strcmp(name, "cssText") == 0) {
            const char *st = fc_dom_get_attr(bd->pub->doc, (fc_node_id)handle, "style");
            *out = fcjs_cstr(bd->pub->vm, st != (const char *)0 ? st : "");
            return 1;
        }
        if (bind_style_get(bd->pub->doc, (fc_node_id)handle, nm, val, sizeof(val))) {
            *out = fcjs_cstr(bd->pub->vm, val);
            return 1;
        }
        *out = fcjs_cstr(bd->pub->vm, "");
        return 1;
    }
    return 0;
}

static int bind_hook_set(void *ctx, fc_js_vm *vm, int tag, int handle, const char *name,
                         fc_js_value value) {
    fcjs_bind *bd = (fcjs_bind *)ctx;
    (void)vm;
    if (bd == (fcjs_bind *)0)
        return 0;
    if (tag == FCJS_HOST_NODE)
        return bind_node_set(bd, (fc_node_id)handle, name, value);
    if (tag == FCJS_HOST_DOCUMENT) {
        if (strcmp(name, "title") == 0) {
            fc_node_id t = bind_first_by_tag(bd->pub->doc, bd->pub->doc->root, "title");
            if (t == FC_NONE_ID && bd->pub->doc->root != FC_NONE_ID) {
                fc_node_id head = bind_first_by_tag(bd->pub->doc, bd->pub->doc->root, "head");
                if (head != FC_NONE_ID) {
                    t = fc_dom_create_element(bd->pub->doc, "title");
                    if (t != FC_NONE_ID)
                        fc_dom_append(bd->pub->doc, head, t);
                }
            }
            if (t != FC_NONE_ID) {
                uint32_t sid = fcjs_to_string_id(bd->pub->vm, value);
                bind_set_text(bd->pub->doc, t, fcjs_str_data(bd->pub->vm, sid), fcjs_str_len(bd->pub->vm, sid));
            }
            return 1;
        }
        return 0;
    }
    if (tag == FCJS_HOST_STYLE) {
        uint32_t sid = fcjs_to_string_id(bd->pub->vm, value);
        if (strcmp(name, "cssText") == 0) {
            fc_dom_set_attr(bd->pub->doc, (fc_node_id)handle, "style", fcjs_str_data(bd->pub->vm, sid));
            return 1;
        }
        bind_style_set(bd, (fc_node_id)handle, name, fcjs_str_data(bd->pub->vm, sid));
        return 1;
    }
    if (tag == FCJS_HOST_LOCATION) {
        return 1;
    }
    return 0;
}

static int bind_hook_call(void *ctx, fc_js_vm *vm, int tag, int handle, const char *name,
                          fc_js_value *args, uint32_t argc, fc_js_value *out) {
    fcjs_bind *bd = (fcjs_bind *)ctx;
    (void)vm;
    if (bd == (fcjs_bind *)0)
        return 0;
    if (tag == FCJS_HOST_DOCUMENT)
        return bind_doc_call(bd, name, args, argc, out);
    if (tag == FCJS_HOST_NODE)
        return bind_node_call(bd, (fc_node_id)handle, name, args, argc, out);
    if (tag == FCJS_HOST_WINDOW)
        return bind_win_call(bd, name, args, argc, out);
    return 0;
}

/* ---- script extraction + execution ------------------------------------- */

typedef struct bind_script_run {
    fcjs_bind *bd;
    int ran;
} bind_script_run;

static int bind_attr_is_js(const char *type) {
    if (type == (const char *)0 || *type == '\0')
        return 1;
    if (strstr(type, "javascript") != (const char *)0)
        return 1;
    if (strstr(type, "ecmascript") != (const char *)0)
        return 1;
    return 0;
}

static void bind_join_url(const char *base, const char *rel, char *out, uint32_t cap) {
    if (rel[0] == 'h' && (strncmp(rel, "http://", 7) == 0 || strncmp(rel, "https://", 8) == 0)) {
        snprintf(out, cap, "%s", rel);
        return;
    }
    if (base != (const char *)0 && (strncmp(base, "http://", 7) == 0 || strncmp(base, "https://", 8) == 0)) {
        const char *scheme_end = strstr(base, "://");
        const char *host_end;
        if (scheme_end == (const char *)0) {
            snprintf(out, cap, "%s", rel);
            return;
        }
        host_end = strchr(scheme_end + 3, '/');
        if (rel[0] == '/') {
            if (rel[1] == '/') {
                snprintf(out, cap, "https:%s", rel);
                return;
            }
            {
                size_t hlen = host_end != (const char *)0 ? (size_t)(host_end - base) : strlen(base);
                if (hlen >= cap) hlen = cap - 1u;
                memcpy(out, base, hlen);
                out[hlen] = '\0';
                snprintf(out + hlen, cap - (uint32_t)hlen, "%s", rel);
            }
            return;
        }
        if (host_end == (const char *)0) {
            snprintf(out, cap, "%s/%s", base, rel);
            return;
        }
        {
            const char *sl = host_end;
            const char *scan = host_end + 1;
            while (*scan != '\0') {
                if (*scan == '/') sl = scan;
                scan++;
            }
            if (sl == host_end) {
                snprintf(out, cap, "%s/%s", base, rel);
            } else {
                size_t plen = (size_t)(sl - base) + 1u;
                if (plen >= cap) plen = cap - 1u;
                memcpy(out, base, plen);
                out[plen] = '\0';
                snprintf(out + plen, cap - (uint32_t)plen, "%s", rel);
            }
        }
        return;
    }
    /* file base */
    if (base == (const char *)0 || base[0] == '\0') {
        snprintf(out, cap, "%s", rel);
        return;
    }
    if (rel[0] == '/') {
        snprintf(out, cap, "%s", rel);
        return;
    }
    {
        const char *sl = strrchr(base, '/');
        if (sl == (const char *)0) {
            snprintf(out, cap, "%s", rel);
        } else {
            size_t plen = (size_t)(sl - base) + 1u;
            if (plen >= cap) plen = cap - 1u;
            memcpy(out, base, plen);
            out[plen] = '\0';
            snprintf(out + plen, cap - (uint32_t)plen, "%s", rel);
        }
    }
}

static void bind_eval_source(fcjs_bind *bd, const char *src, uint32_t len, const char *filename) {
    fc_js_value out = fcjs_undef();
    fc_js_eval(bd->pub->vm, src, len, filename, &out);
    fc_js_drain(bd->pub->vm, 0);
}

static void bind_run_script_node(fcjs_bind *bd, fc_node_id node) {
    fc_document *doc = bd->pub->doc;
    const fc_node *n = fc_dom_node(doc, node);
    const char *type;
    const char *src;
    if (n == (const fc_node *)0 || n->kind != FC_NODE_ELEMENT)
        return;
    type = fc_dom_get_attr(doc, node, "type");
    if (!bind_attr_is_js(type))
        return;
    src = fc_dom_get_attr(doc, node, "src");
    if (src != (const char *)0 && *src != '\0') {
        char resolved[1024];
        bind_join_url(bd->pub->base_url, src, resolved, sizeof(resolved));
        if (strncmp(resolved, "http://", 7) == 0 || strncmp(resolved, "https://", 8) == 0) {
            fc_net_opts nopts;
            fc_http_response resp;
            fc_net_opts_default(&nopts);
            memset(&resp, 0, sizeof(resp));
            if (fc_net_fetch(resolved, &nopts, (fc_cookie_jar *)0, &resp) == 0 &&
                resp.body != (unsigned char *)0 && resp.body_len > 0u) {
                bind_eval_source(bd, (const char *)resp.body, resp.body_len, resolved);
            } else {
                fprintf(stderr, "warning: failed to load script %s\n", resolved);
            }
            fc_net_response_drop(&resp);
        } else {
            unsigned char * CPLUS_NULLABLE bytes = (unsigned char *)0;
            uint32_t len = 0u;
            if (fc_net_read_file(resolved, &bytes, &len) == 0 && bytes != (unsigned char *)0) {
                bind_eval_source(bd, (const char *)bytes, len, resolved);
                fcjs_zone_drop(bytes);
            } else {
                fprintf(stderr, "warning: failed to load script %s\n", resolved);
            }
        }
        return;
    }
    {
        bbuf b;
        bb_init(&b);
        bind_text_walk(doc, node, &b);
        if (b.len > 0u) {
            fc_node_id prev_parent = bd->write_parent;
            bd->write_parent = n->parent;
            bind_eval_source(bd, bb_cstr(&b), b.len, "inline-script");
            bd->write_parent = prev_parent;
        }
        fcjs_zone_drop(b.data);
    }
}

static void bind_walk_scripts(fcjs_bind *bd, fc_node_id node) {
    const fc_node *n = fc_dom_node(bd->pub->doc, node);
    fc_node_id child;
    if (n == (const fc_node *)0)
        return;
    if (n->kind == FC_NODE_ELEMENT) {
        const char *tag = fc_dom_tag(bd->pub->doc, node);
        if (tag != (const char *)0 && strcmp(tag, "script") == 0) {
            bind_run_script_node(bd, node);
            return;
        }
    }
    child = n->first_child;
    while (child != FC_NONE_ID) {
        const fc_node *cn;
        bind_walk_scripts(bd, child);
        cn = fc_dom_node(bd->pub->doc, child);
        if (cn == (const fc_node *)0)
            break;
        child = cn->next_sibling;
    }
}

/* ---- public contract ---------------------------------------------------- */

static void bind_install_globals(fcjs_bind *bd) {
    fc_js_vm *vm = bd->pub->vm;
    bd->doc_obj = fcjs_new_host(vm, FCJS_HOST_DOCUMENT, 0);
    bd->window_obj = fcjs_new_host(vm, FCJS_HOST_WINDOW, 0);
    bd->location_obj = fcjs_new_host(vm, FCJS_HOST_LOCATION, 0);
    fcjs_global_set(vm, "document", bd->doc_obj);
    fcjs_global_set(vm, "window", bd->window_obj);
    fcjs_global_set(vm, "self", bd->window_obj);
    fcjs_global_set(vm, "globalThis", bd->window_obj);
}

int fc_bindings_attach(fc_binding_ctx *ctx) {
    fcjs_bind *bd;
    fc_js_host_hooks hooks;
    if (ctx == (fc_binding_ctx *)0 || ctx->vm == (fc_js_vm *)0 || ctx->doc == (fc_document *)0)
        return -1;
    bd = (fcjs_bind *)fcjs_zone_get0((uint32_t)sizeof(fcjs_bind));
    if (bd == (fcjs_bind *)0)
        return -1;
    bd->pub = ctx;
    bd->write_parent = FC_NONE_ID;
    g_bind = bd;
    bind_install_globals(bd);
    memset(&hooks, 0, sizeof(hooks));
    hooks.ctx = bd;
    hooks.prop_get = bind_hook_get;
    hooks.prop_set = bind_hook_set;
    hooks.call_method = bind_hook_call;
    fcjs_set_host_hooks(ctx->vm, &hooks);
    return 0;
}

void fc_bindings_detach(fc_binding_ctx *ctx) {
    if (ctx != (fc_binding_ctx *)0 && ctx->vm != (fc_js_vm *)0)
        fcjs_set_host_hooks(ctx->vm, (const fc_js_host_hooks *)0);
    if (g_bind != (fcjs_bind *)0) {
        if (ctx == (fc_binding_ctx *)0 || g_bind->pub == ctx) {
            fcjs_zone_drop(g_bind);
            g_bind = (fcjs_bind *)0;
        }
    }
}

int fc_bindings_run_document_scripts(fc_binding_ctx *ctx) {
    if (g_bind == (fcjs_bind *)0 || ctx == (fc_binding_ctx *)0 || ctx->doc == (fc_document *)0)
        return -1;
    if (g_bind->pub != ctx)
        return -1;
    if (ctx->doc->root != FC_NONE_ID)
        bind_walk_scripts(g_bind, ctx->doc->root);
    return 0;
}

int fc_bindings_run_file(fc_binding_ctx *ctx, const char *path) {
    unsigned char * CPLUS_NULLABLE bytes = (unsigned char *)0;
    uint32_t len = 0u;
    fc_js_value out = fcjs_undef();
    if (ctx == (fc_binding_ctx *)0 || ctx->vm == (fc_js_vm *)0 || path == (const char *)0)
        return -1;
    if (fc_net_read_file(path, &bytes, &len) != 0 || bytes == (unsigned char *)0)
        return -1;
    {
        int rc = fc_js_eval(ctx->vm, (const char *)bytes, len, path, &out);
        fcjs_zone_drop(bytes);
        return rc;
    }
}
