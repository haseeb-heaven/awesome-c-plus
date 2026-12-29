/* fc_style_cascade.cp — rule matching, shorthand expansion and cascade sort.
 *
 * Every matched declaration is expanded into longhand candidates carrying
 * its cascade key (important, origin, specificity, source order).  Sorting
 * ascending by that key makes the last candidate for a property the winner.
 */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "fc_style_internal.hp"
#include "../css/fc_css_internal.hp"

int fc_style_cand_add(fc_style_cand_list *list, const fc_style_cand *c) {
    fc_style_cand *grown;
    uint32_t ncap;
    if (list == (fc_style_cand_list *)0 || c == (const fc_style_cand *)0)
        return -1;
    if (list->len >= list->cap) {
        ncap = list->cap == 0 ? 32u : list->cap * 2u;
        grown = (fc_style_cand *)realloc(list->items, (size_t)ncap * sizeof(fc_style_cand));
        if (grown == (fc_style_cand *)0)
            return -1;
        list->items = grown;
        list->cap = ncap;
    }
    list->items[list->len] = *c;
    list->len++;
    return 0;
}

void fc_style_cand_free(fc_style_cand_list *list) {
    if (list == (fc_style_cand_list *)0)
        return;
    if (list->items != (fc_style_cand *)0)
        free(list->items);
    list->items = (fc_style_cand *)0;
    list->len = 0;
    list->cap = 0;
}

static uint32_t fc_style_intern_norm(fc_intern *t, const char *s, uint32_t len) {
    char buf[128];
    uint32_t a = 0;
    uint32_t b = len;
    uint32_t i;
    if (s == (const char *)0 || t == (fc_intern *)0)
        return 0u;
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\n' || s[a] == '\r'))
        a++;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\n' || s[b - 1] == '\r'))
        b--;
    if (b - a >= sizeof(buf))
        b = a + sizeof(buf) - 1u;
    for (i = a; i < b; i++)
        buf[i - a] = (char)tolower((unsigned char)s[i]);
    buf[b - a] = '\0';
    return fc_intern_put(t, buf, b - a);
}

static uint32_t fc_style_intern_val(fc_intern *t, const char *s, uint32_t len) {
    uint32_t a = 0;
    uint32_t b = len;
    if (s == (const char *)0 || t == (fc_intern *)0)
        return 0u;
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\n' || s[a] == '\r'))
        a++;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\n' || s[b - 1] == '\r'))
        b--;
    return fc_intern_put(t, s + a, b - a);
}

static void fc_style_push(fc_style_cand_list *list, fc_intern *t, const fc_style_cand *tpl,
                          const char *prop, const char *val, uint32_t sub) {
    fc_style_cand c = *tpl;
    c.prop_id = fc_style_intern_norm(t, prop, (uint32_t)strlen(prop));
    c.value_id = fc_style_intern_val(t, val, (uint32_t)strlen(val));
    c.sub = sub;
    fc_style_cand_add(list, &c);
}

static void fc_style_push_n(fc_style_cand_list *list, fc_intern *t, const fc_style_cand *tpl,
                            const char *prop, const char *val, uint32_t vlen, uint32_t sub) {
    fc_style_cand c = *tpl;
    c.prop_id = fc_style_intern_norm(t, prop, (uint32_t)strlen(prop));
    c.value_id = fc_style_intern_val(t, val, vlen);
    c.sub = sub;
    fc_style_cand_add(list, &c);
}

static const char *fc_style_side_name(uint32_t side) {
    if (side == 0u)
        return "top";
    if (side == 1u)
        return "right";
    if (side == 2u)
        return "bottom";
    return "left";
}

static void fc_style_expand_edges(fc_style_cand_list *list, fc_intern *t, const fc_style_cand *tpl,
                                  const char *prefix, const fc_style_tokens *toks) {
    uint32_t idx[4];
    char prop[64];
    uint32_t side;
    uint32_t i;
    if (toks->count == 0u)
        return;
    if (toks->count == 1u) {
        idx[0] = 0u;
        idx[1] = 0u;
        idx[2] = 0u;
        idx[3] = 0u;
    } else if (toks->count == 2u) {
        idx[0] = 0u;
        idx[1] = 1u;
        idx[2] = 0u;
        idx[3] = 1u;
    } else if (toks->count == 3u) {
        idx[0] = 0u;
        idx[1] = 1u;
        idx[2] = 2u;
        idx[3] = 1u;
    } else {
        idx[0] = 0u;
        idx[1] = 1u;
        idx[2] = 2u;
        idx[3] = 3u;
    }
    for (side = 0; side < 4u; side++) {
        uint32_t ti = idx[side];
        snprintf(prop, sizeof(prop), "%s-%s", prefix, fc_style_side_name(side));
        fc_style_push_n(list, t, tpl, prop, toks->buf + toks->off[ti], toks->len[ti], side);
    }
    (void)i;
}

static int fc_style_is_color_token(const char *tok, uint32_t len) {
    char buf[128];
    fc_color c;
    if (len >= sizeof(buf))
        return 0;
    memcpy(buf, tok, len);
    buf[len] = '\0';
    if (fc_style_keyword_eq(buf, "currentcolor") || fc_style_keyword_eq(buf, "transparent"))
        return 1;
    return fc_style_color_value(buf, &c);
}

static int fc_style_is_border_style(const char *tok, uint32_t len) {
    char buf[32];
    if (len >= sizeof(buf))
        return 0;
    memcpy(buf, tok, len);
    buf[len] = '\0';
    return fc_style_keyword_eq(buf, "solid") || fc_style_keyword_eq(buf, "dashed") ||
           fc_style_keyword_eq(buf, "dotted") || fc_style_keyword_eq(buf, "double") ||
           fc_style_keyword_eq(buf, "groove") || fc_style_keyword_eq(buf, "ridge") ||
           fc_style_keyword_eq(buf, "inset") || fc_style_keyword_eq(buf, "outset") ||
           fc_style_keyword_eq(buf, "none") || fc_style_keyword_eq(buf, "hidden");
}

static int fc_style_is_border_width(const char *tok, uint32_t len) {
    char buf[64];
    float px = 0.0f;
    if (len >= sizeof(buf))
        return 0;
    memcpy(buf, tok, len);
    buf[len] = '\0';
    if (fc_style_keyword_eq(buf, "thin") || fc_style_keyword_eq(buf, "medium") ||
        fc_style_keyword_eq(buf, "thick"))
        return 1;
    return fc_style_length_px(buf, 16.0f, 16.0f, 0.0f, 0.0f, &px) == 0;
}

static void fc_style_expand_border(fc_style_cand_list *list, fc_intern *t,
                                   const fc_style_cand *tpl, const fc_style_tokens *toks,
                                   int side_only, uint32_t side) {
    char width[64];
    char style[32];
    char color[128];
    uint32_t i;
    uint32_t s0 = 0u;
    uint32_t s1 = 4u;
    snprintf(width, sizeof(width), "%s", "3px");
    snprintf(style, sizeof(style), "%s", "solid");
    snprintf(color, sizeof(color), "%s", "currentcolor");
    for (i = 0; i < toks->count; i++) {
        const char *tok = toks->buf + toks->off[i];
        uint32_t tl = toks->len[i];
        if (fc_style_is_border_width(tok, tl) && strcmp(width, "3px") == 0) {
            uint32_t n = tl < sizeof(width) - 1u ? tl : sizeof(width) - 1u;
            memcpy(width, tok, n);
            width[n] = '\0';
        } else if (fc_style_is_border_style(tok, tl)) {
            uint32_t n = tl < sizeof(style) - 1u ? tl : sizeof(style) - 1u;
            memcpy(style, tok, n);
            style[n] = '\0';
        } else if (fc_style_is_color_token(tok, tl)) {
            uint32_t n = tl < sizeof(color) - 1u ? tl : sizeof(color) - 1u;
            memcpy(color, tok, n);
            color[n] = '\0';
        }
    }
    if (side_only != 0) {
        s0 = side;
        s1 = side + 1u;
    }
    for (i = s0; i < s1 && i < 4u; i++) {
        char prop[64];
        const char *sn = fc_style_side_name(i);
        snprintf(prop, sizeof(prop), "border-%s-width", sn);
        fc_style_push(list, t, tpl, prop, width, i * 3u);
        snprintf(prop, sizeof(prop), "border-%s-style", sn);
        fc_style_push(list, t, tpl, prop, style, i * 3u + 1u);
        snprintf(prop, sizeof(prop), "border-%s-color", sn);
        fc_style_push(list, t, tpl, prop, color, i * 3u + 2u);
    }
}

static void fc_style_expand_flex(fc_style_cand_list *list, fc_intern *t,
                                 const fc_style_cand *tpl, const fc_style_tokens *toks) {
    int set_grow = 0;
    int set_shrink = 0;
    int set_basis = 0;
    uint32_t i;
    if (toks->count == 1u) {
        const char *tok = toks->buf + toks->off[0];
        uint32_t tl = toks->len[0];
        char buf[128];
        float n = 0.0f;
        if (tl < sizeof(buf)) {
            memcpy(buf, tok, tl);
            buf[tl] = '\0';
            if (fc_style_keyword_eq(buf, "auto")) {
                fc_style_push(list, t, tpl, "flex-grow", "1", 0u);
                fc_style_push(list, t, tpl, "flex-shrink", "1", 1u);
                fc_style_push(list, t, tpl, "flex-basis", "auto", 2u);
                return;
            }
            if (fc_style_keyword_eq(buf, "none")) {
                fc_style_push(list, t, tpl, "flex-grow", "0", 0u);
                fc_style_push(list, t, tpl, "flex-shrink", "0", 1u);
                fc_style_push(list, t, tpl, "flex-basis", "auto", 2u);
                return;
            }
            if (fc_style_number_value(buf, &n) == 0) {
                fc_style_push(list, t, tpl, "flex-grow", buf, 0u);
                fc_style_push(list, t, tpl, "flex-shrink", "1", 1u);
                fc_style_push(list, t, tpl, "flex-basis", "0px", 2u);
                return;
            }
            fc_style_push(list, t, tpl, "flex-grow", "1", 0u);
            fc_style_push(list, t, tpl, "flex-shrink", "1", 1u);
            fc_style_push(list, t, tpl, "flex-basis", buf, 2u);
            return;
        }
    }
    for (i = 0; i < toks->count; i++) {
        const char *tok = toks->buf + toks->off[i];
        uint32_t tl = toks->len[i];
        char buf[128];
        float n = 0.0f;
        if (tl >= sizeof(buf))
            continue;
        memcpy(buf, tok, tl);
        buf[tl] = '\0';
        if (fc_style_keyword_eq(buf, "auto") || fc_style_keyword_eq(buf, "content")) {
            fc_style_push(list, t, tpl, "flex-basis", buf, 5u);
            set_basis = 1;
        } else if (fc_style_number_value(buf, &n) == 0) {
            if (set_grow == 0) {
                fc_style_push(list, t, tpl, "flex-grow", buf, 0u);
                set_grow = 1;
            } else if (set_shrink == 0) {
                fc_style_push(list, t, tpl, "flex-shrink", buf, 1u);
                set_shrink = 1;
            }
        } else {
            fc_style_push(list, t, tpl, "flex-basis", buf, 5u);
            set_basis = 1;
        }
    }
    if (set_grow == 0)
        fc_style_push(list, t, tpl, "flex-grow", "1", 3u);
    if (set_shrink == 0)
        fc_style_push(list, t, tpl, "flex-shrink", "1", 4u);
    if (set_basis == 0)
        fc_style_push(list, t, tpl, "flex-basis", "0px", 5u);
}

static void fc_style_collect_raw(fc_style_cand_list *list, fc_intern *t,
                                 const char *prop, const char *value, uint32_t important,
                                 uint32_t origin, const fc_specificity *spec, uint32_t order,
                                 uint32_t vw, uint32_t vh) {
    char pbuf[128];
    char vbuf[FC_STYLE_TOKEN_BUF];
    uint32_t plen;
    uint32_t vlen;
    uint32_t sa = 0;
    uint32_t va = 0;
    fc_style_cand tpl;
    fc_style_tokens toks;
    fc_specificity zero = {0u, 0u, 0u};
    (void)vw;
    (void)vh;
    if (prop == (const char *)0 || value == (const char *)0)
        return;
    plen = (uint32_t)strlen(prop);
    vlen = (uint32_t)strlen(value);
    while (plen > 0 && (prop[plen - 1] == ' ' || prop[plen - 1] == '\t'))
        plen--;
    while (sa < plen && (prop[sa] == ' ' || prop[sa] == '\t'))
        sa++;
    if (plen - sa >= sizeof(pbuf))
        plen = sa + sizeof(pbuf) - 1u;
    {
        uint32_t i;
        for (i = sa; i < plen; i++)
            pbuf[i - sa] = (char)tolower((unsigned char)prop[i]);
        pbuf[plen - sa] = '\0';
    }
    while (vlen > 0 && (value[vlen - 1] == ' ' || value[vlen - 1] == '\t' ||
                        value[vlen - 1] == '\n'))
        vlen--;
    while (va < vlen && (value[va] == ' ' || value[va] == '\t' || value[va] == '\n'))
        va++;
    if (vlen - va >= sizeof(vbuf))
        vlen = va + sizeof(vbuf) - 1u;
    memcpy(vbuf, value + va, vlen - va);
    vbuf[vlen - va] = '\0';
    memset(&tpl, 0, sizeof(tpl));
    tpl.important = important != 0 ? 1u : 0u;
    tpl.origin = origin;
    if (spec != (const fc_specificity *)0) {
        tpl.spec_a = spec->a;
        tpl.spec_b = spec->b;
        tpl.spec_c = spec->c;
    } else {
        tpl.spec_a = zero.a;
        tpl.spec_b = zero.b;
        tpl.spec_c = zero.c;
    }
    tpl.order = order;
    tpl.sub = 0u;
    if (strcmp(pbuf, "margin") == 0 || strcmp(pbuf, "padding") == 0) {
        fc_style_split_tokens(vbuf, &toks);
        fc_style_expand_edges(list, t, &tpl, pbuf, &toks);
        return;
    }
    if (strcmp(pbuf, "border") == 0) {
        fc_style_split_tokens(vbuf, &toks);
        fc_style_expand_border(list, t, &tpl, &toks, 0, 0u);
        return;
    }
    if (strcmp(pbuf, "border-top") == 0 || strcmp(pbuf, "border-right") == 0 ||
        strcmp(pbuf, "border-bottom") == 0 || strcmp(pbuf, "border-left") == 0) {
        uint32_t side = 0u;
        if (strcmp(pbuf, "border-right") == 0)
            side = 1u;
        else if (strcmp(pbuf, "border-bottom") == 0)
            side = 2u;
        else if (strcmp(pbuf, "border-left") == 0)
            side = 3u;
        fc_style_split_tokens(vbuf, &toks);
        fc_style_expand_border(list, t, &tpl, &toks, 1, side);
        return;
    }
    if (strcmp(pbuf, "border-width") == 0 || strcmp(pbuf, "border-style") == 0 ||
        strcmp(pbuf, "border-color") == 0) {
        const char *suffix = strcmp(pbuf, "border-width") == 0
                                 ? "-width"
                                 : (strcmp(pbuf, "border-style") == 0 ? "-style" : "-color");
        uint32_t side;
        uint32_t idx[4];
        fc_style_split_tokens(vbuf, &toks);
        if (toks.count == 0u)
            return;
        if (toks.count == 1u) {
            idx[0] = 0u;
            idx[1] = 0u;
            idx[2] = 0u;
            idx[3] = 0u;
        } else if (toks.count == 2u) {
            idx[0] = 0u;
            idx[1] = 1u;
            idx[2] = 0u;
            idx[3] = 1u;
        } else if (toks.count == 3u) {
            idx[0] = 0u;
            idx[1] = 1u;
            idx[2] = 2u;
            idx[3] = 1u;
        } else {
            idx[0] = 0u;
            idx[1] = 1u;
            idx[2] = 2u;
            idx[3] = 3u;
        }
        for (side = 0; side < 4u; side++) {
            char propbuf[64];
            uint32_t ti = idx[side];
            snprintf(propbuf, sizeof(propbuf), "border-%s%s", fc_style_side_name(side), suffix);
            fc_style_push_n(list, t, &tpl, propbuf, toks.buf + toks.off[ti], toks.len[ti], side);
        }
        return;
    }
    if (strcmp(pbuf, "border-radius") == 0) {
        fc_style_split_tokens(vbuf, &toks);
        if (toks.count > 0u)
            fc_style_push_n(list, t, &tpl, "border-radius", toks.buf + toks.off[0], toks.len[0], 0u);
        return;
    }
    if (strcmp(pbuf, "background") == 0) {
        fc_style_push(list, t, &tpl, "background-color", "transparent", 0u);
        fc_style_push(list, t, &tpl, "background-image", "none", 1u);
        fc_style_split_tokens(vbuf, &toks);
        {
            uint32_t i;
            for (i = 0; i < toks.count; i++) {
                const char *tok = toks.buf + toks.off[i];
                uint32_t tl = toks.len[i];
                char buf[FC_STYLE_TOKEN_BUF];
                if (tl >= sizeof(buf))
                    continue;
                memcpy(buf, tok, tl);
                buf[tl] = '\0';
                if (strstr(buf, "gradient(") != (char *)0)
                    fc_style_push(list, t, &tpl, "background-image", buf, 2u + i);
                else if (strstr(buf, "url(") != (char *)0 || strstr(buf, "URL(") != (char *)0)
                    fc_style_push(list, t, &tpl, "background-image", buf, 2u + i);
                else if (fc_style_keyword_eq(buf, "none"))
                    fc_style_push(list, t, &tpl, "background-image", "none", 2u + i);
                else if (fc_style_is_color_token(tok, tl))
                    fc_style_push(list, t, &tpl, "background-color", buf, 2u + i);
            }
        }
        return;
    }
    if (strcmp(pbuf, "flex") == 0) {
        fc_style_split_tokens(vbuf, &toks);
        fc_style_expand_flex(list, t, &tpl, &toks);
        return;
    }
    if (strcmp(pbuf, "flex-flow") == 0) {
        fc_style_split_tokens(vbuf, &toks);
        {
            uint32_t i;
            for (i = 0; i < toks.count; i++) {
                char buf[64];
                uint32_t tl = toks.len[i];
                if (tl >= sizeof(buf))
                    continue;
                memcpy(buf, toks.buf + toks.off[i], tl);
                buf[tl] = '\0';
                if (fc_style_keyword_eq(buf, "row") || fc_style_keyword_eq(buf, "row-reverse") ||
                    fc_style_keyword_eq(buf, "column") ||
                    fc_style_keyword_eq(buf, "column-reverse"))
                    fc_style_push(list, t, &tpl, "flex-direction", buf, i);
                else if (fc_style_keyword_eq(buf, "nowrap") || fc_style_keyword_eq(buf, "wrap") ||
                         fc_style_keyword_eq(buf, "wrap-reverse"))
                    fc_style_push(list, t, &tpl, "flex-wrap", buf, i);
            }
        }
        return;
    }
    if (strcmp(pbuf, "overflow") == 0) {
        fc_style_split_tokens(vbuf, &toks);
        if (toks.count > 0u)
            fc_style_push_n(list, t, &tpl, "overflow", toks.buf + toks.off[0], toks.len[0], 0u);
        return;
    }
    if (strcmp(pbuf, "inset") == 0) {
        fc_style_split_tokens(vbuf, &toks);
        if (toks.count > 0u) {
            uint32_t idx[4];
            uint32_t side;
            if (toks.count == 1u) {
                idx[0] = 0u;
                idx[1] = 0u;
                idx[2] = 0u;
                idx[3] = 0u;
            } else if (toks.count == 2u) {
                idx[0] = 0u;
                idx[1] = 1u;
                idx[2] = 0u;
                idx[3] = 1u;
            } else if (toks.count == 3u) {
                idx[0] = 0u;
                idx[1] = 1u;
                idx[2] = 2u;
                idx[3] = 1u;
            } else {
                idx[0] = 0u;
                idx[1] = 1u;
                idx[2] = 2u;
                idx[3] = 3u;
            }
            for (side = 0; side < 4u; side++) {
                uint32_t ti = idx[side];
                fc_style_push_n(list, t, &tpl, fc_style_side_name(side), toks.buf + toks.off[ti],
                                toks.len[ti], side);
            }
        }
        return;
    }
    fc_style_push(list, t, &tpl, pbuf, vbuf, 0u);
}

void fc_style_collect_inline(fc_style_cand_list *list, fc_intern *t, const char *style_text,
                             uint32_t vw, uint32_t vh, uint32_t *order_counter) {
    uint32_t len;
    uint32_t i;
    uint32_t start = 0;
    uint32_t order;
    if (list == (fc_style_cand_list *)0 || t == (fc_intern *)0 || style_text == (const char *)0)
        return;
    len = (uint32_t)strlen(style_text);
    order = order_counter != (uint32_t *)0 ? *order_counter : 0u;
    for (i = 0; i <= len; i++) {
        char c = i < len ? style_text[i] : ';';
        if (c == ';') {
            uint32_t chunk_len = i - start;
            const char *chunk = style_text + start;
            uint32_t colon = 0;
            uint32_t depth = 0;
            uint32_t quote = 0;
            int found = 0;
            while (colon < chunk_len) {
                char cc = chunk[colon];
                if (quote != 0u) {
                    if ((uint32_t)cc == quote)
                        quote = 0u;
                } else if (cc == '"' || cc == '\'') {
                    quote = (uint32_t)cc;
                } else if (cc == '(') {
                    depth++;
                } else if (cc == ')' && depth > 0u) {
                    depth--;
                } else if (cc == ':' && depth == 0u) {
                    found = 1;
                    break;
                }
                colon++;
            }
            if (found != 0) {
                char prop[128];
                char val[FC_STYLE_TOKEN_BUF];
                uint32_t plen = colon;
                uint32_t vlen = chunk_len - colon - 1u;
                uint32_t imp = 0u;
                uint32_t j;
                while (plen > 0 && (chunk[plen - 1] == ' ' || chunk[plen - 1] == '\t'))
                    plen--;
                if (plen < sizeof(prop)) {
                    for (j = 0; j < plen; j++)
                        prop[j] = chunk[j];
                    prop[plen] = '\0';
                    {
                        const char *vp = chunk + colon + 1u;
                        while (vlen > 0 && (*vp == ' ' || *vp == '\t'))
                            vp++, vlen--;
                        while (vlen > 0 && (vp[vlen - 1] == ' ' || vp[vlen - 1] == '\t' ||
                                            vp[vlen - 1] == '\n'))
                            vlen--;
                        if (vlen >= 10u) {
                            char tail[16];
                            uint32_t tl = vlen < 15u ? vlen : 15u;
                            memcpy(tail, vp + vlen - tl, tl);
                            tail[tl] = '\0';
                            if (strstr(tail, "!important") != (char *)0) {
                                imp = 1u;
                                vlen -= 10u;
                                while (vlen > 0 && (vp[vlen - 1] == ' ' || vp[vlen - 1] == '\t'))
                                    vlen--;
                            }
                        }
                        if (vlen < sizeof(val)) {
                            memcpy(val, vp, vlen);
                            val[vlen] = '\0';
                            fc_specificity spec = {0u, 0u, 0u};
                            fc_style_collect_raw(list, t, prop, val, imp, FC_ORIGIN_INLINE, &spec,
                                                 order, vw, vh);
                            order++;
                        }
                    }
                }
            }
            start = i + 1u;
        }
    }
    if (order_counter != (uint32_t *)0)
        *order_counter = order;
}

void fc_style_collect_sheet(fc_style_cand_list *list, fc_intern *t, const fc_stylesheet *sheet,
                            const fc_document *doc, fc_node_id node, uint32_t origin, uint32_t vw,
                            uint32_t vh, uint32_t *order_counter) {
    const fc_rule *rules;
    uint32_t rule_cap;
    uint32_t r;
    if (list == (fc_style_cand_list *)0 || t == (fc_intern *)0 ||
        sheet == (const fc_stylesheet *)0 || doc == (const fc_document *)0)
        return;
    rules = (const fc_rule *)fc_arena_ptr(&sheet->rules, 0);
    if (rules == (const fc_rule *)0)
        return;
    rule_cap = sheet->rules.len / (uint32_t)sizeof(fc_rule);
    for (r = 0; r < rule_cap; r++) {
        const fc_rule *rule = &rules[r];
        fc_specificity best = {0u, 0u, 0u};
        uint32_t d;
        if (rule->media_len > 0u && rule->media_off != FC_NONE_ID) {
            const char *prelude = (const char *)fc_arena_ptr(&sheet->text, rule->media_off);
            if (prelude != (const char *)0 &&
                fc_css_media_matches(prelude, rule->media_len, vw, vh) == 0)
                continue;
        }
        if (rule->decl_count == 0u || rule->selector_count == 0u)
            continue;
        if (fc_css_selector_match_list(sheet, rule->selector_off, rule->selector_count, doc,
                                       node, &best) == 0)
            continue;
        for (d = 0; d < rule->decl_count; d++) {
            uint32_t di = rule->decl_off + d * (uint32_t)sizeof(fc_decl);
            const fc_decl *decl;
            const char *prop;
            const char *value;
            uint32_t order;
            if (di < rule->decl_off || di + (uint32_t)sizeof(fc_decl) > sheet->decls.len)
                break;
            decl = (const fc_decl *)fc_arena_ptr(&sheet->decls, di);
            prop = fc_intern_str(t, decl->prop_id);
            value = fc_intern_str(t, decl->value_id);
            order = order_counter != (uint32_t *)0 ? *order_counter : r;
            fc_style_collect_raw(list, t, prop, value, decl->important, origin, &best, order, vw, vh);
            if (order_counter != (uint32_t *)0)
                (*order_counter)++;
        }
    }
}


static uint32_t idx_hash(const char *s) {
    uint32_t h = 2166136261u;
    if (s == (const char *)0)
        return h;
    while (*s != '\0') {
        h ^= (uint32_t)(unsigned char)*s++;
        h *= 16777619u;
    }
    return h;
}

static void idx_table_rehash(fc_style_sheet_index *idx, uint32_t ncap) {
    uint32_t *nt = (uint32_t *)calloc(ncap, sizeof(uint32_t));
    uint32_t i;
    if (nt == (uint32_t *)0)
        return;
    for (i = 0; i < idx->bucket_len; i++) {
        uint32_t h = idx_hash(idx->buckets[i].key) & (ncap - 1u);
        while (nt[h] != 0u)
            h = (h + 1u) & (ncap - 1u);
        nt[h] = i + 1u;
    }
    free(idx->table);
    idx->table = nt;
    idx->table_cap = ncap;
}

static fc_style_rule_bucket *idx_bucket_find(fc_style_sheet_index *idx, const char *key) {
    uint32_t h;
    if (idx == (fc_style_sheet_index *)0 || idx->table == (uint32_t *)0 || idx->table_cap == 0u)
        return (fc_style_rule_bucket *)0;
    h = idx_hash(key) & (idx->table_cap - 1u);
    while (idx->table[h] != 0u) {
        uint32_t bi = idx->table[h] - 1u;
        if (bi < idx->bucket_len && strcmp(idx->buckets[bi].key, key) == 0)
            return &idx->buckets[bi];
        h = (h + 1u) & (idx->table_cap - 1u);
    }
    return (fc_style_rule_bucket *)0;
}

static fc_style_rule_bucket *idx_bucket_get(fc_style_sheet_index *idx, const char *key) {
    fc_style_rule_bucket *b = idx_bucket_find(idx, key);
    uint32_t h;
    if (b != (fc_style_rule_bucket *)0)
        return b;
    if (idx->bucket_len >= idx->bucket_cap) {
        uint32_t ncap = idx->bucket_cap == 0u ? 64u : idx->bucket_cap * 2u;
        fc_style_rule_bucket *nb = (fc_style_rule_bucket *)malloc(
            (size_t)ncap * sizeof(fc_style_rule_bucket));
        if (nb == (fc_style_rule_bucket *)0)
            return (fc_style_rule_bucket *)0;
        memset(nb, 0, (size_t)ncap * sizeof(fc_style_rule_bucket));
        if (idx->buckets != (fc_style_rule_bucket *)0) {
            memcpy(nb, idx->buckets, (size_t)idx->bucket_len * sizeof(fc_style_rule_bucket));
            free(idx->buckets);
        }
        idx->buckets = nb;
        idx->bucket_cap = ncap;
    }
    if (idx->table_cap == 0u || (idx->bucket_len + 1u) * 2u > idx->table_cap)
        idx_table_rehash(idx, idx->table_cap == 0u ? 128u : idx->table_cap * 2u);
    b = &idx->buckets[idx->bucket_len];
    memset(b, 0, sizeof(*b));
    b->key = (char *)malloc(strlen(key) + 1u);
    if (b->key == (char *)0)
        return (fc_style_rule_bucket *)0;
    strcpy(b->key, key);
    idx->bucket_len++;
    h = idx_hash(key) & (idx->table_cap - 1u);
    while (idx->table[h] != 0u)
        h = (h + 1u) & (idx->table_cap - 1u);
    idx->table[h] = idx->bucket_len;
    return b;
}

static void idx_rule_push(uint32_t **arr, uint32_t *len, uint32_t *cap, uint32_t rule) {
    if (*len >= *cap) {
        uint32_t ncap = *cap == 0u ? 16u : *cap * 2u;
        uint32_t *na = (uint32_t *)malloc((size_t)ncap * sizeof(uint32_t));
        uint32_t *old = *arr;
        if (na == (uint32_t *)0)
            return;
        if (old != (uint32_t *)0) {
            memcpy(na, old, (size_t)(*len) * sizeof(uint32_t));
            free(old);
        }
        *arr = na;
        *cap = ncap;
    }
    (*arr)[(*len)++] = rule;
}

static void idx_make_key(char *out, uint32_t cap, uint32_t kind, const char *name, uint32_t len) {
    uint32_t i;
    char prefix = kind == 2u ? 'i' : (kind == 3u ? 'c' : 't');
    if (cap < 4u) {
        if (cap > 0u)
            out[0] = '\0';
        return;
    }
    out[0] = prefix;
    out[1] = ':';
    if (len > cap - 3u)
        len = cap - 3u;
    for (i = 0u; i < len; i++) {
        char ch = name != (const char *)0 ? name[i] : '\0';
        if (kind == 1u && ch >= 'A' && ch <= 'Z')
            ch = (char)(ch + 32);
        out[2u + i] = ch;
    }
    out[2u + len] = '\0';
}

void fc_style_sheet_index_build(fc_style_sheet_index *idx, const fc_stylesheet *sheet,
                                uint32_t vw, uint32_t vh) {
    const fc_rule *rules;
    uint32_t r;
    if (idx == (fc_style_sheet_index *)0)
        return;
    memset(idx, 0, sizeof(*idx));
    idx->sheet = sheet;
    if (sheet == (const fc_stylesheet *)0)
        return;
    rules = (const fc_rule *)fc_arena_ptr(&sheet->rules, 0);
    if (rules == (const fc_rule *)0)
        return;
    idx->rule_cap = sheet->rules.len / (uint32_t)sizeof(fc_rule);
    if (idx->rule_cap == 0u)
        return;
    idx->active = (uint32_t *)calloc(idx->rule_cap, sizeof(uint32_t));
    idx->stamp = (uint32_t *)calloc(idx->rule_cap, sizeof(uint32_t));
    if (idx->active == (uint32_t *)0 || idx->stamp == (uint32_t *)0)
        return;
    {
    uint32_t *act = idx->active;
    for (r = 0u; r < idx->rule_cap; r++) {
        const fc_rule *rule = &rules[r];
        uint32_t s;
        if (rule->media_len > 0u && rule->media_off != FC_NONE_ID) {
            const char *prelude = (const char *)fc_arena_ptr(&sheet->text, rule->media_off);
            if (prelude != (const char *)0 &&
                fc_css_media_matches(prelude, rule->media_len, vw, vh) == 0)
                continue;
        }
        if (rule->decl_count == 0u || rule->selector_count == 0u)
            continue;
        act[r] = 1u;
        for (s = 0u; s < rule->selector_count; s++) {
            uint32_t kind = 0u;
            const char *name = "";
            uint32_t nlen = 0u;
            if (fc_css_selector_fast_key(sheet, rule->selector_off + s * fc_css_selector_stride(),
                                         &kind, &name, &nlen) == 0) {
                idx_rule_push(&idx->general, &idx->general_len, &idx->general_cap, r);
            } else {
                char key[160];
                fc_style_rule_bucket *b;
                idx_make_key(key, (uint32_t)sizeof(key), kind, name, nlen);
                b = idx_bucket_get(idx, key);
                if (b != (fc_style_rule_bucket *)0)
                    idx_rule_push(&b->rules, &b->len, &b->cap, r);
            }
        }
    }
    }
}

void fc_style_sheet_index_free(fc_style_sheet_index *idx) {
    uint32_t i;
    if (idx == (fc_style_sheet_index *)0)
        return;
    if (idx->buckets != (fc_style_rule_bucket *)0) {
        for (i = 0u; i < idx->bucket_len; i++) {
            free(idx->buckets[i].key);
            free(idx->buckets[i].rules);
        }
        free(idx->buckets);
    }
    free(idx->active);
    free(idx->stamp);
    free(idx->general);
    free(idx->table);
    memset(idx, 0, sizeof(*idx));
}

static void idx_mark_bucket_key(fc_style_sheet_index *idx, uint32_t mark, uint32_t kind,
                                const char *name, uint32_t len) {
    char key[160];
    fc_style_rule_bucket *b;
    uint32_t i;
    if (name == (const char *)0 || len == 0u)
        return;
    idx_make_key(key, (uint32_t)sizeof(key), kind, name, len);
    b = idx_bucket_find(idx, key);
    if (b == (fc_style_rule_bucket *)0)
        return;
    for (i = 0u; i < b->len; i++) {
        uint32_t r = b->rules[i];
        if (r < idx->rule_cap) {
            uint32_t *st = idx->stamp;
            st[r] = mark;
        }
    }
}

static void idx_mark_node(fc_style_sheet_index *idx, uint32_t mark, const fc_document *doc,
                          fc_node_id node) {
    const char *tag;
    const char *id;
    const char *cls;
    uint32_t i;
    for (i = 0u; i < idx->general_len; i++) {
        uint32_t r = idx->general[i];
        if (r < idx->rule_cap) {
            uint32_t *st = idx->stamp;
            st[r] = mark;
        }
    }
    if (doc == (const fc_document *)0)
        return;
    tag = fc_dom_tag(doc, node);
    if (tag != (const char *)0)
        idx_mark_bucket_key(idx, mark, 1u, tag, (uint32_t)strlen(tag));
    id = fc_dom_get_attr(doc, node, "id");
    if (id != (const char *)0 && id[0] != '\0')
        idx_mark_bucket_key(idx, mark, 2u, id, (uint32_t)strlen(id));
    cls = fc_dom_get_attr(doc, node, "class");
    if (cls != (const char *)0) {
        const char *p = cls;
        while (*p != '\0') {
            const char *q;
            while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r' || *p == '\f')
                p++;
            if (*p == '\0')
                break;
            q = p;
            while (*q != '\0' && *q != ' ' && *q != '\t' && *q != '\n' && *q != '\r' && *q != '\f')
                q++;
            idx_mark_bucket_key(idx, mark, 3u, p, (uint32_t)(q - p));
            p = q;
        }
    }
}

void fc_style_collect_sheet_indexed(fc_style_cand_list *list, fc_intern *t,
                                    fc_style_sheet_index *idx, const fc_document *doc,
                                    fc_node_id node, uint32_t origin, uint32_t *order_counter) {
    const fc_rule *rules;
    uint32_t r;
    uint32_t mark;
    if (list == (fc_style_cand_list *)0 || t == (fc_intern *)0 ||
        idx == (fc_style_sheet_index *)0 || idx->sheet == (const fc_stylesheet *)0 ||
        doc == (const fc_document *)0 || idx->active == (uint32_t *)0 ||
        idx->stamp == (uint32_t *)0)
        return;
    rules = (const fc_rule *)fc_arena_ptr(&idx->sheet->rules, 0);
    if (rules == (const fc_rule *)0)
        return;
    mark = ++idx->current;
    if (mark == 0u) {
        memset(idx->stamp, 0, (size_t)idx->rule_cap * sizeof(uint32_t));
        mark = ++idx->current;
    }
    idx_mark_node(idx, mark, doc, node);
    {
    uint32_t *act = idx->active;
    uint32_t *st = idx->stamp;
    for (r = 0u; r < idx->rule_cap; r++) {
        const fc_rule *rule;
        fc_specificity best = {0u, 0u, 0u};
        uint32_t d;
        if (act[r] == 0u || st[r] != mark)
            continue;
        rule = &rules[r];
        if (fc_css_selector_match_list(idx->sheet, rule->selector_off, rule->selector_count, doc,
                                       node, &best) == 0)
            continue;
        for (d = 0u; d < rule->decl_count; d++) {
            uint32_t di = rule->decl_off + d * (uint32_t)sizeof(fc_decl);
            const fc_decl *decl;
            const char *prop;
            const char *value;
            uint32_t order;
            if (di < rule->decl_off || di + (uint32_t)sizeof(fc_decl) > idx->sheet->decls.len)
                break;
            decl = (const fc_decl *)fc_arena_ptr(&idx->sheet->decls, di);
            prop = fc_intern_str(t, decl->prop_id);
            value = fc_intern_str(t, decl->value_id);
            order = order_counter != (uint32_t *)0 ? *order_counter : r;
            fc_style_collect_raw(list, t, prop, value, decl->important, origin, &best, order, 0u, 0u);
            if (order_counter != (uint32_t *)0)
                (*order_counter)++;
        }
    }
    }
}

static int fc_style_cand_cmp(const void *pa, const void *pb) {
    const fc_style_cand *a = (const fc_style_cand *)pa;
    const fc_style_cand *b = (const fc_style_cand *)pb;
    if (a->important != b->important)
        return a->important < b->important ? -1 : 1;
    if (a->origin != b->origin)
        return a->origin < b->origin ? -1 : 1;
    if (a->spec_a != b->spec_a)
        return a->spec_a < b->spec_a ? -1 : 1;
    if (a->spec_b != b->spec_b)
        return a->spec_b < b->spec_b ? -1 : 1;
    if (a->spec_c != b->spec_c)
        return a->spec_c < b->spec_c ? -1 : 1;
    if (a->order != b->order)
        return a->order < b->order ? -1 : 1;
    if (a->sub != b->sub)
        return a->sub < b->sub ? -1 : 1;
    return 0;
}

void fc_style_sort_candidates(fc_style_cand_list *list) {
    if (list == (fc_style_cand_list *)0 || list->len < 2u)
        return;
    qsort(list->items, list->len, sizeof(fc_style_cand), fc_style_cand_cmp);
}
