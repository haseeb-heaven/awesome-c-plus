/* fc_css_values.cp — CSS value helpers: lengths, colours, keywords, gradients.
 *
 * fc_css_parse_length() resolves px/em/rem/pt/pc/in/cm/mm/q/vw/vh/vmin/vmax/
 * %/ch/ex and a scalar calc() expression (`%` resolves against the viewport
 * width, matching how widths are used by the cascade).
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "fc_css_internal.hp"

static int val_is_ws(int c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

static const char *val_skip_ws(const char *s) {
    while (s != (const char *)0 && val_is_ws((int)(unsigned char)*s))
        s++;
    return s;
}

/* ------------------------------------------------------------------ */
/* normalize_prop / keyword / gradient                                */
/* ------------------------------------------------------------------ */

uint32_t fc_css_normalize_prop(fc_intern *t, const char *prop, uint32_t len) {
    char buf[160];
    uint32_t i;
    uint32_t start = 0u;
    uint32_t end = len;
    uint32_t n = 0u;
    if (t == (fc_intern *)0 || prop == (const char *)0)
        return FC_NONE_ID;
    while (start < end && val_is_ws((int)(unsigned char)prop[start]))
        start++;
    while (end > start && val_is_ws((int)(unsigned char)prop[end - 1u]))
        end--;
    for (i = start; i < end && n + 1u < (uint32_t)sizeof(buf); i++) {
        int c = (int)(unsigned char)prop[i];
        if (c >= 'A' && c <= 'Z')
            c += 32;
        ((unsigned char *)buf)[n++] = (unsigned char)c;
    }
    buf[n] = '\0';
    return fc_intern_put(t, buf, n);
}

int fc_css_is_keyword(const char *value, const char *keyword) {
    char buf[128];
    uint32_t n = 0u;
    const char *p;
    if (value == (const char *)0 || keyword == (const char *)0)
        return 0;
    p = val_skip_ws(value);
    while (*p != '\0' && n + 1u < (uint32_t)sizeof(buf)) {
        int c = (int)(unsigned char)*p;
        if (val_is_ws(c))
            break;
        if (c >= 'A' && c <= 'Z')
            c += 32;
        ((unsigned char *)buf)[n++] = (unsigned char)c;
        p++;
    }
    buf[n] = '\0';
    {
        const char *k = val_skip_ws(keyword);
        uint32_t klen = (uint32_t)strlen(k);
        while (klen > 0u && val_is_ws((int)(unsigned char)k[klen - 1u]))
            klen--;
        if (klen != n)
            return 0;
        return fc_css_ieq_n(buf, k, n);
    }
}

int fc_css_has_gradient(const char *value) {
    char low[512];
    uint32_t n = 0u;
    uint32_t i;
    const char *p;
    if (value == (const char *)0)
        return 0;
    p = value;
    for (i = 0u; p[i] != '\0' && n + 1u < (uint32_t)sizeof(low); i++) {
        int c = (int)(unsigned char)p[i];
        if (val_is_ws(c))
            continue;
        if (c >= 'A' && c <= 'Z')
            c += 32;
        ((unsigned char *)low)[n++] = (unsigned char)c;
    }
    low[n] = '\0';
    if (strstr(low, "gradient(") != (char *)0)
        return 1;
    return 0;
}

/* ------------------------------------------------------------------ */
/* lengths                                                            */
/* ------------------------------------------------------------------ */

static int val_parse_unit(const char *u, uint32_t ulen, float font_size, float root_size,
                          float vw, float vh, float *factor) {
    if (ulen == 0u) { *factor = 1.0f; return 0; }
    if (ulen == 2u && fc_css_ieq_n(u, "px", 2u)) { *factor = 1.0f; return 0; }
    if (ulen == 2u && fc_css_ieq_n(u, "em", 2u)) { *factor = font_size; return 0; }
    if (ulen == 3u && fc_css_ieq_n(u, "rem", 3u)) { *factor = root_size; return 0; }
    if (ulen == 2u && fc_css_ieq_n(u, "pt", 2u)) { *factor = 96.0f / 72.0f; return 0; }
    if (ulen == 2u && fc_css_ieq_n(u, "pc", 2u)) { *factor = 16.0f; return 0; }
    if (ulen == 2u && fc_css_ieq_n(u, "in", 2u)) { *factor = 96.0f; return 0; }
    if (ulen == 2u && fc_css_ieq_n(u, "cm", 2u)) { *factor = 96.0f / 2.54f; return 0; }
    if (ulen == 2u && fc_css_ieq_n(u, "mm", 2u)) { *factor = 96.0f / 25.4f; return 0; }
    if (ulen == 1u && (u[0] == 'q' || u[0] == 'Q')) { *factor = 96.0f / 101.6f; return 0; }
    if (ulen == 2u && fc_css_ieq_n(u, "vw", 2u)) { *factor = vw / 100.0f; return 0; }
    if (ulen == 2u && fc_css_ieq_n(u, "vh", 2u)) { *factor = vh / 100.0f; return 0; }
    if (ulen == 4u && fc_css_ieq_n(u, "vmin", 4u)) { *factor = (vw < vh ? vw : vh) / 100.0f; return 0; }
    if (ulen == 4u && fc_css_ieq_n(u, "vmax", 4u)) { *factor = (vw > vh ? vw : vh) / 100.0f; return 0; }
    if (ulen == 2u && fc_css_ieq_n(u, "ch", 2u)) { *factor = font_size * 0.5f; return 0; }
    if (ulen == 2u && fc_css_ieq_n(u, "ex", 2u)) { *factor = font_size * 0.5f; return 0; }
    if (ulen == 1u && u[0] == '%') { *factor = vw / 100.0f; return 0; }
    return -1;
}

static int val_unit_number(const char *s, const char **end, float *out) {
    char *e = (char *)s;
    double v;
    const char *p = val_skip_ws(s);
    if (*p == '\0')
        return 0;
    v = strtod(p, &e);
    if (e == p)
        return 0;
    *out = (float)v;
    if (end != (const char **)0)
        *end = e;
    return 1;
}

/* Parse a single length term: number + optional unit / %. */
static int val_parse_term(const char *s, const char **end, float font_size, float root_size,
                          float vw, float vh, float *out) {
    char *e = (char *)s;
    double v;
    const char *p = val_skip_ws(s);
    const char *u;
    uint32_t ulen = 0u;
    float factor = 1.0f;
    if (*p == '\0')
        return 0;
    v = strtod(p, &e);
    if (e == p)
        return 0;
    u = e;
    while (*u != '\0' && !val_is_ws((int)(unsigned char)*u) && *u != '+' && *u != '-' &&
           *u != '*' && *u != '/' && *u != ')' && ulen < 8u) {
        u++;
        ulen++;
    }
    if (val_parse_unit(e, ulen, font_size, root_size, vw, vh, &factor) != 0)
        return 0;
    *out = (float)v * factor;
    if (end != (const char **)0)
        *end = e + ulen;
    return 1;
}

/* Scalar calc() parser: sum = term (('+'|'-') term)*; term = factor (('*'|'/') factor)*. */
static int val_calc_expr(const char **ps, float font_size, float root_size, float vw, float vh,
                         float *out);

static int val_calc_factor(const char **ps, float font_size, float root_size, float vw, float vh,
                           float *out) {
    const char *p = val_skip_ws(*ps);
    if (*p == '(') {
        float v = 0.0f;
        p++;
        if (!val_calc_expr(&p, font_size, root_size, vw, vh, &v))
            return 0;
        p = val_skip_ws(p);
        if (*p != ')')
            return 0;
        p++;
        *ps = p;
        *out = v;
        return 1;
    }
    {
        const char *end = p;
        float v = 0.0f;
        if (!val_parse_term(p, &end, font_size, root_size, vw, vh, &v))
            return 0;
        *ps = end;
        *out = v;
        return 1;
    }
}

static int val_calc_term(const char **ps, float font_size, float root_size, float vw, float vh,
                         float *out) {
    float lhs = 0.0f;
    const char *p = *ps;
    if (!val_calc_factor(&p, font_size, root_size, vw, vh, &lhs))
        return 0;
    for (;;) {
        const char *q = val_skip_ws(p);
        if (*q == '*' || *q == '/') {
            char op = *q;
            float rhs = 0.0f;
            q++;
            if (!val_calc_factor(&q, font_size, root_size, vw, vh, &rhs))
                return 0;
            if (op == '*')
                lhs = lhs * rhs;
            else {
                if (rhs == 0.0f)
                    return 0;
                lhs = lhs / rhs;
            }
            p = q;
            continue;
        }
        break;
    }
    *ps = p;
    *out = lhs;
    return 1;
}

static int val_calc_expr(const char **ps, float font_size, float root_size, float vw, float vh,
                         float *out) {
    float lhs = 0.0f;
    const char *p = *ps;
    if (!val_calc_term(&p, font_size, root_size, vw, vh, &lhs))
        return 0;
    for (;;) {
        const char *q = val_skip_ws(p);
        if (*q == '+' || *q == '-') {
            char op = *q;
            float rhs = 0.0f;
            q++;
            if (!val_calc_term(&q, font_size, root_size, vw, vh, &rhs))
                return 0;
            lhs = (op == '+') ? lhs + rhs : lhs - rhs;
            p = q;
            continue;
        }
        break;
    }
    *ps = p;
    *out = lhs;
    return 1;
}

int fc_css_parse_length(const char *value, float font_size, float root_size, float viewport_w,
                        float viewport_h, float *out_px) {
    const char *p;
    if (out_px != (float *)0)
        *out_px = 0.0f;
    if (value == (const char *)0 || out_px == (float *)0)
        return -1;
    p = val_skip_ws(value);
    if (p[0] == 'c' || p[0] == 'C') {
        if ((p[1] == 'a' || p[1] == 'A') && (p[2] == 'l' || p[2] == 'L') &&
            (p[3] == 'c' || p[3] == 'C') && p[4] == '(') {
            const char *q = p + 5;
            float v = 0.0f;
            if (!val_calc_expr(&q, font_size, root_size, viewport_w, viewport_h, &v))
                return -1;
            q = val_skip_ws(q);
            if (*q != ')')
                return -1;
            q++;
            q = val_skip_ws(q);
            if (*q != '\0')
                return -1;
            *out_px = v;
            return 0;
        }
    }
    {
        const char *end = p;
        float v = 0.0f;
        if (!val_parse_term(p, &end, font_size, root_size, viewport_w, viewport_h, &v))
            return -1;
        while (*end != '\0' && val_is_ws((int)(unsigned char)*end))
            end++;
        if (*end != '\0')
            return -1;
        *out_px = v;
        return 0;
    }
    (void)val_unit_number;
    return -1;
}

/* ------------------------------------------------------------------ */
/* colours                                                            */
/* ------------------------------------------------------------------ */

typedef struct val_named {
    const char *name;
    uint32_t rgb;
} val_named;

static const val_named val_named_colors[] = {
    {"aliceblue", 0xF0F8FFu}, {"antiquewhite", 0xFAEBD7u}, {"aqua", 0x00FFFFu},
    {"aquamarine", 0x7FFFD4u}, {"azure", 0xF0FFFFu}, {"beige", 0xF5F5DCu},
    {"bisque", 0xFFE4C4u}, {"black", 0x000000u}, {"blanchedalmond", 0xFFEBCDu},
    {"blue", 0x0000FFu}, {"blueviolet", 0x8A2BE2u}, {"brown", 0xA52A2Au},
    {"burlywood", 0xDEB887u}, {"cadetblue", 0x5F9EA0u}, {"chartreuse", 0x7FFF00u},
    {"chocolate", 0xD2691Eu}, {"coral", 0xFF7F50u}, {"cornflowerblue", 0x6495EDu},
    {"cornsilk", 0xFFF8DCu}, {"crimson", 0xDC143Cu}, {"cyan", 0x00FFFFu},
    {"darkblue", 0x00008Bu}, {"darkcyan", 0x008B8Bu}, {"darkgoldenrod", 0xB8860Bu},
    {"darkgray", 0xA9A9A9u}, {"darkgreen", 0x006400u}, {"darkgrey", 0xA9A9A9u},
    {"darkkhaki", 0xBDB76Bu}, {"darkmagenta", 0x8B008Bu}, {"darkolivegreen", 0x556B2Fu},
    {"darkorange", 0xFF8C00u}, {"darkorchid", 0x9932CCu}, {"darkred", 0x8B0000u},
    {"darksalmon", 0xE9967Au}, {"darkseagreen", 0x8FBC8Fu}, {"darkslateblue", 0x483D8Bu},
    {"darkslategray", 0x2F4F4Fu}, {"darkslategrey", 0x2F4F4Fu}, {"darkturquoise", 0x00CED1u},
    {"darkviolet", 0x9400D3u}, {"deeppink", 0xFF1493u}, {"deepskyblue", 0x00BFFFu},
    {"dimgray", 0x696969u}, {"dimgrey", 0x696969u}, {"dodgerblue", 0x1E90FFu},
    {"firebrick", 0xB22222u}, {"floralwhite", 0xFFFAF0u}, {"forestgreen", 0x228B22u},
    {"fuchsia", 0xFF00FFu}, {"gainsboro", 0xDCDCDCu}, {"ghostwhite", 0xF8F8FFu},
    {"gold", 0xFFD700u}, {"goldenrod", 0xDAA520u}, {"gray", 0x808080u},
    {"green", 0x008000u}, {"greenyellow", 0xADFF2Fu}, {"grey", 0x808080u},
    {"honeydew", 0xF0FFF0u}, {"hotpink", 0xFF69B4u}, {"indianred", 0xCD5C5Cu},
    {"indigo", 0x4B0082u}, {"ivory", 0xFFFFF0u}, {"khaki", 0xF0E68Cu},
    {"lavender", 0xE6E6FAu}, {"lavenderblush", 0xFFF0F5u}, {"lawngreen", 0x7CFC00u},
    {"lemonchiffon", 0xFFFACDu}, {"lightblue", 0xADD8E6u}, {"lightcoral", 0xF08080u},
    {"lightcyan", 0xE0FFFFu}, {"lightgoldenrodyellow", 0xFAFAD2u}, {"lightgray", 0xD3D3D3u},
    {"lightgreen", 0x90EE90u}, {"lightgrey", 0xD3D3D3u}, {"lightpink", 0xFFB6C1u},
    {"lightsalmon", 0xFFA07Au}, {"lightseagreen", 0x20B2AAu}, {"lightskyblue", 0x87CEFAu},
    {"lightslategray", 0x778899u}, {"lightslategrey", 0x778899u}, {"lightsteelblue", 0xB0C4DEu},
    {"lightyellow", 0xFFFFE0u}, {"lime", 0x00FF00u}, {"limegreen", 0x32CD32u},
    {"linen", 0xFAF0E6u}, {"magenta", 0xFF00FFu}, {"maroon", 0x800000u},
    {"mediumaquamarine", 0x66CDAAu}, {"mediumblue", 0x0000CDu}, {"mediumorchid", 0xBA55D3u},
    {"mediumpurple", 0x9370DBu}, {"mediumseagreen", 0x3CB371u}, {"mediumslateblue", 0x7B68EEu},
    {"mediumspringgreen", 0x00FA9Au}, {"mediumturquoise", 0x48D1CCu},
    {"mediumvioletred", 0xC71585u}, {"midnightblue", 0x191970u}, {"mintcream", 0xF5FFFAu},
    {"mistyrose", 0xFFE4E1u}, {"moccasin", 0xFFE4B5u}, {"navajowhite", 0xFFDEADu},
    {"navy", 0x000080u}, {"oldlace", 0xFDF5E6u}, {"olive", 0x808000u},
    {"olivedrab", 0x6B8E23u}, {"orange", 0xFFA500u}, {"orangered", 0xFF4500u},
    {"orchid", 0xDA70D6u}, {"palegoldenrod", 0xEEE8AAu}, {"palegreen", 0x98FB98u},
    {"paleturquoise", 0xAFEEEEu}, {"palevioletred", 0xDB7093u}, {"papayawhip", 0xFFEFD5u},
    {"peachpuff", 0xFFDAB9u}, {"peru", 0xCD853Fu}, {"pink", 0xFFC0CBu},
    {"plum", 0xDDA0DDu}, {"powderblue", 0xB0E0E6u}, {"purple", 0x800080u},
    {"rebeccapurple", 0x663399u}, {"red", 0xFF0000u}, {"rosybrown", 0xBC8F8Fu},
    {"royalblue", 0x4169E1u}, {"saddlebrown", 0x8B4513u}, {"salmon", 0xFA8072u},
    {"sandybrown", 0xF4A460u}, {"seagreen", 0x2E8B57u}, {"seashell", 0xFFF5EEu},
    {"sienna", 0xA0522Du}, {"silver", 0xC0C0C0u}, {"skyblue", 0x87CEEBu},
    {"slateblue", 0x6A5ACDu}, {"slategray", 0x708090u}, {"slategrey", 0x708090u},
    {"snow", 0xFFFAFAu}, {"springgreen", 0x00FF7Fu}, {"steelblue", 0x4682B4u},
    {"tan", 0xD2B48Cu}, {"teal", 0x008080u}, {"thistle", 0xD8BFD8u},
    {"tomato", 0xFF6347u}, {"turquoise", 0x40E0D0u}, {"violet", 0xEE82EEu},
    {"wheat", 0xF5DEB3u}, {"white", 0xFFFFFFu}, {"whitesmoke", 0xF5F5F5u},
    {"yellow", 0xFFFF00u}, {"yellowgreen", 0x9ACD32u},
    {(const char *)0, 0u}
};

static void val_hsl_to_rgb(float h, float s, float l, float *r, float *g, float *b) {
    float c;
    float hp;
    float x;
    float m;
    float rr = 0.0f;
    float gg = 0.0f;
    float bb = 0.0f;
    if (s < 0.0f)
        s = 0.0f;
    if (s > 1.0f)
        s = 1.0f;
    if (l < 0.0f)
        l = 0.0f;
    if (l > 1.0f)
        l = 1.0f;
    while (h < 0.0f)
        h += 360.0f;
    h = h - (float)((int)(h / 360.0f)) * 360.0f;
    hp = h / 60.0f;
    c = (1.0f - (2.0f * l - 1.0f < 0.0f ? -(2.0f * l - 1.0f) : (2.0f * l - 1.0f))) * s;
    {
        float hm = hp - 2.0f * (float)((int)(hp / 2.0f));
        float d = hm - 1.0f;
        if (d < 0.0f)
            d = -d;
        x = c * (1.0f - d);
    }
    if (x < 0.0f)
        x = 0.0f;
    if (x > c)
        x = c;
    if (hp < 1.0f) {
        rr = c; gg = x; bb = 0.0f;
    } else if (hp < 2.0f) {
        rr = x; gg = c; bb = 0.0f;
    } else if (hp < 3.0f) {
        rr = 0.0f; gg = c; bb = x;
    } else if (hp < 4.0f) {
        rr = 0.0f; gg = x; bb = c;
    } else if (hp < 5.0f) {
        rr = x; gg = 0.0f; bb = c;
    } else {
        rr = c; gg = 0.0f; bb = x;
    }
    m = l - c / 2.0f;
    *r = rr + m;
    *g = gg + m;
    *b = bb + m;
}

/* Split the inside of rgb()/hsl() on commas and whitespace, allowing "/" alpha. */
static int val_split_components(const char *inner, char comps[4][64], int *count) {
    int n = 0;
    const char *p = inner;
    int ci = 0;
    comps[0][0] = '\0';
    while (*p != '\0') {
        int c = (int)(unsigned char)*p;
        if (c == ',' || c == '/' || val_is_ws(c)) {
            if (ci > 0) {
                if (n >= 4)
                    return -1;
                comps[n][ci] = '\0';
                n++;
                ci = 0;
            }
            p++;
            continue;
        }
        if (ci + 1 >= 64)
            return -1;
        ((unsigned char *)comps[n])[ci++] = (unsigned char)c;
        p++;
    }
    if (ci > 0) {
        if (n >= 4)
            return -1;
        comps[n][ci] = '\0';
        n++;
    }
    *count = n;
    return 0;
}

static int val_parse_alpha(const char *s, float *out) {
    char *e = (char *)s;
    double v;
    if (s[0] == '\0')
        return 0;
    if (s[0] == 'n' || s[0] == 'N') {
        if (fc_css_ieq(s, "none")) {
            *out = 0.0f;
            return 1;
        }
        return 0;
    }
    v = strtod(s, &e);
    if (e == s)
        return 0;
    if (*e == '%') {
        v /= 100.0;
        e++;
    }
    if (*e != '\0')
        return 0;
    if (v < 0.0)
        v = 0.0;
    if (v > 1.0)
        v = 1.0;
    *out = (float)v;
    return 1;
}

static int val_parse_color_comp(const char *s, int pct_max, float *out) {
    char *e = (char *)s;
    double v;
    if (s[0] == '\0')
        return 0;
    v = strtod(s, &e);
    if (e == s)
        return 0;
    if (*e == '%') {
        v = v * (double)pct_max / 100.0;
        e++;
    }
    if (*e != '\0')
        return 0;
    if (v < 0.0)
        v = 0.0;
    if (v > (double)pct_max)
        v = (double)pct_max;
    *out = (float)v;
    return 1;
}

static int val_parse_angle(const char *s, float *out) {
    char *e = (char *)s;
    double v = strtod(s, &e);
    if (e == s)
        return 0;
    if (strcmp(e, "deg") == 0) {
        *out = (float)v;
    } else if (strcmp(e, "rad") == 0) {
        *out = (float)(v * 180.0 / 3.14159265358979323846);
    } else if (strcmp(e, "grad") == 0) {
        *out = (float)(v * 0.9);
    } else if (strcmp(e, "turn") == 0) {
        *out = (float)(v * 360.0);
    } else if (*e == '\0') {
        *out = (float)v;
    } else {
        return 0;
    }
    return 1;
}

int fc_css_color_value(const char *s, fc_color *out) {
    char low[64];
    uint32_t n = 0u;
    const char *p;
    uint32_t i;
    if (s == (const char *)0 || out == (fc_color *)0)
        return -1;
    out->r = 0.0f;
    out->g = 0.0f;
    out->b = 0.0f;
    out->a = 1.0f;
    p = val_skip_ws(s);
    while (*p != '\0' && !val_is_ws((int)(unsigned char)*p) && n + 1u < (uint32_t)sizeof(low)) {
        int c = (int)(unsigned char)*p;
        if (c >= 'A' && c <= 'Z')
            c += 32;
        ((unsigned char *)low)[n++] = (unsigned char)c;
        p++;
    }
    low[n] = '\0';
    if (low[0] == '\0')
        return -1;
    if (low[0] == '#') {
        if (fc_color_parse(low, out) != 0)
            return -1;
        return 0;
    }
    if (n == 11u && strcmp(low, "transparent") == 0) {
        out->r = 0.0f;
        out->g = 0.0f;
        out->b = 0.0f;
        out->a = 0.0f;
        return 0;
    }
    if (n > 4u && (strncmp(low, "rgb(", 4u) == 0 || strncmp(low, "hsl(", 4u) == 0 ||
                   strncmp(low, "rgba(", 5u) == 0 || strncmp(low, "hsla(", 5u) == 0)) {
        int is_hsl = low[0] == 'h';
        const char *open = strchr(s, '(');
        const char *close = s;
        char inner[192];
        char comps[4][64];
        int count = 0;
        const char *q;
        uint32_t k = 0u;
        if (open == (const char *)0)
            return -1;
        close = strrchr(open, ')');
        if (close == (const char *)0 || close == open)
            return -1;
        q = open + 1;
        while (q < close && k + 1u < (uint32_t)sizeof(inner)) {
            int c = (int)(unsigned char)*q;
            if (c >= 'A' && c <= 'Z')
                c += 32;
            ((unsigned char *)inner)[k++] = (unsigned char)c;
            q++;
        }
        inner[k] = '\0';
        if (val_split_components(inner, comps, &count) != 0 || count < 3 || count > 4)
            return -1;
        if (!is_hsl) {
            float r = 0.0f;
            float g = 0.0f;
            float b = 0.0f;
            int rgb_pct = (strchr(comps[0], '%') != (char *)0);
            int maxv = rgb_pct ? 255 : 255;
            if (!val_parse_color_comp(comps[0], maxv, &r) || !val_parse_color_comp(comps[1], maxv, &g) ||
                !val_parse_color_comp(comps[2], maxv, &b))
                return -1;
            out->r = r / 255.0f;
            out->g = g / 255.0f;
            out->b = b / 255.0f;
        } else {
            float h = 0.0f;
            float sat = 0.0f;
            float lum = 0.0f;
            float rr = 0.0f;
            float gg = 0.0f;
            float bb = 0.0f;
            if (!val_parse_angle(comps[0], &h))
                return -1;
            if (!val_parse_color_comp(comps[1], 100, &sat) || !val_parse_color_comp(comps[2], 100, &lum))
                return -1;
            val_hsl_to_rgb(h, sat / 100.0f, lum / 100.0f, &rr, &gg, &bb);
            out->r = rr;
            out->g = gg;
            out->b = bb;
        }
        if (count == 4) {
            float a = 1.0f;
            if (!val_parse_alpha(comps[3], &a))
                return -1;
            out->a = a;
        }
        return 0;
    }
    for (i = 0u; val_named_colors[i].name != (const char *)0; i++) {
        if (strcmp(low, val_named_colors[i].name) == 0) {
            uint32_t rgb = val_named_colors[i].rgb;
            out->r = (float)((rgb >> 16) & 0xFFu) / 255.0f;
            out->g = (float)((rgb >> 8) & 0xFFu) / 255.0f;
            out->b = (float)(rgb & 0xFFu) / 255.0f;
            out->a = 1.0f;
            return 0;
        }
    }
    if (fc_color_parse(low, out) == 0)
        return 0;
    return -1;
}
