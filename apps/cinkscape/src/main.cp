/*
 * cinkscape — a vector graphics editor and SVG rasteriser in Modern C+.
 *
 *   cinkscape render <in.svg> -o <out.png> [--width N] [--height N] [--scale S]
 *                             [--bg #rrggbb|none] [--supersample N]
 *   cinkscape info <in.svg> [--json]
 *   cinkscape export <in.svg> -o <out.svg>
 *   cinkscape edit <in.svg> -o <out.svg> --op "..." [--op "..."]
 *   cinkscape bench <in.svg> [--iters N] [--width N] [--height N]
 *   cinkscape gui [doc.svg] [--script file] [--screenshot out.png --frames N]
 *   cinkscape --selftest | --version | --help
 *
 * The SVG reader, software rasteriser, PNG writer, editor core and SDL3 GUI
 * share one document model, so a file edited in the window is saved as SVG
 * and exported as PNG by exactly the code the CLI runs.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include <time.h>
#include "cplus/cplus.h"
#include "svg.hp"
#include "geometry.hp"
#include "raster.hp"
#include "edit.hp"
#ifndef CINK_NO_GUI
#include "gui.hp"
#endif
static int apply_op(Editor *e, const char *op);
#include "selftest.hp"

#define CINK_VERSION "1.0.0"

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

static void print_help(void) {
    printf(
        "cinkscape %s — vector editor & SVG rasteriser (Modern C+, SDL3 GUI)\n"
        "\n"
        "USAGE\n"
        "  cinkscape <command> [options]\n"
        "\n"
        "COMMANDS\n"
        "  render <in.svg> -o <out.png>   Rasterise an SVG to PNG (software renderer)\n"
        "      --width N --height N       Output size in pixels (keeps aspect if one given)\n"
        "      --scale S                  Output scale relative to the viewBox\n"
        "      --bg #rrggbb|none          Background colour (default: transparent)\n"
        "      --supersample N            Anti-aliasing factor 1..4 (default 2)\n"
        "  info <in.svg> [--json]         Print size, viewBox and the shape list\n"
        "  export <in.svg> -o <out.svg>   Parse and write normalised SVG\n"
        "  edit <in.svg> -o <out.svg>     Apply --op operations (repeatable) and save\n"
        "      --op-file <file>           Read one op per line ('#' comments ignored)\n"
        "  bench <in.svg> [--iters N]     Time parse / rasterise / PNG encode\n"
        "  gui [doc.svg]                  Open the SDL3 vector editor window\n"
        "      --script <file>            Replay scripted input events (e2e tests)\n"
        "      --screenshot <out.png>     Save a screenshot after --frames N frames\n"
        "      --frames N                 Frames to run before quitting (with --screenshot)\n"
        "      --width N --height N       Window size\n"
        "  --selftest                     Run built-in self tests\n"
        "  --version                      Print version\n"
        "  --help                         Print this help\n"
        "\n"
        "EDIT OPS (cinkscape edit --op \"...\")\n"
        "  add-rect x y w h | add-circle cx cy r | add-ellipse cx cy rx ry\n"
        "  add-line x1 y1 x2 y2 | add-text x y \"text\" [size=N] | add-path \"d\"\n"
        "  select <index> | select-none | delete | z-raise | z-lower | name <text>\n"
        "  move dx dy | move-raw dx dy | scale sx sy [ox oy]\n"
        "  set-fill #hex|none | set-stroke #hex|none | set-width W | set-opacity O\n"
        "  set-fill-opacity O | set-stroke-opacity O | bake\n"
        "  node-move i dx dy | handle-move i in|out x y | node-add pos x y\n"
        "  node-split i t | node-delete i | close-path | open-path\n"
        "  snap on|off | grid N | guides on|off | undo | redo | clear\n"
        "  Any add-* accepts style tokens: fill=#hex stroke=#hex sw=N opacity=O\n"
        "  radius=N (rect corners).\n",
        CINK_VERSION);
}

static int fail(const char *msg) {
    fprintf(stderr, "cinkscape: %s\n", msg);
    return 1;
}

static int parse_ll(const char *s, long *out) {
    CPLUS_NULLABLE char *end = NULL;
    long v = strtol(s, &end, 10);
    if (end == s || end == NULL || *end != '\0') return 0;
    *out = v;
    return 1;
}

static int parse_dd(const char *s, double *out) {
    CPLUS_NULLABLE char *end = NULL;
    double v = strtod(s, &end);
    if (end == s || end == NULL || (*end != '\0' && !isspace((unsigned char)*end))) return 0;
    *out = v;
    return 1;
}

static void default_size(const Doc *d, double *w, double *h) {
    *w = d->has_vb ? d->vb_w : d->width;
    *h = d->has_vb ? d->vb_h : d->height;
    if (*w <= 0) *w = 800;
    if (*h <= 0) *h = 600;
}

/* Build the document->pixel view for rendering: fit the viewBox (or the
 * requested width/height) into the output image, centred. */
static Mat render_view(const Doc *d, int w, int h) {
    double sx = (double)w / d->vb_w;
    double sy = (double)h / d->vb_h;
    double s = sx < sy ? sx : sy;
    if (s <= 0) s = 1.0;
    double ox = ((double)w - d->vb_w * s) / 2.0 - d->vb_x * s;
    double oy = ((double)h - d->vb_h * s) / 2.0 - d->vb_y * s;
    Mat m = {s, 0, 0, s, ox, oy};
    return m;
}

/* ---- render command ---------------------------------------------------- */
static int cmd_render(int argc, char **argv) {
    CPLUS_NULLABLE const char *in = NULL;
    CPLUS_NULLABLE const char *out = NULL;
    const char *bg_s = "none";
    long want_w = 0, want_h = 0, ss = 2;
    double scale = 0;
    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) out = argv[++i];
        else if (strcmp(argv[i], "--width") == 0 && i + 1 < argc) { if (!parse_ll(argv[++i], &want_w)) return fail("bad --width"); }
        else if (strcmp(argv[i], "--height") == 0 && i + 1 < argc) { if (!parse_ll(argv[++i], &want_h)) return fail("bad --height"); }
        else if (strcmp(argv[i], "--scale") == 0 && i + 1 < argc) { if (!parse_dd(argv[++i], &scale)) return fail("bad --scale"); }
        else if (strcmp(argv[i], "--bg") == 0 && i + 1 < argc) bg_s = argv[++i];
        else if (strcmp(argv[i], "--supersample") == 0 && i + 1 < argc) { if (!parse_ll(argv[++i], &ss)) return fail("bad --supersample"); }
        else if (argv[i][0] == '-') return fail("unknown render option");
        else if (in == NULL) in = argv[i];
        else return fail("unexpected argument");
    }
    if (in == NULL || out == NULL) return fail("render needs <in.svg> and -o <out.png>");
    if (ss < 1 || ss > 4) return fail("--supersample must be 1..4");
    unsigned char bg[4] = {0, 0, 0, 0};
    if (strcmp(bg_s, "none") != 0 && strcmp(bg_s, "transparent") != 0) {
        if (strcmp(bg_s, "white") == 0) bg_s = "#ffffff";
        double r, g, b;
        if (!color_parse(bg_s, &r, &g, &b)) return fail("bad --bg colour");
        bg[0] = (unsigned char)r; bg[1] = (unsigned char)g; bg[2] = (unsigned char)b; bg[3] = 255;
    }
    CPLUS_NULLABLE Doc *d = doc_new();
    if (d == NULL) return fail("out of memory");
    char err[200];
    if (!doc_load_file(d, in, err, sizeof err)) {
        fprintf(stderr, "cinkscape: %s\n", err);
        free(d);
        return 1;
    }
    double base_w, base_h;
    default_size(d, &base_w, &base_h);
    double w = 0, h = 0;
    if (scale > 0) { w = base_w * scale; h = base_h * scale; }
    if (want_w > 0 && want_h > 0) { w = (double)want_w; h = (double)want_h; }
    else if (want_w > 0) { w = (double)want_w; h = base_h * w / base_w; }
    else if (want_h > 0) { h = (double)want_h; w = base_w * h / base_h; }
    if (w <= 0 || h <= 0) { w = base_w; h = base_h; }
    int iw = (int)(w + 0.5), ih = (int)(h + 0.5);
    if (iw < 1) iw = 1;
    if (ih < 1) ih = 1;
    if (iw > 8192 || ih > 8192) { free(d); return fail("output size too large (max 8192)"); }
    Mat view;
    if (want_w > 0 && want_h > 0) {
        /* explicit width and height: stretch the viewBox to fill exactly */
        double sx = (double)iw / d->vb_w, sy = (double)ih / d->vb_h;
        view.a = sx; view.b = 0; view.c = 0; view.d = sy;
        view.e = -d->vb_x * sx; view.f = -d->vb_y * sy;
    } else {
        view = render_view(d, iw, ih);
    }
    Image im;
    if (!render_doc(d, iw, ih, &view, (int)ss, bg, &im)) {
        free(d);
        return fail("render failed");
    }
    int ok = png_write(out, im.px, im.w, im.h);
    img_free(&im);
    if (!ok) {
        free(d);
        return fail("cannot write PNG");
    }
    printf("rendered %dx%d shapes=%d -> %s\n", iw, ih, d->n, out);
    free(d);
    return 0;
}

/* ---- info command ------------------------------------------------------ */
static const char *kind_name(int k) { return shape_kind_name(k); }

static int cmd_info(int argc, char **argv) {
    CPLUS_NULLABLE const char *in = NULL;
    int json = 0;
    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "--json") == 0) json = 1;
        else if (argv[i][0] == '-') return fail("unknown info option");
        else if (in == NULL) in = argv[i];
        else return fail("unexpected argument");
    }
    if (in == NULL) return fail("info needs <in.svg>");
    CPLUS_NULLABLE Doc *d = doc_new();
    if (d == NULL) return fail("out of memory");
    char err[200];
    if (!doc_load_file(d, in, err, sizeof err)) {
        fprintf(stderr, "cinkscape: %s\n", err);
        free(d);
        return 1;
    }
    char hx[16];
    if (json) {
        printf("{\"width\":%g,\"height\":%g,\"viewBox\":[%g,%g,%g,%g],\"shapes\":%d,\"items\":[",
               d->width, d->height, d->vb_x, d->vb_y, d->vb_w, d->vb_h, d->n);
        for (int i = 0; i < d->n; i++) {
            const Shape *s = &d->shapes[i];
            Box b;
            int has = shape_bbox(s, &b);
            char nm[64];
            if (s->name[0] != '\0') snprintf(nm, sizeof nm, "%s", s->name);
            else shape_default_name(s, i, nm, sizeof nm);
            printf("%s{\"index\":%d,\"kind\":\"%s\",\"id\":\"%s\",\"bbox\":[%g,%g,%g,%g],\"fill\":",
                   i ? "," : "", i, kind_name(s->kind), nm,
                   has ? b.x0 : 0.0, has ? b.y0 : 0.0, has ? b.x1 : 0.0, has ? b.y1 : 0.0);
            if (s->has_fill) { hex_color(hx, sizeof hx, s->fr, s->fg, s->fb); printf("\"%s\"", hx); }
            else printf("null");
            printf(",\"stroke\":");
            if (s->has_stroke) { hex_color(hx, sizeof hx, s->sr, s->sg, s->sb); printf("\"%s\",\"strokeWidth\":%g", hx, s->stroke_width); }
            else printf("null,\"strokeWidth\":0");
            printf(",\"opacity\":%g,\"nodes\":%d}", s->opacity, s->n_nodes);
        }
        printf("]}\n");
    } else {
        printf("cinkscape info: %s\n", in);
        printf("  size %.4g x %.4g  viewBox=\"%g %g %g %g\"  shapes=%d\n", d->width, d->height,
               d->vb_x, d->vb_y, d->vb_w, d->vb_h, d->n);
        for (int i = 0; i < d->n; i++) {
            const Shape *s = &d->shapes[i];
            Box b;
            int has = shape_bbox(s, &b);
            char nm[64];
            if (s->name[0] != '\0') snprintf(nm, sizeof nm, "%s", s->name);
            else shape_default_name(s, i, nm, sizeof nm);
            printf("  [%d] %-7s id=%s bbox=(%g,%g)-(%g,%g) fill=", i, kind_name(s->kind), nm,
                   has ? b.x0 : 0.0, has ? b.y0 : 0.0, has ? b.x1 : 0.0, has ? b.y1 : 0.0);
            if (s->has_fill) { hex_color(hx, sizeof hx, s->fr, s->fg, s->fb); printf("%s", hx); }
            else printf("none");
            printf(" stroke=");
            if (s->has_stroke) { hex_color(hx, sizeof hx, s->sr, s->sg, s->sb); printf("%s/%g", hx, s->stroke_width); }
            else printf("none");
            if (s->kind == SK_TEXT) printf(" text=\"%s\"", s->text);
            if (s->kind == SK_PATH) printf(" nodes=%d", s->n_nodes);
            printf("\n");
        }
    }
    free(d);
    return 0;
}

/* ---- export command ---------------------------------------------------- */
static int cmd_export(int argc, char **argv) {
    CPLUS_NULLABLE const char *in = NULL;
    CPLUS_NULLABLE const char *out = NULL;
    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) out = argv[++i];
        else if (argv[i][0] == '-') return fail("unknown export option");
        else if (in == NULL) in = argv[i];
        else return fail("unexpected argument");
    }
    if (in == NULL || out == NULL) return fail("export needs <in.svg> and -o <out.svg>");
    CPLUS_NULLABLE Doc *d = doc_new();
    if (d == NULL) return fail("out of memory");
    char err[200];
    if (!doc_load_file(d, in, err, sizeof err)) {
        fprintf(stderr, "cinkscape: %s\n", err);
        free(d);
        return 1;
    }
    int ok = doc_save_file(d, out);
    if (ok) printf("exported shapes=%d -> %s\n", d->n, out);
    free(d);
    if (!ok) return fail("cannot write SVG");
    return 0;
}

/* ---- edit command ------------------------------------------------------ */
static int split_args(char *buf, char **argv, int max) {
    int n = 0;
    char *p = buf;
    while (*p != '\0' && n < max) {
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '\0') break;
        if (*p == '"') {
            p++;
            argv[n++] = p;
            while (*p != '\0' && *p != '"') p++;
            if (*p == '"') { *p = '\0'; p++; }
        } else {
            argv[n++] = p;
            while (*p != '\0' && *p != ' ' && *p != '\t') p++;
            if (*p != '\0') { *p = '\0'; p++; }
        }
    }
    return n;
}

/* Apply key=value style tokens to a shape. */
static int shape_apply_kv(Shape *s, char **toks, int ntoks) {
    for (int i = 0; i < ntoks; i++) {
        CPLUS_NULLABLE char *eq = strchr(toks[i], '=');
        if (eq == NULL) return 0;
        *eq = '\0';
        const char *k = toks[i];
        const char *v = eq + 1;
        if (strcmp(k, "fill") == 0) {
            if (strcmp(v, "none") == 0) { s->has_fill = 0; continue; }
            double r, g, b;
            if (!color_parse(v, &r, &g, &b)) return 0;
            s->has_fill = 1; s->fr = r; s->fg = g; s->fb = b;
        } else if (strcmp(k, "stroke") == 0) {
            if (strcmp(v, "none") == 0) { s->has_stroke = 0; continue; }
            double r, g, b;
            if (!color_parse(v, &r, &g, &b)) return 0;
            s->has_stroke = 1; s->sr = r; s->sg = g; s->sb = b;
        } else if (strcmp(k, "sw") == 0) {
            double d;
            if (!parse_dd(v, &d) || d < 0) return 0;
            s->stroke_width = d;
        } else if (strcmp(k, "opacity") == 0) {
            double d;
            if (!parse_dd(v, &d)) return 0;
            s->opacity = clamp01(d);
        } else if (strcmp(k, "size") == 0) {
            double d;
            if (!parse_dd(v, &d) || d <= 0) return 0;
            s->font_size = d;
        } else if (strcmp(k, "radius") == 0) {
            double d;
            if (!parse_dd(v, &d) || d < 0) return 0;
            s->rx = d; s->ry = d;
        } else if (strcmp(k, "name") == 0) {
            snprintf(s->name, sizeof s->name, "%s", v);
        } else {
            return 0;
        }
    }
    return 1;
}

static int apply_op(Editor *e, const char *op) {
    char buf[2048];
    snprintf(buf, sizeof buf, "%s", op);
    char *tok[48];
    int n = split_args(buf, tok, 48);
    if (n == 0) return 1;
    const char *cmd = tok[0];
    Doc *d = e->doc;
    CPLUS_NULLABLE Shape *sel = (e->sel >= 0 && e->sel < d->n) ? &d->shapes[e->sel] : NULL;
    char errmsg[128];
    if (strcmp(cmd, "snap") == 0 || strcmp(cmd, "grid") == 0 || strcmp(cmd, "guides") == 0) {
        if (n < 2) { snprintf(errmsg, sizeof errmsg, "%s needs a value", cmd); editor_set_msg(e, errmsg); return 0; }
        if (strcmp(cmd, "grid") == 0) {
            double v;
            if (!parse_dd(tok[1], &v) || v < 0) { editor_set_msg(e, "bad grid value"); return 0; }
            e->grid = v;
        } else if (strcmp(cmd, "snap") == 0) {
            e->snap = strcmp(tok[1], "on") == 0 ? 1 : 0;
        } else {
            e->snap_guides = strcmp(tok[1], "on") == 0 ? 1 : 0;
        }
        return 1;
    }
    if (strcmp(cmd, "undo") == 0) {
        if (!editor_undo(e)) return 0;
        return 1;
    }
    if (strcmp(cmd, "redo") == 0) {
        if (!editor_redo(e)) return 0;
        return 1;
    }
    if (strcmp(cmd, "select") == 0 || strcmp(cmd, "select-none") == 0) {
        if (strcmp(cmd, "select-none") == 0) { e->sel = -1; e->node_sel = -1; return 1; }
        long idx = 0;
        if (n < 2 || !parse_ll(tok[1], &idx) || idx < 0 || idx >= d->n) { editor_set_msg(e, "select: index out of range"); return 0; }
        e->sel = (int)idx;
        e->node_sel = -1;
        return 1;
    }
    if (strcmp(cmd, "clear") == 0) {
        hist_snapshot(e);
        d->n = 0;
        e->sel = -1; e->node_sel = -1;
        return 1;
    }
    if (strcmp(cmd, "add-rect") == 0) {
        double x, y, w, h;
        if (n < 5 || !parse_dd(tok[1], &x) || !parse_dd(tok[2], &y) || !parse_dd(tok[3], &w) || !parse_dd(tok[4], &h) || w <= 0 || h <= 0) {
            editor_set_msg(e, "add-rect needs x y w h (positive size)");
            return 0;
        }
        hist_snapshot(e);
        int idx = doc_add_rect(d, x, y, w, h);
        if (idx < 0) { editor_set_msg(e, "shape limit reached"); return 0; }
        if (!shape_apply_kv(&d->shapes[idx], tok + 5, n - 5)) { editor_set_msg(e, "bad style token"); return 0; }
        e->sel = idx;
        return 1;
    }
    if (strcmp(cmd, "add-circle") == 0 || strcmp(cmd, "add-ellipse") == 0) {
        double cx, cy, rx, ry;
        int iscircle = strcmp(cmd, "add-circle") == 0;
        int need = iscircle ? 4 : 5;
        if (n < need || !parse_dd(tok[1], &cx) || !parse_dd(tok[2], &cy) || !parse_dd(tok[3], &rx)) {
            editor_set_msg(e, "add-circle/ellipse needs coordinates");
            return 0;
        }
        ry = rx;
        if (!iscircle && !parse_dd(tok[4], &ry)) { editor_set_msg(e, "bad ry"); return 0; }
        if (rx <= 0 || ry <= 0) { editor_set_msg(e, "radius must be positive"); return 0; }
        hist_snapshot(e);
        int idx = doc_add_ellipse(d, cx, cy, rx, ry);
        if (idx < 0) { editor_set_msg(e, "shape limit reached"); return 0; }
        if (!shape_apply_kv(&d->shapes[idx], tok + need, n - need)) { editor_set_msg(e, "bad style token"); return 0; }
        e->sel = idx;
        return 1;
    }
    if (strcmp(cmd, "add-line") == 0) {
        double x1, y1, x2, y2;
        if (n < 5 || !parse_dd(tok[1], &x1) || !parse_dd(tok[2], &y1) || !parse_dd(tok[3], &x2) || !parse_dd(tok[4], &y2)) {
            editor_set_msg(e, "add-line needs x1 y1 x2 y2");
            return 0;
        }
        hist_snapshot(e);
        int idx = doc_add_line(d, x1, y1, x2, y2);
        if (idx < 0) { editor_set_msg(e, "shape limit reached"); return 0; }
        if (!shape_apply_kv(&d->shapes[idx], tok + 5, n - 5)) { editor_set_msg(e, "bad style token"); return 0; }
        e->sel = idx;
        return 1;
    }
    if (strcmp(cmd, "add-text") == 0) {
        double x, y;
        if (n < 4 || !parse_dd(tok[1], &x) || !parse_dd(tok[2], &y)) {
            editor_set_msg(e, "add-text needs x y text");
            return 0;
        }
        hist_snapshot(e);
        int idx = doc_add_text(d, x, y, tok[3], 16.0);
        if (idx < 0) { editor_set_msg(e, "shape limit reached"); return 0; }
        if (!shape_apply_kv(&d->shapes[idx], tok + 4, n - 4)) { editor_set_msg(e, "bad style token"); return 0; }
        e->sel = idx;
        return 1;
    }
    if (strcmp(cmd, "add-path") == 0) {
        if (n < 2) { editor_set_msg(e, "add-path needs a d string"); return 0; }
        hist_snapshot(e);
        int idx = doc_add_path(d);
        if (idx < 0) { editor_set_msg(e, "shape limit reached"); return 0; }
        Shape *s = &d->shapes[idx];
        const char *dstr = op;
        /* locate the quoted d argument inside the original op string */
        CPLUS_NULLABLE const char *q1 = strchr(dstr, '"');
        if (q1 == NULL) { d->n--; editor_set_msg(e, "add-path needs \"d\""); return 0; }
        q1++;
        CPLUS_NULLABLE const char *q2 = strchr(q1, '"');
        if (q2 == NULL) { d->n--; editor_set_msg(e, "unterminated d string"); return 0; }
        if (!path_parse_d(s, q1, (size_t)(q2 - q1))) { d->n--; editor_set_msg(e, "invalid path data"); return 0; }
        /* optional style tokens follow the closing quote */
        char rest[512];
        snprintf(rest, sizeof rest, "%s", q2 + 1);
        char *rt[24];
        int rn = split_args(rest, rt, 24);
        if (!shape_apply_kv(s, rt, rn)) { d->n--; editor_set_msg(e, "bad style token"); return 0; }
        e->sel = idx;
        e->node_sel = -1;
        return 1;
    }
    if (sel == NULL) {
        editor_set_msg(e, "no shape selected");
        return 0;
    }
    if (strcmp(cmd, "delete") == 0) {
        hist_snapshot(e);
        doc_delete_shape(d, e->sel);
        e->sel = -1;
        e->node_sel = -1;
        return 1;
    }
    if (strcmp(cmd, "z-raise") == 0) {
        hist_snapshot(e);
        if (!doc_raise_shape(d, e->sel)) { editor_set_msg(e, "already on top"); return 0; }
        e->sel++;
        return 1;
    }
    if (strcmp(cmd, "z-lower") == 0) {
        hist_snapshot(e);
        if (!doc_lower_shape(d, e->sel)) { editor_set_msg(e, "already at bottom"); return 0; }
        e->sel--;
        return 1;
    }
    if (strcmp(cmd, "name") == 0) {
        if (n < 2) { editor_set_msg(e, "name needs a value"); return 0; }
        hist_snapshot(e);
        snprintf(sel->name, sizeof sel->name, "%s", tok[1]);
        return 1;
    }
    if (strcmp(cmd, "move") == 0 || strcmp(cmd, "move-raw") == 0) {
        double dx, dy;
        if (n < 3 || !parse_dd(tok[1], &dx) || !parse_dd(tok[2], &dy)) {
            editor_set_msg(e, "move needs dx dy");
            return 0;
        }
        hist_snapshot(e);
        if (strcmp(cmd, "move") == 0) editor_move_selected(e, dx, dy);
        else shape_translate(sel, dx, dy);
        return 1;
    }
    if (strcmp(cmd, "scale") == 0) {
        double sx, sy, ox = 0, oy = 0;
        if (n < 3 || !parse_dd(tok[1], &sx) || !parse_dd(tok[2], &sy)) {
            editor_set_msg(e, "scale needs sx sy [ox oy]");
            return 0;
        }
        if (sx == 0 || sy == 0) { editor_set_msg(e, "scale factors must be non-zero"); return 0; }
        Box b;
        int has = shape_bbox(sel, &b);
        ox = has ? (b.x0 + b.x1) / 2.0 : 0;
        oy = has ? (b.y0 + b.y1) / 2.0 : 0;
        if (n >= 5) {
            if (!parse_dd(tok[3], &ox) || !parse_dd(tok[4], &oy)) { editor_set_msg(e, "bad scale origin"); return 0; }
        }
        hist_snapshot(e);
        shape_scale_about(sel, sx, sy, ox, oy);
        return 1;
    }
    if (strcmp(cmd, "set-fill") == 0 || strcmp(cmd, "set-stroke") == 0) {
        if (n < 2) { editor_set_msg(e, "missing colour"); return 0; }
        double r = 0, g = 0, b = 0;
        int none = strcmp(tok[1], "none") == 0;
        if (!none && !color_parse(tok[1], &r, &g, &b)) { editor_set_msg(e, "bad colour"); return 0; }
        hist_snapshot(e);
        if (cmd[4] == 'f') {
            sel->has_fill = none ? 0 : 1;
            if (!none) { sel->fr = r; sel->fg = g; sel->fb = b; }
        } else {
            sel->has_stroke = none ? 0 : 1;
            if (!none) { sel->sr = r; sel->sg = g; sel->sb = b; }
        }
        return 1;
    }
    if (strcmp(cmd, "set-width") == 0 || strcmp(cmd, "set-opacity") == 0 ||
        strcmp(cmd, "set-fill-opacity") == 0 || strcmp(cmd, "set-stroke-opacity") == 0) {
        double v;
        if (n < 2 || !parse_dd(tok[1], &v) || v < 0) { editor_set_msg(e, "bad value"); return 0; }
        if (strcmp(cmd, "set-opacity") == 0 && v > 1) { editor_set_msg(e, "opacity is 0..1"); return 0; }
        if (strcmp(cmd, "set-fill-opacity") == 0 && v > 1) { editor_set_msg(e, "opacity is 0..1"); return 0; }
        if (strcmp(cmd, "set-stroke-opacity") == 0 && v > 1) { editor_set_msg(e, "opacity is 0..1"); return 0; }
        hist_snapshot(e);
        if (strcmp(cmd, "set-width") == 0) sel->stroke_width = v;
        else if (strcmp(cmd, "set-opacity") == 0) sel->opacity = v;
        else if (strcmp(cmd, "set-fill-opacity") == 0) sel->fill_op = v;
        else sel->stroke_op = v;
        return 1;
    }
    if (strcmp(cmd, "bake") == 0) {
        hist_snapshot(e);
        shape_bake(sel);
        return 1;
    }
    if (strcmp(cmd, "node-move") == 0) {
        long i = 0; double dx, dy;
        if (sel->kind != SK_PATH) { editor_set_msg(e, "node-move needs a path shape"); return 0; }
        if (n < 4 || !parse_ll(tok[1], &i) || !parse_dd(tok[2], &dx) || !parse_dd(tok[3], &dy) || i < 0 || i >= sel->n_nodes) {
            editor_set_msg(e, "node-move needs i dx dy (in range)");
            return 0;
        }
        hist_snapshot(e);
        sel->nx[i] += dx; sel->ny[i] += dy;
        sel->ix[i] += dx; sel->iy[i] += dy;
        sel->ox[i] += dx; sel->oy[i] += dy;
        return 1;
    }
    if (strcmp(cmd, "handle-move") == 0) {
        long i = 0; double x, y;
        if (sel->kind != SK_PATH) { editor_set_msg(e, "handle-move needs a path shape"); return 0; }
        if (n < 5 || !parse_ll(tok[1], &i) || !parse_dd(tok[3], &x) || !parse_dd(tok[4], &y) ||
            (strcmp(tok[2], "in") != 0 && strcmp(tok[2], "out") != 0) || i < 0 || i >= sel->n_nodes) {
            editor_set_msg(e, "handle-move needs i in|out x y");
            return 0;
        }
        hist_snapshot(e);
        if (strcmp(tok[2], "in") == 0) { sel->ix[i] = x; sel->iy[i] = y; }
        else { sel->ox[i] = x; sel->oy[i] = y; }
        return 1;
    }
    if (strcmp(cmd, "node-add") == 0) {
        long pos = 0; double x, y;
        if (sel->kind != SK_PATH) { editor_set_msg(e, "node-add needs a path shape"); return 0; }
        if (n < 4 || !parse_ll(tok[1], &pos) || !parse_dd(tok[2], &x) || !parse_dd(tok[3], &y)) {
            editor_set_msg(e, "node-add needs pos x y");
            return 0;
        }
        hist_snapshot(e);
        if (shape_insert_node_at(sel, (int)pos, x, y, x, y, x, y) < 0) {
            editor_set_msg(e, "node-add out of range");
            return 0;
        }
        return 1;
    }
    if (strcmp(cmd, "node-split") == 0) {
        long i = 0; double t;
        if (sel->kind != SK_PATH) { editor_set_msg(e, "node-split needs a path shape"); return 0; }
        if (n < 3 || !parse_ll(tok[1], &i) || !parse_dd(tok[2], &t) || t < 0 || t > 1 || i < 0 || i >= sel->n_nodes) {
            editor_set_msg(e, "node-split needs i t (0..1)");
            return 0;
        }
        hist_snapshot(e);
        if (shape_split_segment(sel, (int)i, t) < 0) { editor_set_msg(e, "no segment to split"); return 0; }
        return 1;
    }
    if (strcmp(cmd, "node-delete") == 0) {
        long i = 0;
        if (sel->kind != SK_PATH) { editor_set_msg(e, "node-delete needs a path shape"); return 0; }
        if (n < 2 || !parse_ll(tok[1], &i)) { editor_set_msg(e, "node-delete needs i"); return 0; }
        hist_snapshot(e);
        if (!shape_delete_node(sel, (int)i)) { editor_set_msg(e, "node-delete: index out of range"); return 0; }
        return 1;
    }
    if (strcmp(cmd, "close-path") == 0 || strcmp(cmd, "open-path") == 0) {
        if (sel->kind != SK_PATH || sel->n_sub <= 0) { editor_set_msg(e, "needs a path shape"); return 0; }
        hist_snapshot(e);
        sel->sub_closed[sel->n_sub - 1] = strcmp(cmd, "close-path") == 0 ? 1 : 0;
        return 1;
    }
    editor_set_msg(e, "unknown op");
    return 0;
}

static int cmd_edit(int argc, char **argv) {
    CPLUS_NULLABLE const char *in = NULL;
    CPLUS_NULLABLE const char *out = NULL;
    const char *ops[1024];
    int nops = 0;
    CPLUS_NULLABLE char *opfile = NULL;
    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) out = argv[++i];
        else if (strcmp(argv[i], "--op") == 0 && i + 1 < argc) {
            if (nops >= 1024) return fail("too many --op arguments");
            ops[nops++] = argv[++i];
        } else if (strcmp(argv[i], "--op-file") == 0 && i + 1 < argc) opfile = argv[++i];
        else if (argv[i][0] == '-') return fail("unknown edit option");
        else if (in == NULL) in = argv[i];
        else return fail("unexpected argument");
    }
    if (in == NULL || out == NULL) return fail("edit needs <in.svg> and -o <out.svg>");
    CPLUS_NULLABLE Doc *d = doc_new();
    if (d == NULL) return fail("out of memory");
    char err[200];
    if (!doc_load_file(d, in, err, sizeof err)) {
        fprintf(stderr, "cinkscape: %s\n", err);
        free(d);
        return 1;
    }
    /* ops from a file: one per line, '#' comments and blank lines ignored */
    CPLUS_NULLABLE char *file_src = NULL;
    if (opfile != NULL) {
        size_t flen = 0;
        file_src = read_whole_file(opfile, &flen);
        if (file_src == NULL) { free(d); return fail("cannot read --op-file"); }
        char *p = file_src;
        while (*p != '\0' && nops < 1024) {
            char *nl = strchr(p, '\n');
            if (nl != NULL) *nl = '\0';
            size_t l = strlen(p);
            while (l > 0 && (p[l - 1] == '\r' || p[l - 1] == ' ' || p[l - 1] == '\t')) p[--l] = '\0';
            char *q = p;
            while (*q == ' ' || *q == '\t') q++;
            if (*q != '\0' && *q != '#') ops[nops++] = q;
            if (nl == NULL) break;
            p = nl + 1;
        }
    }
    Editor ed;
    editor_init(&ed, d);
    for (int i = 0; i < nops; i++) {
        if (!apply_op(&ed, ops[i])) {
            fprintf(stderr, "cinkscape: op %d (\"%s\") failed: %s\n", i, ops[i], ed.msg[0] ? ed.msg : "error");
            editor_free(&ed);
            free(d);
            return 1;
        }
    }
    int ok = doc_save_file(d, out);
    if (!ok) {
        editor_free(&ed);
        free(d);
        return fail("cannot write SVG");
    }
    printf("edited shapes=%d ops=%d -> %s\n", d->n, nops, out);
    free(file_src);
    editor_free(&ed);
    free(d);
    return 0;
}

/* ---- bench command ----------------------------------------------------- */
static int cmd_bench(int argc, char **argv) {
    CPLUS_NULLABLE const char *in = NULL;
    long iters = 20, w = 800, h = 600;
    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "--iters") == 0 && i + 1 < argc) { if (!parse_ll(argv[++i], &iters)) return fail("bad --iters"); }
        else if (strcmp(argv[i], "--width") == 0 && i + 1 < argc) { if (!parse_ll(argv[++i], &w)) return fail("bad --width"); }
        else if (strcmp(argv[i], "--height") == 0 && i + 1 < argc) { if (!parse_ll(argv[++i], &h)) return fail("bad --height"); }
        else if (argv[i][0] == '-') return fail("unknown bench option");
        else if (in == NULL) in = argv[i];
        else return fail("unexpected argument");
    }
    if (in == NULL) return fail("bench needs <in.svg>");
    if (iters < 1) iters = 1;
    size_t flen = 0;
    CPLUS_NULLABLE char *src = read_whole_file(in, &flen);
    if (src == NULL) return fail("cannot read input");
    CPLUS_NULLABLE Doc *d = doc_new();
    if (d == NULL) { free(src); return fail("out of memory"); }
    char err[200];
    double t0 = now_ms();
    int parsed = 0;
    for (long i = 0; i < iters; i++) parsed = svg_parse(src, flen, d, err, sizeof err);
    double parse_ms = (now_ms() - t0) / (double)iters;
    if (!parsed) {
        fprintf(stderr, "cinkscape: %s\n", err);
        free(src);
        free(d);
        return 1;
    }
    Mat view = render_view(d, (int)w, (int)h);
    unsigned char bg[4] = {255, 255, 255, 255};
    Image im;
    memset(&im, 0, sizeof im);
    render_doc(d, (int)w, (int)h, &view, 2, bg, &im);
    t0 = now_ms();
    for (long i = 0; i < iters; i++) {
        img_free(&im);
        render_doc(d, (int)w, (int)h, &view, 2, bg, &im);
    }
    double render_ms = (now_ms() - t0) / (double)iters;
    t0 = now_ms();
    int ok = 1;
    for (long i = 0; i < iters; i++) ok = png_write("/tmp/cinkscape-bench.png", im.px, im.w, im.h) && ok;
    double png_ms = (now_ms() - t0) / (double)iters;
    img_free(&im);
    printf("{\"file\":\"%s\",\"shapes\":%d,\"width\":%d,\"height\":%d,\"iters\":%ld,"
           "\"parse_ms\":%.4f,\"render_ms\":%.4f,\"png_ms\":%.4f,\"png_ok\":%s}\n",
           in, d->n, (int)w, (int)h, iters, parse_ms, render_ms, png_ms, ok ? "true" : "false");
    free(src);
    free(d);
    return 0;
}

/* ---- gui command ------------------------------------------------------- */
static int cmd_gui(int argc, char **argv) {
    CPLUS_NULLABLE const char *in = NULL;
    CPLUS_NULLABLE const char *script = NULL;
    CPLUS_NULLABLE const char *shot = NULL;
    long frames = 0, w = 0, h = 0;
    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "--script") == 0 && i + 1 < argc) script = argv[++i];
        else if (strcmp(argv[i], "--screenshot") == 0 && i + 1 < argc) shot = argv[++i];
        else if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc) { if (!parse_ll(argv[++i], &frames)) return fail("bad --frames"); }
        else if (strcmp(argv[i], "--width") == 0 && i + 1 < argc) { if (!parse_ll(argv[++i], &w)) return fail("bad --width"); }
        else if (strcmp(argv[i], "--height") == 0 && i + 1 < argc) { if (!parse_ll(argv[++i], &h)) return fail("bad --height"); }
        else if (argv[i][0] == '-') return fail("unknown gui option");
        else if (in == NULL) in = argv[i];
        else return fail("unexpected argument");
    }
#ifndef CINK_NO_GUI
    return cink_run_gui(in, script, shot, (int)frames, (int)w, (int)h);
#else
    (void)in; (void)script; (void)shot; (void)frames; (void)w; (void)h;
    return fail("this build has no GUI (compiled with CINK_NO_GUI)");
#endif
}

int main(int argc, char **argv) {
    if (argc < 2) {
        print_help();
        return 2;
    }
    const char *cmd = argv[1];
    if (strcmp(cmd, "--help") == 0 || strcmp(cmd, "-h") == 0 || strcmp(cmd, "help") == 0) {
        print_help();
        return 0;
    }
    if (strcmp(cmd, "--version") == 0 || strcmp(cmd, "-V") == 0) {
        printf("cinkscape %s (C+ 0.3.3-alpha, SDL3)\n", CINK_VERSION);
        return 0;
    }
    if (strcmp(cmd, "--selftest") == 0) return cink_selftest();
    if (strcmp(cmd, "render") == 0) return cmd_render(argc - 2, argv + 2);
    if (strcmp(cmd, "info") == 0) return cmd_info(argc - 2, argv + 2);
    if (strcmp(cmd, "export") == 0) return cmd_export(argc - 2, argv + 2);
    if (strcmp(cmd, "edit") == 0) return cmd_edit(argc - 2, argv + 2);
    if (strcmp(cmd, "bench") == 0) return cmd_bench(argc - 2, argv + 2);
    if (strcmp(cmd, "gui") == 0) return cmd_gui(argc - 2, argv + 2);
    fprintf(stderr, "cinkscape: unknown command '%s' (try --help)\n", cmd);
    return 2;
}
