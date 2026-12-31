/* cb_cli_job.cp — job pipeline, output emission and multi-URL batching.
 *
 * Wave 1, stream W1-9 (net + cli). Fetches each URL (or takes --html),
 * parses with the html module when it is built, runs the command's
 * extractor/renderer and emits raw output, files or a --json envelope.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdarg.h>
#include <stdint.h>
#include <time.h>

#include "../include/cb_base.hp"
#include "../include/cb_dom.hp"
#include "../include/cb_html.hp"
#include "../include/cb_css.hp"
#include "../include/cb_fonts.hp"
#include "../include/cb_layout.hp"
#include "../include/cb_paint.hp"
#include "../include/cb_raster.hp"
#include "../include/cb_extract.hp"
#include "../include/cb_net.hp"
#include "../include/cb_cli.hp"

#define CB_MAX_TIMINGS 16

typedef struct CbStageTiming {
    const char *stage;
    long long us;
} CbStageTiming;

typedef struct CbJobOut {
    CbBuf body;
    char content_type[96];
    char url[2048];
    char title[512];
    int status;
    uint32_t width;
    uint32_t height;
    int fail_exit;
    char fail_code[32];
    char message[512];
    CbStageTiming timings[CB_MAX_TIMINGS];
    int timing_count;
} CbJobOut;

static long long cli_now_us(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000000LL + (long long)ts.tv_nsec / 1000LL;
}

static void job_timing(CbJobOut *out, const char *stage, long long us) {
    if (out->timing_count >= CB_MAX_TIMINGS) return;
    out->timings[out->timing_count].stage = stage;
    out->timings[out->timing_count].us = us;
    out->timing_count++;
}

static void job_init(CbJobOut *out) {
    memset(out, 0, sizeof(*out));
    out->body.init();
}

static void job_drop(CbJobOut *out) {
    out->body.drop();
}

static void job_fail(CbJobOut *out, int exit_code, const char *code, const char *fmt, ...) {
    va_list ap;
    out->fail_exit = exit_code;
    snprintf(out->fail_code, sizeof(out->fail_code), "%s", code ? code : "internal");
    va_start(ap, fmt);
    vsnprintf(out->message, sizeof(out->message), fmt, ap);
    va_end(ap);
}

static int cli_str_starts(const char *s, const char *prefix) {
    return s && strncmp(s, prefix, strlen(prefix)) == 0;
}

static int cli_str_ends_ci(const char *s, const char *suffix) {
    size_t sl, xl;
    if (!s || !suffix) return 0;
    sl = strlen(s);
    xl = strlen(suffix);
    if (sl < xl) return 0;
    return strcasecmp(s + sl - xl, suffix) == 0;
}

static const char *CLI_B64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static void cli_b64_encode(CbBuf *out, const unsigned char *data, size_t len) {
    size_t i = 0;
    while (i + 2 < len) {
        unsigned v = ((unsigned)data[i] << 16) | ((unsigned)data[i + 1] << 8) | (unsigned)data[i + 2];
        out->putc(CLI_B64[(v >> 18) & 63]);
        out->putc(CLI_B64[(v >> 12) & 63]);
        out->putc(CLI_B64[(v >> 6) & 63]);
        out->putc(CLI_B64[v & 63]);
        i += 3;
    }
    if (i < len) {
        unsigned v = (unsigned)data[i] << 16;
        if (i + 1 < len) v |= (unsigned)data[i + 1] << 8;
        out->putc(CLI_B64[(v >> 18) & 63]);
        out->putc(CLI_B64[(v >> 12) & 63]);
        out->putc((i + 1 < len) ? CLI_B64[(v >> 6) & 63] : '=');
        out->putc('=');
    }
}

static void cli_json_str(CbBuf *b, const char *s) {
    b->append_json_string(s ? s : "", s ? strlen(s) : 0);
}

static void cli_build_envelope(const CbJobOut *out, const char *request_id, CbBuf *env) {
    char num[64];
    int i;
    int is_json = cli_str_starts(out->content_type, "application/json");
    int is_text = cli_str_starts(out->content_type, "text/");
    env->clear();
    env->puts("{\"url\":");
    cli_json_str(env, out->url);
    snprintf(num, sizeof(num), ",\"status\":%d", out->status);
    env->puts(num);
    env->puts(",\"title\":");
    cli_json_str(env, out->title);
    env->puts(",\"content_type\":");
    cli_json_str(env, out->content_type);
    if (out->width > 0) {
        snprintf(num, sizeof(num), ",\"width\":%u,\"height\":%u", (unsigned)out->width,
                 (unsigned)out->height);
        env->puts(num);
    }
    if (is_json && out->body.length() > 0) {
        env->puts(",\"data\":");
        env->append(out->body.cstr(), out->body.length());
    } else if (is_text) {
        env->puts(",\"content\":");
        cli_json_str(env, out->body.cstr());
    } else {
        env->puts(",\"base64\":\"");
        cli_b64_encode(env, (const unsigned char *)out->body.cstr(), out->body.length());
        env->puts("\"");
    }
    env->puts(",\"notes\":[]");
    if (out->timing_count > 0) {
        env->puts(",\"timings\":{");
        for (i = 0; i < out->timing_count; i++) {
            if (i > 0) env->putc(',');
            cli_json_str(env, out->timings[i].stage);
            snprintf(num, sizeof(num), ":%lld", out->timings[i].us);
            env->puts(num);
        }
        env->putc('}');
    }
    env->puts(",\"request_id\":");
    cli_json_str(env, request_id);
    env->puts("}\n");
}

static void cli_build_error_envelope(const CbJobOut *out, const char *request_id, CbBuf *env) {
    env->clear();
    env->puts("{\"error\":{\"code\":");
    cli_json_str(env, out->fail_code);
    env->puts(",\"message\":");
    cli_json_str(env, out->message);
    env->puts("},\"request_id\":");
    cli_json_str(env, request_id);
    env->puts("}\n");
}

static int cli_write_stdout(const char *data, size_t len) {
    if (len == 0) return 0;
    if (fwrite(data, 1, len, stdout) != len) return -1;
    return 0;
}

static int cli_write_file(const char *path, const char *data, size_t len) {
    FILE *f = fopen(path, "wb");
    int ok = 1;
    if (!f) return -1;
    if (len > 0 && fwrite(data, 1, len, f) != len) ok = 0;
    if (fclose(f) != 0) ok = 0;
    return ok ? 0 : -1;
}

static void cli_resolve_output_path(const char *tmpl, int index, char *dst, size_t dst_cap) {
    const char *pn = strstr(tmpl, "{n}");
    char num[24];
    if (!pn) {
        snprintf(dst, dst_cap, "%s", tmpl);
        return;
    }
    snprintf(num, sizeof(num), "%d", index);
    {
        size_t pre = (size_t)(pn - tmpl);
        size_t post = strlen(pn + 3);
        size_t nlen = strlen(num);
        if (pre + nlen + post + 1 > dst_cap) {
            snprintf(dst, dst_cap, "%s", tmpl);
            return;
        }
        memcpy(dst, tmpl, pre);
        memcpy(dst + pre, num, nlen);
        memcpy(dst + pre + nlen, pn + 3, post + 1);
    }
}

static int cli_net_error_exit(CbNetError rc) {
    if (rc == CB_NET_ERR_TIMEOUT) return CB_EXIT_TIMEOUT;
    if (rc == CB_NET_ERR_IO) return CB_EXIT_IO;
    if (rc == CB_NET_ERR_URL) return CB_EXIT_USAGE;
    return CB_EXIT_LOAD;
}

static const char *cli_net_error_code(CbNetError rc) {
    switch (rc) {
        case CB_NET_ERR_URL: return "bad_url";
        case CB_NET_ERR_DNS: return "dns_failed";
        case CB_NET_ERR_CONNECT: return "connect_failed";
        case CB_NET_ERR_TLS: return "tls_failed";
        case CB_NET_ERR_TIMEOUT: return "timeout";
        case CB_NET_ERR_TOO_MANY_REDIRECTS: return "too_many_redirects";
        case CB_NET_ERR_UNSUPPORTED: return "unsupported";
        case CB_NET_ERR_IO: return "io_error";
        case CB_NET_ERR_OOM: return "internal";
        case CB_NET_ERR_DECODE: return "protocol_error";
        case CB_NET_ERR_HTTP: return "protocol_error";
        default: return "protocol_error";
    }
}

/* ---------------- Command support gating ---------------- */

#if defined(CB_HAVE_HTML) && defined(CB_HAVE_DOM)
#define CB_JOB_HAVE_HTML 1
#endif
#if defined(CB_JOB_HAVE_HTML) && defined(CB_HAVE_EXTRACT)
#define CB_JOB_HAVE_EXTRACT 1
#endif
#if defined(CB_JOB_HAVE_HTML) && defined(CB_HAVE_CSS) && defined(CB_HAVE_FONTS) && \
    defined(CB_HAVE_LAYOUT) && defined(CB_HAVE_PAINT) && defined(CB_HAVE_RASTER)
#define CB_JOB_HAVE_SCREENSHOT 1
#endif

#ifdef CB_JOB_HAVE_SCREENSHOT
static void job_collect_doc_css(const CbDom *dom, uint32_t node, CbStylesheet *sheet) {
    const CbNode *n = dom->node_const(node);
    uint32_t child;
    if (!n) return;
    if (n->type == CB_NT_ELEMENT) {
        const char *tag = dom->tag(node);
        if (tag && strcmp(tag, "style") == 0) {
            CbBuf css;
            css.init();
            dom->text_content(node, &css);
            if (css.length() > 0) {
                cb_css_parse(sheet, css.data_ptr(), css.length());
            }
            css.drop();
        }
    }
    child = n->first_child;
    while (child != CB_NODE_NONE) {
        job_collect_doc_css(dom, child, sheet);
        child = dom->next_sibling(child);
    }
}
#endif

static int cli_command_supported(uint32_t cmd) {
    switch (cmd) {
        case CB_CMD_HTML:
#ifdef CB_JOB_HAVE_HTML
            return 1;
#else
            return 0;
#endif
        case CB_CMD_TEXT:
        case CB_CMD_LINKS:
        case CB_CMD_METADATA:
        case CB_CMD_MARKDOWN:
        case CB_CMD_EXTRACT:
        case CB_CMD_TABLES:
#ifdef CB_JOB_HAVE_EXTRACT
            return 1;
#else
            return 0;
#endif
        case CB_CMD_SCREENSHOT:
#ifdef CB_JOB_HAVE_SCREENSHOT
            return 1;
#else
            return 0;
#endif
        default:
            return 1;
    }
}

static const char *cli_command_needs(uint32_t cmd) {
    switch (cmd) {
        case CB_CMD_HTML: return "src/html + src/dom";
        case CB_CMD_TEXT:
        case CB_CMD_LINKS:
        case CB_CMD_METADATA:
        case CB_CMD_MARKDOWN:
        case CB_CMD_EXTRACT:
        case CB_CMD_TABLES: return "src/html + src/extract";
        case CB_CMD_SCREENSHOT: return "src/html + src/css + src/layout + src/paint + src/raster + src/fonts";
        default: return "Wave 1 module";
    }
}

#ifndef CB_JOB_HAVE_HTML
/* Minimal HTML byte decode fallback used only when html module is missing
 * (the command is then rejected as Wave 1 pending before this runs). */
#endif

static void job_decode_to_utf8(const CbBuf *bytes, CbBuf *utf8) {
    utf8->clear();
#ifdef CB_JOB_HAVE_HTML
    {
        const char *enc = cb_html_sniff_encoding(bytes->cstr(), bytes->length());
        if (cb_html_decode(bytes->cstr(), bytes->length(), enc, utf8) != 0) {
            utf8->append(bytes->cstr(), bytes->length());
        }
    }
#else
    utf8->append(bytes->cstr(), bytes->length());
#endif
}

static void job_parse_dom(CbDom *dom, const CbBuf *bytes, const char *base_url) {
#ifdef CB_JOB_HAVE_HTML
    CbBuf utf8;
    CbHtmlOpts hopts;
    utf8.init();
    job_decode_to_utf8(bytes, &utf8);
    cb_html_opts_init(&hopts);
    hopts.scripting = 0;
    hopts.base_url = base_url;
    cb_html_parse(dom, utf8.cstr(), utf8.length(), &hopts);
    utf8.drop();
#else
    (void)dom;
    (void)bytes;
    (void)base_url;
#endif
}

static void job_extract_title(const CbDom *dom, char *dst, size_t dst_cap) {
#ifdef CB_JOB_HAVE_HTML
    uint32_t title_node = dom->find_first_tag(dom->root, "title");
    if (title_node != CB_NODE_NONE) {
        CbBuf t;
        t.init();
        dom->text_content(title_node, &t);
        snprintf(dst, dst_cap, "%s", t.cstr());
        t.drop();
        return;
    }
#else
    (void)dom;
#endif
    dst[0] = '\0';
}

static int cli_format_is_jpeg(const CbCliOptions *opts) {
    if (opts->format) {
        if (strcasecmp(opts->format, "jpeg") == 0 || strcasecmp(opts->format, "jpg") == 0) return 1;
        return 0;
    }
    if (opts->output && (cli_str_ends_ci(opts->output, ".jpg") || cli_str_ends_ci(opts->output, ".jpeg")))
        return 1;
    return 0;
}

static void job_run(const CbCliOptions *opts, const char *url_in, CbCookieJar *jar, CbJobOut *out) {
    CbBuf raw;
    CbBuf envbuf;
    char final_url[2048];
    char ctype[96];
    int status = 0;
    long long t0 = cli_now_us();
    long long t_fetch;
    CbNetError netrc = CB_NET_OK;

    job_init(out);
    raw.init();
    envbuf.init();

    if (!cli_command_supported(opts->command)) {
        job_fail(out, 1, "wave1_pending",
                 "'%s' is not implemented yet (Wave 1 module missing from this build: %s; see "
                 "docs/plans/blood-browser-port.md)",
                 cb_cli_command_name(opts->command), cli_command_needs(opts->command));
        raw.drop();
        envbuf.drop();
        return;
    }

    final_url[0] = '\0';
    ctype[0] = '\0';
    if (opts->html) {
        raw.puts(opts->html);
        snprintf(ctype, sizeof(ctype), "text/html; charset=utf-8");
        status = 0;
        if (url_in && url_in[0])
            snprintf(final_url, sizeof(final_url), "%s", url_in);
        else
            snprintf(final_url, sizeof(final_url), "about:blank");
    } else {
        CbHttpOpts hopts;
        CbHttpResponse resp;
        char err[256];
        cb_http_opts_init(&hopts);
        hopts.method = "GET";
        hopts.user_agent = opts->user_agent;
        hopts.accept_language = opts->language;
        hopts.headers = opts->headers;
        hopts.header_count = opts->header_count;
        hopts.insecure = opts->insecure;
        hopts.timeout_ms = opts->timeout_ms;
        hopts.follow_redirects = 1;
        hopts.max_redirects = 20;
        hopts.proxy = opts->proxy;
        hopts.sync = opts->sync;
        err[0] = '\0';
        memset(&resp, 0, sizeof(resp));
        netrc = cb_http_fetch(url_in, &hopts, jar, &resp, err, sizeof(err));
        if (netrc != CB_NET_OK) {
            char msg[512];
            snprintf(msg, sizeof(msg), "%s", err[0] ? err : "fetch failed");
            job_fail(out, cli_net_error_exit(netrc), cli_net_error_code(netrc), "%s", msg);
            cb_http_response_drop(&resp);
            raw.drop();
            envbuf.drop();
            return;
        }
        if (resp.body_len > 0 && resp.body) raw.append((const char *)resp.body, resp.body_len);
        snprintf(ctype, sizeof(ctype), "%s",
                 resp.content_type ? resp.content_type : "application/octet-stream");
        snprintf(final_url, sizeof(final_url), "%s",
                 resp.final_url ? resp.final_url : (url_in ? url_in : ""));
        status = resp.status;
        cb_http_response_drop(&resp);
    }
    t_fetch = cli_now_us() - t0;
    snprintf(out->url, sizeof(out->url), "%s", final_url);
    snprintf(out->content_type, sizeof(out->content_type), "%s", ctype);
    out->status = status;

#ifdef CB_JOB_HAVE_HTML
    {
        CbDom dom;
        uint32_t root = CB_NODE_NONE;
        int root_failed = 0;
        if (dom.init() != 0) {
            job_fail(out, CB_EXIT_LOAD, "internal", "out of memory parsing document");
            raw.drop();
            envbuf.drop();
            return;
        }
        job_parse_dom(&dom, &raw, final_url);
        job_timing(out, "fetch", t_fetch);
        {
            long long t_parse0 = cli_now_us();
            job_extract_title(&dom, out->title, sizeof(out->title));
            job_timing(out, "parse", cli_now_us() - t_parse0);
        }
        root = dom.root;
        if (opts->selector) {
            if (opts->command == CB_CMD_HTML || opts->command == CB_CMD_METADATA) {
                /* selector is only applied to extraction commands */
            } else {
#ifdef CB_JOB_HAVE_SCREENSHOT
                root = cb_css_select_first(&dom, dom.root, opts->selector);
#elif defined(CB_HAVE_CSS)
                root = cb_css_select_first(&dom, dom.root, opts->selector);
#endif
                if (root == CB_NODE_NONE) {
                    job_fail(out, CB_EXIT_RENDER, "no_such_element", "nothing matches %s", opts->selector);
                    root_failed = 1;
                }
            }
        }
        if (!root_failed) {
            long long t_cmd0 = cli_now_us();
            if (opts->command == CB_CMD_HTML) {
                cb_html_serialize(&dom, dom.root, &out->body);
                snprintf(out->content_type, sizeof(out->content_type), "text/html; charset=utf-8");
                job_timing(out, "extract", cli_now_us() - t_cmd0);
            } else {
#ifdef CB_JOB_HAVE_EXTRACT
                CbExtractOpts eopts;
                cb_extract_opts_init(&eopts);
                eopts.root = root;
                eopts.base_url = final_url;
                eopts.main_only = opts->main_only;
                eopts.links = !opts->no_links;
                eopts.images = !opts->no_images;
                eopts.prefer_markdown = opts->prefer_markdown;
                switch (opts->command) {
                    case CB_CMD_TEXT:
                        if (cb_extract_text(&dom, NULL, &eopts, &out->body) != 0)
                            job_fail(out, CB_EXIT_RENDER, "internal", "text extraction failed");
                        snprintf(out->content_type, sizeof(out->content_type), "text/plain; charset=utf-8");
                        break;
                    case CB_CMD_LINKS:
                        if (cb_extract_links(&dom, NULL, &eopts, &out->body) != 0)
                            job_fail(out, CB_EXIT_RENDER, "internal", "link extraction failed");
                        snprintf(out->content_type, sizeof(out->content_type), "application/json");
                        break;
                    case CB_CMD_METADATA:
                        if (cb_extract_metadata(&dom, &out->body) != 0)
                            job_fail(out, CB_EXIT_RENDER, "internal", "metadata extraction failed");
                        snprintf(out->content_type, sizeof(out->content_type), "application/json");
                        break;
                    case CB_CMD_MARKDOWN:
                        if (cb_extract_markdown(&dom, NULL, &eopts, &out->body) != 0)
                            job_fail(out, CB_EXIT_RENDER, "internal", "markdown extraction failed");
                        snprintf(out->content_type, sizeof(out->content_type), "text/markdown; charset=utf-8");
                        break;
                    case CB_CMD_EXTRACT:
                        if (!opts->spec || !opts->spec[0]) {
                            job_fail(out, CB_EXIT_USAGE, "bad_request", "extract needs --spec JSON");
                        } else if (cb_extract_spec(&dom, NULL, opts->spec, &out->body) != 0) {
                            job_fail(out, CB_EXIT_LOAD, "bad_request", "extraction specification failed");
                        }
                        snprintf(out->content_type, sizeof(out->content_type), "application/json");
                        break;
                    case CB_CMD_TABLES: {
                        const char *fmt = opts->format ? opts->format : "json";
                        if (strcasecmp(fmt, "json") != 0 && strcasecmp(fmt, "csv") != 0) {
                            job_fail(out, CB_EXIT_USAGE, "bad_request", "table format is csv or json");
                        } else if (cb_extract_tables(&dom, NULL, &eopts,
                                                     strcasecmp(fmt, "csv") == 0 ? "csv" : "json",
                                                     &out->body) != 0) {
                            job_fail(out, CB_EXIT_RENDER, "internal", "table extraction failed");
                        }
                        snprintf(out->content_type, sizeof(out->content_type), "%s",
                                 strcasecmp(fmt, "csv") == 0 ? "text/csv; charset=utf-8"
                                                             : "application/json");
                        break;
                    }
                    default:
                        break;
                }
                job_timing(out, "extract", cli_now_us() - t_cmd0);
#else
                job_fail(out, 1, "wave1_pending",
                         "'%s' is not implemented yet (Wave 1 module missing from this build: "
                         "src/extract; see docs/plans/blood-browser-port.md)",
                         cb_cli_command_name(opts->command));
#endif
            }
#ifdef CB_JOB_HAVE_SCREENSHOT
            if (opts->command == CB_CMD_SCREENSHOT && out->fail_exit == 0) {
                CbViewport vp;
                CbFontDb fonts;
                CbLayout layout;
                CbPaintOpts popts;
                CbCanvas canvas;
                CbStyleTable *styles = NULL;
                CbStylesheet sheet;
                int have_sheet = 0;
                uint32_t out_h = 0;
                int jpeg = cli_format_is_jpeg(opts);
                long long t_render0 = cli_now_us();
                cb_viewport_init(&vp, (float)opts->width, (float)opts->height,
                                 opts->scale > 0.0f ? opts->scale : 1.0f);
                cb_font_db_init(&fonts);
                cb_font_db_scan_system(&fonts);
                cb_layout_init(&layout);
                styles = cb_style_table_create(&dom);
                if (styles) {
                    CbMediaEnv menv;
                    const CbStylesheet *sheets[1];
                    uint32_t sheet_count = 0;
                    cb_css_media_env_default(&menv);
                    menv.width = vp.width;
                    menv.height = vp.height;
                    menv.dpr = vp.dpr;
                    if (cb_css_stylesheet_init(&sheet, &dom.intern, CB_ORIGIN_AUTHOR) == 0) {
                        job_collect_doc_css(&dom, dom.root, &sheet);
                        have_sheet = 1;
                        sheets[0] = &sheet;
                        sheet_count = 1;
                    }
                    if (cb_cascade_compute(styles, &dom, sheet_count ? sheets : NULL,
                                           sheet_count, &menv) != 0) {
                        job_fail(out, CB_EXIT_RENDER, "internal", "style cascade failed");
                    }
                }
                if (out->fail_exit == 0 &&
                    cb_layout_compute(&layout, &dom, styles, &vp, &fonts, NULL, NULL) != 0) {
                    job_fail(out, CB_EXIT_RENDER, "internal", "layout failed");
                }
                if (out->fail_exit == 0) {
                    cb_paint_opts_default(&popts);
                    memset(&canvas, 0, sizeof(canvas));
                    if (cb_paint_render_page(&canvas, &layout, &dom, styles, &fonts, &popts,
                                             opts->full_page, &out_h) != 0) {
                        job_fail(out, CB_EXIT_RENDER, "internal", "paint failed");
                    } else {
                        int erc = jpeg ? cb_image_encode_jpeg(&canvas, opts->quality, &out->body)
                                       : cb_image_encode_png(&canvas, &out->body);
                        if (erc != 0) {
                            job_fail(out, CB_EXIT_RENDER, "internal", "image encode failed");
                        } else {
                            out->width = canvas.width;
                            out->height = canvas.height;
                            snprintf(out->content_type, sizeof(out->content_type), "%s",
                                     jpeg ? "image/jpeg" : "image/png");
                        }
                        cb_canvas_drop(&canvas);
                    }
                }
                if (have_sheet) cb_css_stylesheet_drop(&sheet);
                if (styles) cb_style_table_destroy(styles);
                cb_layout_drop(&layout);
                cb_font_db_drop(&fonts);
                job_timing(out, "render", cli_now_us() - t_render0);
            }
#endif
        }
        dom.drop();
    }
#else
    job_fail(out, 1, "wave1_pending",
             "'%s' is not implemented yet (Wave 1 module missing from this build: %s; see "
             "docs/plans/blood-browser-port.md)",
             cb_cli_command_name(opts->command), cli_command_needs(opts->command));
#endif

    job_timing(out, "total", cli_now_us() - t0);
    raw.drop();
    envbuf.drop();
}

int cb_cli_run_jobs(const CbCliOptions *opts) {
    CbCookieJar jar;
    uint32_t count;
    uint32_t i;
    int max_exit = CB_EXIT_OK;
    int json_mode;
    CbBuf env;
    char req_id[32];

    if (!opts) return CB_EXIT_USAGE;
    if (opts->url_count == 0 && !opts->html) {
        fprintf(stderr, "cplus-browser-agent: \"url\" or \"html\" is needed (see --help)\n");
        return CB_EXIT_USAGE;
    }
    if (opts->html && opts->url_count == 0) {
        /* literal HTML with no base URL */
    }

    cb_cookie_jar_init(&jar);
    if (opts->cookie_file) {
        if (cb_cookie_jar_load_file(&jar, opts->cookie_file) != CB_NET_OK) {
            fprintf(stderr, "cplus-browser-agent: could not read cookie file: %s\n",
                    opts->cookie_file);
            cb_cookie_jar_drop(&jar);
            return CB_EXIT_USAGE;
        }
    }
    if (opts->cookie_jar) {
        FILE *probe = fopen(opts->cookie_jar, "rb");
        if (probe) {
            fclose(probe);
            if (cb_cookie_jar_load_file(&jar, opts->cookie_jar) != CB_NET_OK) {
                fprintf(stderr, "cplus-browser-agent: invalid cookie jar: %s\n", opts->cookie_jar);
                cb_cookie_jar_drop(&jar);
                return CB_EXIT_USAGE;
            }
        }
    }
    for (i = 0; i < opts->cookie_count; i++) {
        if (cb_cookie_jar_add_pair(&jar, opts->cookies[i]) != CB_NET_OK) {
            fprintf(stderr, "cplus-browser-agent: invalid cookie: %s\n", opts->cookies[i]);
            cb_cookie_jar_drop(&jar);
            return CB_EXIT_USAGE;
        }
    }

    count = opts->url_count > 0 ? opts->url_count : 1;
    json_mode = opts->json || opts->timings ||
                (count > 1 && (opts->output == NULL || strcmp(opts->output, "-") == 0));
    env.init();

    for (i = 0; i < count; i++) {
        const char *url = opts->url_count > 0 ? opts->urls[i] : "";
        int job_index = (int)i + 1;
        int code;
        CbJobOut out;
        snprintf(req_id, sizeof(req_id), "%d", job_index);

        job_run(opts, url, &jar, &out);
        code = out.fail_exit;

        if (code != CB_EXIT_OK) {
            fprintf(stderr, "cplus-browser-agent: page %d: %s: %s\n", job_index, out.fail_code,
                    out.message);
            if (json_mode) {
                cli_build_error_envelope(&out, req_id, &env);
                if (opts->output && strcmp(opts->output, "-") != 0) {
                    char path[1024];
                    cli_resolve_output_path(opts->output, job_index, path, sizeof(path));
                    if (cli_write_file(path, env.cstr(), env.length()) != 0) {
                        fprintf(stderr, "cplus-browser-agent: could not write %s\n", path);
                        code = CB_EXIT_IO;
                    }
                } else if (cli_write_stdout(env.cstr(), env.length()) != 0) {
                    fprintf(stderr, "cplus-browser-agent: could not write to stdout\n");
                    code = CB_EXIT_IO;
                }
            }
        } else {
            const char *data;
            size_t len;
            if (json_mode) {
                cli_build_envelope(&out, req_id, &env);
                data = env.cstr();
                len = env.length();
            } else {
                data = out.body.cstr();
                len = out.body.length();
            }
            if (opts->output && strcmp(opts->output, "-") != 0) {
                char path[1024];
                cli_resolve_output_path(opts->output, job_index, path, sizeof(path));
                if (cli_write_file(path, data, len) != 0) {
                    fprintf(stderr, "cplus-browser-agent: could not write %s\n", path);
                    code = CB_EXIT_IO;
                }
            } else if (cli_write_stdout(data, len) != 0) {
                fprintf(stderr, "cplus-browser-agent: could not write to stdout\n");
                code = CB_EXIT_IO;
            }
        }
        if (code > max_exit) max_exit = code;
        job_drop(&out);
    }
    env.drop();

    if (opts->cookie_jar && opts->url_count <= 1 && max_exit == CB_EXIT_OK) {
        if (cb_cookie_jar_save_file(&jar, opts->cookie_jar, 1) != CB_NET_OK) {
            fprintf(stderr, "cplus-browser-agent: could not save cookie jar: %s\n", opts->cookie_jar);
            max_exit = CB_EXIT_IO;
        }
    }
    cb_cookie_jar_drop(&jar);
    return max_exit;
}
