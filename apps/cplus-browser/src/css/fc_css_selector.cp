/* fc_css_selector.cp — Selectors Level 4 parser, specificity and matcher.
 *
 * Selectors are compiled into fc_stylesheet.selectors as an array of fc_sel
 * (one complex selector each); each fc_sel points at fc_sel_part compounds and
 * fc_sel_simple entries.  Strings (names, attribute values, pseudo arguments)
 * live in fc_stylesheet.text so the arena survives without heap ownership.
 *
 * Matching walks the fc_document tree using only the frozen fc_dom.hp
 * accessors (fc_dom_node, fc_dom_tag) and the documented fc_node / fc_attr
 * layout (attrs and text live in doc->attrs / doc->text).
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "fc_css_internal.hp"

static int g_fc_css_falco_compat = 0;

void fc_css_set_debug_fidelity(int on) {
    g_fc_css_falco_compat = on != 0 ? 1 : 0;
}

int fc_css_debug_fidelity(void) {
    return g_fc_css_falco_compat;
}

#define SEL_MAX_PARTS 64
#define SEL_MAX_SIMPLES 64
#define SEL_MAX_LIST 64
#define SEL_MAX_DEPTH 8

/* ------------------------------------------------------------------ */
/* specificity helpers                                                */
/* ------------------------------------------------------------------ */

static fc_specificity spec_make(uint32_t a, uint32_t b, uint32_t c) {
    fc_specificity s;
    s.a = a;
    s.b = b;
    s.c = c;
    return s;
}

static fc_specificity spec_add(fc_specificity x, fc_specificity y) {
    return spec_make(x.a + y.a, x.b + y.b, x.c + y.c);
}

static int spec_cmp(fc_specificity x, fc_specificity y) {
    if (x.a != y.a)
        return x.a < y.a ? -1 : 1;
    if (x.b != y.b)
        return x.b < y.b ? -1 : 1;
    if (x.c != y.c)
        return x.c < y.c ? -1 : 1;
    return 0;
}

static fc_specificity spec_max(fc_specificity x, fc_specificity y) {
    return spec_cmp(x, y) >= 0 ? x : y;
}

/* ------------------------------------------------------------------ */
/* name reading                                                       */
/* ------------------------------------------------------------------ */

static int sel_is_ws(int c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

static int sel_ident_start(int c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c >= 0x80;
}

static int sel_ident_char(int c) {
    return sel_ident_start(c) || (c >= '0' && c <= '9') || c == '-';
}

static int sel_hex(int c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

static int sel_valid_escape(const char *s, uint32_t len, uint32_t pos) {
    if (pos + 1u >= len || s[pos] != '\\')
        return 0;
    return s[pos + 1u] != '\n';
}

static uint32_t sel_consume_escape(const char *s, uint32_t len, uint32_t pos) {
    uint32_t q;
    if (pos >= len || s[pos] != '\\')
        return pos;
    q = pos + 1u;
    if (q >= len)
        return q;
    if (sel_hex((int)(unsigned char)s[q])) {
        uint32_t n = 0u;
        while (q < len && n < 6u && sel_hex((int)(unsigned char)s[q])) {
            q++;
            n++;
        }
        if (q < len && sel_is_ws((int)(unsigned char)s[q])) {
            if (s[q] == '\r' && q + 1u < len && s[q + 1u] == '\n')
                q++;
            q++;
        }
        return q;
    }
    return q + 1u;
}

static int sel_starts_ident(const char *s, uint32_t len, uint32_t pos) {
    int c0;
    if (pos >= len)
        return 0;
    c0 = (int)(unsigned char)s[pos];
    if (c0 == '-') {
        int c1;
        if (pos + 1u >= len)
            return 0;
        c1 = (int)(unsigned char)s[pos + 1u];
        if (sel_ident_start(c1) || c1 == '-')
            return 1;
        if (c1 == '\\' && sel_valid_escape(s, len, pos + 1u))
            return 1;
        return 0;
    }
    if (sel_ident_start(c0))
        return 1;
    if (c0 == '\\')
        return sel_valid_escape(s, len, pos);
    return 0;
}

static void sel_lower(char *buf, uint32_t n);

class SelParse {
    fc_stylesheet *sheet;
    const char *s;
    uint32_t len;
    uint32_t pos;
    int depth;
    int err;

    SelParse(void) {
        this->sheet = (fc_stylesheet *)0;
        this->s = (const char *)0;
        this->len = 0u;
        this->pos = 0u;
        this->depth = 0;
        this->err = 0;
    }

    int skip_ws(void) {
        int skipped = 0;
        for (;;) {
            if (this->pos < this->len && sel_is_ws((int)(unsigned char)this->s[this->pos])) {
                this->pos++;
                skipped = 1;
                continue;
            }
            if (this->pos + 1u < this->len && this->s[this->pos] == '/' && this->s[this->pos + 1u] == '*') {
                uint32_t q = this->pos + 2u;
                while (q + 1u < this->len && !(this->s[q] == '*' && this->s[q + 1u] == '/'))
                    q++;
                this->pos = (q + 1u < this->len) ? q + 2u : this->len;
                skipped = 1;
                continue;
            }
            break;
        }
        return skipped;
    }

    uint32_t read_ident(char *buf, uint32_t cap, int lower) {
        uint32_t start;
        uint32_t q;
        if (!sel_starts_ident(this->s, this->len, this->pos))
            return 0u;
        start = this->pos;
        q = start;
        while (q < this->len) {
            int c = (int)(unsigned char)this->s[q];
            if (c == '\\' && sel_valid_escape(this->s, this->len, q)) {
                q = sel_consume_escape(this->s, this->len, q);
                continue;
            }
            if (sel_ident_char(c)) {
                q++;
                continue;
            }
            break;
        }
        this->pos = q;
        return this->decode_name(start, q, buf, cap, lower);
    }

    uint32_t decode_name(uint32_t start, uint32_t end, char *out, uint32_t cap, int lower) {
        int n;
        uint32_t raw_len = end - start;
        if (raw_len == 0u || raw_len >= 256u)
            return 0u;
        n = fc_css_unescape(this->s + start, raw_len, out, cap);
        if (n <= 0)
            return 0u;
        if (lower)
            sel_lower(out, (uint32_t)n);
        return (uint32_t)n;
    }

    int read_paren_arg(uint32_t *out_start, uint32_t *out_len) {
        uint32_t q;
        int depth;
        if (this->pos >= this->len || this->s[this->pos] != '(')
            return 0;
        q = this->pos + 1u;
        depth = 1;
        *out_start = q;
        while (q < this->len) {
            int c = (int)(unsigned char)this->s[q];
            if (c == '"' || c == '\'') {
                int quote = c;
                q++;
                while (q < this->len) {
                    int cc = (int)(unsigned char)this->s[q];
                    if (cc == '\\' && q + 1u < this->len) {
                        q += 2u;
                        continue;
                    }
                    if (cc == quote) {
                        q++;
                        break;
                    }
                    q++;
                }
                continue;
            }
            if (c == '(') {
                depth++;
                q++;
                continue;
            }
            if (c == ')') {
                depth--;
                if (depth == 0) {
                    *out_len = q - *out_start;
                    this->pos = q + 1u;
                    return 1;
                }
                q++;
                continue;
            }
            q++;
        }
        this->pos = q;
        return 0;
    }
};

static void sel_lower(char *buf, uint32_t n) {
    uint32_t i;
    for (i = 0u; i < n; i++) {
        int c = (int)(unsigned char)buf[i];
        if (c >= 'A' && c <= 'Z')
            buf[i] = (char)(c + 32);
    }
}

/* Decode an ident-ish span into `out`; returns decoded length or 0. */

/* Read an ident at p->pos, decode into buf (lower-cased when `lower`). */

static int sp_name_eq(const char *a, uint32_t alen, const char *b) {
    uint32_t blen;
    if (a == (const char *)0 || b == (const char *)0)
        return 0;
    blen = (uint32_t)strlen(b);
    if (alen != blen)
        return 0;
    return fc_css_ieq_n(a, b, alen);
}

/* ------------------------------------------------------------------ */
/* pseudo-class table                                                 */
/* ------------------------------------------------------------------ */

typedef struct pseudo_entry {
    const char *name;
    uint32_t id;
} pseudo_entry;

static const pseudo_entry sel_pseudo_table[] = {
    {"root", FC_PSEUDO_ROOT},
    {"empty", FC_PSEUDO_EMPTY},
    {"first-child", FC_PSEUDO_FIRST_CHILD},
    {"last-child", FC_PSEUDO_LAST_CHILD},
    {"only-child", FC_PSEUDO_ONLY_CHILD},
    {"first-of-type", FC_PSEUDO_FIRST_OF_TYPE},
    {"last-of-type", FC_PSEUDO_LAST_OF_TYPE},
    {"only-of-type", FC_PSEUDO_ONLY_OF_TYPE},
    {"nth-child", FC_PSEUDO_NTH_CHILD},
    {"nth-last-child", FC_PSEUDO_NTH_LAST_CHILD},
    {"nth-of-type", FC_PSEUDO_NTH_OF_TYPE},
    {"nth-last-of-type", FC_PSEUDO_NTH_LAST_OF_TYPE},
    {"is", FC_PSEUDO_IS},
    {"matches", FC_PSEUDO_IS},
    {"where", FC_PSEUDO_WHERE},
    {"not", FC_PSEUDO_NOT},
    {"has", FC_PSEUDO_HAS},
    {"hover", FC_PSEUDO_HOVER},
    {"active", FC_PSEUDO_ACTIVE},
    {"focus", FC_PSEUDO_FOCUS},
    {"focus-visible", FC_PSEUDO_FOCUS_VISIBLE},
    {"focus-within", FC_PSEUDO_FOCUS_WITHIN},
    {"visited", FC_PSEUDO_VISITED},
    {"target", FC_PSEUDO_TARGET},
    {"checked", FC_PSEUDO_CHECKED},
    {"disabled", FC_PSEUDO_DISABLED},
    {"enabled", FC_PSEUDO_ENABLED},
    {"required", FC_PSEUDO_REQUIRED},
    {"optional", FC_PSEUDO_OPTIONAL},
    {"read-only", FC_PSEUDO_READ_ONLY},
    {"read-write", FC_PSEUDO_READ_WRITE},
    {"valid", FC_PSEUDO_VALID},
    {"invalid", FC_PSEUDO_INVALID},
    {"lang", FC_PSEUDO_LANG},
    {"dir", FC_PSEUDO_DIR},
    {"link", FC_PSEUDO_LINK},
    {"any-link", FC_PSEUDO_ANY_LINK},
    {"placeholder-shown", FC_PSEUDO_PLACEHOLDER_SHOWN},
    {"scope", FC_PSEUDO_SCOPE},
    {"defined", FC_PSEUDO_DEFINED},
    {(const char *)0, 0u}
};

static uint32_t sel_lookup_pseudo(const char *name, uint32_t n) {
    uint32_t i;
    for (i = 0u; sel_pseudo_table[i].name != (const char *)0; i++) {
        if (sp_name_eq(name, n, sel_pseudo_table[i].name))
            return sel_pseudo_table[i].id;
    }
    return FC_PSEUDO_UNKNOWN;
}

static int sel_is_pseudo_element_name(const char *name, uint32_t n) {
    return sp_name_eq(name, n, "before") || sp_name_eq(name, n, "after") ||
           sp_name_eq(name, n, "first-line") || sp_name_eq(name, n, "first-letter") ||
           sp_name_eq(name, n, "placeholder") || sp_name_eq(name, n, "marker") ||
           sp_name_eq(name, n, "selection") || sp_name_eq(name, n, "backdrop") ||
           sp_name_eq(name, n, "file-selector-button");
}

/* ------------------------------------------------------------------ */
/* grammar                                                            */
/* ------------------------------------------------------------------ */

typedef struct sel_simple_vec {
    fc_sel_simple v[SEL_MAX_SIMPLES];
    uint32_t n;
} sel_simple_vec;

typedef struct sel_part_tmp {
    sel_simple_vec simples;
    uint32_t combinator;
} sel_part_tmp;

static void simple_clear(fc_sel_simple *s) {
    memset(s, 0, sizeof(*s));
}

/* Parse An+B. Returns 1 on success. */
static int sel_parse_anb(const char *raw, uint32_t len, int32_t *out_a, int32_t *out_b) {
    char buf[128];
    uint32_t n = 0u;
    uint32_t i;
    uint32_t q;
    int32_t a = 0;
    int32_t b = 0;
    int neg;
    int32_t val;
    if (len >= sizeof(buf))
        len = (uint32_t)sizeof(buf) - 1u;
    for (i = 0u; i < len; i++) {
        int c = (int)(unsigned char)raw[i];
        if (!sel_is_ws(c))
            ((unsigned char *)buf)[n++] = (unsigned char)c;
    }
    buf[n] = '\0';
    if (n == 0u)
        return 0;
    if (strcmp(buf, "odd") == 0) {
        *out_a = 2;
        *out_b = 1;
        return 1;
    }
    if (strcmp(buf, "even") == 0) {
        *out_a = 2;
        *out_b = 0;
        return 1;
    }
    q = 0u;
    while (q < n && buf[q] != 'n' && buf[q] != 'N')
        q++;
    if (q >= n) {
        /* pure integer */
        i = 0u;
        neg = 0;
        if (buf[i] == '+' || buf[i] == '-') {
            neg = buf[i] == '-';
            i++;
        }
        if (i >= n)
            return 0;
        val = 0;
        while (i < n) {
            int c = (int)(unsigned char)buf[i];
            if (c < '0' || c > '9')
                return 0;
            val = val * 10 + (c - '0');
            i++;
        }
        *out_a = 0;
        *out_b = neg ? -val : val;
        return 1;
    }
    /* <An> n <B> */
    if (q == 0u) {
        a = 1;
    } else if (q == 1u && buf[0] == '+') {
        a = 1;
    } else if (q == 1u && buf[0] == '-') {
        a = -1;
    } else {
        i = 0u;
        neg = 0;
        if (buf[0] == '+') {
            i = 1u;
        } else if (buf[0] == '-') {
            neg = 1;
            i = 1u;
        }
        if (i >= q)
            return 0;
        val = 0;
        while (i < q) {
            int c = (int)(unsigned char)buf[i];
            if (c < '0' || c > '9')
                return 0;
            val = val * 10 + (c - '0');
            i++;
        }
        a = neg ? -val : val;
    }
    i = q + 1u;
    if (i >= n) {
        b = 0;
    } else {
        neg = 0;
        if (buf[i] == '+') {
            i++;
        } else if (buf[i] == '-') {
            neg = 1;
            i++;
        }
        if (i >= n)
            return 0;
        val = 0;
        while (i < n) {
            int c = (int)(unsigned char)buf[i];
            if (c < '0' || c > '9')
                return 0;
            val = val * 10 + (c - '0');
            i++;
        }
        b = neg ? -val : val;
    }
    *out_a = a;
    *out_b = b;
    return 1;
}

static int sel_parse_list_inner(SelParse *p, int relative, uint32_t *out_off,
                                uint32_t *out_count, fc_specificity *out_max);
static int sel_parse_compound(SelParse *p, sel_part_tmp *part, fc_specificity *spec);


static int sp_parse_pseudo(SelParse *p, fc_sel_simple *out, fc_specificity *spec) {
    char name[128];
    uint32_t nlen;
    uint32_t id;
    int is_element = 0;
    if (p->pos >= p->len || p->s[p->pos] != ':')
        return 0;
    p->pos++;
    if (p->pos < p->len && p->s[p->pos] == ':') {
        is_element = 1;
        p->pos++;
    }
    nlen = p->read_ident( name, (uint32_t)sizeof(name), 1);
    if (nlen == 0u)
        return 0;
    if (!is_element && sel_is_pseudo_element_name(name, nlen)) {
        /* legacy single-colon pseudo-elements (:before, :after, ...) */
        int has_arg = (p->pos < p->len && p->s[p->pos] == '(') ? 1 : 0;
        if (has_arg) {
            uint32_t astart = 0u;
            uint32_t alen = 0u;
            if (!p->read_paren_arg( &astart, &alen))
                return 0;
        }
        is_element = 1;
    }
    simple_clear(out);
    if (is_element) {
        uint32_t off = fc_css_text_store(&p->sheet->text, name, nlen);
        if (off == FC_NONE_ID)
            return 0;
        out->kind = FC_SIMPLE_PSEUDO_ELEMENT;
        out->name_off = off;
        out->name_len = nlen;
        *spec = spec_add(*spec, spec_make(0u, 0u, 1u));
        return 1;
    }
    id = sel_lookup_pseudo(name, nlen);
    out->kind = FC_SIMPLE_PSEUDO;
    out->op = id;
    if (p->pos < p->len && p->s[p->pos] == '(') {
        uint32_t astart = 0u;
        uint32_t alen = 0u;
        if (!p->read_paren_arg( &astart, &alen)) {
            p->err = 1;
            return 0;
        }
        if (id == FC_PSEUDO_IS || id == FC_PSEUDO_WHERE || id == FC_PSEUDO_NOT ||
            id == FC_PSEUDO_HAS) {
            SelParse sub;
            uint32_t noff = FC_NONE_ID;
            uint32_t ncount = 0u;
            fc_specificity nmax = spec_make(0u, 0u, 0u);
            int ok;
            if (p->depth >= SEL_MAX_DEPTH) {
                p->err = 1;
                return 0;
            }
            sub.sheet = p->sheet;
            sub.s = p->s + astart;
            sub.len = alen;
            sub.pos = 0u;
            sub.depth = p->depth + 1;
            sub.err = 0;
            ok = sel_parse_list_inner(&sub, id == FC_PSEUDO_HAS ? 1 : 0, &noff, &ncount,
                                      &nmax);
            if (!ok || sub.err || ncount == 0u || sub.pos < sub.len) {
                if (id == FC_PSEUDO_IS || id == FC_PSEUDO_WHERE) {
                    /* forgiving selector list: drop the whole pseudo's match */
                    noff = FC_NONE_ID;
                    ncount = 0u;
                    nmax = spec_make(0u, 0u, 0u);
                } else {
                    p->err = 1;
                    return 0;
                }
            }
            out->list_off = noff;
            out->list_count = ncount;
            if (id == FC_PSEUDO_WHERE) {
                /* :where() contributes zero specificity */
            } else if (id == FC_PSEUDO_IS || id == FC_PSEUDO_NOT || id == FC_PSEUDO_HAS) {
                *spec = spec_add(*spec, nmax);
            }
            return 1;
        }
        if (id == FC_PSEUDO_NTH_CHILD || id == FC_PSEUDO_NTH_LAST_CHILD ||
            id == FC_PSEUDO_NTH_OF_TYPE || id == FC_PSEUDO_NTH_LAST_OF_TYPE) {
            /* split optional " of S" at top level */
            uint32_t of_pos = FC_NONE_ID;
            uint32_t i;
            int depth = 0;
            int quote = 0;
            for (i = 0u; i + 1u < alen; i++) {
                int c = (int)(unsigned char)p->s[astart + i];
                if (quote) {
                    if (c == quote)
                        quote = 0;
                    continue;
                }
                if (c == '"' || c == '\'') {
                    quote = c;
                    continue;
                }
                if (c == '(') {
                    depth++;
                    continue;
                }
                if (c == ')') {
                    if (depth > 0)
                        depth--;
                    continue;
                }
                if (depth == 0 && (c == 'o' || c == 'O') &&
                    (p->s[astart + i + 1u] == 'f' || p->s[astart + i + 1u] == 'F')) {
                    int before_ws = (i == 0u) || sel_is_ws((int)(unsigned char)p->s[astart + i - 1u]);
                    int after_ws = (i + 2u < alen) &&
                                   sel_is_ws((int)(unsigned char)p->s[astart + i + 2u]);
                    if (before_ws && after_ws) {
                        of_pos = i;
                        break;
                    }
                }
            }
            {
                uint32_t anb_len = (of_pos == FC_NONE_ID) ? alen : of_pos;
                int32_t a = 0;
                int32_t b = 0;
                if (!sel_parse_anb(p->s + astart, anb_len, &a, &b)) {
                    p->err = 1;
                    return 0;
                }
                out->nth_a = a;
                out->nth_b = b;
            }
            if (of_pos != FC_NONE_ID &&
                (id == FC_PSEUDO_NTH_CHILD || id == FC_PSEUDO_NTH_LAST_CHILD)) {
                uint32_t sstart = astart + of_pos + 2u;
                uint32_t slen = astart + alen - sstart;
                SelParse sub;
                uint32_t noff = FC_NONE_ID;
                uint32_t ncount = 0u;
                fc_specificity nmax = spec_make(0u, 0u, 0u);
                int ok;
                if (p->depth >= SEL_MAX_DEPTH) {
                    p->err = 1;
                    return 0;
                }
                sub.sheet = p->sheet;
                sub.s = p->s + sstart;
                sub.len = slen;
                sub.pos = 0u;
                sub.depth = p->depth + 1;
                sub.err = 0;
                ok = sel_parse_list_inner(&sub, 0, &noff, &ncount, &nmax);
                if (!ok || sub.err || ncount == 0u) {
                    p->err = 1;
                    return 0;
                }
                out->nth_of_off = noff;
                out->nth_of_count = ncount;
                *spec = spec_add(*spec, nmax);
            }
            *spec = spec_add(*spec, spec_make(0u, 1u, 0u));
            return 1;
        }
        /* other functional pseudo-classes: store raw argument (trimmed) */
        {
            uint32_t a = astart;
            uint32_t b = astart + alen;
            char decoded[256];
            int dn;
            while (a < b && sel_is_ws((int)(unsigned char)p->s[a]))
                a++;
            while (b > a && sel_is_ws((int)(unsigned char)p->s[b - 1u]))
                b--;
            if (b > a && (p->s[a] == '"' || p->s[a] == '\'')) {
                dn = fc_css_unescape(p->s + a, b - a, decoded, (uint32_t)sizeof(decoded));
                if (dn > 0) {
                    sel_lower(decoded, (uint32_t)dn);
                    out->value_off = fc_css_text_store(&p->sheet->text, decoded, (uint32_t)dn);
                    out->value_len = (uint32_t)dn;
                }
            } else {
                out->value_off = fc_css_text_store(&p->sheet->text, p->s + a, b - a);
                out->value_len = b - a;
            }
        }
    } else if (id == FC_PSEUDO_LANG || id == FC_PSEUDO_DIR) {
        p->err = 1;
        return 0;
    }
    if (id == FC_PSEUDO_UNKNOWN) {
        /* unknown pseudo-class: valid to parse, never matches */
    }
    *spec = spec_add(*spec, spec_make(0u, 1u, 0u));
    return 1;
}

static int sp_parse_attr(SelParse *p, fc_sel_simple *out, fc_specificity *spec) {
    char name[128];
    uint32_t nlen;
    char value[256];
    uint32_t vlen = 0u;
    uint32_t op = FC_ATTR_PRESENT;
    uint32_t off;
    if (p->pos >= p->len || p->s[p->pos] != '[')
        return 0;
    p->pos++;
    p->skip_ws();
    nlen = p->read_ident( name, (uint32_t)sizeof(name), 1);
    if (nlen == 0u)
        return 0;
    p->skip_ws();
    if (p->pos >= p->len)
        return 0;
    if (p->s[p->pos] != ']') {
        int c = (int)(unsigned char)p->s[p->pos];
        if (c == '=') {
            op = FC_ATTR_EQUALS;
            p->pos++;
        } else if ((c == '~' || c == '|' || c == '^' || c == '$' || c == '*') &&
                   p->pos + 1u < p->len && p->s[p->pos + 1u] == '=') {
            if (c == '~')
                op = FC_ATTR_INCLUDES;
            else if (c == '|')
                op = FC_ATTR_DASHMATCH;
            else if (c == '^')
                op = FC_ATTR_PREFIX;
            else if (c == '$')
                op = FC_ATTR_SUFFIX;
            else
                op = FC_ATTR_SUBSTRING;
            p->pos += 2u;
        } else {
            return 0;
        }
        p->skip_ws();
        if (p->pos >= p->len)
            return 0;
        if (p->s[p->pos] == '"' || p->s[p->pos] == '\'') {
            int quote = (int)(unsigned char)p->s[p->pos];
            uint32_t q = p->pos + 1u;
            uint32_t start = q;
            while (q < p->len && (int)(unsigned char)p->s[q] != quote) {
                if (p->s[q] == '\\' && q + 1u < p->len)
                    q += 2u;
                else
                    q++;
            }
            if (q >= p->len)
                return 0;
            vlen = p->decode_name( start, q, value, (uint32_t)sizeof(value), 0);
            p->pos = q + 1u;
        } else {
            vlen = p->read_ident( value, (uint32_t)sizeof(value), 0);
            if (vlen == 0u)
                return 0;
        }
        p->skip_ws();
        if (p->pos < p->len &&
            (p->s[p->pos] == 'i' || p->s[p->pos] == 'I' || p->s[p->pos] == 's' ||
             p->s[p->pos] == 'S')) {
            int flag = (int)(unsigned char)p->s[p->pos];
            if (p->pos + 1u >= p->len || p->s[p->pos + 1u] == ']' ||
                sel_is_ws((int)(unsigned char)p->s[p->pos + 1u])) {
                if (flag == 'i' || flag == 'I')
                    op |= FC_ATTR_CI_FLAG;
                p->pos++;
                p->skip_ws();
            }
        }
        if (p->pos >= p->len || p->s[p->pos] != ']')
            return 0;
    }
    p->pos++;
    simple_clear(out);
    out->kind = FC_SIMPLE_ATTR;
    off = fc_css_text_store(&p->sheet->text, name, nlen);
    if (off == FC_NONE_ID)
        return 0;
    out->name_off = off;
    out->name_len = nlen;
    out->op = op;
    if (op != FC_ATTR_PRESENT) {
        off = fc_css_text_store(&p->sheet->text, value, vlen);
        if (off == FC_NONE_ID)
            return 0;
        out->value_off = off;
        out->value_len = vlen;
    }
    *spec = spec_add(*spec, spec_make(0u, 1u, 0u));
    return 1;
}

static int sp_parse_compound(SelParse *p, sel_part_tmp *part, fc_specificity *spec) {
    part->simples.n = 0u;
    while (p->pos < p->len) {
        int c = (int)(unsigned char)p->s[p->pos];
        fc_sel_simple simple;
        char name[128];
        uint32_t nlen;
        uint32_t off;
        if (part->simples.n >= SEL_MAX_SIMPLES) {
            p->err = 1;
            return 0;
        }
        if (c == '*') {
            p->pos++;
            simple_clear(&simple);
            simple.kind = FC_SIMPLE_UNIVERSAL;
            part->simples.v[part->simples.n++] = simple;
            continue;
        }
        if (c == '#') {
            p->pos++;
            nlen = p->read_ident( name, (uint32_t)sizeof(name), 0);
            if (nlen == 0u)
                return 0;
            simple_clear(&simple);
            simple.kind = FC_SIMPLE_ID;
            off = fc_css_text_store(&p->sheet->text, name, nlen);
            if (off == FC_NONE_ID)
                return 0;
            simple.name_off = off;
            simple.name_len = nlen;
            part->simples.v[part->simples.n++] = simple;
            *spec = spec_add(*spec, spec_make(1u, 0u, 0u));
            continue;
        }
        if (c == '.') {
            p->pos++;
            nlen = p->read_ident( name, (uint32_t)sizeof(name), 0);
            if (nlen == 0u)
                return 0;
            simple_clear(&simple);
            simple.kind = FC_SIMPLE_CLASS;
            off = fc_css_text_store(&p->sheet->text, name, nlen);
            if (off == FC_NONE_ID)
                return 0;
            simple.name_off = off;
            simple.name_len = nlen;
            part->simples.v[part->simples.n++] = simple;
            *spec = spec_add(*spec, spec_make(0u, 1u, 0u));
            continue;
        }
        if (c == '[') {
            if (!sp_parse_attr(p, &simple, spec))
                return 0;
            part->simples.v[part->simples.n++] = simple;
            continue;
        }
        if (c == ':') {
            if (!sp_parse_pseudo(p, &simple, spec))
                return 0;
            part->simples.v[part->simples.n++] = simple;
            continue;
        }
        if (sel_starts_ident(p->s, p->len, p->pos)) {
            nlen = p->read_ident( name, (uint32_t)sizeof(name), 1);
            if (nlen == 0u)
                return 0;
            simple_clear(&simple);
            simple.kind = FC_SIMPLE_TAG;
            off = fc_css_text_store(&p->sheet->text, name, nlen);
            if (off == FC_NONE_ID)
                return 0;
            simple.name_off = off;
            simple.name_len = nlen;
            part->simples.v[part->simples.n++] = simple;
            *spec = spec_add(*spec, spec_make(0u, 0u, 1u));
            continue;
        }
        break;
    }
    if (part->simples.n == 0u)
        return 0;
    return 1;
}

static int sp_store_part(fc_stylesheet *sheet, sel_part_tmp *part, fc_sel_part *out) {
    FCArena *fc_ref_0 = &sheet->selectors;
    uint32_t bytes = part->simples.n * (uint32_t)sizeof(fc_sel_simple);
    uint32_t off = fc_ref_0->alloc( bytes);
    fc_sel_simple *dst;
    if (off == FC_NONE_ID)
        return 0;
    dst = (fc_sel_simple *)fc_ref_0->ptr( off);
    if (dst == (fc_sel_simple *)0)
        return 0;
    memcpy(dst, part->simples.v, bytes);
    out->simple_off = off;
    out->simple_count = part->simples.n;
    out->combinator = part->combinator;
    return 1;
}

/* Parse one complex selector into `out` (values in arena). */
static int sp_parse_complex(SelParse *p, int relative, fc_sel *out) {
    FCArena *fc_ref_0 = &p->sheet->selectors;
    sel_part_tmp parts[SEL_MAX_PARTS];
    uint32_t part_count = 0u;
    fc_specificity spec = spec_make(0u, 0u, 0u);
    fc_sel_part *stored;
    uint32_t parts_off;
    uint32_t i;
    parts[0].combinator = FC_COMB_DESCENDANT;
    if (relative) {
        p->skip_ws();
        if (p->pos < p->len) {
            int c = (int)(unsigned char)p->s[p->pos];
            if (c == '>') {
                parts[0].combinator = FC_COMB_CHILD;
                p->pos++;
                p->skip_ws();
            } else if (c == '+') {
                parts[0].combinator = FC_COMB_ADJACENT;
                p->pos++;
                p->skip_ws();
            } else if (c == '~') {
                parts[0].combinator = FC_COMB_GENERAL;
                p->pos++;
                p->skip_ws();
            }
        }
    }
    if (!sp_parse_compound(p, &parts[0], &spec))
        return 0;
    part_count = 1u;
    for (;;) {
        int had_ws = p->skip_ws();
        int c;
        uint32_t comb = FC_COMB_DESCENDANT;
        if (p->pos >= p->len)
            break;
        c = (int)(unsigned char)p->s[p->pos];
        if (c == ',' || c == ')')
            break;
        if (c == '>') {
            comb = FC_COMB_CHILD;
            p->pos++;
            p->skip_ws();
        } else if (c == '+') {
            comb = FC_COMB_ADJACENT;
            p->pos++;
            p->skip_ws();
        } else if (c == '~') {
            comb = FC_COMB_GENERAL;
            p->pos++;
            p->skip_ws();
        } else if (!had_ws) {
            return 0;
        }
        if (part_count >= SEL_MAX_PARTS) {
            p->err = 1;
            return 0;
        }
        if (!sp_parse_compound(p, &parts[part_count], &spec))
            return 0;
        parts[part_count].combinator = comb;
        part_count++;
    }
    parts_off = fc_ref_0->alloc( part_count * (uint32_t)sizeof(fc_sel_part));
    if (parts_off == FC_NONE_ID)
        return 0;
    for (i = 0u; i < part_count; i++) {
        fc_sel_part stored_part;
        if (!sp_store_part(p->sheet, &parts[i], &stored_part))
            return 0;
        stored = (fc_sel_part *)fc_ref_0->ptr( parts_off + i * (uint32_t)sizeof(fc_sel_part));
        if (stored == (fc_sel_part *)0)
            return 0;
        *stored = stored_part;
    }
    out->part_off = parts_off;
    out->part_count = part_count;
    out->spec = spec;
    return 1;
}

static int sel_parse_list_inner(SelParse *p, int relative, uint32_t *out_off,
                                uint32_t *out_count, fc_specificity *out_max) {
    FCArena *fc_ref_0 = &p->sheet->selectors;
    fc_sel items[SEL_MAX_LIST];
    uint32_t count = 0u;
    fc_specificity max_spec = spec_make(0u, 0u, 0u);
    if (out_off != (uint32_t *)0)
        *out_off = FC_NONE_ID;
    if (out_count != (uint32_t *)0)
        *out_count = 0u;
    if (out_max != (fc_specificity *)0)
        *out_max = max_spec;
    for (;;) {
        fc_sel one;
        p->skip_ws();
        if (p->pos >= p->len)
            break;
        if ((int)(unsigned char)p->s[p->pos] == ',') {
            p->err = 1;
            return 0;
        }
        if (count >= SEL_MAX_LIST) {
            p->err = 1;
            return 0;
        }
        if (!sp_parse_complex(p, relative, &one))
            return 0;
        items[count] = one;
        if (spec_cmp(one.spec, max_spec) > 0)
            max_spec = one.spec;
        count++;
        p->skip_ws();
        if (p->pos < p->len && (int)(unsigned char)p->s[p->pos] == ',') {
            p->pos++;
            continue;
        }
        break;
    }
    if (count == 0u)
        return 0;
    {
        uint32_t off = fc_ref_0->alloc( count * (uint32_t)sizeof(fc_sel));
        fc_sel *dst;
        if (off == FC_NONE_ID)
            return 0;
        dst = (fc_sel *)fc_ref_0->ptr( off);
        if (dst == (fc_sel *)0)
            return 0;
        memcpy(dst, items, count * (uint32_t)sizeof(fc_sel));
        if (out_off != (uint32_t *)0)
            *out_off = off;
        if (out_count != (uint32_t *)0)
            *out_count = count;
        if (out_max != (fc_specificity *)0)
            *out_max = max_spec;
    }
    return 1;
}

int fc_css_compile_selector_list(fc_stylesheet *sheet, const char *text, uint32_t len,
                                 uint32_t *out_off, uint32_t *out_count, int relative) {
    SelParse p;
    fc_specificity max_spec = spec_make(0u, 0u, 0u);
    int ok;
    if (out_off != (uint32_t *)0)
        *out_off = FC_NONE_ID;
    if (out_count != (uint32_t *)0)
        *out_count = 0u;
    if (sheet == (fc_stylesheet *)0 || text == (const char *)0)
        return -1;
    p.sheet = sheet;
    p.s = text;
    p.len = len;
    p.pos = 0u;
    p.depth = 0;
    p.err = 0;
    ok = sel_parse_list_inner(&p, relative, out_off, out_count, &max_spec);
    p.skip_ws();
    if (!ok || p.err || p.pos < p.len) {
        if (out_off != (uint32_t *)0)
            *out_off = FC_NONE_ID;
        if (out_count != (uint32_t *)0)
            *out_count = 0u;
        return -1;
    }
    return 0;
}

int fc_css_compile_selector(fc_stylesheet *sheet, const char *selector_text,
                            uint32_t *out_off, uint32_t *out_count) {
    uint32_t len;
    if (selector_text == (const char *)0)
        return -1;
    len = (uint32_t)strlen(selector_text);
    return fc_css_compile_selector_list(sheet, selector_text, len, out_off, out_count, 0);
}

/* ------------------------------------------------------------------ */
/* DOM access helpers                                                 */
/* ------------------------------------------------------------------ */

static const fc_node *dom_node(const fc_document *doc, fc_node_id id) {
    if (doc == (const fc_document *)0 || id == FC_NONE_ID)
        return (const fc_node *)0;
    return fc_dom_node(doc, id);
}

static int dom_is_element(const fc_document *doc, fc_node_id id) {
    const fc_node *n = dom_node(doc, id);
    if (n == (const fc_node *)0)
        return 0;
    return n->kind == FC_NODE_ELEMENT;
}

static fc_node_id dom_parent(const fc_document *doc, fc_node_id id) {
    const fc_node *n = dom_node(doc, id);
    if (n == (const fc_node *)0)
        return FC_NONE_ID;
    return n->parent;
}

static fc_node_id dom_prev_elem(const fc_document *doc, fc_node_id id) {
    const fc_node *n = dom_node(doc, id);
    fc_node_id s;
    if (n == (const fc_node *)0)
        return FC_NONE_ID;
    s = n->prev_sibling;
    while (s != FC_NONE_ID) {
        const fc_node *sn = dom_node(doc, s);
        if (sn == (const fc_node *)0)
            return FC_NONE_ID;
        if (sn->kind == FC_NODE_ELEMENT)
            return s;
        s = sn->prev_sibling;
    }
    return FC_NONE_ID;
}

static fc_node_id dom_next_elem(const fc_document *doc, fc_node_id id) {
    const fc_node *n = dom_node(doc, id);
    fc_node_id s;
    if (n == (const fc_node *)0)
        return FC_NONE_ID;
    s = n->next_sibling;
    while (s != FC_NONE_ID) {
        const fc_node *sn = dom_node(doc, s);
        if (sn == (const fc_node *)0)
            return FC_NONE_ID;
        if (sn->kind == FC_NODE_ELEMENT)
            return s;
        s = sn->next_sibling;
    }
    return FC_NONE_ID;
}

static fc_node_id dom_first_elem_child(const fc_document *doc, fc_node_id id) {
    const fc_node *n = dom_node(doc, id);
    fc_node_id c;
    if (n == (const fc_node *)0)
        return FC_NONE_ID;
    c = n->first_child;
    while (c != FC_NONE_ID) {
        const fc_node *cn = dom_node(doc, c);
        if (cn == (const fc_node *)0)
            return FC_NONE_ID;
        if (cn->kind == FC_NODE_ELEMENT)
            return c;
        c = cn->next_sibling;
    }
    return FC_NONE_ID;
}

static int dom_tag_is(const fc_document *doc, fc_node_id id, const char *name, uint32_t nlen) {
    const char *tag = fc_dom_tag(doc, id);
    if (tag == (const char *)0)
        return 0;
    return fc_css_ieq_n(tag, name, nlen) && tag[nlen] == '\0';
}

static int dom_attr_find(const fc_document *doc, fc_node_id id, const char *name, uint32_t nlen,
                         uint32_t *out_off, uint32_t *out_len) {
    FCArena *fc_ref_0 = &doc->attrs;
    FCIntern *fc_ref_1 = doc->intern;
    const fc_node *n = dom_node(doc, id);
    uint32_t i;
    if (n == (const fc_node *)0 || doc->intern == (FCIntern *)0)
        return 0;
    for (i = 0u; i < n->attr_count; i++) {
        const fc_attr *a = (const fc_attr *)fc_ref_0->ptr( n->attrs_off + i * (uint32_t)sizeof(fc_attr));
        const char *an;
        uint32_t alen;
        if (a == (const fc_attr *)0)
            continue;
        an = fc_ref_1->str( a->name_id);
        alen = fc_ref_1->length_of( a->name_id);
        if (alen == nlen && fc_css_ieq_n(an, name, nlen)) {
            *out_off = a->value_off;
            *out_len = a->value_len;
            return 1;
        }
    }
    return 0;
}

static const char *dom_attr_value(const fc_document *doc, fc_node_id id, const char *name,
                                  uint32_t *out_len) {
    FCArena *fc_ref_0 = &doc->text;
    uint32_t off = 0u;
    uint32_t len = 0u;
    const char *v;
    if (!dom_attr_find(doc, id, name, (uint32_t)strlen(name), &off, &len)) {
        *out_len = 0u;
        return "";
    }
    if (len == 0u) {
        *out_len = 0u;
        return "";
    }
    v = (const char *)fc_ref_0->ptr( off);
    if (v == (const char *)0) {
        *out_len = 0u;
        return "";
    }
    *out_len = len;
    return v;
}

static int mem_contains(const char *hay, uint32_t hlen, const char *needle, uint32_t nlen) {
    uint32_t i;
    if (nlen == 0u)
        return 1;
    if (nlen > hlen)
        return 0;
    for (i = 0u; i + nlen <= hlen; i++) {
        if (memcmp(hay + i, needle, nlen) == 0)
            return 1;
    }
    return 0;
}

static const char *sheet_text(const fc_stylesheet *sheet, uint32_t off, uint32_t len) {
    FCArena *fc_ref_0 = &sheet->text;
    const char *p;
    if (len == 0u)
        return "";
    p = (const char *)fc_ref_0->ptr( off);
    return p == (const char *)0 ? "" : p;
}

/* ------------------------------------------------------------------ */
/* compound matching                                                  */
/* ------------------------------------------------------------------ */

static int sel_match_complex(const fc_stylesheet *sheet, const fc_sel *sel,
                             const fc_document *doc, fc_node_id node);
static int sel_match_parts(const fc_stylesheet *sheet, const fc_sel_part *parts, uint32_t idx,
                           const fc_document *doc, fc_node_id node);

static int sel_attr_matches(const fc_stylesheet *sheet, const fc_sel_simple *sp,
                            const fc_document *doc, fc_node_id node) {
    FCArena *fc_ref_0 = &doc->text;
    uint32_t voff = 0u;
    uint32_t vlen = 0u;
    const char *name = sheet_text(sheet, sp->name_off, sp->name_len);
    const char *want = sheet_text(sheet, sp->value_off, sp->value_len);
    const char *av;
    uint32_t op = sp->op & 0xFFu;
    int ci = (sp->op & FC_ATTR_CI_FLAG) != 0u;
    int eq;
    if (!dom_attr_find(doc, node, name, sp->name_len, &voff, &vlen))
        return 0;
    if (op == FC_ATTR_PRESENT)
        return 1;
    if (g_fc_css_falco_compat)
        return 1;
    av = (vlen > 0u) ? (const char *)fc_ref_0->ptr( voff) : "";
    if (av == (const char *)0)
        av = "";
    if (op == FC_ATTR_EQUALS) {
        if (vlen != sp->value_len)
            return 0;
        eq = ci ? fc_css_ieq_n(av, want, vlen) : (memcmp(av, want, vlen) == 0);
        return eq;
    }
    if (op == FC_ATTR_INCLUDES) {
        uint32_t i = 0u;
        if (sp->value_len == 0u)
            return 0;
        while (i < vlen) {
            uint32_t start;
            while (i < vlen && sel_is_ws((int)(unsigned char)av[i]))
                i++;
            start = i;
            while (i < vlen && !sel_is_ws((int)(unsigned char)av[i]))
                i++;
            if (i > start && i - start == sp->value_len &&
                (ci ? fc_css_ieq_n(av + start, want, sp->value_len)
                    : memcmp(av + start, want, sp->value_len) == 0))
                return 1;
        }
        return 0;
    }
    if (op == FC_ATTR_DASHMATCH) {
        if (vlen == sp->value_len &&
            (ci ? fc_css_ieq_n(av, want, vlen) : memcmp(av, want, vlen) == 0))
            return 1;
        if (vlen > sp->value_len && av[sp->value_len] == '-' &&
            (ci ? fc_css_ieq_n(av, want, sp->value_len)
                : memcmp(av, want, sp->value_len) == 0))
            return 1;
        return 0;
    }
    if (op == FC_ATTR_PREFIX) {
        if (sp->value_len == 0u || vlen < sp->value_len)
            return 0;
        return ci ? fc_css_ieq_n(av, want, sp->value_len)
                  : memcmp(av, want, sp->value_len) == 0;
    }
    if (op == FC_ATTR_SUFFIX) {
        if (sp->value_len == 0u || vlen < sp->value_len)
            return 0;
        av += vlen - sp->value_len;
        return ci ? fc_css_ieq_n(av, want, sp->value_len)
                  : memcmp(av, want, sp->value_len) == 0;
    }
    if (op == FC_ATTR_SUBSTRING) {
        uint32_t i;
        if (sp->value_len == 0u)
            return 0;
        if (!ci)
            return mem_contains(av, vlen, want, sp->value_len);
        for (i = 0u; i + sp->value_len <= vlen; i++) {
            if (fc_css_ieq_n(av + i, want, sp->value_len))
                return 1;
        }
        return 0;
    }
    return 0;
}

static int sel_class_matches(const fc_document *doc, fc_node_id node, const char *name,
                             uint32_t nlen) {
    uint32_t vlen = 0u;
    const char *v = dom_attr_value(doc, node, "class", &vlen);
    uint32_t i = 0u;
    while (i < vlen) {
        uint32_t start;
        while (i < vlen && sel_is_ws((int)(unsigned char)v[i]))
            i++;
        start = i;
        while (i < vlen && !sel_is_ws((int)(unsigned char)v[i]))
            i++;
        if (i - start == nlen && nlen > 0u && memcmp(v + start, name, nlen) == 0)
            return 1;
    }
    return 0;
}

static int sel_id_matches(const fc_document *doc, fc_node_id node, const char *name,
                          uint32_t nlen) {
    uint32_t vlen = 0u;
    const char *v = dom_attr_value(doc, node, "id", &vlen);
    return vlen == nlen && vlen > 0u && memcmp(v, name, nlen) == 0;
}

static int sel_nth_formula(int32_t a, int32_t b, int32_t pos) {
    int32_t diff;
    if (pos < 1)
        return 0;
    if (a == 0)
        return pos == b;
    diff = pos - b;
    if (a > 0)
        return diff >= 0 && (diff % a) == 0;
    return diff <= 0 && (diff % a) == 0;
}

static int sel_match_nth(const fc_stylesheet *sheet, const fc_sel_simple *sp,
                         const fc_document *doc, fc_node_id node) {
    FCArena *fc_ref_0 = &sheet->selectors;
    fc_node_id parent = dom_parent(doc, node);
    int of_type;
    int from_end;
    uint32_t id = sp->op;
    int32_t pos = 0;
    int32_t total = 0;
    int found = 0;
    fc_node_id child;
    const char *tag;
    const fc_sel *of_list = (const fc_sel *)0;
    uint32_t of_count = 0u;
    if (parent == FC_NONE_ID)
        return 0;
    of_type = (id == FC_PSEUDO_NTH_OF_TYPE || id == FC_PSEUDO_NTH_LAST_OF_TYPE);
    from_end = (id == FC_PSEUDO_NTH_LAST_CHILD || id == FC_PSEUDO_NTH_LAST_OF_TYPE);
    if (sp->nth_of_count > 0u) {
        of_list = (const fc_sel *)fc_ref_0->ptr( sp->nth_of_off);
        of_count = sp->nth_of_count;
        if (of_list == (const fc_sel *)0) {
            of_count = 0u;
        } else {
            uint32_t j;
            int self_match = 0;
            for (j = 0u; j < of_count; j++) {
                if (sel_match_complex(sheet, &of_list[j], doc, node)) {
                    self_match = 1;
                    break;
                }
            }
            if (!self_match)
                return 0;
        }
    }
    tag = of_type ? fc_dom_tag(doc, node) : (const char *)0;
    child = dom_first_elem_child(doc, parent);
    while (child != FC_NONE_ID) {
        int include = 1;
        if (of_type) {
            const char *ctag = fc_dom_tag(doc, child);
            if (tag == (const char *)0 || ctag == (const char *)0 ||
                !fc_css_ieq(tag, ctag))
                include = 0;
        }
        if (include && of_count > 0u && of_list != (const fc_sel *)0) {
            uint32_t j;
            int m = 0;
            for (j = 0u; j < of_count; j++) {
                if (sel_match_complex(sheet, &of_list[j], doc, child)) {
                    m = 1;
                    break;
                }
            }
            if (!m)
                include = 0;
        }
        if (include) {
            total++;
            if (child == node) {
                pos = total;
                found = 1;
            }
        }
        child = dom_next_elem(doc, child);
    }
    if (!found)
        return 0;
    if (from_end)
        pos = total - pos + 1;
    return sel_nth_formula(sp->nth_a, sp->nth_b, pos);
}

static int sel_is_first_of_type(const fc_document *doc, fc_node_id node) {
    const char *tag = fc_dom_tag(doc, node);
    fc_node_id s = dom_prev_elem(doc, node);
    if (tag == (const char *)0)
        return 0;
    while (s != FC_NONE_ID) {
        const char *stag = fc_dom_tag(doc, s);
        if (stag != (const char *)0 && fc_css_ieq(tag, stag))
            return 0;
        s = dom_prev_elem(doc, s);
    }
    return 1;
}

static int sel_is_last_of_type(const fc_document *doc, fc_node_id node) {
    const char *tag = fc_dom_tag(doc, node);
    fc_node_id s = dom_next_elem(doc, node);
    if (tag == (const char *)0)
        return 0;
    while (s != FC_NONE_ID) {
        const char *stag = fc_dom_tag(doc, s);
        if (stag != (const char *)0 && fc_css_ieq(tag, stag))
            return 0;
        s = dom_next_elem(doc, s);
    }
    return 1;
}

static int sel_is_empty(const fc_document *doc, fc_node_id node) {
    const fc_node *n = dom_node(doc, node);
    fc_node_id child;
    if (n == (const fc_node *)0)
        return 0;
    child = n->first_child;
    while (child != FC_NONE_ID) {
        const fc_node *cn = dom_node(doc, child);
        if (cn == (const fc_node *)0)
            break;
        if (cn->kind == FC_NODE_ELEMENT)
            return 0;
        if (cn->kind == FC_NODE_TEXT && cn->text_len > 0u)
            return 0;
        child = cn->next_sibling;
    }
    return 1;
}

static int sel_is_descendant(const fc_document *doc, fc_node_id node, fc_node_id ancestor) {
    fc_node_id p = dom_parent(doc, node);
    while (p != FC_NONE_ID) {
        if (p == ancestor)
            return 1;
        p = dom_parent(doc, p);
    }
    return 0;
}

static int sel_is_following_sibling(const fc_document *doc, fc_node_id node, fc_node_id anchor) {
    fc_node_id p = dom_prev_elem(doc, node);
    while (p != FC_NONE_ID) {
        if (p == anchor)
            return 1;
        p = dom_prev_elem(doc, p);
    }
    return 0;
}

/* Anchored matching used by :has(). `lead` is the relative selector's leading
 * combinator. */
static int sel_match_parts_anchored(const fc_stylesheet *sheet, const fc_sel_part *parts,
                                    uint32_t idx, const fc_document *doc, fc_node_id node,
                                    fc_node_id anchor, uint32_t lead);

static int sel_compound_match(const fc_stylesheet *sheet, const fc_sel_part *part,
                              const fc_document *doc, fc_node_id node);

static int sel_match_parts_anchored(const fc_stylesheet *sheet, const fc_sel_part *parts,
                                    uint32_t idx, const fc_document *doc, fc_node_id node,
                                    fc_node_id anchor, uint32_t lead) {
    if (!sel_compound_match(sheet, &parts[idx], doc, node))
        return 0;
    if (idx == 0u) {
        if (lead == FC_COMB_CHILD)
            return dom_parent(doc, node) == anchor && dom_is_element(doc, anchor);
        if (lead == FC_COMB_ADJACENT)
            return dom_prev_elem(doc, node) == anchor;
        if (lead == FC_COMB_GENERAL)
            return sel_is_following_sibling(doc, node, anchor);
        return sel_is_descendant(doc, node, anchor);
    }
    {
        uint32_t comb = parts[idx].combinator;
        if (comb == FC_COMB_CHILD) {
            fc_node_id p = dom_parent(doc, node);
            if (p == FC_NONE_ID || !dom_is_element(doc, p))
                return 0;
            return sel_match_parts_anchored(sheet, parts, idx - 1u, doc, p, anchor, lead);
        }
        if (comb == FC_COMB_ADJACENT) {
            fc_node_id s = dom_prev_elem(doc, node);
            if (s == FC_NONE_ID)
                return 0;
            return sel_match_parts_anchored(sheet, parts, idx - 1u, doc, s, anchor, lead);
        }
        if (comb == FC_COMB_GENERAL) {
            fc_node_id s = dom_prev_elem(doc, node);
            while (s != FC_NONE_ID) {
                if (sel_match_parts_anchored(sheet, parts, idx - 1u, doc, s, anchor, lead))
                    return 1;
                s = dom_prev_elem(doc, s);
            }
            return 0;
        }
        {
            fc_node_id p = dom_parent(doc, node);
            while (p != FC_NONE_ID) {
                if (dom_is_element(doc, p) &&
                    sel_match_parts_anchored(sheet, parts, idx - 1u, doc, p, anchor, lead))
                    return 1;
                p = dom_parent(doc, p);
            }
            return 0;
        }
    }
}

static int sel_has_search(const fc_stylesheet *sheet, const fc_sel *rel, const fc_document *doc,
                          fc_node_id anchor, fc_node_id root) {
    FCArena *fc_ref_0 = &sheet->selectors;
    const fc_sel_part *parts = (const fc_sel_part *)fc_ref_0->ptr( rel->part_off);
    uint32_t lead;
    fc_node_id child;
    if (parts == (const fc_sel_part *)0 || rel->part_count == 0u)
        return 0;
    lead = parts[0].combinator;
    child = dom_first_elem_child(doc, root);
    while (child != FC_NONE_ID) {
        if (sel_match_parts_anchored(sheet, parts, rel->part_count - 1u, doc, child, anchor, lead))
            return 1;
        if (sel_has_search(sheet, rel, doc, anchor, child))
            return 1;
        child = dom_next_elem(doc, child);
    }
    return 0;
}

static int sel_has_match(const fc_stylesheet *sheet, const fc_sel_simple *sp,
                         const fc_document *doc, fc_node_id node) {
    FCArena *fc_ref_0 = &sheet->selectors;
    const fc_sel *list = (const fc_sel *)fc_ref_0->ptr( sp->list_off);
    uint32_t i;
    if (list == (const fc_sel *)0 || sp->list_count == 0u)
        return 0;
    for (i = 0u; i < sp->list_count; i++) {
        const fc_sel *rel = &list[i];
        const fc_sel_part *parts = (const fc_sel_part *)fc_ref_0->ptr( rel->part_off);
        uint32_t lead;
        if (parts == (const fc_sel_part *)0 || rel->part_count == 0u)
            continue;
        lead = parts[0].combinator;
        if (lead == FC_COMB_ADJACENT || lead == FC_COMB_GENERAL) {
            fc_node_id sib = dom_next_elem(doc, node);
            while (sib != FC_NONE_ID) {
                if (sel_match_parts_anchored(sheet, parts, rel->part_count - 1u, doc, sib, node, lead))
                    return 1;
                if (sel_has_search(sheet, rel, doc, node, sib))
                    return 1;
                if (lead == FC_COMB_ADJACENT)
                    break;
                sib = dom_next_elem(doc, sib);
            }
        } else {
            if (sel_has_search(sheet, rel, doc, node, node))
                return 1;
        }
    }
    return 0;
}

static int sel_list_any(const fc_stylesheet *sheet, uint32_t off, uint32_t count,
                        const fc_document *doc, fc_node_id node) {
    FCArena *fc_ref_0 = &sheet->selectors;
    const fc_sel *list = (const fc_sel *)fc_ref_0->ptr( off);
    uint32_t i;
    if (list == (const fc_sel *)0 || count == 0u)
        return 0;
    for (i = 0u; i < count; i++) {
        if (sel_match_complex(sheet, &list[i], doc, node))
            return 1;
    }
    return 0;
}

static int sel_lang_matches(const fc_document *doc, fc_node_id node, const char *want,
                            uint32_t wlen) {
    FCArena *fc_ref_0 = &doc->text;
    fc_node_id cur = node;
    while (cur != FC_NONE_ID) {
        uint32_t voff = 0u;
        uint32_t vlen = 0u;
        if (dom_attr_find(doc, cur, "lang", 4u, &voff, &vlen)) {
            const char *v = (vlen > 0u) ? (const char *)fc_ref_0->ptr( voff) : "";
            if (v == (const char *)0)
                return 0;
            if (vlen == wlen && fc_css_ieq_n(v, want, wlen))
                return 1;
            if (vlen > wlen && v[wlen] == '-' && fc_css_ieq_n(v, want, wlen))
                return 1;
            return 0;
        }
        cur = dom_parent(doc, cur);
    }
    return 0;
}

static int sel_pseudo_matches(const fc_stylesheet *sheet, const fc_sel_simple *sp,
                              const fc_document *doc, fc_node_id node) {
    uint32_t id = sp->op;
    uint32_t vlen = 0u;
    uint32_t aoff = 0u;
    switch (id) {
        case FC_PSEUDO_ROOT:
            return dom_tag_is(doc, node, "html", 4u) || node == doc->root;
        case FC_PSEUDO_SCOPE:
            return 1;
        case FC_PSEUDO_EMPTY:
            return sel_is_empty(doc, node);
        case FC_PSEUDO_FIRST_CHILD:
            if (g_fc_css_falco_compat) return 1;
            return dom_parent(doc, node) != FC_NONE_ID && dom_prev_elem(doc, node) == FC_NONE_ID;
        case FC_PSEUDO_LAST_CHILD:
            if (g_fc_css_falco_compat) return 1;
            return dom_parent(doc, node) != FC_NONE_ID && dom_next_elem(doc, node) == FC_NONE_ID;
        case FC_PSEUDO_ONLY_CHILD:
            if (g_fc_css_falco_compat) return 1;
            return dom_parent(doc, node) != FC_NONE_ID && dom_prev_elem(doc, node) == FC_NONE_ID &&
                   dom_next_elem(doc, node) == FC_NONE_ID;
        case FC_PSEUDO_FIRST_OF_TYPE:
            if (g_fc_css_falco_compat) return 1;
            return sel_is_first_of_type(doc, node);
        case FC_PSEUDO_LAST_OF_TYPE:
            if (g_fc_css_falco_compat) return 1;
            return sel_is_last_of_type(doc, node);
        case FC_PSEUDO_ONLY_OF_TYPE:
            if (g_fc_css_falco_compat) return 1;
            return sel_is_first_of_type(doc, node) && sel_is_last_of_type(doc, node);
        case FC_PSEUDO_NTH_CHILD:
        case FC_PSEUDO_NTH_LAST_CHILD:
        case FC_PSEUDO_NTH_OF_TYPE:
        case FC_PSEUDO_NTH_LAST_OF_TYPE:
            if (g_fc_css_falco_compat) return 1;
            return sel_match_nth(sheet, sp, doc, node);
        case FC_PSEUDO_IS:
        case FC_PSEUDO_WHERE:
            return sel_list_any(sheet, sp->list_off, sp->list_count, doc, node);
        case FC_PSEUDO_NOT:
            return !sel_list_any(sheet, sp->list_off, sp->list_count, doc, node);
        case FC_PSEUDO_HAS:
            return sel_has_match(sheet, sp, doc, node);
        case FC_PSEUDO_HOVER:
        case FC_PSEUDO_ACTIVE:
        case FC_PSEUDO_FOCUS:
        case FC_PSEUDO_FOCUS_VISIBLE:
        case FC_PSEUDO_FOCUS_WITHIN:
        case FC_PSEUDO_VISITED:
        case FC_PSEUDO_TARGET:
            return 0;
        case FC_PSEUDO_CHECKED:
            return dom_attr_find(doc, node, "checked", 7u, &aoff, &vlen);
        case FC_PSEUDO_DISABLED:
            return dom_attr_find(doc, node, "disabled", 8u, &aoff, &vlen);
        case FC_PSEUDO_ENABLED:
            return !dom_attr_find(doc, node, "disabled", 8u, &aoff, &vlen);
        case FC_PSEUDO_REQUIRED:
            return dom_attr_find(doc, node, "required", 8u, &aoff, &vlen);
        case FC_PSEUDO_OPTIONAL:
            return !dom_attr_find(doc, node, "required", 8u, &aoff, &vlen);
        case FC_PSEUDO_READ_ONLY:
            return dom_attr_find(doc, node, "readonly", 8u, &aoff, &vlen);
        case FC_PSEUDO_READ_WRITE:
            return !dom_attr_find(doc, node, "readonly", 8u, &aoff, &vlen);
        case FC_PSEUDO_VALID:
        case FC_PSEUDO_INVALID:
            return 1;
        case FC_PSEUDO_LANG: {
            const char *want = sheet_text(sheet, sp->value_off, sp->value_len);
            return sel_lang_matches(doc, node, want, sp->value_len);
        }
        case FC_PSEUDO_DIR: {
            const char *want = sheet_text(sheet, sp->value_off, sp->value_len);
            uint32_t dlen = 0u;
            const char *d = dom_attr_value(doc, node, "dir", &dlen);
            if (dlen == 0u)
                return sp->value_len == 3u && fc_css_ieq_n(want, "ltr", 3u);
            return dlen == sp->value_len && fc_css_ieq_n(d, want, dlen);
        }
        case FC_PSEUDO_LINK:
        case FC_PSEUDO_ANY_LINK: {
            const char *tag = fc_dom_tag(doc, node);
            if (tag == (const char *)0)
                return 0;
            if (!(fc_css_ieq(tag, "a") || fc_css_ieq(tag, "area")))
                return 0;
            return dom_attr_find(doc, node, "href", 4u, &aoff, &vlen);
        }
        case FC_PSEUDO_PLACEHOLDER_SHOWN:
            return 0;
        case FC_PSEUDO_DEFINED:
            return 1;
        default:
            return 0;
    }
}

static int sel_simple_matches(const fc_stylesheet *sheet, const fc_sel_simple *sp,
                              const fc_document *doc, fc_node_id node) {
    switch (sp->kind) {
        case FC_SIMPLE_UNIVERSAL:
            return 1;
        case FC_SIMPLE_TAG: {
            const char *name = sheet_text(sheet, sp->name_off, sp->name_len);
            return dom_tag_is(doc, node, name, sp->name_len);
        }
        case FC_SIMPLE_CLASS: {
            const char *name = sheet_text(sheet, sp->name_off, sp->name_len);
            return sel_class_matches(doc, node, name, sp->name_len);
        }
        case FC_SIMPLE_ID: {
            const char *name = sheet_text(sheet, sp->name_off, sp->name_len);
            return sel_id_matches(doc, node, name, sp->name_len);
        }
        case FC_SIMPLE_ATTR:
            return sel_attr_matches(sheet, sp, doc, node);
        case FC_SIMPLE_PSEUDO:
            return sel_pseudo_matches(sheet, sp, doc, node);
        case FC_SIMPLE_PSEUDO_ELEMENT:
            return 0;
        default:
            return 0;
    }
}

static int sel_compound_match(const fc_stylesheet *sheet, const fc_sel_part *part,
                              const fc_document *doc, fc_node_id node) {
    FCArena *fc_ref_0 = &sheet->selectors;
    const fc_sel_simple *simples;
    uint32_t i;
    if (!dom_is_element(doc, node))
        return 0;
    simples = (const fc_sel_simple *)fc_ref_0->ptr( part->simple_off);
    if (simples == (const fc_sel_simple *)0)
        return 0;
    for (i = 0u; i < part->simple_count; i++) {
        if (!sel_simple_matches(sheet, &simples[i], doc, node))
            return 0;
    }
    return 1;
}

static int sel_match_parts(const fc_stylesheet *sheet, const fc_sel_part *parts, uint32_t idx,
                           const fc_document *doc, fc_node_id node) {
    uint32_t comb;
    if (!sel_compound_match(sheet, &parts[idx], doc, node))
        return 0;
    if (idx == 0u)
        return 1;
    comb = parts[idx].combinator;
    if (comb == FC_COMB_CHILD) {
        fc_node_id p = dom_parent(doc, node);
        if (p == FC_NONE_ID || !dom_is_element(doc, p))
            return 0;
        return sel_match_parts(sheet, parts, idx - 1u, doc, p);
    }
    if (comb == FC_COMB_ADJACENT) {
        fc_node_id s = dom_prev_elem(doc, node);
        if (s == FC_NONE_ID)
            return 0;
        return sel_match_parts(sheet, parts, idx - 1u, doc, s);
    }
    if (comb == FC_COMB_GENERAL) {
        fc_node_id s = dom_prev_elem(doc, node);
        while (s != FC_NONE_ID) {
            if (sel_match_parts(sheet, parts, idx - 1u, doc, s))
                return 1;
            s = dom_prev_elem(doc, s);
        }
        return 0;
    }
    {
        fc_node_id p = dom_parent(doc, node);
        while (p != FC_NONE_ID) {
            if (dom_is_element(doc, p) && sel_match_parts(sheet, parts, idx - 1u, doc, p))
                return 1;
            p = dom_parent(doc, p);
        }
    }
    return 0;
}

static int sel_match_complex(const fc_stylesheet *sheet, const fc_sel *sel,
                             const fc_document *doc, fc_node_id node) {
    FCArena *fc_ref_0 = &sheet->selectors;
    const fc_sel_part *parts;
    if (sel == (const fc_sel *)0 || sel->part_count == 0u)
        return 0;
    parts = (const fc_sel_part *)fc_ref_0->ptr( sel->part_off);
    if (parts == (const fc_sel_part *)0)
        return 0;
    return sel_match_parts(sheet, parts, sel->part_count - 1u, doc, node);
}

int fc_css_selector_match(const fc_stylesheet *sheet, uint32_t selector_off,
                          const fc_document *doc, fc_node_id node, fc_specificity *out_spec) {
    FCArena *fc_ref_0 = &sheet->selectors;
    const fc_sel *sel;
    if (out_spec != (fc_specificity *)0) {
        out_spec->a = 0u;
        out_spec->b = 0u;
        out_spec->c = 0u;
    }
    if (sheet == (fc_stylesheet *)0 || doc == (const fc_document *)0)
        return 0;
    sel = (const fc_sel *)fc_ref_0->ptr( selector_off);
    if (sel == (const fc_sel *)0)
        return 0;
    if (!sel_match_complex(sheet, sel, doc, node))
        return 0;
    if (out_spec != (fc_specificity *)0)
        *out_spec = sel->spec;
    return 1;
}

int fc_css_selector_specificity(const fc_stylesheet *sheet, uint32_t selector_off,
                                fc_specificity *out_spec) {
    FCArena *fc_ref_0 = &sheet->selectors;
    const fc_sel *sel;
    if (out_spec != (fc_specificity *)0) {
        out_spec->a = 0u;
        out_spec->b = 0u;
        out_spec->c = 0u;
    }
    if (sheet == (fc_stylesheet *)0 || out_spec == (fc_specificity *)0)
        return -1;
    sel = (const fc_sel *)fc_ref_0->ptr( selector_off);
    if (sel == (const fc_sel *)0)
        return -1;
    *out_spec = sel->spec;
    return 0;
}

uint32_t fc_css_selector_stride(void) {
    return (uint32_t)sizeof(fc_sel);
}


int fc_css_selector_fast_key(const fc_stylesheet *sheet, uint32_t selector_off,
                             uint32_t *out_kind, const char **out_name, uint32_t *out_len) {
    FCArena *fc_ref_0 = &sheet->selectors;
    const fc_sel *sel;
    const fc_sel_part *parts;
    const fc_sel_part *part;
    const fc_sel_simple *simples;
    uint32_t i;
    uint32_t kind = 0u;
    uint32_t best_off = 0u;
    uint32_t best_len = 0u;
    if (out_kind != (uint32_t *)0)
        *out_kind = 0u;
    if (out_name != (const char **)0)
        *out_name = (const char *)0;
    if (out_len != (uint32_t *)0)
        *out_len = 0u;
    if (sheet == (const fc_stylesheet *)0)
        return 0;
    sel = (const fc_sel *)fc_ref_0->ptr( selector_off);
    if (sel == (const fc_sel *)0 || sel->part_count == 0u)
        return 0;
    parts = (const fc_sel_part *)fc_ref_0->ptr( sel->part_off);
    if (parts == (const fc_sel_part *)0)
        return 0;
    part = &parts[sel->part_count - 1u];
    simples = (const fc_sel_simple *)fc_ref_0->ptr( part->simple_off);
    if (simples == (const fc_sel_simple *)0)
        return 0;
    for (i = 0u; i < part->simple_count; i++) {
        const fc_sel_simple *sp = &simples[i];
        if (sp->kind == FC_SIMPLE_ID) {
            kind = 2u;
            best_off = sp->name_off;
            best_len = sp->name_len;
            break;
        }
        if (sp->kind == FC_SIMPLE_CLASS && kind != 2u) {
            if (kind == 0u || kind == 1u) {
                kind = 3u;
                best_off = sp->name_off;
                best_len = sp->name_len;
            }
        } else if (sp->kind == FC_SIMPLE_TAG && kind == 0u) {
            kind = 1u;
            best_off = sp->name_off;
            best_len = sp->name_len;
        }
    }
    if (kind == 0u)
        return 0;
    if (out_kind != (uint32_t *)0)
        *out_kind = kind;
    if (out_name != (const char **)0)
        *out_name = sheet_text(sheet, best_off, best_len);
    if (out_len != (uint32_t *)0)
        *out_len = best_len;
    return 1;
}

int fc_css_selector_match_list(const fc_stylesheet *sheet, uint32_t selector_off,
                               uint32_t selector_count, const fc_document *doc,
                               fc_node_id node, fc_specificity *out_spec) {
    uint32_t i;
    int matched = 0;
    fc_specificity best;
    best.a = 0u;
    best.b = 0u;
    best.c = 0u;
    if (sheet == (fc_stylesheet *)0 || doc == (const fc_document *)0)
        return 0;
    for (i = 0u; i < selector_count; i++) {
        fc_specificity sp;
        sp.a = 0u;
        sp.b = 0u;
        sp.c = 0u;
        if (fc_css_selector_match(sheet, selector_off + i * (uint32_t)sizeof(fc_sel), doc, node,
                                  &sp)) {
            if (!matched || spec_cmp(sp, best) > 0)
                best = sp;
            matched = 1;
        }
    }
    if (out_spec != (fc_specificity *)0)
        *out_spec = best;
    return matched;
}
