/* fc_js_regexp.cp — RegExp implementation (POSIX ERE backed) + regex-aware
 * String.prototype.match/search/replace/split for the fc_js engine. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <regex.h>
#include "fc_js_internal.hp"

static void *fc_re_mem_alloc(size_t n) { return malloc(n); }
static void *fc_re_mem_calloc(size_t n, size_t size) { return calloc(n, size); }
static void *fc_re_mem_realloc(void *p, size_t n) { return realloc(p, n); }
static void fc_re_mem_free(void *p) { free(p); }

class ReStrBuf {
    char *data;
    uint32_t len;
    uint32_t cap;

    ReStrBuf(void) {
        this->data = (char *)0;
        this->len = 0u;
        this->cap = 0u;
    }

    int init(void) {
        this->data = (char *)fc_re_mem_alloc(64u);
        if (this->data == (char *)0)
            return -1;
        this->cap = 64u;
        this->len = 0u;
        this->data[0] = '\0';
        return 0;
    }

    void put(const char *s, uint32_t n) {
        if (this->len + n + 1u > this->cap) {
            uint32_t ncap = this->cap == 0u ? 64u : this->cap * 2u;
            char *nd;
            while (ncap < this->len + n + 1u) ncap *= 2u;
            nd = (char *)fc_re_mem_realloc(this->data, ncap);
            if (nd == (char *)0) return;
            this->data = nd;
            this->cap = ncap;
        }
        if (n > 0u) memcpy(this->data + this->len, s, n);
        this->len += n;
        this->data[this->len] = '\0';
    }

    void puts(const char *s) { this->put(s, (uint32_t)strlen(s)); }
    void putc(char c) { this->put(&c, 1u); }

    void drop(void) {
        if (this->data != (char *)0)
            fc_re_mem_free(this->data);
        this->data = (char *)0;
        this->len = 0u;
        this->cap = 0u;
    }

    char * CPLUS_NULLABLE take(void) {
        char *d = this->data;
        this->data = (char *)0;
        this->len = 0u;
        this->cap = 0u;
        return d;
    }
};

static int re_flags_bits(const char *s, uint32_t len) {
    uint32_t i;
    int bits = 0;
    for (i = 0; i < len; i++) {
        char c = s[i];
        if (c == 'g') bits |= 1;
        else if (c == 'i') bits |= 2;
        else if (c == 'm') bits |= 4;
        else if (c == 's') bits |= 8;
        else if (c == 'u') bits |= 16;
        else if (c == 'y') bits |= 32;
        else if (c == 'd') bits |= 64;
    }
    return bits;
}

static void re_flags_str(int bits, char *out, uint32_t cap) {
    uint32_t k = 0u;
    if (bits & 1) out[k++] = 'g';
    if (bits & 2) out[k++] = 'i';
    if (bits & 4) out[k++] = 'm';
    if (bits & 8) out[k++] = 's';
    if (bits & 16) out[k++] = 'u';
    if (bits & 32) out[k++] = 'y';
    if (bits & 64) out[k++] = 'd';
    if (k >= cap) k = cap - 1u;
    out[k] = '\0';
}

static char * CPLUS_NULLABLE re_translate(const char *pat, uint32_t plen, int bits, uint32_t *out_len) {
    ReStrBuf b;
    uint32_t i = 0u;
    int in_class = 0;
    char *outp;
    if (b.init() != 0) return (char *)0;
    while (i < plen) {
        char c = pat[i];
        if (c == '\\' && i + 1u < plen) {
            char n = pat[i + 1u];
            if (!in_class) {
                if (n == 'd') { b.puts( "[0-9]"); i += 2u; continue; }
                if (n == 'D') { b.puts( "[^0-9]"); i += 2u; continue; }
                if (n == 'w') { b.puts( "[A-Za-z0-9_]"); i += 2u; continue; }
                if (n == 'W') { b.puts( "[^A-Za-z0-9_]"); i += 2u; continue; }
                if (n == 's') { b.puts( "[ \t\n\r\f\v]"); i += 2u; continue; }
                if (n == 'S') { b.puts( "[^ \t\n\r\f\v]"); i += 2u; continue; }
                if (n == 'b') { b.puts( "\\b"); i += 2u; continue; }
                if (n == '/') { b.putc( '/'); i += 2u; continue; }
            } else {
                if (n == 'd') { b.puts( "0-9"); i += 2u; continue; }
                if (n == 'w') { b.puts( "A-Za-z0-9_"); i += 2u; continue; }
                if (n == 's') { b.puts( " \t\n\r\f\v"); i += 2u; continue; }
                if (n == '/') { b.putc( '/'); i += 2u; continue; }
            }
            b.putc( '\\');
            b.putc( n);
            i += 2u;
            continue;
        }
        if (!in_class && c == '(' && i + 1u < plen && pat[i + 1u] == '?') {
            if (i + 2u < plen && pat[i + 2u] == ':') {
                b.putc( '(');
                i += 3u;
                continue;
            }
            if (i + 2u < plen && (pat[i + 2u] == '=' || pat[i + 2u] == '!')) {
                b.putc( '(');
                i += 3u;
                continue;
            }
            if (i + 2u < plen && pat[i + 2u] == '<' && i + 3u < plen && pat[i + 3u] != '=' &&
                pat[i + 3u] != '!') {
                b.putc( '(');
                i += 3u;
                while (i < plen && pat[i] != '>') i++;
                if (i < plen) i++;
                continue;
            }
        }
        if (c == '[' && !in_class) {
            in_class = 1;
            b.putc( c);
            i++;
            continue;
        }
        if (c == ']' && in_class) {
            in_class = 0;
            b.putc( c);
            i++;
            continue;
        }
        if (c == '.' && !in_class && !(bits & 8)) {
            b.puts( "[^\\n]");
            i++;
            continue;
        }
        if (!in_class && (c == '*' || c == '+' || c == '?')) {
            b.putc( c);
            i++;
            if (i < plen && pat[i] == '?') i++;
            continue;
        }
        if (!in_class && c == '}' && i + 1u < plen && pat[i + 1u] == '?') {
            b.putc( c);
            i += 2u;
            continue;
        }
        b.putc( c);
        i++;
    }
    *out_len = b.len;
    outp = b.take();
    return outp;
}

static int re_ensure_compiled(fc_js_vm *vm, fc_js_object *o) {
    uint32_t tlen = 0u;
    char *tr;
    regex_t *re;
    int cflags;
    if (o == (fc_js_object *)0)
        return 0;
    if (o->re_compiled != (void *)0)
        return 1;
    tr = re_translate(o->re_pattern != (char *)0 ? o->re_pattern : "",
                      o->re_pattern != (char *)0 ? (uint32_t)strlen(o->re_pattern) : 0u,
                      o->re_flags_bits, &tlen);
    if (tr == (char *)0)
        return 0;
    re = (regex_t *)malloc(sizeof(regex_t));
    if (re == (regex_t *)0) { free(tr); return 0; }
    cflags = REG_EXTENDED;
    if (o->re_flags_bits & 2) cflags |= REG_ICASE;
    if (o->re_flags_bits & 4) cflags |= REG_NEWLINE;
    if (regcomp(re, tr, cflags) != 0) {
        free(re);
        free(tr);
        if (vm != (fc_js_vm *)0)
            fcjs_syntax_error_msg(vm, "Invalid regular expression");
        return 0;
    }
    o->re_compiled = (void *)re;
    o->re_translated = tr;
    return 1;
}

void fcjs_regexp_drop_obj(fc_js_object *o) {
    if (o == (fc_js_object *)0)
        return;
    if (o->re_compiled != (void *)0) {
        regfree((regex_t *)o->re_compiled);
        free(o->re_compiled);
        o->re_compiled = (void *)0;
    }
    if (o->re_translated != (char *)0) {
        free(o->re_translated);
        o->re_translated = (char *)0;
    }
    if (o->re_pattern != (char *)0) {
        free(o->re_pattern);
        o->re_pattern = (char *)0;
    }
}

fc_js_value fcjs_new_regexp(fc_js_vm *vm, const char *pat, uint32_t plen, int flags_bits) {
    uint32_t id = fcjs_new_object_raw(vm, JSO_REGEXP, vm->proto_regexp);
    fc_js_object *o = fcjs_obj_by_id(vm, id);
    char fl[16];
    char *copy;
    if (o == (fc_js_object *)0)
        return fcjs_undef();
    copy = (char *)malloc((size_t)plen + 1u);
    if (copy == (char *)0)
        return fcjs_undef();
    if (plen > 0u) memcpy(copy, pat, plen);
    copy[plen] = '\0';
    o->re_pattern = copy;
    o->re_flags_bits = flags_bits;
    o->promise_reactions = fcjs_undef();
    fcjs_def_prop(vm, id, "lastIndex", fcjs_num(0.0));
    re_flags_str(flags_bits, fl, sizeof(fl));
    fcjs_def_prop(vm, id, "source", fcjs_cstr(vm, plen > 0u ? copy : "(?:)"));
    fcjs_def_prop(vm, id, "flags", fcjs_cstr(vm, fl));
    fcjs_def_prop(vm, id, "global", fcjs_bool((flags_bits & 1) != 0));
    fcjs_def_prop(vm, id, "ignoreCase", fcjs_bool((flags_bits & 2) != 0));
    fcjs_def_prop(vm, id, "multiline", fcjs_bool((flags_bits & 4) != 0));
    fcjs_def_prop(vm, id, "dotAll", fcjs_bool((flags_bits & 8) != 0));
    fcjs_def_prop(vm, id, "unicode", fcjs_bool((flags_bits & 16) != 0));
    fcjs_def_prop(vm, id, "sticky", fcjs_bool((flags_bits & 32) != 0));
    re_ensure_compiled(vm, o);
    if (vm->has_exc)
        return fcjs_obj_val(id);
    return fcjs_obj_val(id);
}

int fcjs_is_regexp(fc_js_vm *vm, fc_js_value v) {
    fc_js_object *o = fcjs_obj_of(vm, v);
    return o != (fc_js_object *)0 && o->kind == JSO_REGEXP;
}

int fcjs_regexp_match_at(fc_js_vm *vm, fc_js_value re, const char *str, uint32_t len,
                         uint32_t start, fcjs_rematch *out) {
    fc_js_object *o = fcjs_obj_of(vm, re);
    const char *base;
    uint32_t ngroups, i;
    regmatch_t pm[33];
    int eflags = 0;
    int rc;
    out->matched = 0;
    out->start = 0u;
    out->end = 0u;
    out->ngroups = 0u;
    if (o == (fc_js_object *)0 || o->kind != JSO_REGEXP)
        return -1;
    if (!re_ensure_compiled(vm, o))
        return -1;
    if (start > len)
        return 0;
    base = str + start;
    ngroups = (uint32_t)((regex_t *)o->re_compiled)->re_nsub + 1u;
    if (ngroups > 33u) ngroups = 33u;
    if (start > 0u) eflags |= REG_NOTBOL;
    rc = regexec((regex_t *)o->re_compiled, base, (size_t)ngroups, pm, eflags);
    if (rc != 0)
        return 0;
    if (pm[0].rm_so < 0)
        return 0;
    out->matched = 1;
    out->start = start + (uint32_t)pm[0].rm_so;
    out->end = start + (uint32_t)pm[0].rm_eo;
    out->ngroups = ngroups;
    for (i = 1u; i < ngroups; i++) {
        if (pm[i].rm_so < 0) {
            out->gstart[i] = 0xFFFFFFFFu;
            out->gend[i] = 0xFFFFFFFFu;
        } else {
            out->gstart[i] = start + (uint32_t)pm[i].rm_so;
            out->gend[i] = start + (uint32_t)pm[i].rm_eo;
        }
    }
    return 0;
}

static int re_get_lastindex(fc_js_vm *vm, fc_js_value re) {
    fc_js_value v = fcjs_get_prop_cstr(vm, re, "lastIndex");
    return fcjs_to_int(vm, v);
}

static void re_set_lastindex(fc_js_vm *vm, fc_js_value re, int v) {
    fcjs_set_prop_cstr(vm, re, "lastIndex", fcjs_num((double)v));
}

static fc_js_value re_build_array(fc_js_vm *vm, fc_js_value re, fc_js_value str_val,
                                  const char *str, const fcjs_rematch *m) {
    fc_js_value arr = fcjs_new_array(vm);
    uint32_t oid = fcjs_obj_id_of(arr);
    uint32_t i;
    for (i = 0u; i < m->ngroups; i++) {
        if (i == 0u) {
            fcjs_array_push(vm, arr, fcjs_str(vm, str + m->start, m->end - m->start));
        } else if (m->gstart[i] == 0xFFFFFFFFu) {
            fcjs_array_push(vm, arr, fcjs_undef());
        } else {
            fcjs_array_push(vm, arr, fcjs_str(vm, str + m->gstart[i], m->gend[i] - m->gstart[i]));
        }
    }
    fcjs_def_prop(vm, oid, "index", fcjs_num((double)m->start));
    fcjs_def_prop(vm, oid, "input", str_val);
    return arr;
}

static fc_js_value regexp_exec_value(fc_js_vm *vm, fc_js_value re, fc_js_value str_val) {
    fc_js_object *o = fcjs_obj_of(vm, re);
    uint32_t sid = fcjs_to_string_id(vm, str_val);
    const char *str = fcjs_str_data(vm, sid);
    uint32_t len = fcjs_str_len(vm, sid);
    int global = o != (fc_js_object *)0 && (o->re_flags_bits & 1);
    int sticky = o != (fc_js_object *)0 && (o->re_flags_bits & 32);
    uint32_t start = 0u;
    fcjs_rematch m;
    if (o == (fc_js_object *)0 || o->kind != JSO_REGEXP)
        return fcjs_null();
    if (global || sticky) {
        int li = re_get_lastindex(vm, re);
        if (li < 0) li = 0;
        start = (uint32_t)li;
        if (start > len) {
            re_set_lastindex(vm, re, 0);
            return fcjs_null();
        }
    }
    if (fcjs_regexp_match_at(vm, re, str, len, start, &m) != 0) {
        if (vm->has_exc) return fcjs_undef();
        if (global || sticky) re_set_lastindex(vm, re, 0);
        return fcjs_null();
    }
    if (!m.matched) {
        if (global || sticky) re_set_lastindex(vm, re, 0);
        return fcjs_null();
    }
    if (global || sticky) {
        int next = (int)m.end;
        if (m.end == m.start) next = (int)m.end + 1;
        re_set_lastindex(vm, re, next);
    }
    return re_build_array(vm, re, fcjs_str_id(vm, sid), str, &m);
}

static fc_js_value regexp_exec_fn(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    return regexp_exec_value(vm, t, arg_at(a, ac, 0));
}

static fc_js_value regexp_test_fn(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fc_js_value r = regexp_exec_value(vm, t, arg_at(a, ac, 0));
    if (vm->has_exc) return fcjs_undef();
    return fcjs_bool(!fcjs_is_null(r));
}

static fc_js_value regexp_tostring_fn(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fc_js_object *o = fcjs_obj_of(vm, t);
    char fl[16];
    ReStrBuf b;
    (void)a; (void)ac;
    if (o == (fc_js_object *)0 || o->kind != JSO_REGEXP)
        return fcjs_cstr(vm, "/(?:)/");
    re_flags_str(o->re_flags_bits, fl, sizeof(fl));
    b.putc( '/');
    b.puts( o->re_pattern != (char *)0 ? o->re_pattern : "");
    b.putc( '/');
    b.puts( fl);
    {
        fc_js_value r = fcjs_str(vm, b.data != (char *)0 ? b.data : "", b.len);
        b.drop();
        return r;
    }
}

static fc_js_value regexp_ctor_fn(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    fc_js_value patv = arg_at(a, ac, 0);
    fc_js_value flv = arg_at(a, ac, 1);
    const char *pat = "";
    uint32_t plen = 0u;
    int bits = 0;
    (void)t;
    if (fcjs_is_regexp(vm, patv)) {
        fc_js_object *po = fcjs_obj_of(vm, patv);
        plen = po->re_pattern != (char *)0 ? (uint32_t)strlen(po->re_pattern) : 0u;
        pat = po->re_pattern != (char *)0 ? po->re_pattern : "";
        if (fcjs_is_undef(flv))
            bits = po->re_flags_bits;
    } else if (!fcjs_is_undef(patv)) {
        uint32_t sid = fcjs_to_string_id(vm, patv);
        pat = fcjs_str_data(vm, sid);
        plen = fcjs_str_len(vm, sid);
    }
    if (!fcjs_is_undef(flv)) {
        uint32_t fsid = fcjs_to_string_id(vm, flv);
        bits = re_flags_bits(fcjs_str_data(vm, fsid), fcjs_str_len(vm, fsid));
    }
    {
        return fcjs_new_regexp(vm, pat, plen, bits);
    }
}

static fc_js_value re_from_arg(fc_js_vm *vm, fc_js_value arg) {
    if (fcjs_is_regexp(vm, arg))
        return arg;
    if (fcjs_is_undef(arg))
        return fcjs_new_regexp(vm, "", 0u, 0);
    {
        uint32_t sid = fcjs_to_string_id(vm, arg);
        return fcjs_new_regexp(vm, fcjs_str_data(vm, sid), fcjs_str_len(vm, sid), 0);
    }
}

fc_js_value fcjs_str_match(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    uint32_t sid = fcjs_to_string_id(vm, t);
    const char *str = fcjs_str_data(vm, sid);
    uint32_t len = fcjs_str_len(vm, sid);
    fc_js_value re = re_from_arg(vm, arg_at(a, ac, 0));
    fc_js_object *o = fcjs_obj_of(vm, re);
    if (vm->has_exc) return fcjs_undef();
    if (o == (fc_js_object *)0 || o->kind != JSO_REGEXP)
        return fcjs_null();
    if (o->re_flags_bits & 1) {
        fc_js_value out = fcjs_new_array(vm);
        uint32_t pos = 0u;
        int guard = 0;
        re_set_lastindex(vm, re, 0);
        while (pos <= len && guard++ < 100000) {
            fcjs_rematch m;
            if (fcjs_regexp_match_at(vm, re, str, len, pos, &m) != 0) break;
            if (!m.matched) break;
            fcjs_array_push(vm, out, fcjs_str(vm, str + m.start, m.end - m.start));
            if (m.end == m.start) pos = m.end + 1u;
            else pos = m.end;
        }
        re_set_lastindex(vm, re, 0);
        if (fcjs_array_length(vm, out) == 0u) return fcjs_null();
        return out;
    }
    return regexp_exec_value(vm, re, fcjs_str_id(vm, sid));
}

fc_js_value fcjs_str_search(fc_js_vm *vm, fc_js_value t, fc_js_value *a, uint32_t ac) {
    uint32_t sid = fcjs_to_string_id(vm, t);
    const char *str = fcjs_str_data(vm, sid);
    uint32_t len = fcjs_str_len(vm, sid);
    fc_js_value re = re_from_arg(vm, arg_at(a, ac, 0));
    fcjs_rematch m;
    if (vm->has_exc) return fcjs_num(-1.0);
    if (fcjs_regexp_match_at(vm, re, str, len, 0u, &m) != 0)
        return fcjs_num(-1.0);
    if (!m.matched) return fcjs_num(-1.0);
    return fcjs_num((double)m.start);
}

static void re_append_expansion(fc_js_vm *vm, ReStrBuf *b, uint32_t rsid,
                                const char *hay, uint32_t hlen, const fcjs_rematch *m) {
    const char *r = fcjs_str_data(vm, rsid);
    uint32_t rlen = fcjs_str_len(vm, rsid);
    uint32_t k = 0u;
    while (k < rlen) {
        if (r[k] == '$' && k + 1u < rlen) {
            char n = r[k + 1u];
            if (n == '&') {
                b->put( hay + m->start, m->end - m->start);
                k += 2u;
                continue;
            }
            if (n == '$') {
                b->putc( '$');
                k += 2u;
                continue;
            }
            if (n == '`') {
                b->put( hay, m->start);
                k += 2u;
                continue;
            }
            if (n == '\'') {
                b->put( hay + m->end, hlen - m->end);
                k += 2u;
                continue;
            }
            if (n >= '1' && n <= '9') {
                uint32_t gi = (uint32_t)(n - '0');
                if (k + 2u < rlen && r[k + 2u] >= '0' && r[k + 2u] <= '9') {
                    uint32_t two = gi * 10u + (uint32_t)(r[k + 2u] - '0');
                    if (two < m->ngroups) {
                        gi = two;
                        k += 1u;
                    }
                }
                if (gi < m->ngroups && m->gstart[gi] != 0xFFFFFFFFu)
                    b->put( hay + m->gstart[gi], m->gend[gi] - m->gstart[gi]);
                k += 2u;
                continue;
            }
        }
        b->putc( r[k]);
        k++;
    }
}

fc_js_value fcjs_str_replace_regex(fc_js_vm *vm, fc_js_value t, fc_js_value re,
                                   fc_js_value repl, int force_all) {
    uint32_t sid = fcjs_to_string_id(vm, t);
    const char *hay = fcjs_str_data(vm, sid);
    uint32_t hlen = fcjs_str_len(vm, sid);
    fc_js_object *o = fcjs_obj_of(vm, re);
    int is_fn = fcjs_is_function(vm, repl);
    uint32_t rsid = 0u;
    int global;
    uint32_t pos = 0u;
    int guard = 0;
    ReStrBuf b;
    if (o == (fc_js_object *)0 || o->kind != JSO_REGEXP)
        return fcjs_str_id(vm, sid);
    global = force_all || ((o->re_flags_bits & 1) != 0);
    if (!is_fn) rsid = fcjs_to_string_id(vm, repl);
    b.data = (char *)malloc(64u);
    if (b.data == (char *)0) return fcjs_str_id(vm, sid);
    b.len = 0u;
    b.cap = 64u;
    b.data[0] = '\0';
    while (pos <= hlen && guard++ < 100000) {
        fcjs_rematch m;
        if (fcjs_regexp_match_at(vm, re, hay, hlen, pos, &m) != 0) break;
        if (!m.matched) break;
        b.put( hay + pos, m.start - pos);
        if (is_fn) {
            fc_js_value fargs[36];
            uint32_t fc = 0u, gi;
            for (gi = 0u; gi < m.ngroups && gi < 32u; gi++) {
                if (gi == 0u) fargs[fc++] = fcjs_str(vm, hay + m.start, m.end - m.start);
                else if (m.gstart[gi] == 0xFFFFFFFFu) fargs[fc++] = fcjs_undef();
                else fargs[fc++] = fcjs_str(vm, hay + m.gstart[gi], m.gend[gi] - m.gstart[gi]);
            }
            fargs[fc++] = fcjs_num((double)m.start);
            fargs[fc++] = fcjs_str_id(vm, sid);
            {
                fc_js_value rr = fcjs_call(vm, repl, fcjs_undef(), fargs, fc);
                if (vm->has_exc) { b.drop(); return fcjs_undef(); }
                {
                    uint32_t rs = fcjs_to_string_id(vm, rr);
                    b.put( fcjs_str_data(vm, rs), fcjs_str_len(vm, rs));
                }
            }
        } else {
            re_append_expansion(vm, &b, rsid, hay, hlen, &m);
        }
        if (m.end == m.start) {
            if (m.end < hlen) b.putc( hay[m.end]);
            pos = m.end + 1u;
        } else {
            pos = m.end;
        }
        if (!global) break;
    }
    if (pos <= hlen) b.put( hay + pos, hlen - pos);
    {
        fc_js_value out = fcjs_str(vm, b.data != (char *)0 ? b.data : "", b.len);
        b.drop();
        return out;
    }
}

fc_js_value fcjs_str_split_regex(fc_js_vm *vm, fc_js_value t, fc_js_value re, uint32_t limit) {
    uint32_t sid = fcjs_to_string_id(vm, t);
    const char *str = fcjs_str_data(vm, sid);
    uint32_t len = fcjs_str_len(vm, sid);
    fc_js_value arr = fcjs_new_array(vm);
    uint32_t pos = 0u;
    int guard = 0;
    if (limit == 0u) return arr;
    while (pos <= len && guard++ < 100000) {
        fcjs_rematch m;
        if (fcjs_regexp_match_at(vm, re, str, len, pos, &m) != 0) break;
        if (!m.matched) break;
        if (m.start == pos && m.end == pos) {
            if (pos >= len) break;
            pos++;
            continue;
        }
        if (fcjs_array_length(vm, arr) >= limit) return arr;
        fcjs_array_push(vm, arr, fcjs_str(vm, str + pos, m.start - pos));
        pos = m.end;
        if (m.end == m.start) pos = m.end + 1u;
    }
    if (fcjs_array_length(vm, arr) < limit)
        fcjs_array_push(vm, arr, fcjs_str(vm, str + pos, len - pos));
    return arr;
}

void fcjs_init_regexp(fc_js_vm *vm) {
    fc_js_value c;
    def_method(vm, vm->proto_regexp, "exec", regexp_exec_fn);
    def_method(vm, vm->proto_regexp, "test", regexp_test_fn);
    def_method(vm, vm->proto_regexp, "toString", regexp_tostring_fn);
    c = fcjs_new_native(vm, "RegExp", regexp_ctor_fn);
    fcjs_def_prop(vm, fcjs_obj_id_of(c), "prototype", fcjs_obj_val(vm->proto_regexp));
    fcjs_def_prop(vm, vm->proto_regexp, "constructor", c);
    fcjs_global_set(vm, "RegExp", c);
}
