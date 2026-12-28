/* main.cp — cplus-browser-agent entry point and Wave 0 command dispatch.
 *
 * cplus-browser-agent is the Modern C+ port of context-dot-dev/blood-browser
 * (headless browser + static scraper), pinned at v0.1.1. See
 * docs/plans/blood-browser-port.md for the wave plan and module boundaries.
 *
 * Wave 0 status: only `help`, `version`, `doctor` and `--selftest` are real;
 * every rendering / extraction command prints an honest "not implemented yet"
 * and exits 1 until the Wave 1 streams land their implementations in
 * src/{base,raster,dom,html,css,fonts,layout,paint,extract,net,cli}.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <unistd.h>
#include <sys/utsname.h>
#include <cplus/cplus.h>

#include "include/cb_base.hp"
#include "include/cb_dom.hp"
#include "include/cb_html.hp"
#include "include/cb_css.hp"
#include "include/cb_layout.hp"
#include "include/cb_paint.hp"
#include "include/cb_raster.hp"
#include "include/cb_fonts.hp"
#include "include/cb_extract.hp"
#include "include/cb_net.hp"
#include "include/cb_cli.hp"
#include "include/cb_js.hp"
#include "include/cb_print.hp"

#define CB_NOT_IMPLEMENTED_EXIT 1

static const char *CB_HELP_TEXT =
    "cplus-browser-agent COMMAND [OPTIONS] URL ...\n"
    "  html: page markup; text: plain text\n"
    "  links: links as JSON; metadata: document metadata as JSON\n"
    "  markdown: readable Markdown; tables --format json|csv\n"
    "  extract --spec JSON; screenshot: PNG or JPEG\n"
    "  doctor: check the host; version: print version; help: show this help\n"
    "  pdf: print to PDF; eval: run JavaScript; render: multiple outputs as JSON\n"
    "  serve: HTTP API; mcp: MCP over stdio; agent: drive a model; run FILE.js\n"
    "  reference: environment and job errors as JSON\n"
    "  selftest: run built-in module self-checks (--selftest)\n"
    "URLs default to https:// (http:// for localhost). Use --html instead for literal HTML.\n"
    "\n"
    "Usage: cplus-browser-agent [OPTIONS] [URL]...\n"
    "Options:\n"
    "  -o, --output <OUTPUT>       File, or - for stdout (default)\n"
    "  -j, --concurrency <N>       Parallel pages, 1..64 (default 4)\n"
    "      --html <HTML>           Use literal HTML; URL sets the base\n"
    "      --viewport <WxH>        Viewport in CSS pixels (1280x720)\n"
    "      --width <W> --height <H> --scale <S>\n"
    "      --full-page             Capture the whole page\n"
    "      --selector <SEL>        Limit output to a CSS selector\n"
    "      --format <FMT>          Screenshot: png or jpeg; tables: json or csv\n"
    "      --quality <Q>            JPEG quality 1..100 (80)\n"
    "      --transparent           Keep transparent background\n"
    "      --no-links --no-images --prefer-markdown --main-only\n"
    "      --wait-until <W> --wait-for <SEL> --delay-ms <MS> --timeout <MS>\n"
    "  -H, --header <H> -b, --cookie <C> --cookie-file <F> --cookie-jar <F>\n"
    "  -A, --user-agent <UA> --language <L> --proxy <URL> --no-proxy <LIST>\n"
    "      --insecure --no-javascript --dark --block <KIND>\n"
    "      --script <JS> --spec <JSON> --actions <JSON> --outputs <LIST>\n"
    "      --clock-ms <MS> --seed <TEXT> --timezone <TZ>\n"
    "      --sync --json --timings\n"
    "\n"
    "Wave 0: help, version, doctor and --selftest are implemented; the\n"
    "scraping and rendering commands report \"not implemented yet\" (exit 1)\n"
    "until the Wave 1 streams land.\n"
    "\n"
    "Exit: 0 success, 2 usage, 3 I/O, 4 load or policy, 5 timeout, 6 render or worker.\n";

static const char *CB_COMMANDS_IMPLEMENTED[] = {"doctor", "version", "help", "selftest", NULL};
static const char *CB_COMMANDS_WAVE1[] = {"html",   "text",  "links",    "metadata", "markdown",
                                          "extract", "tables", "screenshot", NULL};
static const char *CB_COMMANDS_LATER[] = {"pdf",     "eval", "render", "serve", "mcp",
                                          "agent",   "run",  "reference", NULL};

static int cb_in_list(const char *s, const char **list) {
    uint32_t i;
    if (!s) return 0;
    for (i = 0; list[i] != NULL; i++) {
        if (strcmp(s, list[i]) == 0) return 1;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* --selftest                                                          */
/* ------------------------------------------------------------------ */

typedef struct CbSelfState {
    int passed;
    int failed;
} CbSelfState;

static void cb_self_check(CbSelfState *st, int cond, const char *name) {
    if (cond) {
        st->passed++;
    } else {
        st->failed++;
        fprintf(stderr, "selftest: FAIL %s\n", name);
    }
}

static int cb_run_selftest(void) {
    CbSelfState st;
    CbArena arena;
    CbIntern intern;
    CbBuf buf;
    void *p1;
    void *p2;
    uint32_t id_a, id_b, id_c, id_empty;
    CbRect r;
    CbAffine t, s, m;

    st.passed = 0;
    st.failed = 0;

    cb_self_check(&st, strcmp(CB_NAME, "cplus-browser-agent") == 0, "name constant");
    cb_self_check(&st, strncmp(CB_VERSION_BANNER, "cplus-browser-agent ", 20) == 0,
                  "version banner");

    cb_self_check(&st, cb_arena_init(&arena, 64) == 0, "arena init");
    p1 = cb_arena_alloc(&arena, 3, 1);
    p2 = cb_arena_alloc(&arena, 8, 8);
    cb_self_check(&st, p1 != NULL && p2 != NULL, "arena alloc");
    cb_self_check(&st, ((uintptr_t)p2 % 8u) == 0, "arena alignment");
    cb_self_check(&st, arena.used >= 11, "arena accounting");
    cb_arena_reset(&arena);
    cb_self_check(&st, arena.used == 0, "arena reset");
    cb_arena_drop(&arena);
    cb_self_check(&st, arena.data == NULL && arena.capacity == 0, "arena drop");

    cb_self_check(&st, cb_intern_init(&intern, 256) == 0, "intern init");
    id_empty = cb_intern_get(&intern, "");
    id_a = cb_intern_get(&intern, "div");
    id_b = cb_intern_get(&intern, "div");
    id_c = cb_intern_get(&intern, "span");
    cb_self_check(&st, id_empty == 0, "intern empty is 0");
    cb_self_check(&st, id_a != 0 && id_a == id_b, "intern deduplicates");
    cb_self_check(&st, id_c != 0 && id_c != id_a, "intern distinct ids");
    cb_self_check(&st, strcmp(cb_intern_str(&intern, id_a), "div") == 0, "intern round trip");
    cb_self_check(&st, cb_intern_len(&intern, id_c) == 4, "intern length");
    cb_self_check(&st, cb_intern_count(&intern) == 2, "intern count");
    cb_self_check(&st, strcmp(cb_intern_str(&intern, 0), "") == 0, "intern id 0 is empty");
    cb_intern_drop(&intern);
    cb_self_check(&st, intern.slots == NULL && intern.entries == NULL, "intern drop");

    cb_buf_init(&buf);
    cb_self_check(&st, cb_buf_puts(&buf, "hello") == 0, "buf puts");
    cb_self_check(&st, cb_buf_putc(&buf, '!') == 0, "buf putc");
    cb_self_check(&st, cb_buf_len(&buf) == 6 && strcmp(cb_buf_cstr(&buf), "hello!") == 0,
                  "buf content");
    cb_buf_clear(&buf);
    cb_self_check(&st, cb_buf_len(&buf) == 0 && cb_buf_cstr(&buf)[0] == 0, "buf clear");
    cb_self_check(&st, cb_buf_append_json_string(&buf, "a\"b\n", 4) == 0, "buf json string");
    cb_self_check(&st, strcmp(cb_buf_cstr(&buf), "\"a\\\"b\\n\"") == 0, "buf json escape");
    cb_buf_drop(&buf);
    cb_self_check(&st, buf.data == NULL, "buf drop");

    r = cb_rect_make(10.0f, 20.0f, 30.0f, 40.0f);
    cb_self_check(&st, cb_rect_contains(&r, 15.0f, 25.0f) == 1, "rect contains");
    cb_self_check(&st, cb_rect_contains(&r, 40.0f, 25.0f) == 0, "rect excludes right edge");
    t = cb_affine_translate(5.0f, 7.0f);
    s = cb_affine_scale(2.0f, 3.0f);
    m = cb_affine_mul(&s, &t);
    cb_self_check(&st, m.a == 2.0f && m.d == 3.0f && m.e == 5.0f && m.f == 7.0f,
                  "affine multiply scale*translate");
    m = cb_affine_mul(&t, &s);
    cb_self_check(&st, m.a == 2.0f && m.d == 3.0f && m.e == 10.0f && m.f == 21.0f,
                  "affine multiply translate*scale");

    printf("selftest: %d passed, %d failed\n", st.passed, st.failed);
    return st.failed == 0 ? 0 : 1;
}

/* ------------------------------------------------------------------ */
/* doctor                                                              */
/* ------------------------------------------------------------------ */

static int cb_run_doctor(void) {
    struct utsname un;
    const char *os_name = "unknown";
    const char *arch = "unknown";
    if (uname(&un) == 0) {
        os_name = un.sysname;
        arch = un.machine;
    }
    printf("%s\n", CB_VERSION_BANNER);
    printf("upstream reference: %s\n", CB_UPSTREAM_PIN);
    printf("platform: %s %s (%u-bit)\n", os_name, arch, (unsigned)(sizeof(void *) * 8));
    printf("commands implemented: help, version, doctor, selftest\n");
    printf("html/css/layout/paint/extract/net: not implemented yet (Wave 1)\n");
    printf("javascript engine: not implemented yet (Wave 3)\n");
    printf("pdf writer: not implemented yet (Wave 2)\n");
    return CB_EXIT_OK;
}

/* ------------------------------------------------------------------ */
/* dispatch                                                            */
/* ------------------------------------------------------------------ */

int main(int argc, char **argv) {
    CPLUS_NULLABLE const char *first = NULL;
    int i;

    if (argc < 2) {
        fputs(CB_HELP_TEXT, stdout);
        return CB_EXIT_OK;
    }

    for (i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "--help") == 0 || strcmp(a, "-h") == 0) {
            fputs(CB_HELP_TEXT, stdout);
            return CB_EXIT_OK;
        }
        if (strcmp(a, "--version") == 0 || strcmp(a, "-V") == 0) {
            printf("%s\n", CB_VERSION_BANNER);
            return CB_EXIT_OK;
        }
        if (strcmp(a, "--selftest") == 0) {
            return cb_run_selftest();
        }
        if (a[0] != '-') {
            first = a;
            break;
        }
    }

    if (!first) {
        fputs(CB_HELP_TEXT, stdout);
        return CB_EXIT_OK;
    }

    if (strcmp(first, "help") == 0) {
        fputs(CB_HELP_TEXT, stdout);
        return CB_EXIT_OK;
    }
    if (strcmp(first, "version") == 0) {
        printf("%s\n", CB_VERSION_BANNER);
        return CB_EXIT_OK;
    }
    if (strcmp(first, "selftest") == 0) {
        return cb_run_selftest();
    }
    if (strcmp(first, "doctor") == 0) {
        return cb_run_doctor();
    }
    if (cb_in_list(first, CB_COMMANDS_WAVE1)) {
        fprintf(stderr,
                "cplus-browser-agent: '%s' is not implemented yet (Wave 0 scaffold; "
                "see docs/plans/blood-browser-port.md, Wave 1)\n",
                first);
        return CB_NOT_IMPLEMENTED_EXIT;
    }
    if (cb_in_list(first, CB_COMMANDS_LATER)) {
        fprintf(stderr,
                "cplus-browser-agent: '%s' is not implemented yet (later wave; "
                "see docs/plans/blood-browser-port.md)\n",
                first);
        return CB_NOT_IMPLEMENTED_EXIT;
    }
    if (cb_in_list(first, CB_COMMANDS_IMPLEMENTED)) {
        fprintf(stderr, "cplus-browser-agent: '%s' is not implemented yet\n", first);
        return CB_NOT_IMPLEMENTED_EXIT;
    }

    fprintf(stderr,
            "cplus-browser-agent: unknown command '%s'\n"
            "Run 'cplus-browser-agent --help' for usage.\n",
            first);
    return CB_EXIT_USAGE;
}
