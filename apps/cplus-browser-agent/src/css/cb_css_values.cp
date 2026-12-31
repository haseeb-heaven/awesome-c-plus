/* cb_css_values.cp — CSS value parsing (colors, lengths, keywords), the
 * property default table and the typed computed-style getters.
 *
 * Every computed property is stored as a CbCssValue: keyword id, raw declared
 * text, resolved px/pct length parts, unitless number and colour. The
 * getters translate that representation into the frozen cb_style_* surface.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include "cb_css_internal.hp"

/* ------------------------------------------------------------------ */
/* Property definitions                                                */
/* ------------------------------------------------------------------ */

static const CbPropDef g_prop_defs[] = {
    {"display", 0, 0, "inline"},
    {"visibility", 1, 0, "visible"},
    {"color", 1, 0, "#000000"},
    {"background-color", 0, 0, "transparent"},
    {"background-image", 0, 0, "none"},
    {"background-repeat", 0, 0, "repeat"},
    {"background-size", 0, 0, "auto"},
    {"background-position", 0, 0, "0% 0%"},
    {"font-size", 1, 0, "medium"},
    {"font-family", 1, 0, "serif"},
    {"font-weight", 1, 0, "normal"},
    {"font-style", 1, 0, "normal"},
    {"font-variant", 1, 0, "normal"},
    {"line-height", 1, 0, "normal"},
    {"letter-spacing", 1, 0, "normal"},
    {"word-spacing", 1, 0, "normal"},
    {"text-align", 1, 0, "start"},
    {"text-indent", 1, 0, "0px"},
    {"text-transform", 1, 0, "none"},
    {"text-decoration-line", 0, 0, "none"},
    {"text-decoration-style", 0, 0, "solid"},
    {"text-decoration-color", 0, 0, "currentcolor"},
    {"white-space", 1, 0, "normal"},
    {"word-break", 1, 0, "normal"},
    {"overflow-wrap", 1, 0, "normal"},
    {"direction", 1, 0, "ltr"},
    {"margin-top", 0, 0, "0px"},
    {"margin-right", 0, 0, "0px"},
    {"margin-bottom", 0, 0, "0px"},
    {"margin-left", 0, 0, "0px"},
    {"padding-top", 0, 0, "0px"},
    {"padding-right", 0, 0, "0px"},
    {"padding-bottom", 0, 0, "0px"},
    {"padding-left", 0, 0, "0px"},
    {"border-top-width", 0, 0, "0px"},
    {"border-right-width", 0, 0, "0px"},
    {"border-bottom-width", 0, 0, "0px"},
    {"border-left-width", 0, 0, "0px"},
    {"border-top-style", 0, 0, "none"},
    {"border-right-style", 0, 0, "none"},
    {"border-bottom-style", 0, 0, "none"},
    {"border-left-style", 0, 0, "none"},
    {"border-top-color", 0, 0, "currentcolor"},
    {"border-right-color", 0, 0, "currentcolor"},
    {"border-bottom-color", 0, 0, "currentcolor"},
    {"border-left-color", 0, 0, "currentcolor"},
    {"border-top-left-radius", 0, 0, "0px"},
    {"border-top-right-radius", 0, 0, "0px"},
    {"border-bottom-right-radius", 0, 0, "0px"},
    {"border-bottom-left-radius", 0, 0, "0px"},
    {"width", 0, 0, "auto"},
    {"height", 0, 0, "auto"},
    {"min-width", 0, 0, "auto"},
    {"min-height", 0, 0, "auto"},
    {"max-width", 0, 0, "none"},
    {"max-height", 0, 0, "none"},
    {"position", 0, 0, "static"},
    {"top", 0, 0, "auto"},
    {"right", 0, 0, "auto"},
    {"bottom", 0, 0, "auto"},
    {"left", 0, 0, "auto"},
    {"z-index", 0, 0, "auto"},
    {"float", 0, 0, "none"},
    {"clear", 0, 0, "none"},
    {"box-sizing", 0, 0, "content-box"},
    {"overflow-x", 0, 0, "visible"},
    {"overflow-y", 0, 0, "visible"},
    {"flex-direction", 0, 0, "row"},
    {"flex-wrap", 0, 0, "nowrap"},
    {"justify-content", 0, 0, "flex-start"},
    {"align-items", 0, 0, "stretch"},
    {"align-self", 0, 0, "auto"},
    {"align-content", 0, 0, "stretch"},
    {"justify-items", 0, 0, "legacy"},
    {"justify-self", 0, 0, "auto"},
    {"flex-grow", 0, 0, "0"},
    {"flex-shrink", 0, 0, "1"},
    {"flex-basis", 0, 0, "auto"},
    {"order", 0, 0, "0"},
    {"row-gap", 0, 0, "normal"},
    {"column-gap", 0, 0, "normal"},
    {"gap", 0, 0, "normal"},
    {"opacity", 0, 0, "1"},
    {"vertical-align", 0, 0, "baseline"},
    {"list-style-type", 1, 0, "disc"},
    {"list-style-position", 1, 0, "outside"},
    {"list-style-image", 1, 0, "none"},
    {"border-collapse", 1, 0, "separate"},
    {"border-spacing", 1, 0, "0px"},
    {"table-layout", 0, 0, "auto"},
    {"caption-side", 1, 0, "top"},
    {"object-fit", 0, 0, "fill"},
    {"pointer-events", 1, 0, "auto"},
    {"cursor", 1, 0, "auto"},
    {"text-overflow", 0, 0, "clip"},
    {"outline-width", 0, 0, "0px"},
    {"outline-style", 0, 0, "none"},
    {"outline-color", 0, 0, "currentcolor"},
    {"outline-offset", 0, 0, "0px"},
    {"transform", 0, 0, "none"},
    {"box-shadow", 0, 0, "none"},
    {"text-shadow", 1, 0, "none"},
    {"content", 0, 0, "normal"},
    {"content-visibility", 0, 0, "visible"},
    {"appearance", 0, 0, "none"},
    {"resize", 0, 0, "none"},
    {"unicode-bidi", 0, 0, "normal"},
    {"writing-mode", 1, 0, "horizontal-tb"},
    {"clip", 0, 0, "auto"}
};

const CbPropDef *cb_css__prop_defs(int *out_count) {
    if (out_count) *out_count = (int)(sizeof(g_prop_defs) / sizeof(g_prop_defs[0]));
    return g_prop_defs;
}

const CbPropDef *cb_css__find_prop_def(const char *name) {
    int n = 0;
    int i;
    const CbPropDef *defs = cb_css__prop_defs(&n);
    if (!name) return NULL;
    for (i = 0; i < n; i++) {
        if (strcmp(defs[i].name, name) == 0) return &defs[i];
    }
    return NULL;
}

int cb_css__prop_is_inherited(const char *name) {
    const CbPropDef *d = cb_css__find_prop_def(name);
    return d ? d->inherited : 0;
}

/* ------------------------------------------------------------------ */
/* Named colours                                                       */
/* ------------------------------------------------------------------ */

typedef struct CbNamedColor {
    const char *name;
    uint32_t rgb;
    uint8_t alpha;
} CbNamedColor;

static const CbNamedColor g_named_colors[] = {
    {"aliceblue", 0xF0F8FF, 255}, {"antiquewhite", 0xFAEBD7, 255}, {"aqua", 0x00FFFF, 255},
    {"aquamarine", 0x7FFFD4, 255}, {"azure", 0xF0FFFF, 255}, {"beige", 0xF5F5DC, 255},
    {"bisque", 0xFFE4C4, 255}, {"black", 0x000000, 255}, {"blanchedalmond", 0xFFEBCD, 255},
    {"blue", 0x0000FF, 255}, {"blueviolet", 0x8A2BE2, 255}, {"brown", 0xA52A2A, 255},
    {"burlywood", 0xDEB887, 255}, {"cadetblue", 0x5F9EA0, 255}, {"chartreuse", 0x7FFF00, 255},
    {"chocolate", 0xD2691E, 255}, {"coral", 0xFF7F50, 255}, {"cornflowerblue", 0x6495ED, 255},
    {"cornsilk", 0xFFF8DC, 255}, {"crimson", 0xDC143C, 255}, {"cyan", 0x00FFFF, 255},
    {"darkblue", 0x00008B, 255}, {"darkcyan", 0x008B8B, 255}, {"darkgoldenrod", 0xB8860B, 255},
    {"darkgray", 0xA9A9A9, 255}, {"darkgreen", 0x006400, 255}, {"darkgrey", 0xA9A9A9, 255},
    {"darkkhaki", 0xBDB76B, 255}, {"darkmagenta", 0x8B008B, 255},
    {"darkolivegreen", 0x556B2F, 255}, {"darkorange", 0xFF8C00, 255},
    {"darkorchid", 0x9932CC, 255}, {"darkred", 0x8B0000, 255}, {"darksalmon", 0xE9967A, 255},
    {"darkseagreen", 0x8FBC8F, 255}, {"darkslateblue", 0x483D8B, 255},
    {"darkslategray", 0x2F4F4F, 255}, {"darkslategrey", 0x2F4F4F, 255},
    {"darkturquoise", 0x00CED1, 255}, {"darkviolet", 0x9400D3, 255}, {"deeppink", 0xFF1493, 255},
    {"deepskyblue", 0x00BFFF, 255}, {"dimgray", 0x696969, 255}, {"dimgrey", 0x696969, 255},
    {"dodgerblue", 0x1E90FF, 255}, {"firebrick", 0xB22222, 255}, {"floralwhite", 0xFFFAF0, 255},
    {"forestgreen", 0x228B22, 255}, {"fuchsia", 0xFF00FF, 255}, {"gainsboro", 0xDCDCDC, 255},
    {"ghostwhite", 0xF8F8FF, 255}, {"gold", 0xFFD700, 255}, {"goldenrod", 0xDAA520, 255},
    {"gray", 0x808080, 255}, {"green", 0x008000, 255}, {"greenyellow", 0xADFF2F, 255},
    {"grey", 0x808080, 255}, {"honeydew", 0xF0FFF0, 255}, {"hotpink", 0xFF69B4, 255},
    {"indianred", 0xCD5C5C, 255}, {"indigo", 0x4B0082, 255}, {"ivory", 0xFFFFF0, 255},
    {"khaki", 0xF0E68C, 255}, {"lavender", 0xE6E6FA, 255}, {"lavenderblush", 0xFFF0F5, 255},
    {"lawngreen", 0x7CFC00, 255}, {"lemonchiffon", 0xFFFACD, 255}, {"lightblue", 0xADD8E6, 255},
    {"lightcoral", 0xF08080, 255}, {"lightcyan", 0xE0FFFF, 255},
    {"lightgoldenrodyellow", 0xFAFAD2, 255}, {"lightgray", 0xD3D3D3, 255},
    {"lightgreen", 0x90EE90, 255}, {"lightgrey", 0xD3D3D3, 255}, {"lightpink", 0xFFB6C1, 255},
    {"lightsalmon", 0xFFA07A, 255}, {"lightseagreen", 0x20B2AA, 255},
    {"lightskyblue", 0x87CEFA, 255}, {"lightslategray", 0x778899, 255},
    {"lightslategrey", 0x778899, 255}, {"lightsteelblue", 0xB0C4DE, 255},
    {"lightyellow", 0xFFFFE0, 255}, {"lime", 0x00FF00, 255}, {"limegreen", 0x32CD32, 255},
    {"linen", 0xFAF0E6, 255}, {"magenta", 0xFF00FF, 255}, {"maroon", 0x800000, 255},
    {"mediumaquamarine", 0x66CDAA, 255}, {"mediumblue", 0x0000CD, 255},
    {"mediumorchid", 0xBA55D3, 255}, {"mediumpurple", 0x9370DB, 255},
    {"mediumseagreen", 0x3CB371, 255}, {"mediumslateblue", 0x7B68EE, 255},
    {"mediumspringgreen", 0x00FA9A, 255}, {"mediumturquoise", 0x48D1CC, 255},
    {"mediumvioletred", 0xC71585, 255}, {"midnightblue", 0x191970, 255},
    {"mintcream", 0xF5FFFA, 255}, {"mistyrose", 0xFFE4E1, 255}, {"moccasin", 0xFFE4B5, 255},
    {"navajowhite", 0xFFDEAD, 255}, {"navy", 0x000080, 255}, {"oldlace", 0xFDF5E6, 255},
    {"olive", 0x808000, 255}, {"olivedrab", 0x6B8E23, 255}, {"orange", 0xFFA500, 255},
    {"orangered", 0xFF4500, 255}, {"orchid", 0xDA70D6, 255}, {"palegoldenrod", 0xEEE8AA, 255},
    {"palegreen", 0x98FB98, 255}, {"paleturquoise", 0xAFEEEE, 255},
    {"palevioletred", 0xDB7093, 255}, {"papayawhip", 0xFFEFD5, 255}, {"peachpuff", 0xFFDAB9, 255},
    {"peru", 0xCD853F, 255}, {"pink", 0xFFC0CB, 255}, {"plum", 0xDDA0DD, 255},
    {"powderblue", 0xB0E0E6, 255}, {"purple", 0x800080, 255}, {"rebeccapurple", 0x663399, 255},
    {"red", 0xFF0000, 255}, {"rosybrown", 0xBC8F8F, 255}, {"royalblue", 0x4169E1, 255},
    {"saddlebrown", 0x8B4513, 255}, {"salmon", 0xFA8072, 255}, {"sandybrown", 0xF4A460, 255},
    {"seagreen", 0x2E8B57, 255}, {"seashell", 0xFFF5EE, 255}, {"sienna", 0xA0522D, 255},
    {"silver", 0xC0C0C0, 255}, {"skyblue", 0x87CEEB, 255}, {"slateblue", 0x6A5ACD, 255},
    {"slategray", 0x708090, 255}, {"slategrey", 0x708090, 255}, {"snow", 0xFFFAFA, 255},
    {"springgreen", 0x00FF7F, 255}, {"steelblue", 0x4682B4, 255}, {"tan", 0xD2B48C, 255},
    {"teal", 0x008080, 255}, {"thistle", 0xD8BFD8, 255}, {"tomato", 0xFF6347, 255},
    {"turquoise", 0x40E0D0, 255}, {"violet", 0xEE82EE, 255}, {"wheat", 0xF5DEB3, 255},
    {"white", 0xFFFFFF, 255}, {"whitesmoke", 0xF5F5F5, 255}, {"yellow", 0xFFFF00, 255},
    {"yellowgreen", 0x9ACD32, 255}, {"transparent", 0x000000, 0}
};

static CbColor color_from_rgb(uint32_t rgb, float alpha) {
    CbColor c;
    c.r = (float)((rgb >> 16) & 0xFF) / 255.0f;
    c.g = (float)((rgb >> 8) & 0xFF) / 255.0f;
    c.b = (float)(rgb & 0xFF) / 255.0f;
    c.a = alpha;
    return c;
}

int cb_css__color_name(const char *s, size_t len, CbColor *out) {
    size_t i;
    static const struct {
        const char *name;
        uint32_t rgb;
    } sys[] = {
        {"canvastext", 0x000000}, {"canvas", 0xFFFFFF}, {"linktext", 0x0000EE},
        {"visitedtext", 0x551A8B}, {"activetext", 0xFF0000}, {"field", 0xFFFFFF},
        {"fieldtext", 0x000000}, {"buttonface", 0xEFEFEF}, {"buttontext", 0x000000},
        {"buttonborder", 0x767676}, {"graytext", 0x808080}, {"highlight", 0x3390FF},
        {"highlighttext", 0xFFFFFF}, {"mark", 0xFFFF00}, {"marktext", 0x000000},
        {"-webkit-link", 0x0000EE}, {"-webkit-text", 0x000000}
    };
    for (i = 0; i < sizeof(g_named_colors) / sizeof(g_named_colors[0]); i++) {
        if (cb_css__ieq(s, len, g_named_colors[i].name)) {
            *out = color_from_rgb(g_named_colors[i].rgb, (float)g_named_colors[i].alpha / 255.0f);
            return 1;
        }
    }
    for (i = 0; i < sizeof(sys) / sizeof(sys[0]); i++) {
        if (cb_css__ieq(s, len, sys[i].name)) {
            *out = color_from_rgb(sys[i].rgb, 1.0f);
            return 1;
        }
    }
    return 0;
}

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int parse_hex_color(const char *s, size_t len, CbColor *out) {
    int i;
    int vals[8];
    if (len == 3) {
        for (i = 0; i < 3; i++) {
            int v = hex_val(s[i]);
            if (v < 0) return 0;
            vals[i] = v * 17;
        }
        out->r = (float)vals[0] / 255.0f;
        out->g = (float)vals[1] / 255.0f;
        out->b = (float)vals[2] / 255.0f;
        out->a = 1.0f;
        return 1;
    }
    if (len == 4) {
        for (i = 0; i < 4; i++) {
            int v = hex_val(s[i]);
            if (v < 0) return 0;
            vals[i] = v * 17;
        }
        out->r = (float)vals[0] / 255.0f;
        out->g = (float)vals[1] / 255.0f;
        out->b = (float)vals[2] / 255.0f;
        out->a = (float)vals[3] / 255.0f;
        return 1;
    }
    if (len == 6 || len == 8) {
        for (i = 0; i < (int)len - 1; i += 2) {
            int hi = hex_val(s[i]);
            int lo = hex_val(s[i + 1]);
            if (hi < 0 || lo < 0) return 0;
            vals[i / 2] = hi * 16 + lo;
        }
        out->r = (float)vals[0] / 255.0f;
        out->g = (float)vals[1] / 255.0f;
        out->b = (float)vals[2] / 255.0f;
        out->a = len == 8 ? (float)vals[3] / 255.0f : 1.0f;
        return 1;
    }
    return 0;
}

static float hsl_to_rgb_component(float p, float q, float t) {
    if (t < 0.0f) t += 1.0f;
    if (t > 1.0f) t -= 1.0f;
    if (t < 1.0f / 6.0f) return p + (q - p) * 6.0f * t;
    if (t < 0.5f) return q;
    if (t < 2.0f / 3.0f) return p + (q - p) * (2.0f / 3.0f - t) * 6.0f;
    return p;
}

static CbColor hsl_to_rgb(float h, float s, float l, float a) {
    CbColor c;
    float q;
    float p;
    h = fmodf(h, 360.0f);
    if (h < 0.0f) h += 360.0f;
    h /= 360.0f;
    if (s <= 0.0f) {
        c.r = c.g = c.b = l;
        c.a = a;
        return c;
    }
    q = l < 0.5f ? l * (1.0f + s) : l + s - l * s;
    p = 2.0f * l - q;
    c.r = hsl_to_rgb_component(p, q, h + 1.0f / 3.0f);
    c.g = hsl_to_rgb_component(p, q, h);
    c.b = hsl_to_rgb_component(p, q, h - 1.0f / 3.0f);
    c.a = a;
    return c;
}

/* Parses the numeric arguments of rgb()/rgba()/hsl()/hsla(). Returns the
 * number of arguments (3 or 4). */
static int parse_color_args(const char *s, size_t len, float *vals, int *pct, int max_args) {
    size_t i = 0;
    int n = 0;
    int seen_slash = 0;
    while (i < len && n < max_args) {
        unsigned char c = (unsigned char)s[i];
        float v = 0.0f;
        size_t used = 0;
        if (cb_css__is_ws(c) || c == ',' || c == '/') {
            if (c == '/') seen_slash = 1;
            i++;
            continue;
        }
        if (!cb_css__scan_number(s + i, len - i, &v, &used)) return -1;
        i += used;
        if (i < len && s[i] == '%') {
            pct[n] = 1;
            v = v / 100.0f;
            i++;
        } else {
            pct[n] = seen_slash && n >= 3 ? 0 : 0;
        }
        vals[n++] = v;
    }
    return n;
}

int cb_css__parse_color(const char *s, size_t len, CbColor *out) {
    size_t a = 0;
    size_t l = 0;
    char buf[128];
    size_t i;
    size_t last;
    const char *p;
    if (!s || !out) return 0;
    cb_css__trim_range(s, len, &a, &l);
    if (l == 0 || l >= sizeof(buf)) return 0;
    last = l - 1;
    p = s + a;
    if (p[0] == '#') return parse_hex_color(p + 1, l - 1, out);
    for (i = 0; i < l; i++) {
        unsigned char c = (unsigned char)p[i];
        if (c >= 'A' && c <= 'Z') buf[i] = (char)(c - 'A' + 'a');
        else buf[i] = (char)c;
    }
    buf[l] = 0;
    if (l > 4 && strncmp(buf, "rgb(", 4) == 0 && buf[last] == ')') {
        float vals[4];
        int pct[4];
        int n = parse_color_args(buf + 4, l - 5, vals, pct, 4);
        float r, g, b, al = 1.0f;
        int idx = 0;
        if (n < 3) return 0;
        r = pct[0] ? vals[0] : vals[0] / 255.0f;
        g = pct[1] ? vals[1] : vals[1] / 255.0f;
        b = pct[2] ? vals[2] : vals[2] / 255.0f;
        if (n == 4) {
            idx = 3;
            if (strstr(buf, "/") != NULL) al = pct[idx] ? vals[idx] : vals[idx];
            else al = pct[idx] ? vals[idx] : vals[idx];
        }
        if (r > 1.0f) r = 1.0f;
        if (g > 1.0f) g = 1.0f;
        if (b > 1.0f) b = 1.0f;
        if (al < 0.0f) al = 0.0f;
        if (al > 1.0f) al = 1.0f;
        out->r = r;
        out->g = g;
        out->b = b;
        out->a = al;
        return 1;
    }
    if (l > 5 && strncmp(buf, "rgba(", 5) == 0 && buf[last] == ')') {
        float vals[4];
        int pct[4];
        int n = parse_color_args(buf + 5, l - 6, vals, pct, 4);
        if (n < 3) return 0;
        out->r = pct[0] ? vals[0] : vals[0] / 255.0f;
        out->g = pct[1] ? vals[1] : vals[1] / 255.0f;
        out->b = pct[2] ? vals[2] : vals[2] / 255.0f;
        out->a = n == 4 ? (pct[3] ? vals[3] : vals[3]) : 1.0f;
        if (out->a > 1.0f) out->a = 1.0f;
        if (out->a < 0.0f) out->a = 0.0f;
        return 1;
    }
    if (l > 5 && strncmp(buf, "hsl(", 4) == 0 && buf[last] == ')') {
        float vals[4];
        int pct[4];
        int n = parse_color_args(buf + 4, l - 5, vals, pct, 4);
        if (n < 3) return 0;
        {
            float sat = pct[1] ? vals[1] : vals[1] / 100.0f;
            float lig = pct[2] ? vals[2] : vals[2] / 100.0f;
            float al = n == 4 ? (pct[3] ? vals[3] : vals[3]) : 1.0f;
            *out = hsl_to_rgb(vals[0], sat, lig, al);
        }
        return 1;
    }
    if (l > 6 && strncmp(buf, "hsla(", 5) == 0 && buf[last] == ')') {
        float vals[4];
        int pct[4];
        int n = parse_color_args(buf + 5, l - 6, vals, pct, 4);
        if (n < 3) return 0;
        {
            float sat = pct[1] ? vals[1] : vals[1] / 100.0f;
            float lig = pct[2] ? vals[2] : vals[2] / 100.0f;
            float al = n == 4 ? (pct[3] ? vals[3] : vals[3]) : 1.0f;
            *out = hsl_to_rgb(vals[0], sat, lig, al);
        }
        return 1;
    }
    return cb_css__color_name(p, l, out);
}

/* ------------------------------------------------------------------ */
/* Generic value parsing                                               */
/* ------------------------------------------------------------------ */

static uint32_t keyword_id(CbIntern *intern, const char *s, size_t len) {
    return cb_css__intern_lower_slice(intern, s, len);
}

int cb_css__parse_value(CbIntern *intern, const char *text, size_t len, float em, float root_em,
                        float vw, float vh, CbCssValue *out) {
    uint32_t a = 0;
    uint32_t l = 0;
    const char *s;
    CbColor color;
    float px = 0.0f;
    float pct = 0.0f;
    float num = 0.0f;
    if (!out) return 0;
    memset(out, 0, sizeof(*out));
    if (!text || !intern) return 0;
    cb_css__trim_range(text, len, &a, &l);
    if (l == 0) return 0;
    s = text + a;
    out->raw = intern->getn(s, l);
    {
        int single_ident = 1;
        uint32_t i;
        for (i = 0; i < l; i++) {
            unsigned char c = (unsigned char)s[i];
            if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                  c == '-' || c == '_' || c >= 0x80)) {
                single_ident = 0;
                break;
            }
        }
        if (single_ident) {
            out->keyword = keyword_id(intern, s, l);
            out->flags |= CB_VAL__HAS_KEYWORD;
        }
    }
    if (cb_css__parse_color(s, l, &color)) {
        out->color = color;
        out->flags |= CB_VAL__HAS_COLOR;
    }
    if (cb_css__parse_len(s, l, em, root_em, vw, vh, &px, &pct, &num)) {
        if (pct != 0.0f) {
            out->pct = pct;
            out->flags |= CB_VAL__HAS_PCT;
            if (px != 0.0f) {
                out->px = px;
                out->flags |= CB_VAL__HAS_LEN;
            }
        } else {
            out->px = px;
            out->flags |= CB_VAL__HAS_LEN;
            out->number = px;
            out->flags |= CB_VAL__HAS_NUM;
        }
    } else if (num != 0.0f || (l > 0 && num == 0.0f)) {
        /* Unitless number (parse_len sets num for any bare number). */
        size_t used = 0;
        float n2 = 0.0f;
        if (cb_css__scan_number(s, l, &n2, &used) && used == l) {
            out->number = n2;
            out->flags |= CB_VAL__HAS_NUM;
        }
    }
    if ((out->flags & CB_VAL__HAS_KEYWORD) && out->keyword != 0) {
        const char *kw = intern->str(out->keyword);
        if (kw) {
            if (strcmp(kw, "thin") == 0) {
                out->px = 1.0f;
                out->flags |= CB_VAL__HAS_LEN;
                out->number = 1.0f;
            } else if (strcmp(kw, "medium") == 0) {
                out->px = 3.0f;
                out->flags |= CB_VAL__HAS_LEN;
                out->number = 3.0f;
            } else if (strcmp(kw, "thick") == 0) {
                out->px = 5.0f;
                out->flags |= CB_VAL__HAS_LEN;
                out->number = 5.0f;
            } else if (strcmp(kw, "bold") == 0) {
                out->number = 700.0f;
                out->flags |= CB_VAL__HAS_NUM;
            }
        }
    }
    return (out->flags != 0 || out->raw != 0) ? 1 : 0;
}

/* ------------------------------------------------------------------ */
/* Table storage helpers                                               */
/* ------------------------------------------------------------------ */

const CbCssValue *cb_css__node_value(const CbStyleTable *table, uint32_t node, uint32_t prop) {
    const CbCssNodeStyle *ns;
    uint32_t i;
    if (!table || !table->nodes || node >= table->node_count) return NULL;
    ns = &table->nodes[node];
    for (i = 0; i < ns->count; i++) {
        if (ns->entries[i].prop == prop) return &ns->entries[i];
    }
    return NULL;
}

int cb_css__node_set(CbStyleTable *table, uint32_t node, uint32_t prop, const CbCssValue *value) {
    CbCssNodeStyle *ns;
    uint32_t i;
    if (!table || !table->nodes || node >= table->node_count || !value) return -1;
    ns = &table->nodes[node];
    for (i = 0; i < ns->count; i++) {
        if (ns->entries[i].prop == prop) {
            ns->entries[i] = *value;
            ns->entries[i].prop = prop;
            return 0;
        }
    }
    if (ns->count == ns->capacity) {
        uint32_t cap = ns->capacity ? ns->capacity * 2 : 16;
        CbCssValue *g = (CbCssValue *)realloc(ns->entries, (size_t)cap * sizeof(CbCssValue));
        if (!g) return -1;
        ns->entries = g;
        ns->capacity = cap;
    }
    ns->entries[ns->count] = *value;
    ns->entries[ns->count].prop = prop;
    ns->count++;
    return 0;
}

uint32_t cb_css__prop_id(CbStyleTable *table, const char *name) {
    CbIntern *in;
    if (!table || !table->intern || !name) return 0;
    in = table->intern;
    return in->get(name);
}

/* ------------------------------------------------------------------ */
/* Typed computed-style getters                                        */
/* ------------------------------------------------------------------ */

int cb_style_has(const CbStyleTable *table, uint32_t node, uint32_t prop) {
    const CbCssValue *v;
    table = cb_css__resolve_table(table);
    v = cb_css__node_value(table, node, prop);
    if (!v) return 0;
    return (v->flags != 0 || v->keyword != 0 || v->raw != 0) ? 1 : 0;
}

uint32_t cb_style_keyword(const CbStyleTable *table, uint32_t node, uint32_t prop) {
    const CbCssValue *v;
    table = cb_css__resolve_table(table);
    v = cb_css__node_value(table, node, prop);
    if (!v) return 0;
    if (v->flags & CB_VAL__HAS_KEYWORD) return v->keyword;
    return 0;
}

int cb_style_keyword_is(const CbStyleTable *table, uint32_t node, uint32_t prop,
                        const char *keyword) {
    const CbCssValue *v;
    const char *kw;
    table = cb_css__resolve_table(table);
    if (!keyword) return 0;
    v = cb_css__node_value(table, node, prop);
    if (!v) return 0;
    if (!(v->flags & CB_VAL__HAS_KEYWORD) || v->keyword == 0) return 0;
    {
        CbIntern *in = table->intern;
        kw = in->str(v->keyword);
    }
    if (!kw) return 0;
    return cb_css__ieq(kw, strlen(kw), keyword);
}

float cb_style_len(const CbStyleTable *table, uint32_t node, uint32_t prop, float pct_base,
                   float fallback) {
    const CbCssValue *v;
    table = cb_css__resolve_table(table);
    v = cb_css__node_value(table, node, prop);
    if (!v) return fallback;
    if (v->flags & CB_VAL__HAS_PCT) {
        if (pct_base > 0.0f) return v->px + pct_base * v->pct / 100.0f;
        return fallback;
    }
    if (v->flags & CB_VAL__HAS_LEN) return v->px;
    return fallback;
}

int cb_style_number(const CbStyleTable *table, uint32_t node, uint32_t prop, float fallback_num,
                    float *out) {
    const CbCssValue *v;
    (void)fallback_num;
    table = cb_css__resolve_table(table);
    v = cb_css__node_value(table, node, prop);
    if (!v) return 0;
    if (v->flags & CB_VAL__HAS_NUM) {
        if (out) *out = v->number;
        return 1;
    }
    return 0;
}

int cb_style_color(const CbStyleTable *table, uint32_t node, uint32_t prop, CbColor *out) {
    CbIntern *in;
    const CbCssValue *v;
    table = cb_css__resolve_table(table);
    if (!table) return 0;
    in = table->intern;
    v = cb_css__node_value(table, node, prop);
    if (!v && prop != 0) {
        const char *name = in->str(prop);
        if (name && strcmp(name, "background") == 0) {
            uint32_t bg = in->get("background-color");
            v = cb_css__node_value(table, node, bg);
        }
    }
    if (!v) return 0;
    if (v->flags & CB_VAL__HAS_COLOR) {
        if (out) *out = v->color;
        return 1;
    }
    return 0;
}

const char *cb_style_raw(const CbStyleTable *table, uint32_t node, uint32_t prop) {
    CbIntern *in;
    const CbCssValue *v;
    table = cb_css__resolve_table(table);
    if (!table) return "";
    in = table->intern;
    v = cb_css__node_value(table, node, prop);
    if (!v || v->raw == 0) return "";
    {
        const char *s = in->str(v->raw);
        return s ? s : "";
    }
}

int cb_style_display_none(const CbStyleTable *table, uint32_t node) {
    CbIntern *in;
    table = cb_css__resolve_table(table);
    if (!table || !table->intern) return 0;
    in = table->intern;
    {
        uint32_t p = in->get("display");
        return cb_style_keyword_is(table, node, p, "none");
    }
}

int cb_style_visible(const CbStyleTable *table, uint32_t node) {
    CbIntern *in;
    table = cb_css__resolve_table(table);
    if (!table || !table->intern) return 0;
    in = table->intern;
    if (cb_style_display_none(table, node)) return 0;
    {
        uint32_t p = in->get("visibility");
        if (cb_style_keyword_is(table, node, p, "hidden")) return 0;
        if (cb_style_keyword_is(table, node, p, "collapse")) return 0;
    }
    return 1;
}
