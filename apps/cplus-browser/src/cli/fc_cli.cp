/* fc_cli.cp — CLI option grammar, command dispatch and the render pipeline
 * wiring for cplus-browser (Wave 1 stream W1-10, integration owner).
 *
 * fc_cli.hp is frozen; the two W1-10 additions that are not in that struct
 * (--full-page, --module) live in the module-local fc_cli_ext below and are
 * filled by fc_cli_parse().
 *
 * Pipeline modules are linked in as the Wave 1 streams land: build.sh probes
 * src/<module>/ and passes -D FC_HAVE_<MODULE> / -D FC_SELFTEST_<MODULE>, so
 * the same source compiles as a Wave 0 stub and as the full Wave 1 renderer.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdint.h>
#include <time.h>
#include "../include/fc_base.hp"
#include "../include/fc_cli.hp"

#ifdef FC_HAVE_DOM
#include "../include/fc_dom.hp"
#endif
#ifdef FC_HAVE_HTML
#include "../include/fc_html.hp"
#endif
#ifdef FC_HAVE_CSS
#include "../include/fc_css.hp"
#include "../css/fc_css_internal.hp"
#endif
#ifdef FC_HAVE_STYLE
#include "../include/fc_style.hp"
#include "../style/fc_style_ext.hp"
#endif
#ifdef FC_HAVE_LAYOUT
#include "../include/fc_layout.hp"
#include "../layout/fc_layout_extra.hp"
#endif
#ifdef FC_HAVE_CANVAS
#include "../include/fc_canvas.hp"
#endif
#ifdef FC_HAVE_FONTS
#include "../include/fc_fonts.hp"
#endif
#ifdef FC_HAVE_IMAGE
#include "../include/fc_image.hp"
#endif
#ifdef FC_HAVE_SUBRES
#include "../subres/fc_subres.hp"
#endif
#ifdef FC_HAVE_PAINT
#include "../include/fc_paint.hp"
#endif
#ifdef FC_HAVE_PNG
#include "../include/fc_png.hp"
#endif
#ifdef FC_HAVE_SVG
#include "../include/fc_svg.hp"
#endif
#ifdef FC_HAVE_NET
#include "../include/fc_net.hp"
#include "../net/fc_net_ext.hp"
#endif
#ifdef FC_HAVE_WINDOW
#include "../include/fc_window.hp"
#endif
#ifdef FC_HAVE_BINDINGS
#include "../include/fc_bindings.hp"
#include "../include/fc_js.hp"
#endif

/* Module self-test entry points delivered by the Wave 1 streams. */
#ifdef FC_SELFTEST_DOM
int fc_dom_selftest(void);
#endif
#ifdef FC_SELFTEST_HTML
int fc_html_selftest(void);
#endif
#ifdef FC_SELFTEST_CSS
int fc_css_selftest(void);
#endif
#ifdef FC_SELFTEST_STYLE
int fc_style_selftest(void);
#endif
#ifdef FC_SELFTEST_LAYOUT
int fc_layout_selftest(void);
#endif
#ifdef FC_SELFTEST_PAINT
int fc_paint_selftest(void);
#endif
#ifdef FC_SELFTEST_CANVAS
int fc_canvas_selftest(void);
#endif
#ifdef FC_SELFTEST_PNG
int fc_png_selftest(void);
#endif
#ifdef FC_SELFTEST_FONTS
int fc_fonts_selftest(void);
#endif
#ifdef FC_SELFTEST_SVG
int fc_svg_selftest(void);
#endif
#ifdef FC_SELFTEST_IMAGE
int fc_image_selftest(void);
#endif
#ifdef FC_SELFTEST_NET
int fc_net_selftest(int verbose);
#endif
#ifdef FC_SELFTEST_WINDOW
int fc_window_selftest(void);
#endif
#ifdef FC_SELFTEST_FORMS
int fc_forms_selftest(void);
#endif
#ifdef FC_SELFTEST_JS
int fc_js_selftest(void);
#endif


static int fc_prof_checked = 0;
static int fc_prof_enabled = 0;
static double fc_prof_prev = 0.0;

static double fc_prof_now(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static void fc_prof_reset(void) {
    if (!fc_prof_checked) {
        const char *e = getenv("CPBROWSER_PROFILE");
        fc_prof_enabled = (e != (const char *)0 && e[0] != '\0' && e[0] != '0') ? 1 : 0;
        fc_prof_checked = 1;
    }
    fc_prof_prev = fc_prof_now();
}

static void fc_prof_mark(const char *stage) {
    if (!fc_prof_enabled)
        return;
    double now = fc_prof_now();
    fprintf(stderr, "[profile] %-12s %7.1f ms\n", stage, (now - fc_prof_prev) * 1000.0);
    fc_prof_prev = now;
}

typedef struct fc_cli_ext {
    int full_page;
    const char *module;
    const char *js_run;
} fc_cli_ext;

static fc_cli_ext fc_ext = {0, (const char *)0, (const char *)0};

static const char *FC_USAGE =
    "cplus-browser — a tiny browser engine in C+ (port of Falco)\n"
    "\n"
    "USAGE\n"
    "  cplus-browser render <url|file> [OPTIONS]\n"
    "  cplus-browser open <url|file> [OPTIONS]\n"
    "  cplus-browser --selftest [--module <name>]\n"
    "  cplus-browser --version | -V\n"
    "  cplus-browser --help | -h\n"
    "\n"
    "COMMANDS\n"
    "  render <url|file>   Render a page to a PNG file.\n"
    "  open <url|file>     Open a live interactive SDL3 window.\n"
    "  --selftest          Run the built-in module self-tests.\n"
    "  --version           Print the version.\n"
    "  --help              Show this help.\n"
    "\n"
    "OPTIONS\n"
    "  -o, --out <path>    Output PNG path (default: cplus-browser.png).\n"
    "  --width <px>        Viewport width (default: 1200).\n"
    "  --height <px>       Viewport height (default: 800).\n"
    "  --viewport <WxH>    Viewport width x height shorthand, e.g. 800x600.\n"
    "  --full-page         Size the canvas to the full document height.\n"
    "  --bg <hex>          Background colour 0xRRGGBBAA (default: 0xFFFFFFFF).\n"
    "  --css <path>        External CSS file merged above <style> tags.\n"
    "  --window            Open the interactive window (same as `open`).\n"
    "  --module <name>     With --selftest: run one module self-test.\n"
    "  --js-run <file.js>  Execute a JavaScript file and print console output.\n"
    "\n"
    "EXAMPLES\n"
    "  cplus-browser render page.html -o page.png\n"
    "  cplus-browser render http://127.0.0.1:8080/page.html --width 800 -o page.png\n"
    "  cplus-browser render page.html --viewport 800x600 --full-page -o page.png\n"
    "  cplus-browser open page.html\n";

void fc_cli_usage(void *file) {
    FILE *out = (FILE *)file;
    if (out == (FILE *)0)
        out = stderr;
    fputs(FC_USAGE, out);
}

static int fc_parse_u32(const char *s, uint32_t *out) {
    unsigned long v;
    char *end;
    if (s == (const char *)0 || *s == '\0')
        return -1;
    end = (char *)s;
    v = strtoul(s, &end, 10);
    if (end == s || *end != '\0' || v > 0x7FFFFFFFul)
        return -1;
    *out = (uint32_t)v;
    return 0;
}

static int fc_parse_viewport(const char *s, uint32_t *w, uint32_t *h) {
    const char *x;
    char buf[32];
    size_t n;
    if (s == (const char *)0)
        return -1;
    x = s;
    while (*x != '\0' && *x != 'x' && *x != 'X')
        x++;
    if (*x == '\0')
        return -1;
    n = (size_t)(x - s);
    if (n == 0 || n >= sizeof(buf))
        return -1;
    memcpy(buf, s, n);
    buf[n] = '\0';
    if (fc_parse_u32(buf, w) != 0 || *w == 0u)
        return -1;
    if (fc_parse_u32(x + 1, h) != 0 || *h == 0u)
        return -1;
    return 0;
}

int fc_cli_parse(int argc, char **argv, fc_cli_opts *out) {
    int i;
    memset(out, 0, sizeof(*out));
    fc_ext.full_page = 0;
    fc_ext.module = (const char *)0;
    fc_ext.js_run = (const char *)0;
    out->command = FC_CMD_NONE;
    out->width = FC_CLI_DEFAULT_WIDTH;
    out->height = FC_CLI_DEFAULT_HEIGHT;
    out->background_rgba = 0xFFFFFFFFu;
    out->out_path = (const char *)0;
    out->css_path = (const char *)0;
    out->input = (const char *)0;

    if (argc <= 1) {
        out->command = FC_CMD_HELP;
        return 0;
    }
    for (i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) {
            out->command = FC_CMD_HELP;
            return 0;
        }
        if (strcmp(a, "-V") == 0 || strcmp(a, "--version") == 0) {
            out->command = FC_CMD_VERSION;
            return 0;
        }
        if (strcmp(a, "--selftest") == 0) {
            out->command = FC_CMD_SELFTEST;
            continue;
        }
        if (strcmp(a, "render") == 0) {
            if (out->command == FC_CMD_NONE)
                out->command = FC_CMD_RENDER;
            continue;
        }
        if (strcmp(a, "open") == 0) {
            if (out->command == FC_CMD_NONE) {
                out->command = FC_CMD_OPEN;
                out->window = 1;
            }
            continue;
        }
        if (strcmp(a, "-o") == 0 || strcmp(a, "--out") == 0) {
            if (i + 1 >= argc)
                return -1;
            out->out_path = argv[++i];
            continue;
        }
        if (strcmp(a, "--width") == 0) {
            if (i + 1 >= argc || fc_parse_u32(argv[++i], &out->width) != 0 || out->width == 0u)
                return -1;
            continue;
        }
        if (strcmp(a, "--height") == 0) {
            if (i + 1 >= argc || fc_parse_u32(argv[++i], &out->height) != 0 || out->height == 0u)
                return -1;
            continue;
        }
        if (strcmp(a, "--viewport") == 0) {
            if (i + 1 >= argc || fc_parse_viewport(argv[++i], &out->width, &out->height) != 0)
                return -1;
            continue;
        }
        if (strcmp(a, "--full-page") == 0) {
            fc_ext.full_page = 1;
            continue;
        }
        if (strcmp(a, "--bg") == 0) {
            const char *v;
            char *end;
            unsigned long bg;
            if (i + 1 >= argc)
                return -1;
            v = argv[++i];
            end = (char *)v;
            bg = strtoul(v, &end, 16);
            if (end == v || *end != '\0')
                return -1;
            if (bg <= 0xFFFFFFul)
                bg = (bg << 8) | 0xFFul;
            out->background_rgba = (uint32_t)bg;
            continue;
        }
        if (strcmp(a, "--css") == 0) {
            if (i + 1 >= argc)
                return -1;
            out->css_path = argv[++i];
            continue;
        }
        if (strcmp(a, "--module") == 0) {
            if (i + 1 >= argc)
                return -1;
            fc_ext.module = argv[++i];
            continue;
        }
        if (strcmp(a, "--js-run") == 0) {
            if (i + 1 >= argc)
                return -1;
            fc_ext.js_run = argv[++i];
            continue;
        }
        if (strcmp(a, "--window") == 0) {
            out->window = 1;
            if (out->command == FC_CMD_NONE)
                out->command = FC_CMD_OPEN;
            continue;
        }
        if (a[0] == '-' && a[1] != '\0')
            return -1;
        if (out->input == (const char *)0) {
            out->input = a;
            if (out->command == FC_CMD_NONE)
                out->command = FC_CMD_RENDER;
            continue;
        }
        return -1;
    }
    if (out->command == FC_CMD_RENDER && out->input == (const char *)0)
        return -1;
    if (out->command == FC_CMD_OPEN && out->input == (const char *)0)
        return -1;
    if (out->out_path == (const char *)0)
        out->out_path = FC_CLI_DEFAULT_OUT;
    return 0;
}

/* ------------------------------------------------------------------ */
/* selftest                                                           */
/* ------------------------------------------------------------------ */

static int fc_sst(const char *name, int failed) {
    fprintf(stderr, "  %-14s %s\n", name, failed ? "FAIL" : "PASS");
    return failed ? 1 : 0;
}

static void fc_selftest_list(int only_specific) {
    fprintf(stderr, "\nmodule status:\n");
#ifdef FC_SELFTEST_DOM
    fprintf(stderr, "  fc_dom       implemented");
#else
    fprintf(stderr, "  fc_dom       Wave 1 stream W1-2");
#endif
    fprintf(stderr, "\n");
#ifdef FC_SELFTEST_HTML
    fprintf(stderr, "  fc_html      implemented\n");
#else
    fprintf(stderr, "  fc_html      Wave 1 stream W1-2\n");
#endif
#ifdef FC_SELFTEST_CSS
    fprintf(stderr, "  fc_css       implemented\n");
#else
    fprintf(stderr, "  fc_css       Wave 1 stream W1-3/W1-4\n");
#endif
#ifdef FC_SELFTEST_STYLE
    fprintf(stderr, "  fc_style     implemented\n");
#else
    fprintf(stderr, "  fc_style     Wave 1 stream W1-4\n");
#endif
#ifdef FC_SELFTEST_LAYOUT
    fprintf(stderr, "  fc_layout    implemented\n");
#else
    fprintf(stderr, "  fc_layout    Wave 1 stream W1-6\n");
#endif
#ifdef FC_SELFTEST_PAINT
    fprintf(stderr, "  fc_paint     implemented\n");
#else
    fprintf(stderr, "  fc_paint     Wave 1 stream W1-7\n");
#endif
#ifdef FC_SELFTEST_FONTS
    fprintf(stderr, "  fc_fonts     implemented\n");
#else
    fprintf(stderr, "  fc_fonts     Wave 1 stream W1-5\n");
#endif
#ifdef FC_SELFTEST_CANVAS
    fprintf(stderr, "  fc_canvas    implemented\n");
#else
    fprintf(stderr, "  fc_canvas    Wave 1 stream W1-1\n");
#endif
#ifdef FC_SELFTEST_PNG
    fprintf(stderr, "  fc_png       implemented\n");
#else
    fprintf(stderr, "  fc_png       Wave 1 stream W1-1\n");
#endif
#ifdef FC_SELFTEST_SVG
    fprintf(stderr, "  fc_svg       implemented\n");
#else
    fprintf(stderr, "  fc_svg       Wave 1 stream W1-8\n");
#endif
#ifdef FC_SELFTEST_IMAGE
    fprintf(stderr, "  fc_image     implemented\n");
#else
    fprintf(stderr, "  fc_image     Wave 1 stream W1-8\n");
#endif
#ifdef FC_SELFTEST_NET
    fprintf(stderr, "  fc_net       implemented\n");
#else
    fprintf(stderr, "  fc_net       Wave 1 stream W1-9\n");
#endif
#ifdef FC_SELFTEST_JS
    fprintf(stderr, "  fc_js        implemented\n");
#else
    fprintf(stderr, "  fc_js        Wave 2\n");
#endif
#ifdef FC_HAVE_BINDINGS
    fprintf(stderr, "  fc_bindings  implemented\n");
#else
    fprintf(stderr, "  fc_bindings  Wave 2\n");
#endif
#ifdef FC_SELFTEST_WINDOW
    fprintf(stderr, "  fc_window    implemented\n");
#else
    fprintf(stderr, "  fc_window    Wave 2\n");
#endif
#ifdef FC_SELFTEST_FORMS
    fprintf(stderr, "  fc_forms     implemented\n");
#else
    fprintf(stderr, "  fc_forms     Wave 2\n");
#endif
    fprintf(stderr, "  fc_wasm      Wave 2\n");
    fprintf(stderr, "  fc_webapi    Wave 2\n");
    fprintf(stderr, "  fc_webruntime Wave 2\n");
    fprintf(stderr, "  fc_security  Wave 2\n");
    fprintf(stderr, "  fc_media     Wave 2\n");
    (void)only_specific;
}

static int fc_selftest_module(const char *name) {
    if (strcmp(name, "base") == 0)
        return fc_sst("fc_base", fc_base_selftest() != 0);
#ifdef FC_SELFTEST_DOM
    if (strcmp(name, "dom") == 0)
        return fc_sst("fc_dom", fc_dom_selftest() != 0);
#endif
#ifdef FC_SELFTEST_HTML
    if (strcmp(name, "html") == 0)
        return fc_sst("fc_html", fc_html_selftest() != 0);
#endif
#ifdef FC_SELFTEST_CSS
    if (strcmp(name, "css") == 0)
        return fc_sst("fc_css", fc_css_selftest() != 0);
#endif
#ifdef FC_SELFTEST_STYLE
    if (strcmp(name, "style") == 0)
        return fc_sst("fc_style", fc_style_selftest() != 0);
#endif
#ifdef FC_SELFTEST_LAYOUT
    if (strcmp(name, "layout") == 0)
        return fc_sst("fc_layout", fc_layout_selftest() != 0);
#endif
#ifdef FC_SELFTEST_PAINT
    if (strcmp(name, "paint") == 0)
        return fc_sst("fc_paint", fc_paint_selftest() != 0);
#endif
#ifdef FC_SELFTEST_CANVAS
    if (strcmp(name, "canvas") == 0)
        return fc_sst("fc_canvas", fc_canvas_selftest() != 0);
#endif
#ifdef FC_SELFTEST_PNG
    if (strcmp(name, "png") == 0)
        return fc_sst("fc_png", fc_png_selftest() != 0);
#endif
#ifdef FC_SELFTEST_FONTS
    if (strcmp(name, "fonts") == 0)
        return fc_sst("fc_fonts", fc_fonts_selftest() != 0);
#endif
#ifdef FC_SELFTEST_SVG
    if (strcmp(name, "svg") == 0)
        return fc_sst("fc_svg", fc_svg_selftest() != 0);
#endif
#ifdef FC_SELFTEST_IMAGE
    if (strcmp(name, "image") == 0)
        return fc_sst("fc_image", fc_image_selftest() != 0);
#endif
#ifdef FC_SELFTEST_NET
    if (strcmp(name, "net") == 0)
        return fc_sst("fc_net", fc_net_selftest(0) != 0);
#endif
#ifdef FC_SELFTEST_WINDOW
    if (strcmp(name, "window") == 0)
        return fc_sst("fc_window", fc_window_selftest() != 0);
#endif
#ifdef FC_SELFTEST_JS
    if (strcmp(name, "js") == 0)
        return fc_sst("fc_js", fc_js_selftest() != 0);
#endif
#ifdef FC_SELFTEST_FORMS
    if (strcmp(name, "forms") == 0)
        return fc_sst("fc_forms", fc_forms_selftest() != 0);
#endif
    fprintf(stderr, "error: unknown or not-yet-implemented module '%s'\n", name);
    return -1;
}

static int fc_cli_selftest(void) {
    int fails = 0;
    if (fc_ext.module != (const char *)0) {
        int r = fc_selftest_module(fc_ext.module);
        if (r < 0)
            return FC_EXIT_USAGE;
        fprintf(stderr, "\nselftest: %s\n", r == 0 ? "PASS" : "FAIL");
        return r == 0 ? FC_EXIT_OK : 1;
    }
    fails += fc_sst("fc_base", fc_base_selftest() != 0);
#ifdef FC_SELFTEST_DOM
    fails += fc_sst("fc_dom", fc_dom_selftest() != 0);
#endif
#ifdef FC_SELFTEST_HTML
    fails += fc_sst("fc_html", fc_html_selftest() != 0);
#endif
#ifdef FC_SELFTEST_CSS
    fails += fc_sst("fc_css", fc_css_selftest() != 0);
#endif
#ifdef FC_SELFTEST_STYLE
    fails += fc_sst("fc_style", fc_style_selftest() != 0);
#endif
#ifdef FC_SELFTEST_LAYOUT
    fails += fc_sst("fc_layout", fc_layout_selftest() != 0);
#endif
#ifdef FC_SELFTEST_CANVAS
    fails += fc_sst("fc_canvas", fc_canvas_selftest() != 0);
#endif
#ifdef FC_SELFTEST_PNG
    fails += fc_sst("fc_png", fc_png_selftest() != 0);
#endif
#ifdef FC_SELFTEST_FONTS
    fails += fc_sst("fc_fonts", fc_fonts_selftest() != 0);
#endif
#ifdef FC_SELFTEST_SVG
    fails += fc_sst("fc_svg", fc_svg_selftest() != 0);
#endif
#ifdef FC_SELFTEST_IMAGE
    fails += fc_sst("fc_image", fc_image_selftest() != 0);
#endif
#ifdef FC_SELFTEST_NET
    fails += fc_sst("fc_net", fc_net_selftest(0) != 0);
#endif
#ifdef FC_SELFTEST_PAINT
    fails += fc_sst("fc_paint", fc_paint_selftest() != 0);
#endif
#ifdef FC_SELFTEST_WINDOW
    fails += fc_sst("fc_window", fc_window_selftest() != 0);
#endif
#ifdef FC_SELFTEST_JS
    fails += fc_sst("fc_js", fc_js_selftest() != 0);
#endif
#ifdef FC_SELFTEST_FORMS
    fails += fc_sst("fc_forms", fc_forms_selftest() != 0);
#endif
    fc_selftest_list(0);
    fprintf(stderr, "\nselftest: %s\n", fails == 0 ? "PASS" : "FAIL");
    return fails == 0 ? FC_EXIT_OK : 1;
}

/* ------------------------------------------------------------------ */
/* render pipeline                                                    */
/* ------------------------------------------------------------------ */

#ifdef FC_PIPELINE

static void fc_cli_bg_color(uint32_t rgba, fc_color *out) {
    out->r = (float)((rgba >> 24) & 0xFFu) / 255.0f;
    out->g = (float)((rgba >> 16) & 0xFFu) / 255.0f;
    out->b = (float)((rgba >> 8) & 0xFFu) / 255.0f;
    out->a = (float)(rgba & 0xFFu) / 255.0f;
}

static uint32_t fc_cli_canvas_height(const fc_cli_opts *opts, float content_h) {
    uint32_t canvas_h = opts->height;
    uint32_t need;
    if (!(content_h > 0.0f))
        content_h = 0.0f;
    need = (uint32_t)(content_h + 0.5f);
    if (need < 1u)
        need = 1u;
    if (fc_ext.full_page) {
        canvas_h = need;
    } else if (need > canvas_h) {
        canvas_h = need;
    }
    if (canvas_h == 0u)
        canvas_h = 1u;
    if (canvas_h > 32768u)
        canvas_h = 32768u;
    return canvas_h;
}

static int fc_cli_render_svg(const unsigned char *bytes, uint32_t len, const fc_cli_opts *opts) {
#ifdef FC_HAVE_SVG
    fc_svg_doc *svg;
    fc_canvas canvas;
    fc_color bg;
    fc_rect view;
    float sw = 0.0f, sh = 0.0f;
    uint32_t cw, ch;
    char *xml = (char *)malloc((size_t)len + 1u);
    int rc;
    if (xml == (char *)0) {
        fprintf(stderr, "error: out of memory reading SVG input\n");
        return FC_EXIT_RENDER;
    }
    memcpy(xml, bytes, len);
    xml[len] = '\0';
    svg = fc_svg_parse(xml, len);
    free(xml);
    if (svg == (fc_svg_doc *)0) {
        fprintf(stderr, "error: failed to parse SVG document\n");
        return FC_EXIT_RENDER;
    }
    if (fc_svg_size(svg, &sw, &sh) != 0 || !(sw > 0.0f) || !(sh > 0.0f)) {
        sw = (float)opts->width;
        sh = (float)opts->height;
    }
    cw = opts->width;
    ch = fc_cli_canvas_height(opts, sh);
    fc_cli_bg_color(opts->background_rgba, &bg);
    if (fc_canvas_init(&canvas, cw, ch, bg) != 0) {
        fc_svg_drop(svg);
        fprintf(stderr, "error: failed to allocate %ux%u canvas\n", cw, ch);
        return FC_EXIT_RENDER;
    }
    view = fc_rect_make(0.0f, 0.0f, sw, sh);
    fc_svg_render(svg, &canvas, &view);
    fc_svg_drop(svg);
    rc = fc_png_write(&canvas, opts->out_path);
    fc_canvas_drop(&canvas);
    if (rc != 0) {
        fprintf(stderr, "error: failed to write PNG %s\n", opts->out_path);
        return FC_EXIT_RENDER;
    }
    fprintf(stderr, "Rendered to %s\n", opts->out_path);
    return FC_EXIT_OK;
#else
    (void)bytes; (void)len; (void)opts;
    fprintf(stderr, "cplus-browser: SVG renderer is not wired yet (fc_svg Wave 1 stream W1-8)\n");
    return FC_EXIT_RENDER;
#endif
}

static int fc_cli_is_svg(const unsigned char *bytes, uint32_t len) {
    uint32_t i = 0;
    uint32_t n;
    while (i < len && (bytes[i] == ' ' || bytes[i] == '\t' || bytes[i] == '\r' || bytes[i] == '\n' || bytes[i] == 0xEF || bytes[i] == 0xBB || bytes[i] == 0xBF))
        i++;
    n = len - i;
    if (n >= 5 && memcmp(bytes + i, "<?xml", 5) == 0)
        return 1;
    if (n >= 4 && bytes[i] == '<' && (bytes[i + 1] == 's' || bytes[i + 1] == 'S') &&
        (bytes[i + 2] == 'v' || bytes[i + 2] == 'V') && (bytes[i + 3] == 'g' || bytes[i + 3] == 'G'))
        return 1;
    return 0;
}

/* Modern pages (viewport meta, external stylesheets, external scripts) are
 * laid out with browser semantics.  The static Falco snapshot corpus has
 * none of those markers and keeps the legacy compatibility layout it was
 * captured with. */
static int fc_cli_doc_prefers_standards(const fc_document *doc) {
    uint32_t count;
    uint32_t i;
    if (doc == (const fc_document *)0)
        return 0;
    count = fc_dom_count(doc);
    for (i = 0u; i < count; i++) {
        const fc_node *n = fc_dom_node(doc, i);
        const char *tag;
        if (n == (const fc_node *)0 || n->kind != FC_NODE_ELEMENT)
            continue;
        tag = fc_dom_tag(doc, i);
        if (tag == (const char *)0)
            continue;
        if (strcmp(tag, "meta") == 0) {
            const char *name = fc_dom_get_attr(doc, i, "name");
            if (name != (const char *)0 && strcmp(name, "viewport") == 0)
                return 1;
        } else if (strcmp(tag, "link") == 0) {
            if (fc_dom_get_attr(doc, i, "href") != (const char *)0)
                return 1;
        } else if (strcmp(tag, "script") == 0) {
            if (fc_dom_get_attr(doc, i, "src") != (const char *)0)
                return 1;
        }
    }
    return 0;
}

static int fc_cli_load_css(
#ifdef FC_HAVE_SUBRES
                           fc_subres_ctx *subres,
#endif
                           const fc_cli_opts *opts, const fc_document *doc,
                           const char *doc_url,
                           char **out_css, uint32_t *out_len) {
    uint32_t cap = 4096u;
    uint32_t n;
    uint32_t len;
    char *css = (char *)malloc(cap);
    if (css == (char *)0)
        return -1;
    css[0] = '\0';
#ifdef FC_HAVE_SUBRES
    if (subres != (fc_subres_ctx *)0) {
        char * CPLUS_NULLABLE combined = (char * CPLUS_NULLABLE)0;
        uint32_t combined_len = 0u;
        if (fc_subres_collect_css(subres, doc, doc_url, &combined, &combined_len) != 0 ||
            combined == (char *)0) {
            free(css);
            return -1;
        }
        free(css);
        css = combined;
        len = combined_len;
    } else
#endif
    {
        n = fc_html_collect_style(doc, css, cap);
        if (n >= cap) {
            free(css);
            cap = n + 1u;
            css = (char *)malloc(cap);
            if (css == (char *)0)
                return -1;
            n = fc_html_collect_style(doc, css, cap);
            if (n >= cap)
                n = cap - 1u;
        }
        css[n] = '\0';
        len = n;
    }
    if (opts->css_path != (const char *)0) {
        unsigned char * CPLUS_NULLABLE extra = (unsigned char * CPLUS_NULLABLE)0;
        uint32_t extra_len = 0;
        if (fc_net_read_file(opts->css_path, &extra, &extra_len) != 0) {
            fprintf(stderr, "warning: failed to read CSS file %s\n", opts->css_path);
        } else if (extra != (unsigned char *)0) {
            char *ncss = (char *)malloc((size_t)len + (size_t)extra_len + 2u);
            if (ncss == (char *)0) {
                free(extra);
                free(css);
                return -1;
            }
            if (len > 0u)
                memcpy(ncss, css, len);
            ncss[len] = '\n';
            if (extra_len > 0u)
                memcpy(ncss + len + 1u, extra, extra_len);
            len += 1u + extra_len;
            ncss[len] = '\0';
            free(extra);
            free(css);
            css = ncss;
        }
    }
    *out_css = css;
    *out_len = len;
    return 0;
}


#ifdef FC_HAVE_NET
static void fc_cli_prefetch_add(char **urls, uint32_t *count, uint32_t cap, const char *raw) {
    char abs[2048];
    const char *u;
    uint32_t i;
    if (raw == (const char *)0 || raw[0] == '\0')
        return;
    if (strncasecmp(raw, "data:", 5u) == 0 || strncasecmp(raw, "javascript:", 11u) == 0 ||
        strncasecmp(raw, "about:", 6u) == 0 || strncasecmp(raw, "blob:", 5u) == 0)
        return;
    u = raw;
    if (strncasecmp(raw, "http://", 7u) != 0 && strncasecmp(raw, "https://", 8u) != 0) {
        if (strncasecmp(raw, "//", 2u) == 0) {
            snprintf(abs, sizeof(abs), "https:%s", raw);
            u = abs;
        } else if (raw[0] == '/' || raw[0] == '#' || raw[0] == '?') {
            return;
        } else {
            return;
        }
    }
    if (*count >= cap)
        return;
    for (i = 0u; i < *count; i++) {
        if (strcmp(urls[i], u) == 0)
            return;
    }
    {
        size_t n = strlen(u);
        char *copy = (char *)malloc(n + 1u);
        if (copy == (char *)0)
            return;
        memcpy(copy, u, n + 1u);
        urls[*count] = copy;
        (*count)++;
    }
}

static void fc_cli_prefetch_document(const fc_document *doc, const char *input) {
    char **urls;
    uint32_t count = 0u;
    uint32_t cap = 96u;
    uint32_t i;
    uint32_t n;
    char base[2048];
    int have_base = 0;
    if (doc == (const fc_document *)0 || fc_net_prefetch_available() == 0)
        return;
    if (input != (const char *)0 && fc_net_is_url(input)) {
        snprintf(base, sizeof(base), "%s", input);
        have_base = 1;
    }
    urls = (char **)malloc((size_t)cap * sizeof(char *));
    if (urls == (char **)0)
        return;
    n = fc_dom_count(doc);
    for (i = 0u; i < n; i++) {
        const fc_node *node = fc_dom_node(doc, i);
        const char *tag;
        if (node == (const fc_node *)0 || node->kind != FC_NODE_ELEMENT)
            continue;
        tag = fc_dom_tag(doc, i);
        if (tag == (const char *)0)
            continue;
        if (strcasecmp(tag, "script") == 0) {
            const char *src = fc_dom_get_attr(doc, i, "src");
            if (src != (const char *)0 && src[0] != '\0') {
                char abs[2048];
                if (have_base && fc_net_resolve_url(base, src, abs, (uint32_t)sizeof(abs)) == 0)
                    fc_cli_prefetch_add(urls, &count, cap, abs);
                else
                    fc_cli_prefetch_add(urls, &count, cap, src);
            }
        } else if (strcasecmp(tag, "link") == 0) {
            const char *rel = fc_dom_get_attr(doc, i, "rel");
            const char *href = fc_dom_get_attr(doc, i, "href");
            if (rel != (const char *)0 && href != (const char *)0 &&
                strstr(rel, "stylesheet") != (const char *)0) {
                char abs[2048];
                if (have_base && fc_net_resolve_url(base, href, abs, (uint32_t)sizeof(abs)) == 0)
                    fc_cli_prefetch_add(urls, &count, cap, abs);
                else
                    fc_cli_prefetch_add(urls, &count, cap, href);
            }
        } else if (strcasecmp(tag, "img") == 0) {
            const char *src = fc_dom_get_attr(doc, i, "src");
            const char *srcset = fc_dom_get_attr(doc, i, "srcset");
            char pick[1024];
            char abs[2048];
            pick[0] = '\0';
            if (srcset != (const char *)0 && srcset[0] != '\0') {
                const char *q = srcset;
                size_t k = 0u;
                while (*q == ' ' || *q == '\t' || *q == '\n')
                    q++;
                while (*q != '\0' && *q != ',' && *q != ' ' && *q != '\t' && *q != '\n' && k + 1u < sizeof(pick))
                    pick[k++] = *q++;
                pick[k] = '\0';
            }
            if (pick[0] == '\0' && src != (const char *)0)
                snprintf(pick, sizeof(pick), "%s", src);
            if (have_base && fc_net_resolve_url(base, pick, abs, (uint32_t)sizeof(abs)) == 0)
                fc_cli_prefetch_add(urls, &count, cap, abs);
            else
                fc_cli_prefetch_add(urls, &count, cap, pick);
        } else if (strcasecmp(tag, "source") == 0) {
            const char *srcset = fc_dom_get_attr(doc, i, "srcset");
            if (srcset != (const char *)0 && srcset[0] != '\0') {
                char pick[1024];
                char abs[2048];
                const char *q = srcset;
                size_t k = 0u;
                while (*q == ' ' || *q == '\t' || *q == '\n')
                    q++;
                while (*q != '\0' && *q != ',' && *q != ' ' && *q != '\t' && *q != '\n' && k + 1u < sizeof(pick))
                    pick[k++] = *q++;
                pick[k] = '\0';
                if (pick[0] != '\0') {
                    if (have_base && fc_net_resolve_url(base, pick, abs, (uint32_t)sizeof(abs)) == 0)
                        fc_cli_prefetch_add(urls, &count, cap, abs);
                    else
                        fc_cli_prefetch_add(urls, &count, cap, pick);
                }
            }
        }
    }
    if (count > 1u)
        fc_net_prefetch_urls((const char **)urls, count);
    for (i = 0u; i < count; i++)
        free(urls[i]);
    free(urls);
}
#endif


#ifdef FC_HAVE_NET
static void fc_cli_prefetch_css(const char *css, uint32_t css_len, const char *input) {
    char **urls;
    uint32_t count = 0u;
    uint32_t cap = 96u;
    uint32_t i;
    char base[2048];
    int have_base = 0;
    if (css == (const char *)0 || css_len == 0u || fc_net_prefetch_available() == 0)
        return;
    if (input != (const char *)0 && fc_net_is_url(input)) {
        snprintf(base, sizeof(base), "%s", input);
        have_base = 1;
    }
    urls = (char **)malloc((size_t)cap * sizeof(char *));
    if (urls == (char **)0)
        return;
    i = 0u;
    while (i + 4u <= css_len && count < cap) {
        if ((css[i] == 'u' || css[i] == 'U') && (css[i + 1u] == 'r' || css[i + 1u] == 'R') &&
            (css[i + 2u] == 'l' || css[i + 2u] == 'L') && css[i + 3u] == '(') {
            uint32_t a = i + 4u;
            uint32_t b;
            char raw[2048];
            char abs[2048];
            uint32_t n;
            while (a < css_len && (css[a] == ' ' || css[a] == '\t' || css[a] == '\n' || css[a] == '\r' || css[a] == '\'' || css[a] == '"'))
                a++;
            b = a;
            while (b < css_len && css[b] != ')' && css[b] != '\'' && css[b] != '"' && css[b] != ' ' && css[b] != '\t' && css[b] != '\n' && css[b] != '\r')
                b++;
            n = b - a;
            if (n > 0u && n < sizeof(raw)) {
                memcpy(raw, css + a, n);
                raw[n] = '\0';
                if (raw[0] != '#' && strncasecmp(raw, "data:", 5u) != 0 &&
                    strncasecmp(raw, "about:", 6u) != 0) {
                    if (have_base && fc_net_resolve_url(base, raw, abs, (uint32_t)sizeof(abs)) == 0)
                        fc_cli_prefetch_add(urls, &count, cap, abs);
                    else
                        fc_cli_prefetch_add(urls, &count, cap, raw);
                }
            }
            i = b < css_len ? b + 1u : css_len;
            continue;
        }
        i++;
    }
    if (count > 1u)
        fc_net_prefetch_urls((const char **)urls, count);
    for (i = 0u; i < count; i++)
        free(urls[i]);
    free(urls);
}
#endif

static int fc_cli_render_html(const unsigned char *bytes, uint32_t bytes_len,
                              const fc_cli_opts *opts, const char *doc_url) {
    fc_intern intern;
    fc_document doc;
    fc_html_error herr;
    char * CPLUS_NULLABLE utf8 = (char * CPLUS_NULLABLE)0;
    uint32_t utf8_len = 0;
    char * CPLUS_NULLABLE css = (char * CPLUS_NULLABLE)0;
    uint32_t css_len = 0;
    fc_stylesheet sheet;
    fc_style_set styles;
    fc_layout layout;
    fc_canvas canvas;
    fc_font_db fonts;
    int have_fonts = 0;
    fc_paint_ctx pctx;
    fc_color bg;
    uint32_t canvas_h;
    float content_h;
    int rc = FC_EXIT_RENDER;
    int dom_ready = 0;
    int standards = 0;
#ifdef FC_HAVE_SUBRES
    fc_subres_ctx *subres = (fc_subres_ctx *)0;
#endif

    memset(&sheet, 0, sizeof(sheet));
    memset(&styles, 0, sizeof(styles));
    memset(&layout, 0, sizeof(layout));
    memset(&fonts, 0, sizeof(fonts));
    if (fc_intern_init(&intern) != 0) {
        fprintf(stderr, "error: failed to initialise string intern table\n");
        return FC_EXIT_RENDER;
    }
    if (fc_dom_init(&doc, &intern) != 0) {
        fprintf(stderr, "error: failed to initialise DOM\n");
        fc_intern_drop(&intern);
        return FC_EXIT_RENDER;
    }
    dom_ready = 1;

    if (fc_html_decode(bytes, bytes_len, (const char *)0, &utf8, &utf8_len) != 0) {
        fprintf(stderr, "error: failed to decode HTML input\n");
        goto done;
    }
    fc_prof_mark("html_decode");
    memset(&herr, 0, sizeof(herr));
    if (fc_html_parse(&doc, (const unsigned char *)utf8, utf8_len, (const char *)0, &herr) != 0) {
        fprintf(stderr, "error: HTML parse failed at %u:%u: %s\n",
                herr.line, herr.column,
                herr.message != (const char *)0 ? herr.message : "parse error");
        goto done;
    }
    fc_prof_mark("html_parse");
#ifdef FC_HAVE_NET
    fc_cli_prefetch_document(&doc, opts->input);
#endif
    fc_prof_mark("prefetch");
#ifdef FC_HAVE_BINDINGS
    {
        fc_binding_ctx bctx;
        fc_js_vm *jsvm = fc_js_vm_new((fc_js_host *)0);
        if (jsvm != (fc_js_vm *)0) {
            memset(&bctx, 0, sizeof(bctx));
            bctx.vm = jsvm;
            bctx.doc = &doc;
            bctx.intern = &intern;
            bctx.base_url = opts->input;
            fc_net_opts_default(&bctx.net_opts);
            if (fc_bindings_attach(&bctx) == 0) {
                fc_bindings_run_document_scripts(&bctx);
                fc_bindings_detach(&bctx);
            }
            fc_js_vm_drop(jsvm);
        }
    }
#endif
    fc_prof_mark("bindings");
#ifdef FC_HAVE_SUBRES
    subres = fc_subres_create(opts->width, opts->height);
#endif
    if (fc_cli_load_css(
#ifdef FC_HAVE_SUBRES
            subres,
#endif
            opts, &doc, doc_url, &css, &css_len) != 0) {
        fprintf(stderr, "error: failed to assemble CSS\n");
        goto done;
    }
    fc_prof_mark("css_load");
#ifdef FC_HAVE_NET
    fc_cli_prefetch_css(css, css_len, opts->input);
#endif
    fc_prof_mark("prefetch_css");
    standards = fc_cli_doc_prefers_standards(&doc);
#ifdef FC_HAVE_SUBRES
    if (subres != (fc_subres_ctx *)0 && fc_subres_request_count(subres) > 0)
        standards = 1;
#endif
    fc_style_set_standards(standards);
    fc_css_set_debug_fidelity(standards == 0 ? 1 : 0);
    if (fc_css_parse(&sheet, &intern, css != (char *)0 ? css : "", css_len,
                     opts->width, opts->height) != 0) {
        fprintf(stderr, "error: CSS parse failed\n");
        goto done;
    }
    fc_prof_mark("css_parse");
    if (fc_style_compute(&styles, &doc, &sheet, (const char *)0, opts->width, opts->height) != 0) {
        fprintf(stderr, "error: style computation failed\n");
        goto done;
    }
    fc_prof_mark("style");
#ifdef FC_HAVE_SUBRES
    if (subres != (fc_subres_ctx *)0) {
        fc_subres_prepare_images(subres, &doc, css != (char *)0 ? css : "", css_len);
        fc_subres_prepare_fonts(subres, css != (char *)0 ? css : "", css_len);
    }
#endif
    fc_prof_mark("subres_prep");
    fc_layout_set_debug_fidelity(standards == 0 ? 1 : 0);
    fc_layout_set_standards(standards);
    if (fc_layout_run(&layout, &doc, &styles, opts->width, opts->height, &intern) != 0) {
        fprintf(stderr, "error: layout failed\n");
        goto done;
    }
    fc_prof_mark("layout");
    content_h = fc_layout_content_height(&layout);
    canvas_h = fc_cli_canvas_height(opts, content_h);
    fc_cli_bg_color(opts->background_rgba, &bg);
    if (fc_canvas_init(&canvas, opts->width, canvas_h, bg) != 0) {
        fprintf(stderr, "error: failed to allocate %ux%u canvas\n", opts->width, canvas_h);
        goto done;
    }
    fc_prof_mark("canvas_init");
#ifdef FC_HAVE_FONTS
    if (fc_fonts_init(&fonts) == 0)
        have_fonts = 1;
#endif
    fc_prof_mark("fonts_init");
    memset(&pctx, 0, sizeof(pctx));
    pctx.doc = &doc;
    pctx.styles = &styles;
    pctx.layout = &layout;
    pctx.fonts = have_fonts ? &fonts : (fc_font_db *)0;
#ifdef FC_HAVE_SUBRES
    pctx.images = subres != (fc_subres_ctx *)0 ? fc_subres_image_cache(subres) : (fc_image_cache *)0;
    if (subres != (fc_subres_ctx *)0 && have_fonts)
        fc_subres_apply_fonts(subres, &fonts);
#else
    pctx.images = (fc_image_cache *)0;
#endif
    pctx.canvas = &canvas;
    fc_prof_mark("paint_setup");
    if (fc_paint_render(&pctx) != 0) {
        fprintf(stderr, "error: paint failed\n");
    } else {
        fc_prof_mark("paint");
        if (fc_png_write(&canvas, opts->out_path) != 0) {
            fprintf(stderr, "error: failed to write PNG %s\n", opts->out_path);
        } else {
            fc_prof_mark("png");
            fprintf(stderr, "Rendered to %s (%ux%u)\n", opts->out_path, opts->width, canvas_h);
            rc = FC_EXIT_OK;
        }
    }
#ifdef FC_HAVE_FONTS
    if (have_fonts) {
        fc_fonts_drop(&fonts);
        have_fonts = 0;
    }
#endif
    fc_canvas_drop(&canvas);

done:
#ifdef FC_HAVE_SUBRES
    if (subres != (fc_subres_ctx *)0) {
        fc_subres_drop(cplus_move(subres));
        subres = (fc_subres_ctx *)0;
    }
#endif
    if (dom_ready) {
        fc_layout_drop(&layout);
        fc_style_drop(&styles);
        fc_css_drop(&sheet);
        fc_dom_drop(&doc);
    }
    fc_intern_drop(&intern);
    if (utf8 != (char *)0)
        free(utf8);
    if (css != (char *)0)
        free(css);
    return rc;
}

static int fc_cli_render(const fc_cli_opts *opts) {
    const char *input = opts->input;
    char * CPLUS_NULLABLE clean = (char * CPLUS_NULLABLE)0;
    size_t in_len;
    const char *frag;
    unsigned char * CPLUS_NULLABLE bytes = (unsigned char * CPLUS_NULLABLE)0;
    uint32_t bytes_len = 0;
    int owned = 0;
    fc_http_response resp;
    int have_resp = 0;
    int rc = FC_EXIT_RENDER;

    fc_prof_reset();
    if (input == (const char *)0 || *input == '\0') {
        fprintf(stderr, "error: missing input file or URL\n");
        return FC_EXIT_USAGE;
    }
    in_len = strlen(input);
    frag = strchr(input, '#');
    if (frag != (const char *)0) {
        size_t cut = (size_t)(frag - input);
        clean = (char *)malloc(cut + 1u);
        if (clean == (char *)0) {
            fprintf(stderr, "error: out of memory\n");
            return FC_EXIT_RENDER;
        }
        memcpy(clean, input, cut);
        clean[cut] = '\0';
        fprintf(stderr, "[cplus-browser] stripping URL fragment: %s\n", frag);
        input = clean;
        in_len = cut;
    }
    (void)in_len;

    if (fc_net_is_url(input)) {
        fc_net_opts nopts;
        fc_net_opts_default(&nopts);
        memset(&resp, 0, sizeof(resp));
        if (fc_net_fetch(input, &nopts, (fc_cookie_jar *)0, &resp) != 0) {
            fprintf(stderr, "error: failed to fetch %s\n", input);
            rc = FC_EXIT_INPUT;
            goto out;
        }
        have_resp = 1;
        if (resp.status >= 400 || resp.status == 0) {
            fprintf(stderr, "error: failed to fetch %s (HTTP %d)\n", input, resp.status);
            rc = FC_EXIT_INPUT;
            goto out;
        }
        if (resp.body == (unsigned char *)0 || resp.body_len == 0u) {
            fprintf(stderr, "error: empty response from %s (HTTP %d)\n", input, resp.status);
            rc = FC_EXIT_INPUT;
            goto out;
        }
        bytes = resp.body;
        bytes_len = resp.body_len;
    } else {
        if (fc_net_read_file(input, &bytes, &bytes_len) != 0 || bytes == (unsigned char *)0) {
            fprintf(stderr, "error: failed to read %s\n", input);
            rc = FC_EXIT_INPUT;
            goto out;
        }
        owned = 1;
        if (bytes_len == 0u) {
            fprintf(stderr, "error: empty input file %s\n", input);
            rc = FC_EXIT_INPUT;
            goto out;
        }
    }

    fc_prof_mark("fetch");
    if (fc_cli_is_svg(bytes, bytes_len)) {
        rc = fc_cli_render_svg(bytes, bytes_len, opts);
        goto out;
    }
    rc = fc_cli_render_html(bytes, bytes_len, opts, input);

out:
    if (have_resp)
        fc_net_response_drop(&resp);
    if (owned && bytes != (unsigned char *)0)
        free(bytes);
    if (clean != (char *)0)
        free(clean);
    return rc;
}

#else /* !FC_PIPELINE */

static int fc_cli_render(const fc_cli_opts *opts) {
    fprintf(stderr, "cplus-browser: render pipeline is not wired yet (Wave 0 scaffold; arrives in Wave 1)\n");
    fprintf(stderr, "  input: %s\n  out:   %s\n  viewport: %ux%u\n",
            opts->input, opts->out_path, opts->width, opts->height);
    if (fc_ext.full_page)
        fprintf(stderr, "  full-page: on\n");
    return FC_EXIT_RENDER;
}

#endif /* FC_PIPELINE */

/* ------------------------------------------------------------------ */
/* open (window)                                                      */
/* ------------------------------------------------------------------ */

static int fc_cli_open(const fc_cli_opts *opts) {
#ifdef FC_HAVE_WINDOW
    fc_window_opts wopts;
    char title[512];
    if (opts->input == (const char *)0 || opts->input[0] == '\0') {
        fprintf(stderr, "error: missing input file or URL\n");
        return FC_EXIT_USAGE;
    }
#ifdef FC_HAVE_NET
    if (!fc_net_is_url(opts->input)) {
        unsigned char * CPLUS_NULLABLE probe = (unsigned char * CPLUS_NULLABLE)0;
        uint32_t probe_len = 0u;
        if (fc_net_read_file(opts->input, &probe, &probe_len) != 0) {
            fprintf(stderr, "error: failed to read %s\n", opts->input);
            return FC_EXIT_INPUT;
        }
        if (probe != (unsigned char *)0)
            free(probe);
    }
#endif
    memset(&wopts, 0, sizeof(wopts));
    if (fc_window_display_available() != 0) {
        fprintf(stderr, "cplus-browser: no display available for an interactive window\n");
        return FC_EXIT_WINDOW;
    }
    snprintf(title, sizeof(title), "cplus-browser — %s", opts->input != (const char *)0 ? opts->input : "");
    title[sizeof(title) - 1u] = '\0';
    wopts.title = title;
    wopts.url = opts->input;
    wopts.width = opts->width;
    wopts.height = opts->height;
    wopts.background_rgba = opts->background_rgba;
    if (fc_window_open(&wopts) != 0) {
        fprintf(stderr, "cplus-browser: window failed for %s\n", opts->input);
        return FC_EXIT_WINDOW;
    }
    return FC_EXIT_OK;
#else
    fprintf(stderr, "cplus-browser: interactive window is not wired yet (Wave 0 scaffold; arrives in Wave 2)\n");
    fprintf(stderr, "  input: %s\n  viewport: %ux%u\n", opts->input, opts->width, opts->height);
    return FC_EXIT_WINDOW;
#endif
}

#ifdef FC_HAVE_BINDINGS
static int fc_cli_js_run(const char *path) {
    fc_binding_ctx bctx;
    fc_js_vm *jsvm;
    int rc;
    if (path == (const char *)0 || path[0] == '\0') {
        fprintf(stderr, "error: --js-run needs a script path\n");
        return FC_EXIT_USAGE;
    }
    jsvm = fc_js_vm_new((fc_js_host *)0);
    if (jsvm == (fc_js_vm *)0) {
        fprintf(stderr, "error: failed to create JS VM\n");
        return FC_EXIT_RENDER;
    }
    memset(&bctx, 0, sizeof(bctx));
    bctx.vm = jsvm;
    bctx.base_url = path;
    fc_net_opts_default(&bctx.net_opts);
    rc = fc_bindings_run_file(&bctx, path);
    fc_js_vm_drop(jsvm);
    if (rc != 0) {
        fprintf(stderr, "error: script failed: %s\n", path);
        return FC_EXIT_RENDER;
    }
    return FC_EXIT_OK;
}
#endif

int fc_cli_run(const fc_cli_opts *opts) {
    if (opts == (const fc_cli_opts *)0)
        return FC_EXIT_USAGE;
#ifdef FC_HAVE_BINDINGS
    if (fc_ext.js_run != (const char *)0)
        return fc_cli_js_run(fc_ext.js_run);
#endif
    switch (opts->command) {
    case FC_CMD_VERSION:
        printf("cplus-browser %s (Falco 1.0.0 port, C+ 0.4.0)\n", fc_version());
        return FC_EXIT_OK;
    case FC_CMD_HELP:
        fc_cli_usage(stdout);
        return FC_EXIT_OK;
    case FC_CMD_SELFTEST:
        return fc_cli_selftest();
    case FC_CMD_RENDER:
        if (opts->window)
            return fc_cli_open(opts);
        return fc_cli_render(opts);
    case FC_CMD_OPEN:
        return fc_cli_open(opts);
    default:
        fc_cli_usage(stderr);
        return FC_EXIT_USAGE;
    }
}
