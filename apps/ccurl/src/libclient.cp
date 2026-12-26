/* libclient.cp — minimal program that uses the ccurl library API directly.
 *
 * Proves the library layer (ccurl.hp + ccurl_lib.cp) works without the CLI:
 *   ccurl-libclient [-X method] [-H 'Name: value'] [-d body] [-L] [-k]
 *                   [--compressed] [-o file] <url>
 * Prints the status line, selected headers and the body.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cplus/cplus.h"
#include "ccurl.hp"

static void usage(void) {
    printf("usage: ccurl-libclient [-X method] [-H 'Name: value'] [-d body]\n"
           "                       [-L] [-k] [--compressed] [-o file] <url>\n");
}

int main(int argc, char **argv) {
    ccurl_opts opts;
    ccurl_response resp;
    ccurl_session *sess;
    const char * CPLUS_NULLABLE url = NULL;
    const char * CPLUS_NULLABLE outfile = NULL;
    int i, rc;

    ccurl_opts_init(&opts);
    opts.follow_redirects = 1;
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-X") == 0 && i + 1 < argc) snprintf(opts.method, sizeof(opts.method), "%s", argv[++i]);
        else if (strcmp(argv[i], "-H") == 0 && i + 1 < argc) ccurl_opts_add_header(&opts, argv[++i]);
        else if (strcmp(argv[i], "-d") == 0 && i + 1 < argc) {
            const char *b = argv[++i];
            ccurl_opts_set_body(&opts, b, strlen(b));
        }
        else if (strcmp(argv[i], "--compressed") == 0) opts.compressed = 1;
        else if (strcmp(argv[i], "-k") == 0) opts.insecure = 1;
        else if (strcmp(argv[i], "-L") == 0) opts.follow_redirects = 1;
        else if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) outfile = argv[++i];
        else if (strcmp(argv[i], "-h") == 0) { usage(); return 0; }
        else url = argv[i];
    }
    if (!url) { usage(); return 2; }

    sess = ccurl_session_new();
    if (!sess) { fprintf(stderr, "libclient: out of memory\n"); return 2; }
    ccurl_response_init(&resp);
    rc = ccurl_perform(sess, &opts, url, &resp);
    if (rc != CCURL_OK) {
        fprintf(stderr, "libclient: (%d) %s\n", rc, ccurl_strerror(rc));
        ccurl_response_free(&resp);
        ccurl_session_free(sess);
        ccurl_opts_free(&opts);
        return rc;
    }
    printf("%s %d %s\n", resp.http_version, resp.status, resp.reason);
    printf("url: %s\n", resp.effective_url);
    printf("content-type: %s\n", resp.content_type[0] ? resp.content_type : "(none)");
    printf("body: %zu bytes (raw %zu), redirects: %d, reused: %d\n",
           resp.body_len, resp.raw_body_bytes, resp.redirect_count, resp.reused_connection);
    if (outfile) {
        FILE *f = fopen(outfile, "wb");
        if (!f) { fprintf(stderr, "libclient: cannot write %s\n", outfile ? outfile : "?"); rc = CCURL_ERR_WRITE; }
        else {
            if (fwrite(resp.body, 1, resp.body_len, f) != resp.body_len) rc = CCURL_ERR_WRITE;
            fclose(f);
        }
    } else if (resp.body_len > 0) {
        if (fwrite(resp.body, 1, resp.body_len, stdout) != resp.body_len) rc = CCURL_ERR_WRITE;
        if (resp.body[resp.body_len - 1] != '\n') fputc('\n', stdout);
    }
    ccurl_response_free(&resp);
    ccurl_session_free(sess);
    ccurl_opts_free(&opts);
    return rc;
}
