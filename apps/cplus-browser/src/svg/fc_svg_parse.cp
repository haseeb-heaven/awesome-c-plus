/* fc_svg_parse.cp — SVG XML scanning, attributes, styles, path/point/
 * transform parsers, gradients, <defs>/<use> resolution and the document
 * tree builder.  Mirrors Falco's src/svg/{mod,parser}.rs behaviour while
 * adding full affine transforms and url(#id) gradient paints. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <ctype.h>
#include <math.h>
#include "../include/fc_svg.hp"
#include "fc_svg_internal.h"

static void *fc_svg_mem_alloc(size_t n) { return malloc(n); }
static void *fc_svg_mem_calloc(size_t n, size_t size) { return calloc(n, size); }
static void *fc_svg_mem_realloc(void *p, size_t n) { return realloc(p, n); }
static void fc_svg_mem_free(void *p) { free(p); }

/* ------------------------------------------------------------------ */
/* matrices                                                           */
/* ------------------------------------------------------------------ */

fc_svg_matrix fc_svg_identity(void) {
    fc_svg_matrix m;
    m.a = 1.0f;
    m.b = 0.0f;
    m.c = 0.0f;
    m.d = 1.0f;
    m.e = 0.0f;
    m.f = 0.0f;
    return m;
}

fc_svg_matrix fc_svg_matrix_mul(fc_svg_matrix m1, fc_svg_matrix m2) {
    fc_svg_matrix r;
    r.a = m1.a * m2.a + m1.c * m2.b;
    r.b = m1.b * m2.a + m1.d * m2.b;
    r.c = m1.a * m2.c + m1.c * m2.d;
    r.d = m1.b * m2.c + m1.d * m2.d;
    r.e = m1.a * m2.e + m1.c * m2.f + m1.e;
    r.f = m1.b * m2.e + m1.d * m2.f + m1.f;
    return r;
}

static fc_svg_matrix fc_svg_translate(float tx, float ty) {
    fc_svg_matrix m = fc_svg_identity();
    m.e = tx;
    m.f = ty;
    return m;
}

static fc_svg_matrix fc_svg_scale(float sx, float sy) {
    fc_svg_matrix m = fc_svg_identity();
    m.a = sx;
    m.d = sy;
    return m;
}

static fc_svg_matrix fc_svg_rotate(float deg) {
    fc_svg_matrix m = fc_svg_identity();
    double rad = (double)deg * 3.14159265358979323846 / 180.0;
    float c = (float)cos(rad);
    float s = (float)sin(rad);
    m.a = c;
    m.b = s;
    m.c = -s;
    m.d = c;
    return m;
}

static fc_svg_matrix fc_svg_skew(float kx_deg, float ky_deg) {
    fc_svg_matrix m = fc_svg_identity();
    m.c = (float)tan((double)kx_deg * 3.14159265358979323846 / 180.0);
    m.b = (float)tan((double)ky_deg * 3.14159265358979323846 / 180.0);
    return m;
}

/* ------------------------------------------------------------------ */
/* string helpers                                                     */
/* ------------------------------------------------------------------ */

static char fc_svg_lower_ch(char c) {
    if (c >= 'A' && c <= 'Z')
        return (char)(c - 'A' + 'a');
    return c;
}

static int fc_svg_ci_ncmp(const char *a, const char *b, size_t n) {
    size_t i;
    for (i = 0; i < n; i++) {
        char ca = fc_svg_lower_ch(a[i]);
        char cb = fc_svg_lower_ch(b[i]);
        if (ca != cb)
            return (int)(unsigned char)ca - (int)(unsigned char)cb;
        if (ca == '\0')
            return 0;
    }
    return 0;
}

static int fc_svg_ci_prefix(const char *s, const char *prefix) {
    return fc_svg_ci_ncmp(s, prefix, strlen(prefix)) == 0;
}

static void fc_svg_trim_copy(const char *s, const char *end, char *out, size_t cap) {
    size_t len = 0;
    if (cap == 0u)
        return;
    while (s < end && (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r'))
        s++;
    while (end > s && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\n' || end[-1] == '\r'))
        end--;
    while (s + (int)len < end && len + 1u < cap) {
        out[len] = s[len];
        len++;
    }
    out[len] = '\0';
}

static int fc_svg_parse_float(const char *s, float *out) {
    char *end;
    double v;
    if (s == (const char *)0 || out == (float *)0)
        return -1;
    while (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r')
        s++;
    if (*s == '\0')
        return -1;
    end = (char *)s;
    v = strtod(s, &end);
    if (end == s)
        return -1;
    while (*end == ' ' || *end == '\t')
        end++;
    if (end[0] == 'p' && end[1] == 'x') {
        end += 2;
    } else if (end[0] == '%') {
        v = v / 100.0;
        end += 1;
    }
    if (*end != '\0' && *end != ' ')
        return -1;
    *out = (float)v;
    return 0;
}

static float fc_svg_attr_float(const char *v, float fallback) {
    float out;
    if (v == (const char *)0)
        return fallback;
    if (fc_svg_parse_float(v, &out) != 0)
        return fallback;
    return out;
}

/* ------------------------------------------------------------------ */
/* attribute lists                                                    */
/* ------------------------------------------------------------------ */

#define FC_SVG_MAX_ATTRS 40
#define FC_SVG_ATTR_NAME 32
#define FC_SVG_ATTR_VALUE 1024

typedef struct fc_svg_attr {
    char name[FC_SVG_ATTR_NAME];
    char value[FC_SVG_ATTR_VALUE];
} fc_svg_attr;

static int fc_svg_parse_attrs(const char *tag, size_t tag_len, fc_svg_attr *attrs, int max) {
    const char *p = tag;
    const char *end = tag + tag_len;
    int n = 0;
    /* skip the tag name */
    while (p < end && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r' && *p != '/')
        p++;
    while (p < end && n < max) {
        const char *nstart;
        const char *vstart;
        char quote;
        size_t ni = 0;
        size_t vi = 0;
        while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r' || *p == '/'))
            p++;
        if (p >= end)
            break;
        nstart = p;
        while (p < end && *p != '=' && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r' && *p != '/')
            p++;
        while (nstart < p && ni + 1u < FC_SVG_ATTR_NAME) {
            attrs[n].name[ni++] = fc_svg_lower_ch(*nstart++);
        }
        attrs[n].name[ni] = '\0';
        while (p < end && (*p == ' ' || *p == '\t'))
            p++;
        attrs[n].value[0] = '\0';
        if (p < end && *p == '=') {
            p++;
            while (p < end && (*p == ' ' || *p == '\t'))
                p++;
            if (p < end && (*p == '"' || *p == '\'')) {
                quote = *p++;
                vstart = p;
                while (p < end && *p != quote)
                    p++;
                while (vstart < p && vi + 1u < FC_SVG_ATTR_VALUE)
                    attrs[n].value[vi++] = *vstart++;
                attrs[n].value[vi] = '\0';
                if (p < end)
                    p++;
            } else {
                vstart = p;
                while (p < end && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r' && *p != '>')
                    p++;
                while (vstart < p && vi + 1u < FC_SVG_ATTR_VALUE)
                    attrs[n].value[vi++] = *vstart++;
                attrs[n].value[vi] = '\0';
            }
        }
        if (ni > 0u)
            n++;
    }
    return n;
}

static CPLUS_NULLABLE const char *fc_svg_attr_get(const fc_svg_attr *attrs, int n, const char *name) {
    int i;
    for (i = 0; i < n; i++) {
        if (strcmp(attrs[i].name, name) == 0)
            return attrs[i].value;
    }
    return (const char *)0;
}

/* Find the '>' closing a tag, honouring quoted attribute values. */
static CPLUS_NULLABLE const char *fc_svg_tag_end(const char *p, const char *limit) {
    char quote = 0;
    while (p < limit && *p != '\0') {
        char c = *p;
        if (quote != 0) {
            if (c == quote)
                quote = 0;
        } else if (c == '"' || c == '\'') {
            quote = c;
        } else if (c == '>') {
            return p;
        }
        p++;
    }
    return (const char *)0;
}

static int fc_svg_tag_name_of(const char *p, const char *limit, char *out, size_t cap) {
    size_t i = 0;
    while (p < limit && *p != '\0' && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r' && *p != '>' && *p != '/') {
        if (i + 1u < cap)
            out[i++] = fc_svg_lower_ch(*p);
        p++;
    }
    out[i] = '\0';
    return (int)i;
}

/* ------------------------------------------------------------------ */
/* path data / points / transforms                                    */
/* ------------------------------------------------------------------ */

class SvgCmdBuf {
    fc_svg_cmd *items;
    int count;
    int cap;

    SvgCmdBuf(void) {
        this->items = (fc_svg_cmd *)0;
        this->count = 0;
        this->cap = 0;
    }

    int push(const fc_svg_cmd *c) {
        if (this->count == this->cap) {
            int ncap = this->cap == 0 ? 16 : this->cap * 2;
            fc_svg_cmd *grown = (fc_svg_cmd *)fc_svg_mem_realloc(this->items, (size_t)ncap * sizeof(fc_svg_cmd));
            if (grown == (fc_svg_cmd *)0)
                return -1;
            this->items = grown;
            this->cap = ncap;
        }
        this->items[this->count++] = *c;
        return 0;
    }

    void drop(void) {
        if (this->items != (fc_svg_cmd *)0)
            fc_svg_mem_free(this->items);
        this->items = (fc_svg_cmd *)0;
        this->count = 0;
        this->cap = 0;
    }

    fc_svg_cmd *detach(void) {
        fc_svg_cmd *p = this->items;
        this->items = (fc_svg_cmd *)0;
        this->count = 0;
        this->cap = 0;
        return p;
    }
};

static fc_svg_cmd fc_svg_cmd_make(int kind) {
    fc_svg_cmd c;
    memset(&c, 0, sizeof(c));
    c.kind = kind;
    return c;
}

static int fc_svg_read_num(const char **pp, float *out) {
    const char *p = *pp;
    char *end;
    double v;
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r' || *p == ',')
        p++;
    if (*p == '\0')
        return -1;
    end = (char *)p;
    v = strtod(p, &end);
    if (end == p)
        return -1;
    *pp = end;
    *out = (float)v;
    return 0;
}

int fc_svg_parse_path_d(const char *d, fc_svg_cmd_p *out_list, int *out_count) {
    SvgCmdBuf buf;
    const char *p = d;
    char cmd = '\0';
    float cx = 0.0f, cy = 0.0f, sx = 0.0f, sy = 0.0f;
    float ctrl_x = 0.0f, ctrl_y = 0.0f;
    int last_ctrl = 0; /* 0 none, 1 cubic, 2 quad */
    memset(&buf, 0, sizeof(buf));
    if (out_list == (fc_svg_cmd_p *)0 || out_count == (int *)0)
        return -1;
    if (d == (const char *)0) {
        *out_list = (fc_svg_cmd *)0;
        *out_count = 0;
        return 0;
    }
    while (*p != '\0') {
        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r' || *p == ',')
            p++;
        if (*p == '\0')
            break;
        if (isalpha((unsigned char)*p)) {
            cmd = *p++;
        }
        if (cmd == '\0')
            break;
        {
            int rel = (cmd >= 'a' && cmd <= 'z') ? 1 : 0;
            char up = (char)toupper((unsigned char)cmd);
            if (up == 'M') {
                float x, y;
                if (fc_svg_read_num(&p, &x) != 0 || fc_svg_read_num(&p, &y) != 0)
                    break;
                if (rel) {
                    x += cx;
                    y += cy;
                }
                {
                    fc_svg_cmd c = fc_svg_cmd_make(FC_SVG_CMD_MOVE);
                    c.a = x;
                    c.b = y;
                    buf.push( &c);
                }
                cx = x;
                cy = y;
                sx = x;
                sy = y;
                last_ctrl = 0;
                cmd = rel ? 'l' : 'L';
            } else if (up == 'L') {
                float x, y;
                if (fc_svg_read_num(&p, &x) != 0 || fc_svg_read_num(&p, &y) != 0)
                    break;
                if (rel) {
                    x += cx;
                    y += cy;
                }
                {
                    fc_svg_cmd c = fc_svg_cmd_make(FC_SVG_CMD_LINE);
                    c.a = x;
                    c.b = y;
                    buf.push( &c);
                }
                cx = x;
                cy = y;
                last_ctrl = 0;
            } else if (up == 'H') {
                float x;
                if (fc_svg_read_num(&p, &x) != 0)
                    break;
                if (rel)
                    x += cx;
                {
                    fc_svg_cmd c = fc_svg_cmd_make(FC_SVG_CMD_HLINE);
                    c.a = x;
                    buf.push( &c);
                }
                cx = x;
                last_ctrl = 0;
            } else if (up == 'V') {
                float y;
                if (fc_svg_read_num(&p, &y) != 0)
                    break;
                if (rel)
                    y += cy;
                {
                    fc_svg_cmd c = fc_svg_cmd_make(FC_SVG_CMD_VLINE);
                    c.a = y;
                    buf.push( &c);
                }
                cy = y;
                last_ctrl = 0;
            } else if (up == 'C') {
                float x1, y1, x2, y2, x, y;
                if (fc_svg_read_num(&p, &x1) != 0 || fc_svg_read_num(&p, &y1) != 0 ||
                    fc_svg_read_num(&p, &x2) != 0 || fc_svg_read_num(&p, &y2) != 0 ||
                    fc_svg_read_num(&p, &x) != 0 || fc_svg_read_num(&p, &y) != 0)
                    break;
                if (rel) {
                    x1 += cx; y1 += cy; x2 += cx; y2 += cy; x += cx; y += cy;
                }
                {
                    fc_svg_cmd c = fc_svg_cmd_make(FC_SVG_CMD_CUBIC);
                    c.a = x1; c.b = y1; c.c = x2; c.d = y2; c.e = x; c.f = y;
                    buf.push( &c);
                }
                ctrl_x = x2;
                ctrl_y = y2;
                cx = x;
                cy = y;
                last_ctrl = 1;
            } else if (up == 'S') {
                float x2, y2, x, y, x1, y1;
                if (fc_svg_read_num(&p, &x2) != 0 || fc_svg_read_num(&p, &y2) != 0 ||
                    fc_svg_read_num(&p, &x) != 0 || fc_svg_read_num(&p, &y) != 0)
                    break;
                if (rel) {
                    x2 += cx; y2 += cy; x += cx; y += cy;
                }
                if (last_ctrl == 1) {
                    x1 = 2.0f * cx - ctrl_x;
                    y1 = 2.0f * cy - ctrl_y;
                } else {
                    x1 = cx;
                    y1 = cy;
                }
                {
                    fc_svg_cmd c = fc_svg_cmd_make(FC_SVG_CMD_CUBIC);
                    c.a = x1; c.b = y1; c.c = x2; c.d = y2; c.e = x; c.f = y;
                    buf.push( &c);
                }
                ctrl_x = x2;
                ctrl_y = y2;
                cx = x;
                cy = y;
                last_ctrl = 1;
            } else if (up == 'Q') {
                float x1, y1, x, y;
                if (fc_svg_read_num(&p, &x1) != 0 || fc_svg_read_num(&p, &y1) != 0 ||
                    fc_svg_read_num(&p, &x) != 0 || fc_svg_read_num(&p, &y) != 0)
                    break;
                if (rel) {
                    x1 += cx; y1 += cy; x += cx; y += cy;
                }
                {
                    fc_svg_cmd c = fc_svg_cmd_make(FC_SVG_CMD_QUAD);
                    c.a = x1; c.b = y1; c.c = x; c.d = y;
                    buf.push( &c);
                }
                ctrl_x = x1;
                ctrl_y = y1;
                cx = x;
                cy = y;
                last_ctrl = 2;
            } else if (up == 'T') {
                float x, y, x1, y1;
                if (fc_svg_read_num(&p, &x) != 0 || fc_svg_read_num(&p, &y) != 0)
                    break;
                if (rel) {
                    x += cx;
                    y += cy;
                }
                if (last_ctrl == 2) {
                    x1 = 2.0f * cx - ctrl_x;
                    y1 = 2.0f * cy - ctrl_y;
                } else {
                    x1 = cx;
                    y1 = cy;
                }
                {
                    fc_svg_cmd c = fc_svg_cmd_make(FC_SVG_CMD_QUAD);
                    c.a = x1; c.b = y1; c.c = x; c.d = y;
                    buf.push( &c);
                }
                ctrl_x = x1;
                ctrl_y = y1;
                cx = x;
                cy = y;
                last_ctrl = 2;
            } else if (up == 'A') {
                float rx, ry, rot, large, sweep, x, y;
                if (fc_svg_read_num(&p, &rx) != 0 || fc_svg_read_num(&p, &ry) != 0 ||
                    fc_svg_read_num(&p, &rot) != 0 || fc_svg_read_num(&p, &large) != 0 ||
                    fc_svg_read_num(&p, &sweep) != 0 || fc_svg_read_num(&p, &x) != 0 ||
                    fc_svg_read_num(&p, &y) != 0)
                    break;
                if (rel) {
                    x += cx;
                    y += cy;
                }
                {
                    fc_svg_cmd c = fc_svg_cmd_make(FC_SVG_CMD_ARC);
                    c.a = rx; c.b = ry; c.c = rot;
                    c.flag1 = large != 0.0f ? 1 : 0;
                    c.flag2 = sweep != 0.0f ? 1 : 0;
                    c.e = x;
                    c.f = y;
                    buf.push( &c);
                }
                cx = x;
                cy = y;
                last_ctrl = 0;
            } else if (up == 'Z') {
                fc_svg_cmd c = fc_svg_cmd_make(FC_SVG_CMD_CLOSE);
                buf.push( &c);
                cx = sx;
                cy = sy;
                last_ctrl = 0;
                cmd = '\0';
                continue;
            } else {
                break;
            }
        }
    }
    {
        int n = buf.count;
        *out_list = buf.detach();
        *out_count = n;
    }
    return 0;
}

int fc_svg_parse_points(const char *s, float **out_pts, int *out_count) {
    const char *p = s;
    CPLUS_NULLABLE float *pts = (float *)0;
    int count = 0;
    int cap = 0;
    if (out_pts == (float **)0 || out_count == (int *)0)
        return -1;
    if (s == (const char *)0) {
        *out_pts = (float *)0;
        *out_count = 0;
        return 0;
    }
    pts = (float *)malloc(32u * sizeof(float));
    if (pts == (float *)0)
        return -1;
    cap = 16;
    for (;;) {
        float x, y;
        if (fc_svg_read_num(&p, &x) != 0)
            break;
        if (fc_svg_read_num(&p, &y) != 0)
            break;
        if (count * 2 + 2 > cap) {
            int ncap = cap * 2;
            float *grown = (float *)realloc(pts, (size_t)ncap * 2u * sizeof(float));
            if (grown == (float *)0) {
                free(pts);
                return -1;
            }
            pts = grown;
            cap = ncap;
        }
        pts[count * 2] = x;
        pts[count * 2 + 1] = y;
        count++;
    }
    *out_pts = pts;
    *out_count = count;
    return 0;
}

int fc_svg_parse_transform(const char *s, fc_svg_matrix *out) {
    fc_svg_matrix total = fc_svg_identity();
    const char *p = s;
    if (out == (fc_svg_matrix *)0)
        return -1;
    if (s == (const char *)0) {
        *out = total;
        return 0;
    }
    while (*p != '\0') {
        char name[16];
        size_t ni = 0;
        const char *open;
        const char *close;
        float nums[8];
        int nn = 0;
        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r' || *p == ',')
            p++;
        if (*p == '\0')
            break;
        while (*p != '\0' && *p != '(' && *p != ' ' && ni + 1u < sizeof(name)) {
            name[ni++] = fc_svg_lower_ch(*p);
            p++;
        }
        name[ni] = '\0';
        while (*p == ' ')
            p++;
        if (*p != '(') {
            /* unknown token: stop */
            break;
        }
        open = p;
        close = strchr(open, ')');
        if (close == (const char *)0)
            break;
        {
            const char *q = open + 1;
            while (q < close && nn < 8) {
                float v;
                if (fc_svg_read_num(&q, &v) != 0)
                    break;
                nums[nn++] = v;
            }
        }
        if (strcmp(name, "translate") == 0 && nn >= 1) {
            float tx = nums[0];
            float ty = nn >= 2 ? nums[1] : 0.0f;
            total = fc_svg_matrix_mul(total, fc_svg_translate(tx, ty));
        } else if (strcmp(name, "scale") == 0 && nn >= 1) {
            float sx = nums[0];
            float sy = nn >= 2 ? nums[1] : sx;
            total = fc_svg_matrix_mul(total, fc_svg_scale(sx, sy));
        } else if (strcmp(name, "rotate") == 0 && nn >= 1) {
            if (nn >= 3) {
                fc_svg_matrix t1 = fc_svg_translate(nums[1], nums[2]);
                fc_svg_matrix r = fc_svg_rotate(nums[0]);
                fc_svg_matrix t2 = fc_svg_translate(-nums[1], -nums[2]);
                total = fc_svg_matrix_mul(total, fc_svg_matrix_mul(t1, fc_svg_matrix_mul(r, t2)));
            } else {
                total = fc_svg_matrix_mul(total, fc_svg_rotate(nums[0]));
            }
        } else if (strcmp(name, "skewx") == 0 && nn >= 1) {
            total = fc_svg_matrix_mul(total, fc_svg_skew(nums[0], 0.0f));
        } else if (strcmp(name, "skewy") == 0 && nn >= 1) {
            total = fc_svg_matrix_mul(total, fc_svg_skew(0.0f, nums[0]));
        } else if (strcmp(name, "matrix") == 0 && nn >= 6) {
            fc_svg_matrix m;
            m.a = nums[0]; m.b = nums[1]; m.c = nums[2]; m.d = nums[3];
            m.e = nums[4]; m.f = nums[5];
            total = fc_svg_matrix_mul(total, m);
        }
        p = close + 1;
    }
    *out = total;
    return 0;
}

/* ------------------------------------------------------------------ */
/* styles                                                             */
/* ------------------------------------------------------------------ */

static void fc_svg_style_default(fc_svg_style *st) {
    memset(st, 0, sizeof(*st));
    st->fill.kind = FC_SVG_PAINT_NONE;
    st->stroke.kind = FC_SVG_PAINT_NONE;
    st->fill_opacity = 1.0f;
    st->stroke_width = 1.0f;
    st->stroke_opacity = 1.0f;
    st->opacity = 1.0f;
}

static int fc_svg_find_gradient(const fc_svg_doc *doc, const char *id) {
    int i;
    if (doc == (const fc_svg_doc *)0)
        return -1;
    for (i = 0; i < doc->grad_count; i++) {
        if (strcmp(doc->grads[i].id, id) == 0)
            return i;
    }
    return -1;
}

static void fc_svg_parse_paint(const char *val, const fc_svg_doc *doc, fc_svg_paint *out) {
    out->kind = FC_SVG_PAINT_NONE;
    out->color.r = 0.0f;
    out->color.g = 0.0f;
    out->color.b = 0.0f;
    out->color.a = 1.0f;
    out->grad = -1;
    if (val == (const char *)0)
        return;
    while (*val == ' ' || *val == '\t')
        val++;
    if (strcmp(val, "none") == 0 || strcmp(val, "transparent") == 0 && 0)
        return;
    if (fc_svg_ci_prefix(val, "url(")) {
        const char *hash = strchr(val, '#');
        if (hash != (const char *)0) {
            char id[64];
            size_t n = 0;
            hash++;
            while (*hash != '\0' && *hash != ')' && *hash != ' ' && *hash != '\'' && *hash != '"' && n + 1u < sizeof(id)) {
                id[n++] = *hash++;
            }
            id[n] = '\0';
            {
                int gi = fc_svg_find_gradient(doc, id);
                if (gi >= 0) {
                    out->kind = FC_SVG_PAINT_GRADIENT;
                    out->grad = gi;
                }
            }
        }
        return;
    }
    if (fc_color_parse(val, &out->color) == 0) {
        out->kind = FC_SVG_PAINT_SOLID;
        return;
    }
    {
        /* fc_color_parse needs a bare value; strip trailing spaces */
        char tmp[64];
        size_t n = strlen(val);
        while (n > 0u && (val[n - 1u] == ' ' || val[n - 1u] == ';' || val[n - 1u] == '\t'))
            n--;
        if (n < sizeof(tmp)) {
            memcpy(tmp, val, n);
            tmp[n] = '\0';
            if (fc_color_parse(tmp, &out->color) == 0)
                out->kind = FC_SVG_PAINT_SOLID;
        }
    }
}

static void fc_svg_apply_prop(const char *key, const char *val, fc_svg_style *st, const fc_svg_doc *doc) {
    if (strcmp(key, "fill") == 0) {
        st->fill_set = 1;
        if (strcmp(val, "none") == 0)
            st->fill.kind = FC_SVG_PAINT_NONE;
        else
            fc_svg_parse_paint(val, doc, &st->fill);
    } else if (strcmp(key, "fill-opacity") == 0) {
        st->fill_opacity = fc_svg_attr_float(val, 1.0f);
    } else if (strcmp(key, "stroke") == 0) {
        st->stroke_set = 1;
        if (strcmp(val, "none") == 0)
            st->stroke.kind = FC_SVG_PAINT_NONE;
        else
            fc_svg_parse_paint(val, doc, &st->stroke);
    } else if (strcmp(key, "stroke-width") == 0) {
        st->stroke_width = fc_svg_attr_float(val, 1.0f);
    } else if (strcmp(key, "stroke-opacity") == 0) {
        st->stroke_opacity = fc_svg_attr_float(val, 1.0f);
    } else if (strcmp(key, "opacity") == 0) {
        st->opacity = fc_svg_attr_float(val, 1.0f);
    }
}

static fc_svg_style fc_svg_parse_style(const fc_svg_attr *attrs, int n, const fc_svg_doc *doc) {
    fc_svg_style st;
    const char *style_attr;
    int i;
    fc_svg_style_default(&st);
    style_attr = fc_svg_attr_get(attrs, n, "style");
    if (style_attr != (const char *)0) {
        const char *p = style_attr;
        while (*p != '\0') {
            char key[32];
            char val[128];
            size_t ki = 0, vi = 0;
            while (*p == ' ' || *p == '\t' || *p == ';' || *p == '\n')
                p++;
            if (*p == '\0')
                break;
            {
                size_t klen = 0;
                while (*p != '\0' && *p != ':' && *p != ';' && ki + 1u < sizeof(key)) {
                    char kc = fc_svg_lower_ch(*p++);
                    key[ki] = kc;
                    if (kc != ' ' && kc != '\t')
                        klen = ki + 1u;
                    ki++;
                }
                key[klen] = '\0';
                ki = klen;
            }
            if (*p != ':') {
                while (*p != '\0' && *p != ';')
                    p++;
                continue;
            }
            p++;
            while (*p == ' ' || *p == '\t')
                p++;
            {
                size_t vlen = 0;
                while (*p != '\0' && *p != ';' && vi + 1u < sizeof(val)) {
                    char vc = *p++;
                    val[vi] = vc;
                    if (vc != ' ' && vc != '\t')
                        vlen = vi + 1u;
                    vi++;
                }
                val[vlen] = '\0';
                vi = vlen;
            }
            fc_svg_apply_prop(key, val, &st, doc);
        }
    }
    for (i = 0; i < n; i++) {
        const char *name = attrs[i].name;
        if (strcmp(name, "fill") != 0 && strcmp(name, "fill-opacity") != 0 &&
            strcmp(name, "stroke") != 0 && strcmp(name, "stroke-width") != 0 &&
            strcmp(name, "stroke-opacity") != 0 && strcmp(name, "opacity") != 0)
            continue;
        fc_svg_apply_prop(name, attrs[i].value, &st, doc);
    }
    return st;
}

/* ------------------------------------------------------------------ */
/* element lifetime                                                   */
/* ------------------------------------------------------------------ */

void fc_svg_el_drop(fc_svg_el *el) {
    int i;
    if (el == (fc_svg_el *)0)
        return;
    if (el->text != (char *)0)
        free(el->text);
    if (el->points != (float *)0)
        free(el->points);
    if (el->cmds != (fc_svg_cmd *)0)
        free(el->cmds);
    for (i = 0; i < el->child_count; i++)
        fc_svg_el_drop(&el->children[i]);
    if (el->children != (fc_svg_el *)0)
        free(el->children);
    memset(el, 0, sizeof(*el));
}

int fc_svg_el_add_child(fc_svg_el *parent, const fc_svg_el *child) {
    if (parent == (fc_svg_el *)0 || child == (const fc_svg_el *)0)
        return -1;
    if (parent->child_count == parent->child_cap) {
        int ncap = parent->child_cap == 0 ? 4 : parent->child_cap * 2;
        fc_svg_el *grown = (fc_svg_el *)realloc(parent->children, (size_t)ncap * sizeof(fc_svg_el));
        if (grown == (fc_svg_el *)0)
            return -1;
        parent->children = grown;
        parent->child_cap = ncap;
    }
    parent->children[parent->child_count++] = *child;
    return 0;
}

void fc_svg_el_clone(const fc_svg_el *src, fc_svg_el *dst) {
    int i;
    if (src == (const fc_svg_el *)0 || dst == (fc_svg_el *)0)
        return;
    *dst = *src;
    dst->text = (char *)0;
    dst->points = (float *)0;
    dst->cmds = (fc_svg_cmd *)0;
    dst->children = (fc_svg_el *)0;
    dst->child_count = 0;
    dst->child_cap = 0;
    if (src->text != (char *)0) {
        size_t n = strlen(src->text);
        dst->text = (char *)malloc(n + 1u);
        if (dst->text != (char *)0)
            memcpy(dst->text, src->text, n + 1u);
    }
    if (src->points != (float *)0 && src->point_count > 0) {
        dst->points = (float *)malloc((size_t)src->point_count * 2u * sizeof(float));
        if (dst->points != (float *)0)
            memcpy(dst->points, src->points, (size_t)src->point_count * 2u * sizeof(float));
    }
    if (src->cmds != (fc_svg_cmd *)0 && src->cmd_count > 0) {
        dst->cmds = (fc_svg_cmd *)malloc((size_t)src->cmd_count * sizeof(fc_svg_cmd));
        if (dst->cmds != (fc_svg_cmd *)0)
            memcpy(dst->cmds, src->cmds, (size_t)src->cmd_count * sizeof(fc_svg_cmd));
    }
    for (i = 0; i < src->child_count; i++) {
        fc_svg_el child;
        fc_svg_el_clone(&src->children[i], &child);
        if (fc_svg_el_add_child(dst, &child) != 0)
            fc_svg_el_drop(&child);
    }
}

static void fc_svg_el_init(fc_svg_el *el, int kind) {
    memset(el, 0, sizeof(*el));
    el->kind = kind;
    el->transform = fc_svg_identity();
    el->font_size = 16.0f;
    el->font_weight = 400;
    fc_svg_style_default(&el->style);
}

/* ------------------------------------------------------------------ */
/* defs table                                                         */
/* ------------------------------------------------------------------ */

typedef struct fc_svg_def_entry {
    char id[64];
    fc_svg_el el;
} fc_svg_def_entry;

class SvgDefs {
    fc_svg_def_entry *items;
    int count;
    int cap;

    SvgDefs(void) {
        this->items = (fc_svg_def_entry *)0;
        this->count = 0;
        this->cap = 0;
    }

    CPLUS_NULLABLE fc_svg_el *lookup(const char *id) {
        int i;
        if (id == (const char *)0)
            return (fc_svg_el *)0;
        for (i = 0; i < this->count; i++) {
            if (strcmp(this->items[i].id, id) == 0)
                return &this->items[i].el;
        }
        return (fc_svg_el *)0;
    }

    int put(const char *id, const fc_svg_el *el) {
        if (id == (const char *)0 || el == (const fc_svg_el *)0)
            return -1;
        if (this->lookup(id) != (fc_svg_el *)0)
            return 0;
        if (strlen(id) >= 64u)
            return 0;
        if (this->count == this->cap) {
            int ncap = this->cap == 0 ? 8 : this->cap * 2;
            fc_svg_def_entry *grown = (fc_svg_def_entry *)fc_svg_mem_realloc(this->items, (size_t)ncap * sizeof(fc_svg_def_entry));
            if (grown == (fc_svg_def_entry *)0)
                return -1;
            this->items = grown;
            this->cap = ncap;
        }
        memset(&this->items[this->count], 0, sizeof(fc_svg_def_entry));
        strcpy(this->items[this->count].id, id);
        fc_svg_el_clone(el, &this->items[this->count].el);
        this->count++;
        return 0;
    }

    void drop(void) {
        int i;
        for (i = 0; i < this->count; i++)
            fc_svg_el_drop(&this->items[i].el);
        if (this->items != (fc_svg_def_entry *)0)
            fc_svg_mem_free(this->items);
        this->items = (fc_svg_def_entry *)0;
        this->count = 0;
        this->cap = 0;
    }
};

/* ------------------------------------------------------------------ */
/* forward declarations                                               */
/* ------------------------------------------------------------------ */

static void fc_svg_parse_children(const char *start, const char *end, const fc_svg_doc *doc,
                                  const SvgDefs *defs, fc_svg_el *parent);

static CPLUS_NULLABLE const char *fc_svg_find_matching_close(const char *from, const char *limit, const char *name,
                                              const char **after) {
    size_t nlen = strlen(name);
    const char *p = from;
    int depth = 1;
    while (p < limit && *p != '\0') {
        const char *lt = p;
        while (lt < limit && *lt != '<')
            lt++;
        if (lt >= limit)
            break;
        if (lt + 3 < limit && lt[1] == '!' && lt[2] == '-' && lt[3] == '-') {
            const char *e = strstr(lt + 4, "-->");
            if (e == (const char *)0 || e >= limit)
                break;
            p = e + 3;
            continue;
        }
        if (lt + 8 < limit && lt[1] == '!' && fc_svg_ci_prefix(lt, "<![cdata[")) {
            const char *e = strstr(lt + 9, "]]>");
            if (e == (const char *)0 || e >= limit)
                break;
            p = e + 3;
            continue;
        }
        if (lt + 1 < limit && lt[1] == '/') {
            char name2[32];
            const char *q = lt + 2;
            fc_svg_tag_name_of(q, limit, name2, sizeof(name2));
            {
                const char *gt = fc_svg_tag_end(q, limit);
                if (gt == (const char *)0)
                    break;
                if (strcmp(name2, name) == 0) {
                    depth--;
                    if (depth == 0) {
                        if (after != (const char **)0)
                            *after = gt + 1;
                        return lt;
                    }
                }
                p = gt + 1;
            }
            continue;
        }
        {
            char name2[32];
            const char *gt = fc_svg_tag_end(lt + 1, limit);
            if (gt == (const char *)0)
                break;
            if (fc_svg_tag_name_of(lt + 1, limit, name2, sizeof(name2)) > 0) {
                if (strcmp(name2, name) == 0 && (gt - lt) > 2 && *(gt - 1) != '/')
                    depth++;
            }
            p = gt + 1;
        }
        (void)nlen;
    }
    return (const char *)0;
}

/* ------------------------------------------------------------------ */
/* gradients                                                          */
/* ------------------------------------------------------------------ */

static void fc_svg_grad_add_stop(fc_svg_gradient *g, float offset, fc_color color) {
    if (g->stop_count == g->stop_cap) {
        int ncap = g->stop_cap == 0 ? 4 : g->stop_cap * 2;
        fc_svg_gradient_stop *grown = (fc_svg_gradient_stop *)realloc(g->stops, (size_t)ncap * sizeof(fc_svg_gradient_stop));
        if (grown == (fc_svg_gradient_stop *)0)
            return;
        g->stops = grown;
        g->stop_cap = ncap;
    }
    g->stops[g->stop_count].offset = offset;
    g->stops[g->stop_count].color = color;
    g->stop_count++;
}

static CPLUS_NULLABLE fc_svg_gradient *fc_svg_doc_add_grad(fc_svg_doc *doc) {
    fc_svg_gradient *g;
    if (doc->grad_count == doc->grad_cap) {
        int ncap = doc->grad_cap == 0 ? 4 : doc->grad_cap * 2;
        fc_svg_gradient *grown = (fc_svg_gradient *)realloc(doc->grads, (size_t)ncap * sizeof(fc_svg_gradient));
        if (grown == (fc_svg_gradient *)0)
            return (fc_svg_gradient *)0;
        doc->grads = grown;
        doc->grad_cap = ncap;
    }
    g = &doc->grads[doc->grad_count++];
    memset(g, 0, sizeof(*g));
    return g;
}

static void fc_svg_parse_gradients(const char *content, const char *end, fc_svg_doc *doc) {
    const char *p = content;
    while (p < end && *p != '\0') {
        const char *lt = p;
        const char *gt;
        char tname[32];
        while (lt < end && *lt != '<')
            lt++;
        if (lt >= end)
            break;
        gt = fc_svg_tag_end(lt + 1, end);
        if (gt == (const char *)0)
            break;
        if (lt + 1 < end && lt[1] == '/') {
            p = gt + 1;
            continue;
        }
        if (lt + 1 < end && (lt[1] == '!' || lt[1] == '?')) {
            p = gt + 1;
            continue;
        }
        fc_svg_tag_name_of(lt + 1, end, tname, sizeof(tname));
        if (strcmp(tname, "lineargradient") == 0 || strcmp(tname, "radialgradient") == 0) {
            fc_svg_attr attrs[FC_SVG_MAX_ATTRS];
            int na = fc_svg_parse_attrs(lt + 1, (size_t)(gt - (lt + 1)), attrs, FC_SVG_MAX_ATTRS);
            const char *id = fc_svg_attr_get(attrs, na, "id");
            CPLUS_NULLABLE fc_svg_gradient *g = (fc_svg_gradient *)0;
            const char *close;
            CPLUS_NULLABLE const char *after = (const char *)0;
            if (id != (const char *)0 && strlen(id) < 64u) {
                g = fc_svg_doc_add_grad(doc);
                if (g != (fc_svg_gradient *)0) {
                    strcpy(g->id, id);
                    g->radial = strcmp(tname, "radialgradient") == 0 ? 1 : 0;
                    if (g->radial) {
                        g->cx = 0.5f;
                        g->cy = 0.5f;
                        g->r = 0.5f;
                    } else {
                        g->x1 = 0.0f;
                        g->y1 = 0.0f;
                        g->x2 = 1.0f;
                        g->y2 = 0.0f;
                    }
                    {
                        const char *units = fc_svg_attr_get(attrs, na, "gradientunits");
                        if (units != (const char *)0 && fc_svg_ci_prefix(units, "userspaceonuse"))
                            g->user_space = 1;
                    }
                    if (g->radial) {
                        g->cx = fc_svg_attr_float(fc_svg_attr_get(attrs, na, "cx"), g->cx);
                        g->cy = fc_svg_attr_float(fc_svg_attr_get(attrs, na, "cy"), g->cy);
                        g->r = fc_svg_attr_float(fc_svg_attr_get(attrs, na, "r"), g->r);
                    } else {
                        g->x1 = fc_svg_attr_float(fc_svg_attr_get(attrs, na, "x1"), g->x1);
                        g->y1 = fc_svg_attr_float(fc_svg_attr_get(attrs, na, "y1"), g->y1);
                        g->x2 = fc_svg_attr_float(fc_svg_attr_get(attrs, na, "x2"), g->x2);
                        g->y2 = fc_svg_attr_float(fc_svg_attr_get(attrs, na, "y2"), g->y2);
                    }
                }
                close = fc_svg_find_matching_close(gt + 1, end, tname, &after);
                if (close != (const char *)0 && after != (const char *)0) {
                    const char *q = gt + 1;
                    while (q < close) {
                        const char *slt = q;
                        const char *sgt;
                        char sname[32];
                        while (slt < close && *slt != '<')
                            slt++;
                        if (slt >= close)
                            break;
                        sgt = fc_svg_tag_end(slt + 1, close);
                        if (sgt == (const char *)0)
                            break;
                        if (slt + 1 < close && slt[1] != '/') {
                            fc_svg_tag_name_of(slt + 1, close, sname, sizeof(sname));
                            if (strcmp(sname, "stop") == 0 && g != (fc_svg_gradient *)0) {
                                fc_svg_attr sattrs[FC_SVG_MAX_ATTRS];
                                int sn = fc_svg_parse_attrs(slt + 1, (size_t)(sgt - (slt + 1)), sattrs, FC_SVG_MAX_ATTRS);
                                float offset = fc_svg_attr_float(fc_svg_attr_get(sattrs, sn, "offset"), 0.0f);
                                fc_color col;
                                const char *sc = fc_svg_attr_get(sattrs, sn, "stop-color");
                                const char *so = fc_svg_attr_get(sattrs, sn, "stop-opacity");
                                const char *sstyle = fc_svg_attr_get(sattrs, sn, "style");
                                col.r = 0.0f; col.g = 0.0f; col.b = 0.0f; col.a = 1.0f;
                                if (sstyle != (const char *)0) {
                                    const char *sp = sstyle;
                                    while (*sp != '\0') {
                                        char key[32];
                                        char val[64];
                                        size_t ki = 0, vi = 0;
                                        while (*sp == ' ' || *sp == '\t' || *sp == ';')
                                            sp++;
                                        if (*sp == '\0')
                                            break;
                                        while (*sp != '\0' && *sp != ':' && *sp != ';' && ki + 1u < sizeof(key))
                                            key[ki++] = fc_svg_lower_ch(*sp++);
                                        key[ki] = '\0';
                                        if (*sp != ':') {
                                            while (*sp != '\0' && *sp != ';')
                                                sp++;
                                            continue;
                                        }
                                        sp++;
                                        while (*sp == ' ' || *sp == '\t')
                                            sp++;
                                        while (*sp != '\0' && *sp != ';' && vi + 1u < sizeof(val))
                                            val[vi++] = *sp++;
                                        val[vi] = '\0';
                                        if (strcmp(key, "stop-color") == 0)
                                            sc = val;
                                        else if (strcmp(key, "stop-opacity") == 0)
                                            so = val;
                                    }
                                }
                                if (sc != (const char *)0) {
                                    fc_color parsed;
                                    if (fc_color_parse(sc, &parsed) == 0)
                                        col = parsed;
                                }
                                if (so != (const char *)0)
                                    col.a = fc_svg_attr_float(so, 1.0f);
                                fc_svg_grad_add_stop(g, offset, col);
                            }
                        }
                        q = sgt + 1;
                    }
                }
            }
            if (after != (const char *)0)
                p = after;
            else
                p = gt + 1;
            continue;
        }
        p = gt + 1;
    }
}

/* ------------------------------------------------------------------ */
/* element parsing                                                    */
/* ------------------------------------------------------------------ */

static void fc_svg_parse_inner_children(const char *inner_start, const char *inner_end,
                                        const fc_svg_doc *doc, const SvgDefs *defs,
                                        fc_svg_el *parent) {
    fc_svg_parse_children(inner_start, inner_end, doc, defs, parent);
}

/* Returns 1 when an element was produced, 0 when the tag is not rendered. */
static int fc_svg_parse_element_at(const char *content, const char *limit, const char *tag_start,
                                   const char *tag_end, const fc_svg_doc *doc,
                                   const SvgDefs *defs, fc_svg_el *out,
                                   const char **next_pos) {
    fc_svg_attr attrs[FC_SVG_MAX_ATTRS];
    int na;
    char tname[32];
    int self_closing;
    const char *tag_content = tag_start + 1;
    size_t tag_len = (size_t)(tag_end - tag_content);
    CPLUS_NULLABLE CPLUS_NULLABLE const char *close_ptr = (const char *)0;
    CPLUS_NULLABLE CPLUS_NULLABLE const char *after_close = (const char *)0;
    const char *inner_start;
    const char *inner_end;
    const char *transform_str;
    fc_svg_matrix el_matrix = fc_svg_identity();
    (void)content;
    (void)limit;

    if (tag_len > 0u && tag_content[tag_len - 1u] == '/')
        self_closing = 1;
    else
        self_closing = 0;
    na = fc_svg_parse_attrs(tag_content, tag_len, attrs, FC_SVG_MAX_ATTRS);
    fc_svg_tag_name_of(tag_content, tag_end, tname, sizeof(tname));
    transform_str = fc_svg_attr_get(attrs, na, "transform");
    if (transform_str != (const char *)0)
        fc_svg_parse_transform(transform_str, &el_matrix);

    if (next_pos != (const char **)0)
        *next_pos = tag_end + 1;
    inner_start = tag_end + 1;
    inner_end = tag_end + 1;
    if (!self_closing) {
        close_ptr = fc_svg_find_matching_close(tag_end + 1, limit, tname, &after_close);
        if (close_ptr != (const char *)0) {
            inner_end = close_ptr;
            if (next_pos != (const char **)0 && after_close != (const char *)0)
                *next_pos = after_close;
        }
    }

    if (strcmp(tname, "rect") == 0) {
        fc_svg_el_init(out, FC_SVG_EL_RECT);
        out->x = fc_svg_attr_float(fc_svg_attr_get(attrs, na, "x"), 0.0f);
        out->y = fc_svg_attr_float(fc_svg_attr_get(attrs, na, "y"), 0.0f);
        out->w = fc_svg_attr_float(fc_svg_attr_get(attrs, na, "width"), 0.0f);
        out->h = fc_svg_attr_float(fc_svg_attr_get(attrs, na, "height"), 0.0f);
        out->rx = fc_svg_attr_float(fc_svg_attr_get(attrs, na, "rx"), 0.0f);
        out->ry = fc_svg_attr_float(fc_svg_attr_get(attrs, na, "ry"), 0.0f);
        out->style = fc_svg_parse_style(attrs, na, doc);
        out->transform = el_matrix;
        return 1;
    }
    if (strcmp(tname, "circle") == 0) {
        fc_svg_el_init(out, FC_SVG_EL_CIRCLE);
        out->x = fc_svg_attr_float(fc_svg_attr_get(attrs, na, "cx"), 0.0f);
        out->y = fc_svg_attr_float(fc_svg_attr_get(attrs, na, "cy"), 0.0f);
        out->w = fc_svg_attr_float(fc_svg_attr_get(attrs, na, "r"), 0.0f);
        out->style = fc_svg_parse_style(attrs, na, doc);
        out->transform = el_matrix;
        return 1;
    }
    if (strcmp(tname, "ellipse") == 0) {
        fc_svg_el_init(out, FC_SVG_EL_ELLIPSE);
        out->x = fc_svg_attr_float(fc_svg_attr_get(attrs, na, "cx"), 0.0f);
        out->y = fc_svg_attr_float(fc_svg_attr_get(attrs, na, "cy"), 0.0f);
        out->w = fc_svg_attr_float(fc_svg_attr_get(attrs, na, "rx"), 0.0f);
        out->h = fc_svg_attr_float(fc_svg_attr_get(attrs, na, "ry"), 0.0f);
        out->style = fc_svg_parse_style(attrs, na, doc);
        out->transform = el_matrix;
        return 1;
    }
    if (strcmp(tname, "line") == 0) {
        fc_svg_el_init(out, FC_SVG_EL_LINE);
        out->x = fc_svg_attr_float(fc_svg_attr_get(attrs, na, "x1"), 0.0f);
        out->y = fc_svg_attr_float(fc_svg_attr_get(attrs, na, "y1"), 0.0f);
        out->w = fc_svg_attr_float(fc_svg_attr_get(attrs, na, "x2"), 0.0f);
        out->h = fc_svg_attr_float(fc_svg_attr_get(attrs, na, "y2"), 0.0f);
        out->style = fc_svg_parse_style(attrs, na, doc);
        out->transform = el_matrix;
        return 1;
    }
    if (strcmp(tname, "polyline") == 0 || strcmp(tname, "polygon") == 0) {
        const char *pts = fc_svg_attr_get(attrs, na, "points");
        fc_svg_el_init(out, strcmp(tname, "polygon") == 0 ? FC_SVG_EL_POLYGON : FC_SVG_EL_POLYLINE);
        fc_svg_parse_points(pts, &out->points, &out->point_count);
        out->style = fc_svg_parse_style(attrs, na, doc);
        out->transform = el_matrix;
        return 1;
    }
    if (strcmp(tname, "path") == 0) {
        const char *d = fc_svg_attr_get(attrs, na, "d");
        fc_svg_el_init(out, FC_SVG_EL_PATH);
        fc_svg_parse_path_d(d, &out->cmds, &out->cmd_count);
        out->style = fc_svg_parse_style(attrs, na, doc);
        out->transform = el_matrix;
        return 1;
    }
    if (strcmp(tname, "text") == 0) {
        fc_svg_el_init(out, FC_SVG_EL_TEXT);
        out->x = fc_svg_attr_float(fc_svg_attr_get(attrs, na, "x"), 0.0f);
        out->y = fc_svg_attr_float(fc_svg_attr_get(attrs, na, "y"), 0.0f);
        out->font_size = fc_svg_attr_float(fc_svg_attr_get(attrs, na, "font-size"), 16.0f);
        {
            const char *fw = fc_svg_attr_get(attrs, na, "font-weight");
            if (fw != (const char *)0) {
                if (fc_svg_ci_prefix(fw, "bold"))
                    out->font_weight = 700;
                else {
                    float w = fc_svg_attr_float(fw, 400.0f);
                    if (!(w >= 1.0f && w <= 1000.0f))
                        w = 400.0f;
                    out->font_weight = (int)w;
                }
            }
        }
        out->style = fc_svg_parse_style(attrs, na, doc);
        out->transform = el_matrix;
        if (!self_closing && close_ptr != (const char *)0) {
            char tmp[512];
            fc_svg_trim_copy(inner_start, inner_end, tmp, sizeof(tmp));
            {
                size_t n = strlen(tmp);
                out->text = (char *)malloc(n + 1u);
                if (out->text != (char *)0)
                    memcpy(out->text, tmp, n + 1u);
            }
        }
        return 1;
    }
    if (strcmp(tname, "g") == 0 || strcmp(tname, "a") == 0 || strcmp(tname, "symbol") == 0 ||
        strcmp(tname, "svg") == 0) {
        fc_svg_el_init(out, FC_SVG_EL_GROUP);
        out->style = fc_svg_parse_style(attrs, na, doc);
        out->transform = el_matrix;
        if (!self_closing && close_ptr != (const char *)0)
            fc_svg_parse_inner_children(inner_start, inner_end, doc, defs, out);
        {
            int ci;
            for (ci = 0; ci < out->child_count; ci++) {
                fc_svg_el *ch = &out->children[ci];
                if (!ch->style.fill_set) {
                    ch->style.fill = out->style.fill;
                    ch->style.fill_opacity = out->style.fill_opacity;
                }
                if (!ch->style.stroke_set) {
                    ch->style.stroke = out->style.stroke;
                    ch->style.stroke_width = out->style.stroke_width;
                    ch->style.stroke_opacity = out->style.stroke_opacity;
                }
            }
        }
        return 1;
    }
    if (strcmp(tname, "use") == 0) {
        const char *href = fc_svg_attr_get(attrs, na, "href");
        if (href == (const char *)0)
            href = fc_svg_attr_get(attrs, na, "xlink:href");
        if (href != (const char *)0) {
            const char *id = href;
            if (*id == '#')
                id++;
            {
                fc_svg_el *ref = defs->lookup( id);
                if (ref != (fc_svg_el *)0) {
                    float ux = fc_svg_attr_float(fc_svg_attr_get(attrs, na, "x"), 0.0f);
                    float uy = fc_svg_attr_float(fc_svg_attr_get(attrs, na, "y"), 0.0f);
                    fc_svg_el_init(out, FC_SVG_EL_GROUP);
                    out->transform = fc_svg_matrix_mul(el_matrix, fc_svg_translate(ux, uy));
                    {
                        fc_svg_el *cl = (fc_svg_el *)malloc(sizeof(fc_svg_el));
                        if (cl != (fc_svg_el *)0) {
                            fc_svg_el_clone(ref, cl);
                            fc_svg_el_add_child(out, cl);
                            memset(cl, 0, sizeof(*cl));
                            free(cl);
                        }
                    }
                    return 1;
                }
            }
        }
        return 0;
    }
    if (strcmp(tname, "image") == 0) {
        fc_svg_el_init(out, FC_SVG_EL_RECT);
        out->x = fc_svg_attr_float(fc_svg_attr_get(attrs, na, "x"), 0.0f);
        out->y = fc_svg_attr_float(fc_svg_attr_get(attrs, na, "y"), 0.0f);
        out->w = fc_svg_attr_float(fc_svg_attr_get(attrs, na, "width"), 0.0f);
        out->h = fc_svg_attr_float(fc_svg_attr_get(attrs, na, "height"), 0.0f);
        out->style = fc_svg_parse_style(attrs, na, doc);
        out->transform = el_matrix;
        return 1;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* children scanning                                                  */
/* ------------------------------------------------------------------ */

static void fc_svg_parse_children(const char *start, const char *end, const fc_svg_doc *doc,
                                  const SvgDefs *defs, fc_svg_el *parent) {
    const char *p = start;
    while (p < end && *p != '\0') {
        const char *lt = p;
        const char *gt;
        char tname[32];
        while (lt < end && *lt != '<')
            lt++;
        if (lt >= end)
            break;
        if (lt + 3 < end && lt[1] == '!' && lt[2] == '-' && lt[3] == '-') {
            const char *e = strstr(lt + 4, "-->");
            if (e == (const char *)0 || e >= end)
                break;
            p = e + 3;
            continue;
        }
        if (lt + 1 < end && lt[1] == '!' && lt + 8 < end && fc_svg_ci_prefix(lt, "<![cdata[")) {
            const char *e = strstr(lt + 9, "]]>");
            if (e == (const char *)0 || e >= end)
                break;
            p = e + 3;
            continue;
        }
        gt = fc_svg_tag_end(lt + 1, end);
        if (gt == (const char *)0)
            break;
        if (lt + 1 < end && (lt[1] == '/' || lt[1] == '!' || lt[1] == '?')) {
            p = gt + 1;
            continue;
        }
        fc_svg_tag_name_of(lt + 1, end, tname, sizeof(tname));
        if (strcmp(tname, "style") == 0 || strcmp(tname, "metadata") == 0 ||
            strcmp(tname, "title") == 0 || strcmp(tname, "desc") == 0 ||
            strcmp(tname, "lineargradient") == 0 || strcmp(tname, "radialgradient") == 0 ||
            strcmp(tname, "clippath") == 0 || strcmp(tname, "filter") == 0 ||
            strcmp(tname, "defs") == 0 || strcmp(tname, "view") == 0 ||
            strcmp(tname, "animate") == 0 || strcmp(tname, "stop") == 0 ||
            strcmp(tname, "feturbulence") == 0 || strcmp(tname, "femergenode") == 0) {
            CPLUS_NULLABLE const char *close = (const char *)0;
            CPLUS_NULLABLE const char *after = (const char *)0;
            if (tname[0] == 's' && strcmp(tname, "stop") == 0) {
                p = gt + 1;
                continue;
            }
            if (!((gt - lt) > 2 && *(gt - 1) == '/'))
                close = fc_svg_find_matching_close(gt + 1, end, tname, &after);
            if (close != (const char *)0 && after != (const char *)0)
                p = after;
            else
                p = gt + 1;
            continue;
        }
        {
            fc_svg_el el;
            CPLUS_NULLABLE const char *next = (const char *)0;
            memset(&el, 0, sizeof(el));
            if (fc_svg_parse_element_at(start, end, lt, gt, doc, defs, &el, &next) != 0) {
                if (fc_svg_el_add_child(parent, &el) != 0)
                    fc_svg_el_drop(&el);
                else
                    memset(&el, 0, sizeof(el));
                if (next != (const char *)0 && next > p)
                    p = next;
                else
                    p = gt + 1;
            } else {
                CPLUS_NULLABLE const char *close = (const char *)0;
                CPLUS_NULLABLE const char *after = (const char *)0;
                if (!((gt - lt) > 2 && *(gt - 1) == '/'))
                    close = fc_svg_find_matching_close(gt + 1, end, tname, &after);
                if (close != (const char *)0 && after != (const char *)0)
                    p = after;
                else
                    p = gt + 1;
            }
        }
    }
    (void)start;
}

/* ------------------------------------------------------------------ */
/* defs collection                                                    */
/* ------------------------------------------------------------------ */

static void fc_svg_collect_defs(const char *content, const char *end, const fc_svg_doc *doc,
                                SvgDefs *defs) {
    const char *p = content;
    int round;
    /* Pass 1: collect ids of non-<use> elements. */
    while (p < end && *p != '\0') {
        const char *lt = p;
        const char *gt;
        char tname[32];
        while (lt < end && *lt != '<')
            lt++;
        if (lt >= end)
            break;
        if (lt + 3 < end && lt[1] == '!' && lt[2] == '-' && lt[3] == '-') {
            const char *e = strstr(lt + 4, "-->");
            if (e == (const char *)0 || e >= end)
                break;
            p = e + 3;
            continue;
        }
        gt = fc_svg_tag_end(lt + 1, end);
        if (gt == (const char *)0)
            break;
        if (lt + 1 < end && (lt[1] == '/' || lt[1] == '!' || lt[1] == '?')) {
            p = gt + 1;
            continue;
        }
        fc_svg_tag_name_of(lt + 1, end, tname, sizeof(tname));
        if (strcmp(tname, "style") == 0 || strcmp(tname, "metadata") == 0 ||
            strcmp(tname, "lineargradient") == 0 || strcmp(tname, "radialgradient") == 0 ||
            strcmp(tname, "clippath") == 0 || strcmp(tname, "filter") == 0) {
            CPLUS_NULLABLE const char *close = (const char *)0;
            CPLUS_NULLABLE const char *after = (const char *)0;
            if (!((gt - lt) > 2 && *(gt - 1) == '/'))
                close = fc_svg_find_matching_close(gt + 1, end, tname, &after);
            if (close != (const char *)0 && after != (const char *)0)
                p = after;
            else
                p = gt + 1;
            continue;
        }
        if (strcmp(tname, "use") != 0) {
            fc_svg_attr attrs[FC_SVG_MAX_ATTRS];
            int na;
            na = fc_svg_parse_attrs(lt + 1, (size_t)(gt - (lt + 1)), attrs, FC_SVG_MAX_ATTRS);
            {
                const char *id = fc_svg_attr_get(attrs, na, "id");
                if (id != (const char *)0 && defs->lookup( id) == (fc_svg_el *)0) {
                    fc_svg_el el;
                    CPLUS_NULLABLE const char *next = (const char *)0;
                    memset(&el, 0, sizeof(el));
                    if (fc_svg_parse_element_at(content, end, lt, gt, doc, defs, &el, &next) != 0) {
                        defs->put( id, &el);
                        fc_svg_el_drop(&el);
                    }
                }
            }
        }
        p = gt + 1;
    }
    /* Passes 2+: resolve <use id="..."> definitions. */
    for (round = 0; round < 4; round++) {
        int before = defs->count;
        p = content;
        while (p < end && *p != '\0') {
            const char *lt = p;
            const char *gt;
            char tname[32];
            while (lt < end && *lt != '<')
                lt++;
            if (lt >= end)
                break;
            if (lt + 3 < end && lt[1] == '!' && lt[2] == '-' && lt[3] == '-') {
                const char *e = strstr(lt + 4, "-->");
                if (e == (const char *)0 || e >= end)
                    break;
                p = e + 3;
                continue;
            }
            gt = fc_svg_tag_end(lt + 1, end);
            if (gt == (const char *)0)
                break;
            if (lt + 1 < end && (lt[1] == '/' || lt[1] == '!' || lt[1] == '?')) {
                p = gt + 1;
                continue;
            }
            fc_svg_tag_name_of(lt + 1, end, tname, sizeof(tname));
            if (strcmp(tname, "use") == 0) {
                fc_svg_attr attrs[FC_SVG_MAX_ATTRS];
                int na;
                na = fc_svg_parse_attrs(lt + 1, (size_t)(gt - (lt + 1)), attrs, FC_SVG_MAX_ATTRS);
                {
                    const char *id = fc_svg_attr_get(attrs, na, "id");
                    if (id != (const char *)0 && defs->lookup( id) == (fc_svg_el *)0) {
                        fc_svg_el el;
                        CPLUS_NULLABLE const char *next = (const char *)0;
                        memset(&el, 0, sizeof(el));
                        if (fc_svg_parse_element_at(content, end, lt, gt, doc, defs, &el, &next) != 0) {
                            defs->put( id, &el);
                            fc_svg_el_drop(&el);
                        }
                    }
                }
            }
            p = gt + 1;
        }
        if (defs->count == before)
            break;
    }
}

/* ------------------------------------------------------------------ */
/* public parse / drop / size                                         */
/* ------------------------------------------------------------------ */

static CPLUS_NULLABLE const char *fc_svg_find_ci(const char *hay, const char *needle) {
    size_t nlen = strlen(needle);
    const char *p;
    if (nlen == 0u)
        return hay;
    for (p = hay; *p != '\0'; p++) {
        if (fc_svg_ci_ncmp(p, needle, nlen) == 0)
            return p;
    }
    return (const char *)0;
}

static void fc_svg_doc_free_internal(fc_svg_doc *doc) {
    int i;
    if (doc == (fc_svg_doc *)0)
        return;
    for (i = 0; i < doc->child_count; i++)
        fc_svg_el_drop(&doc->children[i]);
    if (doc->children != (fc_svg_el *)0)
        free(doc->children);
    for (i = 0; i < doc->grad_count; i++) {
        if (doc->grads[i].stops != (fc_svg_gradient_stop *)0)
            free(doc->grads[i].stops);
    }
    if (doc->grads != (fc_svg_gradient *)0)
        free(doc->grads);
    free(doc);
}

void fc_svg_drop(fc_svg_doc *doc) {
    fc_svg_doc_free_internal(doc);
}

fc_svg_doc *fc_svg_parse(const char *xml, uint32_t len) {
    char *buf;
    fc_svg_doc *doc;
    const char *svg_start;
    const char *svg_gt;
    const char *content_start;
    const char *content_end;
    const char *close_svg;
    fc_svg_attr attrs[FC_SVG_MAX_ATTRS];
    int na = 0;
    SvgDefs defs;

    if (xml == (const char *)0 || len == 0u)
        return (fc_svg_doc *)0;
    buf = (char *)cplus_alloc_array((size_t)len + 1u, 1u);
    if (buf == (char *)0)
        return (fc_svg_doc *)0;
    memcpy(buf, xml, len);
    buf[len] = '\0';
    svg_start = fc_svg_find_ci(buf, "<svg");
    if (svg_start == (const char *)0) {
        cplus_release(buf);
        return (fc_svg_doc *)0;
    }
    svg_gt = fc_svg_tag_end(svg_start + 1, strchr(buf, '\0'));
    if (svg_gt == (const char *)0) {
        cplus_release(buf);
        return (fc_svg_doc *)0;
    }
    doc = (fc_svg_doc *)calloc(1u, sizeof(fc_svg_doc));
    if (doc == (fc_svg_doc *)0) {
        cplus_release(buf);
        return (fc_svg_doc *)0;
    }
    doc->width = 300.0f;
    doc->height = 150.0f;
    na = fc_svg_parse_attrs(svg_start + 1, (size_t)(svg_gt - (svg_start + 1)), attrs, FC_SVG_MAX_ATTRS);
    doc->width = fc_svg_attr_float(fc_svg_attr_get(attrs, na, "width"), 300.0f);
    doc->height = fc_svg_attr_float(fc_svg_attr_get(attrs, na, "height"), 150.0f);
    {
        const char *vb = fc_svg_attr_get(attrs, na, "viewbox");
        if (vb != (const char *)0) {
            float nums[4];
            const char *q = vb;
            int nn = 0;
            while (nn < 4 && fc_svg_read_num(&q, &nums[nn]) == 0)
                nn++;
            if (nn == 4) {
                doc->has_viewbox = 1;
                doc->vb_x = nums[0];
                doc->vb_y = nums[1];
                doc->vb_w = nums[2];
                doc->vb_h = nums[3];
            }
        }
    }
    content_start = svg_gt + 1;
    close_svg = fc_svg_find_ci(content_start, "</svg>");
    if (close_svg == (const char *)0)
        content_end = strchr(buf, '\0');
    else
        content_end = close_svg;

    memset(&defs, 0, sizeof(defs));
    fc_svg_parse_gradients(content_start, content_end, doc);
    fc_svg_collect_defs(content_start, content_end, doc, &defs);
    {
        fc_svg_el root;
        fc_svg_el_init(&root, FC_SVG_EL_GROUP);
        fc_svg_parse_children(content_start, content_end, doc, &defs, &root);
        doc->children = root.children;
        doc->child_count = root.child_count;
        doc->child_cap = root.child_cap;
        root.children = (fc_svg_el *)0;
        root.child_count = 0;
        root.child_cap = 0;
    }
    defs.drop();
    cplus_release(buf);
    return doc;
}

int fc_svg_size(const fc_svg_doc *doc, float *out_w, float *out_h) {
    if (doc == (const fc_svg_doc *)0)
        return -1;
    if (out_w != (float *)0)
        *out_w = doc->width;
    if (out_h != (float *)0)
        *out_h = doc->height;
    return 0;
}
