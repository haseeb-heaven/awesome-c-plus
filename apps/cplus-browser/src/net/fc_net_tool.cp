/* fc_net_tool.cp — command-line driver for the fc_net module.
 *
 * Used by tests/cplus-browser/test_net.py to exercise the frozen fc_net.hp
 * contract from Python over a loopback server:
 *
 *   fc_net_tool get <url> [-o FILE] [--meta]
 *               [--timeout MS] [--user-agent UA] [-H 'Name: value']...
 *               [--cookie VALUE] [-k] [--no-redirect]
 *               [--max-redirects N] [--no-decompress] [--cache] [--jar]
 *   fc_net_tool resolve <base> <rel>
 *   fc_net_tool is-url <string>
 *   fc_net_tool file <path> [-o FILE]
 *   fc_net_tool inflate <gzip|deflate|brotli> <in> [-o FILE]
 *   fc_net_tool cookie [--url URL] [--store 'Set-Cookie']... [--for URL]...
 *   fc_net_tool selftest
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "cplus/cplus.h"
#include "../include/fc_net.hp"

int fc_net_selftest(int verbose);
const char *fc_net_strerror(int code);

static void json_string(FILE *f, const char *s) {
    const unsigned char *p = (const unsigned char *)(s ? s : "");
    fputc('"', f);
    for (; *p; p++) {
        switch (*p) {
            case '"': fputs("\\\"", f); break;
            case '\\': fputs("\\\\", f); break;
            case '\n': fputs("\\n", f); break;
            case '\r': fputs("\\r", f); break;
            case '\t': fputs("\\t", f); break;
            default:
                if (*p < 0x20 || *p >= 0x7f) fprintf(f, "\\u%04x", *p);
                else fputc(*p, f);
        }
    }
    fputc('"', f);
}

static int write_out_file(const char *path, const unsigned char *data, uint32_t len) {
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    if (len > 0 && fwrite(data, 1, len, f) != len) { fclose(f); return -1; }
    if (fclose(f) != 0) return -1;
    return 0;
}

static int write_named_out(const char *path, const unsigned char *data, uint32_t len) {
    if (write_out_file(path, data, len) != 0) {
        fprintf(stderr, "fc_net_tool: cannot write %s\n", path);
        return 20;
    }
    return 0;
}

static int cmd_get(int argc, char **argv) {
    fc_net_opts opts;
    fc_http_response resp;
    fc_cookie_jar * CPLUS_NULLABLE jar = NULL;
    const char * CPLUS_NULLABLE url = NULL;
    const char * CPLUS_NULLABLE outfile = NULL;
    char extra[8192];
    int meta = 0;
    int i;
    int rc;

    fc_net_opts_default(&opts);
    extra[0] = '\0';
    for (i = 0; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "-o") == 0 && i + 1 < argc) outfile = argv[++i];
        else if (strcmp(a, "--meta") == 0) meta = 1;
        else if (strcmp(a, "--timeout") == 0 && i + 1 < argc) opts.timeout_ms = atoi(argv[++i]);
        else if (strcmp(a, "--user-agent") == 0 && i + 1 < argc) opts.user_agent = argv[++i];
        else if (strcmp(a, "-H") == 0 && i + 1 < argc) {
            const char *h = argv[++i];
            if (strlen(extra) + strlen(h) + 3 < sizeof(extra)) {
                strcat(extra, h);
                strcat(extra, "\r\n");
            }
        } else if (strcmp(a, "--cookie") == 0 && i + 1 < argc) opts.cookie = argv[++i];
        else if (strcmp(a, "-k") == 0) opts.insecure = 1;
        else if (strcmp(a, "--no-redirect") == 0) opts.follow_redirects = 0;
        else if (strcmp(a, "--max-redirects") == 0 && i + 1 < argc) opts.max_redirects = atoi(argv[++i]);
        else if (strcmp(a, "--no-decompress") == 0) opts.decompress = 0;
        else if (strcmp(a, "--cache") == 0) opts.use_cache = 1;
        else if (strcmp(a, "--jar") == 0) jar = fc_cookie_jar_new();
        else if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) {
            fprintf(stderr, "usage: fc_net_tool get <url> [options]\n");
            return 2;
        } else if (url == NULL && a[0] != '-') url = a;
        else {
            fprintf(stderr, "fc_net_tool: unknown option %s\n", a);
            return 2;
        }
    }
    if (!url) { fprintf(stderr, "fc_net_tool: missing url\n"); return 2; }
    if (extra[0]) opts.extra_headers = extra;

    memset(&resp, 0, sizeof(resp));
    rc = fc_net_fetch(url, &opts, jar, &resp);
    if (jar) { fc_cookie_jar_drop(cplus_move(jar)); jar = NULL; }
    if (rc != 0) {
        fprintf(stderr, "fetch error %d: %s\n", rc, fc_net_strerror(rc));
        fc_net_response_drop(&resp);
        return rc;
    }
    if (outfile) {
        if (write_named_out(outfile, resp.body, resp.body_len) != 0) {
            fc_net_response_drop(&resp);
            return 20;
        }
    }
    if (meta || outfile) {
        printf("{\"status\":%d,\"content_type\":", resp.status);
        json_string(stdout, resp.content_type);
        printf(",\"final_url\":");
        json_string(stdout, resp.final_url);
        printf(",\"elapsed_ms\":%lld,\"body_len\":%u,\"header_count\":%u,\"headers\":[",
               (long long)resp.elapsed_ms, resp.body_len, resp.header_count);
        for (uint32_t h = 0; h < resp.header_count; h++) {
            if (h) putchar(',');
            putchar('[');
            json_string(stdout, resp.headers[h].name);
            putchar(',');
            json_string(stdout, resp.headers[h].value);
            putchar(']');
        }
        printf("]}\n");
    }
    if (!outfile && !meta && resp.body && resp.body_len > 0) {
        if (fwrite(resp.body, 1, resp.body_len, stdout) != resp.body_len) {
            fc_net_response_drop(&resp);
            return 21;
        }
    }
    fc_net_response_drop(&resp);
    return 0;
}

static int cmd_resolve(int argc, char **argv) {
    char out[8192];
    if (argc < 2) { fprintf(stderr, "usage: fc_net_tool resolve <base> <rel>\n"); return 2; }
    if (fc_net_resolve_url(argv[0], argv[1], out, sizeof(out)) != 0) {
        fprintf(stderr, "fc_net_tool: resolve failed\n");
        return 1;
    }
    printf("%s\n", out);
    return 0;
}

static int cmd_is_url(int argc, char **argv) {
    if (argc < 1) return 2;
    printf("%d\n", fc_net_is_url(argv[0]));
    return 0;
}

static int cmd_file(int argc, char **argv) {
    unsigned char * CPLUS_NULLABLE data = NULL;
    uint32_t len = 0;
    const char * CPLUS_NULLABLE path = NULL;
    const char * CPLUS_NULLABLE outfile = NULL;
    int i, rc;
    for (i = 0; i < argc; i++) {
        if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) outfile = argv[++i];
        else if (path == NULL) path = argv[i];
    }
    if (!path) { fprintf(stderr, "usage: fc_net_tool file <path> [-o FILE]\n"); return 2; }
    rc = fc_net_read_file(path, &data, &len);
    if (rc != 0) {
        fprintf(stderr, "file error %d: %s\n", rc, fc_net_strerror(rc));
        return rc;
    }
    if (outfile) {
        if (write_named_out(outfile, data, len) != 0) { free(data); return 20; }
    } else if (data && len > 0) {
        if (fwrite(data, 1, len, stdout) != len) { free(data); return 21; }
    }
    free(data);
    return 0;
}

static int cmd_inflate(int argc, char **argv) {
    unsigned char * CPLUS_NULLABLE in = NULL;
    uint32_t in_len = 0;
    unsigned char * CPLUS_NULLABLE out = NULL;
    uint32_t out_len = 0;
    const char *kind;
    const char *infile;
    const char * CPLUS_NULLABLE outfile = NULL;
    int i, rc;
    if (argc < 2) {
        fprintf(stderr, "usage: fc_net_tool inflate <gzip|deflate|brotli> <in> [-o FILE]\n");
        return 2;
    }
    kind = argv[0];
    infile = argv[1];
    for (i = 2; i < argc; i++) {
        if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) outfile = argv[++i];
    }
    rc = fc_net_read_file(infile, &in, &in_len);
    if (rc != 0) { fprintf(stderr, "file error %d\n", rc); return rc; }
    if (strcmp(kind, "gzip") == 0) rc = fc_net_inflate_gzip(in, in_len, &out, &out_len);
    else if (strcmp(kind, "deflate") == 0) rc = fc_net_inflate_deflate(in, in_len, &out, &out_len);
    else if (strcmp(kind, "brotli") == 0) rc = fc_net_inflate_brotli(in, in_len, &out, &out_len);
    else { fprintf(stderr, "fc_net_tool: unknown codec %s\n", kind); free(in); return 2; }
    free(in);
    if (rc != 0) {
        free(out);
        fprintf(stderr, "inflate failed\n");
        return 1;
    }
    if (outfile) {
        if (write_named_out(outfile, out ? out : (const unsigned char *)"", out_len) != 0) { free(out); return 20; }
    } else if (out && out_len > 0) {
        const unsigned char *ob = out ? out : (const unsigned char *)"";
        if (fwrite(ob, 1, out_len, stdout) != out_len) { free(out); return 21; }
    }
    free(out);
    return 0;
}

static void json_bytes(FILE *f, const unsigned char *data, uint32_t len) {
    fputc('"', f);
    for (uint32_t i = 0; i < len; i++) {
        unsigned char c = data[i];
        if (c == '"') fputs("\\\"", f);
        else if (c == '\\') fputs("\\\\", f);
        else if (c == '\n') fputs("\\n", f);
        else if (c == '\r') fputs("\\r", f);
        else if (c == '\t') fputs("\\t", f);
        else if (c < 0x20 || c >= 0x7f) fprintf(f, "\\u%04x", c);
        else fputc((int)c, f);
    }
    fputc('"', f);
}

static int cmd_cachetest(int argc, char **argv) {
    fc_net_opts opts;
    fc_http_response r1, r2;
    const char * CPLUS_NULLABLE url = NULL;
    int rc1 = 0, rc2 = 0;
    int use_cache = 1;
    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "--no-cache") == 0) use_cache = 0;
        else if (url == NULL) url = argv[i];
    }
    if (!url) { fprintf(stderr, "usage: fc_net_tool cachetest <url> [--no-cache]\n"); return 2; }
    fc_net_opts_default(&opts);
    opts.use_cache = use_cache;
    memset(&r1, 0, sizeof(r1));
    memset(&r2, 0, sizeof(r2));
    rc1 = fc_net_fetch(url, &opts, NULL, &r1);
    rc2 = fc_net_fetch(url, &opts, NULL, &r2);
    printf("{\"rc1\":%d,\"rc2\":%d,\"status1\":%d,\"status2\":%d,"
           "\"elapsed1\":%lld,\"elapsed2\":%lld,\"body1\":",
           rc1, rc2, r1.status, r2.status, (long long)r1.elapsed_ms,
           (long long)r2.elapsed_ms);
    json_bytes(stdout, r1.body ? r1.body : (const unsigned char *)"", r1.body_len);
    printf(",\"body2\":");
    json_bytes(stdout, r2.body ? r2.body : (const unsigned char *)"", r2.body_len);
    printf("}\n");
    fc_net_response_drop(&r1);
    fc_net_response_drop(&r2);
    return (rc1 == 0 && rc2 == 0) ? 0 : 1;
}

static int cmd_cookie(int argc, char **argv) {
    fc_cookie_jar *jar = fc_cookie_jar_new();
    const char * CPLUS_NULLABLE store_url = NULL;
    int i, rc = 0;
    if (!jar) return 1;
    for (i = 0; i < argc; i++) {
        if (strcmp(argv[i], "--url") == 0 && i + 1 < argc) {
            store_url = argv[++i];
        } else if (strcmp(argv[i], "--store") == 0 && i + 1 < argc) {
            const char *sc = argv[++i];
            if (!store_url || fc_cookie_jar_store(jar, sc, store_url) != 0) {
                fprintf(stderr, "cookie store rejected: %s\n", sc);
                rc = 3;
                break;
            }
        } else if (strcmp(argv[i], "--for") == 0 && i + 1 < argc) {
            char buf[4096];
            const char *u = argv[++i];
            if (fc_cookie_jar_header(jar, u, buf, sizeof(buf)) < 0) rc = 4;
            else printf("%s\n", buf);
        } else {
            fprintf(stderr, "fc_net_tool: unknown cookie option %s\n", argv[i]);
            rc = 2;
            break;
        }
    }
    fc_cookie_jar_drop(cplus_move(jar));
    return rc;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: fc_net_tool <get|resolve|is-url|file|inflate|cookie|selftest> ...\n");
        return 2;
    }
    if (strcmp(argv[1], "get") == 0) return cmd_get(argc - 2, argv + 2);
    if (strcmp(argv[1], "resolve") == 0) return cmd_resolve(argc - 2, argv + 2);
    if (strcmp(argv[1], "is-url") == 0) return cmd_is_url(argc - 2, argv + 2);
    if (strcmp(argv[1], "file") == 0) return cmd_file(argc - 2, argv + 2);
    if (strcmp(argv[1], "inflate") == 0) return cmd_inflate(argc - 2, argv + 2);
    if (strcmp(argv[1], "cookie") == 0) return cmd_cookie(argc - 2, argv + 2);
    if (strcmp(argv[1], "cachetest") == 0) return cmd_cachetest(argc - 2, argv + 2);
    if (strcmp(argv[1], "selftest") == 0) {
        int fails = fc_net_selftest(1);
        return fails == 0 ? 0 : 1;
    }
    fprintf(stderr, "fc_net_tool: unknown command %s\n", argv[1]);
    return 2;
}
