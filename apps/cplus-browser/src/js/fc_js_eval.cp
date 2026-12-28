/* fc_js_eval.cp — tree-walking interpreter for the cplus-browser JS engine.
 *
 * Evaluates the AST built by fc_js_parse.cp: closures, `this`, prototype
 * lookups (delegated to fc_js_value.cp), control flow, try/catch/finally,
 * switch, for-in/of and the full set of unary/binary/logical operators.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include "fc_js_internal.hp"

/* ---- exceptions -------------------------------------------------------- */

void fcjs_throw(fc_js_vm *vm, fc_js_value v) {
    if (!vm->has_exc) {
        vm->has_exc = 1;
        vm->exc_value = v;
    }
}

int fcjs_exc_pending(fc_js_vm *vm) { return vm->has_exc; }

static fc_js_value make_error_obj(fc_js_vm *vm, uint32_t proto_id, const char *kind, const char *msg) {
    uint32_t oid = fcjs_new_object_raw(vm, JSO_ERROR, proto_id);
    fc_js_object *o = fcjs_obj_by_id(vm, oid);
    char buf[512];
    if (o == (fc_js_object *)0)
        return fcjs_undef();
    snprintf(buf, sizeof(buf), "%s: %s", kind != (const char *)0 ? kind : "Error",
             msg != (const char *)0 ? msg : "");
    o->err_msg = fcjs_dupstr(buf);
    fcjs_def_prop(vm, oid, "message", fcjs_cstr(vm, msg != (const char *)0 ? msg : ""));
    return fcjs_obj_val(oid);
}

void fcjs_throw_error(fc_js_vm *vm, uint32_t proto_id, const char *kind, const char *msg) {
    fcjs_throw(vm, make_error_obj(vm, proto_id, kind, msg));
}

void fcjs_type_error(fc_js_vm *vm, const char *msg) {
    fcjs_throw_error(vm, vm->proto_type_error != 0u ? vm->proto_type_error : vm->proto_error, "TypeError", msg);
}

void fcjs_range_error(fc_js_vm *vm, const char *msg) {
    fcjs_throw_error(vm, vm->proto_range_error != 0u ? vm->proto_range_error : vm->proto_error, "RangeError", msg);
}

void fcjs_ref_error(fc_js_vm *vm, const char *msg) {
    fcjs_throw_error(vm, vm->proto_error, "ReferenceError", msg);
}

void fcjs_syntax_error_msg(fc_js_vm *vm, const char *msg) {
    fcjs_throw_error(vm, vm->proto_error, "SyntaxError", msg);
}

void fc_js_throw_type_error(fc_js_vm *vm, const char *msg) {
    fcjs_type_error(vm, msg);
}

/* ---- function objects -------------------------------------------------- */

static fc_js_value make_function(fc_js_vm *vm, fc_js_node *node, fc_js_env *env, fc_js_value this_val) {
    uint32_t oid = fcjs_new_object_raw(vm, JSO_FUNCTION, vm->proto_function);
    fc_js_object *o = fcjs_obj_by_id(vm, oid);
    if (o == (fc_js_object *)0)
        return fcjs_undef();
    o->fn_node = node;
    o->closure = env;
    if (env != (fc_js_env *)0)
        fcjs_env_retain(env);
    if (node->name != (char *)0)
        o->fn_name = fcjs_dupstr(node->name);
    if (node->flags & 1) {
        o->has_bound_this = 1;
        o->bound_this = this_val;
    } else {
        uint32_t probe = fcjs_new_object_raw(vm, JSO_PLAIN, vm->proto_object);
        fc_js_value pv = fcjs_obj_val(probe);
        fcjs_def_prop(vm, probe, "constructor", fcjs_obj_val(oid));
        fcjs_def_prop(vm, oid, "prototype", pv);
    }
    if (node->name != (char *)0)
        fcjs_def_prop(vm, oid, "name", fcjs_cstr(vm, node->name));
    fcjs_def_prop(vm, oid, "length", fcjs_num((double)node->param_count));
    return fcjs_obj_val(oid);
}

/* ---- hoisting ---------------------------------------------------------- */

static void hoist_pattern(fc_js_vm *vm, fc_js_env *env, fc_js_node *pat);

static void hoist_stmt(fc_js_vm *vm, fc_js_env *env, fc_js_node *s, fc_js_value this_val) {
    uint32_t i;
    if (s == (fc_js_node *)0)
        return;
    switch (s->kind) {
    case ND_FUNC:
        if (s->flags & 4) {
            fc_js_value f = make_function(vm, s, env, this_val);
            if (s->name != (char *)0)
                fcjs_env_define(vm, env, fcjs_intern_cstr(vm, s->name), f, 0);
        }
        return;
    case ND_VAR:
        if (s->flags == 0) {
            for (i = 0; i < s->list.count; i++) {
                fc_js_node *d = s->list.items[i];
                if (d != (fc_js_node *)0 && d->a != (fc_js_node *)0) {
                    if (d->a->kind == ND_IDENT) {
                        uint32_t nid = fcjs_intern(vm, d->a->str, d->a->slen);
                        fc_js_value tmp = fcjs_undef();
                        if (!fcjs_env_lookup(env, nid, &tmp))
                            fcjs_env_define(vm, env, nid, fcjs_undef(), 0);
                    } else {
                        hoist_pattern(vm, env, d->a);
                    }
                }
            }
        }
        return;
    case ND_BLOCK:
        for (i = 0; i < s->list.count; i++)
            hoist_stmt(vm, env, s->list.items[i], this_val);
        return;
    case ND_IF:
        hoist_stmt(vm, env, s->b, this_val);
        hoist_stmt(vm, env, s->c, this_val);
        return;
    case ND_WHILE:
    case ND_DO:
    case ND_FORIN:
        hoist_stmt(vm, env, s->d != (fc_js_node *)0 ? s->d : s->b, this_val);
        if (s->kind == ND_FORIN)
            hoist_stmt(vm, env, s->d, this_val);
        return;
    case ND_FOR:
        hoist_stmt(vm, env, s->a, this_val);
        hoist_stmt(vm, env, s->d, this_val);
        return;
    case ND_TRY:
        hoist_stmt(vm, env, s->a, this_val);
        hoist_stmt(vm, env, s->c, this_val);
        hoist_stmt(vm, env, s->d, this_val);
        return;
    case ND_SWITCH:
        for (i = 0; i < s->list.count; i++) {
            fc_js_node *c = s->list.items[i];
            uint32_t j;
            if (c == (fc_js_node *)0)
                continue;
            for (j = 0; j < c->list.count; j++)
                hoist_stmt(vm, env, c->list.items[j], this_val);
        }
        return;
    case ND_LABEL:
        hoist_stmt(vm, env, s->a, this_val);
        return;
    default:
        return;
    }
}

static void hoist_block(fc_js_vm *vm, fc_js_env *env, fc_js_node *list_owner, fc_js_value this_val) {
    uint32_t i;
    if (list_owner == (fc_js_node *)0)
        return;
    for (i = 0; i < list_owner->list.count; i++)
        hoist_stmt(vm, env, list_owner->list.items[i], this_val);
}

/* ---- helpers ----------------------------------------------------------- */

static fc_js_env *func_env_of(fc_js_env *env) {
    fc_js_env *cur = env;
    while (cur != (fc_js_env *)0) {
        if (cur->is_function)
            return cur;
        cur = cur->parent;
    }
    return env;
}

static uint32_t prop_name_id(fc_js_vm *vm, fc_js_value key) {
    if (fcjs_is_symbol(key))
        return fcjs_str_id_of(key);
    if (fcjs_is_number(key)) {
        char buf[48];
        fcjs_value_format_number(fcjs_num_of(key), buf, sizeof(buf));
        return fcjs_intern_cstr(vm, buf);
    }
    return fcjs_to_string_id(vm, key);
}

static fc_js_value typeof_string(fc_js_vm *vm, fc_js_value v) {
    if (fcjs_is_undef(v)) return fcjs_cstr(vm, "undefined");
    if (fcjs_is_null(v)) return fcjs_cstr(vm, "object");
    if (fcjs_is_bool(v)) return fcjs_cstr(vm, "boolean");
    if (fcjs_is_number(v)) return fcjs_cstr(vm, "number");
    if (fcjs_is_string(v)) return fcjs_cstr(vm, "string");
    if (fcjs_is_symbol(v)) return fcjs_cstr(vm, "symbol");
    if (fcjs_is_function(vm, v)) return fcjs_cstr(vm, "function");
    return fcjs_cstr(vm, "object");
}

static fc_js_value binary_apply(fc_js_vm *vm, int op, fc_js_value l, fc_js_value r);
static fc_js_value construct_value(fc_js_vm *vm, fc_js_value ctor, fc_js_value *args, uint32_t argc);

static fc_js_env *push_env(fc_js_vm *vm, fc_js_env *parent, int is_function) {
    return fcjs_env_new(vm, parent, is_function);
}

static int loose_equal(fc_js_vm *vm, fc_js_value l, fc_js_value r) {
    if (fcjs_is_nullish(l) && fcjs_is_nullish(r))
        return 1;
    if (fcjs_is_nullish(l) || fcjs_is_nullish(r))
        return 0;
    if (fcjs_is_string(l) && fcjs_is_string(r))
        return fcjs_str_id_of(l) == fcjs_str_id_of(r);
    if (fcjs_is_bool(l))
        return loose_equal(vm, fcjs_num(fcjs_truthy(vm, l) ? 1.0 : 0.0), r);
    if (fcjs_is_bool(r))
        return loose_equal(vm, l, fcjs_num(fcjs_truthy(vm, r) ? 1.0 : 0.0));
    if ((fcjs_is_number(l) || fcjs_is_string(l)) && (fcjs_is_number(r) || fcjs_is_string(r)))
        return fcjs_to_number(vm, l) == fcjs_to_number(vm, r);
    if (fcjs_is_object_val(l) && !fcjs_is_object_val(r)) {
        uint32_t sid = fcjs_to_string_id(vm, l);
        return loose_equal(vm, fcjs_str_id(vm, sid), r);
    }
    if (!fcjs_is_object_val(l) && fcjs_is_object_val(r)) {
        uint32_t sid = fcjs_to_string_id(vm, r);
        return loose_equal(vm, l, fcjs_str_id(vm, sid));
    }
    return l == r;
}

static fc_js_value string_concat(fc_js_vm *vm, fc_js_value l, fc_js_value r) {
    uint32_t ls = fcjs_to_string_id(vm, l);
    uint32_t rs = fcjs_to_string_id(vm, r);
    uint32_t llen = fcjs_str_len(vm, ls);
    uint32_t rlen = fcjs_str_len(vm, rs);
    const char *ld = fcjs_str_data(vm, ls);
    const char *rd = fcjs_str_data(vm, rs);
    char *buf = (char *)malloc((size_t)llen + rlen + 1u);
    fc_js_value out;
    if (buf == (char *)0)
        return fcjs_undef();
    memcpy(buf, ld, llen);
    memcpy(buf + llen, rd, rlen);
    buf[llen + rlen] = '\0';
    out = fcjs_str(vm, buf, llen + rlen);
    free(buf);
    return out;
}

static fc_js_value binary_apply(fc_js_vm *vm, int op, fc_js_value l, fc_js_value r) {
    switch (op) {
    case OP_ADD:
        if (fcjs_is_string(l) || fcjs_is_string(r))
            return string_concat(vm, l, r);
        if (fcjs_is_object_val(l) || fcjs_is_object_val(r)) {
            fc_js_object *lo = fcjs_obj_of(vm, l);
            fc_js_object *ro = fcjs_obj_of(vm, r);
            if ((lo != (fc_js_object *)0 && (lo->kind == JSO_ARRAY || lo->kind == JSO_DATE)) ||
                (ro != (fc_js_object *)0 && (ro->kind == JSO_ARRAY || ro->kind == JSO_DATE)))
                return string_concat(vm, l, r);
        }
        return fcjs_num(fcjs_to_number(vm, l) + fcjs_to_number(vm, r));
    case OP_SUB:
        return fcjs_num(fcjs_to_number(vm, l) - fcjs_to_number(vm, r));
    case OP_MUL:
        return fcjs_num(fcjs_to_number(vm, l) * fcjs_to_number(vm, r));
    case OP_DIV:
        return fcjs_num(fcjs_to_number(vm, l) / fcjs_to_number(vm, r));
    case OP_MOD:
        return fcjs_num(fmod(fcjs_to_number(vm, l), fcjs_to_number(vm, r)));
    case OP_POW: {
        double a = fcjs_to_number(vm, l);
        double b = fcjs_to_number(vm, r);
        return fcjs_num(pow(a, b));
    }
    case OP_LT:
        if (fcjs_is_string(l) && fcjs_is_string(r)) {
            uint32_t ls = fcjs_str_id_of(l), rs = fcjs_str_id_of(r);
            int c = strcmp(fcjs_str_data(vm, ls), fcjs_str_data(vm, rs));
            return fcjs_bool(c < 0);
        }
        return fcjs_bool(fcjs_to_number(vm, l) < fcjs_to_number(vm, r));
    case OP_GT:
        if (fcjs_is_string(l) && fcjs_is_string(r)) {
            uint32_t ls = fcjs_str_id_of(l), rs = fcjs_str_id_of(r);
            int c = strcmp(fcjs_str_data(vm, ls), fcjs_str_data(vm, rs));
            return fcjs_bool(c > 0);
        }
        return fcjs_bool(fcjs_to_number(vm, l) > fcjs_to_number(vm, r));
    case OP_LE:
        if (fcjs_is_string(l) && fcjs_is_string(r)) {
            uint32_t ls = fcjs_str_id_of(l), rs = fcjs_str_id_of(r);
            int c = strcmp(fcjs_str_data(vm, ls), fcjs_str_data(vm, rs));
            return fcjs_bool(c <= 0);
        }
        return fcjs_bool(fcjs_to_number(vm, l) <= fcjs_to_number(vm, r));
    case OP_GE:
        if (fcjs_is_string(l) && fcjs_is_string(r)) {
            uint32_t ls = fcjs_str_id_of(l), rs = fcjs_str_id_of(r);
            int c = strcmp(fcjs_str_data(vm, ls), fcjs_str_data(vm, rs));
            return fcjs_bool(c >= 0);
        }
        return fcjs_bool(fcjs_to_number(vm, l) >= fcjs_to_number(vm, r));
    case OP_EQ:
        return fcjs_bool(loose_equal(vm, l, r));
    case OP_NE:
        return fcjs_bool(!loose_equal(vm, l, r));
    case OP_SEQ:
        if (fcjs_is_number(l) && fcjs_is_number(r))
            return fcjs_bool(fcjs_num_of(l) == fcjs_num_of(r));
        if (fcjs_is_string(l) && fcjs_is_string(r))
            return fcjs_bool(fcjs_str_id_of(l) == fcjs_str_id_of(r));
        if (fcjs_is_bool(l) && fcjs_is_bool(r))
            return fcjs_bool(l == r);
        return fcjs_bool(l == r);
    case OP_SNE:
        if (fcjs_is_number(l) && fcjs_is_number(r))
            return fcjs_bool(fcjs_num_of(l) != fcjs_num_of(r));
        if (fcjs_is_string(l) && fcjs_is_string(r))
            return fcjs_bool(fcjs_str_id_of(l) != fcjs_str_id_of(r));
        if (fcjs_is_bool(l) && fcjs_is_bool(r))
            return fcjs_bool(l != r);
        return fcjs_bool(l != r);
    case OP_BIT_AND:
        return fcjs_num((double)(fcjs_to_int32(vm, l) & fcjs_to_int32(vm, r)));
    case OP_BIT_OR:
        return fcjs_num((double)(fcjs_to_int32(vm, l) | fcjs_to_int32(vm, r)));
    case OP_BIT_XOR:
        return fcjs_num((double)(fcjs_to_int32(vm, l) ^ fcjs_to_int32(vm, r)));
    case OP_SHL:
        return fcjs_num((double)(fcjs_to_int32(vm, l) << (fcjs_to_int32(vm, r) & 31)));
    case OP_SHR:
        return fcjs_num((double)(fcjs_to_int32(vm, l) >> (fcjs_to_int32(vm, r) & 31)));
    case OP_USHR: {
        uint32_t u = (uint32_t)fcjs_to_int32(vm, l);
        uint32_t sh = (uint32_t)fcjs_to_int32(vm, r) & 31u;
        return fcjs_num((double)(u >> sh));
    }
    case OP_IN: {
        uint32_t nid = prop_name_id(vm, l);
        fc_js_object *o;
        if (!fcjs_is_object_val(r)) {
            fcjs_type_error(vm, "Cannot use 'in' operator on a non-object");
            return fcjs_undef();
        }
        o = fcjs_obj_of(vm, r);
        if (o != (fc_js_object *)0 && o->kind == JSO_ARRAY) {
            uint32_t idx = 0u;
            if (fcjs_str_to_array_index(fcjs_str_data(vm, nid), fcjs_str_len(vm, nid), &idx) &&
                idx < o->length)
                return fcjs_bool(1);
            if (strcmp(fcjs_str_data(vm, nid), "length") == 0)
                return fcjs_bool(1);
        }
        while (o != (fc_js_object *)0) {
            if (fcjs_obj_has_own(vm, fcjs_obj_id_of(r), nid))
                return fcjs_bool(1);
            if (o->proto == 0u)
                break;
            r = fcjs_obj_val(o->proto);
            o = fcjs_obj_by_id(vm, o->proto);
        }
        return fcjs_bool(0);
    }
    case OP_INSTANCEOF: {
        fc_js_object *ro;
        uint32_t cur;
        int guard = 0;
        if (!fcjs_is_object_val(l) || !fcjs_is_object_val(r))
            return fcjs_bool(0);
        ro = fcjs_obj_of(vm, r);
        if (ro == (fc_js_object *)0 || !fcjs_is_function(vm, r)) {
            fcjs_type_error(vm, "Right-hand side of 'instanceof' is not callable");
            return fcjs_undef();
        }
        {
            fc_js_value protov = fcjs_get_prop_cstr(vm, r, "prototype");
            uint32_t proto_id = fcjs_is_object_val(protov) ? fcjs_obj_id_of(protov) : 0u;
            cur = fcjs_obj_id_of(l);
            while (cur != 0u && guard++ < 64) {
                fc_js_object *o = fcjs_obj_by_id(vm, cur);
                if (o == (fc_js_object *)0)
                    break;
                if (o->proto == proto_id && proto_id != 0u)
                    return fcjs_bool(1);
                cur = o->proto;
            }
        }
        return fcjs_bool(0);
    }
    default:
        return fcjs_undef();
    }
}


/* ---- destructuring helpers -------------------------------------------- */

static void bind_pattern_define(fc_js_vm *vm, fc_js_env *env, fc_js_value this_val,
                                fc_js_node *pat, fc_js_value val, int is_const);

static fc_js_value pattern_item_value(fc_js_vm *vm, fc_js_value container, uint32_t idx) {
    fc_js_object *o = fcjs_obj_of(vm, container);
    if (o != (fc_js_object *)0 && o->kind == JSO_ARRAY)
        return idx < o->length ? o->items[idx] : fcjs_undef();
    if (fcjs_is_string(container)) {
        fc_js_string *s = fcjs_string_at(vm, fcjs_str_id_of(container));
        if (s != (fc_js_string *)0 && idx < s->len)
            return fcjs_str(vm, s->data + idx, 1u);
        return fcjs_undef();
    }
    if (o != (fc_js_object *)0) {
        char buf[24];
        snprintf(buf, sizeof(buf), "%u", idx);
        return fcjs_get_prop(vm, container, fcjs_intern_cstr(vm, buf));
    }
    return fcjs_undef();
}

static fc_js_value pattern_array_of(fc_js_vm *vm, fc_js_value val) {
    fc_js_object *o = fcjs_obj_of(vm, val);
    fc_js_value sym;
    fc_js_value iter;
    fc_js_value arr;
    int guard = 0;
    if (fcjs_is_string(val))
        return val;
    if (o != (fc_js_object *)0 && o->kind == JSO_ARRAY)
        return val;
    if (o == (fc_js_object *)0)
        return val;
    sym = fcjs_get_prop(vm, val, fcjs_intern_cstr(vm, "@@iterator"));
    if (vm->has_exc || !fcjs_is_function(vm, sym))
        return val;
    iter = fcjs_call(vm, sym, val, (fc_js_value *)0, 0u);
    if (vm->has_exc)
        return val;
    arr = fcjs_new_array(vm);
    while (guard++ < 4096) {
        fc_js_value nextfn = fcjs_get_prop_cstr(vm, iter, "next");
        fc_js_value res;
        fc_js_value done;
        if (!fcjs_is_function(vm, nextfn))
            break;
        res = fcjs_call(vm, nextfn, iter, (fc_js_value *)0, 0u);
        if (vm->has_exc)
            break;
        done = fcjs_get_prop_cstr(vm, res, "done");
        if (vm->has_exc || fcjs_truthy(vm, done))
            break;
        fcjs_array_push(vm, arr, fcjs_get_prop_cstr(vm, res, "value"));
    }
    return arr;
}

static void bind_pattern_define(fc_js_vm *vm, fc_js_env *env, fc_js_value this_val,
                                fc_js_node *pat, fc_js_value val, int is_const) {
    if (pat == (fc_js_node *)0)
        return;
    if (pat->kind == ND_IDENT) {
        if (pat->str != (char *)0)
            fcjs_env_define(vm, env, fcjs_intern(vm, pat->str, pat->slen), val, is_const);
        return;
    }
    if (pat->kind == ND_ASSIGN) {
        if (fcjs_is_undef(val)) {
            val = fcjs_eval_expr(vm, env, this_val, pat->b);
            if (vm->has_exc) return;
        }
        bind_pattern_define(vm, env, this_val, pat->a, val, is_const);
        return;
    }
    if (pat->kind == ND_ARRAY) {
        uint32_t i, idx = 0u;
        val = pattern_array_of(vm, val);
        if (vm->has_exc) return;
        for (i = 0; i < pat->list.count; i++) {
            fc_js_node *el = pat->list.items[i];
            if (el == (fc_js_node *)0)
                continue;
            if (el->kind == ND_SPREAD) {
                fc_js_value rest = fcjs_new_array(vm);
                while (idx < 4096u) {
                    fc_js_value v = pattern_item_value(vm, val, idx);
                    if (fcjs_is_undef(v)) break;
                    fcjs_array_push(vm, rest, v);
                    idx++;
                }
                bind_pattern_define(vm, env, this_val, el->a, rest, is_const);
                return;
            }
            if (el->kind == ND_UNDEFINED) {
                idx++;
                continue;
            }
            bind_pattern_define(vm, env, this_val, el, pattern_item_value(vm, val, idx), is_const);
            idx++;
        }
        return;
    }
    if (pat->kind == ND_OBJECT) {
        uint32_t i, j;
        for (i = 0; i < pat->list.count; i++) {
            fc_js_node *prop = pat->list.items[i];
            uint32_t nid;
            fc_js_value pv;
            if (prop == (fc_js_node *)0)
                continue;
            if (prop->flags & 8) {
                fc_js_value rest = fcjs_new_object(vm);
                fc_js_object *vo = fcjs_obj_of(vm, val);
                if (vo != (fc_js_object *)0) {
                    for (j = 0; j < vo->prop_count; j++) {
                        uint32_t nm = vo->props[j].name;
                        int skip = 0;
                        uint32_t k;
                        for (k = 0; k < i; k++) {
                            fc_js_node *ep = pat->list.items[k];
                            if (ep != (fc_js_node *)0 && !(ep->flags & 1) && ep->str != (char *)0 &&
                                fcjs_intern(vm, ep->str, ep->slen) == nm)
                                skip = 1;
                        }
                        if (!skip)
                            fcjs_def_prop_id(vm, fcjs_obj_id_of(rest), nm, vo->props[j].value);
                    }
                }
                bind_pattern_define(vm, env, this_val, prop->b, rest, is_const);
                continue;
            }
            if (prop->flags & 1) {
                fc_js_value key = fcjs_eval_expr(vm, env, this_val, prop->a);
                if (vm->has_exc) return;
                nid = prop_name_id(vm, key);
            } else {
                nid = fcjs_intern(vm, prop->str, prop->slen);
            }
            pv = fcjs_get_prop(vm, val, nid);
            if (vm->has_exc) return;
            bind_pattern_define(vm, env, this_val, prop->b, pv, is_const);
        }
        return;
    }
}

static fc_js_value assign_target(fc_js_vm *vm, fc_js_env *env, fc_js_value this_val,
                                 fc_js_node *target, fc_js_value val);

static void bind_pattern_assign(fc_js_vm *vm, fc_js_env *env, fc_js_value this_val,
                                fc_js_node *pat, fc_js_value val) {
    if (pat == (fc_js_node *)0)
        return;
    if (pat->kind == ND_IDENT) {
        fcjs_env_assign(vm, env, fcjs_intern(vm, pat->str, pat->slen), val);
        return;
    }
    if (pat->kind == ND_MEMBER) {
        assign_target(vm, env, this_val, pat, val);
        return;
    }
    if (pat->kind == ND_ASSIGN) {
        if (fcjs_is_undef(val)) {
            val = fcjs_eval_expr(vm, env, this_val, pat->b);
            if (vm->has_exc) return;
        }
        bind_pattern_assign(vm, env, this_val, pat->a, val);
        return;
    }
    if (pat->kind == ND_ARRAY) {
        uint32_t i, idx = 0u;
        val = pattern_array_of(vm, val);
        if (vm->has_exc) return;
        for (i = 0; i < pat->list.count; i++) {
            fc_js_node *el = pat->list.items[i];
            if (el == (fc_js_node *)0) continue;
            if (el->kind == ND_SPREAD) {
                fc_js_value rest = fcjs_new_array(vm);
                while (idx < 4096u) {
                    fc_js_value v = pattern_item_value(vm, val, idx);
                    if (fcjs_is_undef(v)) break;
                    fcjs_array_push(vm, rest, v);
                    idx++;
                }
                bind_pattern_assign(vm, env, this_val, el->a, rest);
                return;
            }
            if (el->kind == ND_UNDEFINED) { idx++; continue; }
            bind_pattern_assign(vm, env, this_val, el, pattern_item_value(vm, val, idx));
            idx++;
        }
        return;
    }
    if (pat->kind == ND_OBJECT) {
        uint32_t i;
        for (i = 0; i < pat->list.count; i++) {
            fc_js_node *prop = pat->list.items[i];
            uint32_t nid;
            fc_js_value pv;
            if (prop == (fc_js_node *)0) continue;
            if (prop->flags & 1) {
                fc_js_value key = fcjs_eval_expr(vm, env, this_val, prop->a);
                if (vm->has_exc) return;
                nid = prop_name_id(vm, key);
            } else {
                nid = fcjs_intern(vm, prop->str, prop->slen);
            }
            pv = fcjs_get_prop(vm, val, nid);
            bind_pattern_assign(vm, env, this_val, prop->b, pv);
        }
    }
}

static void hoist_pattern(fc_js_vm *vm, fc_js_env *env, fc_js_node *pat) {
    uint32_t i;
    if (pat == (fc_js_node *)0)
        return;
    if (pat->kind == ND_IDENT) {
        uint32_t nid = fcjs_intern(vm, pat->str, pat->slen);
        fc_js_value tmp = fcjs_undef();
        if (!fcjs_env_lookup(env, nid, &tmp))
            fcjs_env_define(vm, env, nid, fcjs_undef(), 0);
        return;
    }
    if (pat->kind == ND_ASSIGN) {
        hoist_pattern(vm, env, pat->a);
        return;
    }
    if (pat->kind == ND_ARRAY || pat->kind == ND_OBJECT) {
        for (i = 0; i < pat->list.count; i++) {
            fc_js_node *el = pat->list.items[i];
            if (el == (fc_js_node *)0) continue;
            if (el->kind == ND_PROP) hoist_pattern(vm, env, el->b);
            else if (el->kind == ND_SPREAD) hoist_pattern(vm, env, el->a);
            else hoist_pattern(vm, env, el);
        }
    }
}

static fc_js_value class_eval(fc_js_vm *vm, fc_js_env *env, fc_js_value this_val, fc_js_node *n) {
    uint32_t parent_ctor = 0u;
    uint32_t parent_proto = 0u;
    uint32_t proto_id;
    uint32_t ctor_id;
    fc_js_object *co;
    fc_js_object *po;
    fc_js_value ctor_val;
    fc_js_node *ctor_node = (fc_js_node *)0;
    uint32_t i;
    if (n->a != (fc_js_node *)0) {
        fc_js_value sv = fcjs_eval_expr(vm, env, this_val, n->a);
        if (vm->has_exc) return fcjs_undef();
        if (!fcjs_is_nullish(sv)) {
            if (!fcjs_is_function(vm, sv)) {
                fcjs_type_error(vm, "Class extends value is not a constructor");
                return fcjs_undef();
            }
            parent_ctor = fcjs_obj_id_of(sv);
            {
                fc_js_value pv = fcjs_get_prop_cstr(vm, sv, "prototype");
                if (fcjs_is_object_val(pv))
                    parent_proto = fcjs_obj_id_of(pv);
            }
        }
    }
    proto_id = fcjs_new_object_raw(vm, JSO_PLAIN, parent_proto != 0u ? parent_proto : vm->proto_object);
    ctor_id = fcjs_new_object_raw(vm, JSO_FUNCTION, parent_ctor != 0u ? parent_ctor : vm->proto_function);
    ctor_val = fcjs_obj_val(ctor_id);
    for (i = 0; i < n->list.count; i++) {
        fc_js_node *prop = n->list.items[i];
        if (prop == (fc_js_node *)0) continue;
        if ((prop->flags & 32) && !(prop->flags & 64) && !(prop->flags & 2) && !(prop->flags & 4)) {
            int is_ctor = 0;
            if (prop->flags & 1) {
                is_ctor = 0;
            } else if (prop->str != (char *)0 && strcmp(prop->str, "constructor") == 0) {
                is_ctor = 1;
            }
            if (is_ctor) {
                ctor_node = prop->b;
                prop->flags |= 256;
            }
        }
    }
    co = fcjs_obj_by_id(vm, ctor_id);
    if (co != (fc_js_object *)0) {
        co->fn_node = ctor_node;
        co->closure = env;
        if (env != (fc_js_env *)0) fcjs_env_retain(env);
        co->class_node = n;
        co->class_parent_ctor = parent_ctor;
        co->class_parent_proto = parent_proto;
        if (n->name != (char *)0) co->fn_name = fcjs_dupstr(n->name);
        co->promise_reactions = fcjs_undef();
    }
    fcjs_def_prop(vm, proto_id, "constructor", ctor_val);
    fcjs_def_prop(vm, ctor_id, "prototype", fcjs_obj_val(proto_id));
    if (n->name != (char *)0)
        fcjs_def_prop(vm, ctor_id, "name", fcjs_cstr(vm, n->name));
    po = fcjs_obj_by_id(vm, proto_id);
    (void)po;
    for (i = 0; i < n->list.count; i++) {
        fc_js_node *prop = n->list.items[i];
        uint32_t target;
        uint32_t kid;
        fc_js_value fv;
        if (prop == (fc_js_node *)0) continue;
        if (prop->flags & 256) continue;
        if (prop->flags & 128) {
            if (prop->flags & 64) {
                if (prop->flags & 1) {
                    fc_js_value kv = fcjs_eval_expr(vm, env, this_val, prop->a);
                    if (vm->has_exc) return fcjs_undef();
                    kid = prop_name_id(vm, kv);
                } else {
                    kid = fcjs_intern(vm, prop->str, prop->slen);
                }
                if (prop->b != (fc_js_node *)0) {
                    fc_js_value v = fcjs_eval_expr(vm, env, this_val, prop->b);
                    if (vm->has_exc) return fcjs_undef();
                    fcjs_def_prop_id(vm, ctor_id, kid, v);
                }
            }
            continue;
        }
        if (prop->flags & 1) {
            fc_js_value kv = fcjs_eval_expr(vm, env, this_val, prop->a);
            if (vm->has_exc) return fcjs_undef();
            kid = prop_name_id(vm, kv);
        } else {
            kid = fcjs_intern(vm, prop->str, prop->slen);
        }
        target = (prop->flags & 64) ? ctor_id : proto_id;
        fv = make_function(vm, prop->b, env, fcjs_undef());
        {
            fc_js_object *fo = fcjs_obj_of(vm, fv);
            if (fo != (fc_js_object *)0) {
                fo->class_node = n;
                fo->class_parent_ctor = parent_ctor;
                fo->class_parent_proto = parent_proto;
            }
        }
        if (prop->flags & 2) {
            fcjs_def_getter(vm, target, fcjs_str_data(vm, kid), fv);
        } else if (prop->flags & 4) {
            fcjs_def_setter(vm, target, fcjs_str_data(vm, kid), fv);
        } else {
            fcjs_def_prop_id(vm, target, kid, fv);
        }
    }
    return ctor_val;
}

/* ---- expression evaluator --------------------------------------------- */

static fc_js_value eval_call(fc_js_vm *vm, fc_js_env *env, fc_js_value this_val, fc_js_node *n);
static fc_js_value assign_target(fc_js_vm *vm, fc_js_env *env, fc_js_value this_val,
                                 fc_js_node *target, fc_js_value val);

fc_js_value fcjs_eval_expr(fc_js_vm *vm, fc_js_env *env, fc_js_value this_val, fc_js_node *n) {
    if (n == (fc_js_node *)0)
        return fcjs_undef();
    if (n->line > 0)
        vm->cur_line = n->line;
    switch (n->kind) {
    case ND_NUM:
        return fcjs_num(n->num);
    case ND_REGEX:
        return fcjs_new_regexp(vm, n->str != (char *)0 ? n->str : "", n->slen, n->op);
    case ND_CLASS:
        return class_eval(vm, env, this_val, n);
    case ND_AWAIT: {
        fc_js_value v = fcjs_eval_expr(vm, env, this_val, n->a);
        if (vm->has_exc) return fcjs_undef();
        return fcjs_await_value(vm, v);
    }
    case ND_SUPER:
        return fcjs_undef();
    case ND_STR:
        return fcjs_str(vm, n->str, n->slen);
    case ND_TEMPLATE: {
        uint32_t out_len = 0u, cap = 64u;
        char *out = (char *)malloc(cap);
        uint32_t i;
        if (out == (char *)0)
            return fcjs_undef();
        out[0] = '\0';
        for (i = 0; i < n->tpart_count; i++) {
            const char *text = n->tparts[i].text;
            uint32_t tlen = n->tparts[i].len;
            if (n->tparts[i].expr != (fc_js_node *)0) {
                fc_js_value ev = fcjs_eval_expr(vm, env, this_val, n->tparts[i].expr);
                uint32_t sid;
                if (vm->has_exc) { free(out); return fcjs_undef(); }
                sid = fcjs_to_string_id(vm, ev);
                text = fcjs_str_data(vm, sid);
                tlen = fcjs_str_len(vm, sid);
            } else if (text == (const char *)0) {
                continue;
            }
            if (out_len + tlen + 1u > cap) {
                uint32_t ncap = (out_len + tlen + 1u) * 2u;
                char *nb = (char *)realloc(out, ncap);
                if (nb == (char *)0) { free(out); return fcjs_undef(); }
                out = nb;
                cap = ncap;
            }
            memcpy(out + out_len, text, tlen);
            out_len += tlen;
            out[out_len] = '\0';
        }
        {
            fc_js_value res = fcjs_str(vm, out, out_len);
            free(out);
            return res;
        }
    }
    case ND_IDENT: {
        uint32_t nid = fcjs_intern(vm, n->str, n->slen);
        fc_js_value out = fcjs_undef();
        if (fcjs_env_lookup(env, nid, &out))
            return out;
        if (vm->global_obj != 0u && fcjs_obj_has_own(vm, vm->global_obj, nid)) {
            fc_js_object *go = fcjs_obj_by_id(vm, vm->global_obj);
            fc_js_prop *p = (fc_js_prop *)0;
            uint32_t k;
            if (go != (fc_js_object *)0) {
                for (k = 0; k < go->prop_count; k++) {
                    if (go->props[k].name == nid) { p = &go->props[k]; break; }
                }
            }
            if (p != (fc_js_prop *)0)
                return p->value;
        }
        {
            char msg[160];
            snprintf(msg, sizeof(msg), "%s is not defined", n->str != (char *)0 ? n->str : "identifier");
            fcjs_ref_error(vm, msg);
        }
        return fcjs_undef();
    }
    case ND_BOOL:
        return fcjs_bool(n->flags != 0);
    case ND_NULL:
        return fcjs_null();
    case ND_UNDEFINED:
        return fcjs_undef();
    case ND_THIS:
        return this_val;
    case ND_ARRAY: {
        fc_js_value arr = fcjs_new_array(vm);
        uint32_t i;
        for (i = 0; i < n->list.count; i++) {
            fc_js_node *el = n->list.items[i];
            if (el != (fc_js_node *)0 && el->kind == ND_SPREAD) {
                fc_js_value sv = fcjs_eval_expr(vm, env, this_val, el->a);
                fc_js_object *so;
                uint32_t j;
                if (vm->has_exc) return arr;
                so = fcjs_obj_of(vm, sv);
                if (so != (fc_js_object *)0 && so->kind == JSO_ARRAY) {
                    for (j = 0; j < so->length; j++)
                        fcjs_array_push(vm, arr, so->items[j]);
                } else if (fcjs_is_string(sv)) {
                    fc_js_string *s = fcjs_string_at(vm, fcjs_str_id_of(sv));
                    if (s != (fc_js_string *)0) {
                        for (j = 0; j < s->len; j++)
                            fcjs_array_push(vm, arr, fcjs_str(vm, s->data + j, 1u));
                    }
                }
                continue;
            }
            fcjs_array_push(vm, arr, fcjs_eval_expr(vm, env, this_val, el));
            if (vm->has_exc) return arr;
        }
        return arr;
    }
    case ND_OBJECT: {
        fc_js_value obj = fcjs_new_object(vm);
        uint32_t oid = fcjs_obj_id_of(obj);
        uint32_t i;
        for (i = 0; i < n->list.count; i++) {
            fc_js_node *prop = n->list.items[i];
            uint32_t nid;
            fc_js_value val;
            if (prop == (fc_js_node *)0)
                continue;
            if (prop->flags & 8) {
                /* spread */
                fc_js_value sv = fcjs_eval_expr(vm, env, this_val, prop->b);
                fc_js_object *so;
                if (vm->has_exc) return obj;
                if (fcjs_is_object_val(sv)) {
                    so = fcjs_obj_of(vm, sv);
                    if (so != (fc_js_object *)0) {
                        uint32_t k;
                        if (so->kind == JSO_ARRAY) {
                            for (k = 0; k < so->length; k++) {
                                char buf[24];
                                snprintf(buf, sizeof(buf), "%u", k);
                                fcjs_def_prop(vm, oid, buf, so->items[k]);
                            }
                        }
                        for (k = 0; k < so->prop_count; k++) {
                            if (so->props[k].name == 0u)
                                continue;
                            fcjs_def_prop_id(vm, oid, so->props[k].name, so->props[k].value);
                        }
                    }
                }
                continue;
            }
            if (prop->flags & 1) {
                fc_js_value kv = fcjs_eval_expr(vm, env, this_val, prop->a);
                if (vm->has_exc) return obj;
                nid = prop_name_id(vm, kv);
            } else {
                nid = fcjs_intern(vm, prop->str, prop->slen);
            }
            val = fcjs_eval_expr(vm, env, this_val, prop->b);
            if (vm->has_exc) return obj;
            if (prop->flags & 2) {
                fcjs_def_getter(vm, oid, fcjs_str_data(vm, nid), val);
            } else if (prop->flags & 4) {
                fcjs_def_setter(vm, oid, fcjs_str_data(vm, nid), val);
            } else {
                fcjs_def_prop_id(vm, oid, nid, val);
            }
        }
        return obj;
    }
    case ND_FUNC:
        return make_function(vm, n, env, this_val);
    case ND_MEMBER: {
        fc_js_value base = fcjs_undef();
        uint32_t nid = 0u;
        if (n->a != (fc_js_node *)0 && n->a->kind == ND_SUPER) {
            if (!fcjs_env_lookup(env, fcjs_intern_cstr(vm, "__super_proto__"), &base))
                base = fcjs_undef();
        } else {
            base = fcjs_eval_expr(vm, env, this_val, n->a);
        }
        if (vm->has_exc) return fcjs_undef();
        if (fcjs_is_nullish(base)) {
            fcjs_type_error(vm, "Cannot read property of undefined or null");
            return fcjs_undef();
        }
        if (n->flags & 1) {
            fc_js_value key = fcjs_eval_expr(vm, env, this_val, n->b);
            if (vm->has_exc) return fcjs_undef();
            nid = prop_name_id(vm, key);
        } else {
            nid = fcjs_intern(vm, n->str, n->slen);
        }
        return fcjs_get_prop(vm, base, nid);
    }
    case ND_CALL:
        return eval_call(vm, env, this_val, n);
    case ND_NEW: {
        fc_js_value ctor = fcjs_eval_expr(vm, env, this_val, n->a);
        fc_js_value args[32];
        uint32_t argc = 0u;
        uint32_t i;
        if (vm->has_exc) return fcjs_undef();
        for (i = 0; i < n->list.count && argc < 32u; i++) {
            fc_js_node *el = n->list.items[i];
            if (el != (fc_js_node *)0 && el->kind == ND_SPREAD) {
                fc_js_value sv = fcjs_eval_expr(vm, env, this_val, el->a);
                fc_js_object *so = fcjs_obj_of(vm, sv);
                uint32_t j;
                if (vm->has_exc) return fcjs_undef();
                if (so != (fc_js_object *)0 && so->kind == JSO_ARRAY) {
                    for (j = 0; j < so->length && argc < 32u; j++)
                        args[argc++] = so->items[j];
                }
                continue;
            }
            args[argc++] = fcjs_eval_expr(vm, env, this_val, el);
            if (vm->has_exc) return fcjs_undef();
        }
        return construct_value(vm, ctor, args, argc);
    }
    case ND_ASSIGN: {
        fc_js_node *target = n->a;
        if (target == (fc_js_node *)0)
            return fcjs_undef();
        if (target->kind == ND_MEMBER) {
            fc_js_value base = fcjs_eval_expr(vm, env, this_val, target->a);
            uint32_t nid;
            fc_js_value rhs;
            if (vm->has_exc) return fcjs_undef();
            if (target->flags & 1) {
                fc_js_value key = fcjs_eval_expr(vm, env, this_val, target->b);
                if (vm->has_exc) return fcjs_undef();
                nid = prop_name_id(vm, key);
            } else {
                nid = fcjs_intern(vm, target->str, target->slen);
            }
            rhs = fcjs_eval_expr(vm, env, this_val, n->b);
            if (vm->has_exc) return fcjs_undef();
            if (n->op != OP_NONE) {
                fc_js_value old = fcjs_get_prop(vm, base, nid);
                if (vm->has_exc) return fcjs_undef();
                rhs = binary_apply(vm, n->op, old, rhs);
                if (vm->has_exc) return fcjs_undef();
            }
            fcjs_set_prop(vm, base, nid, rhs);
            return rhs;
        }
        if (target->kind == ND_IDENT) {
            uint32_t nid = fcjs_intern(vm, target->str, target->slen);
            fc_js_value rhs = fcjs_eval_expr(vm, env, this_val, n->b);
            if (vm->has_exc) return fcjs_undef();
            if (n->op != OP_NONE) {
                fc_js_value old = fcjs_undef();
                if (!fcjs_env_lookup(env, nid, &old))
                    old = fcjs_undef();
                rhs = binary_apply(vm, n->op, old, rhs);
                if (vm->has_exc) return fcjs_undef();
            }
            fcjs_env_assign(vm, env, nid, rhs);
            return rhs;
        }
        {
            fc_js_value rhs = fcjs_eval_expr(vm, env, this_val, n->b);
            if (vm->has_exc) return fcjs_undef();
            if (target->kind == ND_ARRAY || target->kind == ND_OBJECT)
                bind_pattern_assign(vm, env, this_val, target, rhs);
            else
                assign_target(vm, env, this_val, target, rhs);
            return rhs;
        }
    }
    case ND_UPDATE: {
        fc_js_node *target = n->a;
        double delta = n->op == OP_INC ? 1.0 : -1.0;
        if (target == (fc_js_node *)0)
            return fcjs_undef();
        if (target->kind == ND_IDENT) {
            uint32_t nid = fcjs_intern(vm, target->str, target->slen);
            fc_js_value old = fcjs_undef();
            double num;
            fc_js_value nv;
            if (!fcjs_env_lookup(env, nid, &old))
                old = fcjs_undef();
            num = fcjs_to_number(vm, old);
            nv = fcjs_num(num + delta);
            fcjs_env_assign(vm, env, nid, nv);
            return (n->flags & 1) ? nv : fcjs_num(num);
        }
        if (target->kind == ND_MEMBER) {
            fc_js_value base = fcjs_eval_expr(vm, env, this_val, target->a);
            uint32_t nid;
            fc_js_value old = fcjs_undef();
            double num;
            fc_js_value nv;
            if (vm->has_exc) return fcjs_undef();
            if (target->flags & 1) {
                fc_js_value key = fcjs_eval_expr(vm, env, this_val, target->b);
                if (vm->has_exc) return fcjs_undef();
                nid = prop_name_id(vm, key);
            } else {
                nid = fcjs_intern(vm, target->str, target->slen);
            }
            old = fcjs_get_prop(vm, base, nid);
            if (vm->has_exc) return fcjs_undef();
            num = fcjs_to_number(vm, old);
            nv = fcjs_num(num + delta);
            fcjs_set_prop(vm, base, nid, nv);
            return (n->flags & 1) ? nv : fcjs_num(num);
        }
        return fcjs_undef();
    }
    case ND_UNARY: {
        if (n->op == OP_TYPEOF && n->a != (fc_js_node *)0 && n->a->kind == ND_IDENT) {
            uint32_t nid = fcjs_intern(vm, n->a->str, n->a->slen);
            fc_js_value v = fcjs_undef();
            if (!fcjs_env_lookup(env, nid, &v)) {
                if (vm->global_obj != 0u && fcjs_obj_has_own(vm, vm->global_obj, nid))
                    v = fcjs_get_prop(vm, fcjs_obj_val(vm->global_obj), nid);
                else
                    return fcjs_cstr(vm, "undefined");
            }
            return typeof_string(vm, v);
        }
        if (n->op == OP_DELETE) {
            fc_js_node *t = n->a;
            if (t != (fc_js_node *)0 && t->kind == ND_MEMBER) {
                fc_js_value base = fcjs_eval_expr(vm, env, this_val, t->a);
                uint32_t nid;
                fc_js_object *o;
                fc_js_prop *p;
                uint32_t k;
                if (vm->has_exc) return fcjs_bool(0);
                if (t->flags & 1) {
                    fc_js_value key = fcjs_eval_expr(vm, env, this_val, t->b);
                    nid = prop_name_id(vm, key);
                } else {
                    nid = fcjs_intern(vm, t->str, t->slen);
                }
                o = fcjs_obj_of(vm, base);
                if (o == (fc_js_object *)0)
                    return fcjs_bool(1);
                if (o->kind == JSO_ARRAY) {
                    uint32_t idx = 0u;
                    if (fcjs_str_to_array_index(fcjs_str_data(vm, nid), fcjs_str_len(vm, nid), &idx) &&
                        idx < o->length) {
                        o->items[idx] = fcjs_undef();
                        return fcjs_bool(1);
                    }
                }
                p = (fc_js_prop *)0;
                for (k = 0; k < o->prop_count; k++) {
                    if (o->props[k].name == nid) { p = &o->props[k]; break; }
                }
                if (p != (fc_js_prop *)0) {
                    uint32_t rest = o->prop_count - (uint32_t)(p - o->props) - 1u;
                    if (rest > 0u)
                        memmove(p, p + 1, (size_t)rest * sizeof(fc_js_prop));
                    o->prop_count--;
                }
            }
            return fcjs_bool(1);
        }
        {
            fc_js_value v = fcjs_eval_expr(vm, env, this_val, n->a);
            if (vm->has_exc) return fcjs_undef();
            switch (n->op) {
            case OP_NOT: return fcjs_bool(!fcjs_truthy(vm, v));
            case OP_NEG: return fcjs_num(-fcjs_to_number(vm, v));
            case OP_POS: return fcjs_num(fcjs_to_number(vm, v));
            case OP_BIT_NOT: return fcjs_num((double)(~fcjs_to_int32(vm, v)));
            case OP_VOID: return fcjs_undef();
            case OP_TYPEOF: return typeof_string(vm, v);
            default:
                return fcjs_undef();
            }
        }
    }
    case ND_BINARY: {
        fc_js_value l = fcjs_eval_expr(vm, env, this_val, n->a);
        fc_js_value r;
        if (vm->has_exc) return fcjs_undef();
        r = fcjs_eval_expr(vm, env, this_val, n->b);
        if (vm->has_exc) return fcjs_undef();
        return binary_apply(vm, n->op, l, r);
    }
    case ND_LOGICAL: {
        fc_js_value l = fcjs_eval_expr(vm, env, this_val, n->a);
        if (vm->has_exc) return fcjs_undef();
        if (n->op == OP_ANDAND)
            return fcjs_truthy(vm, l) ? fcjs_eval_expr(vm, env, this_val, n->b) : l;
        if (n->op == OP_OROR)
            return fcjs_truthy(vm, l) ? l : fcjs_eval_expr(vm, env, this_val, n->b);
        /* nullish */
        return fcjs_is_nullish(l) ? fcjs_eval_expr(vm, env, this_val, n->b) : l;
    }
    case ND_COND: {
        fc_js_value test = fcjs_eval_expr(vm, env, this_val, n->a);
        if (vm->has_exc) return fcjs_undef();
        return fcjs_truthy(vm, test) ? fcjs_eval_expr(vm, env, this_val, n->b)
                                     : fcjs_eval_expr(vm, env, this_val, n->c);
    }
    case ND_SEQ: {
        fc_js_value out = fcjs_undef();
        uint32_t i;
        for (i = 0; i < n->list.count; i++) {
            out = fcjs_eval_expr(vm, env, this_val, n->list.items[i]);
            if (vm->has_exc) return fcjs_undef();
        }
        return out;
    }
    default:
        return fcjs_undef();
    }
}

static fc_js_value assign_target(fc_js_vm *vm, fc_js_env *env, fc_js_value this_val,
                                 fc_js_node *target, fc_js_value val) {
    if (target == (fc_js_node *)0)
        return val;
    if (target->kind == ND_IDENT) {
        fcjs_env_assign(vm, env, fcjs_intern(vm, target->str, target->slen), val);
        return val;
    }
    if (target->kind == ND_MEMBER) {
        fc_js_value base = fcjs_eval_expr(vm, env, this_val, target->a);
        uint32_t nid;
        if (vm->has_exc) return val;
        if (target->flags & 1) {
            fc_js_value key = fcjs_eval_expr(vm, env, this_val, target->b);
            nid = prop_name_id(vm, key);
        } else {
            nid = fcjs_intern(vm, target->str, target->slen);
        }
        fcjs_set_prop(vm, base, nid, val);
    }
    return val;
}

static fc_js_value eval_call(fc_js_vm *vm, fc_js_env *env, fc_js_value this_val, fc_js_node *n) {
    fc_js_value fn;
    fc_js_value recv = fcjs_undef();
    fc_js_value args[32];
    uint32_t argc = 0u;
    uint32_t i;
    if (n->a != (fc_js_node *)0 && n->a->kind == ND_SUPER) {
        fc_js_value super_ctor = fcjs_undef();
        if (!fcjs_env_lookup(env, fcjs_intern_cstr(vm, "__super_ctor__"), &super_ctor)) {
            fcjs_type_error(vm, "super() is only valid in a derived class constructor");
            return fcjs_undef();
        }
        for (i = 0; i < n->list.count && argc < 32u; i++) {
            args[argc++] = fcjs_eval_expr(vm, env, this_val, n->list.items[i]);
            if (vm->has_exc) return fcjs_undef();
        }
        fcjs_call(vm, super_ctor, this_val, args, argc);
        return this_val;
    }
    if (n->a != (fc_js_node *)0 && n->a->kind == ND_MEMBER &&
        n->a->a != (fc_js_node *)0 && n->a->a->kind == ND_SUPER) {
        fc_js_node *m = n->a;
        fc_js_value super_proto = fcjs_undef();
        uint32_t nid;
        if (!fcjs_env_lookup(env, fcjs_intern_cstr(vm, "__super_proto__"), &super_proto)) {
            fcjs_type_error(vm, "super property access outside a derived class");
            return fcjs_undef();
        }
        if (m->flags & 1) {
            fc_js_value key = fcjs_eval_expr(vm, env, this_val, m->b);
            if (vm->has_exc) return fcjs_undef();
            nid = prop_name_id(vm, key);
        } else {
            nid = fcjs_intern(vm, m->str, m->slen);
        }
        fn = fcjs_get_prop(vm, super_proto, nid);
        if (vm->has_exc) return fcjs_undef();
        for (i = 0; i < n->list.count && argc < 32u; i++) {
            args[argc++] = fcjs_eval_expr(vm, env, this_val, n->list.items[i]);
            if (vm->has_exc) return fcjs_undef();
        }
        return fcjs_call(vm, fn, this_val, args, argc);
    }
    if (n->a != (fc_js_node *)0 && n->a->kind == ND_MEMBER) {
        fc_js_node *m = n->a;
        uint32_t nid;
        recv = fcjs_eval_expr(vm, env, this_val, m->a);
        if (vm->has_exc) return fcjs_undef();
        if (fcjs_is_nullish(recv)) {
            fcjs_type_error(vm, "Cannot read property of undefined or null");
            return fcjs_undef();
        }
        if (m->flags & 1) {
            fc_js_value key = fcjs_eval_expr(vm, env, this_val, m->b);
            if (vm->has_exc) return fcjs_undef();
            nid = prop_name_id(vm, key);
        } else {
            nid = fcjs_intern(vm, m->str, m->slen);
        }
        fn = fcjs_get_prop(vm, recv, nid);
        if (vm->has_exc) return fcjs_undef();
    } else {
        fn = fcjs_eval_expr(vm, env, this_val, n->a);
        if (vm->has_exc) return fcjs_undef();
    }
    for (i = 0; i < n->list.count && argc < 32u; i++) {
        fc_js_node *el = n->list.items[i];
        if (el != (fc_js_node *)0 && el->kind == ND_SPREAD) {
            fc_js_value sv = fcjs_eval_expr(vm, env, this_val, el->a);
            fc_js_object *so = fcjs_obj_of(vm, sv);
            uint32_t j;
            if (vm->has_exc) return fcjs_undef();
            if (so != (fc_js_object *)0 && so->kind == JSO_ARRAY) {
                for (j = 0; j < so->length && argc < 32u; j++)
                    args[argc++] = so->items[j];
            } else if (fcjs_is_string(sv)) {
                fc_js_string *s = fcjs_string_at(vm, fcjs_str_id_of(sv));
                if (s != (fc_js_string *)0) {
                    for (j = 0; j < s->len && argc < 32u; j++)
                        args[argc++] = fcjs_str(vm, s->data + j, 1u);
                }
            }
            continue;
        }
        args[argc++] = fcjs_eval_expr(vm, env, this_val, el);
        if (vm->has_exc) return fcjs_undef();
    }
    return fcjs_call(vm, fn, recv, args, argc);
}

/* ---- statement evaluator ---------------------------------------------- */

static int eval_list(fc_js_vm *vm, fc_js_env *env, fc_js_value this_val, fc_js_node *owner) {
    uint32_t i;
    if (owner == (fc_js_node *)0)
        return 0;
    for (i = 0; i < owner->list.count; i++) {
        fcjs_eval_stmt(vm, env, this_val, owner->list.items[i]);
        if (vm->has_exc || vm->ctrl != CTRL_NONE)
            return 1;
    }
    return 0;
}

static void bind_forin_target(fc_js_vm *vm, fc_js_env *env, fc_js_value this_val,
                              fc_js_node *target, fc_js_value val) {
    if (target == (fc_js_node *)0)
        return;
    if (target->kind == ND_VAR) {
        uint32_t i;
        for (i = 0; i < target->list.count; i++) {
            fc_js_node *d = target->list.items[i];
            if (d == (fc_js_node *)0 || d->a == (fc_js_node *)0)
                continue;
            if (d->a->kind == ND_IDENT) {
                if (target->flags == 0) {
                    fc_js_env *fe = func_env_of(env);
                    fcjs_env_define(vm, fe, fcjs_intern(vm, d->a->str, d->a->slen), val, 0);
                } else {
                    fcjs_env_define(vm, env, fcjs_intern(vm, d->a->str, d->a->slen), val, target->flags == 2 ? 1 : 0);
                }
            } else {
                bind_pattern_define(vm, env, this_val, d->a, val, target->flags == 2 ? 1 : 0);
            }
        }
        return;
    }
    assign_target(vm, env, this_val, target, val);
}

int fcjs_eval_stmt(fc_js_vm *vm, fc_js_env *env, fc_js_value this_val, fc_js_node *n) {
    if (n == (fc_js_node *)0)
        return 0;
    if (n->line > 0)
        vm->cur_line = n->line;
    if (++vm->steps > 40000000) {
        fcjs_range_error(vm, "Script execution step limit exceeded");
        vm->steps = 0;
        return 1;
    }
    switch (n->kind) {
    case ND_PROGRAM:
    case ND_BLOCK: {
        fc_js_env *child = (n->kind == ND_BLOCK) ? push_env(vm, env, 0) : env;
        fc_js_env *use = child != (fc_js_env *)0 ? child : env;
        if (n->kind == ND_BLOCK && child != (fc_js_env *)0) {
            hoist_block(vm, use, n, this_val);
        }
        eval_list(vm, use, this_val, n);
        if (child != (fc_js_env *)0 && child != env)
            fcjs_env_drop(child);
        return 0;
    }
    case ND_EMPTY:
        return 0;
    case ND_EXPR_STMT:
        fcjs_eval_expr(vm, env, this_val, n->a);
        return 0;
    case ND_VAR: {
        uint32_t i;
        for (i = 0; i < n->list.count; i++) {
            fc_js_node *d = n->list.items[i];
            uint32_t nid;
            fc_js_value val = fcjs_undef();
            fc_js_env *target_env;
            if (d == (fc_js_node *)0 || d->a == (fc_js_node *)0)
                continue;
            if (d->b != (fc_js_node *)0) {
                val = fcjs_eval_expr(vm, env, this_val, d->b);
                if (vm->has_exc) return 0;
            }
            target_env = (n->flags == 0) ? func_env_of(env) : env;
            if (d->a->kind == ND_IDENT) {
                nid = fcjs_intern(vm, d->a->str, d->a->slen);
                fcjs_env_define(vm, target_env, nid, val, n->flags == 2 ? 1 : 0);
            } else {
                bind_pattern_define(vm, target_env, this_val, d->a, val, n->flags == 2 ? 1 : 0);
                if (vm->has_exc) return 0;
            }
        }
        return 0;
    }
    case ND_CLASS:
        if (n->flags & 1) {
            fc_js_value cv = class_eval(vm, env, this_val, n);
            if (vm->has_exc) return 0;
            if (n->name != (char *)0)
                fcjs_env_define(vm, env, fcjs_intern_cstr(vm, n->name), cv, 0);
            return 0;
        }
        return 0;
    case ND_FUNC:
        if (n->flags & 4) {
            fc_js_value f = make_function(vm, n, env, this_val);
            if (n->name != (char *)0) {
                fc_js_env *fe = func_env_of(env);
                fcjs_env_define(vm, fe, fcjs_intern_cstr(vm, n->name), f, 0);
            }
        }
        return 0;
    case ND_IF: {
        fc_js_value t = fcjs_eval_expr(vm, env, this_val, n->a);
        if (vm->has_exc) return 0;
        if (fcjs_truthy(vm, t))
            fcjs_eval_stmt(vm, env, this_val, n->b);
        else if (n->c != (fc_js_node *)0)
            fcjs_eval_stmt(vm, env, this_val, n->c);
        return 0;
    }
    case ND_WHILE: {
        int guard = 0;
        for (;;) {
            fc_js_value t = fcjs_eval_expr(vm, env, this_val, n->a);
            if (vm->has_exc) break;
            if (!fcjs_truthy(vm, t)) break;
            fcjs_eval_stmt(vm, env, this_val, n->b);
            if (vm->has_exc) break;
            if (vm->ctrl == CTRL_BREAK) { vm->ctrl = CTRL_NONE; break; }
            if (vm->ctrl == CTRL_CONTINUE) vm->ctrl = CTRL_NONE;
            if (vm->ctrl == CTRL_RETURN) break;
            if (++guard > 10000000) { fcjs_range_error(vm, "loop limit exceeded"); break; }
        }
        return 0;
    }
    case ND_DO: {
        int guard = 0;
        do {
            fcjs_eval_stmt(vm, env, this_val, n->b);
            if (vm->has_exc) break;
            if (vm->ctrl == CTRL_BREAK) { vm->ctrl = CTRL_NONE; break; }
            if (vm->ctrl == CTRL_CONTINUE) vm->ctrl = CTRL_NONE;
            if (vm->ctrl == CTRL_RETURN) break;
            {
                fc_js_value t = fcjs_eval_expr(vm, env, this_val, n->a);
                if (vm->has_exc) break;
                if (!fcjs_truthy(vm, t)) break;
            }
            if (++guard > 10000000) { fcjs_range_error(vm, "loop limit exceeded"); break; }
        } while (1);
        return 0;
    }
    case ND_FOR: {
        fc_js_env *loop_env = push_env(vm, env, 0);
        fc_js_env *use = loop_env != (fc_js_env *)0 ? loop_env : env;
        uint32_t i;
        int guard = 0;
        if (n->a != (fc_js_node *)0 && n->a->kind == ND_VAR) {
            for (i = 0; i < n->a->list.count; i++) {
                fc_js_node *d = n->a->list.items[i];
                if (d != (fc_js_node *)0 && d->a != (fc_js_node *)0) {
                    uint32_t nid = fcjs_intern_cstr(vm, d->a->str);
                    if (n->a->flags == 0)
                        fcjs_env_define(vm, func_env_of(env), nid, fcjs_undef(), 0);
                    else
                        fcjs_env_define(vm, use, nid, fcjs_undef(), n->a->flags == 2 ? 1 : 0);
                }
            }
        }
        if (n->a != (fc_js_node *)0) {
            if (n->a->kind == ND_VAR)
                fcjs_eval_stmt(vm, use, this_val, n->a);
            else
                fcjs_eval_expr(vm, use, this_val, n->a);
        }
        for (;;) {
            if (vm->has_exc) break;
            if (n->b != (fc_js_node *)0) {
                fc_js_value t = fcjs_eval_expr(vm, use, this_val, n->b);
                if (vm->has_exc) break;
                if (!fcjs_truthy(vm, t)) break;
            }
            fcjs_eval_stmt(vm, use, this_val, n->d);
            if (vm->has_exc) break;
            if (vm->ctrl == CTRL_BREAK) { vm->ctrl = CTRL_NONE; break; }
            if (vm->ctrl == CTRL_CONTINUE) vm->ctrl = CTRL_NONE;
            if (vm->ctrl == CTRL_RETURN) break;
            if (n->c != (fc_js_node *)0) {
                fcjs_eval_expr(vm, use, this_val, n->c);
                if (vm->has_exc) break;
            }
            if (++guard > 10000000) { fcjs_range_error(vm, "loop limit exceeded"); break; }
        }
        if (loop_env != (fc_js_env *)0)
            fcjs_env_drop(loop_env);
        return 0;
    }
    case ND_FORIN: {
        fc_js_value iter = fcjs_eval_expr(vm, env, this_val, n->b);
        fc_js_object *io;
        uint32_t idx = 0u;
        uint32_t prop_i = 0u;
        int is_of = (n->flags & 1) != 0;
        if (vm->has_exc) return 0;
        io = fcjs_obj_of(vm, iter);
        if (is_of) {
            int custom = 0;
            fc_js_value iter_obj = fcjs_undef();
            uint32_t total = 0u;
            int guard = 0;
            if (io != (fc_js_object *)0 && io->kind == JSO_ARRAY) {
                total = io->length;
            } else if (fcjs_is_string(iter)) {
                total = fcjs_str_len(vm, fcjs_str_id_of(iter));
            } else if (io != (fc_js_object *)0) {
                fc_js_value sym = fcjs_get_prop(vm, iter, fcjs_intern_cstr(vm, "@@iterator"));
                if (fcjs_is_function(vm, sym)) {
                    iter_obj = fcjs_call(vm, sym, iter, (fc_js_value *)0, 0u);
                    if (vm->has_exc) return 0;
                    custom = 1;
                } else {
                    fcjs_type_error(vm, "value is not iterable");
                    return 0;
                }
            } else {
                fcjs_type_error(vm, "value is not iterable");
                return 0;
            }
            for (idx = 0u; ; idx++) {
                fc_js_value v = fcjs_undef();
                fc_js_env *it_env;
                fc_js_env *use;
                if (custom) {
                    fc_js_value nextfn = fcjs_get_prop_cstr(vm, iter_obj, "next");
                    fc_js_value res;
                    fc_js_value done;
                    if (!fcjs_is_function(vm, nextfn)) {
                        fcjs_type_error(vm, "iterator.next is not a function");
                        return 0;
                    }
                    res = fcjs_call(vm, nextfn, iter_obj, (fc_js_value *)0, 0u);
                    if (vm->has_exc) break;
                    done = fcjs_get_prop_cstr(vm, res, "done");
                    if (vm->has_exc) break;
                    if (fcjs_truthy(vm, done))
                        break;
                    v = fcjs_get_prop_cstr(vm, res, "value");
                    if (vm->has_exc) break;
                } else {
                    if (idx >= total)
                        break;
                    if (io != (fc_js_object *)0 && io->kind == JSO_ARRAY) {
                        v = idx < io->length ? io->items[idx] : fcjs_undef();
                    } else {
                        fc_js_string *s = fcjs_string_at(vm, fcjs_str_id_of(iter));
                        v = fcjs_str(vm, s->data + idx, 1u);
                    }
                }
                it_env = push_env(vm, env, 0);
                use = it_env != (fc_js_env *)0 ? it_env : env;
                bind_forin_target(vm, use, this_val, n->a, v);
                fcjs_eval_stmt(vm, use, this_val, n->d);
                if (it_env != (fc_js_env *)0)
                    fcjs_env_drop(it_env);
                if (vm->has_exc) break;
                if (vm->ctrl == CTRL_BREAK) { vm->ctrl = CTRL_NONE; break; }
                if (vm->ctrl == CTRL_CONTINUE) vm->ctrl = CTRL_NONE;
                if (vm->ctrl == CTRL_RETURN) break;
                if (++guard > 10000000) { fcjs_range_error(vm, "loop limit exceeded"); break; }
            }
            return 0;
        }
        /* for-in over keys */
        {
            int guard = 0;
            for (;;) {
                fc_js_value key = fcjs_undef();
                int got = 0;
                if (io != (fc_js_object *)0 && io->kind == JSO_ARRAY) {
                    if (idx < io->length) {
                        char buf[24];
                        snprintf(buf, sizeof(buf), "%u", idx);
                        key = fcjs_cstr(vm, buf);
                        got = 1;
                    } else if (prop_i < io->prop_count) {
                        key = fcjs_str_id(vm, io->props[prop_i].name);
                        prop_i++;
                        got = 1;
                    }
                    idx++;
                } else if (io != (fc_js_object *)0) {
                    while (prop_i < io->prop_count) {
                        uint32_t nid = io->props[prop_i++].name;
                        const char *nm = fcjs_str_data(vm, nid);
                        if (fcjs_str_to_array_index(nm, (uint32_t)strlen(nm), &idx) || 1) {
                            key = fcjs_str_id(vm, nid);
                            got = 1;
                            break;
                        }
                    }
                } else if (fcjs_is_string(iter)) {
                    uint32_t total = fcjs_str_len(vm, fcjs_str_id_of(iter));
                    if (idx < total) {
                        char buf[24];
                        snprintf(buf, sizeof(buf), "%u", idx);
                        key = fcjs_cstr(vm, buf);
                        got = 1;
                        idx++;
                    }
                }
                if (!got)
                    break;
                {
                    fc_js_env *it_env = push_env(vm, env, 0);
                    fc_js_env *use = it_env != (fc_js_env *)0 ? it_env : env;
                    bind_forin_target(vm, use, this_val, n->a, key);
                    fcjs_eval_stmt(vm, use, this_val, n->d);
                    if (it_env != (fc_js_env *)0)
                        fcjs_env_drop(it_env);
                }
                if (vm->has_exc) break;
                if (vm->ctrl == CTRL_BREAK) { vm->ctrl = CTRL_NONE; break; }
                if (vm->ctrl == CTRL_CONTINUE) vm->ctrl = CTRL_NONE;
                if (vm->ctrl == CTRL_RETURN) break;
                if (++guard > 10000000) { fcjs_range_error(vm, "loop limit exceeded"); break; }
            }
        }
        return 0;
    }
    case ND_BREAK:
        vm->ctrl = CTRL_BREAK;
        return 0;
    case ND_CONTINUE:
        vm->ctrl = CTRL_CONTINUE;
        return 0;
    case ND_RETURN: {
        fc_js_value rv = fcjs_undef();
        if (n->a != (fc_js_node *)0)
            rv = fcjs_eval_expr(vm, env, this_val, n->a);
        if (!vm->has_exc) {
            vm->ctrl = CTRL_RETURN;
            vm->ctrl_value = rv;
        }
        return 0;
    }
    case ND_THROW: {
        fc_js_value v = fcjs_eval_expr(vm, env, this_val, n->a);
        fcjs_throw(vm, v);
        return 0;
    }
    case ND_TRY: {
        int saved_ctrl = CTRL_NONE;
        fc_js_value saved_val = fcjs_undef();
        if (n->a != (fc_js_node *)0)
            fcjs_eval_stmt(vm, env, this_val, n->a);
        if (vm->has_exc && n->c != (fc_js_node *)0) {
            fc_js_value exc = vm->exc_value;
            fc_js_env *catch_env;
            vm->has_exc = 0;
            catch_env = push_env(vm, env, 0);
            if (catch_env != (fc_js_env *)0 && n->b != (fc_js_node *)0)
                fcjs_env_define(vm, catch_env, fcjs_intern_cstr(vm, n->b->str), exc, 0);
            if (n->c->kind == ND_BLOCK)
                eval_list(vm, catch_env != (fc_js_env *)0 ? catch_env : env, this_val, n->c);
            else
                fcjs_eval_stmt(vm, catch_env != (fc_js_env *)0 ? catch_env : env, this_val, n->c);
            if (catch_env != (fc_js_env *)0)
                fcjs_env_drop(catch_env);
        }
        if (n->d != (fc_js_node *)0) {
            int had_exc = vm->has_exc;
            fc_js_value exc_val = vm->exc_value;
            if (vm->ctrl != CTRL_NONE) {
                saved_ctrl = vm->ctrl;
                saved_val = vm->ctrl_value;
                vm->ctrl = CTRL_NONE;
            }
            if (!had_exc)
                vm->has_exc = 0;
            else
                vm->has_exc = 0;
            if (n->d->kind == ND_BLOCK) {
                fc_js_env *fin_env = push_env(vm, env, 0);
                eval_list(vm, fin_env != (fc_js_env *)0 ? fin_env : env, this_val, n->d);
                if (fin_env != (fc_js_env *)0)
                    fcjs_env_drop(fin_env);
            } else {
                fcjs_eval_stmt(vm, env, this_val, n->d);
            }
            if (!vm->has_exc) {
                if (vm->ctrl == CTRL_NONE && saved_ctrl != CTRL_NONE) {
                    vm->ctrl = saved_ctrl;
                    vm->ctrl_value = saved_val;
                }
                if (had_exc) {
                    vm->has_exc = 1;
                    vm->exc_value = exc_val;
                }
            }
        }
        return 0;
    }
    case ND_SWITCH: {
        fc_js_value disc = fcjs_eval_expr(vm, env, this_val, n->a);
        uint32_t i, j;
        int start = -1;
        int def = -1;
        if (vm->has_exc) return 0;
        for (i = 0; i < n->list.count; i++) {
            fc_js_node *c = n->list.items[i];
            if (c == (fc_js_node *)0)
                continue;
            if (c->a == (fc_js_node *)0) {
                def = (int)i;
                continue;
            }
            {
                fc_js_value t = fcjs_eval_expr(vm, env, this_val, c->a);
                if (vm->has_exc) return 0;
                if (fcjs_truthy(vm, binary_apply(vm, OP_SEQ, disc, t))) {
                    start = (int)i;
                    break;
                }
            }
        }
        if (start < 0)
            start = def;
        if (start < 0)
            return 0;
        {
            fc_js_env *sw_env = push_env(vm, env, 0);
            fc_js_env *use = sw_env != (fc_js_env *)0 ? sw_env : env;
            for (i = (uint32_t)start; i < n->list.count; i++) {
                fc_js_node *c = n->list.items[i];
                if (c == (fc_js_node *)0)
                    continue;
                for (j = 0; j < c->list.count; j++) {
                    fcjs_eval_stmt(vm, use, this_val, c->list.items[j]);
                    if (vm->has_exc || vm->ctrl != CTRL_NONE)
                        break;
                }
                if (vm->has_exc || vm->ctrl != CTRL_NONE)
                    break;
            }
            if (sw_env != (fc_js_env *)0)
                fcjs_env_drop(sw_env);
            if (vm->ctrl == CTRL_BREAK)
                vm->ctrl = CTRL_NONE;
        }
        return 0;
    }
    case ND_LABEL:
        fcjs_eval_stmt(vm, env, this_val, n->a);
        return 0;
    default:
        return 0;
    }
}

/* ---- calls / construction ---------------------------------------------- */

fc_js_value fcjs_exec_function_body(fc_js_vm *vm, uint32_t fn_id, fc_js_value this_val,
                                     fc_js_value *args, uint32_t argc) {
    fc_js_object *o = fcjs_obj_by_id(vm, fn_id);
    fc_js_node *fn;
    fc_js_env *env;
    fc_js_value use_this;
    fc_js_value result = fcjs_undef();
    uint32_t i;
    if (o == (fc_js_object *)0)
        return fcjs_undef();
    if (o->fn_node == (fc_js_node *)0 && o->class_node != (fc_js_node *)0) {
        if (o->class_parent_ctor != 0u) {
            fc_js_value super_ctor = fcjs_obj_val(o->class_parent_ctor);
            fcjs_call(vm, super_ctor, this_val, args, argc);
        }
        if (vm->has_exc)
            return fcjs_undef();
        return this_val;
    }
    fn = o->fn_node;
    if (fn == (fc_js_node *)0)
        return fcjs_undef();
    if (vm->call_depth > 200) {
        fcjs_range_error(vm, "Maximum call stack size exceeded");
        return fcjs_undef();
    }
    if (fn->flags & 1) {
        use_this = o->has_bound_this ? o->bound_this : fcjs_undef();
    } else {
        use_this = this_val;
        if (fcjs_is_nullish(use_this)) {
            if (vm->global_obj != 0u)
                use_this = fcjs_obj_val(vm->global_obj);
            else
                use_this = fcjs_undef();
        }
    }
    env = fcjs_env_new(vm, o->closure, 1);
    if (env == (fc_js_env *)0)
        return fcjs_undef();
    if (o->class_node != (fc_js_node *)0) {
        if (o->class_parent_ctor != 0u)
            fcjs_env_define(vm, env, fcjs_intern_cstr(vm, "__super_ctor__"),
                            fcjs_obj_val(o->class_parent_ctor), 0);
        if (o->class_parent_proto != 0u)
            fcjs_env_define(vm, env, fcjs_intern_cstr(vm, "__super_proto__"),
                            fcjs_obj_val(o->class_parent_proto), 0);
    }
    if (fn->name != (char *)0)
        fcjs_env_define(vm, env, fcjs_intern_cstr(vm, fn->name), fcjs_obj_val(fn_id), 0);
    for (i = 0; i < fn->param_count; i++) {
        const char *pname = fn->params != (char **)0 ? fn->params[i] : (char *)0;
        fc_js_node *def = fn->param_defaults != (fc_js_node **)0 ? fn->param_defaults[i] : (fc_js_node *)0;
        fc_js_node *pat = fn->param_patterns != (fc_js_node **)0 ? fn->param_patterns[i] : (fc_js_node *)0;
        if (pname != (char *)0 && pname[0] == '.' && pname[1] == '.' && pname[2] == '.') {
            fc_js_value rest = fcjs_new_array(vm);
            uint32_t j;
            for (j = i; j < argc; j++)
                fcjs_array_push(vm, rest, args[j]);
            fcjs_env_define(vm, env, fcjs_intern_cstr(vm, pname + 3), rest, 0);
            break;
        }
        {
            fc_js_value val = i < argc ? args[i] : fcjs_undef();
            if (def != (fc_js_node *)0 && (i >= argc || fcjs_is_undef(val))) {
                val = fcjs_eval_expr(vm, env, use_this, def);
                if (vm->has_exc) { fcjs_env_drop(env); return fcjs_undef(); }
            }
            if (pat != (fc_js_node *)0) {
                bind_pattern_define(vm, env, use_this, pat, val, 0);
                if (vm->has_exc) { fcjs_env_drop(env); return fcjs_undef(); }
            } else if (pname != (char *)0) {
                fcjs_env_define(vm, env, fcjs_intern_cstr(vm, pname), val, 0);
            }
        }
    }
    if (!(fn->flags & 1)) {
        fc_js_value argobj = fcjs_new_array(vm);
        for (i = 0; i < argc; i++)
            fcjs_array_push(vm, argobj, args[i]);
        fcjs_env_define(vm, env, fcjs_intern_cstr(vm, "arguments"), argobj, 0);
    }
    vm->call_depth++;
    if (fn->flags & 2) {
        result = fcjs_eval_expr(vm, env, use_this, fn->a);
    } else {
        hoist_block(vm, env, fn, use_this);
        for (i = 0; i < fn->list.count; i++) {
            fcjs_eval_stmt(vm, env, use_this, fn->list.items[i]);
            if (vm->has_exc || vm->ctrl != CTRL_NONE)
                break;
        }
        if (vm->ctrl == CTRL_RETURN) {
            result = vm->ctrl_value;
            vm->ctrl = CTRL_NONE;
            vm->ctrl_value = fcjs_undef();
        }
    }
    if (vm->ctrl == CTRL_BREAK || vm->ctrl == CTRL_CONTINUE)
        vm->ctrl = CTRL_NONE;
    vm->call_depth--;
    fcjs_env_drop(env);
    return result;
}

static fc_js_value call_js_function(fc_js_vm *vm, uint32_t fn_id, fc_js_value this_val,
                                    fc_js_value *args, uint32_t argc) {
    fc_js_object *o = fcjs_obj_by_id(vm, fn_id);
    if (o != (fc_js_object *)0 && o->fn_node != (fc_js_node *)0 && (o->fn_node->flags & 8))
        return fcjs_async_call(vm, fn_id, this_val, args, argc);
    return fcjs_exec_function_body(vm, fn_id, this_val, args, argc);
}

fc_js_value fcjs_call(fc_js_vm *vm, fc_js_value fn, fc_js_value this_val,
                      fc_js_value *args, uint32_t argc) {
    fc_js_object *o;
    if (!fcjs_is_object_val(fn)) {
        fcjs_type_error(vm, "value is not a function");
        return fcjs_undef();
    }
    o = fcjs_obj_of(vm, fn);
    if (o == (fc_js_object *)0) {
        fcjs_type_error(vm, "value is not a function");
        return fcjs_undef();
    }
    if (o->kind == JSO_NATIVE) {
        fc_js_native_fn f = o->native;
        if (f == (fc_js_native_fn)0) {
            fcjs_type_error(vm, "value is not a function");
            return fcjs_undef();
        }
        vm->call_depth++;
        {
            fc_js_value r = f(vm, this_val, args, argc);
            vm->call_depth--;
            return r;
        }
    }
    if (o->kind == JSO_FUNCTION)
        return call_js_function(vm, fcjs_obj_id_of(fn), this_val, args, argc);
    if (o->kind == JSO_BOUND) {
        fc_js_value all[64];
        uint32_t total = 0u;
        uint32_t i;
        fc_js_value out;
        for (i = 0; i < o->bound_argc && total < 64u; i++)
            all[total++] = o->bound_args[i];
        for (i = 0; i < argc && total < 64u; i++)
            all[total++] = args[i];
        out = fcjs_call(vm, fcjs_obj_val(o->bound_fn), o->bound_this, all, total);
        return out;
    }
    if (o->kind == JSO_HOST) {
        if (o->host_tag < 0) {
            if (vm->has_hooks && vm->hooks.call_method != (void *)0) {
                fc_js_value out = fcjs_undef();
                int r = vm->hooks.call_method(vm->hooks.ctx, vm, -o->host_tag,
                                              o->host_handle,
                                              o->fn_name != (char *)0 ? o->fn_name : "",
                                              args, argc, &out);
                if (r == 1)
                    return out;
                return fcjs_undef();
            }
            return fcjs_undef();
        }
        /* callable host object bound in host (e.g. window.setTimeout) */
        if (vm->has_hooks && vm->hooks.call_method != (void *)0) {
            fc_js_value out = fcjs_undef();
            int r = vm->hooks.call_method(vm->hooks.ctx, vm, o->host_tag, o->host_handle,
                                          "__call__", args, argc, &out);
            if (r == 1)
                return out;
        }
        return fcjs_undef();
    }
    fcjs_type_error(vm, "value is not a function");
    return fcjs_undef();
}

static fc_js_value construct_value(fc_js_vm *vm, fc_js_value ctor, fc_js_value *args, uint32_t argc) {
    fc_js_object *co;
    uint32_t obj_id;
    fc_js_value this_obj;
    fc_js_value result;
    if (!fcjs_is_function(vm, ctor)) {
        fcjs_type_error(vm, "value is not a constructor");
        return fcjs_undef();
    }
    co = fcjs_obj_of(vm, ctor);
    if (co != (fc_js_object *)0 && co->kind == JSO_FUNCTION) {
        fc_js_value protov = fcjs_get_prop_cstr(vm, ctor, "prototype");
        uint32_t proto = fcjs_is_object_val(protov) ? fcjs_obj_id_of(protov) : vm->proto_object;
        obj_id = fcjs_new_object_raw(vm, JSO_PLAIN, proto);
        this_obj = fcjs_obj_val(obj_id);
        result = call_js_function(vm, fcjs_obj_id_of(ctor), this_obj, args, argc);
        if (vm->has_exc)
            return fcjs_undef();
        if (fcjs_is_object_val(result))
            return result;
        return this_obj;
    }
    /* native / host constructor */
    {
        uint32_t proto = vm->proto_object;
        fc_js_value protov;
        if (co != (fc_js_object *)0) {
            protov = fcjs_get_prop_cstr(vm, ctor, "prototype");
            if (fcjs_is_object_val(protov))
                proto = fcjs_obj_id_of(protov);
        }
        obj_id = fcjs_new_object_raw(vm, JSO_PLAIN, proto);
        this_obj = fcjs_obj_val(obj_id);
        result = fcjs_call(vm, ctor, this_obj, args, argc);
        if (vm->has_exc)
            return fcjs_undef();
        if (fcjs_is_object_val(result))
            return result;
        return this_obj;
    }
}

fc_js_value fcjs_construct(fc_js_vm *vm, fc_js_value ctor, fc_js_value *args, uint32_t argc) {
    return construct_value(vm, ctor, args, argc);
}

/* ---- program entry ----------------------------------------------------- */

fc_js_value fcjs_eval_program(fc_js_vm *vm, fc_js_node *program, fc_js_env *env) {
    fc_js_value last = fcjs_undef();
    uint32_t i;
    fc_js_value this_val = vm->global_obj != 0u ? fcjs_obj_val(vm->global_obj) : fcjs_undef();
    if (program == (fc_js_node *)0)
        return last;
    hoist_block(vm, env, program, this_val);
    for (i = 0; i < program->list.count; i++) {
        fc_js_node *s = program->list.items[i];
        if (s != (fc_js_node *)0 && s->kind == ND_EXPR_STMT) {
            last = fcjs_eval_expr(vm, env, this_val, s->a);
        } else {
            fcjs_eval_stmt(vm, env, this_val, s);
        }
        if (vm->has_exc || vm->ctrl != CTRL_NONE)
            break;
    }
    vm->ctrl = CTRL_NONE;
    return last;
}
