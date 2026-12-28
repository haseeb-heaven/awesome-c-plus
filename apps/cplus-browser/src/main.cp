/* main.cp — cplus-browser CLI entry point (Wave 0 scaffold).
 *
 * cplus-browser is the C+ port of Falco (poxk/Falco): a from-scratch browser
 * engine that parses HTML/CSS/JS/SVG, lays out, paints and writes a PNG or
 * opens an interactive window.  Wave 0 ships the CLI contract, the frozen
 * module headers (src/include/fc_*.hp) and the base module; the render
 * pipeline arrives in Wave 1 and the JS/window modules in Wave 2.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "include/fc_base.hp"
#include "include/fc_cli.hp"

static const char *FC_USAGE =
    "cplus-browser — a tiny browser engine in C+ (port of Falco)\n"
    "\n"
    "USAGE\n"
    "  cplus-browser render <url|file> [OPTIONS]\n"
    "  cplus-browser open <url|file> [OPTIONS]\n"
    "  cplus-browser --selftest\n"
    "  cplus-browser --version | -V\n"
    "  cplus-browser --help | -h\n"
    "\n"
    "COMMANDS\n"
    "  render <url|file>   Render a page to a PNG file.\n"
    "  open <url|file>     Open a live interactive window (Wave 2).\n"
    "  --selftest          Run the built-in module self-tests.\n"
    "  --version           Print the version.\n"
    "  --help              Show this help.\n"
    "\n"
    "OPTIONS\n"
    "  -o, --out <path>    Output PNG path (default: cplus-browser.png).\n"
    "  --width <px>        Viewport width (default: 1200).\n"
    "  --height <px>       Viewport height (default: 800).\n"
    "  --bg <hex>          Background colour 0xRRGGBBAA (default: 0xFFFFFFFF).\n"
    "  --css <path>        External CSS file merged above <style> tags.\n"
    "\n"
    "EXAMPLES\n"
    "  cplus-browser render page.html -o page.png\n"
    "  cplus-browser render http://127.0.0.1:8080/page.html --width 800 -o page.png\n"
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

int fc_cli_parse(int argc, char **argv, fc_cli_opts *out) {
    int i;
    memset(out, 0, sizeof(*out));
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
            return 0;
        }
        if (strcmp(a, "render") == 0) {
            out->command = FC_CMD_RENDER;
            continue;
        }
        if (strcmp(a, "open") == 0) {
            out->command = FC_CMD_OPEN;
            out->window = 1;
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

static int fc_cli_selftest(void) {
    int fails = fc_base_selftest();
    fprintf(stderr, "\n");
    fprintf(stderr, "module contracts (headers frozen in Wave 0):\n");
    fprintf(stderr, "  fc_base      implemented (arena, intern, colour, rect)\n");
    fprintf(stderr, "  fc_dom       Wave 1 stream W1-2\n");
    fprintf(stderr, "  fc_html      Wave 1 stream W1-2\n");
    fprintf(stderr, "  fc_css       Wave 1 stream W1-3/W1-4\n");
    fprintf(stderr, "  fc_style     Wave 1 stream W1-4\n");
    fprintf(stderr, "  fc_layout    Wave 1 stream W1-6\n");
    fprintf(stderr, "  fc_paint     Wave 1 stream W1-7\n");
    fprintf(stderr, "  fc_fonts     Wave 1 stream W1-5\n");
    fprintf(stderr, "  fc_canvas    Wave 1 stream W1-1\n");
    fprintf(stderr, "  fc_png       Wave 1 stream W1-1\n");
    fprintf(stderr, "  fc_svg       Wave 1 stream W1-8\n");
    fprintf(stderr, "  fc_image     Wave 1 stream W1-8\n");
    fprintf(stderr, "  fc_net       Wave 1 stream W1-9\n");
    fprintf(stderr, "  fc_js        Wave 2\n");
    fprintf(stderr, "  fc_bindings  Wave 2\n");
    fprintf(stderr, "  fc_window    Wave 2\n");
    fprintf(stderr, "  fc_forms     Wave 2\n");
    fprintf(stderr, "  fc_wasm      Wave 2\n");
    fprintf(stderr, "  fc_webapi    Wave 2\n");
    fprintf(stderr, "  fc_webruntime Wave 2\n");
    fprintf(stderr, "  fc_security  Wave 2\n");
    fprintf(stderr, "  fc_media     Wave 2\n");
    fprintf(stderr, "\nselftest: %s\n", fails == 0 ? "PASS" : "FAIL");
    return fails == 0 ? FC_EXIT_OK : 1;
}

int fc_cli_run(const fc_cli_opts *opts) {
    if (opts == (const fc_cli_opts *)0)
        return FC_EXIT_USAGE;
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
        fprintf(stderr, "cplus-browser: render pipeline is not wired yet (Wave 0 scaffold; arrives in Wave 1)\n");
        fprintf(stderr, "  input: %s\n  out:   %s\n  viewport: %ux%u\n",
                opts->input, opts->out_path, opts->width, opts->height);
        return FC_EXIT_RENDER;
    case FC_CMD_OPEN:
        fprintf(stderr, "cplus-browser: interactive window is not wired yet (Wave 0 scaffold; arrives in Wave 2)\n");
        fprintf(stderr, "  input: %s\n  viewport: %ux%u\n", opts->input, opts->width, opts->height);
        return FC_EXIT_WINDOW;
    default:
        fc_cli_usage(stderr);
        return FC_EXIT_USAGE;
    }
}

int main(int argc, char **argv) {
    fc_cli_opts opts;
    if (fc_cli_parse(argc, argv, &opts) != 0) {
        fprintf(stderr, "error: invalid arguments\n\n");
        fc_cli_usage(stderr);
        return FC_EXIT_USAGE;
    }
    return fc_cli_run(&opts);
}
