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
#include "common.hp"
#include "svg.hp"
#include "raster.hp"
#include "edit.hp"
#ifndef CINK_NO_GUI
#include "gui.hp"
#endif
#include "selftest.hp"

#define CINK_VERSION "1.0.0"

static const char *cink_kind_name(int k) {
    switch (k) {
        case SK_RECT: return "rect";
        case SK_CIRCLE: return "circle";
        case SK_ELLIPSE: return "ellipse";
        case SK_LINE: return "line";
        case SK_TEXT: return "text";
        default: return "path";
    }
}

class Cli {

    double nowMs(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

    void printHelp(void) {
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

    int fail(const char *msg) {
    fprintf(stderr, "cinkscape: %s\n", msg);
    return 1;
}

    void defaultSize(const Doc *d, double *w, double *h) {
    *w = d->has_vb ? d->vb_w : d->width;
    *h = d->has_vb ? d->vb_h : d->height;
    if (*w <= 0) *w = 800;
    if (*h <= 0) *h = 600;
}

    Mat renderView(const Doc *d, int w, int h) {
    double sx = (double)w / d->vb_w;
    double sy = (double)h / d->vb_h;
    double s = sx < sy ? sx : sy;
    if (s <= 0) s = 1.0;
    double ox = ((double)w - d->vb_w * s) / 2.0 - d->vb_x * s;
    double oy = ((double)h - d->vb_h * s) / 2.0 - d->vb_y * s;
    Mat m = Mat();
    m.set(s, 0, 0, s, ox, oy);
    return m;
}

    int cmdRender(int argc, char **argv) {
    CPLUS_NULLABLE const char *in = NULL;
    CPLUS_NULLABLE const char *out = NULL;
    const char *bg_s = "none";
    long want_w = 0, want_h = 0, ss = 2;
    double scale = 0;
    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) out = argv[++i];
        else if (strcmp(argv[i], "--width") == 0 && i + 1 < argc) { if (!parse_ll_full(argv[++i], &want_w)) return this->fail("bad --width"); }
        else if (strcmp(argv[i], "--height") == 0 && i + 1 < argc) { if (!parse_ll_full(argv[++i], &want_h)) return this->fail("bad --height"); }
        else if (strcmp(argv[i], "--scale") == 0 && i + 1 < argc) { if (!parse_dd_full(argv[++i], &scale)) return this->fail("bad --scale"); }
        else if (strcmp(argv[i], "--bg") == 0 && i + 1 < argc) bg_s = argv[++i];
        else if (strcmp(argv[i], "--supersample") == 0 && i + 1 < argc) { if (!parse_ll_full(argv[++i], &ss)) return this->fail("bad --supersample"); }
        else if (argv[i][0] == '-') return this->fail("unknown render option");
        else if (in == NULL) in = argv[i];
        else return this->fail("unexpected argument");
    }
    if (in == NULL || out == NULL) return this->fail("render needs <in.svg> and -o <out.png>");
    if (ss < 1 || ss > 4) return this->fail("--supersample must be 1..4");
    unsigned char bg[4] = {0, 0, 0, 0};
    if (strcmp(bg_s, "none") != 0 && strcmp(bg_s, "transparent") != 0) {
        if (strcmp(bg_s, "white") == 0) bg_s = "#ffffff";
        Color c = Color();
        if (!color_parse_g(&c, bg_s)) return this->fail("bad --bg colour");
        bg[0] = (unsigned char)c.r; bg[1] = (unsigned char)c.g; bg[2] = (unsigned char)c.b; bg[3] = 255;
    }
    CPLUS_NULLABLE Doc *d = doc_new();
    if (d == NULL) return this->fail("out of memory");
    char err[200];
    if (!doc_load_file(d, in, err, sizeof err)) {
        fprintf(stderr, "cinkscape: %s\n", err);
        doc_free(d);
        return 1;
    }
    double base_w, base_h;
    this->defaultSize(d, &base_w, &base_h);
    double w = 0, h = 0;
    if (scale > 0) { w = base_w * scale; h = base_h * scale; }
    if (want_w > 0 && want_h > 0) { w = (double)want_w; h = (double)want_h; }
    else if (want_w > 0) { w = (double)want_w; h = base_h * w / base_w; }
    else if (want_h > 0) { h = (double)want_h; w = base_w * h / base_h; }
    if (w <= 0 || h <= 0) { w = base_w; h = base_h; }
    int iw = (int)(w + 0.5), ih = (int)(h + 0.5);
    if (iw < 1) iw = 1;
    if (ih < 1) ih = 1;
    if (iw > 8192 || ih > 8192) { doc_free(d); return this->fail("output size too large (max 8192)"); }
    Mat view = Mat();
    if (want_w > 0 && want_h > 0) {
        /* explicit width and height: stretch the viewBox to fill exactly */
        double sx = (double)iw / d->vb_w, sy = (double)ih / d->vb_h;
        view.a = sx; view.b = 0; view.c = 0; view.d = sy;
        view.e = -d->vb_x * sx; view.f = -d->vb_y * sy;
    } else {
        view = this->renderView(d, iw, ih);
    }
    Image im = Image();
    Renderer rend = Renderer();
    if (!renderer_renderDoc_g(&rend, d, iw, ih, &view, (int)ss, bg, &im)) {
        doc_free(d);
        return this->fail("render failed");
    }
    PngWriter pw = PngWriter();
    int ok = pngwriter_write_g(&pw, out, im.px, im.w, im.h);
    image_drop_g(&im);
    if (!ok) {
        doc_free(d);
        return this->fail("cannot write PNG");
    }
    printf("rendered %dx%d shapes=%d -> %s\n", iw, ih, d->n, out);
    doc_free(d);
    return 0;
}

    int cmdInfo(int argc, char **argv) {
    CPLUS_NULLABLE const char *in = NULL;
    int json = 0;
    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "--json") == 0) json = 1;
        else if (argv[i][0] == '-') return this->fail("unknown info option");
        else if (in == NULL) in = argv[i];
        else return this->fail("unexpected argument");
    }
    if (in == NULL) return this->fail("info needs <in.svg>");
    CPLUS_NULLABLE Doc *d = doc_new();
    if (d == NULL) return this->fail("out of memory");
    char err[200];
    if (!doc_load_file(d, in, err, sizeof err)) {
        fprintf(stderr, "cinkscape: %s\n", err);
        doc_free(d);
        return 1;
    }
    char hx[16];
    if (json) {
        printf("{\"width\":%g,\"height\":%g,\"viewBox\":[%g,%g,%g,%g],\"shapes\":%d,\"items\":[",
               d->width, d->height, d->vb_x, d->vb_y, d->vb_w, d->vb_h, d->n);
        for (int i = 0; i < d->n; i++) {
            const Shape *s = &d->shapes[i];
            Box b;
            int has = shape_bbox_g(s, &b);
            char nm[64];
            if (s->name[0] != '\0') snprintf(nm, sizeof nm, "%s", s->name);
            else shape_defaultName_g(s, i, nm, sizeof nm);
            printf("%s{\"index\":%d,\"kind\":\"%s\",\"id\":\"%s\",\"bbox\":[%g,%g,%g,%g],\"fill\":",
                   i ? "," : "", i, cink_kind_name(s->kind), nm,
                   has ? b.x0 : 0.0, has ? b.y0 : 0.0, has ? b.x1 : 0.0, has ? b.y1 : 0.0);
            if (s->has_fill) { this->hexColor(hx, sizeof hx, s->fr, s->fg, s->fb); printf("\"%s\"", hx); }
            else printf("null");
            printf(",\"stroke\":");
            if (s->has_stroke) { this->hexColor(hx, sizeof hx, s->sr, s->sg, s->sb); printf("\"%s\",\"strokeWidth\":%g", hx, s->stroke_width); }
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
            int has = shape_bbox_g(s, &b);
            char nm[64];
            if (s->name[0] != '\0') snprintf(nm, sizeof nm, "%s", s->name);
            else shape_defaultName_g(s, i, nm, sizeof nm);
            printf("  [%d] %-7s id=%s bbox=(%g,%g)-(%g,%g) fill=", i, cink_kind_name(s->kind), nm,
                   has ? b.x0 : 0.0, has ? b.y0 : 0.0, has ? b.x1 : 0.0, has ? b.y1 : 0.0);
            if (s->has_fill) { this->hexColor(hx, sizeof hx, s->fr, s->fg, s->fb); printf("%s", hx); }
            else printf("none");
            printf(" stroke=");
            if (s->has_stroke) { this->hexColor(hx, sizeof hx, s->sr, s->sg, s->sb); printf("%s/%g", hx, s->stroke_width); }
            else printf("none");
            if (s->kind == SK_TEXT) printf(" text=\"%s\"", s->text);
            if (s->kind == SK_PATH) printf(" nodes=%d", s->n_nodes);
            printf("\n");
        }
    }
    doc_free(d);
    return 0;
}

    int cmdExport(int argc, char **argv) {
    CPLUS_NULLABLE const char *in = NULL;
    CPLUS_NULLABLE const char *out = NULL;
    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) out = argv[++i];
        else if (argv[i][0] == '-') return this->fail("unknown export option");
        else if (in == NULL) in = argv[i];
        else return this->fail("unexpected argument");
    }
    if (in == NULL || out == NULL) return this->fail("export needs <in.svg> and -o <out.svg>");
    CPLUS_NULLABLE Doc *d = doc_new();
    if (d == NULL) return this->fail("out of memory");
    char err[200];
    if (!doc_load_file(d, in, err, sizeof err)) {
        fprintf(stderr, "cinkscape: %s\n", err);
        doc_free(d);
        return 1;
    }
    int ok = doc_saveFile_g(d, out);
    if (ok) printf("exported shapes=%d -> %s\n", d->n, out);
    doc_free(d);
    if (!ok) return this->fail("cannot write SVG");
    return 0;
}

    int splitArgs(char *buf, char **argv, int max) {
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

    int cmdEdit(int argc, char **argv) {
    CPLUS_NULLABLE const char *in = NULL;
    CPLUS_NULLABLE const char *out = NULL;
    const char *ops[1024];
    int nops = 0;
    CPLUS_NULLABLE char *opfile = NULL;
    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) out = argv[++i];
        else if (strcmp(argv[i], "--op") == 0 && i + 1 < argc) {
            if (nops >= 1024) return this->fail("too many --op arguments");
            ops[nops++] = argv[++i];
        } else if (strcmp(argv[i], "--op-file") == 0 && i + 1 < argc) opfile = argv[++i];
        else if (argv[i][0] == '-') return this->fail("unknown edit option");
        else if (in == NULL) in = argv[i];
        else return this->fail("unexpected argument");
    }
    if (in == NULL || out == NULL) return this->fail("edit needs <in.svg> and -o <out.svg>");
    CPLUS_NULLABLE Doc *d = doc_new();
    if (d == NULL) return this->fail("out of memory");
    char err[200];
    if (!doc_load_file(d, in, err, sizeof err)) {
        fprintf(stderr, "cinkscape: %s\n", err);
        doc_free(d);
        return 1;
    }
    /* ops from a file: one per line, '#' comments and blank lines ignored */
    CPLUS_NULLABLE char *file_src = NULL;
    if (opfile != NULL) {
        size_t flen = 0;
        file_src = this->readWholeFile(opfile, &flen);
        if (file_src == NULL) { doc_free(d); return this->fail("cannot read --op-file"); }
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
    Editor ed = Editor();
    editor_setDoc_g(&ed, d);
    for (int i = 0; i < nops; i++) {
        if (!editor_applyOp_g(&ed, ops[i])) {
            fprintf(stderr, "cinkscape: op %d (\"%s\") failed: %s\n", i, ops[i], ed.msg[0] ? ed.msg : "error");
            editor_drop_g(&ed);
            doc_free(d);
            return 1;
        }
    }
    int ok = doc_saveFile_g(d, out);
    if (!ok) {
        editor_drop_g(&ed);
        doc_free(d);
        return this->fail("cannot write SVG");
    }
    printf("edited shapes=%d ops=%d -> %s\n", d->n, nops, out);
    free(file_src);
    editor_drop_g(&ed);
    doc_free(d);
    return 0;
}

    int cmdBench(int argc, char **argv) {
    CPLUS_NULLABLE const char *in = NULL;
    long iters = 20, w = 800, h = 600;
    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "--iters") == 0 && i + 1 < argc) { if (!parse_ll_full(argv[++i], &iters)) return this->fail("bad --iters"); }
        else if (strcmp(argv[i], "--width") == 0 && i + 1 < argc) { if (!parse_ll_full(argv[++i], &w)) return this->fail("bad --width"); }
        else if (strcmp(argv[i], "--height") == 0 && i + 1 < argc) { if (!parse_ll_full(argv[++i], &h)) return this->fail("bad --height"); }
        else if (argv[i][0] == '-') return this->fail("unknown bench option");
        else if (in == NULL) in = argv[i];
        else return this->fail("unexpected argument");
    }
    if (in == NULL) return this->fail("bench needs <in.svg>");
    if (iters < 1) iters = 1;
    size_t flen = 0;
    CPLUS_NULLABLE char *src = this->readWholeFile(in, &flen);
    if (src == NULL) return this->fail("cannot read input");
    CPLUS_NULLABLE Doc *d = doc_new();
    if (d == NULL) { free(src); return this->fail("out of memory"); }
    char err[200];
    double t0 = this->nowMs();
    int parsed = 0;
    for (long i = 0; i < iters; i++) parsed = svg_parse_text(src, flen, d, err, sizeof err);
    double parse_ms = (this->nowMs() - t0) / (double)iters;
    if (!parsed) {
        fprintf(stderr, "cinkscape: %s\n", err);
        free(src);
        doc_free(d);
        return 1;
    }
    Mat view = this->renderView(d, (int)w, (int)h);
    unsigned char bg[4] = {255, 255, 255, 255};
    Image im = Image();
    Renderer rend = Renderer();
    renderer_renderDoc_g(&rend, d, (int)w, (int)h, &view, 2, bg, &im);
    t0 = this->nowMs();
    for (long i = 0; i < iters; i++) {
        image_drop_g(&im);
        renderer_renderDoc_g(&rend, d, (int)w, (int)h, &view, 2, bg, &im);
    }
    double render_ms = (this->nowMs() - t0) / (double)iters;
    t0 = this->nowMs();
    int ok = 1;
    PngWriter pw = PngWriter();
    for (long i = 0; i < iters; i++) ok = pngwriter_write_g(&pw, "/tmp/cinkscape-bench.png", im.px, im.w, im.h) && ok;
    double png_ms = (this->nowMs() - t0) / (double)iters;
    image_drop_g(&im);
    printf("{\"file\":\"%s\",\"shapes\":%d,\"width\":%d,\"height\":%d,\"iters\":%ld,"
           "\"parse_ms\":%.4f,\"render_ms\":%.4f,\"png_ms\":%.4f,\"png_ok\":%s}\n",
           in, d->n, (int)w, (int)h, iters, parse_ms, render_ms, png_ms, ok ? "true" : "false");
    free(src);
    doc_free(d);
    return 0;
}

    int cmdGui(int argc, char **argv) {
    CPLUS_NULLABLE const char *in = NULL;
    CPLUS_NULLABLE const char *script = NULL;
    CPLUS_NULLABLE const char *shot = NULL;
    long frames = 0, w = 0, h = 0;
    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "--script") == 0 && i + 1 < argc) script = argv[++i];
        else if (strcmp(argv[i], "--screenshot") == 0 && i + 1 < argc) shot = argv[++i];
        else if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc) { if (!parse_ll_full(argv[++i], &frames)) return this->fail("bad --frames"); }
        else if (strcmp(argv[i], "--width") == 0 && i + 1 < argc) { if (!parse_ll_full(argv[++i], &w)) return this->fail("bad --width"); }
        else if (strcmp(argv[i], "--height") == 0 && i + 1 < argc) { if (!parse_ll_full(argv[++i], &h)) return this->fail("bad --height"); }
        else if (argv[i][0] == '-') return this->fail("unknown gui option");
        else if (in == NULL) in = argv[i];
        else return this->fail("unexpected argument");
    }
#ifndef CINK_NO_GUI
    return cink_run_gui(in, script, shot, (int)frames, (int)w, (int)h);
#else
    (void)in; (void)script; (void)shot; (void)frames; (void)w; (void)h;
    return this->fail("this build has no GUI (compiled with CINK_NO_GUI)");
#endif
}

    void hexColor(char *buf, size_t cap, double r, double g, double b) {
        snprintf(buf, cap, "#%02x%02x%02x", (int)r, (int)g, (int)b);
    }

    CPLUS_NULLABLE char *readWholeFile(const char *path, size_t *len) {
        FileData fd = FileData();
        if (!filedata_load_g(&fd, path)) return NULL;
        size_t n = fd.len;
        char *buf = (char *)malloc(n + 1);
        if (buf == NULL) { filedata_drop_g(&fd); return NULL; }
        if (n > 0) memcpy(buf, fd.data, n);
        buf[n] = '\0';
        filedata_drop_g(&fd);
        *len = n;
        return buf;
    }

    int run(int argc, char **argv) {
        if (argc < 2) {
            this->printHelp();
            return 2;
        }
        const char *cmd = argv[1];
        if (strcmp(cmd, "--help") == 0 || strcmp(cmd, "-h") == 0 || strcmp(cmd, "help") == 0) {
            this->printHelp();
            return 0;
        }
        if (strcmp(cmd, "--version") == 0 || strcmp(cmd, "-V") == 0) {
            printf("cinkscape %s (C+ 0.4.0-alpha, SDL3)\n", CINK_VERSION);
            return 0;
        }
        if (strcmp(cmd, "--selftest") == 0) return cink_selftest();
        if (strcmp(cmd, "render") == 0) return this->cmdRender(argc - 2, argv + 2);
        if (strcmp(cmd, "info") == 0) return this->cmdInfo(argc - 2, argv + 2);
        if (strcmp(cmd, "export") == 0) return this->cmdExport(argc - 2, argv + 2);
        if (strcmp(cmd, "edit") == 0) return this->cmdEdit(argc - 2, argv + 2);
        if (strcmp(cmd, "bench") == 0) return this->cmdBench(argc - 2, argv + 2);
        if (strcmp(cmd, "gui") == 0) return this->cmdGui(argc - 2, argv + 2);
        fprintf(stderr, "cinkscape: unknown command '%s' (try --help)\n", cmd);
        return 2;
    }
};

int main(int argc, char **argv) {
    Cli cli = Cli();
    return cli.run(argc, argv);
}
