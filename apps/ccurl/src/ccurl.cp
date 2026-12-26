/* ccurl.cp — curl-like HTTP/1.1 command line client (C+).
 *
 * The HTTP engine lives in ccurl_lib.cp and is exposed through ccurl.hp;
 * this file is the flag parser, output plumbing and progress meter.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdarg.h>
#include <ctype.h>
#include <errno.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>
#include "cplus/cplus.h"
#include "ccurl.hp"

#define CLI_MAX_URLS 256

static const char *CLI_USAGE =
"Usage: ccurl [options...] <url> [url...]\n"
"\n"
"HTTP/1.1 client for the command line (also shipped as the ccurl C+ library).\n"
"\n"
"Options:\n"
" -X, --request <method>       HTTP method to use (GET, POST, PUT, DELETE, ...)\n"
" -H, --header <line>          Extra request header (\"Name: value\"); repeatable.\n"
"                              \"Name;\" removes an automatic header.\n"
" -d, --data <data>            Request body; @file reads a file (newlines stripped);\n"
"                              multiple -d are joined with '&'\n"
"     --data-binary <data>     Like --data but keeps the bytes exactly; @file supported\n"
"     --data-urlencode <spec>  URL-encode form data: name=value, name@file, @file, text\n"
" -F, --form <name=content>    Multipart form field: name=value, name=@file, name=<file;\n"
"                              optional ;type=<mime> (repeatable)\n"
" -T, --upload-file <file>     PUT the file as the request body\n"
" -o, --output <file>          Write output to <file> instead of stdout\n"
" -O, --remote-name            Write output to the URL's last path segment\n"
"     --output-dir <dir>       Directory in which -o/-O files are written\n"
" -I, --head                   Fetch headers only (method HEAD)\n"
" -i, --include                Include the response headers in the output\n"
" -D, --dump-header <file>     Write the response headers to <file>\n"
" -L, --location               Follow redirects (301/302/303/307/308)\n"
"     --max-redirs <n>         Maximum redirects followed (default 20)\n"
" -b, --cookie <str|file>      Send \"a=b; c=d\" or load a Netscape cookie file\n"
" -c, --cookie-jar <file>      Write the cookie jar to <file> after the transfer\n"
" -A, --user-agent <name>      User-Agent string\n"
" -e, --referer <url>          Referer header\n"
" -u, --user <user:pass>       Basic authentication credentials\n"
" -m, --max-time <seconds>     Overall transfer timeout (fractions allowed)\n"
"     --connect-timeout <s>    TCP/TLS connection timeout in seconds\n"
"     --compressed             Request gzip/deflate and decompress the response\n"
" -k, --insecure               Skip TLS certificate and hostname verification\n"
"     --cacert <file>          Verify the peer with this CA bundle (PEM)\n"
" -f, --fail                   Fail on HTTP >= 400 (exit 22, no body written)\n"
"     --fail-with-body         Fail on HTTP >= 400 but still write the body\n"
" -s, --silent                 Silent mode: no progress meter or error messages\n"
" -S, --show-error             Show errors even in silent mode\n"
" -v, --verbose                Trace request, response headers and TLS to stderr\n"
" -w, --write-out <format>     Print variables after the transfer: %{http_code},\n"
"                              %{size_download}, %{time_total}, %{url_effective}, ...\n"
"     --chunked                Send the request body with chunked transfer encoding\n"
"     --http1.1                Use HTTP/1.1 (the only protocol ccurl speaks)\n"
"     --no-keepalive           Close the connection after each request\n"
"     --progress               Show the progress meter even when not a TTY\n"
" -#, --progress-bar           Show the progress meter as a simple bar\n"
" -h, --help                   This help text\n"
" -V, --version                Version and build information\n"
"     --selftest               Run built-in unit self-tests (no network) and exit\n"
"\n"
"Exit codes (curl compatible): 0 ok, 1 unsupported protocol, 3 bad URL,\n"
"6 resolve, 7 connect, 18 partial transfer, 22 HTTP error (-f), 23 write error,\n"
"26 read error, 28 timeout, 35 TLS error, 47 too many redirects, 52 empty reply,\n"
"55 send error, 56 receive error, 60 certificate verification failed,\n"
"61 bad content encoding, 77 CA bundle error.\n"
"\n"
"Examples:\n"
"  ccurl https://example.com\n"
"  ccurl -L -o page.html https://example.com/\n"
"  ccurl -X POST -H 'Content-Type: application/json' -d '{\"ok\":true}' https://api.example.com/items\n"
"  ccurl -F name=value -F avatar=@photo.png https://example.com/upload\n"
"  ccurl -b jar.txt -c jar.txt -L https://example.com/account\n"
"  ccurl --compressed -s -w '%{http_code} %{size_download}\\n' https://example.com\n";

typedef struct progress_state {
    int enabled;
    int bar;
    int tty;
    double start_ms;
    double last_draw_ms;
    size_t last_bytes;
    int printed_header;
} progress_state;

typedef struct cli_state {
    ccurl_opts opts;
    ccurl_session *sess;
    char output[1024];
    int has_output;
    int remote_name;
    char output_dir[1024];
    int include_headers;
    int dump_header_set;
    char dump_header[1024];
    char write_out[1024];
    int write_out_set;
    int silent;
    int show_error;
    int progress_mode; /* 0 auto, 1 forced, 2 bar, 3 off */
    int fail_on_error;
    int fail_with_body;
    int verbose;
    char *urls[CLI_MAX_URLS];
    int url_count;
    int selftest;
    int parse_rc;
    progress_state prog;
} cli_state;

/* ------------------------------------------------------------------ */
/* Terminal helpers                                                    */
/* ------------------------------------------------------------------ */

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1000000.0;
}

static void fmt_bytes(double bytes, char *out, size_t outsz) {
    if (bytes >= 1024.0 * 1024.0 * 1024.0) snprintf(out, outsz, "%.1fG", bytes / (1024.0 * 1024.0 * 1024.0));
    else if (bytes >= 1024.0 * 1024.0) snprintf(out, outsz, "%.1fM", bytes / (1024.0 * 1024.0));
    else if (bytes >= 1024.0) snprintf(out, outsz, "%.1fk", bytes / 1024.0);
    else snprintf(out, outsz, "%.0f", bytes);
}

static void fmt_time_mmss(double secs, char *out, size_t outsz) {
    int s = (int)(secs + 0.5);
    if (s < 0) s = 0;
    if (s >= 3600) snprintf(out, outsz, "%d:%02d:%02d", s / 3600, (s % 3600) / 60, s % 60);
    else snprintf(out, outsz, "%02d:%02d", s / 60, s % 60);
}

static void progress_draw_line(const progress_state *p, size_t received, size_t total, int final) {
    double elapsed = (now_ms() - p->start_ms) / 1000.0;
    double speed = elapsed > 0.001 ? (double)received / elapsed : 0.0;
    char sb[32], tb[32];
    fmt_bytes(speed, sb, sizeof(sb));
    if (p->bar) {
        int width = 24;
        double pct = total > 0 ? (100.0 * (double)received / (double)total) : 0.0;
        int fill = (int)(pct * width / 100.0);
        char bar[32];
        int k;
        if (fill > width) fill = width;
        if (fill < 0) fill = 0;
        for (k = 0; k < width; k++) bar[k] = k < fill ? '#' : ' ';
        bar[width] = '\0';
        if (final) {
            fmt_bytes((double)received, tb, sizeof(tb));
            fprintf(stderr, "[%s] %5.1f%%  %s bytes in %.2fs (%s/s)\n", bar, pct, tb, elapsed, sb);
        } else {
            fprintf(stderr, "\r[%s] %5.1f%%  %zu/%zu bytes", bar, pct, received, total);
            fflush(stderr);
        }
    } else {
        int pct = total > 0 ? (int)(100.0 * (double)received / (double)total) : 100;
        if (final) {
            fmt_bytes((double)received, tb, sizeof(tb));
            fprintf(stderr, "%3d %s  %3d %s  0 0  %s  0 --:--:-- --:--:-- --:--:-- %s\n",
                    pct, tb, pct, tb, sb, sb);
        } else {
            fprintf(stderr, "\r%3d %zu/%zu bytes  %s/s", pct, received, total, sb);
            fflush(stderr);
        }
    }
}

static void cli_progress_cb(void *ud, size_t received, size_t total) {
    cli_state *st = (cli_state *)ud;
    progress_state *p = &st->prog;
    double now = now_ms();
    if (!p->enabled) return;
    if (p->tty && now - p->last_draw_ms >= 80.0) {
        p->last_draw_ms = now;
        p->last_bytes = received;
        progress_draw_line(p, received, total, 0);
    }
}

static void progress_begin(cli_state *st) {
    progress_state *p = &st->prog;
    memset(p, 0, sizeof(*p));
    p->bar = (st->progress_mode == 2);
    p->tty = isatty(fileno(stderr)) ? 1 : 0;
    if (st->progress_mode == 3 || st->silent || st->verbose) p->enabled = 0;
    else if (st->progress_mode == 1 || st->progress_mode == 2) p->enabled = 1;
    else p->enabled = p->tty;
    p->start_ms = now_ms();
    p->last_draw_ms = p->start_ms;
    if (p->enabled && !p->bar) {
        fprintf(stderr, "  %% Total    %% Received %% Xferd  Average Speed   Time    Time     Time  Current\n");
        fprintf(stderr, "                                 Dload  Upload   Total   Spent    Left  Speed\n");
    }
    st->opts.progress = p->enabled ? cli_progress_cb : NULL;
    st->opts.progress_ud = st;
}

static void progress_end(cli_state *st, const ccurl_response *r) {
    progress_state *p = &st->prog;
    if (!p->enabled) return;
    if (p->tty && !p->bar && p->last_bytes > 0) fprintf(stderr, "\n");
    progress_draw_line(p, r->raw_body_bytes ? r->raw_body_bytes : r->body_len,
                       r->raw_body_bytes ? r->raw_body_bytes : r->body_len, 1);
    st->opts.progress = NULL;
}

/* ------------------------------------------------------------------ */
/* URL-derived output names                                            */
/* ------------------------------------------------------------------ */

static void remote_name_for_url(const char *url, char *out, size_t outsz) {
    ccurl_url u;
    if (ccurl_url_parse(url, &u) != CCURL_OK) {
        snprintf(out, outsz, "index.html");
        return;
    }
    {
        const char *q = strchr(u.path, '?');
        size_t len = q ? (size_t)(q - u.path) : strlen(u.path);
        const char *slash;
        if (len == 0 || (len == 1 && u.path[0] == '/')) { snprintf(out, outsz, "index.html"); return; }
        {
            char tmp[4096];
            if (len >= sizeof(tmp)) len = sizeof(tmp) - 1;
            memcpy(tmp, u.path, len);
            tmp[len] = '\0';
            slash = strrchr(tmp, '/');
            if (!slash || slash[1] == '\0') { snprintf(out, outsz, "index.html"); return; }
            if (strcmp(slash + 1, ".") == 0 || strcmp(slash + 1, "..") == 0) { snprintf(out, outsz, "index.html"); return; }
            snprintf(out, outsz, "%s", slash + 1);
        }
    }
}

/* ------------------------------------------------------------------ */
/* Option helpers                                                      */
/* ------------------------------------------------------------------ */

static const char *base_name(const char *path) {
    const char *s = strrchr(path, '/');
    return s ? s + 1 : path;
}

static int cli_read_file(const char *path, unsigned char **out, size_t *out_len, int strip_newlines) {
    FILE *f = fopen(path, "rb");
    size_t cap = 8192, len = 0;
    unsigned char *buf;
    int fail = 0;
    if (!f) return -1;
    buf = (unsigned char *)malloc(cap);
    if (!buf) {
        fail = 1;
    } else {
        for (;;) {
            size_t n = fread(buf + len, 1, cap - len, f);
            len += n;
            if (len == cap) {
                unsigned char *nb;
                cap *= 2;
                nb = (unsigned char *)realloc(buf, cap);
                if (!nb) { fail = 1; break; }
                buf = nb;
                continue;
            }
            break;
        }
        if (ferror(f)) fail = 1;
    }
    fclose(f);
    if (fail) {
        if (buf) free(buf);
        return -1;
    }
    if (strip_newlines) {
        size_t w = 0, i;
        for (i = 0; i < len; i++) {
            if (buf[i] == '\r' || buf[i] == '\n') continue;
            buf[w++] = buf[i];
        }
        len = w;
    }
    if (len == 0) { free(buf); buf = (unsigned char *)calloc(1, 1); }
    *out = buf;
    *out_len = len;
    return 0;
}

static char * CPLUS_NULLABLE urle(const unsigned char *in, size_t len) {
    char *out = (char *)malloc(len * 3 + 1);
    size_t i, o = 0;
    static const char hex[] = "0123456789ABCDEF";
    if (!out) return NULL;
    for (i = 0; i < len; i++) {
        unsigned char c = in[i];
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') out[o++] = (char)c;
        else {
            out[o++] = '%';
            out[o++] = hex[c >> 4];
            out[o++] = hex[c & 15];
        }
    }
    out[o] = '\0';
    return out;
}

static int cli_add_data(cli_state *st, const char *spec, int strip_newlines, int binary) {
    unsigned char * CPLUS_NULLABLE data = NULL;
    size_t len = 0;
    if (spec[0] == '@') {
        if (cli_read_file(spec + 1, &data, &len, !binary) != 0) {
            fprintf(stderr, "ccurl: (26) Failed to open/read local data from file: %s\n", spec + 1);
            st->parse_rc = CCURL_ERR_READ;
            return CCURL_ERR_READ;
        }
        ccurl_opts_append_body(&st->opts, data, len, 1);
        free(data);
    } else {
        ccurl_opts_append_body(&st->opts, spec, strlen(spec), 1);
    }
    (void)strip_newlines;
    return CCURL_OK;
}

static int cli_add_data_urlencode(cli_state *st, const char *spec) {
    char *eq = strchr(spec, '=');
    char *at = strchr(spec, '@');
    char * CPLUS_NULLABLE encoded = NULL;
    unsigned char * CPLUS_NULLABLE file_data = NULL;
    size_t file_len = 0;
    if (eq) {
        size_t nl = (size_t)(eq - spec);
        char *enc = urle((const unsigned char *)eq + 1, strlen(eq + 1));
        if (!enc) return CCURL_ERR_OUT_OF_MEMORY;
        encoded = (char *)malloc(nl + 1 + strlen(enc) + 1);
        memcpy(encoded, spec, nl);
        encoded[nl] = '=';
        strcpy(encoded + nl + 1, enc);
        free(enc);
    } else if (at) {
        size_t nl = (size_t)(at - spec);
        if (cli_read_file(at + 1, &file_data, &file_len, 0) != 0) {
            fprintf(stderr, "ccurl: (26) Failed to open/read local data from file: %s\n", at + 1);
            st->parse_rc = CCURL_ERR_READ;
            return CCURL_ERR_READ;
        }
        {
            char *enc = urle(file_data, file_len);
            free(file_data);
            if (!enc) return CCURL_ERR_OUT_OF_MEMORY;
            if (nl > 0) {
                encoded = (char *)malloc(nl + 1 + strlen(enc) + 1);
                memcpy(encoded, spec, nl);
                encoded[nl] = '=';
                strcpy(encoded + nl + 1, enc);
            } else {
                encoded = enc;
                enc = NULL;
            }
            free(enc);
        }
    } else {
        encoded = urle((const unsigned char *)spec, strlen(spec));
    }
    if (!encoded) return CCURL_ERR_OUT_OF_MEMORY;
    ccurl_opts_append_body(&st->opts, encoded, strlen(encoded), 1);
    free(encoded);
    return CCURL_OK;
}

static int parse_seconds_ms(const char *s, long *out_ms) {
    char * CPLUS_NULLABLE end = NULL;
    double v;
    if (!s || !*s) return -1;
    errno = 0;
    v = strtod(s, &end);
    if (errno != 0 || end == s || *end != '\0' || v < 0) return -1;
    *out_ms = (long)(v * 1000.0 + 0.5);
    return 0;
}

static int add_url(cli_state *st, const char *url) {
    size_t n;
    char *copy;
    if (st->url_count >= CLI_MAX_URLS) {
        fprintf(stderr, "ccurl: too many URLs (max %d)\n", CLI_MAX_URLS);
        return -1;
    }
    if (strlen(url) >= 4096) {
        fprintf(stderr, "ccurl: URL too long\n");
        return -1;
    }
    n = strlen(url) + 1;
    copy = (char *)malloc(n);
    if (!copy) return -1;
    memcpy(copy, url, n);
    st->urls[st->url_count++] = copy;
    return 0;
}

static void upper_str(char *s) {
    char *p = s;
    while (*p) {
        *p = (char)toupper((unsigned char)*p);
        p++;
    }
}

/* Returns 0 ok, -1 on error (message already printed). */
static int apply_long(cli_state *st, const char *name, const char * CPLUS_NULLABLE val) {
    if (strcmp(name, "request") == 0) {
        snprintf(st->opts.method, sizeof(st->opts.method), "%s", val);
        upper_str(st->opts.method);
    } else if (strcmp(name, "header") == 0) {
        if (ccurl_opts_add_header(&st->opts, val) != CCURL_OK) {
            fprintf(stderr, "ccurl: invalid header: %s\n", val);
            return -1;
        }
    } else if (strcmp(name, "data") == 0) {
        if (cli_add_data(st, val, 1, 0) != CCURL_OK) return -1;
    } else if (strcmp(name, "data-binary") == 0) {
        if (cli_add_data(st, val, 0, 1) != CCURL_OK) return -1;
    } else if (strcmp(name, "data-urlencode") == 0) {
        if (cli_add_data_urlencode(st, val) != CCURL_OK) return -1;
    } else if (strcmp(name, "form") == 0) {
        if (ccurl_opts_add_form(&st->opts, val) != CCURL_OK) {
            fprintf(stderr, "ccurl: invalid form spec: %s\n", val);
            return -1;
        }
    } else if (strcmp(name, "upload-file") == 0) {
        ccurl_opts_set_upload(&st->opts, val);
    } else if (strcmp(name, "output") == 0) {
        snprintf(st->output, sizeof(st->output), "%s", val);
        st->has_output = 1;
        st->remote_name = 0;
    } else if (strcmp(name, "remote-name") == 0) {
        st->remote_name = 1;
        st->has_output = 0;
    } else if (strcmp(name, "output-dir") == 0) {
        snprintf(st->output_dir, sizeof(st->output_dir), "%s", val);
    } else if (strcmp(name, "head") == 0) {
        st->opts.headers_only = 1;
    } else if (strcmp(name, "include") == 0) {
        st->include_headers = 1;
    } else if (strcmp(name, "dump-header") == 0) {
        snprintf(st->dump_header, sizeof(st->dump_header), "%s", val);
        st->dump_header_set = 1;
    } else if (strcmp(name, "location") == 0) {
        st->opts.follow_redirects = 1;
    } else if (strcmp(name, "max-redirs") == 0) {
        int n = atoi(val);
        if (n < 0) { fprintf(stderr, "ccurl: --max-redirs expects a non-negative number\n"); return -1; }
        st->opts.max_redirects = n;
    } else if (strcmp(name, "cookie") == 0) {
        if (strchr(val, '=')) {
            snprintf(st->opts.cookie_header, sizeof(st->opts.cookie_header), "%s", val);
        } else {
            snprintf(st->opts.cookies_in, sizeof(st->opts.cookies_in), "%s", val);
        }
    } else if (strcmp(name, "cookie-jar") == 0) {
        snprintf(st->opts.cookies_out, sizeof(st->opts.cookies_out), "%s", val);
    } else if (strcmp(name, "user-agent") == 0) {
        snprintf(st->opts.user_agent, sizeof(st->opts.user_agent), "%s", val);
    } else if (strcmp(name, "referer") == 0) {
        snprintf(st->opts.referer, sizeof(st->opts.referer), "%s", val);
    } else if (strcmp(name, "user") == 0) {
        snprintf(st->opts.user, sizeof(st->opts.user), "%s", val);
    } else if (strcmp(name, "max-time") == 0) {
        if (parse_seconds_ms(val, &st->opts.max_time_ms) != 0) {
            fprintf(stderr, "ccurl: --max-time expects a number of seconds\n");
            return -1;
        }
    } else if (strcmp(name, "connect-timeout") == 0) {
        if (parse_seconds_ms(val, &st->opts.connect_timeout_ms) != 0) {
            fprintf(stderr, "ccurl: --connect-timeout expects a number of seconds\n");
            return -1;
        }
    } else if (strcmp(name, "compressed") == 0) {
        st->opts.compressed = 1;
    } else if (strcmp(name, "insecure") == 0) {
        st->opts.insecure = 1;
    } else if (strcmp(name, "cacert") == 0) {
        snprintf(st->opts.cacert, sizeof(st->opts.cacert), "%s", val);
    } else if (strcmp(name, "fail") == 0) {
        st->opts.fail_on_error = 1;
        st->fail_on_error = 1;
    } else if (strcmp(name, "fail-with-body") == 0) {
        st->opts.fail_on_error = 1;
        st->opts.fail_with_body = 1;
        st->fail_on_error = 1;
        st->fail_with_body = 1;
    } else if (strcmp(name, "silent") == 0) {
        st->silent = 1;
    } else if (strcmp(name, "show-error") == 0) {
        st->show_error = 1;
    } else if (strcmp(name, "verbose") == 0) {
        st->verbose = 1;
        st->opts.verbose = 1;
    } else if (strcmp(name, "write-out") == 0) {
        snprintf(st->write_out, sizeof(st->write_out), "%s", val);
        st->write_out_set = 1;
    } else if (strcmp(name, "chunked") == 0) {
        st->opts.chunked_request = 1;
    } else if (strcmp(name, "http1.1") == 0) {
        /* HTTP/1.1 is the only supported version. */
    } else if (strcmp(name, "no-keepalive") == 0) {
        st->opts.keep_alive = 0;
    } else if (strcmp(name, "progress") == 0) {
        st->progress_mode = 1;
    } else if (strcmp(name, "progress-bar") == 0) {
        st->progress_mode = 2;
    } else if (strcmp(name, "help") == 0) {
        fputs(CLI_USAGE, stdout);
        exit(0);
    } else if (strcmp(name, "version") == 0) {
        printf("ccurl %s\n", ccurl_version());
        printf("Protocols: http, https (HTTP/1.1 only; no HTTP/2)\n");
        printf("Features: TLS, gzip, deflate, cookies, redirects, chunked, multipart, keep-alive\n");
        printf("Built with C+ (https://github.com/haseeb-heaven/c-plus)\n");
        exit(0);
    } else if (strcmp(name, "selftest") == 0) {
        st->selftest = 1;
    } else {
        fprintf(stderr, "ccurl: option --%s: is unknown\n", name);
        fprintf(stderr, "ccurl: try 'ccurl --help' for more information\n");
        return -1;
    }
    return 0;
}

static int long_takes_value(const char *name) {
    static const char *with_val[] = {
        "request", "header", "data", "data-binary", "data-urlencode", "form",
        "upload-file", "output", "output-dir", "dump-header", "max-redirs",
        "cookie", "cookie-jar", "user-agent", "referer", "user", "max-time",
        "connect-timeout", "cacert", "write-out", NULL
    };
    int i;
    for (i = 0; with_val[i]; i++) if (strcmp(name, with_val[i]) == 0) return 1;
    return 0;
}

static int short_takes_value(char c) {
    return strchr("XHdAeuobcmTDFw", c) != NULL;
}

static int apply_short(cli_state *st, char c, const char * CPLUS_NULLABLE val) {
    switch (c) {
        case 'X': snprintf(st->opts.method, sizeof(st->opts.method), "%s", val); upper_str(st->opts.method); return 0;
        case 'H':
            if (ccurl_opts_add_header(&st->opts, val) != CCURL_OK) {
                fprintf(stderr, "ccurl: invalid header: %s\n", val);
                return -1;
            }
            return 0;
        case 'd': return cli_add_data(st, val, 1, 0) == CCURL_OK ? 0 : -1;
        case 'F':
            if (ccurl_opts_add_form(&st->opts, val) != CCURL_OK) {
                fprintf(stderr, "ccurl: invalid form spec: %s\n", val);
                return -1;
            }
            return 0;
        case 'T': ccurl_opts_set_upload(&st->opts, val); return 0;
        case 'o':
            snprintf(st->output, sizeof(st->output), "%s", val);
            st->has_output = 1;
            st->remote_name = 0;
            return 0;
        case 'O': st->remote_name = 1; st->has_output = 0; return 0;
        case 'I': st->opts.headers_only = 1; return 0;
        case 'i': st->include_headers = 1; return 0;
        case 'D':
            snprintf(st->dump_header, sizeof(st->dump_header), "%s", val);
            st->dump_header_set = 1;
            return 0;
        case 'L': st->opts.follow_redirects = 1; return 0;
        case 'b':
            if (strchr(val, '=')) snprintf(st->opts.cookie_header, sizeof(st->opts.cookie_header), "%s", val);
            else snprintf(st->opts.cookies_in, sizeof(st->opts.cookies_in), "%s", val);
            return 0;
        case 'c': snprintf(st->opts.cookies_out, sizeof(st->opts.cookies_out), "%s", val); return 0;
        case 'A': snprintf(st->opts.user_agent, sizeof(st->opts.user_agent), "%s", val); return 0;
        case 'e': snprintf(st->opts.referer, sizeof(st->opts.referer), "%s", val); return 0;
        case 'u': snprintf(st->opts.user, sizeof(st->opts.user), "%s", val); return 0;
        case 'm':
            if (parse_seconds_ms(val, &st->opts.max_time_ms) != 0) {
                fprintf(stderr, "ccurl: -m expects a number of seconds\n");
                return -1;
            }
            return 0;
        case 'w':
            snprintf(st->write_out, sizeof(st->write_out), "%s", val);
            st->write_out_set = 1;
            return 0;
        case 'k': st->opts.insecure = 1; return 0;
        case 'f':
            st->opts.fail_on_error = 1;
            st->fail_on_error = 1;
            return 0;
        case 's': st->silent = 1; return 0;
        case 'S': st->show_error = 1; return 0;
        case 'v': st->verbose = 1; st->opts.verbose = 1; return 0;
        case '#': st->progress_mode = 2; return 0;
        case 'h': fputs(CLI_USAGE, stdout); exit(0);
        case 'V':
            printf("ccurl %s\n", ccurl_version());
            printf("Protocols: http, https (HTTP/1.1 only; no HTTP/2)\n");
            printf("Features: TLS, gzip, deflate, cookies, redirects, chunked, multipart, keep-alive\n");
            printf("Built with C+ (https://github.com/haseeb-heaven/c-plus)\n");
            exit(0);
        default:
            fprintf(stderr, "ccurl: option -%c: is unknown\n", c);
            fprintf(stderr, "ccurl: try 'ccurl --help' for more information\n");
            return -1;
    }
}

static int parse_args(cli_state *st, int argc, char **argv) {
    int i, end_opts = 0;
    for (i = 1; i < argc; i++) {
        char *a = argv[i];
        if (end_opts || a[0] != '-' || a[1] == '\0') {
            if (add_url(st, a) != 0) return -1;
            continue;
        }
        if (strcmp(a, "--") == 0) { end_opts = 1; continue; }
        if (a[1] == '-') {
            char name[64];
            const char *eq = strchr(a + 2, '=');
            size_t nl = eq ? (size_t)(eq - (a + 2)) : strlen(a + 2);
            const char * CPLUS_NULLABLE val = NULL;
            if (nl == 0 || nl >= sizeof(name)) {
                fprintf(stderr, "ccurl: invalid option: %s\n", a);
                return -1;
            }
            memcpy(name, a + 2, nl);
            name[nl] = '\0';
            if (eq) val = eq + 1;
            else if (long_takes_value(name)) {
                if (i + 1 >= argc) {
                    fprintf(stderr, "ccurl: option --%s: requires a value\n", name);
                    return -1;
                }
                val = argv[++i];
            }
            if (apply_long(st, name, val) != 0) return -1;
        } else {
            size_t k;
            for (k = 1; a[k]; k++) {
                char c = a[k];
                if (short_takes_value(c)) {
                    const char *val;
                    if (a[k + 1]) val = a + k + 1;
                    else {
                        if (i + 1 >= argc) {
                            fprintf(stderr, "ccurl: option -%c: requires a value\n", c);
                            return -1;
                        }
                        val = argv[++i];
                    }
                    if (apply_short(st, c, val) != 0) return -1;
                    break;
                }
                if (apply_short(st, c, NULL) != 0) return -1;
            }
        }
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* Output                                                              */
/* ------------------------------------------------------------------ */

static int write_all(FILE *f, const void *data, size_t len) {
    if (len == 0) return 0;
    if (fwrite(data, 1, len, f) != len) return -1;
    return 0;
}

/* Resolve the destination for one URL. Returns 1 if the destination is a
 * file (path filled), 0 for stdout, -1 on error. */
static int resolve_destination(cli_state *st, const char *url, char *path, size_t pathsz) {
    if (st->remote_name) {
        char name[512];
        remote_name_for_url(url, name, sizeof(name));
        if (st->output_dir[0])
            snprintf(path, pathsz, "%s/%s", st->output_dir, name);
        else
            snprintf(path, pathsz, "%s", name);
        return 1;
    }
    if (st->has_output) {
        if (st->output_dir[0] && st->output[0] != '/')
            snprintf(path, pathsz, "%s/%s", st->output_dir, st->output);
        else
            snprintf(path, pathsz, "%s", st->output);
        return 1;
    }
    return 0;
}

static int write_body_to(FILE *f, cli_state *st, const ccurl_response *r,
                         const unsigned char *body, size_t body_len) {
    int rc = CCURL_OK;
    if (st->opts.headers_only) {
        if (write_all(f, r->headers, r->header_len) != 0) rc = CCURL_ERR_WRITE;
        return rc;
    }
    if (st->include_headers) {
        if (write_all(f, r->headers, r->header_len) != 0) rc = CCURL_ERR_WRITE;
    }
    if (rc == CCURL_OK && body && body_len > 0) {
        if (write_all(f, body, body_len) != 0) rc = CCURL_ERR_WRITE;
    }
    return rc;
}

static int write_output(cli_state *st, const char *url, const ccurl_response *r,
                        const unsigned char *body, size_t body_len) {
    char path[2048];
    int dest = resolve_destination(st, url, path, sizeof(path));
    if (dest != 0) {
        FILE *f = fopen(path, "wb");
        int rc;
        if (!f) {
            fprintf(stderr, "ccurl: (23) Failed to open output file: %s\n", path);
            return CCURL_ERR_WRITE;
        }
        rc = write_body_to(f, st, r, body, body_len);
        if (fclose(f) != 0 && rc == CCURL_OK) rc = CCURL_ERR_WRITE;
        if (rc == CCURL_ERR_WRITE) fprintf(stderr, "ccurl: (23) Failed writing to output file: %s\n", path);
        return rc;
    }
    {
        int rc = write_body_to(stdout, st, r, body, body_len);
        fflush(stdout);
        if (rc == CCURL_ERR_WRITE) fprintf(stderr, "ccurl: (23) Failed writing to output\n");
        return rc;
    }
}

static int run_transfer(cli_state *st, const char *url) {
    ccurl_response resp;
    char req_url[4096];
    int rc;
    ccurl_response_init(&resp);
    snprintf(req_url, sizeof(req_url), "%s", url);
    if (st->opts.upload_path[0]) {
        /* -T with a URL ending in '/': append the local base name. */
        ccurl_url u;
        int rc_parse = ccurl_url_parse(req_url, &u);
        if (rc_parse == CCURL_OK) {
            size_t l = strlen(u.path);
            if (l > 0 && u.path[l - 1] == '/') {
                char grown[4096];
                snprintf(grown, sizeof(grown), "%s%s", req_url, base_name(st->opts.upload_path));
                snprintf(req_url, sizeof(req_url), "%s", grown);
            }
        }
    }
    progress_begin(st);
    rc = ccurl_perform(st->sess, &st->opts, req_url, &resp);

    if (st->dump_header_set && (rc == CCURL_OK || rc == CCURL_ERR_HTTP_ERROR)) {
        FILE *df = fopen(st->dump_header, "wb");
        if (!df) {
            fprintf(stderr, "ccurl: (23) Failed to open header dump file: %s\n", st->dump_header);
            if (rc == CCURL_OK) rc = CCURL_ERR_WRITE;
        } else {
            write_all(df, resp.headers, resp.header_len);
            fclose(df);
        }
    }

    if (rc == CCURL_OK || (rc == CCURL_ERR_HTTP_ERROR && st->fail_with_body)) {
        int wrc = write_output(st, req_url, &resp, resp.body, resp.body_len);
        if (wrc != CCURL_OK) rc = wrc;
    }

    progress_end(st, &resp);

    if (st->write_out_set) {
        char wbuf[65536];
        if (ccurl_format_writeout(st->write_out, &st->opts, &resp, wbuf, sizeof(wbuf)) >= 0)
            fputs(wbuf, stdout);
        fflush(stdout);
    }

    if (rc != CCURL_OK) {
        if (!st->silent || st->show_error) {
            if (rc == CCURL_ERR_HTTP_ERROR)
                fprintf(stderr, "ccurl: (22) The requested URL returned error: %d\n", resp.status);
            else
                fprintf(stderr, "ccurl: (%d) %s\n", rc, ccurl_strerror(rc));
        }
    }
    ccurl_response_free(&resp);
    return rc;
}

int main(int argc, char **argv) {
    cli_state st;
    int i, rc = CCURL_OK;
    memset(&st, 0, sizeof(st));
    if (argc < 2) {
        fputs(CLI_USAGE, stderr);
        return CCURL_ERR_UNKNOWN_OPTION;
    }
    ccurl_opts_init(&st.opts);
    if (parse_args(&st, argc, argv) != 0) {
        int prc = st.parse_rc ? st.parse_rc : CCURL_ERR_UNKNOWN_OPTION;
        ccurl_opts_free(&st.opts);
        return prc;
    }
    if (st.selftest) {
        int fails = ccurl_selftest(st.verbose);
        ccurl_opts_free(&st.opts);
        return fails ? 1 : 0;
    }
    if (st.url_count == 0) {
        fprintf(stderr, "ccurl: no URL specified\n");
        fprintf(stderr, "ccurl: try 'ccurl --help' for more information\n");
        ccurl_opts_free(&st.opts);
        return CCURL_ERR_UNKNOWN_OPTION;
    }
    st.sess = ccurl_session_new();
    if (!st.sess) {
        fprintf(stderr, "ccurl: (2) failed to initialize\n");
        ccurl_opts_free(&st.opts);
        return CCURL_ERR_INIT;
    }
    for (i = 0; i < st.url_count; i++) {
        int one = run_transfer(&st, st.urls[i]);
        if (one != CCURL_OK && rc == CCURL_OK) rc = one;
        free(st.urls[i]);
    }
    ccurl_session_free(st.sess);
    ccurl_opts_free(&st.opts);
    return rc;
}
