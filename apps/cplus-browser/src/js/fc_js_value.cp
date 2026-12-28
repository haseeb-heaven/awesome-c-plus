/* fc_js_value.cp — value model, string interning, objects, properties,
 * environments and coercions for the cplus-browser JS engine. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include "fc_js_internal.hp"

/* ---- allocation wrappers ---------------------------------------------- */

void * CPLUS_NULLABLE fcjs_zone_get(uint32_t n) {
    return malloc((size_t)(n == 0u ? 1u : n));
}

char * CPLUS_NULLABLE fcjs_dupstr(const char *s) {
    uint32_t n = (uint32_t)strlen(s);
    char *p = (char *)malloc((size_t)n + 1u);
    if (p == (char *)0)
        return (char *)0;
    memcpy(p, s, n + 1u);
    return p;
}

void * CPLUS_NULLABLE fcjs_zone_get0(uint32_t n) {
    return calloc(1u, (size_t)(n == 0u ? 1u : n));
}

void * CPLUS_NULLABLE fcjs_zone_grow(void * CPLUS_NULLABLE p, uint32_t n) {
    return realloc(p, (size_t)(n == 0u ? 1u : n));
}

void fcjs_zone_drop(void * CPLUS_NULLABLE p) {
    if (p != (void *)0) {
        free(p);
    }
}

/* ---- arena ------------------------------------------------------------- */

void fcjs_arena_init(fc_js_arena *a) {
    if (a != (fc_js_arena *)0)
        a->head = (fc_js_block *)0;
}

void fcjs_arena_drop(fc_js_arena *a) {
    fc_js_block *b;
    if (a == (fc_js_arena *)0)
        return;
    b = a->head;
    while (b != (fc_js_block *)0) {
        fc_js_block *next = b->next;
        if (b->data != (unsigned char *)0)
            free(b->data);
        free(b);
        b = next;
    }
    a->head = (fc_js_block *)0;
}

void * CPLUS_NULLABLE fcjs_arena_alloc(fc_js_arena *a, uint32_t bytes) {
    fc_js_block *b;
    uint32_t aligned = (bytes + 7u) & ~7u;
    if (a == (fc_js_arena *)0)
        return (void *)0;
    b = a->head;
    if (b == (fc_js_block *)0 || b->cap - b->used < aligned) {
        uint32_t cap = aligned > 16384u ? aligned : 16384u;
        fc_js_block *nb = (fc_js_block *)calloc(1u, sizeof(fc_js_block));
        unsigned char *data;
        if (nb == (fc_js_block *)0)
            return (void *)0;
        data = (unsigned char *)malloc((size_t)cap);
        if (data == (unsigned char *)0) {
            free(nb);
            return (void *)0;
        }
        nb->data = data;
        nb->cap = cap;
        nb->used = 0u;
        nb->next = a->head;
        a->head = nb;
        b = nb;
    }
    {
        void *p = b->data + b->used;
        b->used += aligned;
        memset(p, 0, aligned);
        return p;
    }
}

char * CPLUS_NULLABLE fcjs_arena_strndup(fc_js_arena *a, const char *s, uint32_t len) {
    char *p = (char *)fcjs_arena_alloc(a, len + 1u);
    if (p == (char *)0)
        return (char *)0;
    if (len > 0u && s != (const char *)0)
        memcpy(p, s, len);
    p[len] = '\0';
    return p;
}

/* ---- simple value constructors ---------------------------------------- */

fc_js_value fcjs_undef(void) { return FCJS_TAG_UNDEF; }
fc_js_value fcjs_null(void) { return FCJS_TAG_NULL; }
fc_js_value fcjs_bool(int b) { return b ? FCJS_TAG_TRUE : FCJS_TAG_FALSE; }
fc_js_value fcjs_str_id(fc_js_vm *vm, uint32_t id) { (void)vm; return FCJS_TAG_STRING | (fc_js_value)id; }
fc_js_value fcjs_obj_val(uint32_t obj_id) { return FCJS_TAG_OBJECT | (fc_js_value)obj_id; }

fc_js_value fcjs_num(double d) {
    uint64_t bits = 0;
    if (isnan(d)) {
        bits = 0x7FF8000000000000ull;
        return bits;
    }
    memcpy(&bits, &d, sizeof(bits));
    return bits;
}

double fcjs_num_of(fc_js_value v) {
    double d;
    memcpy(&d, &v, sizeof(d));
    return d;
}

static int tag_of(fc_js_value v) {
    uint64_t top = v & FCJS_TOP_MASK;
    if (top < 0x7FF9000000000000ull || top > 0x7FFF000000000000ull)
        return -1;
    return (int)((top >> 48) & 0xFu) - 9;
}

int fcjs_is_undef(fc_js_value v) { return tag_of(v) == FCJS_UNDEF; }
int fcjs_is_null(fc_js_value v) { return tag_of(v) == FCJS_NULL; }
int fcjs_is_nullish(fc_js_value v) { return fcjs_is_undef(v) || fcjs_is_null(v); }
int fcjs_is_bool(fc_js_value v) { int t = tag_of(v); return t == FCJS_FALSE || t == FCJS_TRUE; }
int fcjs_is_number(fc_js_value v) { return tag_of(v) < 0; }
int fcjs_is_string(fc_js_value v) { return tag_of(v) == FCJS_STRING; }
int fcjs_is_object_val(fc_js_value v) { return tag_of(v) == FCJS_OBJECT; }
int fcjs_is_symbol(fc_js_value v) { return tag_of(v) == FCJS_SYMBOL; }
uint32_t fcjs_obj_id_of(fc_js_value v) { return FCJS_PAYLOAD(v); }
uint32_t fcjs_str_id_of(fc_js_value v) { return FCJS_PAYLOAD(v); }

int fc_js_is_object(fc_js_value v) {
    return tag_of(v) == FCJS_OBJECT;
}

fc_js_value fc_js_make_number(double d) { return fcjs_num(d); }
fc_js_value fc_js_make_bool(int b) { return fcjs_bool(b); }

fc_js_string *fcjs_string_at(fc_js_vm *vm, uint32_t id) {
    if (vm == (fc_js_vm *)0 || id >= vm->string_count)
        return (fc_js_string *)0;
    return vm->strings[id];
}

const char *fcjs_str_data(fc_js_vm *vm, uint32_t id) {
    fc_js_string *s = fcjs_string_at(vm, id);
    return s != (fc_js_string *)0 ? s->data : "";
}

uint32_t fcjs_str_len(fc_js_vm *vm, uint32_t id) {
    fc_js_string *s = fcjs_string_at(vm, id);
    return s != (fc_js_string *)0 ? s->len : 0u;
}

int fcjs_str_eq(fc_js_vm *vm, uint32_t a, uint32_t b) {
    return a == b;
}

static uint32_t str_hash(const char *s, uint32_t len) {
    uint32_t h = 2166136261u;
    uint32_t i;
    for (i = 0; i < len; i++) {
        h ^= (unsigned char)s[i];
        h *= 16777619u;
    }
    return h == 0u ? 1u : h;
}

static void str_rehash(fc_js_vm *vm, uint32_t new_cap) {
    uint32_t *nb = (uint32_t *)calloc(new_cap, sizeof(uint32_t));
    uint32_t i;
    if (nb == (uint32_t *)0)
        return;
    for (i = 0; i < vm->string_count; i++) {
        fc_js_string *s = vm->strings[i];
        uint32_t slot = s->hash & (new_cap - 1u);
        while (nb[slot] != 0u)
            slot = (slot + 1u) & (new_cap - 1u);
        nb[slot] = i + 1u;
    }
    free(vm->str_buckets);
    vm->str_buckets = nb;
    vm->str_bucket_cap = new_cap;
}

uint32_t fcjs_intern(fc_js_vm *vm, const char *s, uint32_t len) {
    uint32_t h = str_hash(s != (const char *)0 ? s : "", len);
    uint32_t slot;
    if (len == 0u)
        return 0u;
    if (vm->str_buckets == (uint32_t *)0) {
        str_rehash(vm, 256u);
        if (vm->str_buckets == (uint32_t *)0)
            return 0u;
    }
    slot = h & (vm->str_bucket_cap - 1u);
    while (vm->str_buckets[slot] != 0u) {
        uint32_t id = vm->str_buckets[slot] - 1u;
        fc_js_string *e = vm->strings[id];
        if (e->hash == h && e->len == len && (len == 0u || memcmp(e->data, s, len) == 0))
            return id;
        slot = (slot + 1u) & (vm->str_bucket_cap - 1u);
    }
    if (vm->string_count >= vm->string_cap) {
        uint32_t ncap = vm->string_cap == 0u ? 128u : vm->string_cap * 2u;
        fc_js_string **ns = (fc_js_string **)realloc(vm->strings, (size_t)ncap * sizeof(fc_js_string *));
        if (ns == (fc_js_string **)0)
            return 0u;
        vm->strings = ns;
        vm->string_cap = ncap;
    }
    {
        fc_js_string *ns = (fc_js_string *)calloc(1u, sizeof(fc_js_string));
        char *data;
        uint32_t id;
        if (ns == (fc_js_string *)0)
            return 0u;
        data = (char *)malloc((size_t)len + 1u);
        if (data == (char *)0) {
            free(ns);
            return 0u;
        }
        memcpy(data, s, len);
        data[len] = '\0';
        ns->data = data;
        ns->len = len;
        ns->hash = h;
        id = vm->string_count;
        vm->strings[vm->string_count++] = ns;
        vm->str_buckets[slot] = id + 1u;
        if (vm->string_count * 2u >= vm->str_bucket_cap)
            str_rehash(vm, vm->str_bucket_cap * 2u);
        return id;
    }
}

uint32_t fcjs_intern_cstr(fc_js_vm *vm, const char *s) {
    if (s == (const char *)0)
        return 0u;
    return fcjs_intern(vm, s, (uint32_t)strlen(s));
}

fc_js_value fcjs_str(fc_js_vm *vm, const char *s, uint32_t len) {
    return fcjs_str_id(vm, fcjs_intern(vm, s, len));
}

fc_js_value fcjs_cstr(fc_js_vm *vm, const char *s) {
    return fcjs_str_id(vm, fcjs_intern_cstr(vm, s));
}

/* ---- objects ----------------------------------------------------------- */

fc_js_object *fcjs_obj_by_id(fc_js_vm *vm, uint32_t id) {
    if (vm == (fc_js_vm *)0 || id == 0u || id >= vm->obj_count)
        return (fc_js_object *)0;
    return vm->objects[id];
}

fc_js_object *fcjs_obj_of(fc_js_vm *vm, fc_js_value v) {
    if (!fcjs_is_object_val(v))
        return (fc_js_object *)0;
    return fcjs_obj_by_id(vm, fcjs_obj_id_of(v));
}

uint32_t fcjs_new_object_raw(fc_js_vm *vm, int kind, uint32_t proto) {
    fc_js_object *o;
    uint32_t id;
    if (vm->obj_count >= vm->obj_cap) {
        uint32_t ncap = vm->obj_cap == 0u ? 64u : vm->obj_cap * 2u;
        fc_js_object **no = (fc_js_object **)realloc(vm->objects, (size_t)ncap * sizeof(fc_js_object *));
        if (no == (fc_js_object **)0)
            return 0u;
        vm->objects = no;
        vm->obj_cap = ncap;
    }
    o = (fc_js_object *)calloc(1u, sizeof(fc_js_object));
    if (o == (fc_js_object *)0)
        return 0u;
    o->kind = kind;
    o->proto = proto;
    o->bound_this = fcjs_undef();
    o->prim = fcjs_undef();
    id = vm->obj_count;
    if (id == 0u) {
        /* object index 0 is reserved as "no object" */
        vm->objects[vm->obj_count++] = (fc_js_object *)0;
        if (vm->obj_count >= vm->obj_cap) {
            uint32_t ncap = vm->obj_cap * 2u;
            fc_js_object **no = (fc_js_object **)realloc(vm->objects, (size_t)ncap * sizeof(fc_js_object *));
            if (no == (fc_js_object **)0) {
                free(o);
                return 0u;
            }
            vm->objects = no;
            vm->obj_cap = ncap;
        }
        id = vm->obj_count;
    }
    vm->objects[vm->obj_count++] = o;
    return id;
}

fc_js_value fcjs_new_object(fc_js_vm *vm) {
    uint32_t id = fcjs_new_object_raw(vm, JSO_PLAIN, vm->proto_object);
    return fcjs_obj_val(id);
}

fc_js_value fcjs_new_array(fc_js_vm *vm) {
    uint32_t id = fcjs_new_object_raw(vm, JSO_ARRAY, vm->proto_array);
    return fcjs_obj_val(id);
}

fc_js_value fcjs_new_array_with(fc_js_vm *vm, uint32_t len) {
    fc_js_value a = fcjs_new_array(vm);
    fcjs_array_set_len(vm, fcjs_obj_id_of(a), len);
    return a;
}

fc_js_value fcjs_new_native(fc_js_vm *vm, const char *name, fc_js_native_fn fn) {
    uint32_t id = fcjs_new_object_raw(vm, JSO_NATIVE, vm->proto_function);
    fc_js_object *o = fcjs_obj_by_id(vm, id);
    if (o != (fc_js_object *)0) {
        o->native = fn;
        o->fn_name = name != (const char *)0 ? fcjs_dupstr(name) : (char *)0;
    }
    return fcjs_obj_val(id);
}

fc_js_value fcjs_new_host(fc_js_vm *vm, int tag, int handle) {
    uint32_t id = fcjs_new_object_raw(vm, JSO_HOST, vm->proto_object);
    fc_js_object *o = fcjs_obj_by_id(vm, id);
    if (o != (fc_js_object *)0) {
        o->host_tag = tag;
        o->host_handle = handle;
    }
    return fcjs_obj_val(id);
}

fc_js_value fcjs_new_host_method(fc_js_vm *vm, int tag, int handle, const char *name) {
    uint32_t id = fcjs_new_object_raw(vm, JSO_HOST, vm->proto_function);
    fc_js_object *o = fcjs_obj_by_id(vm, id);
    if (o != (fc_js_object *)0) {
        o->host_tag = -tag;
        o->host_handle = handle;
        o->fn_name = name != (const char *)0 ? fcjs_dupstr(name) : (char *)0;
    }
    return fcjs_obj_val(id);
}

int fcjs_is_host_object(fc_js_vm *vm, fc_js_value v, int *tag, int *handle) {
    fc_js_object *o = fcjs_obj_of(vm, v);
    if (o == (fc_js_object *)0 || o->kind != JSO_HOST)
        return 0;
    if (o->host_tag < 0)
        return 0;
    if (tag != (int *)0) *tag = o->host_tag;
    if (handle != (int *)0) *handle = o->host_handle;
    return 1;
}

int fcjs_is_function(fc_js_vm *vm, fc_js_value v) {
    fc_js_object *o;
    if (fcjs_is_object_val(v)) {
        o = fcjs_obj_of(vm, v);
        if (o == (fc_js_object *)0)
            return 0;
        if (o->kind == JSO_FUNCTION || o->kind == JSO_NATIVE || o->kind == JSO_BOUND)
            return 1;
        if (o->kind == JSO_HOST && o->host_tag < 0)
            return 1;
    }
    return 0;
}

int fcjs_is_callable(fc_js_vm *vm, fc_js_value v) {
    return fcjs_is_function(vm, v);
}

int fcjs_is_array(fc_js_vm *vm, fc_js_value v) {
    fc_js_object *o = fcjs_obj_of(vm, v);
    return o != (fc_js_object *)0 && o->kind == JSO_ARRAY;
}

static fc_js_prop *obj_find_prop(fc_js_object *o, uint32_t name_id) {
    uint32_t i;
    if (o == (fc_js_object *)0)
        return (fc_js_prop *)0;
    for (i = 0; i < o->prop_count; i++) {
        if (o->props[i].name == name_id)
            return &o->props[i];
    }
    return (fc_js_prop *)0;
}

static fc_js_prop *obj_add_prop(fc_js_vm *vm, fc_js_object *o, uint32_t name_id) {
    fc_js_prop *p;
    if (o->prop_count >= o->prop_cap) {
        uint32_t ncap = o->prop_cap == 0u ? 4u : o->prop_cap * 2u;
        fc_js_prop *np = (fc_js_prop *)realloc(o->props, (size_t)ncap * sizeof(fc_js_prop));
        if (np == (fc_js_prop *)0)
            return (fc_js_prop *)0;
        o->props = np;
        o->prop_cap = ncap;
    }
    p = &o->props[o->prop_count++];
    memset(p, 0, sizeof(*p));
    p->name = name_id;
    p->value = fcjs_undef();
    p->getter = fcjs_undef();
    p->setter = fcjs_undef();
    (void)vm;
    return p;
}

void fcjs_def_prop_id(fc_js_vm *vm, uint32_t obj_id, uint32_t name_id, fc_js_value v) {
    fc_js_object *o = fcjs_obj_by_id(vm, obj_id);
    fc_js_prop *p;
    if (o == (fc_js_object *)0)
        return;
    p = obj_find_prop(o, name_id);
    if (p == (fc_js_prop *)0)
        p = obj_add_prop(vm, o, name_id);
    if (p == (fc_js_prop *)0)
        return;
    p->value = v;
    p->getter = fcjs_undef();
    p->setter = fcjs_undef();
}

void fcjs_def_prop(fc_js_vm *vm, uint32_t obj_id, const char *name, fc_js_value v) {
    fcjs_def_prop_id(vm, obj_id, fcjs_intern_cstr(vm, name), v);
}

void fcjs_def_getter(fc_js_vm *vm, uint32_t obj_id, const char *name, fc_js_value fn) {
    fc_js_object *o = fcjs_obj_by_id(vm, obj_id);
    fc_js_prop *p;
    uint32_t nid = fcjs_intern_cstr(vm, name);
    if (o == (fc_js_object *)0)
        return;
    p = obj_find_prop(o, nid);
    if (p == (fc_js_prop *)0)
        p = obj_add_prop(vm, o, nid);
    if (p != (fc_js_prop *)0)
        p->getter = fn;
}

void fcjs_def_setter(fc_js_vm *vm, uint32_t obj_id, const char *name, fc_js_value fn) {
    fc_js_object *o = fcjs_obj_by_id(vm, obj_id);
    fc_js_prop *p;
    uint32_t nid = fcjs_intern_cstr(vm, name);
    if (o == (fc_js_object *)0)
        return;
    p = obj_find_prop(o, nid);
    if (p == (fc_js_prop *)0)
        p = obj_add_prop(vm, o, nid);
    if (p != (fc_js_prop *)0)
        p->setter = fn;
}

int fcjs_obj_has_own(fc_js_vm *vm, uint32_t obj_id, uint32_t name_id) {
    fc_js_object *o = fcjs_obj_by_id(vm, obj_id);
    if (o == (fc_js_object *)0)
        return 0;
    return obj_find_prop(o, name_id) != (fc_js_prop *)0;
}

uint32_t fcjs_str_to_array_index(const char *s, uint32_t len, uint32_t *out) {
    uint32_t i;
    uint64_t v = 0;
    if (len == 0u || len > 10u)
        return 0;
    if (len > 1u && s[0] == '0')
        return 0;
    for (i = 0; i < len; i++) {
        if (s[i] < '0' || s[i] > '9')
            return 0;
        v = v * 10u + (uint64_t)(s[i] - '0');
        if (v > 0xFFFFFFFEull)
            return 0;
    }
    *out = (uint32_t)v;
    return 1;
}

void fcjs_array_set_len(fc_js_vm *vm, uint32_t obj_id, uint32_t len) {
    fc_js_object *o = fcjs_obj_by_id(vm, obj_id);
    uint32_t i;
    if (o == (fc_js_object *)0 || o->kind != JSO_ARRAY)
        return;
    if (len > o->item_cap) {
        uint32_t ncap = o->item_cap == 0u ? 8u : o->item_cap;
        fc_js_value *ni;
        while (ncap < len)
            ncap *= 2u;
        ni = (fc_js_value *)realloc(o->items, (size_t)ncap * sizeof(fc_js_value));
        if (ni == (fc_js_value *)0)
            return;
        o->items = ni;
        o->item_cap = ncap;
    }
    for (i = o->length; i < len; i++)
        o->items[i] = fcjs_undef();
    o->length = len;
}

void fcjs_array_push(fc_js_vm *vm, fc_js_value arr, fc_js_value v) {
    fc_js_object *o = fcjs_obj_of(vm, arr);
    if (o == (fc_js_object *)0 || o->kind != JSO_ARRAY)
        return;
    if (o->length >= o->item_cap) {
        uint32_t ncap = o->item_cap == 0u ? 8u : o->item_cap * 2u;
        fc_js_value *ni = (fc_js_value *)realloc(o->items, (size_t)ncap * sizeof(fc_js_value));
        if (ni == (fc_js_value *)0)
            return;
        o->items = ni;
        o->item_cap = ncap;
    }
    o->items[o->length++] = v;
}

uint32_t fcjs_array_length(fc_js_vm *vm, fc_js_value arr) {
    fc_js_object *o = fcjs_obj_of(vm, arr);
    if (o == (fc_js_object *)0 || o->kind != JSO_ARRAY)
        return 0u;
    return o->length;
}

fc_js_value fcjs_array_get(fc_js_vm *vm, fc_js_value arr, uint32_t idx) {
    fc_js_object *o = fcjs_obj_of(vm, arr);
    if (o == (fc_js_object *)0 || o->kind != JSO_ARRAY)
        return fcjs_undef();
    if (idx >= o->length)
        return fcjs_undef();
    return o->items[idx];
}

/* Raw property getter along the prototype chain (no primitives). */
static int obj_chain_get(fc_js_vm *vm, uint32_t obj_id, uint32_t name_id, fc_js_value *out) {
    uint32_t cur = obj_id;
    int guard = 0;
    while (cur != 0u && guard++ < 64) {
        fc_js_object *o = fcjs_obj_by_id(vm, cur);
        fc_js_prop *p;
        if (o == (fc_js_object *)0)
            break;
        if (o->kind == JSO_ARRAY) {
            const char *nm = fcjs_str_data(vm, name_id);
            uint32_t nlen = fcjs_str_len(vm, name_id);
            if (strcmp(nm, "length") == 0) {
                *out = fcjs_num((double)o->length);
                return 1;
            }
            {
                uint32_t idx = 0u;
                if (fcjs_str_to_array_index(nm, nlen, &idx)) {
                    if (idx < o->length) {
                        *out = o->items[idx];
                        return 1;
                    }
                    if (o->prop_count == 0u)
                        return 0;
                }
            }
        }
        p = obj_find_prop(o, name_id);
        if (p != (fc_js_prop *)0) {
            if (!fcjs_is_undef(p->getter)) {
                fc_js_value r = fcjs_call(vm, p->getter, fcjs_obj_val(obj_id), (fc_js_value *)0, 0u);
                *out = r;
                return 1;
            }
            *out = p->value;
            return 1;
        }
        cur = o->proto;
    }
    return 0;
}

fc_js_value fcjs_get_prop(fc_js_vm *vm, fc_js_value base, uint32_t name_id) {
    if (fcjs_is_object_val(base)) {
        uint32_t oid = fcjs_obj_id_of(base);
        fc_js_object *o = fcjs_obj_by_id(vm, oid);
        fc_js_value out = fcjs_undef();
        if (o == (fc_js_object *)0)
            return fcjs_undef();
        if (o->kind == JSO_HOST) {
            if (vm->has_hooks && vm->hooks.prop_get != (void *)0) {
                if (o->host_tag < 0) {
                    /* method wrapper: expose name/length */
                    const char *nm = fcjs_str_data(vm, name_id);
                    if (strcmp(nm, "name") == 0)
                        return fcjs_cstr(vm, o->fn_name != (char *)0 ? o->fn_name : "");
                    if (strcmp(nm, "length") == 0)
                        return fcjs_num(0.0);
                } else if (vm->hooks.prop_get(vm->hooks.ctx, vm, o->host_tag,
                                               o->host_handle, fcjs_str_data(vm, name_id), &out) == 1) {
                    return out;
                }
            }
            return fcjs_undef();
        }
        if (obj_chain_get(vm, oid, name_id, &out))
            return out;
        return fcjs_undef();
    }
    if (fcjs_is_string(base)) {
        uint32_t sid = fcjs_str_id_of(base);
        const char *nm = fcjs_str_data(vm, name_id);
        uint32_t nlen = fcjs_str_len(vm, name_id);
        if (strcmp(nm, "length") == 0)
            return fcjs_num((double)fcjs_str_len(vm, sid));
        {
            uint32_t idx = 0u;
            if (fcjs_str_to_array_index(nm, nlen, &idx)) {
                fc_js_string *s = fcjs_string_at(vm, sid);
                if (s != (fc_js_string *)0 && idx < s->len)
                    return fcjs_str(vm, s->data + idx, 1u);
                return fcjs_undef();
            }
        }
        {
            fc_js_value out = fcjs_undef();
            if (obj_chain_get(vm, vm->proto_string, name_id, &out))
                return out;
        }
        return fcjs_undef();
    }
    if (fcjs_is_number(base)) {
        fc_js_value out = fcjs_undef();
        if (obj_chain_get(vm, vm->proto_number, name_id, &out))
            return out;
        return fcjs_undef();
    }
    if (fcjs_is_bool(base)) {
        fc_js_value out = fcjs_undef();
        if (obj_chain_get(vm, vm->proto_boolean, name_id, &out))
            return out;
        return fcjs_undef();
    }
    if (fcjs_is_nullish(base)) {
        fcjs_type_error(vm, "Cannot read property of undefined or null");
        return fcjs_undef();
    }
    return fcjs_undef();
}

fc_js_value fcjs_get_prop_cstr(fc_js_vm *vm, fc_js_value base, const char *name) {
    return fcjs_get_prop(vm, base, fcjs_intern_cstr(vm, name));
}

fc_js_value fcjs_get_index(fc_js_vm *vm, fc_js_value base, uint32_t idx) {
    char buf[24];
    snprintf(buf, sizeof(buf), "%u", idx);
    return fcjs_get_prop(vm, base, fcjs_intern_cstr(vm, buf));
}

static int obj_chain_set(fc_js_vm *vm, uint32_t obj_id, uint32_t name_id, fc_js_value val) {
    uint32_t cur = obj_id;
    int guard = 0;
    while (cur != 0u && guard++ < 64) {
        fc_js_object *o = fcjs_obj_by_id(vm, cur);
        fc_js_prop *p;
        if (o == (fc_js_object *)0)
            break;
        p = obj_find_prop(o, name_id);
        if (p != (fc_js_prop *)0) {
            if (!fcjs_is_undef(p->setter)) {
                fc_js_value args[1];
                args[0] = val;
                fcjs_call(vm, p->setter, fcjs_obj_val(cur), args, 1u);
                return 1;
            }
            if (cur == obj_id) {
                p->value = val;
                return 1;
            }
            break;
        }
        cur = o->proto;
    }
    return 0;
}

int fcjs_set_prop(fc_js_vm *vm, fc_js_value base, uint32_t name_id, fc_js_value val) {
    if (fcjs_is_object_val(base)) {
        uint32_t oid = fcjs_obj_id_of(base);
        fc_js_object *o = fcjs_obj_by_id(vm, oid);
        if (o == (fc_js_object *)0)
            return 0;
        if (o->kind == JSO_HOST) {
            if (vm->has_hooks && vm->hooks.prop_set != (void *)0 && o->host_tag > 0) {
                if (vm->hooks.prop_set(vm->hooks.ctx, vm, o->host_tag, o->host_handle,
                                       fcjs_str_data(vm, name_id), val) == 1)
                    return 1;
            }
            return 0;
        }
        {
            const char *nm = fcjs_str_data(vm, name_id);
            uint32_t nlen = fcjs_str_len(vm, name_id);
            if (o->kind == JSO_ARRAY) {
                uint32_t idx = 0u;
                if (strcmp(nm, "length") == 0) {
                    double d = fcjs_to_number(vm, val);
                    if (d < 0.0 || isnan(d) || d > 4294967295.0)
                        fcjs_range_error(vm, "Invalid array length");
                    else
                        fcjs_array_set_len(vm, oid, (uint32_t)d);
                    return 1;
                }
                if (fcjs_str_to_array_index(nm, nlen, &idx)) {
                    if (idx >= o->length)
                        fcjs_array_set_len(vm, oid, idx + 1u);
                    o->items[idx] = val;
                    return 1;
                }
            }
        }
        if (obj_chain_set(vm, oid, name_id, val))
            return 1;
        {
            fc_js_prop *p = obj_find_prop(o, name_id);
            if (p == (fc_js_prop *)0)
                p = obj_add_prop(vm, o, name_id);
            if (p != (fc_js_prop *)0) {
                p->value = val;
                p->getter = fcjs_undef();
                p->setter = fcjs_undef();
            }
        }
        return 1;
    }
    if (fcjs_is_nullish(base)) {
        fcjs_type_error(vm, "Cannot set property of undefined or null");
        return 0;
    }
    return 0;
}

int fcjs_set_prop_cstr(fc_js_vm *vm, fc_js_value base, const char *name, fc_js_value val) {
    return fcjs_set_prop(vm, base, fcjs_intern_cstr(vm, name), val);
}

int fcjs_set_index(fc_js_vm *vm, fc_js_value base, uint32_t idx, fc_js_value val) {
    char buf[24];
    snprintf(buf, sizeof(buf), "%u", idx);
    return fcjs_set_prop(vm, base, fcjs_intern_cstr(vm, buf), val);
}

/* ---- conversions ------------------------------------------------------- */

int fcjs_truthy(fc_js_vm *vm, fc_js_value v) {
    int t = tag_of(v);
    if (t == FCJS_FALSE || t == FCJS_NULL || t == FCJS_UNDEF)
        return 0;
    if (t == FCJS_TRUE)
        return 1;
    if (t == FCJS_STRING)
        return fcjs_str_len(vm, fcjs_str_id_of(v)) != 0u;
    if (t == -1) { /* number */
        double d = fcjs_num_of(v);
        return !(d == 0.0 || isnan(d));
    }
    return 1;
}

int fcjs_to_boolean(fc_js_vm *vm, fc_js_value v) {
    return fcjs_truthy(vm, v);
}

int fcjs_value_format_number(double d, char *buf, uint32_t cap) {
    if (isnan(d))
        return snprintf(buf, cap, "NaN");
    if (isinf(d)) {
        if (d < 0.0)
            return snprintf(buf, cap, "-Infinity");
        return snprintf(buf, cap, "Infinity");
    }
    if (d == 0.0)
        return snprintf(buf, cap, "0");
    if (d == floor(d) && fabs(d) < 1e21)
        return snprintf(buf, cap, "%.0f", d);
    snprintf(buf, cap, "%.15g", d);
    {
        char *end = buf;
        double back = strtod(buf, &end);
        if (back != d)
            snprintf(buf, cap, "%.17g", d);
    }
    return (int)strlen(buf);
}

static uint32_t array_join_string_id(fc_js_vm *vm, fc_js_value arr) {
    fc_js_object *o = fcjs_obj_of(vm, arr);
    uint32_t cap = 64u, len = 0u;
    char *buf;
    uint32_t i;
    if (o == (fc_js_object *)0 || o->kind != JSO_ARRAY)
        return fcjs_intern_cstr(vm, "");
    buf = (char *)malloc(cap);
    if (buf == (char *)0)
        return 0u;
    buf[0] = '\0';
    for (i = 0; i < o->length; i++) {
        fc_js_value e = o->items[i];
        const char *part = "";
        uint32_t plen = 0u;
        char nbuf[64];
        if (fcjs_is_nullish(e)) {
            part = "";
            plen = 0u;
        } else if (fcjs_is_string(e)) {
            part = fcjs_str_data(vm, fcjs_str_id_of(e));
            plen = fcjs_str_len(vm, fcjs_str_id_of(e));
        } else if (fcjs_is_number(e)) {
            plen = (uint32_t)fcjs_value_format_number(fcjs_num_of(e), nbuf, sizeof(nbuf));
            part = nbuf;
        } else if (fcjs_is_bool(e)) {
            part = tag_of(e) == FCJS_TRUE ? "true" : "false";
            plen = (uint32_t)strlen(part);
        } else {
            part = "[object Object]";
            plen = 15u;
        }
        if (len + plen + 3u > cap) {
            uint32_t ncap = (len + plen + 3u) * 2u;
            char *nb = (char *)realloc(buf, ncap);
            if (nb == (char *)0)
                break;
            buf = nb;
            cap = ncap;
        }
        if (i > 0u)
            buf[len++] = ',';
        memcpy(buf + len, part, plen);
        len += plen;
    }
    {
        uint32_t sid = fcjs_intern(vm, buf, len);
        free(buf);
        return sid;
    }
}

uint32_t fcjs_to_string_id(fc_js_vm *vm, fc_js_value v) {
    int t = tag_of(v);
    char buf[64];
    if (t == FCJS_STRING)
        return fcjs_str_id_of(v);
    if (t == FCJS_UNDEF)
        return fcjs_intern_cstr(vm, "undefined");
    if (t == FCJS_NULL)
        return fcjs_intern_cstr(vm, "null");
    if (t == FCJS_TRUE)
        return fcjs_intern_cstr(vm, "true");
    if (t == FCJS_FALSE)
        return fcjs_intern_cstr(vm, "false");
    if (t == -1) {
        fcjs_value_format_number(fcjs_num_of(v), buf, sizeof(buf));
        return fcjs_intern_cstr(vm, buf);
    }
    if (t == FCJS_OBJECT) {
        fc_js_object *o = fcjs_obj_of(vm, v);
        if (o == (fc_js_object *)0)
            return fcjs_intern_cstr(vm, "[object Object]");
        if (o->kind == JSO_ARRAY)
            return array_join_string_id(vm, v);
        if (o->kind == JSO_FUNCTION) {
            char nb[160];
            snprintf(nb, sizeof(nb), "function %s() { [native code] }",
                     o->fn_name != (char *)0 ? o->fn_name : "anonymous");
            return fcjs_intern_cstr(vm, nb);
        }
        if (o->kind == JSO_NATIVE || (o->kind == JSO_HOST && o->host_tag < 0)) {
            char nb[160];
            snprintf(nb, sizeof(nb), "function %s() { [native code] }",
                     o->fn_name != (char *)0 ? o->fn_name : "anonymous");
            return fcjs_intern_cstr(vm, nb);
        }
        if (o->kind == JSO_ERROR) {
            return fcjs_intern_cstr(vm, o->err_msg != (char *)0 ? o->err_msg : "Error");
        }
        if (o->kind == JSO_REGEXP) {
            char rb[512];
            const char *fl = "";
            if (o->re_flags_bits & 1) fl = "g";
            snprintf(rb, sizeof(rb), "/%s/", o->re_pattern != (char *)0 ? o->re_pattern : "");
            return fcjs_intern_cstr(vm, rb);
        }
        /* objects with a custom toString() */
        {
            uint32_t tsid = fcjs_intern_cstr(vm, "toString");
            fc_js_value fn = fcjs_get_prop(vm, v, tsid);
            if (fcjs_is_function(vm, fn) && !(o->kind == JSO_HOST)) {
                fc_js_value r = fcjs_call(vm, fn, v, (fc_js_value *)0, 0u);
                if (fcjs_is_string(r))
                    return fcjs_str_id_of(r);
                if (!vm->has_exc)
                    return fcjs_to_string_id(vm, r);
                vm->has_exc = 0;
            }
        }
        if (o->kind == JSO_DATE) {
            double ms = fcjs_num_of(o->prim);
            long long ims = (long long)ms;
            snprintf(buf, sizeof(buf), "(date %lld)", ims);
            return fcjs_intern_cstr(vm, buf);
        }
        return fcjs_intern_cstr(vm, "[object Object]");
    }
    return fcjs_intern_cstr(vm, "");
}

double fcjs_to_number(fc_js_vm *vm, fc_js_value v) {
    int t = tag_of(v);
    if (t == -1)
        return fcjs_num_of(v);
    if (t == FCJS_NULL)
        return 0.0;
    if (t == FCJS_UNDEF)
        return NAN;
    if (t == FCJS_TRUE)
        return 1.0;
    if (t == FCJS_FALSE)
        return 0.0;
    if (t == FCJS_STRING) {
        const char *s = fcjs_str_data(vm, fcjs_str_id_of(v));
        uint32_t len = fcjs_str_len(vm, fcjs_str_id_of(v));
        char tmp[64];
        const char *p;
        uint32_t n;
        char *end = tmp;
        double d;
        /* trim */
        while (len > 0u && (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r'))
            s++, len--;
        while (len > 0u && (s[len - 1u] == ' ' || s[len - 1u] == '\t' ||
                             s[len - 1u] == '\n' || s[len - 1u] == '\r'))
            len--;
        if (len == 0u)
            return 0.0;
        if (len < sizeof(tmp)) {
            memcpy(tmp, s, len);
            tmp[len] = '\0';
            p = tmp;
        } else {
            return NAN;
        }
        if (strcmp(p, "Infinity") == 0 || strcmp(p, "+Infinity") == 0)
            return INFINITY;
        if (strcmp(p, "-Infinity") == 0)
            return -INFINITY;
        d = strtod(p, &end);
        if (end == p || *end != '\0')
            return NAN;
        n = (uint32_t)(end - p);
        (void)n;
        return d;
    }
    if (t == FCJS_OBJECT) {
        fc_js_object *o = fcjs_obj_of(vm, v);
        if (o == (fc_js_object *)0)
            return NAN;
        if (o->kind == JSO_ARRAY && o->length == 0u)
            return 0.0;
        if (o->kind == JSO_DATE)
            return fcjs_num_of(o->prim);
        if (o->kind == JSO_NUMBER)
            return fcjs_num_of(o->prim);
        {
            uint32_t sid = fcjs_to_string_id(vm, v);
            return fcjs_to_number(vm, fcjs_str_id(vm, sid));
        }
    }
    return NAN;
}

int fcjs_to_int(fc_js_vm *vm, fc_js_value v) {
    double d = fcjs_to_number(vm, v);
    if (isnan(d) || isinf(d))
        return 0;
    if (d > 2147483647.0)
        return 2147483647;
    if (d < -2147483648.0)
        return -2147483648;
    return (int)d;
}

uint32_t fcjs_to_uint(fc_js_vm *vm, fc_js_value v) {
    double d = fcjs_to_number(vm, v);
    if (isnan(d) || isinf(d) || d <= 0.0)
        return 0u;
    if (d >= 4294967295.0)
        return 4294967295u;
    return (uint32_t)d;
}

int32_t fcjs_to_int32(fc_js_vm *vm, fc_js_value v) {
    double d = fcjs_to_number(vm, v);
    double m;
    if (isnan(d) || isinf(d))
        return 0;
    m = fmod(trunc(d), 4294967296.0);
    if (m < 0.0)
        m += 4294967296.0;
    if (m >= 2147483648.0)
        return (int32_t)(m - 4294967296.0);
    return (int32_t)m;
}

char * CPLUS_NULLABLE fcjs_to_cstr_alloc(fc_js_vm *vm, fc_js_value v, uint32_t *out_len) {
    uint32_t sid = fcjs_to_string_id(vm, v);
    const char *s = fcjs_str_data(vm, sid);
    uint32_t len = fcjs_str_len(vm, sid);
    char *out = (char *)malloc((size_t)len + 1u);
    if (out == (char *)0)
        return (char *)0;
    memcpy(out, s, len);
    out[len] = '\0';
    if (out_len != (uint32_t *)0)
        *out_len = len;
    return out;
}

fc_js_value fc_js_make_string(fc_js_vm *vm, const char *s, uint32_t len) {
    return fcjs_str(vm, s != (const char *)0 ? s : "", len);
}

const char *fc_js_to_cstring(fc_js_vm *vm, fc_js_value v) {
    uint32_t sid = fcjs_to_string_id(vm, v);
    return fcjs_str_data(vm, sid);
}

/* ---- environments ------------------------------------------------------ */

fc_js_env *fcjs_env_new(fc_js_vm *vm, fc_js_env *parent, int is_function) {
    fc_js_env *e = (fc_js_env *)calloc(1u, sizeof(fc_js_env));
    if (e == (fc_js_env *)0)
        return (fc_js_env *)0;
    e->parent = parent;
    e->is_function = is_function;
    e->refs = 1;
    if (vm != (fc_js_vm *)0 && parent != (fc_js_env *)0)
        fcjs_env_retain(parent);
    return e;
}

void fcjs_env_retain(fc_js_env *env) {
    if (env != (fc_js_env *)0)
        env->refs++;
}

void fcjs_env_drop(fc_js_env *env) {
    while (env != (fc_js_env *)0) {
        fc_js_env *next;
        env->refs--;
        if (env->refs > 0)
            break;
        next = env->parent;
        free(env->vars);
        free(env);
        env = next;
    }
}

void fcjs_env_define(fc_js_vm *vm, fc_js_env *env, uint32_t name, fc_js_value v, int is_const) {
    uint32_t i;
    (void)vm;
    if (env == (fc_js_env *)0)
        return;
    for (i = 0; i < env->count; i++) {
        if (env->vars[i].name == name) {
            env->vars[i].value = v;
            if (is_const)
                env->vars[i].is_const = 1u;
            return;
        }
    }
    if (env->count >= env->cap) {
        uint32_t ncap = env->cap == 0u ? 8u : env->cap * 2u;
        fc_js_var *nv = (fc_js_var *)realloc(env->vars, (size_t)ncap * sizeof(fc_js_var));
        if (nv == (fc_js_var *)0)
            return;
        env->vars = nv;
        env->cap = ncap;
    }
    env->vars[env->count].name = name;
    env->vars[env->count].value = v;
    env->vars[env->count].is_const = is_const ? 1u : 0u;
    env->count++;
}

int fcjs_env_lookup(fc_js_env *env, uint32_t name, fc_js_value *out) {
    fc_js_env *cur = env;
    while (cur != (fc_js_env *)0) {
        uint32_t i;
        for (i = 0; i < cur->count; i++) {
            if (cur->vars[i].name == name) {
                *out = cur->vars[i].value;
                return 1;
            }
        }
        cur = cur->parent;
    }
    return 0;
}

int fcjs_env_assign(fc_js_vm *vm, fc_js_env *env, uint32_t name, fc_js_value v) {
    fc_js_env *cur = env;
    while (cur != (fc_js_env *)0) {
        uint32_t i;
        for (i = 0; i < cur->count; i++) {
            if (cur->vars[i].name == name) {
                cur->vars[i].value = v;
                return 1;
            }
        }
        cur = cur->parent;
    }
    /* implicit global */
    if (vm->global_env != (fc_js_env *)0)
        fcjs_env_define(vm, vm->global_env, name, v, 0);
    if (vm->global_obj != 0u)
        fcjs_set_prop(vm, fcjs_obj_val(vm->global_obj), name, v);
    return 0;
}

fc_js_value fcjs_global_get(fc_js_vm *vm, const char *name) {
    fc_js_value out = fcjs_undef();
    if (vm->global_env != (fc_js_env *)0 &&
        fcjs_env_lookup(vm->global_env, fcjs_intern_cstr(vm, name), &out))
        return out;
    return fcjs_undef();
}

int fcjs_global_has(fc_js_vm *vm, const char *name) {
    fc_js_value out = fcjs_undef();
    if (vm->global_env != (fc_js_env *)0 &&
        fcjs_env_lookup(vm->global_env, fcjs_intern_cstr(vm, name), &out))
        return 1;
    return 0;
}

void fcjs_global_set(fc_js_vm *vm, const char *name, fc_js_value v) {
    uint32_t nid = fcjs_intern_cstr(vm, name);
    if (vm->global_env != (fc_js_env *)0)
        fcjs_env_define(vm, vm->global_env, nid, v, 0);
    if (vm->global_obj != 0u)
        fcjs_set_prop(vm, fcjs_obj_val(vm->global_obj), nid, v);
}
