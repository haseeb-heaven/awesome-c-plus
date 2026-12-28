/* cb_cli_parse.cp — help/version text, command names and option grammar.
 *
 * Wave 1, stream W1-9 (net + cli). Mirrors the upstream blood-browser
 * v0.1.1 CLI surface declared in cb_cli.hp.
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

void cb_cli_options_init(CbCliOptions *opts) {
    if (!opts) return;
    memset(opts, 0, sizeof(*opts));
    opts->command = CB_CMD_NONE;
    opts->width = 1280;
    opts->height = 720;
    opts->scale = 1.0f;
    opts->quality = 80;
    opts->timeout_ms = 30000;
    opts->clock_ms = 0;
    opts->concurrency = 4;
    opts->url_count = 0;
}

static void cli_err(CbBuf *err, const char *fmt, ...) {
    char tmp[512];
    va_list ap;
    if (!err) return;
    va_start(ap, fmt);
    vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    if (cb_buf_len(err) > 0) cb_buf_putc(err, ' ');
    cb_buf_puts(err, tmp);
}

static int cli_parse_long(const char *s, long lo, long hi, long *out) {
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

static int cli_parse_float(const char *s, float lo, float hi, float *out) {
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

static int cli_set_number(const char *name, const char *val, long lo, long hi, int *dst, CbBuf *err) {
    long v = 0;
    if (cli_parse_long(val, lo, hi, &v) != 0) {
        cli_err(err, "invalid value '%s' for --%s (expected %ld..%ld)", val ? val : "", name, lo, hi);
        return -1;
    }
    *dst = (int)v;
    return 0;
}

static int cli_add_url(CbCliOptions *opts, const char *url, CbBuf *err) {
    if (opts->url_count >= CB_CLI_MAX_URLS) {
        cli_err(err, "too many URLs (max %d)", CB_CLI_MAX_URLS);
        return -1;
    }
    opts->urls[opts->url_count++] = url;
    return 0;
}

static int cli_parse_viewport(const char *val, int *w, int *h) {
    char sep = 0;
    int vw = 0, vh = 0;
    if (!val) return -1;
    if (sscanf(val, "%d%c%d", &vw, &sep, &vh) != 3) return -1;
    if ((sep != 'x' && sep != 'X') || vw < 1 || vh < 1 || vw > 65535 || vh > 65535) return -1;
    *w = vw;
    *h = vh;
    return 0;
}

int cb_cli_parse(int argc, char **argv, CbCliOptions *opts, CbBuf *err) {
    int i;
    int positional = 0;
    int saw_viewport = 0, saw_width = 0, saw_height = 0;
    uint32_t cmd;
    const char *first;

    if (!opts) return CB_EXIT_USAGE;
    cb_cli_options_init(opts);
    if (err) cb_buf_clear(err);
    if (argc <= 0) return CB_EXIT_OK;

    first = argv[0];
    if (strcmp(first, "--help") == 0 || strcmp(first, "-h") == 0) {
        opts->command = CB_CMD_HELP;
        return CB_EXIT_OK;
    }
    if (strcmp(first, "--version") == 0 || strcmp(first, "-V") == 0) {
        opts->command = CB_CMD_VERSION;
        return CB_EXIT_OK;
    }
    if (strcmp(first, "--selftest") == 0) {
        opts->command = CB_CMD_SELFTEST;
        return CB_EXIT_OK;
    }
    if (first[0] == '-') {
        cli_err(err, "unknown command: %s (see --help)", first);
        return CB_EXIT_USAGE;
    }
    cmd = cb_cli_command_from_name(first);
    if (cmd == CB_CMD_UNKNOWN) {
        cli_err(err, "unknown command: %s (see --help)", first);
        return CB_EXIT_USAGE;
    }
    opts->command = cmd;
    i = 1;
    while (i < argc) {
        const char *a = argv[i];
        if (positional) {
            if (cli_add_url(opts, a, err) != 0) return CB_EXIT_USAGE;
            i++;
            continue;
        }
        if (strcmp(a, "--") == 0) {
            positional = 1;
            i++;
            continue;
        }
        if (a[0] == '-' && a[1] == '-') {
            const char *name = a + 2;
            const char *eq = strchr(name, '=');
            char namebuf[64];
            size_t nlen = eq ? (size_t)(eq - name) : strlen(name);
            const char *val = eq ? eq + 1 : NULL;
            int is_flag = 0;

            if (nlen >= sizeof(namebuf)) {
                cli_err(err, "unexpected argument '%s' found", a);
                return CB_EXIT_USAGE;
            }
            memcpy(namebuf, name, nlen);
            namebuf[nlen] = '\0';

#define CLI_TAKE_VALUE()                                                                     \
    do {                                                                                     \
        if (!val) {                                                                          \
            if (i + 1 >= argc) {                                                             \
                cli_err(err, "option '--%s' needs a value", namebuf);                        \
                return CB_EXIT_USAGE;                                                        \
            }                                                                                \
            val = argv[++i];                                                                 \
        }                                                                                    \
    } while (0)

#define CLI_NO_VALUE()                                                                       \
    do {                                                                                     \
        if (val) {                                                                           \
            cli_err(err, "option '--%s' does not take a value", namebuf);                    \
            return CB_EXIT_USAGE;                                                            \
        }                                                                                    \
    } while (0)

            if (strcmp(namebuf, "help") == 0) {
                opts->command = CB_CMD_HELP;
                return CB_EXIT_OK;
            }
            if (strcmp(namebuf, "version") == 0) {
                opts->command = CB_CMD_VERSION;
                return CB_EXIT_OK;
            }
            if (strcmp(namebuf, "selftest") == 0) {
                CLI_NO_VALUE();
                opts->command = CB_CMD_SELFTEST;
                i++;
                continue;
            }
            if (strcmp(namebuf, "json") == 0) {
                CLI_NO_VALUE();
                opts->json = 1;
            } else if (strcmp(namebuf, "timings") == 0) {
                CLI_NO_VALUE();
                opts->timings = 1;
            } else if (strcmp(namebuf, "sync") == 0) {
                CLI_NO_VALUE();
                opts->sync = 1;
            } else if (strcmp(namebuf, "landscape") == 0) {
                CLI_NO_VALUE();
                opts->landscape = 1;
            } else if (strcmp(namebuf, "print-background") == 0) {
                CLI_NO_VALUE();
                opts->print_background = 1;
            } else if (strcmp(namebuf, "header-footer") == 0) {
                CLI_NO_VALUE();
                opts->header_footer = 1;
            } else if (strcmp(namebuf, "full-page") == 0) {
                CLI_NO_VALUE();
                opts->full_page = 1;
            } else if (strcmp(namebuf, "transparent") == 0) {
                CLI_NO_VALUE();
                opts->transparent = 1;
            } else if (strcmp(namebuf, "no-links") == 0) {
                CLI_NO_VALUE();
                opts->no_links = 1;
            } else if (strcmp(namebuf, "no-images") == 0) {
                CLI_NO_VALUE();
                opts->no_images = 1;
            } else if (strcmp(namebuf, "prefer-markdown") == 0) {
                CLI_NO_VALUE();
                opts->prefer_markdown = 1;
            } else if (strcmp(namebuf, "main-only") == 0) {
                CLI_NO_VALUE();
                opts->main_only = 1;
            } else if (strcmp(namebuf, "insecure") == 0) {
                CLI_NO_VALUE();
                opts->insecure = 1;
            } else if (strcmp(namebuf, "no-javascript") == 0 || strcmp(namebuf, "no-js") == 0) {
                CLI_NO_VALUE();
                opts->no_javascript = 1;
            } else if (strcmp(namebuf, "dark") == 0) {
                CLI_NO_VALUE();
                opts->dark = 1;
            } else if (strcmp(namebuf, "output") == 0) {
                CLI_TAKE_VALUE();
                opts->output = val;
            } else if (strcmp(namebuf, "concurrency") == 0) {
                CLI_TAKE_VALUE();
                if (cli_set_number("concurrency", val, 1, 64, &opts->concurrency, err) != 0)
                    return CB_EXIT_USAGE;
            } else if (strcmp(namebuf, "html") == 0) {
                CLI_TAKE_VALUE();
                opts->html = val;
            } else if (strcmp(namebuf, "viewport") == 0) {
                CLI_TAKE_VALUE();
                if (saw_width || saw_height) {
                    cli_err(err, "choose --viewport or --width and --height");
                    return CB_EXIT_USAGE;
                }
                if (cli_parse_viewport(val, &opts->width, &opts->height) != 0) {
                    cli_err(err, "write --viewport as WIDTHxHEIGHT");
                    return CB_EXIT_USAGE;
                }
                saw_viewport = 1;
            } else if (strcmp(namebuf, "width") == 0) {
                CLI_TAKE_VALUE();
                if (saw_viewport) {
                    cli_err(err, "choose --viewport or --width and --height");
                    return CB_EXIT_USAGE;
                }
                if (cli_set_number("width", val, 1, 65535, &opts->width, err) != 0)
                    return CB_EXIT_USAGE;
                saw_width = 1;
            } else if (strcmp(namebuf, "height") == 0) {
                CLI_TAKE_VALUE();
                if (saw_viewport) {
                    cli_err(err, "choose --viewport or --width and --height");
                    return CB_EXIT_USAGE;
                }
                if (cli_set_number("height", val, 1, 65535, &opts->height, err) != 0)
                    return CB_EXIT_USAGE;
                saw_height = 1;
            } else if (strcmp(namebuf, "scale") == 0) {
                CLI_TAKE_VALUE();
                if (cli_parse_float(val, 0.1f, 8.0f, &opts->scale) != 0) {
                    cli_err(err, "invalid value '%s' for --scale (expected 0.1..8)", val ? val : "");
                    return CB_EXIT_USAGE;
                }
            } else if (strcmp(namebuf, "paper") == 0) {
                CLI_TAKE_VALUE();
                opts->paper = val;
            } else if (strcmp(namebuf, "margin") == 0) {
                CLI_TAKE_VALUE();
                opts->margin = val;
            } else if (strcmp(namebuf, "page-ranges") == 0) {
                CLI_TAKE_VALUE();
                opts->page_ranges = val;
            } else if (strcmp(namebuf, "selector") == 0) {
                CLI_TAKE_VALUE();
                opts->selector = val;
            } else if (strcmp(namebuf, "format") == 0) {
                CLI_TAKE_VALUE();
                opts->format = val;
            } else if (strcmp(namebuf, "fixed-font") == 0) {
                CLI_TAKE_VALUE();
                opts->fixed_font = val;
            } else if (strcmp(namebuf, "text-aa") == 0) {
                CLI_TAKE_VALUE();
                opts->text_aa = val;
            } else if (strcmp(namebuf, "quality") == 0) {
                CLI_TAKE_VALUE();
                if (cli_set_number("quality", val, 1, 100, &opts->quality, err) != 0)
                    return CB_EXIT_USAGE;
            } else if (strcmp(namebuf, "animations") == 0) {
                CLI_TAKE_VALUE();
                opts->animations = val;
            } else if (strcmp(namebuf, "wait-until") == 0) {
                CLI_TAKE_VALUE();
                opts->wait_until = val;
            } else if (strcmp(namebuf, "wait-for") == 0 || strcmp(namebuf, "wait-selector") == 0) {
                CLI_TAKE_VALUE();
                opts->wait_for = val;
            } else if (strcmp(namebuf, "wait-function") == 0) {
                CLI_TAKE_VALUE();
                opts->wait_function = val;
            } else if (strcmp(namebuf, "delay-ms") == 0) {
                CLI_TAKE_VALUE();
                if (cli_set_number("delay-ms", val, 0, 600000, &opts->delay_ms, err) != 0)
                    return CB_EXIT_USAGE;
            } else if (strcmp(namebuf, "advance-ms") == 0) {
                CLI_TAKE_VALUE();
                if (cli_set_number("advance-ms", val, 0, 600000, &opts->advance_ms, err) != 0)
                    return CB_EXIT_USAGE;
            } else if (strcmp(namebuf, "settle-ms") == 0) {
                CLI_TAKE_VALUE();
                if (cli_set_number("settle-ms", val, 0, 600000, &opts->settle_ms, err) != 0)
                    return CB_EXIT_USAGE;
            } else if (strcmp(namebuf, "timeout") == 0 || strcmp(namebuf, "timeout-ms") == 0) {
                CLI_TAKE_VALUE();
                if (cli_set_number("timeout", val, 1, 3600000, &opts->timeout_ms, err) != 0)
                    return CB_EXIT_USAGE;
            } else if (strcmp(namebuf, "header") == 0) {
                CLI_TAKE_VALUE();
                if (opts->header_count >= CB_CLI_MAX_HEADERS) {
                    cli_err(err, "too many headers (max %d)", CB_CLI_MAX_HEADERS);
                    return CB_EXIT_USAGE;
                }
                opts->headers[opts->header_count++] = val;
            } else if (strcmp(namebuf, "cookie") == 0) {
                CLI_TAKE_VALUE();
                if (opts->cookie_count >= CB_CLI_MAX_COOKIES) {
                    cli_err(err, "too many cookies (max %d)", CB_CLI_MAX_COOKIES);
                    return CB_EXIT_USAGE;
                }
                opts->cookies[opts->cookie_count++] = val;
            } else if (strcmp(namebuf, "cookie-file") == 0) {
                CLI_TAKE_VALUE();
                opts->cookie_file = val;
            } else if (strcmp(namebuf, "cookie-jar") == 0) {
                CLI_TAKE_VALUE();
                opts->cookie_jar = val;
            } else if (strcmp(namebuf, "user-agent") == 0) {
                CLI_TAKE_VALUE();
                opts->user_agent = val;
            } else if (strcmp(namebuf, "language") == 0) {
                CLI_TAKE_VALUE();
                opts->language = val;
            } else if (strcmp(namebuf, "proxy") == 0) {
                CLI_TAKE_VALUE();
                opts->proxy = val;
            } else if (strcmp(namebuf, "no-proxy") == 0) {
                CLI_TAKE_VALUE();
                opts->no_proxy = val;
            } else if (strcmp(namebuf, "block") == 0) {
                CLI_TAKE_VALUE();
                if (opts->block_count >= 16) {
                    cli_err(err, "too many --block values (max 16)");
                    return CB_EXIT_USAGE;
                }
                opts->block[opts->block_count++] = val;
            } else if (strcmp(namebuf, "script") == 0) {
                CLI_TAKE_VALUE();
                opts->script = val;
            } else if (strcmp(namebuf, "spec") == 0) {
                CLI_TAKE_VALUE();
                opts->spec = val;
            } else if (strcmp(namebuf, "actions") == 0) {
                CLI_TAKE_VALUE();
                opts->actions = val;
            } else if (strcmp(namebuf, "outputs") == 0) {
                CLI_TAKE_VALUE();
                opts->outputs = val;
            } else if (strcmp(namebuf, "clock-ms") == 0) {
                long long v = 0;
                char * CPLUS_NULLABLE endp = NULL;
                CLI_TAKE_VALUE();
                errno = 0;
                v = strtoll(val ? val : "", &endp, 10);
                if (!val || endp == val || *endp != '\0' || errno == ERANGE || v < 0) {
                    cli_err(err, "invalid value '%s' for --clock-ms", val ? val : "");
                    return CB_EXIT_USAGE;
                }
                opts->clock_ms = (int64_t)v;
            } else if (strcmp(namebuf, "seed") == 0) {
                CLI_TAKE_VALUE();
                opts->seed = val;
            } else if (strcmp(namebuf, "timezone") == 0) {
                CLI_TAKE_VALUE();
                opts->timezone = val;
            } else {
                cli_err(err, "unexpected argument '%s' found", a);
                return CB_EXIT_USAGE;
            }
            (void)is_flag;
            i++;
            continue;
#undef CLI_TAKE_VALUE
#undef CLI_NO_VALUE
        }
        if (a[0] == '-' && a[1] != '\0') {
            char c = a[1];
            const char *val = a[2] ? a + 2 : NULL;
            if (c == 'h') {
                opts->command = CB_CMD_HELP;
                return CB_EXIT_OK;
            }
            if (c == 'V') {
                opts->command = CB_CMD_VERSION;
                return CB_EXIT_OK;
            }
            if (c == 'o' || c == 'j' || c == 'H' || c == 'b' || c == 'A') {
                if (!val) {
                    if (i + 1 >= argc) {
                        cli_err(err, "option '-%c' needs a value", c);
                        return CB_EXIT_USAGE;
                    }
                    val = argv[++i];
                }
                if (c == 'o') {
                    opts->output = val;
                } else if (c == 'j') {
                    if (cli_set_number("concurrency", val, 1, 64, &opts->concurrency, err) != 0)
                        return CB_EXIT_USAGE;
                } else if (c == 'H') {
                    if (opts->header_count >= CB_CLI_MAX_HEADERS) {
                        cli_err(err, "too many headers (max %d)", CB_CLI_MAX_HEADERS);
                        return CB_EXIT_USAGE;
                    }
                    opts->headers[opts->header_count++] = val;
                } else if (c == 'b') {
                    if (opts->cookie_count >= CB_CLI_MAX_COOKIES) {
                        cli_err(err, "too many cookies (max %d)", CB_CLI_MAX_COOKIES);
                        return CB_EXIT_USAGE;
                    }
                    opts->cookies[opts->cookie_count++] = val;
                } else if (c == 'A') {
                    opts->user_agent = val;
                }
                i++;
                continue;
            }
            cli_err(err, "unexpected argument '%s' found", a);
            return CB_EXIT_USAGE;
        }
        if (cli_add_url(opts, a, err) != 0) return CB_EXIT_USAGE;
        i++;
    }

    /* Positional spec/script fallbacks mirroring upstream operand handling. */
    if (opts->command == CB_CMD_EXTRACT && !opts->spec && opts->url_count >= 2) {
        opts->spec = opts->urls[--opts->url_count];
    }
    if (opts->command == CB_CMD_EVAL && !opts->script && opts->url_count >= 2) {
        opts->script = opts->urls[--opts->url_count];
    }

    if (opts->url_count > 1 && opts->output && strcmp(opts->output, "-") != 0 &&
        strstr(opts->output, "{n}") == NULL) {
        cli_err(err, "use {n} in --output for multiple URLs");
        return CB_EXIT_USAGE;
    }

    if (opts->cookie_jar) {
        const char *jar = opts->cookie_jar;
        int conflict = (jar[0] == '\0' || strcmp(jar, "-") == 0 || opts->url_count > 1);
        if (!conflict && opts->output && strcmp(opts->output, "-") != 0) {
            char resolved[1024];
            const char *tmpl = opts->output;
            const char *pn = strstr(tmpl, "{n}");
            if (pn) {
                size_t pre = (size_t)(pn - tmpl);
                size_t post = strlen(pn + 3);
                if (pre + 1 + post < sizeof(resolved)) {
                    memcpy(resolved, tmpl, pre);
                    resolved[pre] = '1';
                    memcpy(resolved + pre + 1, pn + 3, post + 1);
                    if (strcmp(resolved, jar) == 0) conflict = 1;
                }
            } else if (strcmp(tmpl, jar) == 0) {
                conflict = 1;
            }
        }
        if (conflict) {
            cli_err(err, "use a separate cookie jar path with one URL");
            return CB_EXIT_USAGE;
        }
    }

    return CB_EXIT_OK;
}
