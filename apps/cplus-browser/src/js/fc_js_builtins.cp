/* fc_js_builtins.cp — standard library + public fc_js.hp API for the
 * cplus-browser JavaScript engine.
 *
 * Implements Object, Array, String, Number, Math, JSON, Date, Error, console
 * and the global helper functions on top of the value model and interpreter.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include <ctype.h>
#include <time.h>
#include "fc_js_internal.hp"

/* ---- common helpers ---------------------------------------------------- */

uint32_t prop_index_name(fc_js_vm *vm, fc_js_value key) {
    if (fcjs_is_number(key)) {
        char buf[48];
        fcjs_value_format_number(fcjs_num_of(key), buf, sizeof(buf));
        return fcjs_intern_cstr(vm, buf);
    }
    return fcjs_to_string_id(vm, key);
}

int tag_is_true(fc_js_value v) { return v == FCJS_TAG_TRUE; }

fc_js_value arg_at(fc_js_value *args, uint32_t argc, uint32_t i) {
    if (args == (fc_js_value *)0 || i >= argc)
        return fcjs_undef();
    return args[i];
}

void def_method(fc_js_vm *vm, uint32_t proto, const char *name, fc_js_native_fn fn) {
    fcjs_def_prop(vm, proto, name, fcjs_new_native(vm, name, fn));
}

uint32_t this_str_id(fc_js_vm *vm, fc_js_value this_val) {
    return fcjs_to_string_id(vm, this_val);
}

fc_js_object *this_array(fc_js_vm *vm, fc_js_value this_val) {
    fc_js_object *o = fcjs_obj_of(vm, this_val);
    if (o != (fc_js_object *)0 && o->kind == JSO_ARRAY)
        return o;
    return (fc_js_object *)0;
}

double this_num(fc_js_vm *vm, fc_js_value this_val) {
    return fcjs_to_number(vm, this_val);
}

fc_js_value bool_val(int b) { return fcjs_bool(b); }

/* ---- Math -------------------------------------------------------------- */

fc_js_value math_abs(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    (void)t; return fcjs_num(fabs(fcjs_to_number(vm, arg_at(a, ac, 0))));
}
fc_js_value math_floor(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    (void)t; return fcjs_num(floor(fcjs_to_number(vm, arg_at(a, ac, 0))));
}
fc_js_value math_ceil(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    (void)t; return fcjs_num(ceil(fcjs_to_number(vm, arg_at(a, ac, 0))));
}
fc_js_value math_round(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    double x = fcjs_to_number(vm, arg_at(a, ac, 0));
    (void)t;
    return fcjs_num(floor(x + 0.5));
}
fc_js_value math_trunc(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    (void)t; return fcjs_num(trunc(fcjs_to_number(vm, arg_at(a, ac, 0))));
}
fc_js_value math_sqrt(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    (void)t; return fcjs_num(sqrt(fcjs_to_number(vm, arg_at(a, ac, 0))));
}
fc_js_value math_pow(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    (void)t;
    return fcjs_num(pow(fcjs_to_number(vm, arg_at(a, ac, 0)),
                        fcjs_to_number(vm, arg_at(a, ac, 1))));
}
fc_js_value math_min(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    double m = INFINITY;
    uint32_t i;
    (void)t;
    for (i = 0; i < ac; i++) {
        double v = fcjs_to_number(vm, a[i]);
        if (isnan(v)) return fcjs_num(NAN);
        if (v < m) m = v;
    }
    return fcjs_num(m);
}
fc_js_value math_max(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    double m = -INFINITY;
    uint32_t i;
    (void)t;
    for (i = 0; i < ac; i++) {
        double v = fcjs_to_number(vm, a[i]);
        if (isnan(v)) return fcjs_num(NAN);
        if (v > m) m = v;
    }
    return fcjs_num(m);
}
fc_js_value math_random(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    uint64_t x;
    (void)t; (void)a; (void)ac;
    x = vm->rng_state;
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    vm->rng_state = x;
    return fcjs_num((double)(x >> 11) / 9007199254740992.0);
}
fc_js_value math_sin(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    (void)t; return fcjs_num(sin(fcjs_to_number(vm, arg_at(a, ac, 0))));
}
fc_js_value math_cos(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    (void)t; return fcjs_num(cos(fcjs_to_number(vm, arg_at(a, ac, 0))));
}
fc_js_value math_tan(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    (void)t; return fcjs_num(tan(fcjs_to_number(vm, arg_at(a, ac, 0))));
}
fc_js_value math_atan(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    (void)t; return fcjs_num(atan(fcjs_to_number(vm, arg_at(a, ac, 0))));
}
fc_js_value math_atan2(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    (void)t;
    return fcjs_num(atan2(fcjs_to_number(vm, arg_at(a, ac, 0)),
                          fcjs_to_number(vm, arg_at(a, ac, 1))));
}
fc_js_value math_log(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    (void)t; return fcjs_num(log(fcjs_to_number(vm, arg_at(a, ac, 0))));
}
fc_js_value math_log2(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    (void)t; return fcjs_num(log2(fcjs_to_number(vm, arg_at(a, ac, 0))));
}
fc_js_value math_log10(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    (void)t; return fcjs_num(log10(fcjs_to_number(vm, arg_at(a, ac, 0))));
}
fc_js_value math_exp(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    (void)t; return fcjs_num(exp(fcjs_to_number(vm, arg_at(a, ac, 0))));
}
fc_js_value math_sign(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    double x = fcjs_to_number(vm, arg_at(a, ac, 0));
    (void)t;
    if (isnan(x)) return fcjs_num(NAN);
    return fcjs_num(x > 0.0 ? 1.0 : (x < 0.0 ? -1.0 : x));
}

/* ---- parseFloat / parseInt --------------------------------------------- */

fc_js_value native_parsefloat(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    uint32_t sid = fcjs_to_string_id(vm, arg_at(a, ac, 0));
    const char *s = fcjs_str_data(vm, sid);
    char *end = (char *)s;
    double d;
    (void)t;
    while (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r')
        s++;
    if (strncmp(s, "Infinity", 8) == 0 || strncmp(s, "+Infinity", 9) == 0)
        return fcjs_num(INFINITY);
    if (strncmp(s, "-Infinity", 9) == 0)
        return fcjs_num(-INFINITY);
    d = strtod(s, &end);
    if (end == s)
        return fcjs_num(NAN);
    return fcjs_num(d);
}

fc_js_value native_parseint(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    uint32_t sid = fcjs_to_string_id(vm, arg_at(a, ac, 0));
    const char *s = fcjs_str_data(vm, sid);
    int radix = fcjs_to_int(vm, arg_at(a, ac, 1));
    int sign = 1;
    double acc = 0.0;
    int any = 0;
    (void)t;
    while (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r')
        s++;
    if (*s == '-') { sign = -1; s++; }
    else if (*s == '+') s++;
    if ((radix == 0 || radix == 16) && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        radix = 16;
        s += 2;
    }
    if (radix == 0)
        radix = 10;
    if (radix < 2 || radix > 36)
        return fcjs_num(NAN);
    for (;;) {
        int d;
        unsigned char c = (unsigned char)*s;
        if (c >= '0' && c <= '9') d = (int)(c - '0');
        else if (c >= 'a' && c <= 'z') d = (int)(c - 'a') + 10;
        else if (c >= 'A' && c <= 'Z') d = (int)(c - 'A') + 10;
        else break;
        if (d >= radix) break;
        acc = acc * (double)radix + (double)d;
        any = 1;
        s++;
    }
    if (!any)
        return fcjs_num(NAN);
    return fcjs_num(sign < 0 ? -acc : acc);
}

fc_js_value native_isnan(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    (void)t;
    return fcjs_bool(isnan(fcjs_to_number(vm, arg_at(a, ac, 0))));
}

fc_js_value native_isfinite(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    double d = fcjs_to_number(vm, arg_at(a, ac, 0));
    (void)t;
    return fcjs_bool(!isnan(d) && !isinf(d));
}

/* ---- String ------------------------------------------------------------ */

fc_js_value native_string_ctor(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    uint32_t sid = this_str_id(vm, arg_at(a, ac, 0));
    (void)t;
    if (ac == 0u)
        return fcjs_cstr(vm, "");
    return fcjs_str_id(vm, sid);
}

fc_js_value str_charat(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    uint32_t sid = this_str_id(vm, t);
    fc_js_string *s = fcjs_string_at(vm, sid);
    int idx = fcjs_to_int(vm, arg_at(a, ac, 0));
    if (s == (fc_js_string *)0 || idx < 0 || (uint32_t)idx >= s->len)
        return fcjs_cstr(vm, "");
    return fcjs_str(vm, s->data + idx, 1u);
}

fc_js_value str_charcodeat(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    uint32_t sid = this_str_id(vm, t);
    fc_js_string *s = fcjs_string_at(vm, sid);
    int idx = fcjs_to_int(vm, arg_at(a, ac, 0));
    if (s == (fc_js_string *)0 || idx < 0 || (uint32_t)idx >= s->len)
        return fcjs_num(NAN);
    return fcjs_num((double)(unsigned char)s->data[idx]);
}

fc_js_value str_codepointat(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    return str_charcodeat(vm, t, a, ac);
}

fc_js_value str_indexof(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    uint32_t sid = this_str_id(vm, t);
    uint32_t ssid = fcjs_to_string_id(vm, arg_at(a, ac, 0));
    const char *hay = fcjs_str_data(vm, sid);
    uint32_t hlen = fcjs_str_len(vm, sid);
    const char *ned = fcjs_str_data(vm, ssid);
    uint32_t nlen = fcjs_str_len(vm, ssid);
    int from = fcjs_to_int(vm, arg_at(a, ac, 1));
    uint32_t i;
    if (from < 0) from = 0;
    if (nlen == 0u)
        return fcjs_num((double)((uint32_t)from <= hlen ? (uint32_t)from : hlen));
    for (i = (uint32_t)from; i + nlen <= hlen; i++) {
        if (memcmp(hay + i, ned, nlen) == 0)
            return fcjs_num((double)i);
    }
    return fcjs_num(-1.0);
}

fc_js_value str_lastindexof(fc_js_vm *fc_js_vm_unused, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fc_js_vm *vm = fc_js_vm_unused;
    uint32_t sid = this_str_id(vm, t);
    uint32_t ssid = fcjs_to_string_id(vm, arg_at(a, ac, 0));
    const char *hay = fcjs_str_data(vm, sid);
    uint32_t hlen = fcjs_str_len(vm, sid);
    const char *ned = fcjs_str_data(vm, ssid);
    uint32_t nlen = fcjs_str_len(vm, ssid);
    int i;
    if (nlen > hlen)
        return fcjs_num(-1.0);
    for (i = (int)(hlen - nlen); i >= 0; i--) {
        if (memcmp(hay + i, ned, nlen) == 0)
            return fcjs_num((double)i);
    }
    return fcjs_num(-1.0);
}

fc_js_value str_includes(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fc_js_value r = str_indexof(vm, t, a, ac);
    return fcjs_bool(fcjs_to_number(vm, r) >= 0.0);
}

fc_js_value str_startswith(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    uint32_t sid = this_str_id(vm, t);
    uint32_t ssid = fcjs_to_string_id(vm, arg_at(a, ac, 0));
    uint32_t slen = fcjs_str_len(vm, ssid);
    int pos = ac > 1u ? fcjs_to_int(vm, arg_at(a, ac, 1u)) : 0;
    if (pos < 0) pos = 0;
    if ((uint32_t)pos + slen > fcjs_str_len(vm, sid))
        return fcjs_bool(0);
    return fcjs_bool(memcmp(fcjs_str_data(vm, sid) + pos, fcjs_str_data(vm, ssid), slen) == 0);
}

fc_js_value str_endswith(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    uint32_t sid = this_str_id(vm, t);
    uint32_t ssid = fcjs_to_string_id(vm, arg_at(a, ac, 0));
    uint32_t slen = fcjs_str_len(vm, ssid);
    uint32_t hlen = fcjs_str_len(vm, sid);
    int end = ac > 1u ? fcjs_to_int(vm, arg_at(a, ac, 1u)) : (int)hlen;
    if (end < 0) end = 0;
    if ((uint32_t)end > hlen) end = (int)hlen;
    if ((uint32_t)end < slen)
        return fcjs_bool(0);
    return fcjs_bool(memcmp(fcjs_str_data(vm, sid) + (uint32_t)end - slen,
                            fcjs_str_data(vm, ssid), slen) == 0);
}

int clamp_index(int i, uint32_t len) {
    if (i < 0) i = (int)len + i;
    if (i < 0) i = 0;
    if ((uint32_t)i > len) i = (int)len;
    return i;
}

fc_js_value str_slice(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    uint32_t sid = this_str_id(vm, t);
    const char *s = fcjs_str_data(vm, sid);
    uint32_t len = fcjs_str_len(vm, sid);
    int start = clamp_index(fcjs_to_int(vm, arg_at(a, ac, 0)), len);
    int end = (ac > 1u && !fcjs_is_undef(arg_at(a, ac, 1u))) ? clamp_index(fcjs_to_int(vm, arg_at(a, ac, 1u)), len) : (int)len;
    if (end < start) end = start;
    return fcjs_str(vm, s + start, (uint32_t)(end - start));
}

fc_js_value str_substring(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    uint32_t sid = this_str_id(vm, t);
    const char *s = fcjs_str_data(vm, sid);
    uint32_t len = fcjs_str_len(vm, sid);
    int start = fcjs_to_int(vm, arg_at(a, ac, 0));
    int end = (ac > 1u && !fcjs_is_undef(arg_at(a, ac, 1u))) ? fcjs_to_int(vm, arg_at(a, ac, 1u)) : (int)len;
    int tmp;
    if (start < 0) start = 0;
    if (end < 0) end = 0;
    if ((uint32_t)start > len) start = (int)len;
    if ((uint32_t)end > len) end = (int)len;
    if (start > end) { tmp = start; start = end; end = tmp; }
    return fcjs_str(vm, s + start, (uint32_t)(end - start));
}

fc_js_value str_substr(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    uint32_t sid = this_str_id(vm, t);
    const char *s = fcjs_str_data(vm, sid);
    uint32_t len = fcjs_str_len(vm, sid);
    int start = clamp_index(fcjs_to_int(vm, arg_at(a, ac, 0)), len);
    int count = (ac > 1u && !fcjs_is_undef(arg_at(a, ac, 1u))) ? fcjs_to_int(vm, arg_at(a, ac, 1u)) : (int)(len - (uint32_t)start);
    if (count < 0) count = 0;
    if ((uint32_t)start + (uint32_t)count > len)
        count = (int)(len - (uint32_t)start);
    return fcjs_str(vm, s + start, (uint32_t)count);
}

fc_js_value str_split(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    uint32_t sid = this_str_id(vm, t);
    if (ac > 0u && fcjs_is_regexp(vm, arg_at(a, ac, 0u))) {
        uint32_t limit = ac > 1u && !fcjs_is_undef(arg_at(a, ac, 1u)) ? fcjs_to_uint(vm, arg_at(a, ac, 1u)) : 0xFFFFFFFFu;
        return fcjs_str_split_regex(vm, fcjs_str_id(vm, sid), arg_at(a, ac, 0u), limit);
    }
    const char *s = fcjs_str_data(vm, sid);
    uint32_t len = fcjs_str_len(vm, sid);
    fc_js_value arr = fcjs_new_array(vm);
    uint32_t limit = ac > 1u && !fcjs_is_undef(arg_at(a, ac, 1u)) ? fcjs_to_uint(vm, arg_at(a, ac, 1u)) : 0xFFFFFFFFu;
    if (ac == 0u || fcjs_is_undef(arg_at(a, ac, 0u))) {
        fcjs_array_push(vm, arr, fcjs_str_id(vm, sid));
        return arr;
    }
    {
        uint32_t ssid = fcjs_to_string_id(vm, arg_at(a, ac, 0u));
        const char *sep = fcjs_str_data(vm, ssid);
        uint32_t slen = fcjs_str_len(vm, ssid);
        if (slen == 0u) {
            uint32_t i;
            for (i = 0; i < len && fcjs_array_length(vm, arr) < limit; i++)
                fcjs_array_push(vm, arr, fcjs_str(vm, s + i, 1u));
            return arr;
        }
        {
            uint32_t start = 0u, i;
            for (i = 0; i + slen <= len; ) {
                if (memcmp(s + i, sep, slen) == 0) {
                    if (fcjs_array_length(vm, arr) >= limit) return arr;
                    fcjs_array_push(vm, arr, fcjs_str(vm, s + start, i - start));
                    i += slen;
                    start = i;
                } else {
                    i++;
                }
            }
            if (fcjs_array_length(vm, arr) < limit)
                fcjs_array_push(vm, arr, fcjs_str(vm, s + start, len - start));
        }
    }
    return arr;
}

void str_append(fc_js_vm *vm, char **buf, uint32_t *blen, uint32_t *bcap,
                       const char *data, uint32_t len) {
    (void)vm;
    if (*blen + len + 1u > *bcap) {
        uint32_t ncap = (*blen + len + 1u) * 2u;
        char *nb = (char *)fcjs_zone_grow(*buf, ncap);
        if (nb == (char *)0)
            return;
        *buf = nb;
        *bcap = ncap;
    }
    if (len > 0u)
        memcpy(*buf + *blen, data, len);
    *blen += len;
    (*buf)[*blen] = '\0';
}

fc_js_value str_replace_impl(fc_js_vm *vm, fc_js_value *a, uint32_t ac,
                                    fc_js_value t, int all) {
    uint32_t sid = this_str_id(vm, t);
    const char *hay = fcjs_str_data(vm, sid);
    uint32_t hlen = fcjs_str_len(vm, sid);
    uint32_t ssid = fcjs_to_string_id(vm, arg_at(a, ac, 0));
    const char *needle = fcjs_str_data(vm, ssid);
    uint32_t nlen = fcjs_str_len(vm, ssid);
    fc_js_value repl = arg_at(a, ac, 1);
    int is_fn = fcjs_is_function(vm, repl);
    uint32_t rsid = 0u;
    char *out;
    uint32_t olen = 0u, ocap = 64u;
    uint32_t pos = 0u;
    int searched_from = 0;
    (void)searched_from;
    if (nlen == 0u && !all)
        return fcjs_str_id(vm, sid);
    if (!is_fn)
        rsid = fcjs_to_string_id(vm, repl);
    out = (char *)fcjs_zone_get(ocap);
    if (out == (char *)0)
        return fcjs_str_id(vm, sid);
    out[0] = '\0';
    while (pos <= hlen) {
        uint32_t i;
        int found = -1;
        if (nlen == 0u) {
            found = (int)pos;
        } else {
            for (i = pos; i + nlen <= hlen; i++) {
                if (memcmp(hay + i, needle, nlen) == 0) {
                    found = (int)i;
                    break;
                }
            }
        }
        if (found < 0)
            break;
        str_append(vm, &out, &olen, &ocap, hay + pos, (uint32_t)found - pos);
        if (is_fn) {
            fc_js_value fargs[3];
            fc_js_value r;
            fargs[0] = fcjs_str(vm, needle, nlen);
            fargs[1] = fcjs_num((double)found);
            fargs[2] = fcjs_str_id(vm, sid);
            r = fcjs_call(vm, repl, fcjs_undef(), fargs, 3u);
            if (vm->has_exc) { fcjs_zone_drop(out); return fcjs_undef(); }
            {
                uint32_t rs = fcjs_to_string_id(vm, r);
                str_append(vm, &out, &olen, &ocap, fcjs_str_data(vm, rs), fcjs_str_len(vm, rs));
            }
        } else {
            const char *r = fcjs_str_data(vm, rsid);
            uint32_t rlen = fcjs_str_len(vm, rsid);
            uint32_t k = 0u;
            while (k < rlen) {
                if (r[k] == '$' && k + 1u < rlen) {
                    char n = r[k + 1u];
                    if (n == '&') {
                        str_append(vm, &out, &olen, &ocap, needle, nlen);
                        k += 2u;
                        continue;
                    }
                    if (n == '$') {
                        str_append(vm, &out, &olen, &ocap, "$", 1u);
                        k += 2u;
                        continue;
                    }
                }
                str_append(vm, &out, &olen, &ocap, r + k, 1u);
                k++;
            }
        }
        pos = (uint32_t)found + (nlen > 0u ? nlen : 1u);
        if (!all)
            break;
        if (nlen == 0u && pos > hlen)
            break;
    }
    if (pos <= hlen)
        str_append(vm, &out, &olen, &ocap, hay + pos, hlen - pos);
    {
        fc_js_value res = fcjs_str(vm, out, olen);
        fcjs_zone_drop(out);
        return res;
    }
}

fc_js_value str_replace(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    if (ac > 0u && fcjs_is_regexp(vm, arg_at(a, ac, 0u)))
        return fcjs_str_replace_regex(vm, t, arg_at(a, ac, 0u), arg_at(a, ac, 1u), 0);
    return str_replace_impl(vm, a, ac, t, 0);
}

fc_js_value str_replaceall(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    if (ac > 0u && fcjs_is_regexp(vm, arg_at(a, ac, 0u)))
        return fcjs_str_replace_regex(vm, t, arg_at(a, ac, 0u), arg_at(a, ac, 1u), 1);
    return str_replace_impl(vm, a, ac, t, 1);
}

fc_js_value str_toupper(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    uint32_t sid = this_str_id(vm, t);
    const char *s = fcjs_str_data(vm, sid);
    uint32_t len = fcjs_str_len(vm, sid);
    char *buf = (char *)fcjs_zone_get((size_t)len + 1u);
    uint32_t i;
    (void)a; (void)ac;
    if (buf == (char *)0) return fcjs_str_id(vm, sid);
    for (i = 0; i < len; i++)
        ((unsigned char *)buf)[i] = (unsigned char)toupper((unsigned char)s[i]);
    buf[len] = '\0';
    {
        fc_js_value r = fcjs_str(vm, buf, len);
        fcjs_zone_drop(buf);
        return r;
    }
}

fc_js_value str_tolower(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    uint32_t sid = this_str_id(vm, t);
    const char *s = fcjs_str_data(vm, sid);
    uint32_t len = fcjs_str_len(vm, sid);
    char *buf = (char *)fcjs_zone_get((size_t)len + 1u);
    uint32_t i;
    (void)a; (void)ac;
    if (buf == (char *)0) return fcjs_str_id(vm, sid);
    for (i = 0; i < len; i++)
        ((unsigned char *)buf)[i] = (unsigned char)tolower((unsigned char)s[i]);
    buf[len] = '\0';
    {
        fc_js_value r = fcjs_str(vm, buf, len);
        fcjs_zone_drop(buf);
        return r;
    }
}

int is_space_ch(unsigned char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
}

fc_js_value str_trim(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    uint32_t sid = this_str_id(vm, t);
    const char *s = fcjs_str_data(vm, sid);
    uint32_t len = fcjs_str_len(vm, sid);
    uint32_t b = 0u, e = len;
    (void)a; (void)ac;
    while (b < e && is_space_ch((unsigned char)s[b])) b++;
    while (e > b && is_space_ch((unsigned char)s[e - 1u])) e--;
    return fcjs_str(vm, s + b, e - b);
}

fc_js_value str_trimstart(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    uint32_t sid = this_str_id(vm, t);
    const char *s = fcjs_str_data(vm, sid);
    uint32_t len = fcjs_str_len(vm, sid);
    uint32_t b = 0u;
    (void)a; (void)ac;
    while (b < len && is_space_ch((unsigned char)s[b])) b++;
    return fcjs_str(vm, s + b, len - b);
}

fc_js_value str_trimend(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    uint32_t sid = this_str_id(vm, t);
    const char *s = fcjs_str_data(vm, sid);
    uint32_t len = fcjs_str_len(vm, sid);
    uint32_t e = len;
    (void)a; (void)ac;
    while (e > 0u && is_space_ch((unsigned char)s[e - 1u])) e--;
    return fcjs_str(vm, s, e);
}

fc_js_value str_repeat(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    uint32_t sid = this_str_id(vm, t);
    const char *s = fcjs_str_data(vm, sid);
    uint32_t len = fcjs_str_len(vm, sid);
    int n = fcjs_to_int(vm, arg_at(a, ac, 0));
    char *buf;
    uint32_t i;
    fc_js_value r;
    if (n < 0) { fcjs_range_error(vm, "Invalid count value"); return fcjs_undef(); }
    if (n == 0 || len == 0u) return fcjs_cstr(vm, "");
    if ((double)n * (double)len > 16.0 * 1024.0 * 1024.0) {
        fcjs_range_error(vm, "Invalid string length");
        return fcjs_undef();
    }
    buf = (char *)fcjs_zone_get((size_t)n * len + 1u);
    if (buf == (char *)0) return fcjs_undef();
    for (i = 0; i < (uint32_t)n; i++)
        memcpy(buf + (size_t)i * len, s, len);
    buf[(size_t)n * len] = '\0';
    r = fcjs_str(vm, buf, (uint32_t)((size_t)n * len));
    fcjs_zone_drop(buf);
    return r;
}

fc_js_value str_padimpl(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac, int start) {
    uint32_t sid = this_str_id(vm, t);
    const char *s = fcjs_str_data(vm, sid);
    uint32_t len = fcjs_str_len(vm, sid);
    int target = fcjs_to_int(vm, arg_at(a, ac, 0));
    uint32_t fsid = ac > 1u && !fcjs_is_undef(arg_at(a, ac, 1u)) ? fcjs_to_string_id(vm, arg_at(a, ac, 1u)) : fcjs_intern_cstr(vm, " ");
    const char *fill = fcjs_str_data(vm, fsid);
    uint32_t flen = fcjs_str_len(vm, fsid);
    char *buf;
    uint32_t pad, i;
    fc_js_value r;
    if (target <= (int)len || flen == 0u)
        return fcjs_str_id(vm, sid);
    pad = (uint32_t)target - len;
    buf = (char *)fcjs_zone_get((size_t)target + 1u);
    if (buf == (char *)0) return fcjs_str_id(vm, sid);
    if (start) {
        for (i = 0; i < pad; i++) buf[i] = fill[i % flen];
        memcpy(buf + pad, s, len);
    } else {
        memcpy(buf, s, len);
        for (i = 0; i < pad; i++) buf[len + i] = fill[i % flen];
    }
    buf[target] = '\0';
    r = fcjs_str(vm, buf, (uint32_t)target);
    fcjs_zone_drop(buf);
    return r;
}

fc_js_value str_padstart(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    return str_padimpl(vm, t, a, ac, 1);
}
fc_js_value str_padend(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    return str_padimpl(vm, t, a, ac, 0);
}

fc_js_value str_concat(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    uint32_t sid = this_str_id(vm, t);
    uint32_t i;
    fc_js_value cur = fcjs_str_id(vm, sid);
    for (i = 0; i < ac; i++) {
        uint32_t ls = fcjs_str_id_of(cur);
        uint32_t rs = fcjs_to_string_id(vm, a[i]);
        uint32_t ll = fcjs_str_len(vm, ls), rl = fcjs_str_len(vm, rs);
        char *buf = (char *)fcjs_zone_get((size_t)ll + rl + 1u);
        fc_js_value nc;
        if (buf == (char *)0) break;
        memcpy(buf, fcjs_str_data(vm, ls), ll);
        memcpy(buf + ll, fcjs_str_data(vm, rs), rl);
        buf[ll + rl] = '\0';
        nc = fcjs_str(vm, buf, ll + rl);
        fcjs_zone_drop(buf);
        cur = nc;
    }
    return cur;
}

fc_js_value str_at(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    uint32_t sid = this_str_id(vm, t);
    fc_js_string *s = fcjs_string_at(vm, sid);
    int idx = fcjs_to_int(vm, arg_at(a, ac, 0));
    if (s == (fc_js_string *)0) return fcjs_undef();
    if (idx < 0) idx = (int)s->len + idx;
    if (idx < 0 || (uint32_t)idx >= s->len) return fcjs_undef();
    return fcjs_str(vm, s->data + idx, 1u);
}

fc_js_value str_fromcharcode(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    char buf[256];
    uint32_t i, n = 0u;
    fc_js_value r;
    (void)t;
    for (i = 0; i < ac && n + 1u < sizeof(buf); i++) {
        uint32_t cp = (uint32_t)(fcjs_to_int(vm, a[i]) & 0xFFFF);
        n += fcjs_utf8_encode(cp, buf + n);
    }
    r = fcjs_str(vm, buf, n);
    return r;
}

fc_js_value str_tostring(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    (void)a; (void)ac;
    return fcjs_str_id(vm, this_str_id(vm, t));
}

/* ---- Array ------------------------------------------------------------- */

fc_js_value native_array_ctor(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fc_js_value arr = fcjs_new_array(vm);
    (void)t;
    if (ac == 1u && fcjs_is_number(arg_at(a, ac, 0u))) {
        double d = fcjs_num_of(arg_at(a, ac, 0u));
        if (d >= 0.0 && d <= 0xFFFFFFFEull && d == floor(d)) {
            fcjs_array_set_len(vm, fcjs_obj_id_of(arr), (uint32_t)d);
            return arr;
        }
        fcjs_range_error(vm, "Invalid array length");
        return fcjs_undef();
    }
    {
        uint32_t i;
        for (i = 0; i < ac; i++)
            fcjs_array_push(vm, arr, a[i]);
    }
    return arr;
}

fc_js_value array_isarray(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    (void)t;
    return fcjs_bool(fcjs_is_array(vm, arg_at(a, ac, 0)));
}

fc_js_value array_from(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fc_js_value arr = fcjs_new_array(vm);
    fc_js_value src = arg_at(a, ac, 0);
    fc_js_value fn = arg_at(a, ac, 1);
    int has_fn = fcjs_is_function(vm, fn);
    uint32_t i;
    (void)t;
    if (fcjs_is_array(vm, src)) {
        uint32_t len = fcjs_array_length(vm, src);
        for (i = 0; i < len; i++) {
            fc_js_value v = fcjs_array_get(vm, src, i);
            if (has_fn) {
                fc_js_value fargs[2];
                fargs[0] = v;
                fargs[1] = fcjs_num((double)i);
                v = fcjs_call(vm, fn, fcjs_undef(), fargs, 2u);
            }
            fcjs_array_push(vm, arr, v);
        }
    } else if (fcjs_is_string(src)) {
        fc_js_string *s = fcjs_string_at(vm, fcjs_str_id_of(src));
        if (s != (fc_js_string *)0) {
            for (i = 0; i < s->len; i++)
                fcjs_array_push(vm, arr, fcjs_str(vm, s->data + i, 1u));
        }
    }
    return arr;
}

fc_js_value array_of(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fc_js_value arr = fcjs_new_array(vm);
    uint32_t i;
    (void)t;
    for (i = 0; i < ac; i++)
        fcjs_array_push(vm, arr, a[i]);
    return arr;
}

fc_js_value array_push(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fc_js_object *o = this_array(vm, t);
    uint32_t i;
    if (o == (fc_js_object *)0) return fcjs_num(0.0);
    for (i = 0; i < ac; i++)
        fcjs_array_push(vm, t, a[i]);
    return fcjs_num((double)o->length);
}

fc_js_value array_pop(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fc_js_object *o = this_array(vm, t);
    (void)a; (void)ac;
    if (o == (fc_js_object *)0 || o->length == 0u)
        return fcjs_undef();
    return o->items[--o->length];
}

fc_js_value array_shift(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fc_js_object *o = this_array(vm, t);
    fc_js_value first;
    uint32_t i;
    (void)a; (void)ac;
    if (o == (fc_js_object *)0 || o->length == 0u)
        return fcjs_undef();
    first = o->items[0];
    for (i = 1; i < o->length; i++)
        o->items[i - 1u] = o->items[i];
    o->length--;
    return first;
}

fc_js_value array_unshift(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fc_js_object *o = this_array(vm, t);
    uint32_t i;
    if (o == (fc_js_object *)0) return fcjs_num(0.0);
    if (ac == 0u) return fcjs_num((double)o->length);
    {
        uint32_t old = o->length;
        fcjs_array_set_len(vm, fcjs_obj_id_of(t), old + ac);
        for (i = old; i > 0u; i--)
            o->items[i - 1u + ac] = o->items[i - 1u];
        for (i = 0; i < ac; i++)
            o->items[i] = a[i];
    }
    return fcjs_num((double)o->length);
}

fc_js_value array_join(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fc_js_object *o = this_array(vm, t);
    uint32_t ssid = (ac > 0u && !fcjs_is_undef(arg_at(a, ac, 0u))) ? fcjs_to_string_id(vm, arg_at(a, ac, 0u)) : fcjs_intern_cstr(vm, ",");
    const char *sep = fcjs_str_data(vm, ssid);
    uint32_t slen = fcjs_str_len(vm, ssid);
    char *buf;
    uint32_t len = 0u, cap = 64u, i;
    fc_js_value r;
    if (o == (fc_js_object *)0)
        return fcjs_cstr(vm, "");
    buf = (char *)fcjs_zone_get(cap);
    if (buf == (char *)0) return fcjs_cstr(vm, "");
    buf[0] = '\0';
    for (i = 0; i < o->length; i++) {
        fc_js_value e = o->items[i];
        if (i > 0u)
            str_append(vm, &buf, &len, &cap, sep, slen);
        if (fcjs_is_nullish(e))
            continue;
        {
            uint32_t esid = fcjs_to_string_id(vm, e);
            str_append(vm, &buf, &len, &cap, fcjs_str_data(vm, esid), fcjs_str_len(vm, esid));
        }
    }
    r = fcjs_str(vm, buf, len);
    fcjs_zone_drop(buf);
    return r;
}

fc_js_value array_slice(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fc_js_object *o = this_array(vm, t);
    fc_js_value out = fcjs_new_array(vm);
    int len, start, end, i;
    if (o == (fc_js_object *)0) return out;
    len = (int)o->length;
    start = clamp_index(fcjs_to_int(vm, arg_at(a, ac, 0)), (uint32_t)len);
    end = (ac > 1u && !fcjs_is_undef(arg_at(a, ac, 1u))) ? clamp_index(fcjs_to_int(vm, arg_at(a, ac, 1u)), (uint32_t)len) : len;
    for (i = start; i < end; i++)
        fcjs_array_push(vm, out, o->items[i]);
    return out;
}

fc_js_value array_splice(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fc_js_object *o = this_array(vm, t);
    fc_js_value removed = fcjs_new_array(vm);
    int len, start, del, i;
    uint32_t tail;
    if (o == (fc_js_object *)0) return removed;
    len = (int)o->length;
    start = (ac > 0u) ? clamp_index(fcjs_to_int(vm, arg_at(a, ac, 0u)), (uint32_t)len) : 0;
    del = (ac > 1u) ? fcjs_to_int(vm, arg_at(a, ac, 1u)) : len - start;
    if (del < 0) del = 0;
    if (start + del > len) del = len - start;
    for (i = 0; i < del; i++)
        fcjs_array_push(vm, removed, o->items[start + i]);
    tail = (uint32_t)(len - start - del);
    {
        int ins = (int)ac - 2;
        uint32_t newlen = (uint32_t)(start + (ins > 0 ? ins : 0)) + tail;
        fc_js_value *old_items;
        uint32_t keep = (uint32_t)len;
        old_items = (fc_js_value *)fcjs_zone_get((uint32_t)(sizeof(fc_js_value) * (keep > 0u ? keep : 1u)));
        if (old_items == (fc_js_value *)0) return removed;
        memcpy(old_items, o->items, sizeof(fc_js_value) * keep);
        fcjs_array_set_len(vm, fcjs_obj_id_of(t), newlen);
        for (i = 0; i < ins; i++)
            o->items[start + i] = a[2u + (uint32_t)i];
        for (i = 0; i < (int)tail; i++)
            o->items[start + (ins > 0 ? ins : 0) + i] = old_items[start + del + i];
        fcjs_zone_drop(old_items);
    }
    return removed;
}

fc_js_value array_concat(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fc_js_object *o = this_array(vm, t);
    fc_js_value out = fcjs_new_array(vm);
    uint32_t i, j;
    if (o != (fc_js_object *)0) {
        for (i = 0; i < o->length; i++)
            fcjs_array_push(vm, out, o->items[i]);
    }
    for (i = 0; i < ac; i++) {
        fc_js_object *src = fcjs_obj_of(vm, a[i]);
        if (src != (fc_js_object *)0 && src->kind == JSO_ARRAY) {
            for (j = 0; j < src->length; j++)
                fcjs_array_push(vm, out, src->items[j]);
        } else {
            fcjs_array_push(vm, out, a[i]);
        }
    }
    return out;
}

int strict_eq(fc_js_vm *vm, fc_js_value a, fc_js_value b) {
    (void)vm;
    if (fcjs_is_number(a) && fcjs_is_number(b))
        return fcjs_num_of(a) == fcjs_num_of(b);
    if (fcjs_is_string(a) && fcjs_is_string(b))
        return fcjs_str_id_of(a) == fcjs_str_id_of(b);
    return a == b;
}

fc_js_value array_indexof(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fc_js_object *o = this_array(vm, t);
    fc_js_value needle = arg_at(a, ac, 0);
    int from = ac > 1u ? fcjs_to_int(vm, arg_at(a, ac, 1u)) : 0;
    int i;
    if (o == (fc_js_object *)0) return fcjs_num(-1.0);
    if (from < 0) from = (int)o->length + from;
    if (from < 0) from = 0;
    for (i = from; i < (int)o->length; i++) {
        if (strict_eq(vm, o->items[i], needle))
            return fcjs_num((double)i);
    }
    return fcjs_num(-1.0);
}

fc_js_value array_lastindexof(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fc_js_object *o = this_array(vm, t);
    fc_js_value needle = arg_at(a, ac, 0);
    int from = ac > 1u ? fcjs_to_int(vm, arg_at(a, ac, 1u)) : 0x7FFFFFFF;
    int i;
    if (o == (fc_js_object *)0) return fcjs_num(-1.0);
    if (from >= (int)o->length) from = (int)o->length - 1;
    if (from < 0) from = (int)o->length + from;
    for (i = from; i >= 0; i--) {
        if (strict_eq(vm, o->items[i], needle))
            return fcjs_num((double)i);
    }
    return fcjs_num(-1.0);
}

fc_js_value array_includes(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fc_js_object *o = this_array(vm, t);
    fc_js_value needle = arg_at(a, ac, 0);
    uint32_t i;
    if (o == (fc_js_object *)0) return fcjs_bool(0);
    for (i = 0; i < o->length; i++) {
        if (strict_eq(vm, o->items[i], needle))
            return fcjs_bool(1);
        if (fcjs_is_number(o->items[i]) && fcjs_is_number(needle) &&
            isnan(fcjs_num_of(o->items[i])) && isnan(fcjs_num_of(needle)))
            return fcjs_bool(1);
    }
    return fcjs_bool(0);
}

fc_js_value array_foreach(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fc_js_object *o = this_array(vm, t);
    fc_js_value fn = arg_at(a, ac, 0);
    fc_js_value this_arg = arg_at(a, ac, 1);
    uint32_t i, len;
    if (o == (fc_js_object *)0 || !fcjs_is_function(vm, fn))
        return fcjs_undef();
    len = o->length;
    for (i = 0; i < len; i++) {
        fc_js_value fargs[3];
        fargs[0] = o->items[i];
        fargs[1] = fcjs_num((double)i);
        fargs[2] = t;
        fcjs_call(vm, fn, this_arg, fargs, 3u);
        if (vm->has_exc) break;
        if (o->length < len) len = o->length;
    }
    return fcjs_undef();
}

fc_js_value array_map(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fc_js_object *o = this_array(vm, t);
    fc_js_value fn = arg_at(a, ac, 0);
    fc_js_value this_arg = arg_at(a, ac, 1);
    fc_js_value out = fcjs_new_array(vm);
    uint32_t i;
    if (o == (fc_js_object *)0 || !fcjs_is_function(vm, fn))
        return out;
    for (i = 0; i < o->length; i++) {
        fc_js_value fargs[3];
        fc_js_value r;
        fargs[0] = o->items[i];
        fargs[1] = fcjs_num((double)i);
        fargs[2] = t;
        r = fcjs_call(vm, fn, this_arg, fargs, 3u);
        if (vm->has_exc) break;
        fcjs_array_push(vm, out, r);
    }
    return out;
}

fc_js_value array_filter(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fc_js_object *o = this_array(vm, t);
    fc_js_value fn = arg_at(a, ac, 0);
    fc_js_value this_arg = arg_at(a, ac, 1);
    fc_js_value out = fcjs_new_array(vm);
    uint32_t i;
    if (o == (fc_js_object *)0 || !fcjs_is_function(vm, fn))
        return out;
    for (i = 0; i < o->length; i++) {
        fc_js_value fargs[3];
        fc_js_value r;
        fargs[0] = o->items[i];
        fargs[1] = fcjs_num((double)i);
        fargs[2] = t;
        r = fcjs_call(vm, fn, this_arg, fargs, 3u);
        if (vm->has_exc) break;
        if (fcjs_truthy(vm, r))
            fcjs_array_push(vm, out, o->items[i]);
    }
    return out;
}

fc_js_value array_reduce_impl(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac, int right) {
    fc_js_object *o = this_array(vm, t);
    fc_js_value fn = arg_at(a, ac, 0);
    fc_js_value acc;
    int has_init = ac > 1u;
    int i, start, end, step;
    if (o == (fc_js_object *)0 || !fcjs_is_function(vm, fn))
        return fcjs_undef();
    if (right) { start = (int)o->length - 1; end = -1; step = -1; }
    else { start = 0; end = (int)o->length; step = 1; }
    if (has_init) {
        acc = arg_at(a, ac, 1u);
    } else {
        if (o->length == 0u) {
            fcjs_type_error(vm, "Reduce of empty array with no initial value");
            return fcjs_undef();
        }
        acc = o->items[start];
        start += step;
    }
    for (i = start; i != end; i += step) {
        fc_js_value fargs[4];
        fargs[0] = acc;
        fargs[1] = o->items[i];
        fargs[2] = fcjs_num((double)i);
        fargs[3] = t;
        acc = fcjs_call(vm, fn, fcjs_undef(), fargs, 4u);
        if (vm->has_exc) return fcjs_undef();
    }
    return acc;
}

fc_js_value array_reduce(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    return array_reduce_impl(vm, t, a, ac, 0);
}
fc_js_value array_reduceright(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    return array_reduce_impl(vm, t, a, ac, 1);
}

fc_js_value array_some(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fc_js_object *o = this_array(vm, t);
    fc_js_value fn = arg_at(a, ac, 0);
    fc_js_value this_arg = arg_at(a, ac, 1);
    uint32_t i;
    if (o == (fc_js_object *)0 || !fcjs_is_function(vm, fn)) return fcjs_bool(0);
    for (i = 0; i < o->length; i++) {
        fc_js_value fargs[3];
        fc_js_value r;
        fargs[0] = o->items[i];
        fargs[1] = fcjs_num((double)i);
        fargs[2] = t;
        r = fcjs_call(vm, fn, this_arg, fargs, 3u);
        if (vm->has_exc) return fcjs_bool(0);
        if (fcjs_truthy(vm, r)) return fcjs_bool(1);
    }
    return fcjs_bool(0);
}

fc_js_value array_every(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fc_js_object *o = this_array(vm, t);
    fc_js_value fn = arg_at(a, ac, 0);
    fc_js_value this_arg = arg_at(a, ac, 1);
    uint32_t i;
    if (o == (fc_js_object *)0 || !fcjs_is_function(vm, fn)) return fcjs_bool(1);
    for (i = 0; i < o->length; i++) {
        fc_js_value fargs[3];
        fc_js_value r;
        fargs[0] = o->items[i];
        fargs[1] = fcjs_num((double)i);
        fargs[2] = t;
        r = fcjs_call(vm, fn, this_arg, fargs, 3u);
        if (vm->has_exc) return fcjs_bool(0);
        if (!fcjs_truthy(vm, r)) return fcjs_bool(0);
    }
    return fcjs_bool(1);
}

fc_js_value array_find(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fc_js_object *o = this_array(vm, t);
    fc_js_value fn = arg_at(a, ac, 0);
    fc_js_value this_arg = arg_at(a, ac, 1);
    uint32_t i;
    if (o == (fc_js_object *)0 || !fcjs_is_function(vm, fn)) return fcjs_undef();
    for (i = 0; i < o->length; i++) {
        fc_js_value fargs[3];
        fc_js_value r;
        fargs[0] = o->items[i];
        fargs[1] = fcjs_num((double)i);
        fargs[2] = t;
        r = fcjs_call(vm, fn, this_arg, fargs, 3u);
        if (vm->has_exc) return fcjs_undef();
        if (fcjs_truthy(vm, r)) return o->items[i];
    }
    return fcjs_undef();
}

fc_js_value array_findindex(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fc_js_object *o = this_array(vm, t);
    fc_js_value fn = arg_at(a, ac, 0);
    fc_js_value this_arg = arg_at(a, ac, 1);
    uint32_t i;
    if (o == (fc_js_object *)0 || !fcjs_is_function(vm, fn)) return fcjs_num(-1.0);
    for (i = 0; i < o->length; i++) {
        fc_js_value fargs[3];
        fc_js_value r;
        fargs[0] = o->items[i];
        fargs[1] = fcjs_num((double)i);
        fargs[2] = t;
        r = fcjs_call(vm, fn, this_arg, fargs, 3u);
        if (vm->has_exc) return fcjs_num(-1.0);
        if (fcjs_truthy(vm, r)) return fcjs_num((double)i);
    }
    return fcjs_num(-1.0);
}

fc_js_value array_reverse(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fc_js_object *o = this_array(vm, t);
    uint32_t i, j;
    (void)a; (void)ac;
    if (o == (fc_js_object *)0) return t;
    for (i = 0, j = o->length; i + 1u < j; i++, j--) {
        fc_js_value tmp = o->items[i];
        o->items[i] = o->items[j - 1u];
        o->items[j - 1u] = tmp;
    }
    return t;
}

static fc_js_vm *g_sort_vm;
int sort_cmp(fc_js_value a, fc_js_value b) {
    fc_js_vm *vm = g_sort_vm;
    uint32_t sa = fcjs_to_string_id(vm, a);
    uint32_t sb = fcjs_to_string_id(vm, b);
    return strcmp(fcjs_str_data(vm, sa), fcjs_str_data(vm, sb));
}

/* simple insertion sort with optional comparator */
fc_js_value array_sort(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fc_js_object *o = this_array(vm, t);
    fc_js_value cmp = arg_at(a, ac, 0);
    int has_cmp = fcjs_is_function(vm, cmp);
    uint32_t i, j;
    if (o == (fc_js_object *)0) return t;
    for (i = 1; i < o->length; i++) {
        fc_js_value key = o->items[i];
        j = i;
        while (j > 0u) {
            int c;
            if (has_cmp) {
                fc_js_value fargs[2];
                fc_js_value r;
                fargs[0] = o->items[j - 1u];
                fargs[1] = key;
                r = fcjs_call(vm, cmp, fcjs_undef(), fargs, 2u);
                if (vm->has_exc) return t;
                c = fcjs_to_int(vm, r);
            } else {
                g_sort_vm = vm;
                c = sort_cmp(o->items[j - 1u], key);
            }
            if (c <= 0) break;
            o->items[j] = o->items[j - 1u];
            j--;
        }
        o->items[j] = key;
    }
    return t;
}

fc_js_value array_fill(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fc_js_object *o = this_array(vm, t);
    int start, end, i;
    fc_js_value v = arg_at(a, ac, 0);
    if (o == (fc_js_object *)0) return t;
    start = clamp_index(fcjs_to_int(vm, arg_at(a, ac, 1)), o->length);
    end = (ac > 2u && !fcjs_is_undef(arg_at(a, ac, 2u))) ? clamp_index(fcjs_to_int(vm, arg_at(a, ac, 2u)), o->length) : (int)o->length;
    for (i = start; i < end; i++)
        o->items[i] = v;
    return t;
}

fc_js_value array_flat(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fc_js_object *o = this_array(vm, t);
    fc_js_value out = fcjs_new_array(vm);
    int depth = (ac > 0u && !fcjs_is_undef(arg_at(a, ac, 0u))) ? fcjs_to_int(vm, arg_at(a, ac, 0u)) : 1;
    uint32_t i;
    if (o == (fc_js_object *)0) return out;
    for (i = 0; i < o->length; i++) {
        fc_js_value e = o->items[i];
        fc_js_object *eo = fcjs_obj_of(vm, e);
        if (depth > 0 && eo != (fc_js_object *)0 && eo->kind == JSO_ARRAY) {
            fc_js_value d[1];
            fc_js_value sub;
            uint32_t j;
            d[0] = fcjs_num((double)(depth - 1));
            sub = array_flat(vm, e, d, 1u);
            for (j = 0; j < fcjs_array_length(vm, sub); j++)
                fcjs_array_push(vm, out, fcjs_array_get(vm, sub, j));
        } else {
            fcjs_array_push(vm, out, e);
        }
    }
    return out;
}

fc_js_value array_at(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fc_js_object *o = this_array(vm, t);
    int idx = fcjs_to_int(vm, arg_at(a, ac, 0));
    if (o == (fc_js_object *)0) return fcjs_undef();
    if (idx < 0) idx = (int)o->length + idx;
    if (idx < 0 || (uint32_t)idx >= o->length) return fcjs_undef();
    return o->items[idx];
}

fc_js_value array_tostring(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fc_js_value noargs[1];
    (void)a; (void)ac;
    (void)noargs;
    return array_join(vm, t, (fc_js_value *)0, 0u);
}

