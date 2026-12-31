/* cb_cli_parse.cp — help/version text, command names and option grammar.
 *
 * Wave 1, stream W1-9 (net + cli). Mirrors the upstream blood-browser
 * v0.1.1 CLI surface declared in cb_cli.hp. The CbCliOptions class in the
 * header owns the option state, defaults and parse loop; this file holds
 * the scalar helpers and the cb_cli_* compatibility wrappers.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdarg.h>
#include <stdint.h>
#include <errno.h>
#include <limits.h>

#include "../include/cb_base.hp"
#include "../include/cb_net.hp"
#include "../include/cb_cli.hp"

static const char *CB_CLI_HELP_TEXT =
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
    "  -o, --output <OUTPUT>       File, or - for stdout (default); {n} for batches\n"
    "  -j, --concurrency <N>       Parallel pages, 1..64 (default 4)\n"
    "      --html <HTML>           Use literal HTML; URL sets the base\n"
    "      --viewport <WxH>        Viewport in CSS pixels (1280x720)\n"
    "      --width <W> --height <H> --scale <S>\n"
    "      --paper <P> --margin <M> --page-ranges <R> --landscape\n"
    "      --print-background --header-footer\n"
    "      --full-page             Capture the whole page\n"
    "      --selector <SEL>        Limit output to a CSS selector\n"
    "      --format <FMT>          Screenshot: png or jpeg; tables: json or csv\n"
    "      --fixed-font <FAMILY> --text-aa <MODE> --animations <MODE>\n"
    "      --quality <Q>            JPEG quality 1..100 (80)\n"
    "      --transparent           Keep transparent background\n"
    "      --no-links --no-images --prefer-markdown --main-only\n"
    "      --wait-until <W> --wait-for <SEL> --wait-function <EXPR>\n"
    "      --delay-ms <MS> --advance-ms <MS> --settle-ms <MS>\n"
    "      --timeout <MS> (alias --timeout-ms; default 30000)\n"
    "  -H, --header <H> -b, --cookie <C> --cookie-file <F> --cookie-jar <F>\n"
    "  -A, --user-agent <UA> --language <L> --proxy <URL> --no-proxy <LIST>\n"
    "      --insecure --no-javascript (alias --no-js) --dark --block <KIND>\n"
    "      --script <JS> --spec <JSON> --actions <JSON> --outputs <LIST>\n"
    "      --clock-ms <MS> --seed <TEXT> --timezone <TZ>\n"
    "      --sync --json --timings\n"
    "\n"
    "Multiple URLs: stdout is ordered JSON Lines, or put {n} in the output path (1-based).\n"
    "Exit: 0 success, 2 usage, 3 I/O, 4 load or policy, 5 timeout, 6 render or worker.\n"
    "For several URLs the highest error code wins.\n";

const char *cb_cli_help(void) { return CB_CLI_HELP_TEXT; }

const char *cb_cli_version(void) { return CB_VERSION_BANNER; }

static const char *CB_COMMAND_NAMES[] = {
    "",          "html",     "text",     "links",    "metadata", "markdown",  "extract",
    "tables",    "screenshot", "pdf",    "eval",     "render",   "serve",     "mcp",
    "agent",     "run",      "doctor",   "version",  "help",     "reference", "selftest",
    "unknown"};

const char *cb_cli_command_name(uint32_t command) {
    if (command < (uint32_t)(sizeof(CB_COMMAND_NAMES) / sizeof(CB_COMMAND_NAMES[0])))
        return CB_COMMAND_NAMES[command];
    return "unknown";
}

uint32_t cb_cli_command_from_name(const char *name) {
    if (!name) return CB_CMD_UNKNOWN;
    if (strcmp(name, "html") == 0) return CB_CMD_HTML;
    if (strcmp(name, "text") == 0) return CB_CMD_TEXT;
    if (strcmp(name, "links") == 0) return CB_CMD_LINKS;
    if (strcmp(name, "metadata") == 0) return CB_CMD_METADATA;
    if (strcmp(name, "markdown") == 0) return CB_CMD_MARKDOWN;
    if (strcmp(name, "extract") == 0) return CB_CMD_EXTRACT;
    if (strcmp(name, "tables") == 0) return CB_CMD_TABLES;
    if (strcmp(name, "screenshot") == 0) return CB_CMD_SCREENSHOT;
    if (strcmp(name, "pdf") == 0) return CB_CMD_PDF;
    if (strcmp(name, "eval") == 0) return CB_CMD_EVAL;
    if (strcmp(name, "render") == 0) return CB_CMD_RENDER;
    if (strcmp(name, "serve") == 0) return CB_CMD_SERVE;
    if (strcmp(name, "mcp") == 0) return CB_CMD_MCP;
    if (strcmp(name, "agent") == 0) return CB_CMD_AGENT;
    if (strcmp(name, "run") == 0) return CB_CMD_RUN;
    if (strcmp(name, "doctor") == 0) return CB_CMD_DOCTOR;
    if (strcmp(name, "version") == 0) return CB_CMD_VERSION;
    if (strcmp(name, "help") == 0) return CB_CMD_HELP;
    if (strcmp(name, "reference") == 0) return CB_CMD_REFERENCE;
    if (strcmp(name, "selftest") == 0) return CB_CMD_SELFTEST;
    return CB_CMD_UNKNOWN;
}

void cli_err(CbBuf *err, const char *fmt, ...) {
    char tmp[512];
    va_list ap;
    if (!err) return;
    va_start(ap, fmt);
    vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    if (err->length() > 0) err->putc(' ');
    err->puts(tmp);
}

int cli_parse_long(const char *s, long lo, long hi, long *out) {
    char * CPLUS_NULLABLE endp = NULL;
    long v;
    if (!s || !s[0]) return -1;
    errno = 0;
    v = strtol(s, &endp, 10);
    if (endp == s || *endp != '\0' || errno == ERANGE) return -1;
    if (v < lo || v > hi) return -1;
    *out = v;
    return 0;
}

int cli_parse_float(const char *s, float lo, float hi, float *out) {
    char * CPLUS_NULLABLE endp = NULL;
    double v;
    if (!s || !s[0]) return -1;
    errno = 0;
    v = strtod(s, &endp);
    if (endp == s || *endp != '\0' || errno == ERANGE) return -1;
    if (v < (double)lo || v > (double)hi) return -1;
    *out = (float)v;
    return 0;
}

int cli_set_number(const char *name, const char *val, long lo, long hi, int *dst, CbBuf *err) {
    long v = 0;
    if (cli_parse_long(val, lo, hi, &v) != 0) {
        cli_err(err, "invalid value '%s' for --%s (expected %ld..%ld)", val ? val : "", name, lo, hi);
        return -1;
    }
    *dst = (int)v;
    return 0;
}

int cli_parse_viewport(const char *val, int *w, int *h) {
    char sep = 0;
    int vw = 0, vh = 0;
    if (!val) return -1;
    if (sscanf(val, "%d%c%d", &vw, &sep, &vh) != 3) return -1;
    if ((sep != 'x' && sep != 'X') || vw < 1 || vh < 1 || vw > 65535 || vh > 65535) return -1;
    *w = vw;
    *h = vh;
    return 0;
}

/* compatibility wrappers: delegate to the CbCliOptions class methods */
void cb_cli_options_init(CbCliOptions *opts) {
    if (!opts) return;
    opts->init();
}

int cb_cli_parse(int argc, char **argv, CbCliOptions *opts, CbBuf *err) {
    if (!opts) return CB_EXIT_USAGE;
    return opts->parse(argc, argv, err);
}
