/* fc_css_media.cp — @media query evaluation (Media Queries Level 4 subset)
 * and a small @supports condition evaluator.
 *
 * Supported query syntax: comma-separated query list (OR), `not` / `only`
 * prefixes, media types `screen`/`all` (match), `print`/`speech` (no match),
 * `and`-joined conditions, and parenthesised features:
 *   width, height, min-width, max-width, min-height, max-height,
 *   orientation, aspect-ratio, min/max-aspect-ratio, resolution,
 *   prefers-color-scheme, prefers-reduced-motion, hover, pointer, color,
 *   plus range syntax `(width >= 600px)`.
 * Unknown features fail closed (do not match).
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "fc_css_internal.hp"

static int m_is_ws(int c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

static void m_trim(const char *s, uint32_t *ps, uint32_t *pe) {
    uint32_t a = *ps;
    uint32_t b = *pe;
    while (a < b && m_is_ws((int)(unsigned char)s[a]))
        a++;
    while (b > a && m_is_ws((int)(unsigned char)s[b - 1u]))
        b--;
    *ps = a;
    *pe = b;
}

static void m_lower_copy(const char *s, uint32_t len, char *out, uint32_t cap) {
    uint32_t i;
    uint32_t n = 0u;
    for (i = 0u; i < len && n + 1u < cap; i++) {
        int c = (int)(unsigned char)s[i];
        if (c >= 'A' && c <= 'Z')
            c += 32;
        ((unsigned char *)out)[n++] = (unsigned char)c;
    }
    out[n] = '\0';
}

static int m_prefix_word(const char *s, uint32_t a, uint32_t b, const char *word) {
    uint32_t wl = (uint32_t)strlen(word);
    if (b - a < wl)
        return 0;
    if (!fc_css_ieq_n(&s[a], word, wl))
        return 0;
    if (b - a == wl)
        return 1;
    return m_is_ws((int)(unsigned char)s[a + wl]);
}

static int media_length_px(const char *s, uint32_t a, uint32_t b, uint32_t vw, uint32_t vh,
                           float *out);
static int media_parse_ratio(const char *s, uint32_t a, uint32_t b, float *out);

typedef struct m_rtok {
    uint32_t a;
    uint32_t b;
    int op;
} m_rtok;

static int media_range_lex(const char *s, uint32_t a, uint32_t b, m_rtok *toks, int max) {
    int n = 0;
    uint32_t i = a;
    while (i < b && n < max) {
        int c;
        uint32_t st;
        while (i < b && m_is_ws((int)(unsigned char)s[i]))
            i++;
        if (i >= b)
            break;
        c = (int)(unsigned char)s[i];
        st = i;
        if (c == '>' || c == '<' || c == '=') {
            i++;
            if (i < b && s[i] == '=')
                i++;
            toks[n].a = st;
            toks[n].b = i;
            toks[n].op = 1;
            n++;
            continue;
        }
        while (i < b && !m_is_ws((int)(unsigned char)s[i]) && s[i] != '>' && s[i] != '<' && s[i] != '=')
            i++;
        toks[n].a = st;
        toks[n].b = i;
        toks[n].op = 0;
        n++;
    }
    return n;
}

static int media_is_feature_name(const char *s, uint32_t a, uint32_t b, uint32_t maxlen) {
    char low[32];
    if (b - a >= sizeof(low) || b <= a)
        return 0;
    (void)maxlen;
    m_lower_copy(&s[a], b - a, low, (uint32_t)sizeof(low));
    return strcmp(low, "width") == 0 || strcmp(low, "height") == 0 ||
           strcmp(low, "aspect-ratio") == 0;
}

static int media_eval_range_pair(const char *s, uint32_t f0, uint32_t f1, uint32_t opa,
                                 uint32_t opb, uint32_t v0, uint32_t v1, int invert,
                                 uint32_t vw, uint32_t vh) {
    char fname[32];
    char op[4];
    char val[80];
    float actual = 0.0f;
    float px = 0.0f;
    m_lower_copy(&s[f0], f1 - f0, fname, (uint32_t)sizeof(fname));
    m_lower_copy(&s[v0], v1 - v0, val, (uint32_t)sizeof(val));
    if (opb - opa >= sizeof(op))
        return 0;
    memcpy(op, &s[opa], opb - opa);
    op[opb - opa] = '\0';
    if (invert) {
        if (strcmp(op, ">=") == 0)
            strcpy(op, "<=");
        else if (strcmp(op, "<=") == 0)
            strcpy(op, ">=");
        else if (strcmp(op, ">") == 0)
            strcpy(op, "<");
        else if (strcmp(op, "<") == 0)
            strcpy(op, ">");
    }
    if (strcmp(fname, "width") == 0) {
        actual = (float)vw;
    } else if (strcmp(fname, "height") == 0) {
        actual = (float)vh;
    } else if (strcmp(fname, "aspect-ratio") == 0) {
        if (vh == 0u)
            return 0;
        actual = (float)vw / (float)vh;
    } else {
        return 0;
    }
    if (strcmp(fname, "aspect-ratio") == 0) {
        if (!media_parse_ratio(val, 0u, (uint32_t)strlen(val), &px))
            return 0;
    } else if (!media_length_px(val, 0u, (uint32_t)strlen(val), vw, vh, &px)) {
        return 0;
    }
    if (strcmp(op, ">=") == 0)
        return actual >= px - 0.001f;
    if (strcmp(op, "<=") == 0)
        return actual <= px + 0.001f;
    if (strcmp(op, ">") == 0)
        return actual > px;
    if (strcmp(op, "<") == 0)
        return actual < px;
    return actual > px - 0.5f && actual < px + 0.5f;
}

static int media_eval_feature(const char *s, uint32_t a, uint32_t b, uint32_t vw, uint32_t vh);
static int media_eval_condition(const char *s, uint32_t a, uint32_t b, uint32_t vw, uint32_t vh);

/* Split a condition on top-level " or " (lowest precedence), then on " and ". */
static int media_eval_condition(const char *s, uint32_t a, uint32_t b, uint32_t vw, uint32_t vh) {
    uint32_t i;
    int depth = 0;
    for (i = a; i + 4u <= b; i++) {
        int c = (int)(unsigned char)s[i];
        if (c == '(')
            depth++;
        else if (c == ')')
            depth--;
        else if (depth == 0 && (s[i] == 'o' || s[i] == 'O') && (s[i + 1u] == 'r' || s[i + 1u] == 'R') &&
                 m_is_ws((int)(unsigned char)s[i + 2u]) &&
                 (i == a || m_is_ws((int)(unsigned char)s[i - 1u]))) {
            uint32_t l0 = a, l1 = i;
            uint32_t r0 = i + 3u, r1 = b;
            m_trim(s, &l0, &l1);
            m_trim(s, &r0, &r1);
            if (media_eval_condition(s, l0, l1, vw, vh))
                return 1;
            return media_eval_condition(s, r0, r1, vw, vh);
        }
    }
    depth = 0;
    for (i = a; i + 5u <= b; i++) {
        int c = (int)(unsigned char)s[i];
        if (c == '(')
            depth++;
        else if (c == ')')
            depth--;
        else if (depth == 0 && (s[i] == 'a' || s[i] == 'A') && (s[i + 1u] == 'n' || s[i + 1u] == 'N') &&
                 (s[i + 2u] == 'd' || s[i + 2u] == 'D') &&
                 m_is_ws((int)(unsigned char)s[i + 3u]) &&
                 (i == a || m_is_ws((int)(unsigned char)s[i - 1u]))) {
            uint32_t l0 = a, l1 = i;
            uint32_t r0 = i + 4u, r1 = b;
            m_trim(s, &l0, &l1);
            m_trim(s, &r0, &r1);
            if (!media_eval_condition(s, l0, l1, vw, vh))
                return 0;
            return media_eval_condition(s, r0, r1, vw, vh);
        }
    }
    return media_eval_feature(s, a, b, vw, vh);
}

static int media_length_px(const char *s, uint32_t a, uint32_t b, uint32_t vw, uint32_t vh,
                           float *out) {
    char buf[64];
    float px = 0.0f;
    if (b - a >= sizeof(buf))
        return 0;
    memcpy(buf, &s[a], b - a);
    buf[b - a] = '\0';
    if (fc_css_parse_length(buf, 16.0f, 16.0f, (float)vw, (float)vh, &px) != 0)
        return 0;
    *out = px;
    return 1;
}

static int media_parse_ratio(const char *s, uint32_t a, uint32_t b, float *out) {
    uint32_t i;
    float num = 0.0f;
    float den = 1.0f;
    int seen = 0;
    char buf[64];
    uint32_t n = 0u;
    for (i = a; i < b && n + 1u < (uint32_t)sizeof(buf); i++) {
        if (!m_is_ws((int)(unsigned char)s[i]))
            buf[n++] = s[i];
    }
    buf[n] = '\0';
    for (i = 0u; i < n; i++) {
        if (buf[i] == '/') {
            char *e = buf;
            num = (float)strtod(buf, &e);
            den = (float)strtod(&buf[i + 1u], &e);
            seen = 1;
            break;
        }
    }
    if (!seen) {
        char *e = buf;
        num = (float)strtod(buf, &e);
        den = 1.0f;
    }
    if (den <= 0.0f)
        return 0;
    *out = num / den;
    return 1;
}

/* Evaluate `feature: value` or a range feature. */
static int media_eval_feature(const char *s_outer, uint32_t a, uint32_t b, uint32_t vw, uint32_t vh) {
    char low[160];
    char sub[192];
    const char *s;
    uint32_t i;
    int depth = 0;
    uint32_t colon = FC_NONE_ID;
    uint32_t op_pos = FC_NONE_ID;
    uint32_t op_len = 0u;
    uint32_t l0, l1, r0, r1;
    m_trim(s_outer, &a, &b);
    if (a >= b)
        return 1;
    if (b - a >= (uint32_t)sizeof(sub))
        return 0;
    for (i = 0u; i < b - a; i++)
        sub[i] = s_outer[a + i];
    sub[b - a] = '\0';
    b = b - a;
    a = 0u;
    s = sub;
    if (s[a] == '(' && s[b - 1u] == ')') {
        uint32_t na = a + 1u;
        uint32_t nb = b - 1u;
        m_trim(s, &na, &nb);
        /* nested condition if it starts with '(' or has no ':' and no range op */
        if (na < nb && s[na] == '(')
            return media_eval_condition(s, na, nb, vw, vh);
    }
    for (i = a; i < b; i++) {
        int c = (int)(unsigned char)s[i];
        if (c == '(')
            depth++;
        else if (c == ')')
            depth--;
        else if (depth == 0 && c == ':' && colon == FC_NONE_ID) {
            colon = i;
            break;
        }
    }
    if (colon != FC_NONE_ID) {
        uint32_t f0 = a, f1 = colon;
        uint32_t v0 = colon + 1u, v1 = b;
        char fname[48];
        char val[80];
        m_trim(s, &f0, &f1);
        m_trim(s, &v0, &v1);
        m_lower_copy(&s[f0], f1 - f0, fname, (uint32_t)sizeof(fname));
        m_lower_copy(&s[v0], v1 - v0, val, (uint32_t)sizeof(val));
        if (strcmp(fname, "orientation") == 0) {
            if (strcmp(val, "landscape") == 0)
                return vw > vh;
            if (strcmp(val, "portrait") == 0)
                return vw <= vh;
            return 0;
        }
        if (strcmp(fname, "aspect-ratio") == 0 || strcmp(fname, "min-aspect-ratio") == 0 ||
            strcmp(fname, "max-aspect-ratio") == 0) {
            float ratio = 0.0f;
            float actual;
            uint32_t va = v0, vb = v1;
            if (vh == 0u)
                return 0;
            actual = (float)vw / (float)vh;
            (void)va;
            (void)vb;
            if (!media_parse_ratio(val, 0u, (uint32_t)strlen(val), &ratio))
                return 0;
            if (strcmp(fname, "aspect-ratio") == 0)
                return actual > ratio - 0.001f && actual < ratio + 0.001f;
            if (strcmp(fname, "min-aspect-ratio") == 0)
                return actual >= ratio - 0.001f;
            return actual <= ratio + 0.001f;
        }
        if (strcmp(fname, "prefers-color-scheme") == 0) {
            if (strcmp(val, "light") == 0)
                return 1;
            return 0;
        }
        if (strcmp(fname, "prefers-reduced-motion") == 0) {
            if (strcmp(val, "no-preference") == 0)
                return 1;
            return 0;
        }
        if (strcmp(fname, "hover") == 0)
            return strcmp(val, "none") == 0;
        if (strcmp(fname, "pointer") == 0)
            return strcmp(val, "none") == 0;
        if (strcmp(fname, "resolution") == 0 || strcmp(fname, "min-resolution") == 0 ||
            strcmp(fname, "max-resolution") == 0) {
            char *e = val;
            double v = strtod(val, &e);
            double dppx = v;
            if (strcmp(e, "dpi") == 0)
                dppx = v / 96.0;
            else if (strcmp(e, "dpcm") == 0)
                dppx = v / 37.7952755906;
            else if (*e != '\0' && strcmp(e, "dppx") != 0 && strcmp(e, "x") != 0)
                return 0;
            if (strcmp(fname, "resolution") == 0)
                return dppx > 0.99 && dppx < 1.01;
            if (strcmp(fname, "min-resolution") == 0)
                return dppx >= 1.0 - 1e-6;
            return dppx <= 1.0 + 1e-6;
        }
        if (strcmp(fname, "color") == 0 || strcmp(fname, "min-color") == 0 ||
            strcmp(fname, "max-color") == 0) {
            int bits = atoi(val);
            if (strcmp(fname, "color") == 0)
                return bits == 8;
            if (strcmp(fname, "min-color") == 0)
                return 8 >= bits;
            return 8 <= bits;
        }
        if (strcmp(fname, "width") == 0 || strcmp(fname, "min-width") == 0 ||
            strcmp(fname, "max-width") == 0 || strcmp(fname, "device-width") == 0 ||
            strcmp(fname, "min-device-width") == 0 || strcmp(fname, "max-device-width") == 0) {
            float px = 0.0f;
            if (!media_length_px(s, v0, v1, vw, vh, &px))
                return 0;
            if (strncmp(fname, "min-", 4) == 0)
                return (float)vw >= px;
            if (strncmp(fname, "max-", 4) == 0)
                return (float)vw <= px;
            return (float)vw > px - 0.5f && (float)vw < px + 0.5f;
        }
        if (strcmp(fname, "height") == 0 || strcmp(fname, "min-height") == 0 ||
            strcmp(fname, "max-height") == 0 || strcmp(fname, "device-height") == 0 ||
            strcmp(fname, "min-device-height") == 0 || strcmp(fname, "max-device-height") == 0) {
            float px = 0.0f;
            if (!media_length_px(s, v0, v1, vw, vh, &px))
                return 0;
            if (strncmp(fname, "min-", 4) == 0)
                return (float)vh >= px;
            if (strncmp(fname, "max-", 4) == 0)
                return (float)vh <= px;
            return (float)vh > px - 0.5f && (float)vh < px + 0.5f;
        }
        return 0;
    }
    /* range syntax: (width >= 600px), (400px <= width < 800px) */
    {
        m_rtok toks[8];
        int nt = media_range_lex(s, a, b, toks, 8);
        if (nt == 3 || nt == 5) {
            int ok = 1;
            int k;
            for (k = 0; k + 2 < nt; k += 2) {
                uint32_t f0, f1, v0, v1;
                uint32_t opa, opb;
                int invert = 0;
                if (toks[k + 1].op != 1) {
                    ok = 0;
                    break;
                }
                if (media_is_feature_name(s, toks[k].a, toks[k].b, 48u)) {
                    f0 = toks[k].a; f1 = toks[k].b;
                    v0 = toks[k + 2].a; v1 = toks[k + 2].b;
                    opa = toks[k + 1].a; opb = toks[k + 1].b;
                } else if (media_is_feature_name(s, toks[k + 2].a, toks[k + 2].b, 5u)) {
                    f0 = toks[k + 2].a; f1 = toks[k + 2].b;
                    v0 = toks[k].a; v1 = toks[k].b;
                    opa = toks[k + 1].a; opb = toks[k + 1].b;
                    invert = 1;
                } else {
                    ok = 0;
                    break;
                }
                if (!media_eval_range_pair(s, f0, f1, opa, opb, v0, v1, invert, vw, vh))
                    ok = 0;
            }
            return ok;
        }
    }
    /* boolean feature: (color), (width), ... */
    m_lower_copy(&s[a], b - a, low, (uint32_t)sizeof(low));
    if (strcmp(low, "color") == 0 || strcmp(low, "width") == 0 || strcmp(low, "height") == 0 ||
        strcmp(low, "grid") == 0)
        return 1;
    if (strcmp(low, "monochrome") == 0 || strcmp(low, "hover") == 0 || strcmp(low, "pointer") == 0)
        return 0;
    return 0;
}

static int media_eval_query(const char *s, uint32_t a, uint32_t b, uint32_t vw, uint32_t vh) {
    int negate = 0;
    int result = 1;
    uint32_t i;
    m_trim(s, &a, &b);
    if (a >= b)
        return 1;
    if (m_prefix_word(s, a, b, "not")) {
        negate = 1;
        a += 3u;
        m_trim(s, &a, &b);
    } else if (m_prefix_word(s, a, b, "only")) {
        a += 4u;
        m_trim(s, &a, &b);
    }
    if (a >= b)
        return negate ? 0 : 1;
    /* split into terms by top-level " and " */
    i = a;
    {
        uint32_t term_start = a;
        int depth = 0;
        for (i = a; i <= b; i++) {
            int c = (i < b) ? (int)(unsigned char)s[i] : 0;
            int split_here = 0;
            if (i >= b) {
                split_here = 1;
            } else if (c == '(') {
                depth++;
            } else if (c == ')') {
                depth--;
            } else if (depth == 0 && (c == 'a' || c == 'A') && i + 4u <= b &&
                       (s[i + 1u] == 'n' || s[i + 1u] == 'N') &&
                       (s[i + 2u] == 'd' || s[i + 2u] == 'D') &&
                       m_is_ws((int)(unsigned char)s[i + 3u]) &&
                       (i == term_start || m_is_ws((int)(unsigned char)s[i - 1u]))) {
                split_here = 1;
            }
            if (split_here) {
                uint32_t t0 = term_start;
                uint32_t t1 = i;
                m_trim(s, &t0, &t1);
                if (t0 < t1) {
                    int term_ok;
                    if (s[t0] == '(' && s[t1 - 1u] == ')') {
                        uint32_t inner0 = t0 + 1u;
                        uint32_t inner1 = t1 - 1u;
                        term_ok = media_eval_condition(s, inner0, inner1, vw, vh);
                    } else if (m_prefix_word(s, t0, t1, "screen") || m_prefix_word(s, t0, t1, "all")) {
                        term_ok = 1;
                    } else if (m_prefix_word(s, t0, t1, "print") || m_prefix_word(s, t0, t1, "speech")) {
                        term_ok = 0;
                    } else if (m_prefix_word(s, t0, t1, "only")) {
                        uint32_t u0 = t0 + 4u, u1 = t1;
                        m_trim(s, &u0, &u1);
                        term_ok = m_prefix_word(s, u0, u1, "screen") || m_prefix_word(s, u0, u1, "all");
                    } else {
                        term_ok = 0;
                    }
                    if (!term_ok)
                        result = 0;
                }
                if (i < b && (s[i] == 'a' || s[i] == 'A'))
                    term_start = i + 4u;
                else
                    term_start = i;
            }
        }
    }
    if (negate)
        result = !result;
    return result;
}

int fc_css_media_matches(const char *prelude, uint32_t len, uint32_t vw, uint32_t vh) {
    uint32_t a;
    uint32_t i;
    int depth = 0;
    uint32_t start;
    if (prelude == (const char *)0)
        return 1;
    a = 0u;
    m_trim(prelude, &a, &len);
    if (a >= len)
        return 1;
    start = a;
    for (i = a; i <= len; i++) {
        int c = (i < len) ? (int)(unsigned char)prelude[i] : 0;
        int split_here = 0;
        if (i >= len) {
            split_here = 1;
        } else if (c == '(') {
            depth++;
        } else if (c == ')') {
            depth--;
        } else if (depth == 0 && c == ',') {
            split_here = 1;
        }
        if (split_here) {
            uint32_t q0 = start;
            uint32_t q1 = i;
            m_trim(prelude, &q0, &q1);
            if (q0 < q1) {
                if (media_eval_query(prelude, q0, q1, vw, vh))
                    return 1;
            }
            start = i + 1u;
        }
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* @supports condition                                                */
/* ------------------------------------------------------------------ */

static int supports_condition(const char *s, uint32_t a, uint32_t b);

static int supports_term(const char *s, uint32_t a, uint32_t b) {
    uint32_t i;
    m_trim(s, &a, &b);
    if (a >= b)
        return 0;
    if (m_prefix_word(s, a, b, "not")) {
        uint32_t na = a + 3u;
        uint32_t nb = b;
        m_trim(s, &na, &nb);
        return !supports_condition(s, na, nb);
    }
    if (s[a] == '(' && s[b - 1u] == ')') {
        uint32_t inner0 = a + 1u;
        uint32_t inner1 = b - 1u;
        m_trim(s, &inner0, &inner1);
        if (inner0 < inner1 && s[inner0] == '(') {
            return supports_condition(s, inner0, inner1);
        }
        if (m_prefix_word(s, inner0, inner1, "selector")) {
            /* selector() support: accept when it contains a '(' after the word */
            return 1;
        }
        for (i = inner0; i < inner1; i++) {
            if (s[i] == ':')
                return i > inner0;
        }
        /* nested conditions like (a) and (b) without outer parens */
        return supports_condition(s, inner0, inner1);
    }
    /* bare function like selector(a > b) */
    for (i = a; i < b; i++) {
        if (s[i] == '(')
            return fc_css_ieq_n(&s[a], "selector", (uint32_t)(i - a)) && (uint32_t)(i - a) == 8u;
    }
    return 0;
}

static int supports_condition(const char *s, uint32_t a, uint32_t b) {
    uint32_t i;
    int depth = 0;
    m_trim(s, &a, &b);
    if (a >= b)
        return 0;
    for (i = a; i + 4u <= b; i++) {
        int c = (int)(unsigned char)s[i];
        if (c == '(')
            depth++;
        else if (c == ')')
            depth--;
        else if (depth == 0 && (s[i] == 'o' || s[i] == 'O') && (s[i + 1u] == 'r' || s[i + 1u] == 'R') &&
                 m_is_ws((int)(unsigned char)s[i + 2u]) &&
                 (i == a || m_is_ws((int)(unsigned char)s[i - 1u]))) {
            uint32_t l0 = a, l1 = i, r0 = i + 3u, r1 = b;
            m_trim(s, &l0, &l1);
            m_trim(s, &r0, &r1);
            if (supports_condition(s, l0, l1))
                return 1;
            return supports_condition(s, r0, r1);
        }
    }
    depth = 0;
    for (i = a; i + 5u <= b; i++) {
        int c = (int)(unsigned char)s[i];
        if (c == '(')
            depth++;
        else if (c == ')')
            depth--;
        else if (depth == 0 && (s[i] == 'a' || s[i] == 'A') && (s[i + 1u] == 'n' || s[i + 1u] == 'N') &&
                 (s[i + 2u] == 'd' || s[i + 2u] == 'D') &&
                 m_is_ws((int)(unsigned char)s[i + 3u]) &&
                 (i == a || m_is_ws((int)(unsigned char)s[i - 1u]))) {
            uint32_t l0 = a, l1 = i, r0 = i + 4u, r1 = b;
            m_trim(s, &l0, &l1);
            m_trim(s, &r0, &r1);
            if (!supports_term(s, l0, l1))
                return 0;
            return supports_condition(s, r0, r1);
        }
    }
    return supports_term(s, a, b);
}

int fc_css_parse_supports(const char *prelude, uint32_t len) {
    if (prelude == (const char *)0)
        return 0;
    return supports_condition(prelude, 0u, len);
}
