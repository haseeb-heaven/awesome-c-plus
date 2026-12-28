/* fc_js_promise.cp — Promises, microtask queue, timers and async/await
 * (ucontext coroutines) for the fc_js engine. */
#define _XOPEN_SOURCE 600
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <ucontext.h>
#include <sys/time.h>
#include "fc_js_internal.hp"

static int vm_has_exc(fc_js_vm *v) { return v->has_exc; }
static fc_js_value vm_exc_value(fc_js_vm *v) { return v->exc_value; }
static void vm_clear_exc(fc_js_vm *v) { v->has_exc = 0; v->exc_value = fcjs_undef(); }

int64_t fcjs_now_ms(void) {
    struct timeval tv;
    gettimeofday(&tv, (void *)0);
    return (int64_t)tv.tv_sec * 1000 + (int64_t)tv.tv_usec / 1000;
}

void fcjs_report_exception(fc_js_vm *vm, const char *where) {
    if (vm == (fc_js_vm *)0 || !vm->has_exc)
        return;
    {
        uint32_t sid = fcjs_to_string_id(vm, vm->exc_value);
        fprintf(stderr, "Uncaught %s", fcjs_str_data(vm, sid));
        if (where != (const char *)0 && where[0] != '\0')
            fprintf(stderr, " (%s:%d)", where, vm->cur_line > 0 ? vm->cur_line : 1);
        else if (vm->cur_line > 0)
            fprintf(stderr, " (line %d)", vm->cur_line);
        fprintf(stderr, "\n");
        vm->has_exc = 0;
        vm->exc_value = fcjs_undef();
    }
}

fc_js_value fcjs_make_bound_native(fc_js_vm *vm, fc_js_native_fn fn, fc_js_value this_val, const char *name) {
    fc_js_value n = fcjs_new_native(vm, name, fn);
    uint32_t bid = fcjs_new_object_raw(vm, JSO_BOUND, vm->proto_function);
    fc_js_object *bo = fcjs_obj_by_id(vm, bid);
    if (bo == (fc_js_object *)0)
        return n;
    bo->bound_fn = fcjs_obj_id_of(n);
    bo->bound_this = this_val;
    bo->has_bound_this = 1;
    if (name != (const char *)0)
        bo->fn_name = fcjs_dupstr(name);
    return fcjs_obj_val(bid);
}

/* ---- microtask queue --------------------------------------------------- */

static void micro_push(fc_js_vm *vm, fcjs_microtask *m) {
    m->next = (fcjs_microtask *)0;
    if (vm->micro_tail != (fcjs_microtask *)0)
        vm->micro_tail->next = m;
    else
        vm->micro_head = m;
    vm->micro_tail = m;
}

void fcjs_enqueue_call(fc_js_vm *vm, fc_js_value fn, fc_js_value this_val,
                       fc_js_value *args, uint32_t argc) {
    fcjs_microtask *m = (fcjs_microtask *)calloc(1u, sizeof(fcjs_microtask));
    uint32_t i;
    if (m == (fcjs_microtask *)0)
        return;
    m->kind = 2;
    m->fn = fn;
    m->this_val = this_val;
    m->argc = argc > 4u ? 4u : argc;
    for (i = 0; i < m->argc; i++)
        m->args[i] = args[i];
    micro_push(vm, m);
}

static void enqueue_reaction(fc_js_vm *vm, fc_js_value on_ok, fc_js_value on_err,
                             fc_js_value next, fc_js_value value, int is_reject) {
    fcjs_microtask *m = (fcjs_microtask *)calloc(1u, sizeof(fcjs_microtask));
    if (m == (fcjs_microtask *)0)
        return;
    m->kind = 1;
    m->fn = on_ok;
    m->this_val = on_err;
    m->next_promise = next;
    m->value = value;
    m->is_reject = is_reject;
    micro_push(vm, m);
}

/* ---- promise objects --------------------------------------------------- */

fc_js_value fcjs_new_promise(fc_js_vm *vm) {
    uint32_t id = fcjs_new_object_raw(vm, JSO_PROMISE, vm->proto_promise);
    fc_js_value reactions = fcjs_new_array(vm);
    fc_js_object *o = fcjs_obj_by_id(vm, id);
    if (o == (fc_js_object *)0)
        return fcjs_undef();
    o->promise_state = 0;
    o->promise_result = fcjs_undef();
    o->promise_reactions = reactions;
    return fcjs_obj_val(id);
}

static void promise_attach_reaction(fc_js_vm *vm, fc_js_value promise,
                                    fc_js_value on_ok, fc_js_value on_err,
                                    fc_js_value next) {
    fc_js_object *o = fcjs_obj_of(vm, promise);
    if (o == (fc_js_object *)0 || o->kind != JSO_PROMISE)
        return;
    if (o->promise_state == 0) {
        fc_js_value r = fcjs_new_object(vm);
        uint32_t rid = fcjs_obj_id_of(r);
        fcjs_def_prop(vm, rid, "f", on_ok);
        fcjs_def_prop(vm, rid, "r", on_err);
        fcjs_def_prop(vm, rid, "next", next);
        fcjs_array_push(vm, o->promise_reactions, r);
        return;
    }
    enqueue_reaction(vm, on_ok, on_err, next, o->promise_result, o->promise_state == 2);
}

static void promise_settle_internal(fc_js_vm *vm, fc_js_value promise, fc_js_value value, int is_reject) {
    fc_js_object *o = fcjs_obj_of(vm, promise);
    uint32_t i;
    fc_js_value reactions;
    uint32_t len;
    if (o == (fc_js_object *)0 || o->kind != JSO_PROMISE)
        return;
    if (o->promise_state != 0)
        return;
    o->promise_state = is_reject ? 2 : 1;
    o->promise_result = value;
    reactions = o->promise_reactions;
    len = fcjs_array_length(vm, reactions);
    for (i = 0; i < len; i++) {
        fc_js_value r = fcjs_array_get(vm, reactions, i);
        fc_js_value f = fcjs_get_prop_cstr(vm, r, "f");
        fc_js_value rr = fcjs_get_prop_cstr(vm, r, "r");
        fc_js_value nx = fcjs_get_prop_cstr(vm, r, "next");
        enqueue_reaction(vm, f, rr, nx, value, is_reject);
    }
    fcjs_array_set_len(vm, fcjs_obj_id_of(reactions), 0u);
}

static fc_js_value promise_resolve_cb(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac);
static fc_js_value promise_reject_cb(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac);

void fcjs_promise_settle(fc_js_vm *vm, fc_js_value promise, fc_js_value value, int is_reject) {
    fc_js_object *o = fcjs_obj_of(vm, promise);
    if (o == (fc_js_object *)0 || o->kind != JSO_PROMISE || o->promise_state != 0)
        return;
    if (!is_reject && fcjs_is_object_val(value)) {
        fc_js_object *vo = fcjs_obj_of(vm, value);
        if (vo != (fc_js_object *)0 && vo->kind == JSO_PROMISE) {
            if (fcjs_obj_id_of(value) == fcjs_obj_id_of(promise)) {
                fcjs_type_error(vm, "Chaining cycle detected for promise");
                {
                    fc_js_value exc = vm->exc_value;
                    vm->has_exc = 0;
                    promise_settle_internal(vm, promise, exc, 1);
                }
                return;
            }
            {
                fc_js_value resfn = fcjs_make_bound_native(vm, promise_resolve_cb, promise, "resolve");
                fc_js_value rejfn = fcjs_make_bound_native(vm, promise_reject_cb, promise, "reject");
                fc_js_value fargs[2];
                fc_js_value thenfn = fcjs_get_prop_cstr(vm, value, "then");
                if (fcjs_is_function(vm, thenfn)) {
                    fargs[0] = resfn;
                    fargs[1] = rejfn;
                    fcjs_call(vm, thenfn, value, fargs, 2u);
                    if (vm->has_exc) {
                        fc_js_value exc = vm->exc_value;
                        vm->has_exc = 0;
                        promise_settle_internal(vm, promise, exc, 1);
                    }
                } else {
                    promise_settle_internal(vm, promise, value, 0);
                }
            }
            return;
        }
        if (vo != (fc_js_object *)0) {
            fc_js_value thenfn = fcjs_get_prop_cstr(vm, value, "then");
            if (fcjs_is_function(vm, thenfn)) {
                fc_js_value resfn = fcjs_make_bound_native(vm, promise_resolve_cb, promise, "resolve");
                fc_js_value rejfn = fcjs_make_bound_native(vm, promise_reject_cb, promise, "reject");
                fc_js_value fargs[2];
                fargs[0] = resfn;
                fargs[1] = rejfn;
                fcjs_call(vm, thenfn, value, fargs, 2u);
                if (vm->has_exc) {
                    fc_js_value exc = vm->exc_value;
                    vm->has_exc = 0;
                    promise_settle_internal(vm, promise, exc, 1);
                }
                return;
            }
        }
    }
    promise_settle_internal(vm, promise, value, is_reject);
}

fc_js_value fcjs_promise_resolve_value(fc_js_vm *vm, fc_js_value v) {
    fc_js_object *o = fcjs_obj_of(vm, v);
    if (o != (fc_js_object *)0 && o->kind == JSO_PROMISE)
        return v;
    {
        fc_js_value p = fcjs_new_promise(vm);
        fcjs_promise_settle(vm, p, v, 0);
        return p;
    }
}

static fc_js_value promise_resolve_cb(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fcjs_promise_settle(vm, t, arg_at(a, ac, 0), 0);
    return fcjs_undef();
}

static fc_js_value promise_reject_cb(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fcjs_promise_settle(vm, t, arg_at(a, ac, 0), 1);
    return fcjs_undef();
}

static fc_js_value promise_then_fn(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fc_js_object *o = fcjs_obj_of(vm, t);
    fc_js_value next;
    if (o == (fc_js_object *)0 || o->kind != JSO_PROMISE)
        return fcjs_undef();
    next = fcjs_new_promise(vm);
    promise_attach_reaction(vm, t, arg_at(a, ac, 0), arg_at(a, ac, 1), next);
    return next;
}

static fc_js_value promise_catch_fn(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fc_js_value fargs[2];
    fargs[0] = fcjs_undef();
    fargs[1] = arg_at(a, ac, 0);
    return promise_then_fn(vm, t, fargs, 2u);
}

static fc_js_value promise_finally_fn(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fc_js_value fargs[2];
    fargs[0] = arg_at(a, ac, 0);
    fargs[1] = arg_at(a, ac, 0);
    return promise_then_fn(vm, t, fargs, 2u);
}

static fc_js_value promise_ctor_fn(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fc_js_value p = fcjs_new_promise(vm);
    fc_js_value exec = arg_at(a, ac, 0);
    fc_js_value resfn;
    fc_js_value rejfn;
    fc_js_value fargs[2];
    (void)t;
    resfn = fcjs_make_bound_native(vm, promise_resolve_cb, p, "resolve");
    rejfn = fcjs_make_bound_native(vm, promise_reject_cb, p, "reject");
    if (!fcjs_is_function(vm, exec)) {
        fcjs_type_error(vm, "Promise resolver is not a function");
        {
            fc_js_value exc = vm->exc_value;
            vm->has_exc = 0;
            fcjs_promise_settle(vm, p, exc, 1);
        }
        return p;
    }
    fargs[0] = resfn;
    fargs[1] = rejfn;
    fcjs_call(vm, exec, fcjs_undef(), fargs, 2u);
    if (vm->has_exc) {
        fc_js_value exc = vm->exc_value;
        vm->has_exc = 0;
        fcjs_promise_settle(vm, p, exc, 1);
    }
    return p;
}

static fc_js_value promise_resolve_static(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    (void)t;
    return fcjs_promise_resolve_value(vm, arg_at(a, ac, 0));
}

static fc_js_value promise_reject_static(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fc_js_value p;
    (void)t;
    p = fcjs_new_promise(vm);
    fcjs_promise_settle(vm, p, arg_at(a, ac, 0), 1);
    return p;
}

static fc_js_value promise_all_handler(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fc_js_value state = fcjs_get_prop_cstr(vm, t, "__state");
    fc_js_value idxv = fcjs_get_prop_cstr(vm, t, "__i");
    uint32_t idx = fcjs_to_uint(vm, idxv);
    fc_js_value results = fcjs_get_prop_cstr(vm, state, "results");
    fc_js_value remv = fcjs_get_prop_cstr(vm, state, "remaining");
    double rem = fcjs_to_number(vm, remv) - 1.0;
    fcjs_set_index(vm, results, idx, arg_at(a, ac, 0));
    fcjs_set_prop_cstr(vm, state, "remaining", fcjs_num(rem));
    if (rem <= 0.0) {
        fc_js_value resolve = fcjs_get_prop_cstr(vm, state, "resolve");
        fc_js_value fargs[1];
        fargs[0] = results;
        fcjs_call(vm, resolve, fcjs_undef(), fargs, 1u);
    }
    return fcjs_undef();
}

static fc_js_value promise_all_fn(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fc_js_value items = arg_at(a, ac, 0);
    fc_js_value p = fcjs_new_promise(vm);
    fc_js_object *io = fcjs_obj_of(vm, items);
    uint32_t n = 0u, i;
    fc_js_value results;
    fc_js_value state;
    fc_js_value reject;
    (void)t;
    if (io == (fc_js_object *)0 || io->kind != JSO_ARRAY) {
        fcjs_type_error(vm, "Promise.all expects an array");
        {
            fc_js_value exc = vm->exc_value;
            vm->has_exc = 0;
            fcjs_promise_settle(vm, p, exc, 1);
        }
        return p;
    }
    n = io->length;
    results = fcjs_new_array_with(vm, n);
    if (n == 0u) {
        fcjs_promise_settle(vm, p, results, 0);
        return p;
    }
    state = fcjs_new_object(vm);
    reject = fcjs_make_bound_native(vm, promise_reject_cb, p, "reject");
    fcjs_def_prop(vm, fcjs_obj_id_of(state), "results", results);
    fcjs_def_prop(vm, fcjs_obj_id_of(state), "remaining", fcjs_num((double)n));
    fcjs_def_prop(vm, fcjs_obj_id_of(state), "resolve",
                  fcjs_make_bound_native(vm, promise_resolve_cb, p, "resolve"));
    for (i = 0u; i < n; i++) {
        fc_js_value item = fcjs_array_get(vm, items, i);
        fc_js_value ip = fcjs_promise_resolve_value(vm, item);
        fc_js_value ctx = fcjs_new_object(vm);
        fc_js_value h;
        fc_js_value thenfn;
        fc_js_value fargs[2];
        fcjs_def_prop(vm, fcjs_obj_id_of(ctx), "__state", state);
        fcjs_def_prop(vm, fcjs_obj_id_of(ctx), "__i", fcjs_num((double)i));
        h = fcjs_make_bound_native(vm, promise_all_handler, ctx, "all");
        thenfn = fcjs_get_prop_cstr(vm, ip, "then");
        fargs[0] = h;
        fargs[1] = reject;
        if (fcjs_is_function(vm, thenfn))
            fcjs_call(vm, thenfn, ip, fargs, 2u);
    }
    return p;
}

static fc_js_value promise_race_fn(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fc_js_value items = arg_at(a, ac, 0);
    fc_js_value p = fcjs_new_promise(vm);
    fc_js_object *io = fcjs_obj_of(vm, items);
    uint32_t n, i;
    fc_js_value resfn;
    fc_js_value rejfn;
    (void)t;
    if (io == (fc_js_object *)0 || io->kind != JSO_ARRAY)
        return p;
    n = io->length;
    resfn = fcjs_make_bound_native(vm, promise_resolve_cb, p, "resolve");
    rejfn = fcjs_make_bound_native(vm, promise_reject_cb, p, "reject");
    for (i = 0; i < n; i++) {
        fc_js_value ip = fcjs_promise_resolve_value(vm, fcjs_array_get(vm, items, i));
        fc_js_value thenfn = fcjs_get_prop_cstr(vm, ip, "then");
        fc_js_value fargs[2];
        fargs[0] = resfn;
        fargs[1] = rejfn;
        if (fcjs_is_function(vm, thenfn))
            fcjs_call(vm, thenfn, ip, fargs, 2u);
    }
    return p;
}

int fcjs_run_microtasks(fc_js_vm *vm) {
    int ran = 0;
    int guard = 0;
    while (vm->micro_head != (fcjs_microtask *)0 && guard++ < 200000) {
        fcjs_microtask *m = vm->micro_head;
        vm->micro_head = m->next;
        if (vm->micro_head == (fcjs_microtask *)0)
            vm->micro_tail = (fcjs_microtask *)0;
        if (m->kind == 2) {
            fcjs_call(vm, m->fn, m->this_val, m->args, m->argc);
            if (vm->has_exc)
                fcjs_report_exception(vm, "microtask");
        } else if (m->kind == 1) {
            fc_js_value handler = m->is_reject ? m->this_val : m->fn;
            if (!fcjs_is_function(vm, handler)) {
                fcjs_promise_settle(vm, m->next_promise, m->value, m->is_reject);
            } else {
                fc_js_value fargs[1];
                fc_js_value r;
                fargs[0] = m->value;
                r = fcjs_call(vm, handler, fcjs_undef(), fargs, 1u);
                if (vm->has_exc) {
                    fc_js_value exc = vm->exc_value;
                    vm->has_exc = 0;
                    fcjs_promise_settle(vm, m->next_promise, exc, 1);
                } else {
                    fcjs_promise_settle(vm, m->next_promise, r, 0);
                }
            }
        }
        free(m);
        ran++;
    }
    return ran;
}

/* ---- timers ------------------------------------------------------------ */

static fc_js_value set_timer_impl(fc_js_vm *vm, fc_js_value *a, uint32_t ac, int repeat) {
    fcjs_timer *t = (fcjs_timer *)calloc(1u, sizeof(fcjs_timer));
    int delay;
    uint32_t i, n = 0u;
    if (t == (fcjs_timer *)0)
        return fcjs_num(0.0);
    delay = fcjs_to_int(vm, arg_at(a, ac, 1));
    if (delay < 0) delay = 0;
    t->id = ++vm->timer_seq;
    t->seq = (int64_t)t->id;
    t->due_ms = fcjs_now_ms() + (int64_t)delay;
    t->interval_ms = repeat ? (delay > 0 ? delay : 1) : 0;
    t->fn = arg_at(a, ac, 0);
    t->cleared = 0;
    for (i = 2u; i < ac && n < 4u; i++)
        t->args[n++] = a[i];
    t->argc = n;
    t->next = vm->timers;
    vm->timers = t;
    return fcjs_num((double)t->id);
}

static fc_js_value global_settimeout(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    (void)t;
    return set_timer_impl(vm, a, ac, 0);
}

static fc_js_value global_setinterval(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    (void)t;
    return set_timer_impl(vm, a, ac, 1);
}

static fc_js_value clear_timer_impl(fc_js_vm *vm, fc_js_value *a, uint32_t ac) {
    int id = fcjs_to_int(vm, arg_at(a, ac, 0));
    fcjs_timer *t = vm->timers;
    while (t != (fcjs_timer *)0) {
        if (t->id == id) {
            t->cleared = 1;
            break;
        }
        t = t->next;
    }
    return fcjs_undef();
}

static fc_js_value global_cleartimeout(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    (void)t;
    return clear_timer_impl(vm, a, ac);
}

static fc_js_value global_queuemicrotask(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    (void)t;
    if (fcjs_is_function(vm, arg_at(a, ac, 0)))
        fcjs_enqueue_call(vm, arg_at(a, ac, 0), fcjs_undef(), (fc_js_value *)0, 0u);
    return fcjs_undef();
}

void fcjs_timers_drop(fc_js_vm *vm) {
    fcjs_timer *t = vm->timers;
    while (t != (fcjs_timer *)0) {
        fcjs_timer *next = t->next;
        free(t);
        t = next;
    }
    vm->timers = (fcjs_timer *)0;
    while (vm->micro_head != (fcjs_microtask *)0) {
        fcjs_microtask *m = vm->micro_head;
        vm->micro_head = m->next;
        free(m);
    }
    vm->micro_tail = (fcjs_microtask *)0;
}

int fcjs_drain_impl(fc_js_vm *vm, int64_t budget_ms) {
    int64_t start = fcjs_now_ms();
    int64_t budget = budget_ms > 0 ? budget_ms : 50;
    int ran = 0;
    int guard = 0;
    if (vm == (fc_js_vm *)0)
        return 0;
    while (guard++ < 2000) {
        int m = fcjs_run_microtasks(vm);
        ran += m;
        if (fcjs_now_ms() - start > budget && ran > 0 && m == 0)
            break;
        {
            fcjs_timer *t = vm->timers;
            fcjs_timer *best;
            int found = 0;
            int64_t now = fcjs_now_ms();
            if (t == (fcjs_timer *)0)
                break;
            best = t;
            while (t != (fcjs_timer *)0) {
                if (!t->cleared) {
                    if (!found || t->due_ms < best->due_ms ||
                        (t->due_ms == best->due_ms && t->seq < best->seq)) {
                        best = t;
                        found = 1;
                    }
                }
                t = t->next;
            }
            if (!found)
                break;
            if (best->due_ms > now) {
                int64_t wait = best->due_ms - now;
                int64_t rem = budget - (now - start);
                if (wait > rem)
                    break;
            }
            {
                fc_js_value fn = best->fn;
                fc_js_value fargs[4];
                uint32_t i;
                for (i = 0; i < best->argc; i++)
                    fargs[i] = best->args[i];
                if (best->interval_ms > 0) {
                    best->due_ms = now + best->interval_ms;
                    best->seq = (int64_t)(++vm->timer_seq);
                } else {
                    best->cleared = 1;
                }
                if (fcjs_is_function(vm, fn)) {
                    fcjs_call(vm, fn, fcjs_undef(), fargs, best->argc);
                    if (vm->has_exc)
                        fcjs_report_exception(vm, "timer");
                    ran++;
                }
            }
        }
        if (fcjs_now_ms() - start > budget && guard > 20)
            break;
    }
    return ran;
}

/* ---- async/await coroutines ------------------------------------------- */

typedef struct fcjs_coro {
    ucontext_t ctx;
    ucontext_t resume_ctx;
    char *stack;
    fc_js_vm *vm;
    uint32_t fn_id;
    fc_js_value this_val;
    fc_js_value args[16];
    uint32_t argc;
    fc_js_value promise;
    fc_js_value result;
    fc_js_value thrown;
    fc_js_value resume_value;
    int resume_reject;
    int finished;
    int failed;
    int id;
    struct fcjs_coro *prev;
} fcjs_coro;

static fcjs_coro * CPLUS_NULLABLE g_coro_launch = (fcjs_coro *)0;

static void coro_entry(void) {
    fcjs_coro * CPLUS_NULLABLE c = g_coro_launch;
    fc_js_vm *vm;
    fc_js_value r;
    if (c == (fcjs_coro *)0)
        return;
    vm = c->vm;
    vm->cur_coro = (void *)c;
    r = fcjs_exec_function_body(vm, c->fn_id, c->this_val, c->args, c->argc);
    if (vm->has_exc) {
        c->failed = 1;
        c->thrown = vm->exc_value;
        vm->has_exc = 0;
        vm->exc_value = fcjs_undef();
    } else {
        c->result = r;
    }
    c->finished = 1;
    vm->cur_coro = (void *)c->prev;
    swapcontext(&c->ctx, &c->resume_ctx);
}

static void coro_finish_cleanup(fc_js_vm *vm, fcjs_coro *c) {
    if (c->id >= 0 && (uint32_t)c->id < vm->coro_count)
        vm->coro_table[c->id] = (void *)0;
    if (c->failed)
        fcjs_promise_settle(vm, c->promise, c->thrown, 1);
    else
        fcjs_promise_settle(vm, c->promise, c->result, 0);
    if (c->stack != (char *)0)
        free(c->stack);
    free(c);
}

static fc_js_value coro_resume_common(fc_js_vm *vm, fc_js_value t, fc_js_value v, int is_reject) {
    fc_js_value idv = fcjs_get_prop_cstr(vm, t, "__coro");
    int id = fcjs_to_int(vm, idv);
    fcjs_coro *c;
    if (id < 0 || (uint32_t)id >= vm->coro_count)
        return fcjs_undef();
    c = (fcjs_coro *)vm->coro_table[id];
    if (c == (fcjs_coro *)0 || c->finished)
        return fcjs_undef();
    c->resume_value = v;
    c->resume_reject = is_reject;
    c->prev = (fcjs_coro *)vm->cur_coro;
    vm->cur_coro = (void *)c;
    swapcontext(&c->resume_ctx, &c->ctx);
    vm->cur_coro = (void *)c->prev;
    if (c->finished)
        coro_finish_cleanup(vm, c);
    return fcjs_undef();
}

static fc_js_value coro_resume_ok(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    return coro_resume_common(vm, t, arg_at(a, ac, 0), 0);
}

static fc_js_value coro_resume_err(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    return coro_resume_common(vm, t, arg_at(a, ac, 0), 1);
}

fc_js_value fcjs_await_value(fc_js_vm *vm, fc_js_value v) {
    fcjs_coro *c = (fcjs_coro *)vm->cur_coro;
    if (c == (fcjs_coro *)0) {
        fc_js_object *o = fcjs_obj_of(vm, v);
        if (o != (fc_js_object *)0 && o->kind == JSO_PROMISE) {
            int guard = 0;
            while (o->promise_state == 0 && guard++ < 100000)
                fcjs_run_microtasks(vm);
            if (o->promise_state == 2) {
                fcjs_throw(vm, o->promise_result);
                return fcjs_undef();
            }
            return o->promise_result;
        }
        return v;
    }
    {
        fc_js_value p = fcjs_promise_resolve_value(vm, v);
        fc_js_value state = fcjs_new_object(vm);
        fc_js_value okfn;
        fc_js_value errfn;
        fc_js_value thenfn;
        fc_js_value fargs[2];
        fcjs_def_prop(vm, fcjs_obj_id_of(state), "__coro", fcjs_num((double)c->id));
        okfn = fcjs_make_bound_native(vm, coro_resume_ok, state, "await_ok");
        errfn = fcjs_make_bound_native(vm, coro_resume_err, state, "await_err");
        thenfn = fcjs_get_prop_cstr(vm, p, "then");
        fargs[0] = okfn;
        fargs[1] = errfn;
        if (fcjs_is_function(vm, thenfn))
            fcjs_call(vm, thenfn, p, fargs, 2u);
        c->resume_value = fcjs_undef();
        c->resume_reject = 0;
        vm->cur_coro = (void *)c->prev;
        swapcontext(&c->ctx, &c->resume_ctx);
        vm->cur_coro = (void *)c;
        if (c->resume_reject) {
            fcjs_throw(vm, c->resume_value);
            return fcjs_undef();
        }
        return c->resume_value;
    }
}

fc_js_value fcjs_async_call(fc_js_vm *vm, uint32_t fn_id, fc_js_value this_val,
                            fc_js_value *args, uint32_t argc) {
    fc_js_value promise = fcjs_new_promise(vm);
    fcjs_coro *c = (fcjs_coro *)calloc(1u, sizeof(fcjs_coro));
    int id;
    uint32_t i;
    if (c == (fcjs_coro *)0)
        return promise;
    c->vm = vm;
    c->fn_id = fn_id;
    c->this_val = this_val;
    c->argc = argc > 16u ? 16u : argc;
    for (i = 0; i < c->argc; i++)
        c->args[i] = args[i];
    c->promise = promise;
    c->result = fcjs_undef();
    c->thrown = fcjs_undef();
    c->resume_value = fcjs_undef();
    c->stack = (char *)malloc(262144u);
    if (c->stack == (char *)0) {
        free(c);
        return promise;
    }
    if (vm->coro_count >= vm->coro_cap) {
        uint32_t ncap = vm->coro_cap == 0u ? 16u : vm->coro_cap * 2u;
        void **nt = (void **)realloc(vm->coro_table, (size_t)ncap * sizeof(void *));
        if (nt == (void **)0) {
            free(c->stack);
            free(c);
            return promise;
        }
        memset(nt + vm->coro_cap, 0, (size_t)(ncap - vm->coro_cap) * sizeof(void *));
        vm->coro_table = nt;
        vm->coro_cap = ncap;
    }
    id = (int)vm->coro_count;
    vm->coro_count++;
    vm->coro_table[id] = (void *)c;
    c->id = id;
    getcontext(&c->ctx);
    c->ctx.uc_stack.ss_sp = c->stack;
    c->ctx.uc_stack.ss_size = 262144u;
    c->ctx.uc_link = &c->resume_ctx;
    makecontext(&c->ctx, coro_entry, 0);
    c->prev = (fcjs_coro *)vm->cur_coro;
    g_coro_launch = c;
    vm->cur_coro = (void *)c;
    swapcontext(&c->resume_ctx, &c->ctx);
    vm->cur_coro = (void *)c->prev;
    if (c->finished)
        coro_finish_cleanup(vm, c);
    return promise;
}

fc_js_value fcjs_json_promise(fc_js_vm *vm, fc_js_value text) {
    uint32_t sid = fcjs_to_string_id(vm, text);
    fc_js_value parsed = fcjs_json_parse(vm, fcjs_str_data(vm, sid), fcjs_str_len(vm, sid));
    int had = vm_has_exc(vm);
    fc_js_value exc = had ? vm_exc_value(vm) : fcjs_undef();
    fc_js_value p;
    if (had) vm_clear_exc(vm);
    p = fcjs_new_promise(vm);
    if (had)
        fcjs_promise_settle(vm, p, exc, 1);
    else
        fcjs_promise_settle(vm, p, parsed, 0);
    return p;
}

/* ---- init -------------------------------------------------------------- */

void fcjs_init_promise(fc_js_vm *vm) {
    fc_js_value c;
    vm->proto_promise = fcjs_new_object_raw(vm, JSO_PLAIN, vm->proto_object);
    def_method(vm, vm->proto_promise, "then", promise_then_fn);
    def_method(vm, vm->proto_promise, "catch", promise_catch_fn);
    def_method(vm, vm->proto_promise, "finally", promise_finally_fn);
    c = fcjs_new_native(vm, "Promise", promise_ctor_fn);
    fcjs_def_prop(vm, fcjs_obj_id_of(c), "prototype", fcjs_obj_val(vm->proto_promise));
    fcjs_def_prop(vm, vm->proto_promise, "constructor", c);
    fcjs_def_prop(vm, fcjs_obj_id_of(c), "resolve", fcjs_new_native(vm, "resolve", promise_resolve_static));
    fcjs_def_prop(vm, fcjs_obj_id_of(c), "reject", fcjs_new_native(vm, "reject", promise_reject_static));
    fcjs_def_prop(vm, fcjs_obj_id_of(c), "all", fcjs_new_native(vm, "all", promise_all_fn));
    fcjs_def_prop(vm, fcjs_obj_id_of(c), "race", fcjs_new_native(vm, "race", promise_race_fn));
    vm->ctor_promise = fcjs_obj_id_of(c);
    fcjs_global_set(vm, "Promise", c);
    fcjs_global_set(vm, "setTimeout", fcjs_new_native(vm, "setTimeout", global_settimeout));
    fcjs_global_set(vm, "setInterval", fcjs_new_native(vm, "setInterval", global_setinterval));
    fcjs_global_set(vm, "clearTimeout", fcjs_new_native(vm, "clearTimeout", global_cleartimeout));
    fcjs_global_set(vm, "clearInterval", fcjs_new_native(vm, "clearInterval", global_cleartimeout));
    fcjs_global_set(vm, "queueMicrotask", fcjs_new_native(vm, "queueMicrotask", global_queuemicrotask));
    fcjs_global_set(vm, "requestAnimationFrame", fcjs_new_native(vm, "requestAnimationFrame", global_settimeout));
}
