/* cb_css_media.cp — media query evaluation for the static engine.
 *
 * Supports media type lists (all/screen/print/speech), not/only prefixes,
 * and/or/not conditions, (min-/max-)width, height, device-width/height,
 * aspect-ratio, resolution/device-pixel-ratio, orientation,
 * prefers-color-scheme, prefers-reduced-motion and Level 4 range syntax
 * such as (width >= 600px) and (400px <= width < 800px).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include "cb_css_internal.hp"

void cb_css_media_env_default(CbMediaEnv *env) {
    if (!env) return;
    env->width = 1280.0f;
    env->height = 720.0f;
    env->dpr = 1.0f;
    env->dark = 0;
    env->print = 0;
    env->reduced_motion = 0;
}

typedef struct MqP {
    const char *text;
    CbCssTokVec *tv;
} MqP;

static int mq_is_ident(MqP *p, uint32_t i, const char *kw) {
    CbCssToken *t = &p->tv->items[i];
    return t->kind == CB_TOK_IDENT && cb_css__ieq(p->text + t->start, t->len, kw);
}

static int mq_is_delim(MqP *p, uint32_t i, char ch) {
    CbCssToken *t = &p->tv->items[i];
    return t->kind == CB_TOK_DELIM && t->ch == (unsigned char)ch;
}

static void mq_skip_ws(MqP *p, uint32_t *i, uint32_t end) {
    while (*i < end && p->tv->items[*i].kind == CB_TOK_WS) (*i)++;
}

static void mq_trim(MqP *p, uint32_t *a, uint32_t *b) {
    while (*a < *b && p->tv->items[*a].kind == CB_TOK_WS) (*a)++;
    while (*b > *a && p->tv->items[*b - 1].kind == CB_TOK_WS) (*b)--;
}

static uint32_t mq_find_close(MqP *p, uint32_t open, uint32_t end) {
    int depth = 0;
    uint32_t i;
    for (i = open; i < end; i++) {
        uint32_t k = p->tv->items[i].kind;
        if (k == CB_TOK_LPAREN || k == CB_TOK_FUNCTION) depth++;
        else if (k == CB_TOK_RPAREN) {
            depth--;
            if (depth == 0) return i;
        }
    }
    return end;
}

static int mq_slice_to_cstr(const char *text, uint32_t start, uint32_t end, char *buf, size_t cap,
                            size_t *out_len) {
    size_t n = 0;
    uint32_t i;
    for (i = start; i < end && n + 1 < cap; i++) buf[n++] = text[i];
    buf[n] = 0;
    if (out_len) *out_len = n;
    return (int)n;
}

static int mq_parse_length_px(const char *s, size_t len, const CbMediaEnv *env, float *out) {
    float px = 0.0f;
    float pct = 0.0f;
    float num = 0.0f;
    char buf[96];
    size_t n = len < sizeof(buf) - 1 ? len : sizeof(buf) - 1;
    if (!s) return 0;
    memcpy(buf, s, n);
    buf[n] = 0;
    if (!cb_css__parse_len(buf, n, 16.0f, 16.0f, env ? env->width : 1280.0f,
                           env ? env->height : 720.0f, &px, &pct, &num))
        return 0;
    if (pct != 0.0f) return 0;
    *out = px;
    return 1;
}

static int mq_parse_number(const char *s, size_t len, float *out) {
    size_t used = 0;
    float v = 0.0f;
    char buf[64];
    size_t n = len < sizeof(buf) - 1 ? len : sizeof(buf) - 1;
    size_t end;
    if (!s) return 0;
    memcpy(buf, s, n);
    buf[n] = 0;
    end = n;
    while (end > 0 && cb_css__is_ws((unsigned char)buf[end - 1])) end--;
    if (end == 0) return 0;
    if (!cb_css__scan_number(buf, end, &v, &used)) return 0;
    if (used != end) return 0;
    *out = v;
    return 1;
}

static int mq_parse_ratio(const char *s, size_t len, float *out) {
    char buf[64];
    size_t n = len < sizeof(buf) - 1 ? len : sizeof(buf) - 1;
    char *slash;
    float a = 0.0f;
    float b = 0.0f;
    if (!s) return 0;
    memcpy(buf, s, n);
    buf[n] = 0;
    slash = strchr(buf, '/');
    if (slash) {
        if (!mq_parse_number(buf, (size_t)(slash - buf), &a)) return 0;
        if (!mq_parse_number(slash + 1, n - (size_t)(slash - buf) - 1, &b)) return 0;
        if (b == 0.0f) return 0;
        *out = a / b;
        return 1;
    }
    if (!mq_parse_number(buf, n, &a)) return 0;
    *out = a;
    return 1;
}

static int mq_parse_resolution(const char *s, size_t len, float *out) {
    char buf[64];
    size_t n = len < sizeof(buf) - 1 ? len : sizeof(buf) - 1;
    size_t used = 0;
    float v = 0.0f;
    size_t i;
    if (!s) return 0;
    memcpy(buf, s, n);
    buf[n] = 0;
    if (!cb_css__scan_number(buf, n, &v, &used)) return 0;
    i = used;
    while (i < n && cb_css__is_ws((unsigned char)buf[i])) i++;
    if (i == n) {
        *out = v;
        return 1;
    }
    if (cb_css__ieqn(buf + i, n - i, "x", 1)) *out = v;
    else if (cb_css__ieqn(buf + i, n - i, "dppx", 4)) *out = v;
    else if (cb_css__ieqn(buf + i, n - i, "dpi", 3)) *out = v / 96.0f;
    else if (cb_css__ieqn(buf + i, n - i, "dpcm", 4)) *out = v * 2.54f / 96.0f;
    else return 0;
    return 1;
}

/* Returns 1 when the feature is known, storing its numeric value. */
static int mq_feature_value(const char *name, const CbMediaEnv *env, float *out) {
    if (strcmp(name, "width") == 0 || strcmp(name, "device-width") == 0 ||
        strcmp(name, "inline-size") == 0) {
        *out = env->width;
        return 1;
    }
    if (strcmp(name, "height") == 0 || strcmp(name, "device-height") == 0 ||
        strcmp(name, "block-size") == 0) {
        *out = env->height;
        return 1;
    }
    if (strcmp(name, "aspect-ratio") == 0 || strcmp(name, "device-aspect-ratio") == 0) {
        *out = env->height > 0.0f ? env->width / env->height : 0.0f;
        return 1;
    }
    if (strcmp(name, "resolution") == 0 || strcmp(name, "-webkit-device-pixel-ratio") == 0) {
        *out = env->dpr > 0.0f ? env->dpr : 1.0f;
        return 1;
    }
    if (strcmp(name, "color") == 0) {
        *out = 8.0f;
        return 1;
    }
    if (strcmp(name, "color-index") == 0 || strcmp(name, "monochrome") == 0 ||
        strcmp(name, "grid") == 0) {
        *out = 0.0f;
        return 1;
    }
    if (strcmp(name, "-webkit-transform-3d") == 0) {
        *out = 1.0f;
        return 1;
    }
    return 0;
}

static int mq_feature_scale(const char *name, int *scale) {
    /* 0 length, 1 ratio, 2 resolution, 3 number */
    if (strstr(name, "aspect-ratio")) {
        *scale = 1;
        return 1;
    }
    if (strcmp(name, "resolution") == 0 || strcmp(name, "-webkit-device-pixel-ratio") == 0) {
        *scale = 2;
        return 1;
    }
    if (strcmp(name, "color") == 0 || strcmp(name, "color-index") == 0 ||
        strcmp(name, "monochrome") == 0 || strcmp(name, "grid") == 0 ||
        strcmp(name, "-webkit-transform-3d") == 0) {
        *scale = 3;
        return 1;
    }
    if (strcmp(name, "width") == 0 || strcmp(name, "height") == 0 ||
        strcmp(name, "device-width") == 0 || strcmp(name, "device-height") == 0 ||
        strcmp(name, "inline-size") == 0 || strcmp(name, "block-size") == 0) {
        *scale = 0;
        return 1;
    }
    *scale = 0;
    return 0;
}

static int mq_parse_scaled(const char *s, size_t len, int scale, const CbMediaEnv *env,
                           float *out) {
    if (scale == 0) return mq_parse_length_px(s, len, env, out);
    if (scale == 1) return mq_parse_ratio(s, len, out);
    if (scale == 2) return mq_parse_resolution(s, len, out);
    return mq_parse_number(s, len, out);
}

static int mq_eval_discrete(const char *name, const char *val, size_t vlen, const CbMediaEnv *env,
                            int *known) {
    *known = 1;
    if (strcmp(name, "orientation") == 0) {
        const char *cur = env->width > env->height ? "landscape" : "portrait";
        return cb_css__ieqn(val, vlen, cur, strlen(cur));
    }
    if (strcmp(name, "prefers-color-scheme") == 0) {
        const char *cur = env->dark ? "dark" : "light";
        return cb_css__ieqn(val, vlen, cur, strlen(cur));
    }
    if (strcmp(name, "prefers-reduced-motion") == 0) {
        const char *cur = env->reduced_motion ? "reduce" : "no-preference";
        return cb_css__ieqn(val, vlen, cur, strlen(cur));
    }
    if (strcmp(name, "prefers-contrast") == 0) {
        return cb_css__ieqn(val, vlen, "no-preference", 13);
    }
    if (strcmp(name, "prefers-reduced-transparency") == 0 ||
        strcmp(name, "prefers-reduced-data") == 0) {
        return cb_css__ieqn(val, vlen, "no-preference", 13);
    }
    if (strcmp(name, "forced-colors") == 0) {
        return cb_css__ieqn(val, vlen, "none", 4);
    }
    if (strcmp(name, "inverted-colors") == 0) {
        return cb_css__ieqn(val, vlen, "none", 4);
    }
    if (strcmp(name, "prefers-bold-text") == 0) {
        return cb_css__ieqn(val, vlen, "no-preference", 13);
    }
    if (strcmp(name, "hover") == 0 || strcmp(name, "any-hover") == 0) {
        return cb_css__ieqn(val, vlen, "hover", 5);
    }
    if (strcmp(name, "pointer") == 0 || strcmp(name, "any-pointer") == 0) {
        return cb_css__ieqn(val, vlen, "fine", 4);
    }
    if (strcmp(name, "scripting") == 0) {
        return cb_css__ieqn(val, vlen, "none", 4);
    }
    if (strcmp(name, "update") == 0) {
        return cb_css__ieqn(val, vlen, env->print ? "none" : "fast", env->print ? 4 : 4);
    }
    if (strcmp(name, "display-mode") == 0) {
        return cb_css__ieqn(val, vlen, "browser", 7);
    }
    if (strcmp(name, "overflow-block") == 0) {
        return cb_css__ieqn(val, vlen, env->print ? "paged" : "scroll", env->print ? 5 : 6);
    }
    if (strcmp(name, "overflow-inline") == 0) {
        return cb_css__ieqn(val, vlen, env->print ? "none" : "scroll", env->print ? 4 : 6);
    }
    if (strcmp(name, "color-gamut") == 0 || strcmp(name, "video-color-gamut") == 0) {
        return cb_css__ieqn(val, vlen, "srgb", 4);
    }
    if (strcmp(name, "dynamic-range") == 0 || strcmp(name, "video-dynamic-range") == 0) {
        return cb_css__ieqn(val, vlen, "standard", 8);
    }
    *known = 0;
    return 0;
}

/* Evaluates the feature expression tokens [a, b) (inside the parens). */
static int mq_eval_feature(MqP *p, uint32_t a, uint32_t b, const CbMediaEnv *env) {
    uint32_t i;
    char name[64];
    char valbuf[96];
    size_t vlen = 0;
    int colon = -1;
    int op_at = -1;
    char op[3];
    int depth = 0;

    mq_trim(p, &a, &b);
    if (a >= b) return 0;
    for (i = a; i < b; i++) {
        uint32_t k = p->tv->items[i].kind;
        if (k == CB_TOK_LPAREN || k == CB_TOK_FUNCTION) depth++;
        else if (k == CB_TOK_RPAREN) {
            if (depth > 0) depth--;
        } else if (depth == 0) {
            if (k == CB_TOK_COLON && colon < 0) colon = (int)i;
            else if (k == CB_TOK_DELIM &&
                     (p->tv->items[i].ch == '<' || p->tv->items[i].ch == '>' ||
                      p->tv->items[i].ch == '=') &&
                     op_at < 0)
                op_at = (int)i;
        }
    }
    if (colon >= 0) {
        CbCssToken *nt = &p->tv->items[a];
        const char *fname;
        size_t flen;
        int known = 0;
        if (a != (uint32_t)colon - 1) {
            /* allow leading whitespace only; a single ident name */
        }
        if (nt->kind != CB_TOK_IDENT) return 0;
        fname = p->text + nt->start;
        flen = nt->len;
        if (flen >= sizeof(name)) flen = sizeof(name) - 1;
        memcpy(name, fname, flen);
        name[flen] = 0;
        {
            uint32_t va = (uint32_t)colon + 1;
            uint32_t vb = b;
            mq_trim(p, &va, &vb);
            if (va >= vb) return 0;
            /* value may be one token or a small compound (e.g. 2/1, 300px) */
            {
                uint32_t s = p->tv->items[va].start;
                uint32_t e = p->tv->items[vb - 1].start + p->tv->items[vb - 1].len;
                if (e > p->tv->items[va].start) {
                    if (e - s >= sizeof(valbuf)) e = s + (uint32_t)(sizeof(valbuf) - 1);
                    mq_slice_to_cstr(p->text, s, e, valbuf, sizeof(valbuf), &vlen);
                } else {
                    valbuf[0] = 0;
                    vlen = 0;
                }
            }
        }
        if (strncmp(name, "min-", 4) == 0 || strncmp(name, "max-", 4) == 0) {
            int is_min = name[1] == 'i';
            int scale = 0;
            float actual = 0.0f;
            float want = 0.0f;
            const char *base = name + 4;
            if (!mq_feature_value(base, env, &actual)) return 0;
            if (!mq_feature_scale(base, &scale)) return 0;
            if (!mq_parse_scaled(valbuf, vlen, scale, env, &want)) return 0;
            return is_min ? (actual >= want) : (actual <= want);
        }
        {
            float actual = 0.0f;
            if (mq_feature_value(name, env, &actual)) {
                int scale = 0;
                float want = 0.0f;
                if (!mq_feature_scale(name, &scale)) scale = 0;
                if (!mq_parse_scaled(valbuf, vlen, scale, env, &want)) return 0;
                return fabsf(actual - want) < 0.0001f;
            }
        }
        return mq_eval_discrete(name, valbuf, vlen, env, &known);
    }
    if (op_at >= 0) {
        /* Range syntax. Collect operands: (name op value), (value op name),
         * (v1 op name op v2). Operands are token groups separated by ops. */
        uint32_t group_start = a;
        uint32_t groups_s[4];
        uint32_t groups_e[4];
        int ngroups = 0;
        char ops[4][3];
        int nops = 0;
        /* second pass to collect operators and groups together */
        ngroups = 0;
        nops = 0;
        i = a;
        group_start = a;
        while (i < b) {
            CbCssToken *t = &p->tv->items[i];
            if (t->kind == CB_TOK_DELIM &&
                (t->ch == '<' || t->ch == '>' || t->ch == '=')) {
                groups_s[ngroups] = group_start;
                groups_e[ngroups] = i;
                ngroups++;
                {
                    char o[3];
                    o[0] = (char)t->ch;
                    o[1] = 0;
                    i++;
                    if (i < b && p->tv->items[i].kind == CB_TOK_DELIM && p->tv->items[i].ch == '=') {
                        if (o[0] != '=') {
                            o[1] = '=';
                            o[2] = 0;
                        }
                        i++;
                    }
                    if (nops < 4) {
                        strcpy(ops[nops], o);
                        nops++;
                    }
                }
                group_start = i;
                continue;
            }
            i++;
        }
        if (group_start < b) {
            groups_s[ngroups] = group_start;
            groups_e[ngroups] = b;
            ngroups++;
        }
        if (ngroups == 2 && nops == 1) {
            char fname[64];
            int feat_idx = -1;
            int scale = 0;
            float actual = 0.0f;
            float rhs = 0.0f;
            char lbuf[96];
            size_t llen = 0;
            uint32_t gs, ge;
            mq_trim(p, &groups_s[0], &groups_e[0]);
            mq_trim(p, &groups_s[1], &groups_e[1]);
            /* Is group 0 a feature name? */
            if (groups_e[0] - groups_s[0] == 1 && p->tv->items[groups_s[0]].kind == CB_TOK_IDENT) {
                CbCssToken *nt = &p->tv->items[groups_s[0]];
                if (nt->len < sizeof(fname)) {
                    memcpy(fname, p->text + nt->start, nt->len);
                    fname[nt->len] = 0;
                    if (mq_feature_value(fname, env, &actual)) feat_idx = 0;
                }
            }
            if (feat_idx == 0) {
                if (!mq_feature_scale(fname, &scale)) scale = 0;
                gs = groups_s[1];
                ge = groups_e[1];
                {
                    uint32_t s0 = p->tv->items[gs].start;
                    uint32_t e0 = p->tv->items[ge - 1].start + p->tv->items[ge - 1].len;
                    mq_slice_to_cstr(p->text, s0, e0, lbuf, sizeof(lbuf), &llen);
                }
                if (!mq_parse_scaled(lbuf, llen, scale, env, &rhs)) return 0;
                if (strcmp(ops[0], "<") == 0) return actual < rhs;
                if (strcmp(ops[0], "<=") == 0) return actual <= rhs;
                if (strcmp(ops[0], ">") == 0) return actual > rhs;
                if (strcmp(ops[0], ">=") == 0) return actual >= rhs;
                if (strcmp(ops[0], "=") == 0) return fabsf(actual - rhs) < 0.0001f;
                if (strcmp(ops[0], "==") == 0) return fabsf(actual - rhs) < 0.0001f;
                return 0;
            }
            /* group 1 is the feature name, group 0 is the value */
            if (groups_e[1] - groups_s[1] == 1 && p->tv->items[groups_s[1]].kind == CB_TOK_IDENT) {
                CbCssToken *nt = &p->tv->items[groups_s[1]];
                if (nt->len < sizeof(fname)) {
                    memcpy(fname, p->text + nt->start, nt->len);
                    fname[nt->len] = 0;
                    if (mq_feature_value(fname, env, &actual)) {
                        if (!mq_feature_scale(fname, &scale)) scale = 0;
                        {
                            uint32_t s0 = p->tv->items[groups_s[0]].start;
                            uint32_t e0 = p->tv->items[groups_e[0] - 1].start +
                                          p->tv->items[groups_e[0] - 1].len;
                            mq_slice_to_cstr(p->text, s0, e0, lbuf, sizeof(lbuf), &llen);
                        }
                        if (!mq_parse_scaled(lbuf, llen, scale, env, &rhs)) return 0;
                        if (strcmp(ops[0], "<") == 0) return rhs < actual;
                        if (strcmp(ops[0], "<=") == 0) return rhs <= actual;
                        if (strcmp(ops[0], ">") == 0) return rhs > actual;
                        if (strcmp(ops[0], ">=") == 0) return rhs >= actual;
                        if (strcmp(ops[0], "=") == 0) return fabsf(actual - rhs) < 0.0001f;
                    }
                }
            }
            return 0;
        }
        if (ngroups == 3 && nops == 2) {
            char fname[64];
            int scale = 0;
            float actual = 0.0f;
            float lhs = 0.0f;
            float rhs = 0.0f;
            char lbuf[96];
            char rbuf[96];
            size_t llen = 0;
            size_t rlen = 0;
            CbCssToken *nt;
            mq_trim(p, &groups_s[0], &groups_e[0]);
            mq_trim(p, &groups_s[1], &groups_e[1]);
            mq_trim(p, &groups_s[2], &groups_e[2]);
            if (groups_e[1] - groups_s[1] != 1) return 0;
            nt = &p->tv->items[groups_s[1]];
            if (nt->kind != CB_TOK_IDENT || nt->len >= sizeof(fname)) return 0;
            memcpy(fname, p->text + nt->start, nt->len);
            fname[nt->len] = 0;
            if (!mq_feature_value(fname, env, &actual)) return 0;
            if (!mq_feature_scale(fname, &scale)) scale = 0;
            {
                uint32_t s0 = p->tv->items[groups_s[0]].start;
                uint32_t e0 = p->tv->items[groups_e[0] - 1].start +
                              p->tv->items[groups_e[0] - 1].len;
                mq_slice_to_cstr(p->text, s0, e0, lbuf, sizeof(lbuf), &llen);
                s0 = p->tv->items[groups_s[2]].start;
                e0 = p->tv->items[groups_e[2] - 1].start + p->tv->items[groups_e[2] - 1].len;
                mq_slice_to_cstr(p->text, s0, e0, rbuf, sizeof(rbuf), &rlen);
            }
            if (!mq_parse_scaled(lbuf, llen, scale, env, &lhs)) return 0;
            if (!mq_parse_scaled(rbuf, rlen, scale, env, &rhs)) return 0;
            {
                int ok1 = 0, ok2 = 0;
                if (strcmp(ops[0], "<") == 0) ok1 = lhs < actual;
                else if (strcmp(ops[0], "<=") == 0) ok1 = lhs <= actual;
                else if (strcmp(ops[0], ">") == 0) ok1 = lhs > actual;
                else if (strcmp(ops[0], ">=") == 0) ok1 = lhs >= actual;
                if (strcmp(ops[1], "<") == 0) ok2 = actual < rhs;
                else if (strcmp(ops[1], "<=") == 0) ok2 = actual <= rhs;
                else if (strcmp(ops[1], ">") == 0) ok2 = actual > rhs;
                else if (strcmp(ops[1], ">=") == 0) ok2 = actual >= rhs;
                return ok1 && ok2;
            }
        }
        return 0;
    }
    /* Boolean feature: a single ident. */
    if (b - a == 1 && p->tv->items[a].kind == CB_TOK_IDENT) {
        CbCssToken *nt = &p->tv->items[a];
        float actual = 0.0f;
        if (nt->len < sizeof(name)) {
            memcpy(name, p->text + nt->start, nt->len);
            name[nt->len] = 0;
            if (mq_feature_value(name, env, &actual)) return actual != 0.0f;
            {
                int known = 0;
                return mq_eval_discrete(name, "", 0, env, &known) && known;
            }
        }
    }
    return 0;
}

static int mq_eval_cond(MqP *p, uint32_t a, uint32_t b, const CbMediaEnv *env, int depth);

static int mq_eval_atom(MqP *p, uint32_t a, uint32_t b, const CbMediaEnv *env, int depth) {
    mq_trim(p, &a, &b);
    if (a >= b || depth > 24) return 0;
    if (p->tv->items[a].kind == CB_TOK_IDENT && mq_is_ident(p, a, "not")) {
        return !mq_eval_atom(p, a + 1, b, env, depth + 1);
    }
    if (p->tv->items[a].kind == CB_TOK_LPAREN || p->tv->items[a].kind == CB_TOK_FUNCTION) {
        uint32_t close = mq_find_close(p, a, b);
        if (close == b - 1) {
            return mq_eval_cond(p, a + 1, close, env, depth + 1);
        }
        /* Parenthesized sub-expression followed by more tokens: evaluate as
         * an implicit and over the remaining tokens. */
        if (close < b) {
            return mq_eval_atom(p, a, close + 1, env, depth + 1) &&
                   mq_eval_atom(p, close + 1, b, env, depth + 1);
        }
    }
    return mq_eval_feature(p, a, b, env);
}

static int mq_eval_cond(MqP *p, uint32_t a, uint32_t b, const CbMediaEnv *env, int depth) {
    uint32_t i;
    int depth_p = 0;
    uint32_t or_at = 0;
    int found_or = 0;
    uint32_t and_first = 0;
    int found_and = 0;
    mq_trim(p, &a, &b);
    if (a >= b || depth > 24) return 0;
    for (i = a; i < b; i++) {
        uint32_t k = p->tv->items[i].kind;
        if (k == CB_TOK_LPAREN || k == CB_TOK_FUNCTION) depth_p++;
        else if (k == CB_TOK_RPAREN) {
            if (depth_p > 0) depth_p--;
        } else if (depth_p == 0 && k == CB_TOK_IDENT) {
            if (mq_is_ident(p, i, "or") && !found_or) {
                or_at = i;
                found_or = 1;
            } else if (mq_is_ident(p, i, "and") && !found_and) {
                and_first = i;
                found_and = 1;
            }
        }
    }
    if (found_or) {
        return mq_eval_cond(p, a, or_at, env, depth + 1) ||
               mq_eval_cond(p, or_at + 1, b, env, depth + 1);
    }
    if (found_and) {
        return mq_eval_atom(p, a, and_first, env, depth + 1) &&
               mq_eval_cond(p, and_first + 1, b, env, depth + 1);
    }
    return mq_eval_atom(p, a, b, env, depth);
}

static int mq_eval_query(MqP *p, uint32_t a, uint32_t b, const CbMediaEnv *env) {
    int negate = 0;
    uint32_t i;
    mq_trim(p, &a, &b);
    if (a >= b) return 0;
    if (p->tv->items[a].kind == CB_TOK_IDENT &&
        (mq_is_ident(p, a, "not") || mq_is_ident(p, a, "only"))) {
        if (mq_is_ident(p, a, "not")) negate = 1;
        a++;
        mq_skip_ws(p, &a, b);
        if (a >= b) return 0;
    }
    if (p->tv->items[a].kind == CB_TOK_IDENT) {
        CbCssToken *t = &p->tv->items[a];
        int type_ok;
        int known_type = 0;
        uint32_t after;
        if (cb_css__ieq(p->text + t->start, t->len, "all")) {
            type_ok = 1;
            known_type = 1;
        } else if (cb_css__ieq(p->text + t->start, t->len, "screen")) {
            type_ok = !env->print;
            known_type = 1;
        } else if (cb_css__ieq(p->text + t->start, t->len, "print")) {
            type_ok = env->print;
            known_type = 1;
        } else if (cb_css__ieq(p->text + t->start, t->len, "speech")) {
            type_ok = 0;
            known_type = 1;
        }
        if (!known_type) type_ok = 0;
        after = a + 1;
        mq_skip_ws(p, &after, b);
        if (after < b) {
            if (!(p->tv->items[after].kind == CB_TOK_IDENT && mq_is_ident(p, after, "and")))
                return 0;
            i = after + 1;
            {
                int rest = mq_eval_cond(p, i, b, env, 0);
                int result = type_ok && rest;
                return negate ? !result : result;
            }
        }
        return negate ? !type_ok : type_ok;
    }
    {
        int result = mq_eval_cond(p, a, b, env, 0);
        return negate ? !result : result;
    }
}

int cb_css_media_matches(const char *query, size_t len, const CbMediaEnv *env) {
    CbCssTokVec tv;
    MqP p;
    CbMediaEnv def;
    uint32_t ts = 0;
    uint32_t te;
    uint32_t seg_start;
    int depth = 0;
    uint32_t i;
    int result = 0;
    if (!query) return 1;
    if (!env) {
        cb_css_media_env_default(&def);
        env = &def;
    }
    if (len == 0) return 1;
    {
        /* Trim ASCII whitespace. */
        size_t a = 0;
        size_t b = len;
        while (a < b && cb_css__is_ws((unsigned char)query[a])) a++;
        while (b > a && cb_css__is_ws((unsigned char)query[b - 1])) b--;
        if (a >= b) return 1;
        if (cb_css__tokenize(query, len, &tv) != 0) return 0;
        p.text = query;
        p.tv = &tv;
        te = tv.count;
        while (ts < te && tv.items[ts].kind == CB_TOK_WS) ts++;
        while (te > ts && tv.items[te - 1].kind == CB_TOK_WS) te--;
        if (ts >= te) {
            cb_css__tokvec_drop(&tv);
            return 1;
        }
        seg_start = ts;
        for (i = ts; i <= te; i++) {
            int split = (i == te);
            if (!split) {
                uint32_t k = tv.items[i].kind;
                if (k == CB_TOK_LPAREN || k == CB_TOK_FUNCTION) depth++;
                else if (k == CB_TOK_RPAREN) {
                    if (depth > 0) depth--;
                } else if (k == CB_TOK_COMMA && depth == 0) {
                    split = 1;
                }
            }
            if (split) {
                if (mq_eval_query(&p, seg_start, i, env)) {
                    result = 1;
                    break;
                }
                seg_start = i + 1;
            }
        }
        cb_css__tokvec_drop(&tv);
    }
    return result;
}
