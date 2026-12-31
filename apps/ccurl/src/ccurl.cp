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
#include <cplus/cplus.h>
#include <cplus/vector.h>
#include <cplus/string.h>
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

class Progress {
    int enabled;
    int bar;
    int tty;
    double start_ms;
    double last_draw_ms;
    size_t last_bytes;
    int printed_header;

    Progress() {
        this->enabled = 0;
        this->bar = 0;
        this->tty = 0;
        this->start_ms = 0.0;
        this->last_draw_ms = 0.0;
        this->last_bytes = 0;
        this->printed_header = 0;
    }

    void drop(void) { }

    void draw_line(size_t received, size_t total, int final) {
        double elapsed = (now_ms() - this->start_ms) / 1000.0;
        double speed = elapsed > 0.001 ? (double)received / elapsed : 0.0;
        char sb[32], tb[32];
        fmt_bytes(speed, sb, sizeof(sb));
        if (this->bar) {
            int width = 24;
            double pct = total > 0 ? (100.0 * (double)received / (double)total) : 0.0;
            int fill = (int)(pct * width / 100.0);
            string<stack> bar = "";
            int k;
            if (fill > width) fill = width;
            if (fill < 0) fill = 0;
            for (k = 0; k < width; k++) bar.push(k < fill ? '#' : ' ');
            if (final) {
                fmt_bytes((double)received, tb, sizeof(tb));
                fprintf(stderr, "[%s] %5.1f%%  %s bytes in %.2fs (%s/s)\n", bar.c_str(), pct, tb, elapsed, sb);
            } else {
                fprintf(stderr, "\r[%s] %5.1f%%  %zu/%zu bytes", bar.c_str(), pct, received, total);
                fflush(stderr);
            }
            bar.drop();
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
};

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

class Bytes {
    vector<unsigned char, stack> data;

    Bytes() { }
    void drop(void) { this->data.drop(); }
    void clear(void) { this->data.clear(); }
    size_t len(void) { return this->data.len(); }
    unsigned char get(size_t i) { return this->data.get(i); }
    void pushb(unsigned char c) { this->data.push(c); }
};

class Str {
    string<stack> s;

    Str() { }
    void drop(void) { this->s.drop(); }
    void clear(void) { this->s.clear(); }
    void push(char ch) { this->s.push(ch); }
    void append(const char *p) { this->s.append(p); }
    const char *c_str(void) { return this->s.c_str(); }
    size_t length(void) { return this->s.length(); }
};

static int cli_read_file(const char *path, Bytes *out, int strip_newlines) {
    FILE *f = fopen(path, "rb");
    unsigned char tmp[8192];
    if (!f) return -1;
    out->clear();
    for (;;) {
        size_t n = fread(tmp, 1, sizeof(tmp), f);
        if (n > 0) {
            size_t i;
            for (i = 0; i < n; i++) out->pushb(tmp[i]);
        }
        if (n == 0) break;
    }
    if (ferror(f)) { fclose(f); return -1; }
    fclose(f);
    if (strip_newlines) {
        Bytes kept = Bytes();
        size_t i;
        for (i = 0; i < out->len(); i++) {
            unsigned char c = out->get(i);
            if (c == '\r' || c == '\n') continue;
            kept.pushb(c);
        }
        out->clear();
        for (i = 0; i < kept.len(); i++) out->pushb(kept.get(i));
        kept.drop();
    }
    return 0;
}

static void urle(const unsigned char *in, size_t len, Str *out) {
    static const char hex[] = "0123456789ABCDEF";
    size_t i;
    out->clear();
    for (i = 0; i < len; i++) {
        unsigned char c = in[i];
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') out->push((char)c);
        else {
            out->push('%');
            out->push(hex[c >> 4]);
            out->push(hex[c & 15]);
        }
    }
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

static void upper_str(char *s) {
    char *p = s;
    while (*p) {
        *p = (char)toupper((unsigned char)*p);
        p++;
    }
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

static int write_all(FILE *f, const void *data, size_t len) {
    if (len == 0) return 0;
    if (fwrite(data, 1, len, f) != len) return -1;
    return 0;
}

/* ------------------------------------------------------------------ */
/* CLI state                                                           */
/* ------------------------------------------------------------------ */

static void cli_progress_cb(void *ud, size_t received, size_t total);

class cli_state {
    ccurl_opts opts;
    ccurl_session *sess;
    string<stack> output;
    int has_output;
    int remote_name;
    string<stack> output_dir;
    int include_headers;
    int dump_header_set;
    string<stack> dump_header;
    string<stack> write_out;
    int write_out_set;
    int silent;
    int show_error;
    int progress_mode; /* 0 auto, 1 forced, 2 bar, 3 off */
    int fail_on_error;
    int fail_with_body;
    int verbose;
    vector<string<stack>, stack> urls;
    int selftest;
    int parse_rc;
    Progress prog;

    cli_state() {
        this->sess = NULL;
        this->has_output = 0;
        this->remote_name = 0;
        this->include_headers = 0;
        this->dump_header_set = 0;
        this->write_out_set = 0;
        this->silent = 0;
        this->show_error = 0;
        this->progress_mode = 0;
        this->fail_on_error = 0;
        this->fail_with_body = 0;
        this->verbose = 0;
        this->selftest = 0;
        this->parse_rc = 0;
    }

    void drop(void) {
        this->urls.drop();
        this->output.drop();
        this->output_dir.drop();
        this->dump_header.drop();
        this->write_out.drop();
    }

    int add_url(const char *url) {
        string<stack> copy = "";
        if (this->urls.len() >= CLI_MAX_URLS) {
            fprintf(stderr, "ccurl: too many URLs (max %d)\n", CLI_MAX_URLS);
            return -1;
        }
        if (strlen(url) >= 4096) {
            fprintf(stderr, "ccurl: URL too long\n");
            return -1;
        }
        copy.append(url);
        this->urls.push(copy);
        copy.drop();
        return 0;
    }

    int add_data(const char *spec, int strip_newlines, int binary) {
        if (spec[0] == '@') {
            Bytes data = Bytes();
            unsigned char *raw;
            size_t i;
            if (cli_read_file(spec + 1, &data, !binary) != 0) {
                fprintf(stderr, "ccurl: (26) Failed to open/read local data from file: %s\n", spec + 1);
                this->parse_rc = CCURL_ERR_READ;
                return CCURL_ERR_READ;
            }
            raw = (unsigned char *)cplus_alloc(data.len() > 0 ? data.len() : 1);
            for (i = 0; i < data.len(); i++) raw[i] = data.get(i);
            ccurl_opts_append_body(&this->opts, raw, data.len(), 1);
            cplus_release(raw);
            data.drop();
        } else {
            ccurl_opts_append_body(&this->opts, spec, strlen(spec), 1);
        }
        (void)strip_newlines;
        return CCURL_OK;
    }

    int add_data_urlencode(const char *spec) {
        const char *eq = strchr(spec, '=');
        const char *at = strchr(spec, '@');
        Str encoded = Str();
        if (eq) {
            Str enc = Str();
            size_t i;
            urle((const unsigned char *)eq + 1, strlen(eq + 1), &enc);
            for (i = 0; i < (size_t)(eq - spec); i++) encoded.push(spec[i]);
            encoded.push('=');
            encoded.append(enc.c_str());
            enc.drop();
        } else if (at) {
            Bytes file_data = Bytes();
            Str enc = Str();
            if (cli_read_file(at + 1, &file_data, 0) != 0) {
                fprintf(stderr, "ccurl: (26) Failed to open/read local data from file: %s\n", at + 1);
                this->parse_rc = CCURL_ERR_READ;
                return CCURL_ERR_READ;
            }
            {
                size_t fl = file_data.len();
                size_t i;
                unsigned char *raw = (unsigned char *)cplus_alloc(fl > 0 ? fl : 1);
                for (i = 0; i < fl; i++) raw[i] = file_data.get(i);
                urle(raw, fl, &enc);
                cplus_release(raw);
            }
            file_data.drop();
            if (at - spec > 0) {
                size_t i;
                for (i = 0; i < (size_t)(at - spec); i++) encoded.push(spec[i]);
                encoded.push('=');
                encoded.append(enc.c_str());
            } else {
                encoded.append(enc.c_str());
            }
            enc.drop();
        } else {
            urle((const unsigned char *)spec, strlen(spec), &encoded);
        }
        ccurl_opts_append_body(&this->opts, encoded.c_str(), encoded.length(), 1);
        encoded.drop();
        return CCURL_OK;
    }

    /* Returns 0 ok, -1 on error (message already printed). */
    int apply_long(const char *name, const char * CPLUS_NULLABLE val) {
        if (strcmp(name, "request") == 0) {
            snprintf(this->opts.method, sizeof(this->opts.method), "%s", val);
            upper_str(this->opts.method);
        } else if (strcmp(name, "header") == 0) {
            if (ccurl_opts_add_header(&this->opts, val) != CCURL_OK) {
                fprintf(stderr, "ccurl: invalid header: %s\n", val);
                return -1;
            }
        } else if (strcmp(name, "data") == 0) {
            if (this->add_data(val, 1, 0) != CCURL_OK) return -1;
        } else if (strcmp(name, "data-binary") == 0) {
            if (this->add_data(val, 0, 1) != CCURL_OK) return -1;
        } else if (strcmp(name, "data-urlencode") == 0) {
            if (this->add_data_urlencode(val) != CCURL_OK) return -1;
        } else if (strcmp(name, "form") == 0) {
            if (ccurl_opts_add_form(&this->opts, val) != CCURL_OK) {
                fprintf(stderr, "ccurl: invalid form spec: %s\n", val);
                return -1;
            }
        } else if (strcmp(name, "upload-file") == 0) {
            ccurl_opts_set_upload(&this->opts, val);
        } else if (strcmp(name, "output") == 0) {
            this->output.clear();
            this->output.append(val);
            this->has_output = 1;
            this->remote_name = 0;
        } else if (strcmp(name, "remote-name") == 0) {
            this->remote_name = 1;
            this->has_output = 0;
        } else if (strcmp(name, "output-dir") == 0) {
            this->output_dir.clear();
            this->output_dir.append(val);
        } else if (strcmp(name, "head") == 0) {
            this->opts.headers_only = 1;
        } else if (strcmp(name, "include") == 0) {
            this->include_headers = 1;
        } else if (strcmp(name, "dump-header") == 0) {
            this->dump_header.clear();
            this->dump_header.append(val);
            this->dump_header_set = 1;
        } else if (strcmp(name, "location") == 0) {
            this->opts.follow_redirects = 1;
        } else if (strcmp(name, "max-redirs") == 0) {
            int n = atoi(val);
            if (n < 0) { fprintf(stderr, "ccurl: --max-redirs expects a non-negative number\n"); return -1; }
            this->opts.max_redirects = n;
        } else if (strcmp(name, "cookie") == 0) {
            if (strchr(val, '=')) {
                snprintf(this->opts.cookie_header, sizeof(this->opts.cookie_header), "%s", val);
            } else {
                snprintf(this->opts.cookies_in, sizeof(this->opts.cookies_in), "%s", val);
            }
        } else if (strcmp(name, "cookie-jar") == 0) {
            snprintf(this->opts.cookies_out, sizeof(this->opts.cookies_out), "%s", val);
        } else if (strcmp(name, "user-agent") == 0) {
            snprintf(this->opts.user_agent, sizeof(this->opts.user_agent), "%s", val);
        } else if (strcmp(name, "referer") == 0) {
            snprintf(this->opts.referer, sizeof(this->opts.referer), "%s", val);
        } else if (strcmp(name, "user") == 0) {
            snprintf(this->opts.user, sizeof(this->opts.user), "%s", val);
        } else if (strcmp(name, "max-time") == 0) {
            if (parse_seconds_ms(val, &this->opts.max_time_ms) != 0) {
                fprintf(stderr, "ccurl: --max-time expects a number of seconds\n");
                return -1;
            }
        } else if (strcmp(name, "connect-timeout") == 0) {
            if (parse_seconds_ms(val, &this->opts.connect_timeout_ms) != 0) {
                fprintf(stderr, "ccurl: --connect-timeout expects a number of seconds\n");
                return -1;
            }
        } else if (strcmp(name, "compressed") == 0) {
            this->opts.compressed = 1;
        } else if (strcmp(name, "insecure") == 0) {
            this->opts.insecure = 1;
        } else if (strcmp(name, "cacert") == 0) {
            snprintf(this->opts.cacert, sizeof(this->opts.cacert), "%s", val);
        } else if (strcmp(name, "fail") == 0) {
            this->opts.fail_on_error = 1;
            this->fail_on_error = 1;
        } else if (strcmp(name, "fail-with-body") == 0) {
            this->opts.fail_on_error = 1;
            this->opts.fail_with_body = 1;
            this->fail_on_error = 1;
            this->fail_with_body = 1;
        } else if (strcmp(name, "silent") == 0) {
            this->silent = 1;
        } else if (strcmp(name, "show-error") == 0) {
            this->show_error = 1;
        } else if (strcmp(name, "verbose") == 0) {
            this->verbose = 1;
            this->opts.verbose = 1;
        } else if (strcmp(name, "write-out") == 0) {
            this->write_out.clear();
            this->write_out.append(val);
            this->write_out_set = 1;
        } else if (strcmp(name, "chunked") == 0) {
            this->opts.chunked_request = 1;
        } else if (strcmp(name, "http1.1") == 0) {
            /* HTTP/1.1 is the only supported version. */
        } else if (strcmp(name, "no-keepalive") == 0) {
            this->opts.keep_alive = 0;
        } else if (strcmp(name, "progress") == 0) {
            this->progress_mode = 1;
        } else if (strcmp(name, "progress-bar") == 0) {
            this->progress_mode = 2;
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
            this->selftest = 1;
        } else {
            fprintf(stderr, "ccurl: option --%s: is unknown\n", name);
            fprintf(stderr, "ccurl: try 'ccurl --help' for more information\n");
            return -1;
        }
        return 0;
    }

    int apply_short(char c, const char * CPLUS_NULLABLE val) {
        switch (c) {
            case 'X': snprintf(this->opts.method, sizeof(this->opts.method), "%s", val); upper_str(this->opts.method); return 0;
            case 'H':
                if (ccurl_opts_add_header(&this->opts, val) != CCURL_OK) {
                    fprintf(stderr, "ccurl: invalid header: %s\n", val);
                    return -1;
                }
                return 0;
            case 'd': return this->add_data(val, 1, 0) == CCURL_OK ? 0 : -1;
            case 'F':
                if (ccurl_opts_add_form(&this->opts, val) != CCURL_OK) {
                    fprintf(stderr, "ccurl: invalid form spec: %s\n", val);
                    return -1;
                }
                return 0;
            case 'T': ccurl_opts_set_upload(&this->opts, val); return 0;
            case 'o':
                this->output.clear();
                this->output.append(val);
                this->has_output = 1;
                this->remote_name = 0;
                return 0;
            case 'O': this->remote_name = 1; this->has_output = 0; return 0;
            case 'I': this->opts.headers_only = 1; return 0;
            case 'i': this->include_headers = 1; return 0;
            case 'D':
                this->dump_header.clear();
                this->dump_header.append(val);
                this->dump_header_set = 1;
                return 0;
            case 'L': this->opts.follow_redirects = 1; return 0;
            case 'b':
                if (strchr(val, '=')) snprintf(this->opts.cookie_header, sizeof(this->opts.cookie_header), "%s", val);
                else snprintf(this->opts.cookies_in, sizeof(this->opts.cookies_in), "%s", val);
                return 0;
            case 'c': snprintf(this->opts.cookies_out, sizeof(this->opts.cookies_out), "%s", val); return 0;
            case 'A': snprintf(this->opts.user_agent, sizeof(this->opts.user_agent), "%s", val); return 0;
            case 'e': snprintf(this->opts.referer, sizeof(this->opts.referer), "%s", val); return 0;
            case 'u': snprintf(this->opts.user, sizeof(this->opts.user), "%s", val); return 0;
            case 'm':
                if (parse_seconds_ms(val, &this->opts.max_time_ms) != 0) {
                    fprintf(stderr, "ccurl: -m expects a number of seconds\n");
                    return -1;
                }
                return 0;
            case 'w':
                this->write_out.clear();
                this->write_out.append(val);
                this->write_out_set = 1;
                return 0;
            case 'k': this->opts.insecure = 1; return 0;
            case 'f':
                this->opts.fail_on_error = 1;
                this->fail_on_error = 1;
                return 0;
            case 's': this->silent = 1; return 0;
            case 'S': this->show_error = 1; return 0;
            case 'v': this->verbose = 1; this->opts.verbose = 1; return 0;
            case '#': this->progress_mode = 2; return 0;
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

    int parse_args(int argc, char **argv) {
        int i, end_opts = 0;
        for (i = 1; i < argc; i++) {
            char *a = argv[i];
            if (end_opts || a[0] != '-' || a[1] == '\0') {
                if (this->add_url(a) != 0) return -1;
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
                if (this->apply_long(name, val) != 0) return -1;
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
                        if (this->apply_short(c, val) != 0) return -1;
                        break;
                    }
                    if (this->apply_short(c, NULL) != 0) return -1;
                }
            }
        }
        return 0;
    }

    /* Progress meter ------------------------------------------------- */

    void progress_begin(void) {
        Progress *p = &this->prog;
        p->enabled = 0;
        p->bar = 0;
        p->tty = 0;
        p->start_ms = 0.0;
        p->last_draw_ms = 0.0;
        p->last_bytes = 0;
        p->printed_header = 0;
        p->bar = (this->progress_mode == 2);
        p->tty = isatty(fileno(stderr)) ? 1 : 0;
        if (this->progress_mode == 3 || this->silent || this->verbose) p->enabled = 0;
        else if (this->progress_mode == 1 || this->progress_mode == 2) p->enabled = 1;
        else p->enabled = p->tty;
        p->start_ms = now_ms();
        p->last_draw_ms = p->start_ms;
        if (p->enabled && !p->bar) {
            fprintf(stderr, "  %% Total    %% Received %% Xferd  Average Speed   Time    Time     Time  Current\n");
            fprintf(stderr, "                                 Dload  Upload   Total   Spent    Left  Speed\n");
        }
        this->opts.progress = p->enabled ? cli_progress_cb : NULL;
        this->opts.progress_ud = this;
    }

    void progress_end(const ccurl_response *r) {
        Progress *p = &this->prog;
        if (!p->enabled) return;
        if (p->tty && !p->bar && p->last_bytes > 0) fprintf(stderr, "\n");
        p->draw_line(r->raw_body_bytes ? r->raw_body_bytes : r->body_len,
                     r->raw_body_bytes ? r->raw_body_bytes : r->body_len, 1);
        this->opts.progress = NULL;
    }

    /* Output --------------------------------------------------------- */

    /* Resolve the destination for one URL. Returns 1 if the destination is a
     * file (path filled), 0 for stdout, -1 on error. */
    int resolve_destination(const char *url, char *path, size_t pathsz) {
        if (this->remote_name) {
            char name[512];
            remote_name_for_url(url, name, sizeof(name));
            if (this->output_dir.c_str()[0])
                snprintf(path, pathsz, "%s/%s", this->output_dir.c_str(), name);
            else
                snprintf(path, pathsz, "%s", name);
            return 1;
        }
        if (this->has_output) {
            if (this->output_dir.c_str()[0] && this->output.c_str()[0] != '/')
                snprintf(path, pathsz, "%s/%s", this->output_dir.c_str(), this->output.c_str());
            else
                snprintf(path, pathsz, "%s", this->output.c_str());
            return 1;
        }
        return 0;
    }

    int write_body_to(FILE *f, const ccurl_response *r,
                      const unsigned char *body, size_t body_len) {
        int rc = CCURL_OK;
        if (this->opts.headers_only) {
            if (write_all(f, r->headers, r->header_len) != 0) rc = CCURL_ERR_WRITE;
            return rc;
        }
        if (this->include_headers) {
            if (write_all(f, r->headers, r->header_len) != 0) rc = CCURL_ERR_WRITE;
        }
        if (rc == CCURL_OK && body && body_len > 0) {
            if (write_all(f, body, body_len) != 0) rc = CCURL_ERR_WRITE;
        }
        return rc;
    }

    int write_output(const char *url, const ccurl_response *r,
                     const unsigned char *body, size_t body_len) {
        char path[2048];
        int dest = this->resolve_destination(url, path, sizeof(path));
        if (dest != 0) {
            FILE *f = fopen(path, "wb");
            int rc;
            if (!f) {
                fprintf(stderr, "ccurl: (23) Failed to open output file: %s\n", path);
                return CCURL_ERR_WRITE;
            }
            rc = this->write_body_to(f, r, body, body_len);
            if (fclose(f) != 0 && rc == CCURL_OK) rc = CCURL_ERR_WRITE;
            if (rc == CCURL_ERR_WRITE) fprintf(stderr, "ccurl: (23) Failed writing to output file: %s\n", path);
            return rc;
        }
        {
            int rc = this->write_body_to(stdout, r, body, body_len);
            fflush(stdout);
            if (rc == CCURL_ERR_WRITE) fprintf(stderr, "ccurl: (23) Failed writing to output\n");
            return rc;
        }
    }

    int run_transfer(const char *url) {
        ccurl_response resp;
        char req_url[4096];
        int rc;
        ccurl_response_init(&resp);
        snprintf(req_url, sizeof(req_url), "%s", url);
        if (this->opts.upload_path[0]) {
            /* -T with a URL ending in '/': append the local base name. */
            ccurl_url u;
            int rc_parse = ccurl_url_parse(req_url, &u);
            if (rc_parse == CCURL_OK) {
                size_t l = strlen(u.path);
                if (l > 0 && u.path[l - 1] == '/') {
                    char grown[4096];
                    snprintf(grown, sizeof(grown), "%s%s", req_url, base_name(this->opts.upload_path));
                    snprintf(req_url, sizeof(req_url), "%s", grown);
                }
            }
        }
        this->progress_begin();
        rc = ccurl_perform(this->sess, &this->opts, req_url, &resp);

        if (this->dump_header_set && (rc == CCURL_OK || rc == CCURL_ERR_HTTP_ERROR)) {
            FILE *df = fopen(this->dump_header.c_str(), "wb");
            if (!df) {
                fprintf(stderr, "ccurl: (23) Failed to open header dump file: %s\n", this->dump_header.c_str());
                if (rc == CCURL_OK) rc = CCURL_ERR_WRITE;
            } else {
                write_all(df, resp.headers, resp.header_len);
                fclose(df);
            }
        }

        if (rc == CCURL_OK || (rc == CCURL_ERR_HTTP_ERROR && this->fail_with_body)) {
            int wrc = this->write_output(req_url, &resp, resp.body, resp.body_len);
            if (wrc != CCURL_OK) rc = wrc;
        }

        this->progress_end(&resp);

        if (this->write_out_set) {
            char wbuf[65536];
            if (ccurl_format_writeout(this->write_out.c_str(), &this->opts, &resp, wbuf, sizeof(wbuf)) >= 0)
                fputs(wbuf, stdout);
            fflush(stdout);
        }

        if (rc != CCURL_OK) {
            if (!this->silent || this->show_error) {
                if (rc == CCURL_ERR_HTTP_ERROR)
                    fprintf(stderr, "ccurl: (22) The requested URL returned error: %d\n", resp.status);
                else
                    fprintf(stderr, "ccurl: (%d) %s\n", rc, ccurl_strerror(rc));
            }
        }
        ccurl_response_free(&resp);
        return rc;
    }
};

static void cli_progress_cb(void *ud, size_t received, size_t total) {
    cli_state *st = (cli_state *)ud;
    Progress *p = &st->prog;
    double now = now_ms();
    if (!p->enabled) return;
    if (p->tty && now - p->last_draw_ms >= 80.0) {
        p->last_draw_ms = now;
        p->last_bytes = received;
        p->draw_line(received, total, 0);
    }
}

int main(int argc, char **argv) {
    cli_state st = cli_state();
    int i, rc = CCURL_OK;
    if (argc < 2) {
        fputs(CLI_USAGE, stderr);
        return CCURL_ERR_UNKNOWN_OPTION;
    }
    ccurl_opts_init(&st.opts);
    if (st.parse_args(argc, argv) != 0) {
        int prc = st.parse_rc ? st.parse_rc : CCURL_ERR_UNKNOWN_OPTION;
        ccurl_opts_free(&st.opts);
        return prc;
    }
    if (st.selftest) {
        int fails = ccurl_selftest(st.verbose);
        ccurl_opts_free(&st.opts);
        return fails ? 1 : 0;
    }
    if (st.urls.len() == 0) {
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
    for (i = 0; i < (int)st.urls.len(); i++) {
        string<stack> one_url = st.urls.get((size_t)i);
        int one = st.run_transfer(one_url.c_str());
        if (one != CCURL_OK && rc == CCURL_OK) rc = one;
        one_url.drop();
    }
    ccurl_session_free(st.sess);
    ccurl_opts_free(&st.opts);
    return rc;
}
