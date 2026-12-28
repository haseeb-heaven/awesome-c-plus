/* fc_paint_util.cp — string/colour/gradient helpers for the paint module. */
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "fc_paint_internal.hp"

static const char fc_paint_empty[1] = {'\0'};

const char *fc_paint_intern_str(const fc_paint_ctx *ctx, uint32_t id) {
    const fc_intern *t = (const fc_intern *)0;
    if (ctx == (const fc_paint_ctx *)0 || id == FC_NONE_ID)
        return fc_paint_empty;
    if (ctx->layout != (const fc_layout *)0 && ctx->layout->intern != (fc_intern *)0)
        t = ctx->layout->intern;
    else if (ctx->doc != (const fc_document *)0)
        t = ctx->doc->intern;
    if (t == (const fc_intern *)0)
        return fc_paint_empty;
    return fc_intern_str(t, id);
}

fc_color fc_paint_scale_alpha(fc_color c, float opacity) {
    if (opacity < 0.0f)
        opacity = 0.0f;
    if (opacity > 1.0f)
        opacity = 1.0f;
    c.a = c.a * opacity;
    if (c.a < 0.0f)
        c.a = 0.0f;
    if (c.a > 1.0f)
        c.a = 1.0f;
    return c;
}

static int fc_paint_ieq(char a, char b) {
    return tolower((unsigned char)a) == tolower((unsigned char)b);
}

static int fc_paint_prefix_ci(const char *s, const char *prefix) {
    size_t i = 0;
    if (s == (const char *)0 || prefix == (const char *)0)
        return 0;
    while (prefix[i] != '\0') {
        if (s[i] == '\0' || !fc_paint_ieq(s[i], prefix[i]))
            return 0;
        i++;
    }
    return 1;
}

static char *fc_paint_trim(char *s) {
    char *end;
    if (s == (char *)0)
        return s;
    while (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r')
        s++;
    end = s + strlen(s);
    while (end > s && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\n' || end[-1] == '\r'))
        end--;
    *end = '\0';
    return s;
}

static int fc_paint_contains_ci(const char *s, const char *needle) {
    size_t nl;
    const char *p;
    if (s == (const char *)0 || needle == (const char *)0)
        return 0;
    nl = strlen(needle);
    if (nl == 0)
        return 1;
    for (p = s; *p != '\0'; p++) {
        size_t i = 0;
        while (i < nl && p[i] != '\0' && fc_paint_ieq(p[i], needle[i]))
            i++;
        if (i == nl)
            return 1;
    }
    return 0;
}

/* Split a CSS argument list on top-level commas.  Returns the item count. */
static uint32_t fc_paint_split_args(char *s, char **items, uint32_t max_items) {
    uint32_t count = 0;
    int depth = 0;
    char *p = s;
    if (max_items == 0u)
        return 0u;
    items[count++] = p;
    while (*p != '\0') {
        if (*p == '(')
            depth++;
        else if (*p == ')') {
            if (depth > 0)
                depth--;
        } else if (*p == ',' && depth == 0) {
            *p = '\0';
            if (count < max_items)
                items[count++] = p + 1;
        }
        p++;
    }
    return count;
}

/* Pull an optional trailing percentage ("... 40%") from a stop item. */
static int fc_paint_parse_stop(char *item, fc_gradient_stop *out) {
    char *s = fc_paint_trim(item);
    size_t len = strlen(s);
    char *num_start;
    char *endp = s;
    double v;
    float pos = -1.0f;

    if (len == 0)
        return -1;
    if (s[len - 1] == '%') {
        char *pct = s + len - 1;
        num_start = pct;
        while (num_start > s) {
            char c = num_start[-1];
            if ((c >= '0' && c <= '9') || c == '.' || c == '-' || c == '+' || c == 'e' || c == 'E')
                num_start--;
            else
                break;
        }
        if (num_start == pct)
            return -1;
        v = strtod(num_start, &endp);
        if (endp != pct)
            return -1;
        pos = (float)(v / 100.0);
        *num_start = '\0';
        s = fc_paint_trim(s);
        if (*s == '\0')
            return -1;
    }
    if (fc_color_parse(s, &out->color) != 0)
        return -1;
    out->t = pos;
    return 0;
}

static float fc_paint_direction_angle(const char *dir) {
    /* dir is the trimmed text after "to " */
    int top = 0, bottom = 0, left = 0, right = 0;
    if (fc_paint_contains_ci(dir, "top"))
        top = 1;
    if (fc_paint_contains_ci(dir, "bottom"))
        bottom = 1;
    if (fc_paint_contains_ci(dir, "left"))
        left = 1;
    if (fc_paint_contains_ci(dir, "right"))
        right = 1;
    if (top && right)
        return 45.0f;
    if (bottom && right)
        return 135.0f;
    if (bottom && left)
        return 225.0f;
    if (top && left)
        return 315.0f;
    if (top)
        return 0.0f;
    if (right)
        return 90.0f;
    if (left)
        return 270.0f;
    return 180.0f;
}

static int fc_paint_parse_angle(char *item, float *out) {
    char *s = fc_paint_trim(item);
    char *endp = s;
    double v;
    if (s == (char *)0 || *s == '\0')
        return 0;
    v = strtod(s, &endp);
    if (endp == s)
        return 0;
    while (*endp == ' ')
        endp++;
    if (fc_paint_prefix_ci(endp, "deg")) {
        *out = (float)v;
        return 1;
    }
    if (fc_paint_prefix_ci(endp, "grad")) {
        *out = (float)(v * 0.9);
        return 1;
    }
    if (fc_paint_prefix_ci(endp, "rad")) {
        *out = (float)(v * 180.0 / 3.14159265358979323846);
        return 1;
    }
    if (fc_paint_prefix_ci(endp, "turn")) {
        *out = (float)(v * 360.0);
        return 1;
    }
    return 0;
}

static void fc_paint_fill_stop_positions(fc_paint_gradient *g) {
    uint32_t n = g->count;
    uint32_t i, j, k;
    float positions[FC_PAINT_MAX_STOPS];
    int known[FC_PAINT_MAX_STOPS];
    if (n == 0u)
        return;
    for (i = 0; i < n; i++) {
        positions[i] = g->stops[i].t;
        known[i] = positions[i] >= 0.0f ? 1 : 0;
    }
    if (!known[0]) {
        positions[0] = 0.0f;
        known[0] = 1;
    }
    if (n > 1u && !known[n - 1u]) {
        positions[n - 1u] = 1.0f;
        known[n - 1u] = 1;
    }
    for (i = 1; i + 1u < n; i++) {
        if (known[i])
            continue;
        j = i;
        while (j > 0u && !known[j])
            j--;
        k = i;
        while (k < n && !known[k])
            k++;
        if (k < n) {
            float span = (float)(k - j);
            float frac = (float)(i - j) / span;
            positions[i] = positions[j] + (positions[k] - positions[j]) * frac;
        } else {
            positions[i] = positions[j];
        }
        known[i] = 1;
    }
    for (i = 0; i < n; i++) {
        float p = positions[i];
        if (p < 0.0f)
            p = 0.0f;
        if (p > 1.0f)
            p = 1.0f;
        if (i > 0u && p < positions[i - 1u])
            p = positions[i - 1u];
        positions[i] = p;
        g->stops[i].t = p;
    }
}

int fc_paint_parse_gradient(const char *spec, fc_paint_gradient *out) {
    char buf[768];
    char *open_paren;
    char *close_paren;
    char *items[FC_PAINT_MAX_STOPS + 2u];
    uint32_t nitems;
    uint32_t i;
    uint32_t start;
    size_t inner_len;
    int is_linear;
    uint32_t count = 0u;

    if (spec == (const char *)0 || out == (fc_paint_gradient *)0)
        return -1;
    memset(out, 0, sizeof(*out));
    if (fc_paint_prefix_ci(spec, "linear-gradient(") ||
        fc_paint_prefix_ci(spec, "repeating-linear-gradient(") ||
        fc_paint_prefix_ci(spec, "-webkit-linear-gradient("))
        is_linear = 1;
    else if (fc_paint_prefix_ci(spec, "radial-gradient(") ||
             fc_paint_prefix_ci(spec, "repeating-radial-gradient("))
        is_linear = 0;
    else
        return -1;
    open_paren = strchr(spec, '(');
    if (open_paren == (char *)0)
        return -1;
    close_paren = strrchr(open_paren, ')');
    if (close_paren == (char *)0)
        close_paren = open_paren + strlen(open_paren);
    inner_len = (size_t)(close_paren - (open_paren + 1));
    if (inner_len >= sizeof(buf))
        inner_len = sizeof(buf) - 1u;
    memcpy(buf, open_paren + 1, inner_len);
    buf[inner_len] = '\0';

    nitems = fc_paint_split_args(buf, items, FC_PAINT_MAX_STOPS + 2u);
    if (nitems == 0u)
        return -1;

    out->kind = is_linear ? FC_PAINT_GRADIENT_LINEAR : FC_PAINT_GRADIENT_RADIAL;
    out->angle = 180.0f;
    start = 0u;
    if (is_linear) {
        char *first = fc_paint_trim(items[0]);
        if (fc_paint_prefix_ci(first, "to ")) {
            out->angle = fc_paint_direction_angle(first + 3);
            start = 1u;
        } else if (fc_paint_parse_angle(first, &out->angle)) {
            start = 1u;
        }
    } else {
        /* radial: optional leading shape/position descriptor */
        fc_gradient_stop probe;
        char copy[128];
        size_t flen = strlen(fc_paint_trim(items[0]));
        if (flen < sizeof(copy)) {
            strcpy(copy, fc_paint_trim(items[0]));
            if (fc_paint_parse_stop(copy, &probe) != 0)
                start = 1u;
        }
    }
    for (i = start; i < nitems && count < FC_PAINT_MAX_STOPS; i++) {
        if (fc_paint_parse_stop(items[i], &out->stops[count]) == 0)
            count++;
    }
    if (count == 0u) {
        out->kind = FC_PAINT_GRADIENT_NONE;
        return -1;
    }
    out->count = count;
    fc_paint_fill_stop_positions(out);
    return 0;
}
