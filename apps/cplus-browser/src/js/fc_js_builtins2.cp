/* fc_js_builtins2.cp — Number/Object/Function/JSON/Date/Error/console
 * builtins, global setup and the public fc_js.hp VM API. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include <ctype.h>
#include <time.h>
#include "fc_js_internal.hp"

/* ---- Number ------------------------------------------------------------ */

static fc_js_value native_number_ctor(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    (void)t;
    if (ac == 0u)
        return fcjs_num(0.0);
    return fcjs_num(fcjs_to_number(vm, arg_at(a, ac, 0u)));
}

static fc_js_value number_isnan(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    (void)t;
    return fcjs_bool(fcjs_is_number(arg_at(a, ac, 0)) && isnan(fcjs_num_of(arg_at(a, ac, 0))));
}
static fc_js_value number_isfinite(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fc_js_value v = arg_at(a, ac, 0);
    (void)t;
    if (!fcjs_is_number(v)) return fcjs_bool(0);
    return fcjs_bool(!isnan(fcjs_num_of(v)) && !isinf(fcjs_num_of(v)));
}
static fc_js_value number_isinteger(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fc_js_value v = arg_at(a, ac, 0);
    (void)t;
    if (!fcjs_is_number(v)) return fcjs_bool(0);
    {
        double d = fcjs_num_of(v);
        return fcjs_bool(!isnan(d) && !isinf(d) && d == floor(d));
    }
}

static fc_js_value number_tofixed(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    double d = this_num(vm, t);
    int digits = ac > 0u ? fcjs_to_int(vm, arg_at(a, ac, 0u)) : 0;
    char buf[128];
    if (digits < 0) digits = 0;
    if (digits > 20) digits = 20;
    if (isnan(d)) return fcjs_cstr(vm, "NaN");
    snprintf(buf, sizeof(buf), "%.*f", digits, d);
    return fcjs_cstr(vm, buf);
}

static fc_js_value number_tostring(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    double d = this_num(vm, t);
    int radix = (ac > 0u && !fcjs_is_undef(arg_at(a, ac, 0u))) ? fcjs_to_int(vm, arg_at(a, ac, 0u)) : 10;
    if (radix == 10) {
        char buf[64];
        fcjs_value_format_number(d, buf, sizeof(buf));
        return fcjs_cstr(vm, buf);
    }
    if (radix < 2 || radix > 36) {
        fcjs_range_error(vm, "toString() radix argument must be between 2 and 36");
        return fcjs_undef();
    }
    {
        int neg = d < 0.0;
        double v = fabs(d);
        uint64_t iv = (uint64_t)v;
        char rev[80];
        int n = 0;
        char out[84];
        int k = 0;
        static const char *digits = "0123456789abcdefghijklmnopqrstuvwxyz";
        if (isnan(d)) return fcjs_cstr(vm, "NaN");
        if (isinf(d)) return fcjs_cstr(vm, neg ? "-Infinity" : "Infinity");
        if (iv == 0u) rev[n++] = '0';
        while (iv > 0u && n < 78) {
            rev[n++] = digits[iv % (uint64_t)radix];
            iv /= (uint64_t)radix;
        }
        if (neg) out[k++] = '-';
        while (n > 0)
            out[k++] = rev[--n];
        out[k] = '\0';
        return fcjs_cstr(vm, out);
    }
}

static fc_js_value number_valueof(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    (void)a; (void)ac;
    return fcjs_num(this_num(vm, t));
}

/* ---- Object ------------------------------------------------------------ */

static fc_js_value native_object_ctor(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fc_js_value v = arg_at(a, ac, 0);
    if (fcjs_is_object_val(v))
        return v;
    return t;
}

static void collect_keys(fc_js_vm *vm, fc_js_value obj, fc_js_value arr) {
    fc_js_object *o = fcjs_obj_of(vm, obj);
    uint32_t i;
    if (o == (fc_js_object *)0)
        return;
    if (o->kind == JSO_ARRAY) {
        for (i = 0; i < o->length; i++) {
            char buf[24];
            snprintf(buf, sizeof(buf), "%u", i);
            fcjs_array_push(vm, arr, fcjs_cstr(vm, buf));
        }
    }
    for (i = 0; i < o->prop_count; i++) {
        if (o->props[i].name == 0u)
            continue;
        fcjs_array_push(vm, arr, fcjs_str_id(vm, o->props[i].name));
    }
}

static fc_js_value object_keys(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fc_js_value arr = fcjs_new_array(vm);
    (void)t;
    collect_keys(vm, arg_at(a, ac, 0), arr);
    return arr;
}

static fc_js_value object_values(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fc_js_value keys = object_keys(vm, t, a, ac);
    fc_js_value out = fcjs_new_array(vm);
    uint32_t i;
    for (i = 0; i < fcjs_array_length(vm, keys); i++) {
        fc_js_value k = fcjs_array_get(vm, keys, i);
        fcjs_array_push(vm, out, fcjs_get_prop(vm, arg_at(a, ac, 0), fcjs_to_string_id(vm, k)));
    }
    return out;
}

static fc_js_value object_entries(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fc_js_value keys = object_keys(vm, t, a, ac);
    fc_js_value out = fcjs_new_array(vm);
    uint32_t i;
    for (i = 0; i < fcjs_array_length(vm, keys); i++) {
        fc_js_value k = fcjs_array_get(vm, keys, i);
        fc_js_value pair = fcjs_new_array(vm);
        fcjs_array_push(vm, pair, k);
        fcjs_array_push(vm, pair, fcjs_get_prop(vm, arg_at(a, ac, 0), fcjs_to_string_id(vm, k)));
        fcjs_array_push(vm, out, pair);
    }
    return out;
}

static fc_js_value object_assign(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fc_js_value target = arg_at(a, ac, 0);
    uint32_t i;
    (void)t;
    if (!fcjs_is_object_val(target))
        return target;
    for (i = 1u; i < ac; i++) {
        fc_js_value src = a[i];
        fc_js_value keys;
        uint32_t k;
        if (fcjs_is_nullish(src))
            continue;
        keys = fcjs_new_array(vm);
        collect_keys(vm, src, keys);
        for (k = 0; k < fcjs_array_length(vm, keys); k++) {
            fc_js_value key = fcjs_array_get(vm, keys, k);
            uint32_t nid = fcjs_to_string_id(vm, key);
            fc_js_value val = fcjs_get_prop(vm, src, nid);
            fcjs_set_prop(vm, target, nid, val);
        }
    }
    return target;
}

static fc_js_value object_create(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fc_js_value protov = arg_at(a, ac, 0);
    uint32_t proto = fcjs_is_object_val(protov) ? fcjs_obj_id_of(protov) : 0u;
    uint32_t oid = fcjs_new_object_raw(vm, JSO_PLAIN, proto);
    (void)t;
    return fcjs_obj_val(oid);
}

static fc_js_value object_defineproperty(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fc_js_value obj = arg_at(a, ac, 0);
    uint32_t nid = prop_index_name(vm, arg_at(a, ac, 1));
    fc_js_value desc = arg_at(a, ac, 2);
    (void)t;
    if (!fcjs_is_object_val(obj))
        return obj;
    if (fcjs_is_object_val(desc)) {
        fc_js_value g = fcjs_get_prop_cstr(vm, desc, "get");
        fc_js_value s = fcjs_get_prop_cstr(vm, desc, "set");
        fc_js_value v = fcjs_get_prop_cstr(vm, desc, "value");
        if (!fcjs_is_undef(g))
            fcjs_def_getter(vm, fcjs_obj_id_of(obj), fcjs_str_data(vm, nid), g);
        if (!fcjs_is_undef(s))
            fcjs_def_setter(vm, fcjs_obj_id_of(obj), fcjs_str_data(vm, nid), s);
        if (!fcjs_is_undef(v) || fcjs_is_undef(g))
            fcjs_def_prop_id(vm, fcjs_obj_id_of(obj), nid, v);
    }
    return obj;
}

static fc_js_value object_getproto(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fc_js_object *o = fcjs_obj_of(vm, arg_at(a, ac, 0));
    (void)t;
    if (o == (fc_js_object *)0) return fcjs_null();
    if (o->proto == 0u) return fcjs_null();
    return fcjs_obj_val(o->proto);
}

static fc_js_value object_setproto(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fc_js_object *o = fcjs_obj_of(vm, arg_at(a, ac, 0));
    fc_js_value p = arg_at(a, ac, 1);
    (void)t;
    if (o != (fc_js_object *)0)
        o->proto = fcjs_is_object_val(p) ? fcjs_obj_id_of(p) : 0u;
    return arg_at(a, ac, 0);
}

static fc_js_value object_freeze(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    (void)vm; (void)t;
    return arg_at(a, ac, 0);
}

static fc_js_value object_is(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fc_js_value x = arg_at(a, ac, 0), y = arg_at(a, ac, 1);
    (void)t;
    if (fcjs_is_number(x) && fcjs_is_number(y)) {
        double dx = fcjs_num_of(x), dy = fcjs_num_of(y);
        if (isnan(dx) && isnan(dy)) return fcjs_bool(1);
        if (dx == 0.0 && dy == 0.0)
            return fcjs_bool(signbit(dx) == signbit(dy));
        return fcjs_bool(dx == dy);
    }
    return fcjs_bool(strict_eq(vm, x, y));
}

static fc_js_value object_getownnames(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fc_js_value arr = fcjs_new_array(vm);
    fc_js_object *o = fcjs_obj_of(vm, arg_at(a, ac, 0));
    uint32_t i;
    (void)t;
    if (o == (fc_js_object *)0) return arr;
    if (o->kind == JSO_ARRAY) {
        for (i = 0; i < o->length; i++) {
            char buf[24];
            snprintf(buf, sizeof(buf), "%u", i);
            fcjs_array_push(vm, arr, fcjs_cstr(vm, buf));
        }
        fcjs_array_push(vm, arr, fcjs_cstr(vm, "length"));
    }
    for (i = 0; i < o->prop_count; i++)
        fcjs_array_push(vm, arr, fcjs_str_id(vm, o->props[i].name));
    return arr;
}

static fc_js_value proto_hasownproperty(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    uint32_t nid = prop_index_name(vm, arg_at(a, ac, 0));
    fc_js_object *o = fcjs_obj_of(vm, t);
    uint32_t idx = 0u;
    if (o == (fc_js_object *)0) return fcjs_bool(0);
    if (o->kind == JSO_ARRAY) {
        const char *nm = fcjs_str_data(vm, nid);
        uint32_t nl = fcjs_str_len(vm, nid);
        if (strcmp(nm, "length") == 0) return fcjs_bool(1);
        if (fcjs_str_to_array_index(nm, nl, &idx) && idx < o->length)
            return fcjs_bool(1);
    }
    return fcjs_bool(fcjs_obj_has_own(vm, fcjs_obj_id_of(t), nid));
}

static fc_js_value proto_tostring(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    (void)a; (void)ac;
    if (fcjs_is_undef(t)) return fcjs_cstr(vm, "[object Undefined]");
    if (fcjs_is_null(t)) return fcjs_cstr(vm, "[object Null]");
    if (fcjs_is_array(vm, t)) return fcjs_cstr(vm, "[object Array]");
    if (fcjs_is_function(vm, t)) return fcjs_cstr(vm, "[object Function]");
    if (fcjs_is_string(t)) return fcjs_cstr(vm, "[object String]");
    if (fcjs_is_number(t)) return fcjs_cstr(vm, "[object Number]");
    if (fcjs_is_bool(t)) return fcjs_cstr(vm, "[object Boolean]");
    if (fcjs_obj_of(vm, t) != (fc_js_object *)0 && fcjs_obj_of(vm, t)->kind == JSO_DATE)
        return fcjs_cstr(vm, "[object Date]");
    if (fcjs_obj_of(vm, t) != (fc_js_object *)0 && fcjs_obj_of(vm, t)->kind == JSO_ERROR)
        return fcjs_cstr(vm, "[object Error]");
    return fcjs_cstr(vm, "[object Object]");
}

static fc_js_value proto_valueof(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    (void)vm; (void)a; (void)ac;
    return t;
}

static fc_js_value proto_isprototypeof(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fc_js_value v = arg_at(a, ac, 0);
    uint32_t target = fcjs_is_object_val(t) ? fcjs_obj_id_of(t) : 0u;
    uint32_t cur;
    int guard = 0;
    if (!fcjs_is_object_val(v) || target == 0u)
        return fcjs_bool(0);
    cur = fcjs_obj_id_of(v);
    while (cur != 0u && guard++ < 64) {
        fc_js_object *o = fcjs_obj_by_id(vm, cur);
        if (o == (fc_js_object *)0)
            break;
        if (o->proto == target)
            return fcjs_bool(1);
        cur = o->proto;
    }
    return fcjs_bool(0);
}

/* ---- Function.prototype ------------------------------------------------- */

static fc_js_value fn_call(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fc_js_value this_arg = arg_at(a, ac, 0);
    return fcjs_call(vm, t, this_arg, a != (fc_js_value *)0 ? a + 1 : (fc_js_value *)0,
                     ac > 0u ? ac - 1u : 0u);
}

static fc_js_value fn_apply(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fc_js_value this_arg = arg_at(a, ac, 0);
    fc_js_value arr = arg_at(a, ac, 1);
    fc_js_value args[32];
    uint32_t argc = 0u, i;
    fc_js_object *o = fcjs_obj_of(vm, arr);
    if (o != (fc_js_object *)0 && o->kind == JSO_ARRAY) {
        for (i = 0; i < o->length && argc < 32u; i++)
            args[argc++] = o->items[i];
    }
    return fcjs_call(vm, t, this_arg, args, argc);
}

static fc_js_value fn_bind(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    uint32_t oid = fcjs_new_object_raw(vm, JSO_BOUND, vm->proto_function);
    fc_js_object *o = fcjs_obj_by_id(vm, oid);
    fc_js_object *fno = fcjs_obj_of(vm, t);
    if (o == (fc_js_object *)0)
        return fcjs_undef();
    o->bound_fn = fcjs_obj_id_of(t);
    o->bound_this = arg_at(a, ac, 0);
    if (ac > 1u) {
        o->bound_argc = ac - 1u;
        o->bound_args = (fc_js_value *)fcjs_zone_get((uint32_t)(sizeof(fc_js_value) * o->bound_argc));
        if (o->bound_args != (fc_js_value *)0)
            memcpy(o->bound_args, a + 1, sizeof(fc_js_value) * o->bound_argc);
    }
    o->fn_name = fcjs_dupstr("bound");
    if (fno != (fc_js_object *)0 && fno->fn_name != (char *)0) {
        fcjs_zone_drop(o->fn_name);
        o->fn_name = fcjs_dupstr(fno->fn_name);
    }
    return fcjs_obj_val(oid);
}

static fc_js_value fn_tostring(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    (void)a; (void)ac;
    return fcjs_str_id(vm, fcjs_to_string_id(vm, t));
}

/* ---- JSON -------------------------------------------------------------- */

class JBuf {
    char *data;
    uint32_t len;
    uint32_t cap;
    int oom;

    JBuf(void) {
        this->data = (char *)0;
        this->len = 0u;
        this->cap = 0u;
        this->oom = 0;
    }

    void drop(void) {
        this->data = (char *)0;
        this->len = 0u;
        this->cap = 0u;
        this->oom = 0;
    }

    void put(const char *s, uint32_t n) {
        if (this->oom) return;
        if (this->len + n + 1u > this->cap) {
            uint32_t ncap = this->cap == 0u ? 64u : this->cap * 2u;
            char *nd;
            while (ncap < this->len + n + 1u) ncap *= 2u;
            nd = (char *)fcjs_zone_grow(this->data, ncap);
            if (nd == (char *)0) { this->oom = 1; return; }
            this->data = nd;
            this->cap = ncap;
        }
        memcpy(this->data + this->len, s, n);
        this->len += n;
        this->data[this->len] = '\0';
    }

    void puts(const char *s) { this->put(s, (uint32_t)strlen(s)); }
    void putc(char c) { this->put(&c, 1u); }
};

static void json_escape(JBuf *b, const char *s, uint32_t len) {
    uint32_t i;
    b->putc( '"');
    for (i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        switch (c) {
        case '"': b->puts( "\\\""); break;
        case '\\': b->puts( "\\\\"); break;
        case '\n': b->puts( "\\n"); break;
        case '\r': b->puts( "\\r"); break;
        case '\t': b->puts( "\\t"); break;
        case '\b': b->puts( "\\b"); break;
        case '\f': b->puts( "\\f"); break;
        default:
            if (c < 0x20u) {
                char tmp[8];
                snprintf(tmp, sizeof(tmp), "\\u%04x", (unsigned)c);
                b->puts( tmp);
            } else {
                b->putc( (char)c);
            }
        }
    }
    b->putc( '"');
}

static int json_stringify_value(fc_js_vm *vm, JBuf *b, fc_js_value v, int indent, int depth, uint32_t *stack, int slen);

static void json_indent(JBuf *b, int indent, int depth) {
    int i;
    b->putc( '\n');
    for (i = 0; i < indent * depth; i++)
        b->putc( ' ');
}

static int json_stringify_value(fc_js_vm *vm, JBuf *b, fc_js_value v, int indent, int depth, uint32_t *stack, int slen) {
    if (depth > 64) { b->oom = 1; return 0; }
    if (fcjs_is_undef(v) || fcjs_is_symbol(v))
        return 0;
    if (fcjs_is_null(v)) { b->puts( "null"); return 1; }
    if (fcjs_is_bool(v)) { b->puts( tag_is_true(v) ? "true" : "false"); return 1; }
    if (fcjs_is_number(v)) {
        double d = fcjs_num_of(v);
        char buf[64];
        if (isnan(d) || isinf(d)) { b->puts( "null"); return 1; }
        fcjs_value_format_number(d, buf, sizeof(buf));
        b->puts( buf);
        return 1;
    }
    if (fcjs_is_string(v)) {
        uint32_t sid = fcjs_str_id_of(v);
        json_escape(b, fcjs_str_data(vm, sid), fcjs_str_len(vm, sid));
        return 1;
    }
    if (fcjs_is_object_val(v)) {
        fc_js_object *o = fcjs_obj_of(vm, v);
        uint32_t oid = fcjs_obj_id_of(v);
        int i;
        if (o == (fc_js_object *)0)
            return 0;
        if (fcjs_is_function(vm, v))
            return 0;
        for (i = 0; i < slen; i++) {
            if (stack[i] == oid) { b->oom = 1; return 0; }
        }
        if (slen >= 64) { b->oom = 1; return 0; }
        stack[slen] = oid;
        slen++;
        if (o->kind == JSO_ARRAY) {
            uint32_t k;
            int first = 1;
            b->putc( '[');
            for (k = 0; k < o->length; k++) {
                JBuf tmp;
                fc_js_value e = o->items[k];
                int wrote;
                memset(&tmp, 0, sizeof(tmp));
                wrote = json_stringify_value(vm, &tmp, e, indent, depth + 1, stack, slen);
                if (b->oom) { fcjs_zone_drop(tmp.data); return 0; }
                if (!first) b->putc( ',');
                if (indent > 0) json_indent(b, indent, depth + 1);
                if (wrote && tmp.data != (char *)0)
                    b->put( tmp.data, tmp.len);
                else
                    b->puts( "null");
                fcjs_zone_drop(tmp.data);
                first = 0;
            }
            if (indent > 0 && !first) json_indent(b, indent, depth);
            b->putc( ']');
        } else {
            uint32_t k;
            int first = 1;
            b->putc( '{');
            for (k = 0; k < o->prop_count; k++) {
                fc_js_prop *p = &o->props[k];
                fc_js_value val = fcjs_get_prop(vm, v, p->name);
                JBuf tmp;
                int wrote;
                if (p->name == 0u) continue;
                memset(&tmp, 0, sizeof(tmp));
                wrote = json_stringify_value(vm, &tmp, val, indent, depth + 1, stack, slen);
                if (b->oom) { fcjs_zone_drop(tmp.data); return 0; }
                if (!wrote) { fcjs_zone_drop(tmp.data); continue; }
                if (!first) b->putc( ',');
                if (indent > 0) json_indent(b, indent, depth + 1);
                json_escape(b, fcjs_str_data(vm, p->name), fcjs_str_len(vm, p->name));
                b->putc( ':');
                if (indent > 0) b->putc( ' ');
                if (tmp.data != (char *)0)
                    b->put( tmp.data, tmp.len);
                fcjs_zone_drop(tmp.data);
                first = 0;
            }
            if (indent > 0 && !first) json_indent(b, indent, depth);
            b->putc( '}');
        }
        return 1;
    }
    return 0;
}

static fc_js_value native_json_stringify(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    JBuf b;
    fc_js_value v = arg_at(a, ac, 0);
    int indent = 0;
    uint32_t stack[64];
    int ok;
    (void)t;
    if (ac > 2u) {
        if (fcjs_is_number(arg_at(a, ac, 2u))) {
            indent = fcjs_to_int(vm, arg_at(a, ac, 2u));
            if (indent > 10) indent = 10;
            if (indent < 0) indent = 0;
        } else if (fcjs_is_string(arg_at(a, ac, 2u))) {
            indent = (int)fcjs_str_len(vm, fcjs_str_id_of(arg_at(a, ac, 2u)));
        }
    }
    memset(&b, 0, sizeof(b));
    ok = json_stringify_value(vm, &b, v, indent, 0, stack, 0);
    if (!ok || b.oom) {
        fcjs_zone_drop(b.data);
        return fcjs_undef();
    }
    {
        fc_js_value r = fcjs_str(vm, b.data != (char *)0 ? b.data : "", b.len);
        fcjs_zone_drop(b.data);
        return r;
    }
}

typedef struct jparse {
    fc_js_vm *vm;
    const char *s;
    uint32_t len;
    uint32_t pos;
    int err;
} jparse;

static void jp_ws(jparse *p) {
    while (p->pos < p->len) {
        char c = p->s[p->pos];
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') p->pos++;
        else break;
    }
}

static fc_js_value jp_value(jparse *p, int depth);

static fc_js_value jp_string(jparse *p) {
    JBuf b;
    memset(&b, 0, sizeof(b));
    if (p->pos >= p->len || p->s[p->pos] != '"') { p->err = 1; return fcjs_undef(); }
    p->pos++;
    while (p->pos < p->len) {
        unsigned char c = (unsigned char)p->s[p->pos++];
        if (c == '"') {
            fc_js_value r = fcjs_str(p->vm, b.data != (char *)0 ? b.data : "", b.len);
            fcjs_zone_drop(b.data);
            return r;
        }
        if (c == '\\') {
            if (p->pos >= p->len) break;
            c = (unsigned char)p->s[p->pos++];
            switch (c) {
            case 'n': b.putc( '\n'); break;
            case 't': b.putc( '\t'); break;
            case 'r': b.putc( '\r'); break;
            case 'b': b.putc( '\b'); break;
            case 'f': b.putc( '\f'); break;
            case '"': b.putc( '"'); break;
            case '\\': b.putc( '\\'); break;
            case '/': b.putc( '/'); break;
            case 'u': {
                uint32_t cp = 0;
                int i;
                if (p->pos + 3u >= p->len) { p->err = 1; break; }
                for (i = 0; i < 4; i++) {
                    unsigned char h = (unsigned char)p->s[p->pos++];
                    int v = -1;
                    if (h >= '0' && h <= '9') v = h - '0';
                    else if (h >= 'a' && h <= 'f') v = h - 'a' + 10;
                    else if (h >= 'A' && h <= 'F') v = h - 'A' + 10;
                    if (v < 0) { p->err = 1; break; }
                    cp = cp * 16u + (uint32_t)v;
                }
                if (!p->err) {
                    char tmp[4];
                    uint32_t n = fcjs_utf8_encode(cp, tmp);
                    b.put( tmp, n);
                }
                break;
            }
            default: p->err = 1; break;
            }
            if (p->err) break;
            continue;
        }
        b.putc( (char)c);
    }
    fcjs_zone_drop(b.data);
    p->err = 1;
    return fcjs_undef();
}

static fc_js_value jp_value(jparse *p, int depth) {
    if (depth > 64) { p->err = 1; return fcjs_undef(); }
    jp_ws(p);
    if (p->pos >= p->len) { p->err = 1; return fcjs_undef(); }
    {
        char c = p->s[p->pos];
        if (c == '"')
            return jp_string(p);
        if (c == '{') {
            fc_js_value obj = fcjs_new_object(p->vm);
            p->pos++;
            jp_ws(p);
            if (p->pos < p->len && p->s[p->pos] == '}') { p->pos++; return obj; }
            for (;;) {
                fc_js_value k;
                fc_js_value val;
                jp_ws(p);
                k = jp_string(p);
                if (p->err) return obj;
                jp_ws(p);
                if (p->pos >= p->len || p->s[p->pos] != ':') { p->err = 1; return obj; }
                p->pos++;
                val = jp_value(p, depth + 1);
                if (p->err) return obj;
                fcjs_def_prop_id(p->vm, fcjs_obj_id_of(obj), fcjs_to_string_id(p->vm, k), val);
                jp_ws(p);
                if (p->pos < p->len && p->s[p->pos] == ',') { p->pos++; continue; }
                if (p->pos < p->len && p->s[p->pos] == '}') { p->pos++; return obj; }
                p->err = 1;
                return obj;
            }
        }
        if (c == '[') {
            fc_js_value arr = fcjs_new_array(p->vm);
            p->pos++;
            jp_ws(p);
            if (p->pos < p->len && p->s[p->pos] == ']') { p->pos++; return arr; }
            for (;;) {
                fc_js_value v = jp_value(p, depth + 1);
                if (p->err) return arr;
                fcjs_array_push(p->vm, arr, v);
                jp_ws(p);
                if (p->pos < p->len && p->s[p->pos] == ',') { p->pos++; continue; }
                if (p->pos < p->len && p->s[p->pos] == ']') { p->pos++; return arr; }
                p->err = 1;
                return arr;
            }
        }
        if (c == 't' && p->pos + 3u < p->len && memcmp(p->s + p->pos, "true", 4) == 0) {
            p->pos += 4u; return fcjs_bool(1);
        }
        if (c == 'f' && p->pos + 4u < p->len && memcmp(p->s + p->pos, "false", 5) == 0) {
            p->pos += 5u; return fcjs_bool(0);
        }
        if (c == 'n' && p->pos + 3u < p->len && memcmp(p->s + p->pos, "null", 4) == 0) {
            p->pos += 4u; return fcjs_null();
        }
        if (c == '-' || (c >= '0' && c <= '9')) {
            char tmp[64];
            uint32_t n = 0u;
            char *end = tmp;
            double d;
            while (p->pos < p->len && n + 1u < sizeof(tmp)) {
                char ch = p->s[p->pos];
                if ((ch >= '0' && ch <= '9') || ch == '-' || ch == '+' || ch == '.' ||
                    ch == 'e' || ch == 'E') {
                    tmp[n++] = ch;
                    p->pos++;
                } else {
                    break;
                }
            }
            tmp[n] = '\0';
            d = strtod(tmp, &end);
            if (end == tmp || *end != '\0') { p->err = 1; return fcjs_undef(); }
            return fcjs_num(d);
        }
    }
    p->err = 1;
    return fcjs_undef();
}

fc_js_value fcjs_json_parse(fc_js_vm *vm, const char *src, uint32_t len) {
    jparse p;
    fc_js_value v;
    memset(&p, 0, sizeof(p));
    p.vm = vm;
    p.s = src;
    p.len = len;
    v = jp_value(&p, 0);
    if (!p.err) {
        jp_ws(&p);
        if (p.pos != p.len)
            p.err = 1;
    }
    if (p.err) {
        fcjs_syntax_error_msg(vm, "Unexpected token in JSON");
        return fcjs_undef();
    }
    return v;
}

static fc_js_value native_json_parse(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    uint32_t sid = fcjs_to_string_id(vm, arg_at(a, ac, 0));
    (void)t;
    return fcjs_json_parse(vm, fcjs_str_data(vm, sid), fcjs_str_len(vm, sid));
}

/* ---- Date -------------------------------------------------------------- */

/* Parse a leading YYYY-MM-DD date without relying on POSIX strptime. */
static int fc_parse_iso_date(const char *s, int *py, int *pm, int *pd) {
    int y = 0, m = 0, d = 0, n, digits;
    if (s == (const char *)0) return 0;
    for (digits = 0; digits < 4 && s[digits] >= '0' && s[digits] <= '9'; digits++)
        y = y * 10 + (s[digits] - '0');
    if (digits == 0) return 0;
    n = digits;
    if (s[n] != '-') return 0;
    n++;
    for (digits = 0; digits < 2 && s[n + digits] >= '0' && s[n + digits] <= '9'; digits++)
        m = m * 10 + (s[n + digits] - '0');
    if (digits == 0 || m < 1 || m > 12) return 0;
    n += digits;
    if (s[n] != '-') return 0;
    n++;
    for (digits = 0; digits < 2 && s[n + digits] >= '0' && s[n + digits] <= '9'; digits++)
        d = d * 10 + (s[n + digits] - '0');
    if (digits == 0 || d < 1 || d > 31) return 0;
    *py = y;
    *pm = m;
    *pd = d;
    return 1;
}

static fc_js_value native_date_ctor(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    uint32_t oid = fcjs_new_object_raw(vm, JSO_DATE, vm->proto_date);
    fc_js_object *o = fcjs_obj_by_id(vm, oid);
    double ms;
    (void)t;
    if (o == (fc_js_object *)0) return fcjs_undef();
    if (ac == 0u) {
        ms = (double)((long long)time((time_t *)0) * 1000LL);
    } else if (ac == 1u) {
        if (fcjs_is_string(arg_at(a, ac, 0u))) {
            struct tm tmv;
            int yy = 0, mm = 0, dd = 0;
            memset(&tmv, 0, sizeof(tmv));
            if (fc_parse_iso_date(fcjs_str_data(vm, fcjs_str_id_of(arg_at(a, ac, 0u))), &yy, &mm, &dd)) {
                time_t tt;
                tmv.tm_year = yy - 1900;
                tmv.tm_mon = mm - 1;
                tmv.tm_mday = dd;
                tt = timegm(&tmv);
                ms = (double)((long long)tt * 1000LL);
            } else {
                ms = NAN;
            }
        } else {
            ms = fcjs_to_number(vm, arg_at(a, ac, 0u));
        }
    } else {
        struct tm tmv;
        time_t tt;
        memset(&tmv, 0, sizeof(tmv));
        tmv.tm_year = fcjs_to_int(vm, arg_at(a, ac, 0u)) - 1900;
        tmv.tm_mon = fcjs_to_int(vm, arg_at(a, ac, 1u));
        tmv.tm_mday = ac > 2u ? fcjs_to_int(vm, arg_at(a, ac, 2u)) : 1;
        tmv.tm_hour = ac > 3u ? fcjs_to_int(vm, arg_at(a, ac, 3u)) : 0;
        tmv.tm_min = ac > 4u ? fcjs_to_int(vm, arg_at(a, ac, 4u)) : 0;
        tmv.tm_sec = ac > 5u ? fcjs_to_int(vm, arg_at(a, ac, 5u)) : 0;
        tt = timegm(&tmv);
        ms = (double)((long long)tt * 1000LL);
    }
    o->prim = fcjs_num(ms);
    return fcjs_obj_val(oid);
}

static fc_js_value date_now(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    (void)vm; (void)t; (void)a; (void)ac;
    return fcjs_num((double)((long long)time((time_t *)0) * 1000LL));
}

static fc_js_value date_gettime(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fc_js_object *o = fcjs_obj_of(vm, t);
    (void)a; (void)ac;
    if (o == (fc_js_object *)0) return fcjs_num(NAN);
    return fcjs_num(fcjs_num_of(o->prim));
}

static fc_js_value date_toiso(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fc_js_object *o = fcjs_obj_of(vm, t);
    long long ms;
    time_t tt;
    struct tm tmv;
    char buf[64];
    (void)a; (void)ac;
    if (o == (fc_js_object *)0) return fcjs_undef();
    ms = (long long)fcjs_num_of(o->prim);
    if (isnan(fcjs_num_of(o->prim))) return fcjs_undef();
    tt = (time_t)(ms / 1000LL);
    gmtime_r(&tt, &tmv);
    snprintf(buf, sizeof(buf), "%04d-%02d-%02dT%02d:%02d:%02d.%03dZ",
             tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday,
             tmv.tm_hour, tmv.tm_min, tmv.tm_sec, (int)(ms % 1000LL));
    return fcjs_cstr(vm, buf);
}

static fc_js_value date_tostring(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fc_js_object *o = fcjs_obj_of(vm, t);
    long long ms;
    time_t tt;
    struct tm tmv;
    char buf[80];
    (void)a; (void)ac;
    if (o == (fc_js_object *)0) return fcjs_cstr(vm, "Invalid Date");
    ms = (long long)fcjs_num_of(o->prim);
    if (isnan(fcjs_num_of(o->prim))) return fcjs_cstr(vm, "Invalid Date");
    tt = (time_t)(ms / 1000LL);
    gmtime_r(&tt, &tmv);
    snprintf(buf, sizeof(buf), "%04d-%02d-%02d %02d:%02d:%02d",
             tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday,
             tmv.tm_hour, tmv.tm_min, tmv.tm_sec);
    return fcjs_cstr(vm, buf);
}

static fc_js_value date_field(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac, int field) {
    fc_js_object *o = fcjs_obj_of(vm, t);
    long long ms;
    time_t tt;
    struct tm tmv;
    (void)a; (void)ac;
    if (o == (fc_js_object *)0 || isnan(fcjs_num_of(o->prim))) return fcjs_num(NAN);
    ms = (long long)fcjs_num_of(o->prim);
    tt = (time_t)(ms / 1000LL);
    gmtime_r(&tt, &tmv);
    switch (field) {
    case 0: return fcjs_num((double)(tmv.tm_year + 1900));
    case 1: return fcjs_num((double)tmv.tm_mon);
    case 2: return fcjs_num((double)tmv.tm_mday);
    case 3: return fcjs_num((double)tmv.tm_hour);
    case 4: return fcjs_num((double)tmv.tm_min);
    case 5: return fcjs_num((double)tmv.tm_sec);
    default: return fcjs_num((double)tmv.tm_wday);
    }
}

/* ---- Error constructors ------------------------------------------------ */

static fc_js_value error_ctor_impl(fc_js_vm *vm, uint32_t proto, const char *kind,
                                   fc_js_value *a, uint32_t ac) {
    uint32_t oid = fcjs_new_object_raw(vm, JSO_ERROR, proto);
    fc_js_object *o = fcjs_obj_by_id(vm, oid);
    uint32_t sid = ac > 0u ? fcjs_to_string_id(vm, arg_at(a, ac, 0u)) : fcjs_intern_cstr(vm, "");
    char buf[512];
    if (o == (fc_js_object *)0) return fcjs_undef();
    snprintf(buf, sizeof(buf), "%s%s%s", kind, fcjs_str_len(vm, sid) > 0u ? ": " : "",
             fcjs_str_data(vm, sid));
    o->err_msg = fcjs_dupstr(buf);
    fcjs_def_prop(vm, oid, "message", fcjs_str_id(vm, sid));
    fcjs_def_prop(vm, oid, "name", fcjs_cstr(vm, kind));
    return fcjs_obj_val(oid);
}

static fc_js_value native_error_ctor(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    (void)t;
    return error_ctor_impl(vm, vm->proto_error, "Error", a, ac);
}
static fc_js_value native_typeerror_ctor(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    (void)t;
    return error_ctor_impl(vm, vm->proto_type_error, "TypeError", a, ac);
}
static fc_js_value native_rangeerror_ctor(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    (void)t;
    return error_ctor_impl(vm, vm->proto_range_error, "RangeError", a, ac);
}

/* ---- console + global functions ---------------------------------------- */

static void console_write(fc_js_vm *vm, int level, const char *msg) {
    if (vm->has_hooks && vm->hooks.console_write != (void *)0) {
        vm->hooks.console_write(vm->hooks.ctx, vm, level, msg);
        return;
    }
    if (level == 0 && vm->host != (fc_js_host *)0 && vm->host->console_log != (void *)0) {
        vm->host->console_log(vm->host->ctx, msg);
        return;
    }
    fprintf(level == 0 ? stdout : stderr, "%s\n", msg);
}

static fc_js_value console_log_impl(fc_js_vm *vm, fc_js_value *a, uint32_t ac, int level) {
    uint32_t total = 0u;
    uint32_t i;
    char *buf;
    if (ac == 0u) {
        console_write(vm, level, "");
        return fcjs_undef();
    }
    for (i = 0; i < ac; i++) {
        total += 1u;
        if (i > 0u) total += 1u;
    }
    {
        uint32_t *sids = (uint32_t *)fcjs_zone_get0((uint32_t)(sizeof(uint32_t) * ac));
        if (sids == (uint32_t *)0) return fcjs_undef();
        for (i = 0; i < ac; i++) {
            sids[i] = fcjs_to_string_id(vm, a[i]);
            total += fcjs_str_len(vm, sids[i]);
        }
        buf = (char *)fcjs_zone_get(total);
        if (buf == (char *)0) { fcjs_zone_drop(sids); return fcjs_undef(); }
        total = 0u;
        for (i = 0; i < ac; i++) {
            const char *s = fcjs_str_data(vm, sids[i]);
            uint32_t sl = fcjs_str_len(vm, sids[i]);
            if (i > 0u) buf[total++] = ' ';
            memcpy(buf + total, s, sl);
            total += sl;
        }
        buf[total] = '\0';
        console_write(vm, level, buf);
        fcjs_zone_drop(buf);
        fcjs_zone_drop(sids);
    }
    return fcjs_undef();
}

static fc_js_value console_log(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    (void)t;
    return console_log_impl(vm, a, ac, 0);
}
static fc_js_value console_warn(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    (void)t;
    return console_log_impl(vm, a, ac, 1);
}
static fc_js_value console_error(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    (void)t;
    return console_log_impl(vm, a, ac, 2);
}

static fc_js_value global_string_fn(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    (void)t;
    return fcjs_str_id(vm, this_str_id(vm, arg_at(a, ac, 0)));
}

static fc_js_value global_boolean_fn(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    (void)t;
    return fcjs_bool(fcjs_truthy(vm, arg_at(a, ac, 0)));
}

static fc_js_value global_noop(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    (void)vm; (void)t; (void)a; (void)ac;
    return fcjs_undef();
}

static fc_js_value global_settimeout(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    (void)t;
    /* No event loop in this thread: run the callback immediately when given. */
    if (ac > 0u && fcjs_is_function(vm, arg_at(a, ac, 0u))) {
        fc_js_value fargs[8];
        uint32_t n = 0u, i;
        for (i = 2u; i < ac && n < 8u; i++)
            fargs[n++] = a[i];
        fcjs_call(vm, arg_at(a, ac, 0u), fcjs_undef(), fargs, n);
    }
    return fcjs_num(0.0);
}

static fc_js_value global_encodeuricomponent(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    uint32_t sid = fcjs_to_string_id(vm, arg_at(a, ac, 0));
    const char *s = fcjs_str_data(vm, sid);
    uint32_t len = fcjs_str_len(vm, sid);
    uint32_t i;
    JBuf b;
    char hex[4];
    (void)t;
    memset(&b, 0, sizeof(b));
    for (i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '!' || c == '~' || c == '*' ||
            c == '\'' || c == '(' || c == ')') {
            b.putc( (char)c);
        } else {
            snprintf(hex, sizeof(hex), "%%%02X", (unsigned)c);
            b.put( hex, 3u);
        }
    }
    {
        fc_js_value r = fcjs_str(vm, b.data != (char *)0 ? b.data : "", b.len);
        fcjs_zone_drop(b.data);
        return r;
    }
}

static fc_js_value global_decodeuricomponent(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    uint32_t sid = fcjs_to_string_id(vm, arg_at(a, ac, 0));
    const char *s = fcjs_str_data(vm, sid);
    uint32_t len = fcjs_str_len(vm, sid);
    uint32_t i;
    JBuf b;
    (void)t;
    memset(&b, 0, sizeof(b));
    for (i = 0; i < len; i++) {
        if (s[i] == '%' && i + 2u < len) {
            int v = 0;
            int k;
            for (k = 1; k <= 2; k++) {
                unsigned char h = (unsigned char)s[i + (uint32_t)k];
                int hh = -1;
                if (h >= '0' && h <= '9') hh = h - '0';
                else if (h >= 'a' && h <= 'f') hh = h - 'a' + 10;
                else if (h >= 'A' && h <= 'F') hh = h - 'A' + 10;
                if (hh < 0) break;
                v = v * 16 + hh;
            }
            if (v > 0) {
                b.putc( (char)(unsigned char)v);
                i += 2u;
                continue;
            }
        }
        b.putc( s[i]);
    }
    {
        fc_js_value r = fcjs_str(vm, b.data != (char *)0 ? b.data : "", b.len);
        fcjs_zone_drop(b.data);
        return r;
    }
}

static fc_js_value global_symbol_fn(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    uint32_t sid = fcjs_to_string_id(vm, arg_at(a, ac, 0));
    const char *d = fcjs_str_data(vm, sid);
    uint32_t dl = fcjs_str_len(vm, sid);
    char buf[128];
    uint32_t id;
    (void)t;
    vm->sym_counter++;
    snprintf(buf, sizeof(buf), "@@sym#%u#", (unsigned)vm->sym_counter);
    {
        uint32_t bl = (uint32_t)strlen(buf);
        if (dl > 60u) dl = 60u;
        memcpy(buf + bl, d, dl);
        buf[bl + dl] = '\0';
        id = fcjs_intern_cstr(vm, buf);
    }
    return FCJS_TAG_SYMBOL | (fc_js_value)id;
}

static fc_js_value ev_prevent_default(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fc_js_value cancel = fcjs_get_prop_cstr(vm, t, "cancelable");
    (void)a; (void)ac;
    if (fcjs_is_undef(cancel) || fcjs_truthy(vm, cancel))
        fcjs_set_prop_cstr(vm, t, "defaultPrevented", fcjs_bool(1));
    return fcjs_undef();
}

static fc_js_value ev_stop_propagation(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    (void)a; (void)ac;
    fcjs_set_prop_cstr(vm, t, "__stopped", fcjs_bool(1));
    return fcjs_undef();
}

static fc_js_value global_event_fn(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fc_js_value ev = fcjs_new_object(vm);
    uint32_t oid = fcjs_obj_id_of(ev);
    fcjs_def_prop(vm, oid, "preventDefault", fcjs_new_native(vm, "preventDefault", ev_prevent_default));
    fcjs_def_prop(vm, oid, "stopPropagation", fcjs_new_native(vm, "stopPropagation", ev_stop_propagation));
    fcjs_def_prop(vm, oid, "stopImmediatePropagation", fcjs_new_native(vm, "stopImmediatePropagation", ev_stop_propagation));
    fcjs_def_prop(vm, oid, "type", arg_at(a, ac, 0));
    {
        fc_js_value opts = arg_at(a, ac, 1);
        fc_js_value b = fcjs_get_prop_cstr(vm, opts, "bubbles");
        fc_js_value c = fcjs_get_prop_cstr(vm, opts, "cancelable");
        fcjs_def_prop(vm, oid, "bubbles", fcjs_bool(fcjs_truthy(vm, b)));
        fcjs_def_prop(vm, oid, "cancelable", fcjs_bool(fcjs_truthy(vm, c)));
    }
    fcjs_def_prop(vm, oid, "defaultPrevented", fcjs_bool(0));
    (void)t;
    return ev;
}

/* ---- init -------------------------------------------------------------- */

static fc_js_value new_ctor(fc_js_vm *vm, const char *name, fc_js_native_fn fn, uint32_t proto) {
    fc_js_value c = fcjs_new_native(vm, name, fn);
    fc_js_object *co = fcjs_obj_of(vm, c);
    if (co != (fc_js_object *)0 && proto != 0u) {
        fcjs_def_prop(vm, fcjs_obj_id_of(c), "prototype", fcjs_obj_val(proto));
        fcjs_def_prop(vm, proto, "constructor", c);
    }
    return c;
}

void fcjs_init_builtins(fc_js_vm *vm) {
    fc_js_value c;
    uint32_t g;
    fc_js_value console_obj, math_obj, json_obj;

    /* Object.prototype */
    def_method(vm, vm->proto_object, "hasOwnProperty", proto_hasownproperty);
    def_method(vm, vm->proto_object, "toString", proto_tostring);
    def_method(vm, vm->proto_object, "valueOf", proto_valueof);
    def_method(vm, vm->proto_object, "isPrototypeOf", proto_isprototypeof);

    /* Function.prototype */
    def_method(vm, vm->proto_function, "call", fn_call);
    def_method(vm, vm->proto_function, "apply", fn_apply);
    def_method(vm, vm->proto_function, "bind", fn_bind);
    def_method(vm, vm->proto_function, "toString", fn_tostring);

    /* Object constructor */
    c = new_ctor(vm, "Object", native_object_ctor, vm->proto_object);
    vm->ctor_object = fcjs_obj_id_of(c);
    fcjs_def_prop(vm, vm->ctor_object, "keys", fcjs_new_native(vm, "keys", object_keys));
    fcjs_def_prop(vm, vm->ctor_object, "values", fcjs_new_native(vm, "values", object_values));
    fcjs_def_prop(vm, vm->ctor_object, "entries", fcjs_new_native(vm, "entries", object_entries));
    fcjs_def_prop(vm, vm->ctor_object, "assign", fcjs_new_native(vm, "assign", object_assign));
    fcjs_def_prop(vm, vm->ctor_object, "create", fcjs_new_native(vm, "create", object_create));
    fcjs_def_prop(vm, vm->ctor_object, "defineProperty", fcjs_new_native(vm, "defineProperty", object_defineproperty));
    fcjs_def_prop(vm, vm->ctor_object, "getPrototypeOf", fcjs_new_native(vm, "getPrototypeOf", object_getproto));
    fcjs_def_prop(vm, vm->ctor_object, "setPrototypeOf", fcjs_new_native(vm, "setPrototypeOf", object_setproto));
    fcjs_def_prop(vm, vm->ctor_object, "freeze", fcjs_new_native(vm, "freeze", object_freeze));
    fcjs_def_prop(vm, vm->ctor_object, "is", fcjs_new_native(vm, "is", object_is));
    fcjs_def_prop(vm, vm->ctor_object, "getOwnPropertyNames", fcjs_new_native(vm, "getOwnPropertyNames", object_getownnames));

    /* Array */
    def_method(vm, vm->proto_array, "push", array_push);
    def_method(vm, vm->proto_array, "pop", array_pop);
    def_method(vm, vm->proto_array, "shift", array_shift);
    def_method(vm, vm->proto_array, "unshift", array_unshift);
    def_method(vm, vm->proto_array, "join", array_join);
    def_method(vm, vm->proto_array, "slice", array_slice);
    def_method(vm, vm->proto_array, "splice", array_splice);
    def_method(vm, vm->proto_array, "concat", array_concat);
    def_method(vm, vm->proto_array, "indexOf", array_indexof);
    def_method(vm, vm->proto_array, "lastIndexOf", array_lastindexof);
    def_method(vm, vm->proto_array, "includes", array_includes);
    def_method(vm, vm->proto_array, "forEach", array_foreach);
    def_method(vm, vm->proto_array, "map", array_map);
    def_method(vm, vm->proto_array, "filter", array_filter);
    def_method(vm, vm->proto_array, "reduce", array_reduce);
    def_method(vm, vm->proto_array, "reduceRight", array_reduceright);
    def_method(vm, vm->proto_array, "some", array_some);
    def_method(vm, vm->proto_array, "every", array_every);
    def_method(vm, vm->proto_array, "find", array_find);
    def_method(vm, vm->proto_array, "findIndex", array_findindex);
    def_method(vm, vm->proto_array, "reverse", array_reverse);
    def_method(vm, vm->proto_array, "sort", array_sort);
    def_method(vm, vm->proto_array, "fill", array_fill);
    def_method(vm, vm->proto_array, "flat", array_flat);
    def_method(vm, vm->proto_array, "at", array_at);
    def_method(vm, vm->proto_array, "toString", array_tostring);

    c = new_ctor(vm, "Array", native_array_ctor, vm->proto_array);
    vm->ctor_array = fcjs_obj_id_of(c);
    fcjs_def_prop(vm, vm->ctor_array, "isArray", fcjs_new_native(vm, "isArray", array_isarray));
    fcjs_def_prop(vm, vm->ctor_array, "from", fcjs_new_native(vm, "from", array_from));
    fcjs_def_prop(vm, vm->ctor_array, "of", fcjs_new_native(vm, "of", array_of));

    /* String */
    def_method(vm, vm->proto_string, "charAt", str_charat);
    def_method(vm, vm->proto_string, "charCodeAt", str_charcodeat);
    def_method(vm, vm->proto_string, "codePointAt", str_codepointat);
    def_method(vm, vm->proto_string, "indexOf", str_indexof);
    def_method(vm, vm->proto_string, "lastIndexOf", str_lastindexof);
    def_method(vm, vm->proto_string, "includes", str_includes);
    def_method(vm, vm->proto_string, "startsWith", str_startswith);
    def_method(vm, vm->proto_string, "endsWith", str_endswith);
    def_method(vm, vm->proto_string, "slice", str_slice);
    def_method(vm, vm->proto_string, "substring", str_substring);
    def_method(vm, vm->proto_string, "substr", str_substr);
    def_method(vm, vm->proto_string, "split", str_split);
    def_method(vm, vm->proto_string, "replace", str_replace);
    def_method(vm, vm->proto_string, "replaceAll", str_replaceall);
    def_method(vm, vm->proto_string, "toUpperCase", str_toupper);
    def_method(vm, vm->proto_string, "toLowerCase", str_tolower);
    def_method(vm, vm->proto_string, "trim", str_trim);
    def_method(vm, vm->proto_string, "trimStart", str_trimstart);
    def_method(vm, vm->proto_string, "trimEnd", str_trimend);
    def_method(vm, vm->proto_string, "repeat", str_repeat);
    def_method(vm, vm->proto_string, "padStart", str_padstart);
    def_method(vm, vm->proto_string, "padEnd", str_padend);
    def_method(vm, vm->proto_string, "concat", str_concat);
    def_method(vm, vm->proto_string, "at", str_at);
    def_method(vm, vm->proto_string, "match", fcjs_str_match);
    def_method(vm, vm->proto_string, "search", fcjs_str_search);
    def_method(vm, vm->proto_string, "toString", str_tostring);
    def_method(vm, vm->proto_string, "valueOf", str_tostring);

    c = new_ctor(vm, "String", native_string_ctor, vm->proto_string);
    vm->ctor_string = fcjs_obj_id_of(c);
    fcjs_def_prop(vm, vm->ctor_string, "fromCharCode", fcjs_new_native(vm, "fromCharCode", str_fromcharcode));

    /* Number */
    def_method(vm, vm->proto_number, "toFixed", number_tofixed);
    def_method(vm, vm->proto_number, "toString", number_tostring);
    def_method(vm, vm->proto_number, "valueOf", number_valueof);
    c = new_ctor(vm, "Number", native_number_ctor, vm->proto_number);
    vm->ctor_number = fcjs_obj_id_of(c);
    fcjs_def_prop(vm, vm->ctor_number, "isNaN", fcjs_new_native(vm, "isNaN", number_isnan));
    fcjs_def_prop(vm, vm->ctor_number, "isFinite", fcjs_new_native(vm, "isFinite", number_isfinite));
    fcjs_def_prop(vm, vm->ctor_number, "isInteger", fcjs_new_native(vm, "isInteger", number_isinteger));
    fcjs_def_prop(vm, vm->ctor_number, "parseFloat", fcjs_new_native(vm, "parseFloat", native_parsefloat));
    fcjs_def_prop(vm, vm->ctor_number, "parseInt", fcjs_new_native(vm, "parseInt", native_parseint));

    c = new_ctor(vm, "Boolean", global_boolean_fn, vm->proto_boolean);
    vm->ctor_boolean = fcjs_obj_id_of(c);
    def_method(vm, vm->proto_boolean, "toString", str_tostring);
    def_method(vm, vm->proto_boolean, "valueOf", proto_valueof);

    c = new_ctor(vm, "Function", global_noop, vm->proto_function);
    vm->ctor_function = fcjs_obj_id_of(c);

    /* Errors */
    c = new_ctor(vm, "Error", native_error_ctor, vm->proto_error);
    vm->ctor_error = fcjs_obj_id_of(c);
    def_method(vm, vm->proto_error, "toString", proto_tostring);
    fcjs_def_prop(vm, vm->proto_error, "name", fcjs_cstr(vm, "Error"));
    c = new_ctor(vm, "TypeError", native_typeerror_ctor, vm->proto_type_error);
    vm->ctor_type_error = fcjs_obj_id_of(c);
    fcjs_def_prop(vm, vm->proto_type_error, "name", fcjs_cstr(vm, "TypeError"));
    c = new_ctor(vm, "RangeError", native_rangeerror_ctor, vm->proto_range_error);
    vm->ctor_range_error = fcjs_obj_id_of(c);
    fcjs_def_prop(vm, vm->proto_range_error, "name", fcjs_cstr(vm, "RangeError"));

    /* Date */
    def_method(vm, vm->proto_date, "getTime", date_gettime);
    def_method(vm, vm->proto_date, "valueOf", date_gettime);
    def_method(vm, vm->proto_date, "toISOString", date_toiso);
    def_method(vm, vm->proto_date, "toJSON", date_toiso);
    def_method(vm, vm->proto_date, "toString", date_tostring);
    c = new_ctor(vm, "Date", native_date_ctor, vm->proto_date);
    vm->ctor_date = fcjs_obj_id_of(c);
    fcjs_def_prop(vm, vm->ctor_date, "now", fcjs_new_native(vm, "now", date_now));

    /* RegExp */
    fcjs_init_regexp(vm);

    /* Math */
    math_obj = fcjs_new_object(vm);
    fcjs_def_prop(vm, fcjs_obj_id_of(math_obj), "PI", fcjs_num(3.14159265358979323846));
    fcjs_def_prop(vm, fcjs_obj_id_of(math_obj), "E", fcjs_num(2.71828182845904523536));
    fcjs_def_prop(vm, fcjs_obj_id_of(math_obj), "LN2", fcjs_num(0.69314718055994530942));
    fcjs_def_prop(vm, fcjs_obj_id_of(math_obj), "LN10", fcjs_num(2.30258509299404568402));
    fcjs_def_prop(vm, fcjs_obj_id_of(math_obj), "SQRT2", fcjs_num(1.41421356237309504880));
    fcjs_def_prop(vm, fcjs_obj_id_of(math_obj), "abs", fcjs_new_native(vm, "abs", math_abs));
    fcjs_def_prop(vm, fcjs_obj_id_of(math_obj), "floor", fcjs_new_native(vm, "floor", math_floor));
    fcjs_def_prop(vm, fcjs_obj_id_of(math_obj), "ceil", fcjs_new_native(vm, "ceil", math_ceil));
    fcjs_def_prop(vm, fcjs_obj_id_of(math_obj), "round", fcjs_new_native(vm, "round", math_round));
    fcjs_def_prop(vm, fcjs_obj_id_of(math_obj), "trunc", fcjs_new_native(vm, "trunc", math_trunc));
    fcjs_def_prop(vm, fcjs_obj_id_of(math_obj), "sqrt", fcjs_new_native(vm, "sqrt", math_sqrt));
    fcjs_def_prop(vm, fcjs_obj_id_of(math_obj), "pow", fcjs_new_native(vm, "pow", math_pow));
    fcjs_def_prop(vm, fcjs_obj_id_of(math_obj), "min", fcjs_new_native(vm, "min", math_min));
    fcjs_def_prop(vm, fcjs_obj_id_of(math_obj), "max", fcjs_new_native(vm, "max", math_max));
    fcjs_def_prop(vm, fcjs_obj_id_of(math_obj), "random", fcjs_new_native(vm, "random", math_random));
    fcjs_def_prop(vm, fcjs_obj_id_of(math_obj), "sin", fcjs_new_native(vm, "sin", math_sin));
    fcjs_def_prop(vm, fcjs_obj_id_of(math_obj), "cos", fcjs_new_native(vm, "cos", math_cos));
    fcjs_def_prop(vm, fcjs_obj_id_of(math_obj), "tan", fcjs_new_native(vm, "tan", math_tan));
    fcjs_def_prop(vm, fcjs_obj_id_of(math_obj), "atan", fcjs_new_native(vm, "atan", math_atan));
    fcjs_def_prop(vm, fcjs_obj_id_of(math_obj), "atan2", fcjs_new_native(vm, "atan2", math_atan2));
    fcjs_def_prop(vm, fcjs_obj_id_of(math_obj), "log", fcjs_new_native(vm, "log", math_log));
    fcjs_def_prop(vm, fcjs_obj_id_of(math_obj), "log2", fcjs_new_native(vm, "log2", math_log2));
    fcjs_def_prop(vm, fcjs_obj_id_of(math_obj), "log10", fcjs_new_native(vm, "log10", math_log10));
    fcjs_def_prop(vm, fcjs_obj_id_of(math_obj), "exp", fcjs_new_native(vm, "exp", math_exp));
    fcjs_def_prop(vm, fcjs_obj_id_of(math_obj), "sign", fcjs_new_native(vm, "sign", math_sign));

    /* JSON */
    json_obj = fcjs_new_object(vm);
    fcjs_def_prop(vm, fcjs_obj_id_of(json_obj), "parse", fcjs_new_native(vm, "parse", native_json_parse));
    fcjs_def_prop(vm, fcjs_obj_id_of(json_obj), "stringify", fcjs_new_native(vm, "stringify", native_json_stringify));

    /* console */
    console_obj = fcjs_new_object(vm);
    fcjs_def_prop(vm, fcjs_obj_id_of(console_obj), "log", fcjs_new_native(vm, "log", console_log));
    fcjs_def_prop(vm, fcjs_obj_id_of(console_obj), "info", fcjs_new_native(vm, "info", console_log));
    fcjs_def_prop(vm, fcjs_obj_id_of(console_obj), "debug", fcjs_new_native(vm, "debug", console_log));
    fcjs_def_prop(vm, fcjs_obj_id_of(console_obj), "warn", fcjs_new_native(vm, "warn", console_warn));
    fcjs_def_prop(vm, fcjs_obj_id_of(console_obj), "error", fcjs_new_native(vm, "error", console_error));

    /* globals */
    fcjs_global_set(vm, "Object", fcjs_obj_val(vm->ctor_object));
    fcjs_global_set(vm, "Array", fcjs_obj_val(vm->ctor_array));
    fcjs_global_set(vm, "String", fcjs_obj_val(vm->ctor_string));
    fcjs_global_set(vm, "Number", fcjs_obj_val(vm->ctor_number));
    fcjs_global_set(vm, "Boolean", fcjs_obj_val(vm->ctor_boolean));
    fcjs_global_set(vm, "Function", fcjs_obj_val(vm->ctor_function));
    fcjs_global_set(vm, "Error", fcjs_obj_val(vm->ctor_error));
    fcjs_global_set(vm, "TypeError", fcjs_obj_val(vm->ctor_type_error));
    fcjs_global_set(vm, "RangeError", fcjs_obj_val(vm->ctor_range_error));
    fcjs_global_set(vm, "Date", fcjs_obj_val(vm->ctor_date));
    fcjs_global_set(vm, "Math", math_obj);
    fcjs_global_set(vm, "JSON", json_obj);
    fcjs_global_set(vm, "console", console_obj);
    fcjs_global_set(vm, "globalThis", fcjs_obj_val(vm->global_obj));
    fcjs_global_set(vm, "parseInt", fcjs_new_native(vm, "parseInt", native_parseint));
    fcjs_global_set(vm, "parseFloat", fcjs_new_native(vm, "parseFloat", native_parsefloat));
    fcjs_global_set(vm, "isNaN", fcjs_new_native(vm, "isNaN", native_isnan));
    fcjs_global_set(vm, "isFinite", fcjs_new_native(vm, "isFinite", native_isfinite));
    fcjs_global_set(vm, "encodeURIComponent", fcjs_new_native(vm, "encodeURIComponent", global_encodeuricomponent));
    fcjs_global_set(vm, "decodeURIComponent", fcjs_new_native(vm, "decodeURIComponent", global_decodeuricomponent));
    fcjs_global_set(vm, "setTimeout", fcjs_new_native(vm, "setTimeout", global_settimeout));
    fcjs_init_promise(vm);
    {
        fc_js_value sym_fn = fcjs_new_native(vm, "Symbol", global_symbol_fn);
        fc_js_value iter_sym = FCJS_TAG_SYMBOL | (fc_js_value)fcjs_intern_cstr(vm, "@@iterator");
        fcjs_def_prop(vm, fcjs_obj_id_of(sym_fn), "iterator", iter_sym);
        vm->symbol_iterator = iter_sym;
        fcjs_global_set(vm, "Symbol", sym_fn);
        {
            fc_js_value ev = fcjs_new_native(vm, "Event", global_event_fn);
            fcjs_global_set(vm, "Event", ev);
        }
    }
    (void)g;
}

/* ---- VM lifecycle + public contract ------------------------------------ */

void fcjs_set_host_hooks(fc_js_vm *vm, const fc_js_host_hooks *hooks) {
    if (vm == (fc_js_vm *)0)
        return;
    if (hooks == (const fc_js_host_hooks *)0) {
        memset(&vm->hooks, 0, sizeof(vm->hooks));
        vm->has_hooks = 0;
        return;
    }
    vm->hooks = *hooks;
    vm->has_hooks = 1;
}

fc_js_vm *fc_js_vm_new(fc_js_host *host) {
    fc_js_vm *vm = (fc_js_vm *)fcjs_zone_get0((uint32_t)sizeof(fc_js_vm));
    fc_js_string *empty;
    uint32_t dummy = 0;
    if (vm == (fc_js_vm *)0)
        return (fc_js_vm *)0;
    vm->host = host;
    vm->rng_state = 0x9E3779B97F4A7C15ull;
    vm->cur_this = fcjs_undef();
    vm->exc_value = fcjs_undef();
    vm->ctrl_value = fcjs_undef();

    /* string 0 = "" */
    vm->strings = (fc_js_string **)fcjs_zone_get0((uint32_t)(8u * sizeof(fc_js_string *)));
    vm->string_cap = 8u;
    empty = (fc_js_string *)fcjs_zone_get0((uint32_t)sizeof(fc_js_string));
    if (vm->strings == (fc_js_string **)0 || empty == (fc_js_string *)0) {
        fcjs_zone_drop(vm->strings);
        fcjs_zone_drop(empty);
        fcjs_zone_drop(vm);
        return (fc_js_vm *)0;
    }
    empty->data = (char *)fcjs_zone_get0(1u);
    empty->len = 0u;
    empty->hash = 1u;
    vm->strings[0] = empty;
    vm->string_count = 1u;
    {
        /* build the empty-string bucket table */
        vm->str_bucket_cap = 256u;
        vm->str_buckets = (uint32_t *)fcjs_zone_get0((uint32_t)(256u * sizeof(uint32_t)));
    }
    (void)dummy;

    vm->objects = (fc_js_object **)fcjs_zone_get0((uint32_t)(64u * sizeof(fc_js_object *)));
    vm->obj_cap = 64u;
    vm->obj_count = 0u;
    /* reserve object index 0 */
    vm->objects[0] = (fc_js_object *)0;
    vm->obj_count = 1u;

    vm->proto_object = fcjs_new_object_raw(vm, JSO_PLAIN, 0u);
    vm->proto_function = fcjs_new_object_raw(vm, JSO_PLAIN, vm->proto_object);
    vm->proto_array = fcjs_new_object_raw(vm, JSO_PLAIN, vm->proto_object);
    vm->proto_string = fcjs_new_object_raw(vm, JSO_PLAIN, vm->proto_object);
    vm->proto_number = fcjs_new_object_raw(vm, JSO_PLAIN, vm->proto_object);
    vm->proto_boolean = fcjs_new_object_raw(vm, JSO_PLAIN, vm->proto_object);
    vm->proto_error = fcjs_new_object_raw(vm, JSO_PLAIN, vm->proto_object);
    vm->proto_type_error = fcjs_new_object_raw(vm, JSO_PLAIN, vm->proto_error);
    vm->proto_range_error = fcjs_new_object_raw(vm, JSO_PLAIN, vm->proto_error);
    vm->proto_date = fcjs_new_object_raw(vm, JSO_PLAIN, vm->proto_object);
    vm->proto_regexp = fcjs_new_object_raw(vm, JSO_PLAIN, vm->proto_object);
    vm->global_obj = fcjs_new_object_raw(vm, JSO_PLAIN, vm->proto_object);
    vm->global_env = fcjs_env_new(vm, (fc_js_env *)0, 1);
    fcjs_init_builtins(vm);
    return vm;
}

void fc_js_vm_drop(fc_js_vm *vm) {
    uint32_t i;
    if (vm == (fc_js_vm *)0)
        return;
    for (i = 0; i < vm->string_count; i++) {
        if (vm->strings[i] != (fc_js_string *)0) {
            fcjs_zone_drop(vm->strings[i]->data);
            fcjs_zone_drop(vm->strings[i]);
        }
    }
    fcjs_zone_drop(vm->strings);
    fcjs_zone_drop(vm->str_buckets);
    for (i = 0; i < vm->obj_count; i++) {
        fc_js_object *o = vm->objects[i];
        if (o == (fc_js_object *)0)
            continue;
        if (o->kind == JSO_REGEXP)
            fcjs_regexp_drop_obj(o);
        fcjs_zone_drop(o->props);
        fcjs_zone_drop(o->items);
        fcjs_zone_drop(o->fn_name);
        fcjs_zone_drop(o->err_msg);
        fcjs_zone_drop(o->bound_args);
        fcjs_zone_drop(o);
    }
    fcjs_zone_drop(vm->objects);
    if (vm->global_env != (fc_js_env *)0)
        fcjs_env_drop(vm->global_env);
    if (vm->arenas != (fc_js_arena **)0) {
        uint32_t ai;
        for (ai = 0; ai < vm->arena_count; ai++) {
            if (vm->arenas[ai] != (fc_js_arena *)0) {
                fcjs_arena_drop(vm->arenas[ai]);
                fcjs_zone_drop(vm->arenas[ai]);
            }
        }
        fcjs_zone_drop(vm->arenas);
    }
    if (vm->coro_table != (void **)0)
        fcjs_zone_drop(vm->coro_table);
    fcjs_timers_drop(vm);
    fcjs_zone_drop(vm);
}

void fcjs_vm_keep_arena(fc_js_vm *vm, fc_js_arena *a) {
    if (vm == (fc_js_vm *)0 || a == (fc_js_arena *)0)
        return;
    if (vm->arena_count >= vm->arena_cap) {
        uint32_t ncap = vm->arena_cap == 0u ? 16u : vm->arena_cap * 2u;
        fc_js_arena **na = (fc_js_arena **)fcjs_zone_grow(vm->arenas, ncap * (uint32_t)sizeof(fc_js_arena *));
        if (na == (fc_js_arena **)0)
            return;
        vm->arenas = na;
        vm->arena_cap = ncap;
    }
    vm->arenas[vm->arena_count++] = a;
}

int fc_js_eval(fc_js_vm *vm, const char *source, uint32_t len, const char *filename,
               fc_js_value *out_result) {
    fc_js_arena *arena;
    fc_js_node *program = (fc_js_node *)0;
    char err[256];
    fc_js_value result;
    if (vm == (fc_js_vm *)0 || source == (const char *)0)
        return -1;
    arena = (fc_js_arena *)fcjs_zone_get0((uint32_t)sizeof(fc_js_arena));
    if (arena == (fc_js_arena *)0)
        return -1;
    fcjs_arena_init(arena);
    vm->filename = filename;
    vm->cur_line = 1;
    program = fcjs_parse(vm, source, len, arena, err, sizeof(err));
    if (program == (fc_js_node *)0) {
        fprintf(stderr, "SyntaxError: %s%s%s\n", err,
                filename != (const char *)0 ? " in " : "",
                filename != (const char *)0 ? filename : "");
        fcjs_arena_drop(arena);
        fcjs_zone_drop(arena);
        if (out_result != (fc_js_value *)0)
            *out_result = fcjs_undef();
        return 1;
    }
    fcjs_vm_keep_arena(vm, arena);
    vm->has_exc = 0;
    vm->ctrl = CTRL_NONE;
    result = fcjs_eval_program(vm, program, vm->global_env);
    if (vm->has_exc) {
        uint32_t sid = fcjs_to_string_id(vm, vm->exc_value);
        fprintf(stderr, "Uncaught %s", fcjs_str_data(vm, sid));
        if (filename != (const char *)0)
            fprintf(stderr, " at %s:%d", filename, vm->cur_line > 0 ? vm->cur_line : 1);
        else
            fprintf(stderr, " (line %d)", vm->cur_line > 0 ? vm->cur_line : 1);
        fprintf(stderr, "\n");
        vm->has_exc = 0;
        vm->exc_value = fcjs_undef();
        vm->ctrl = CTRL_NONE;
        if (out_result != (fc_js_value *)0)
            *out_result = fcjs_undef();
        return 1;
    }
    if (out_result != (fc_js_value *)0)
        *out_result = result;
    return 0;
}

int fc_js_drain(fc_js_vm *vm, int64_t deadline_ms) {
    if (vm == (fc_js_vm *)0)
        return 0;
    fcjs_drain_impl(vm, deadline_ms);
    return 0;
}

/* UTF-8 encode helper shared with the lexer and JSON parser. */
uint32_t fcjs_utf8_encode(uint32_t cp, char *out) {
    unsigned char *dst = (unsigned char *)out;
    if (cp < 0x80u) {
        dst[0] = (unsigned char)cp;
        return 1u;
    }
    if (cp < 0x800u) {
        dst[0] = (unsigned char)(0xC0u | (cp >> 6));
        dst[1] = (unsigned char)(0x80u | (cp & 0x3Fu));
        return 2u;
    }
    if (cp < 0x10000u) {
        dst[0] = (unsigned char)(0xE0u | (cp >> 12));
        dst[1] = (unsigned char)(0x80u | ((cp >> 6) & 0x3Fu));
        dst[2] = (unsigned char)(0x80u | (cp & 0x3Fu));
        return 3u;
    }
    dst[0] = (unsigned char)(0xF0u | (cp >> 18));
    dst[1] = (unsigned char)(0x80u | ((cp >> 12) & 0x3Fu));
    dst[2] = (unsigned char)(0x80u | ((cp >> 6) & 0x3Fu));
    dst[3] = (unsigned char)(0x80u | (cp & 0x3Fu));
    return 4u;
}

fc_js_value fcjs_string_from_value(fc_js_vm *vm, fc_js_value v) {
    return fcjs_str_id(vm, fcjs_to_string_id(vm, v));
}

/* ---- self-test --------------------------------------------------------- */

int fc_js_selftest(void) {
    fc_js_vm *vm = fc_js_vm_new((fc_js_host *)0);
    fc_js_value out = fcjs_undef();
    int rc;
    const char *probe = "var a = [1,2,3].map(function (x) { return x * 2; }); var s = a.join('-');";
    if (vm == (fc_js_vm *)0) {
        fprintf(stderr, "  fc_js          FAIL (vm init)\n");
        return 1;
    }
    rc = fc_js_eval(vm, probe, (uint32_t)strlen(probe), "selftest", &out);
    fc_js_vm_drop(vm);
    if (rc != 0) {
        fprintf(stderr, "  fc_js          FAIL (eval)\n");
        return 1;
    }
    fprintf(stderr, "  fc_js          PASS\n");
    return 0;
}
