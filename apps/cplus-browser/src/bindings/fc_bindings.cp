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
int fc_net_fetch_method(const char *url, const fc_net_opts *opts, fc_cookie_jar *jar,
                        const char *method, const unsigned char *body, uint32_t body_len,
                        fc_http_response *resp);

typedef struct bind_listener {
    int kind;
    int handle;
    char type[48];
    fc_js_value fn;
    int is_prop;
    struct bind_listener *next;
} bind_listener;

typedef struct bind_xhr {
    int id;
    char method[16];
    char url[1200];
    char *headers;
    char *response_text;
    int status;
    int ready_state;
    fc_js_value obj;
} bind_xhr;

typedef struct fcjs_bind {
    fc_binding_ctx *pub;
    fc_js_value doc_obj;
    fc_js_value window_obj;
    fc_js_value location_obj;
    fc_js_value history_obj;
    fc_js_value history_state;
    fc_node_id write_parent;
    int script_depth;
    bind_listener *listeners;
    bind_xhr *xhrs;
    int xhr_count;
    int xhr_cap;
    int next_xhr;
    char page_url[1200];
    char pending_nav[1200];
    int has_pending_nav;
    int dom_dirty;
    int loaded_fired;
} fcjs_bind;

#ifndef FCJS_HOST_XHR
#define FCJS_HOST_XHR 7
#endif
#ifndef FCJS_HOST_RESPONSE
#define FCJS_HOST_RESPONSE 8
#endif

static void bind_join_url(const char *base, const char *rel, char *out, uint32_t cap);
static fc_js_value bind_make_event(fcjs_bind *bd, const char *type, int bubbles, int cancelable);
static int bind_dispatch_event(fcjs_bind *bd, int kind, int handle, fc_js_value event_obj, int bubbles);
static int bind_event_call(fcjs_bind *bd, int kind, int handle, const char *name,
                           fc_js_value *args, uint32_t argc, fc_js_value *out);

static CPLUS_NULLABLE fcjs_bind *g_bind = (fcjs_bind *)0;

/* ---- small string builder ---------------------------------------------- */

class BindBuf {
    char *data;
    uint32_t len;
    uint32_t cap;
    int bad;

    BindBuf(void) {
        this->data = (char *)0;
        this->len = 0u;
        this->cap = 0u;
        this->bad = 0;
    }

    void drop(void) {
        this->data = (char *)0;
        this->len = 0u;
        this->cap = 0u;
        this->bad = 0;
    }

    void init(void) {
        this->data = (char *)fcjs_zone_get(64u);
        this->len = 0u;
        this->cap = 64u;
        this->bad = 0;
        if (this->data == (char *)0) {
            this->bad = 1;
            this->cap = 0u;
            return;
        }
        this->data[0] = '\0';
    }

    void put(const char *s, uint32_t n) {
        if (this->bad || this->data == (char *)0)
            return;
        if (this->len + n + 1u > this->cap) {
            uint32_t ncap = this->cap * 2u;
            char *nd;
            while (ncap < this->len + n + 1u) ncap *= 2u;
            nd = (char *)fcjs_zone_grow(this->data, ncap);
            if (nd == (char *)0) {
                this->bad = 1;
                return;
            }
            this->data = nd;
            this->cap = ncap;
        }
        if (n > 0u)
            memcpy(this->data + this->len, s, n);
        this->len += n;
        this->data[this->len] = '\0';
    }

    void puts(const char *s) { this->put(s, (uint32_t)strlen(s)); }

    const char *cstr(void) {
        return (this->data != (char *)0) ? this->data : "";
    }
};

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

static void bind_text_walk(const fc_document *doc, fc_node_id node, BindBuf *out) {
    const fc_node *n = fc_dom_node(doc, node);
    fc_node_id child;
    if (n == (const fc_node *)0)
        return;
    if (n->kind == FC_NODE_TEXT) {
        uint32_t len = 0u;
        const char *t = fc_dom_text(doc, node, &len);
        if (t != (const char *)0 && len > 0u)
            out->put( t, len);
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
    BindBuf b;
    b.init();
    bind_text_walk(bd->pub->doc, node, &b);
    {
        fc_js_value v = fcjs_str(bd->pub->vm, b.cstr(), b.len);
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
    FCArena *fc_ref_0 = &src->attrs;
    FCIntern *fc_ref_1 = src->intern;
    FCArena *fc_ref_2 = &src->text;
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
        const fc_attr *at = (const fc_attr *)fc_ref_0->ptr(
                               sn->attrs_off + i * (uint32_t)sizeof(fc_attr));
        const char *nm;
        const char *val;
        if (at == (const fc_attr *)0)
            break;
        nm = fc_ref_1->str( at->name_id);
        val = (const char *)fc_ref_2->ptr( at->value_off);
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
    FCArena arena;
    uint32_t n;
    fc_js_value out;
    if (arena.init( 256u) != 0)
        return fcjs_cstr(bd->pub->vm, "");
    n = fc_html_serialize(bd->pub->doc, node, &arena);
    if (n == 0u) {
        arena.drop();
        return fcjs_cstr(bd->pub->vm, "");
    }
    {
        const char *p = (const char *)arena.ptr( 0u);
        out = fcjs_str(bd->pub->vm, p != (const char *)0 ? p : "", n);
    }
    arena.drop();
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

/* ---- event listeners --------------------------------------------------- */

#define BIND_TARGET_DOCUMENT 1
#define BIND_TARGET_WINDOW 2
#define BIND_TARGET_NODE 3
#define BIND_TARGET_XHR 4

static fc_js_value bind_target_obj(fcjs_bind *bd, int kind, int handle) {
    fc_js_vm *vm = bd->pub->vm;
    if (kind == BIND_TARGET_DOCUMENT)
        return bd->doc_obj;
    if (kind == BIND_TARGET_WINDOW)
        return bd->window_obj;
    if (kind == BIND_TARGET_NODE)
        return bind_node_obj(bd, (fc_node_id)handle);
    if (kind == BIND_TARGET_XHR && handle >= 0 && handle < bd->xhr_count)
        return bd->xhrs[handle].obj;
    return fcjs_undef();
}

static bind_listener * CPLUS_NULLABLE bind_find_listener(fcjs_bind *bd, int kind, int handle,
                                         const char *type, int is_prop) {
    bind_listener *l = bd->listeners;
    while (l != (bind_listener *)0) {
        if (l->kind == kind && l->handle == handle && l->is_prop == is_prop &&
            strcmp(l->type, type) == 0)
            return l;
        l = l->next;
    }
    return (bind_listener *)0;
}

static void bind_remove_listener_ptr(fcjs_bind *bd, bind_listener *target) {
    bind_listener *l = bd->listeners;
    bind_listener * CPLUS_NULLABLE prev = (bind_listener *)0;
    while (l != (bind_listener *)0) {
        if (l == target) {
            if (prev != (bind_listener *)0)
                prev->next = l->next;
            else
                bd->listeners = l->next;
            fcjs_zone_drop(l);
            return;
        }
        prev = l;
        l = l->next;
    }
}

static void bind_add_listener(fcjs_bind *bd, int kind, int handle, const char *type,
                              fc_js_value fn, int is_prop) {
    fc_js_vm *vm = bd->pub->vm;
    bind_listener *l = bind_find_listener(bd, kind, handle, type, is_prop);
    if (l != (bind_listener *)0) {
        if (strict_eq(vm, l->fn, fn))
            return;
        l->fn = fn;
        return;
    }
    l = (bind_listener *)fcjs_zone_get0((uint32_t)sizeof(bind_listener));
    if (l == (bind_listener *)0)
        return;
    l->kind = kind;
    l->handle = handle;
    snprintf(l->type, sizeof(l->type), "%s", type);
    l->fn = fn;
    l->is_prop = is_prop;
    l->next = bd->listeners;
    bd->listeners = l;
}

static void bind_remove_listener(fcjs_bind *bd, int kind, int handle, const char *type,
                                 fc_js_value fn, int is_prop) {
    fc_js_vm *vm = bd->pub->vm;
    bind_listener *l = bd->listeners;
    while (l != (bind_listener *)0) {
        bind_listener *next = l->next;
        if (l->kind == kind && l->handle == handle && l->is_prop == is_prop &&
            strcmp(l->type, type) == 0 && strict_eq(vm, l->fn, fn)) {
            bind_remove_listener_ptr(bd, l);
            return;
        }
        l = next;
    }
}

static int bind_get_onprop(fcjs_bind *bd, int kind, int handle, const char *name,
                           fc_js_value *out) {
    fc_js_vm *vm = bd->pub->vm;
    bind_listener *l;
    if (!(name[0] == 'o' && name[1] == 'n' && name[2] != '\0'))
        return 0;
    l = bind_find_listener(bd, kind, handle, name + 2, 1);
    if (l != (bind_listener *)0 && fcjs_is_function(vm, l->fn))
        *out = l->fn;
    else
        *out = fcjs_null();
    return 1;
}

static int bind_set_onprop(fcjs_bind *bd, int kind, int handle, const char *name,
                           fc_js_value value) {
    fc_js_vm *vm = bd->pub->vm;
    bind_listener *l;
    if (!(name[0] == 'o' && name[1] == 'n' && name[2] != '\0'))
        return 0;
    l = bind_find_listener(bd, kind, handle, name + 2, 1);
    if (!fcjs_is_function(vm, value)) {
        if (l != (bind_listener *)0)
            bind_remove_listener_ptr(bd, l);
        return 1;
    }
    if (l != (bind_listener *)0)
        l->fn = value;
    else
        bind_add_listener(bd, kind, handle, name + 2, value, 1);
    return 1;
}

static fc_js_value bind_make_event(fcjs_bind *bd, const char *type, int bubbles, int cancelable) {
    fc_js_vm *vm = bd->pub->vm;
    fc_js_value evctor = fcjs_global_get(vm, "Event");
    fc_js_value opts = fcjs_new_object(vm);
    fc_js_value args[2];
    fcjs_def_prop(vm, fcjs_obj_id_of(opts), "bubbles", fcjs_bool(bubbles));
    fcjs_def_prop(vm, fcjs_obj_id_of(opts), "cancelable", fcjs_bool(cancelable));
    args[0] = fcjs_cstr(vm, type);
    args[1] = opts;
    if (fcjs_is_function(vm, evctor))
        return fcjs_call(vm, evctor, fcjs_undef(), args, 2u);
    return fcjs_new_object(vm);
}

static void bind_eval_attr_handler(fcjs_bind *bd, fc_node_id node, const char *attr,
                                   fc_js_value target_obj, fc_js_value event_obj) {
    fc_document *doc = bd->pub->doc;
    fc_js_vm *vm = bd->pub->vm;
    const char *code = fc_dom_get_attr(doc, node, attr);
    char *src;
    size_t clen;
    fc_js_value fn;
    fc_js_value out = fcjs_undef();
    if (code == (const char *)0 || *code == '\0')
        return;
    clen = strlen(code);
    src = (char *)malloc(clen + 32u);
    if (src == (char *)0)
        return;
    sprintf(src, "(function(event){%s\n})", code);
    if (fc_js_eval(vm, src, (uint32_t)strlen(src), "inline-handler", &out) == 0 &&
        fcjs_is_function(vm, out)) {
        fc_js_value fargs[1];
        fargs[0] = event_obj;
        fcjs_call(vm, out, target_obj, fargs, 1u);
        if (vm->has_exc)
            fcjs_report_exception(vm, "event handler");
    }
    free(src);
}

static int bind_dispatch_event(fcjs_bind *bd, int kind, int handle, fc_js_value event_obj,
                               int bubbles) {
    fc_js_vm *vm = bd->pub->vm;
    uint32_t tsid;
    char type[64];
    int path_kind[64];
    int path_handle[64];
    int path_count = 0;
    int idx;
    uint32_t tgt = 0u;
    if (event_obj == (fc_js_value)0 || !fcjs_is_object_val(event_obj))
        return 0;
    tsid = fcjs_to_string_id(vm, fcjs_get_prop_cstr(vm, event_obj, "type"));
    snprintf(type, sizeof(type), "%s", fcjs_str_data(vm, tsid));
    if (type[0] == '\0')
        return 0;
    {
        fc_js_value tg = fcjs_get_prop_cstr(vm, event_obj, "target");
        if (fcjs_is_undef(tg))
            fcjs_set_prop_cstr(vm, event_obj, "target", bind_target_obj(bd, kind, handle));
    }
    if (kind == BIND_TARGET_NODE) {
        fc_node_id cur = (fc_node_id)handle;
        while (cur != FC_NONE_ID && path_count < 60) {
            const fc_node *n = fc_dom_node(bd->pub->doc, cur);
            path_kind[path_count] = BIND_TARGET_NODE;
            path_handle[path_count] = (int)cur;
            path_count++;
            if (n == (const fc_node *)0)
                break;
            cur = n->parent;
            if (cur == FC_NONE_ID) {
                path_kind[path_count] = BIND_TARGET_DOCUMENT;
                path_handle[path_count] = 0;
                path_count++;
                break;
            }
        }
        if (bubbles && path_count < 62) {
            path_kind[path_count] = BIND_TARGET_WINDOW;
            path_handle[path_count] = 0;
            path_count++;
        }
    } else if (kind == BIND_TARGET_DOCUMENT) {
        path_kind[path_count] = BIND_TARGET_DOCUMENT;
        path_handle[path_count] = 0;
        path_count++;
        if (bubbles) {
            path_kind[path_count] = BIND_TARGET_WINDOW;
            path_handle[path_count] = 0;
            path_count++;
        }
    } else if (kind == BIND_TARGET_WINDOW) {
        path_kind[path_count] = BIND_TARGET_WINDOW;
        path_handle[path_count] = 0;
        path_count++;
    } else {
        path_kind[path_count] = kind;
        path_handle[path_count] = handle;
        path_count++;
    }
    for (idx = 0; idx < path_count; idx++) {
        fc_js_value cur_obj = bind_target_obj(bd, path_kind[idx], path_handle[idx]);
        fc_js_value stopped;
        bind_listener *l;
        if (path_kind[idx] == BIND_TARGET_NODE) {
            char attr[64];
            snprintf(attr, sizeof(attr), "on%s", type);
            bind_eval_attr_handler(bd, (fc_node_id)path_handle[idx], attr, cur_obj, event_obj);
        }
        l = bd->listeners;
        while (l != (bind_listener *)0) {
            bind_listener *next = l->next;
            if (l->kind == path_kind[idx] && l->handle == path_handle[idx] &&
                strcmp(l->type, type) == 0) {
                if (fcjs_is_function(vm, l->fn)) {
                    fc_js_value fargs[1];
                    fcjs_set_prop_cstr(vm, event_obj, "currentTarget", cur_obj);
                    fargs[0] = event_obj;
                    fcjs_call(vm, l->fn, cur_obj, fargs, 1u);
                    if (vm->has_exc)
                        fcjs_report_exception(vm, "event listener");
                }
            }
            l = next;
        }
        stopped = fcjs_get_prop_cstr(vm, event_obj, "__stopped");
        if (fcjs_is_undef(stopped) || fcjs_truthy(vm, stopped))
            break;
        if (!bubbles)
            break;
    }
    {
        fc_js_value dp = fcjs_get_prop_cstr(vm, event_obj, "defaultPrevented");
        if (fcjs_is_undef(dp))
            dp = fcjs_get_prop_cstr(vm, event_obj, "returnValue");
        tgt = fcjs_truthy(vm, dp) ? 1u : 0u;
    }
    return (int)tgt;
}

static void bind_fire_named(fcjs_bind *bd, int kind, int handle, const char *type,
                            int bubbles, int cancelable) {
    fc_js_value ev = bind_make_event(bd, type, bubbles, cancelable);
    bind_dispatch_event(bd, kind, handle, ev, bubbles);
}

static int bind_event_call(fcjs_bind *bd, int kind, int handle, const char *name,
                           fc_js_value *args, uint32_t argc, fc_js_value *out) {
    fc_js_vm *vm = bd->pub->vm;
    if (strcmp(name, "addEventListener") == 0) {
        uint32_t sid = fcjs_to_string_id(vm, arg_at(args, argc, 0));
        fc_js_value fn = arg_at(args, argc, 1);
        if (fcjs_is_function(vm, fn))
            bind_add_listener(bd, kind, handle, fcjs_str_data(vm, sid), fn, 0);
        *out = fcjs_undef();
        return 1;
    }
    if (strcmp(name, "removeEventListener") == 0) {
        uint32_t sid = fcjs_to_string_id(vm, arg_at(args, argc, 0));
        bind_remove_listener(bd, kind, handle, fcjs_str_data(vm, sid), arg_at(args, argc, 1), 0);
        *out = fcjs_undef();
        return 1;
    }
    if (strcmp(name, "dispatchEvent") == 0) {
        fc_js_value ev = arg_at(args, argc, 0);
        int prevented = bind_dispatch_event(bd, kind, handle, ev, 1);
        *out = fcjs_bool(prevented == 0);
        return 1;
    }
    return 0;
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
    BindBuf nb;
    uint32_t klen;
    bind_kebab_name(prop, kebab, sizeof(kebab));
    klen = (uint32_t)strlen(kebab);
    nb.init();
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
                    if (nb.len > 0u) nb.puts( "; ");
                    nb.put( p, (uint32_t)(seg_end - p));
                }
            } else if (seg_end > p) {
                if (nb.len > 0u) nb.puts( "; ");
                nb.put( p, (uint32_t)(seg_end - p));
            }
            if (semi == (const char *)0)
                break;
            p = semi + 1;
        }
    }
    if (value != (const char *)0 && *value != '\0') {
        if (nb.len > 0u) nb.puts( "; ");
        nb.puts( kebab);
        nb.puts( ": ");
        nb.puts( value);
    }
    fc_dom_set_attr(doc, node, "style", nb.cstr());
    fcjs_zone_drop(nb.data);
}

/* ---- DOM property access ------------------------------------------------ */

static int bind_node_get(fcjs_bind *bd, fc_node_id node, const char *name, fc_js_value *out) {
    fc_document *doc = bd->pub->doc;
    fc_js_vm *vm = bd->pub->vm;
    const fc_node *n = fc_dom_node(doc, node);
    if (n == (const fc_node *)0)
        return 0;
    if (bind_get_onprop(bd, BIND_TARGET_NODE, (int)node, name, out))
        return 1;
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
        strcmp(name, "insertAdjacentHTML") == 0 || strcmp(name, "getBoundingClientRect") == 0 ||
        strcmp(name, "dispatchEvent") == 0) {
        *out = fcjs_new_host_method(vm, FCJS_HOST_NODE, (int)node, name);
        return 1;
    }
    return 0;
}

static int bind_node_set(fcjs_bind *bd, fc_node_id node, const char *name, fc_js_value value) {
    fc_document *doc = bd->pub->doc;
    fc_js_vm *vm = bd->pub->vm;
    if (bind_set_onprop(bd, BIND_TARGET_NODE, (int)node, name, value))
        return 1;
    bd->dom_dirty = 1;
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
    if (bind_event_call(bd, BIND_TARGET_DOCUMENT, 0, name, args, argc, out))
        return 1;
    return 0;
}

static fc_js_value bind_node_call(fcjs_bind *bd, fc_node_id node, const char *name,
                                  fc_js_value *args, uint32_t argc, fc_js_value *out) {
    fc_document *doc = bd->pub->doc;
    fc_js_vm *vm = bd->pub->vm;
    if (bind_event_call(bd, BIND_TARGET_NODE, (int)node, name, args, argc, out))
        return 1;
    if (strcmp(name, "click") == 0) {
        bind_fire_named(bd, BIND_TARGET_NODE, (int)node, "click", 1, 1);
        bd->dom_dirty = 1;
        *out = fcjs_undef();
        return 1;
    }
    if (strcmp(name, "appendChild") == 0) {
        bd->dom_dirty = 1;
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
        bd->dom_dirty = 1;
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
        bd->dom_dirty = 1;
        int tag = 0, handle = 0;
        if (fcjs_is_host_object(vm, av, &tag, &handle) && tag == FCJS_HOST_NODE)
            fc_dom_remove(doc, (fc_node_id)handle);
        *out = av;
        return 1;
    }
    if (strcmp(name, "setAttribute") == 0) {
        uint32_t sid = fcjs_to_string_id(vm, arg_at(args, argc, 0));
        bd->dom_dirty = 1;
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
        bd->dom_dirty = 1;
        fc_dom_remove_attr(doc, node, fcjs_str_data(vm, sid));
        *out = fcjs_undef();
        return 1;
    }
    if (strcmp(name, "remove") == 0) {
        bd->dom_dirty = 1;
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
        bd->dom_dirty = 1;
        const fc_node *cn = fc_dom_node(doc, node);
        fc_node_id parent = cn != (const fc_node *)0 ? cn->parent : FC_NONE_ID;
        if (parent != FC_NONE_ID)
            bind_append_fragment(doc, parent, fcjs_str_data(vm, sid), fcjs_str_len(vm, sid));
        *out = fcjs_undef();
        return 1;
    }
    if (strcmp(name, "focus") == 0 || strcmp(name, "blur") == 0) {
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
    if (bind_get_onprop(bd, BIND_TARGET_DOCUMENT, 0, name, out))
        return 1;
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
        strcmp(name, "removeEventListener") == 0 || strcmp(name, "dispatchEvent") == 0) {
        *out = fcjs_new_host_method(vm, FCJS_HOST_DOCUMENT, 0, name);
        return 1;
    }
    return 0;
}

static fc_js_value bind_win_get(fcjs_bind *bd, const char *name, fc_js_value *out) {
    fc_js_vm *vm = bd->pub->vm;
    if (bind_get_onprop(bd, BIND_TARGET_WINDOW, 0, name, out))
        return 1;
    if (strcmp(name, "history") == 0) {
        *out = bd->history_obj;
        return 1;
    }
    if (strcmp(name, "fetch") == 0 || strcmp(name, "XMLHttpRequest") == 0) {
        *out = fcjs_global_get(vm, name);
        return 1;
    }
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
        strcmp(name, "scrollTo") == 0 || strcmp(name, "open") == 0 ||
        strcmp(name, "dispatchEvent") == 0) {
        *out = fcjs_new_host_method(vm, FCJS_HOST_WINDOW, 0, name);
        return 1;
    }
    return 0;
}

static int bind_win_call(fcjs_bind *bd, const char *name, fc_js_value *args, uint32_t argc,
                         fc_js_value *out) {
    fc_js_vm *vm = bd->pub->vm;
    if (bind_event_call(bd, BIND_TARGET_WINDOW, 0, name, args, argc, out))
        return 1;
    if (strcmp(name, "setTimeout") == 0 || strcmp(name, "requestAnimationFrame") == 0 ||
        strcmp(name, "setInterval") == 0) {
        fc_js_value gf = fcjs_global_get(vm, name);
        if (fcjs_is_function(vm, gf)) {
            *out = fcjs_call(vm, gf, fcjs_undef(), args, argc);
        } else {
            *out = fcjs_num(0.0);
        }
        return 1;
    }
    if (strcmp(name, "clearTimeout") == 0 || strcmp(name, "clearInterval") == 0) {
        fc_js_value gf = fcjs_global_get(vm, name);
        if (fcjs_is_function(vm, gf))
            *out = fcjs_call(vm, gf, fcjs_undef(), args, argc);
        else
            *out = fcjs_undef();
        return 1;
    }
    if (strcmp(name, "alert") == 0) {
        *out = fcjs_undef();
        return 1;
    }
    if (strcmp(name, "scrollTo") == 0 || strcmp(name, "open") == 0) {
        *out = fcjs_undef();
        return 1;
    }
    return 0;
}

/* ---- fetch / XHR / location / history ---------------------------------- */

static void bind_url_parts(const char *url, char *protocol, uint32_t pcap,
                           char *host, uint32_t hcap, char *pathname, uint32_t pcap2,
                           char *search, uint32_t scap, char *hash, uint32_t hashcap) {
    const char *p = url != (const char *)0 ? url : "";
    const char *sep = strstr(p, "://");
    const char *path;
    const char *q;
    const char *h;
    protocol[0] = '\0';
    host[0] = '\0';
    pathname[0] = '\0';
    search[0] = '\0';
    hash[0] = '\0';
    if (sep != (const char *)0) {
        size_t pl = (size_t)(sep - p);
        if (pl >= pcap) pl = pcap - 1u;
        memcpy(protocol, p, pl);
        protocol[pl] = '\0';
        h = sep + 3;
        path = strchr(h, '/');
        if (path == (const char *)0) path = h + strlen(h);
        {
            size_t hl = (size_t)(path - h);
            if (hl >= hcap) hl = hcap - 1u;
            memcpy(host, h, hl);
            host[hl] = '\0';
        }
    } else {
        path = p;
    }
    q = strchr(path, '?');
    {
        const char *hashp = strchr(path, '#');
        const char *pend = q != (const char *)0 ? q : (hashp != (const char *)0 ? hashp : path + strlen(path));
        size_t pl = (size_t)(pend - path);
        if (pl >= pcap2) pl = pcap2 - 1u;
        memcpy(pathname, path, pl);
        pathname[pl] = '\0';
    }
    if (q != (const char *)0) {
        const char *hashp = strchr(q, '#');
        const char *qend = hashp != (const char *)0 ? hashp : q + strlen(q);
        size_t ql = (size_t)(qend - q);
        if (ql >= scap) ql = scap - 1u;
        memcpy(search, q, ql);
        search[ql] = '\0';
    }
    {
        const char *hashp = strchr(p, '#');
        if (hashp != (const char *)0) {
            snprintf(hash, hashcap, "%s", hashp);
        }
    }
}

static fc_js_value response_text_fn(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fc_js_value txt = fcjs_get_prop_cstr(vm, t, "_text");
    fc_js_value p = fcjs_new_promise(vm);
    (void)a; (void)ac;
    fcjs_promise_settle(vm, p, txt, 0);
    return p;
}

static fc_js_value response_json_fn(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fc_js_value txt = fcjs_get_prop_cstr(vm, t, "_text");
    (void)a; (void)ac;
    return fcjs_json_promise(vm, txt);
}

static fc_js_value headers_get_fn(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fc_js_value map = fcjs_get_prop_cstr(vm, t, "_map");
    uint32_t sid = fcjs_to_string_id(vm, arg_at(a, ac, 0));
    const char *want = fcjs_str_data(vm, sid);
    char lower[128];
    uint32_t i;
    fc_js_object *mo = fcjs_obj_of(vm, map);
    for (i = 0; i < strlen(want) && i + 1u < sizeof(lower); i++) {
        char c = want[i];
        lower[i] = (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
    }
    lower[i] = '\0';
    if (mo != (fc_js_object *)0) {
        uint32_t nid = fcjs_intern_cstr(vm, lower);
        fc_js_value v = fcjs_get_prop(vm, map, nid);
        if (!fcjs_is_undef(v))
            return v;
    }
    return fcjs_null();
}

static fc_js_value bind_make_response(fcjs_bind *bd, fc_http_response *resp) {
    fc_js_vm *vm = bd->pub->vm;
    fc_js_value obj = fcjs_new_object(vm);
    uint32_t oid = fcjs_obj_id_of(obj);
    fc_js_value text = fcjs_str(vm, resp->body != (unsigned char *)0 ? (const char *)resp->body : "",
                                resp->body_len);
    fc_js_value headers = fcjs_new_object(vm);
    fc_js_value map = fcjs_new_object(vm);
    uint32_t i;
    fcjs_def_prop(vm, oid, "ok", fcjs_bool(resp->status >= 200 && resp->status < 300));
    fcjs_def_prop(vm, oid, "status", fcjs_num((double)resp->status));
    fcjs_def_prop(vm, oid, "statusText", fcjs_cstr(vm, resp->status == 200 ? "OK" : ""));
    fcjs_def_prop(vm, oid, "url", fcjs_cstr(vm, resp->final_url[0] ? resp->final_url : ""));
    fcjs_def_prop(vm, oid, "redirected", fcjs_bool(0));
    fcjs_def_prop(vm, oid, "type", fcjs_cstr(vm, "basic"));
    fcjs_def_prop(vm, oid, "_text", text);
    for (i = 0; i < resp->header_count; i++) {
        const char *nm = resp->headers[i].name != (char *)0 ? resp->headers[i].name : "";
        char lower[128];
        uint32_t k;
        for (k = 0; k < strlen(nm) && k + 1u < sizeof(lower); k++) {
            char c = nm[k];
            lower[k] = (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
        }
        lower[k] = '\0';
        fcjs_def_prop(vm, fcjs_obj_id_of(map), lower,
                      fcjs_cstr(vm, resp->headers[i].value != (char *)0 ? resp->headers[i].value : ""));
    }
    fcjs_def_prop(vm, fcjs_obj_id_of(headers), "_map", map);
    fcjs_def_prop(vm, fcjs_obj_id_of(headers), "get", fcjs_new_native(vm, "get", headers_get_fn));
    fcjs_def_prop(vm, oid, "headers", headers);
    fcjs_def_prop(vm, oid, "text", fcjs_new_native(vm, "text", response_text_fn));
    fcjs_def_prop(vm, oid, "json", fcjs_new_native(vm, "json", response_json_fn));
    return obj;
}

static fc_js_value bind_fetch_native(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fcjs_bind *bd = g_bind;
    fc_js_value p = fcjs_new_promise(vm);
    char resolved[1200];
    const char *method = "GET";
    char * CPLUS_NULLABLE body_copy = (char *)0;
    const char *body = "";
    char * CPLUS_NULLABLE header_copy = (char *)0;
    char local_url[1200];
    fc_net_opts nopts;
    fc_http_response resp;
    int rc;
    (void)t;
    if (bd == (fcjs_bind *)0)
        return p;
    {
        uint32_t sid = fcjs_to_string_id(vm, arg_at(a, ac, 0));
        local_url[0] = '\0';
        snprintf(local_url, sizeof(local_url), "%s", fcjs_str_data(vm, sid));
    }
    bind_join_url(bd->page_url, local_url, resolved, sizeof(resolved));
    {
        fc_js_value opts = arg_at(a, ac, 1);
        if (fcjs_is_object_val(opts)) {
            fc_js_value mv = fcjs_get_prop_cstr(vm, opts, "method");
            fc_js_value bv = fcjs_get_prop_cstr(vm, opts, "body");
            fc_js_value hv = fcjs_get_prop_cstr(vm, opts, "headers");
            if (!fcjs_is_undef(mv) && !fcjs_is_null(mv)) {
                uint32_t ms = fcjs_to_string_id(vm, mv);
                method = "POST";
                if (strcmp(fcjs_str_data(vm, ms), "GET") == 0) method = "GET";
                else if (strcmp(fcjs_str_data(vm, ms), "get") == 0) method = "GET";
                else if (strcmp(fcjs_str_data(vm, ms), "HEAD") == 0) method = "HEAD";
                else method = "POST";
            }
            if (!fcjs_is_undef(bv) && !fcjs_is_null(bv)) {
                uint32_t bs = fcjs_to_string_id(vm, bv);
                body_copy = (char *)malloc(fcjs_str_len(vm, bs) + 1u);
                if (body_copy != (char *)0) {
                    memcpy(body_copy, fcjs_str_data(vm, bs), fcjs_str_len(vm, bs));
                    body_copy[fcjs_str_len(vm, bs)] = '\0';
                    body = body_copy;
                }
            }
            if (fcjs_is_object_val(hv)) {
                fc_js_object *ho = fcjs_obj_of(vm, hv);
                size_t cap = 256u, len = 0u;
                header_copy = (char *)malloc(cap);
                if (header_copy != (char *)0 && ho != (fc_js_object *)0) {
                    uint32_t i;
                    header_copy[0] = '\0';
                    for (i = 0; i < ho->prop_count; i++) {
                        uint32_t nm = ho->props[i].name;
                        uint32_t vs = fcjs_to_string_id(vm, ho->props[i].value);
                        const char *ns = fcjs_str_data(vm, nm);
                        uint32_t nl = fcjs_str_len(vm, nm);
                        uint32_t vl = fcjs_str_len(vm, vs);
                        if (len + nl + vl + 6u > cap) {
                            char *nb;
                            cap = (len + nl + vl + 16u) * 2u;
                            nb = (char *)realloc(header_copy, cap);
                            if (nb == (char *)0) break;
                            header_copy = nb;
                        }
                        memcpy(header_copy + len, ns, nl);
                        len += nl;
                        header_copy[len++] = ':';
                        header_copy[len++] = ' ';
                        memcpy(header_copy + len, fcjs_str_data(vm, vs), vl);
                        len += vl;
                        header_copy[len++] = '\r';
                        header_copy[len++] = '\n';
                        header_copy[len] = '\0';
                    }
                }
            } else if (fcjs_is_string(hv)) {
                uint32_t hs = fcjs_str_id_of(hv);
                header_copy = (char *)malloc(fcjs_str_len(vm, hs) + 1u);
                if (header_copy != (char *)0) {
                    memcpy(header_copy, fcjs_str_data(vm, hs), fcjs_str_len(vm, hs));
                    header_copy[fcjs_str_len(vm, hs)] = '\0';
                }
            }
        }
    }
    nopts = bd->pub->net_opts;
    if (header_copy != (char *)0)
        nopts.extra_headers = header_copy;
    memset(&resp, 0, sizeof(resp));
    rc = fc_net_fetch_method(resolved, &nopts, bd->pub->cookies, method, (const unsigned char *)body, (uint32_t)strlen(body), &resp);
    if (rc != 0) {
        fc_js_value errctor = fcjs_global_get(vm, "Error");
        fc_js_value err;
        fc_js_value eargs[1];
        eargs[0] = fcjs_cstr(vm, "Failed to fetch");
        if (fcjs_is_function(vm, errctor))
            err = fcjs_call(vm, errctor, fcjs_undef(), eargs, 1u);
        else
            err = fcjs_cstr(vm, "Failed to fetch");
        fcjs_promise_settle(vm, p, err, 1);
    } else {
        fc_js_value robj = bind_make_response(bd, &resp);
        fcjs_promise_settle(vm, p, robj, 0);
        fc_net_response_drop(&resp);
    }
    if (body_copy != (char *)0) free(body_copy);
    if (header_copy != (char *)0) free(header_copy);
    return p;
}

static fc_js_value bind_xhr_get(fcjs_bind *bd, int idx, const char *name, fc_js_value *out) {
    fc_js_vm *vm = bd->pub->vm;
    bind_xhr *x;
    if (idx < 0 || idx >= bd->xhr_count)
        return 0;
    x = &bd->xhrs[idx];
    if (bind_get_onprop(bd, BIND_TARGET_XHR, idx, name, out))
        return 1;
    if (strcmp(name, "readyState") == 0) { *out = fcjs_num((double)x->ready_state); return 1; }
    if (strcmp(name, "status") == 0) { *out = fcjs_num((double)x->status); return 1; }
    if (strcmp(name, "statusText") == 0) { *out = fcjs_cstr(vm, x->status == 200 ? "OK" : ""); return 1; }
    if (strcmp(name, "responseText") == 0 || strcmp(name, "response") == 0) {
        *out = fcjs_cstr(vm, x->response_text != (char *)0 ? x->response_text : "");
        return 1;
    }
    if (strcmp(name, "responseType") == 0) { *out = fcjs_cstr(vm, ""); return 1; }
    if (strcmp(name, "open") == 0 || strcmp(name, "send") == 0 ||
        strcmp(name, "setRequestHeader") == 0 || strcmp(name, "getResponseHeader") == 0 ||
        strcmp(name, "abort") == 0 || strcmp(name, "addEventListener") == 0 ||
        strcmp(name, "removeEventListener") == 0 || strcmp(name, "dispatchEvent") == 0) {
        *out = fcjs_new_host_method(vm, FCJS_HOST_XHR, idx, name);
        return 1;
    }
    return 0;
}

static int bind_xhr_call(fcjs_bind *bd, int idx, const char *name, fc_js_value *args,
                         uint32_t argc, fc_js_value *out) {
    fc_js_vm *vm = bd->pub->vm;
    bind_xhr *x;
    if (idx < 0 || idx >= bd->xhr_count)
        return 0;
    x = &bd->xhrs[idx];
    if (bind_event_call(bd, BIND_TARGET_XHR, idx, name, args, argc, out))
        return 1;
    if (strcmp(name, "open") == 0) {
        uint32_t ms = fcjs_to_string_id(vm, arg_at(args, argc, 0));
        uint32_t us = fcjs_to_string_id(vm, arg_at(args, argc, 1));
        snprintf(x->method, sizeof(x->method), "%s", fcjs_str_data(vm, ms));
        snprintf(x->url, sizeof(x->url), "%s", fcjs_str_data(vm, us));
        x->ready_state = 1;
        bind_fire_named(bd, BIND_TARGET_XHR, idx, "readystatechange", 0, 0);
        *out = fcjs_undef();
        return 1;
    }
    if (strcmp(name, "setRequestHeader") == 0) {
        uint32_t ns = fcjs_to_string_id(vm, arg_at(args, argc, 0));
        uint32_t vs = fcjs_to_string_id(vm, arg_at(args, argc, 1));
        const char *nn = fcjs_str_data(vm, ns);
        const char *vv = fcjs_str_data(vm, vs);
        size_t old = x->headers != (char *)0 ? strlen(x->headers) : 0u;
        char *nh = (char *)realloc(x->headers, old + strlen(nn) + strlen(vv) + 6u);
        if (nh != (char *)0) {
            x->headers = nh;
            sprintf(x->headers + old, "%s: %s\r\n", nn, vv);
        }
        *out = fcjs_undef();
        return 1;
    }
    if (strcmp(name, "getResponseHeader") == 0) {
        *out = fcjs_null();
        return 1;
    }
    if (strcmp(name, "abort") == 0) {
        *out = fcjs_undef();
        return 1;
    }
    if (strcmp(name, "send") == 0) {
        char resolved[1200];
        fc_net_opts nopts;
        fc_http_response resp;
        const char *body = "";
        char * CPLUS_NULLABLE body_copy = (char *)0;
        int rc;
        if (!fcjs_is_undef(arg_at(args, argc, 0))) {
            uint32_t bs = fcjs_to_string_id(vm, arg_at(args, argc, 0));
            body_copy = (char *)malloc(fcjs_str_len(vm, bs) + 1u);
            if (body_copy != (char *)0) {
                memcpy(body_copy, fcjs_str_data(vm, bs), fcjs_str_len(vm, bs));
                body_copy[fcjs_str_len(vm, bs)] = '\0';
                body = body_copy;
            }
        }
        if (x->method[0] == '\0') strcpy(x->method, "GET");
        bind_join_url(bd->page_url, x->url, resolved, sizeof(resolved));
        nopts = bd->pub->net_opts;
        if (x->headers != (char *)0) nopts.extra_headers = x->headers;
        memset(&resp, 0, sizeof(resp));
        rc = fc_net_fetch_method(resolved, &nopts, bd->pub->cookies, x->method, (const unsigned char *)body, (uint32_t)strlen(body), &resp);
        x->ready_state = 4;
        if (rc != 0) {
            x->status = 0;
            if (x->response_text != (char *)0) free(x->response_text);
            x->response_text = (char *)fcjs_dupstr("");
            bind_fire_named(bd, BIND_TARGET_XHR, idx, "readystatechange", 0, 0);
            bind_fire_named(bd, BIND_TARGET_XHR, idx, "error", 0, 0);
        } else {
            x->status = resp.status;
            if (x->response_text != (char *)0) free(x->response_text);
            x->response_text = (char *)malloc((size_t)resp.body_len + 1u);
            if (x->response_text != (char *)0) {
                char *rt = x->response_text;
                if (resp.body != (unsigned char *)0)
                    memcpy(rt, resp.body, resp.body_len);
                rt[resp.body_len] = '\0';
            }
            bind_fire_named(bd, BIND_TARGET_XHR, idx, "readystatechange", 0, 0);
            bind_fire_named(bd, BIND_TARGET_XHR, idx, "load", 0, 0);
            fc_net_response_drop(&resp);
        }
        if (body_copy != (char *)0) free(body_copy);
        *out = fcjs_undef();
        return 1;
    }
    return 0;
}

static fc_js_value bind_xhr_ctor(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fcjs_bind *bd = g_bind;
    int idx;
    bind_xhr *x;
    (void)t; (void)a; (void)ac;
    if (bd == (fcjs_bind *)0)
        return fcjs_undef();
    if (bd->xhr_count >= bd->xhr_cap) {
        int ncap = bd->xhr_cap == 0 ? 8 : bd->xhr_cap * 2;
        bind_xhr *nx = (bind_xhr *)realloc(bd->xhrs, (size_t)ncap * sizeof(bind_xhr));
        if (nx == (bind_xhr *)0)
            return fcjs_undef();
        memset(nx + bd->xhr_cap, 0, (size_t)(ncap - bd->xhr_cap) * sizeof(bind_xhr));
        bd->xhrs = nx;
        bd->xhr_cap = ncap;
    }
    idx = bd->xhr_count++;
    x = &bd->xhrs[idx];
    memset(x, 0, sizeof(*x));
    x->id = ++bd->next_xhr;
    x->obj = fcjs_new_host(vm, FCJS_HOST_XHR, idx);
    return x->obj;
}

static fc_js_value bind_location_get(fcjs_bind *bd, const char *name, fc_js_value *out) {
    char protocol[32], host[256], pathname[1024], search[512], hash[256];
    bind_url_parts(bd->page_url, protocol, sizeof(protocol), host, sizeof(host),
                   pathname, sizeof(pathname), search, sizeof(search), hash, sizeof(hash));
    if (strcmp(name, "href") == 0) { *out = fcjs_cstr(bd->pub->vm, bd->page_url); return 1; }
    if (strcmp(name, "protocol") == 0) { *out = fcjs_cstr(bd->pub->vm, protocol); return 1; }
    if (strcmp(name, "host") == 0) { *out = fcjs_cstr(bd->pub->vm, host); return 1; }
    if (strcmp(name, "hostname") == 0) { *out = fcjs_cstr(bd->pub->vm, host); return 1; }
    if (strcmp(name, "pathname") == 0) { *out = fcjs_cstr(bd->pub->vm, pathname); return 1; }
    if (strcmp(name, "search") == 0) { *out = fcjs_cstr(bd->pub->vm, search); return 1; }
    if (strcmp(name, "hash") == 0) { *out = fcjs_cstr(bd->pub->vm, hash); return 1; }
    if (strcmp(name, "origin") == 0) {
        char og[300];
        snprintf(og, sizeof(og), "%s://%s", protocol, host);
        *out = fcjs_cstr(bd->pub->vm, og);
        return 1;
    }
    return 0;
}

static fc_js_value history_push_fn(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fcjs_bind *bd = g_bind;
    (void)t;
    if (bd == (fcjs_bind *)0)
        return fcjs_undef();
    bd->history_state = arg_at(a, ac, 0);
    {
        fc_js_value uv = arg_at(a, ac, 2);
        if (!fcjs_is_undef(uv) && !fcjs_is_null(uv)) {
            uint32_t sid = fcjs_to_string_id(vm, uv);
            char resolved[1200];
            bind_join_url(bd->page_url, fcjs_str_data(vm, sid), resolved, sizeof(resolved));
            snprintf(bd->page_url, sizeof(bd->page_url), "%s", resolved);
            if (strncmp(resolved, "http://", 7) == 0 || strncmp(resolved, "https://", 8) == 0)
                snprintf(bd->pending_nav, sizeof(bd->pending_nav), "%s", resolved);
        }
    }
    fcjs_set_prop_cstr(vm, bd->history_obj, "state", bd->history_state);
    fcjs_set_prop_cstr(vm, bd->history_obj, "length", fcjs_num(1.0));
    return fcjs_undef();
}

static fc_js_value history_go_fn(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    (void)vm; (void)t; (void)a; (void)ac;
    return fcjs_undef();
}

static void bind_install_extra_globals(fcjs_bind *bd) {
    fc_js_vm *vm = bd->pub->vm;
    fc_js_value hist = fcjs_new_object(vm);
    fcjs_def_prop(vm, fcjs_obj_id_of(hist), "pushState", fcjs_new_native(vm, "pushState", history_push_fn));
    fcjs_def_prop(vm, fcjs_obj_id_of(hist), "replaceState", fcjs_new_native(vm, "replaceState", history_push_fn));
    fcjs_def_prop(vm, fcjs_obj_id_of(hist), "back", fcjs_new_native(vm, "back", history_go_fn));
    fcjs_def_prop(vm, fcjs_obj_id_of(hist), "forward", fcjs_new_native(vm, "forward", history_go_fn));
    fcjs_def_prop(vm, fcjs_obj_id_of(hist), "go", fcjs_new_native(vm, "go", history_go_fn));
    fcjs_def_prop(vm, fcjs_obj_id_of(hist), "length", fcjs_num(1.0));
    fcjs_def_prop(vm, fcjs_obj_id_of(hist), "state", fcjs_null());
    bd->history_obj = hist;
    bd->history_state = fcjs_null();
    fcjs_global_set(vm, "history", hist);
    fcjs_global_set(vm, "fetch", fcjs_new_native(vm, "fetch", bind_fetch_native));
    fcjs_global_set(vm, "XMLHttpRequest", fcjs_new_native(vm, "XMLHttpRequest", bind_xhr_ctor));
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
        return bind_location_get(bd, name, out) ? 1 : 0;
    }
    if (tag == FCJS_HOST_XHR) {
        return bind_xhr_get(bd, handle, name, out) ? 1 : 0;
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
    if (tag == FCJS_HOST_DOCUMENT && bind_set_onprop(bd, BIND_TARGET_DOCUMENT, 0, name, value))
        return 1;
    if (tag == FCJS_HOST_WINDOW && bind_set_onprop(bd, BIND_TARGET_WINDOW, 0, name, value))
        return 1;
    if (tag == FCJS_HOST_XHR && bind_set_onprop(bd, BIND_TARGET_XHR, handle, name, value))
        return 1;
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
        if (strcmp(name, "href") == 0) {
            uint32_t sid = fcjs_to_string_id(bd->pub->vm, value);
            char resolved[1200];
            bind_join_url(bd->page_url, fcjs_str_data(bd->pub->vm, sid), resolved, sizeof(resolved));
            snprintf(bd->page_url, sizeof(bd->page_url), "%s", resolved);
            snprintf(bd->pending_nav, sizeof(bd->pending_nav), "%s", resolved);
            bd->has_pending_nav = 1;
            return 1;
        }
        if (strcmp(name, "pathname") == 0 || strcmp(name, "search") == 0 || strcmp(name, "hash") == 0) {
            return 1;
        }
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
    if (tag == FCJS_HOST_XHR)
        return bind_xhr_call(bd, handle, name, args, argc, out);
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
    if (strncmp(rel, "data:", 5) == 0 || strncmp(rel, "file:", 5) == 0 ||
        strncmp(rel, "blob:", 5) == 0 || strncmp(rel, "about:", 6) == 0) {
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
            nopts.use_cache = 1;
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
        BindBuf b;
        b.init();
        bind_text_walk(doc, node, &b);
        if (b.len > 0u) {
            fc_node_id prev_parent = bd->write_parent;
            bd->write_parent = n->parent;
            bind_eval_source(bd, b.cstr(), b.len, "inline-script");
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
    snprintf(bd->page_url, sizeof(bd->page_url), "%s",
             bd->pub->base_url != (const char *)0 ? bd->pub->base_url : "");
    fcjs_global_set(vm, "document", bd->doc_obj);
    fcjs_global_set(vm, "window", bd->window_obj);
    fcjs_global_set(vm, "self", bd->window_obj);
    fcjs_global_set(vm, "globalThis", bd->window_obj);
    fcjs_global_set(vm, "location", bd->location_obj);
    bind_install_extra_globals(bd);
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
    if (!g_bind->loaded_fired) {
        g_bind->loaded_fired = 1;
        bind_fire_named(g_bind, BIND_TARGET_DOCUMENT, 0, "DOMContentLoaded", 1, 0);
        {
            fc_node_id body = bind_first_by_tag(ctx->doc, ctx->doc->root, "body");
            fc_js_value ev = bind_make_event(g_bind, "load", 0, 0);
            if (body != FC_NONE_ID)
                bind_eval_attr_handler(g_bind, body, "onload", g_bind->window_obj, ev);
            bind_fire_named(g_bind, BIND_TARGET_WINDOW, 0, "load", 0, 0);
        }
    }
    fc_js_drain(ctx->vm, 100);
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
        if (rc == 0)
            fc_js_drain(ctx->vm, 100);
        return rc;
    }
}

/* ---- additional hooks for the interactive window ----------------------- */

int fc_bindings_dispatch_click(fc_binding_ctx *ctx, int node_id, float x, float y) {
    fc_js_value ev;
    (void)x; (void)y;
    if (g_bind == (fcjs_bind *)0 || ctx == (fc_binding_ctx *)0 || g_bind->pub != ctx)
        return 0;
    ev = bind_make_event(g_bind, "click", 1, 1);
    return bind_dispatch_event(g_bind, BIND_TARGET_NODE, node_id, ev, 1);
}

int fc_bindings_take_dom_dirty(fc_binding_ctx *ctx) {
    if (g_bind == (fcjs_bind *)0 || ctx == (fc_binding_ctx *)0 || g_bind->pub != ctx)
        return 0;
    if (g_bind->dom_dirty) {
        g_bind->dom_dirty = 0;
        return 1;
    }
    return 0;
}

void fc_bindings_tick(fc_binding_ctx *ctx, int budget_ms) {
    if (ctx == (fc_binding_ctx *)0 || ctx->vm == (fc_js_vm *)0)
        return;
    fc_js_drain(ctx->vm, (int64_t)budget_ms);
}

int fc_bindings_take_navigation(fc_binding_ctx *ctx, char *out, uint32_t cap) {
    if (g_bind == (fcjs_bind *)0 || ctx == (fc_binding_ctx *)0 || g_bind->pub != ctx)
        return 0;
    if (!g_bind->has_pending_nav)
        return 0;
    g_bind->has_pending_nav = 0;
    snprintf(out, cap, "%s", g_bind->pending_nav);
    return 1;
}
