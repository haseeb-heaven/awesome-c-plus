/* cb_extract_select.cp — selector-driven extraction from a JSON spec. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <regex.h>
#include "../include/cb_extract.hp"
#include "cb_extract_int.h"

static CPLUS_NULLABLE const char *json_opt_str(const CbxJson *v, const char *key) {
    const CbxJson *x;
    if (!v || v->type != CBX_JSON_OBJ) return NULL;
    x = cbx_json_get(v, key);
    if (x && x->type == CBX_JSON_STR) return x->str ? x->str : "";
    return NULL;
}

static int json_opt_bool(const CbxJson *v, const char *key) {
    const CbxJson *x;
    if (!v || v->type != CBX_JSON_OBJ) return 0;
    x = cbx_json_get(v, key);
    if (x && x->type == CBX_JSON_BOOL) return x->boolean;
    return 0;
}

static int json_opt_uint(const CbxJson *v, const char *key, unsigned long *out) {
    const CbxJson *x;
    if (!v || v->type != CBX_JSON_OBJ) return 0;
    x = cbx_json_get(v, key);
    if (x && x->type == CBX_JSON_NUM && x->number >= 0) {
        *out = (unsigned long)x->number;
        return 1;
    }
    return 0;
}

static void clean_field(const char *value, const char *pattern, const CbxJson *v, CbBuf *out, int *ok) {
    regex_t re;
    int rc;
    *ok = 1;
    rc = regcomp(&re, pattern, REG_EXTENDED);
    if (rc != 0) {
        *ok = 0;
        return;
    }
    {
        const char *replacement = json_opt_str(v, "replace");
        if (!replacement) {
            regmatch_t m[16];
            unsigned long group = 0;
            json_opt_uint(v, "group", &group);
            if (group > 9) group = 0;
            rc = regexec(&re, value, 16, m, 0);
            if (rc != 0 || m[group].rm_so < 0) {
                *ok = 0;
                regfree(&re);
                return;
            }
            out->append(value + m[group].rm_so, (size_t)(m[group].rm_eo - m[group].rm_so));
            regfree(&re);
            return;
        }
        /* replace every match, expanding $1..$9 */
        {
            size_t at = 0, len = strlen(value), start = 0;
            while (start <= len) {
                regmatch_t m[10];
                size_t i;
                if (regexec(&re, value + start, 10, m, 0) != 0) break;
                if (m[0].rm_so < 0) break;
                {
                    size_t lo = start + (size_t)m[0].rm_so;
                    size_t hi = start + (size_t)m[0].rm_eo;
                    out->append(value + at, lo - at);
                    for (i = 0; replacement[i]; i++) {
                        if (replacement[i] == '$' && replacement[i + 1] >= '1' && replacement[i + 1] <= '9') {
                            int g = replacement[i + 1] - '0';
                            if (m[g].rm_so >= 0 && m[g].rm_eo >= m[g].rm_so) {
                                out->append(value + start + m[g].rm_so, (size_t)(m[g].rm_eo - m[g].rm_so));
                            }
                            i++;
                        } else {
                            out->putc(replacement[i]);
                        }
                    }
                    at = hi;
                    if (hi == start + (size_t)m[0].rm_so) {
                        start = hi + 1;
                        while (start < len && ((unsigned char)value[start] & 0xC0) == 0x80) start++;
                    } else {
                        start = hi;
                    }
                }
            }
            if (at < len) out->append(value + at, len - at);
        }
        regfree(&re);
    }
}

static int parse_number(const char *s, double *out, int *is_int, long long *iv) {
    const char *p = s;
    char *end = (char *)s;
    double d;
    int neg = 0, digits = 0, frac = 0;
    while (*p && cbx_is_ws((unsigned char)*p)) p++;
    if (*p == '-' || *p == '+') {
        neg = (*p == '-');
        p++;
    }
    while (*p >= '0' && *p <= '9') {
        digits++;
        p++;
    }
    if (*p == '.') {
        frac = 1;
        p++;
        while (*p >= '0' && *p <= '9') {
            digits++;
            p++;
        }
    }
    while (*p && cbx_is_ws((unsigned char)*p)) p++;
    if (*p != 0 || digits == 0) return 0;
    d = strtod(s, &end);
    if (!end || end == s) return 0;
    *out = d;
    if (!frac) {
        long long v = 0;
        const char *q = s;
        while (*q && cbx_is_ws((unsigned char)*q)) q++;
        if (*q == '-' || *q == '+') q++;
        while (*q >= '0' && *q <= '9') {
            v = v * 10 + (*q - '0');
            q++;
        }
        if (neg) v = -v;
        *iv = v;
        *is_int = 1;
    } else {
        *is_int = 0;
    }
    return 1;
}

static void field_value(const CbDom *dom, const CbStyleTable *styles, uint32_t node, const CbxJson *v,
                        CbBuf *out) {
    const char *kind = json_opt_str(v, "type");
    const char *attr = json_opt_str(v, "attr");
    const char *pattern;
    CbBuf s;
    int have = 0;
    int rc = 0;
    s.init();
    if (!kind) kind = "";
    if (attr && attr[0]) {
        const char *val;
        if (!dom->has_attr(node, attr)) {
            s.drop();
            out->append("null", 4);
            return;
        }
        val = dom->attr(node, attr);
        if (json_opt_bool(v, "absolute")) {
            CbxBase base;
            cbx_base_init(&base);
            cbx_base_of(dom, "", &base);
            cbx_url_value(&base, val, &s);
            cbx_base_drop(&base);
        } else {
            /* attribute value may belong to a non-HTML element; keep as written */
            s.puts(val);
        }
        have = 1;
    } else if (strcmp(kind, "html") == 0 || strcmp(kind, "outer_html") == 0) {
        CbExtractOpts local;
        cb_extract_opts_init(&local);
        if (strcmp(kind, "outer_html") == 0) {
            cb_html_serialize(dom, node, &s);
        } else {
            cb_html_serialize_children(dom, node, &s);
        }
        have = 1;
    } else if (strcmp(kind, "markdown") == 0) {
        rc = cbx_markdown_at(dom, styles, NULL, node, &s);
        have = rc == 0;
    } else if (strcmp(kind, "text") == 0 || strcmp(kind, "number") == 0 || kind[0] == 0) {
        const char *nm = cbx_tag_name(dom, node);
        if (strcmp(nm, "title") == 0) {
            CbBuf raw;
            raw.init();
            dom->text_content(node, &raw);
            cbx_collapse(raw.data ? raw.data : "", raw.len, &s);
            raw.drop();
            have = 1;
        } else {
            have = cbx_visible_text(dom, styles, node, 0, 0, &s) == 0;
        }
    } else {
        s.drop();
        out->append("null", 4);
        return;
    }
    (void)rc;
    if (!have) {
        s.drop();
        out->append("null", 4);
        return;
    }
    {
        CbBuf cleaned;
        cleaned.init();
        pattern = json_opt_str(v, "regex");
        if (pattern && pattern[0]) {
            int ok = 0;
            clean_field(s.data ? s.data : "", pattern, v, &cleaned, &ok);
            if (!ok) {
                cleaned.drop();
                s.drop();
                out->append("null", 4);
                return;
            }
            s.drop();
            s = cplus_move(cleaned);
        } else {
            cleaned.drop();
        }
    }
    if (strcmp(kind, "number") == 0) {
        double d = 0;
        int is_int = 0;
        long long iv = 0;
        if (parse_number(s.data ? s.data : "", &d, &is_int, &iv)) {
            char num[64];
            if (is_int) {
                snprintf(num, sizeof(num), "%lld", iv);
            } else {
                snprintf(num, sizeof(num), "%.15g", d);
            }
            out->puts(num);
        } else {
            out->append("null", 4);
        }
        s.drop();
        return;
    }
    cbx_json_append(out, s.data ? s.data : "");
    s.drop();
}

static void emit_fields(const CbDom *dom, const CbStyleTable *styles, uint32_t root, const CbxJson *obj,
                        CbBuf *out, int depth, int *budget);

static void emit_field_entries(const CbDom *dom, const CbStyleTable *styles, uint32_t root,
                               const CbxJson *fields, CbBuf *out, int depth, int *budget) {
    size_t i;
    if (depth > 24 || *budget <= 0 || !fields || fields->type != CBX_JSON_OBJ) {
        out->append("null", 4);
        return;
    }
    out->putc('{');
    for (i = 0; i < fields->count; i++) {
        const CbxJson *v = fields->items[i];
        CPLUS_NULLABLE const char *sel_opt = NULL;
        CPLUS_NULLABLE const char *sel = NULL;
        int all, hits_ok = 0;
        CbNodeList list;
        uint32_t single = CB_NODE_NONE;
        if (i > 0) out->putc(',');
        cbx_json_append(out, fields->keys[i]);
        out->putc(':');
        if (!v) {
            out->append("null", 4);
            continue;
        }
        if (v->type == CBX_JSON_STR) {
            sel = v->str ? v->str : "";
        } else if (v->type == CBX_JSON_OBJ) {
            sel_opt = json_opt_str(v, "selector");
            sel = sel_opt ? sel_opt : "";
        } else {
            out->append("null", 4);
            continue;
        }
        all = json_opt_bool(v, "all") || json_opt_bool(v, "list");
        {
        const char *sel_safe = sel ? sel : "";
        list.init();
        if (*budget > 0) {
            (*budget)--;
            if (strcmp(sel_safe, ":scope") == 0 || (sel_safe[0] == 0 && v->type == CBX_JSON_OBJ)) {
                hits_ok = 1;
                single = root;
            } else {
                int n = cb_css_select_all(dom, root, sel_safe, &list);
                if (n >= 0) {
                    hits_ok = 1;
                    if (all) {
                        /* keep all */
                    } else if (list.count > 0) {
                        single = list.items[0];
                    } else {
                        single = CB_NODE_NONE;
                    }
                }
            }
        }
        }
        if (!hits_ok) {
            list.drop();
            out->append("null", 4);
            continue;
        }
        {
            const CbxJson *sub = (v->type == CBX_JSON_OBJ) ? cbx_json_get(v, "fields") : NULL;
            size_t count = (all && single == CB_NODE_NONE) ? list.count : (all ? (size_t)(list.count ? list.count : 1) : (single != CB_NODE_NONE ? 1 : 0));
            size_t j;
            if (all && single != CB_NODE_NONE && list.count == 0) count = 1;
            if (all) out->putc('[');
            if (!all && count == 0) out->append("null", 4);
            for (j = 0; j < count; j++) {
                uint32_t hit;
                if (all) {
                    hit = (list.count > 0) ? list.items[j] : single;
                } else {
                    hit = single;
                }
                if (j > 0) out->putc(',');
                if (*budget <= 0) {
                    out->append("null", 4);
                    continue;
                }
                (*budget)--;
                if (sub) {
                    emit_fields(dom, styles, hit, sub, out, depth + 1, budget);
                } else {
                    field_value(dom, styles, hit, v, out);
                }
            }
            if (all) out->putc(']');
        }
        list.drop();
    }
    out->putc('}');
}

static void emit_fields(const CbDom *dom, const CbStyleTable *styles, uint32_t root, const CbxJson *obj,
                        CbBuf *out, int depth, int *budget) {
    emit_field_entries(dom, styles, root, obj, out, depth, budget);
}

int cb_extract_spec(const CbDom *dom, const CbStyleTable *styles, const char *spec_json, CbBuf *out) {
    CbxJson *spec;
    size_t len;
    int budget = 100000;
    uint32_t root;
    if (!dom || !out) return -1;
    out->clear();
    if (!spec_json) {
        out->append("null", 4);
        return 0;
    }
    len = strlen(spec_json);
    spec = cbx_json_parse(spec_json, len);
    if (!spec || spec->type != CBX_JSON_OBJ) {
        cbx_json_free(spec);
        out->append("null", 4);
        return 0;
    }
    root = dom->root;
    emit_fields(dom, styles, root, spec, out, 0, &budget);
    cbx_json_free(spec);
    return 0;
}
