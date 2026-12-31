/* cb_cli_main.cp — cb_cli_main entry point, selftest and doctor.
 *
 * Wave 1, stream W1-9 (net + cli). Root dispatch for every command in
 * cb_cli.hp. Commands whose Wave 1 modules are not part of this build print
 * an honest "not implemented yet (Wave 1 ...)" message and exit 1.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <sys/utsname.h>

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
#include "cb_cli_main_internal.hp"

static int cb_run_selftest(void) {
    CbSelfState st;
    CbArena arena;
    CbIntern intern;
    CbBuf buf;
    CbBuf decoded;
    void *p1;
    void *p2;
    uint32_t id_a, id_b, id_c, id_empty;
    CbRect r;
    CbAffine t, s, m;

    st.passed = 0;
    st.failed = 0;

    st.check(strcmp(CB_NAME, "cplus-browser-agent") == 0, "name constant");
    st.check(strncmp(CB_VERSION_BANNER, "cplus-browser-agent ", 20) == 0,
                  "version banner");

    st.check(arena.init(64) == 0, "arena init");
    p1 = arena.alloc(3, 1);
    p2 = arena.alloc(8, 8);
    st.check(p1 != NULL && p2 != NULL, "arena alloc");
    st.check(((uintptr_t)p2 % 8u) == 0, "arena alignment");
    st.check(arena.used >= 11, "arena accounting");
    arena.reset();
    st.check(arena.used == 0, "arena reset");
    arena.drop();
    st.check(arena.data == NULL && arena.capacity == 0, "arena drop");

    st.check(intern.init(256) == 0, "intern init");
    id_empty = intern.get("");
    id_a = intern.get("div");
    id_b = intern.get("div");
    id_c = intern.get("span");
    st.check(id_empty == 0, "intern empty is 0");
    st.check(id_a != 0 && id_a == id_b, "intern deduplicates");
    st.check(id_c != 0 && id_c != id_a, "intern distinct ids");
    st.check(strcmp(intern.str(id_a), "div") == 0, "intern round trip");
    st.check(intern.length_of(id_c) == 4, "intern length");
    st.check(intern.size() == 2, "intern count");
    st.check(strcmp(intern.str(0), "") == 0, "intern id 0 is empty");
    intern.drop();
    st.check(intern.slots == NULL && intern.entries == NULL, "intern drop");

    buf.init();
    st.check(buf.puts("hello") == 0, "buf puts");
    st.check(buf.putc('!') == 0, "buf putc");
    st.check(buf.length() == 6 && strcmp(buf.cstr(), "hello!") == 0,
                  "buf content");
    buf.clear();
    st.check(buf.length() == 0 && buf.cstr()[0] == 0, "buf clear");
    st.check(buf.append_json_string("a\"b\n", 4) == 0, "buf json string");
    st.check(strcmp(buf.cstr(), "\"a\\\"b\\n\"") == 0, "buf json escape");
    buf.drop();
    st.check(buf.data == NULL, "buf drop");

    r = cb_rect_make(10.0f, 20.0f, 30.0f, 40.0f);
    st.check(cb_rect_contains(&(r), 15.0f, 25.0f) == 1, "rect contains");
    st.check(cb_rect_contains(&(r), 40.0f, 25.0f) == 0, "rect excludes right edge");
    t = cb_affine_make(1.0f, 0.0f, 0.0f, 1.0f, 5.0f, 7.0f);
    s = cb_affine_make(2.0f, 0.0f, 0.0f, 3.0f, 0.0f, 0.0f);
    m = cb_affine_mul(&(s), &t);
    st.check(m.a == 2.0f && m.d == 3.0f && m.e == 5.0f && m.f == 7.0f,
                  "affine multiply scale*translate");
    m = cb_affine_mul(&(t), &s);
    st.check(m.a == 2.0f && m.d == 3.0f && m.e == 10.0f && m.f == 21.0f,
                  "affine multiply translate*scale");

    /* URL parsing and resolution. */
    {
        CbUrl u;
        st.check(cb_url_parse(&u, "https://Example.COM:8443/a/b?q=1#frag") == CB_NET_OK,
                      "url parse ok");
        st.check(strcmp(u.scheme, "https") == 0 && strcmp(u.host, "example.com") == 0 &&
                              u.port == 8443 && strcmp(u.path, "/a/b") == 0 &&
                              strcmp(u.query, "q=1") == 0 && strcmp(u.fragment, "frag") == 0,
                      "url parse fields");
        cb_url_to_string(&u, &buf);
        st.check(strcmp(buf.cstr(), "https://example.com:8443/a/b?q=1#frag") == 0,
                      "url to string");
        cb_url_drop(&u);
    }
    {
        CbUrl bad;
        st.check(cb_url_parse(&bad, "not a url") == CB_NET_ERR_URL,
                      "url parse rejects garbage");
        cb_url_drop(&bad);
    }
    st.check_resolve("http://h.test/dir/page.html", "other.html", "http://h.test/dir/other.html",
                          "url resolve relative");
    st.check_resolve("http://h.test/dir/page.html", "/root?x=1", "http://h.test/root?x=1",
                          "url resolve absolute path");
    st.check_resolve("http://h.test/dir/page.html", "../up", "http://h.test/up",
                          "url resolve dotdot");
    st.check_resolve("http://h.test/dir/page.html", "//cdn.test/x", "http://cdn.test/x",
                          "url resolve scheme relative");
    st.check_resolve("http://h.test/dir/page.html", "mailto:a@b.c", "mailto:a@b.c",
                          "url resolve external scheme");
    st.check_resolve("http://h.test:8080/a/b?q=1#f", "#sec", "http://h.test:8080/a/b?q=1#sec",
                          "url resolve fragment");

    /* Cookie jar. */
    {
        CbCookieJar jar;
        CbUrl u;
        cb_cookie_jar_init(&jar);
        st.check(cb_cookie_jar_add_pair(&jar, "a=1; b=2") == CB_NET_OK, "cookie add pair");
        st.check(jar.count == 2, "cookie count");
        cb_url_parse(&u, "http://h.test/path");
        cb_cookie_jar_header(&jar, &u, &buf);
        st.check(strcmp(buf.cstr(), "a=1; b=2") == 0, "cookie header");
        cb_url_drop(&u);
        cb_cookie_jar_drop(&jar);
    }

    /* Content decoding (gzip and deflate samples of the same payload). */
    {
        static const unsigned char gz[] = {31, 139, 8, 0, 0, 0, 0, 0, 0, 255, 203, 72, 205, 201, 201,
                                           87, 72, 46, 200, 41, 45, 214, 77, 42, 202, 47, 47, 78, 45,
                                           210, 77, 76, 79, 205, 43, 225, 202, 32, 67, 6, 0, 16, 99, 184,
                                           68, 78, 0, 0, 0};
        static const unsigned char df[] = {120, 156, 203, 72, 205, 201, 201, 87, 72, 46, 200, 41, 45,
                                           214, 77, 42, 202, 47, 47, 78, 45, 210, 77, 76, 79, 205, 43,
                                           225, 202, 32, 67, 6, 0, 150, 173, 29, 119};
        const char *want = "hello cplus-browser-agent\nhello cplus-browser-agent\nhello cplus-browser-agent\n";
        decoded.init();
        st.check(cb_net_decode_body("gzip", gz, sizeof(gz), &decoded) == CB_NET_OK &&
                              strcmp(decoded.cstr(), want) == 0,
                      "decode gzip");
        st.check(cb_net_decode_body("deflate", df, sizeof(df), &decoded) == CB_NET_OK &&
                              strcmp(decoded.cstr(), want) == 0,
                      "decode deflate");
        st.check(cb_net_decode_body("identity", (const unsigned char *)"abc", 3, &decoded) ==
                                  CB_NET_OK &&
                              strcmp(decoded.cstr(), "abc") == 0,
                      "decode identity");
        st.check(cb_net_decode_body("bogus-enc", (const unsigned char *)"abc", 3, &decoded) ==
                                  CB_NET_ERR_UNSUPPORTED,
                      "decode unsupported");
    }

    printf("selftest: %d passed, %d failed\n", st.passed, st.failed);
    return st.failed == 0 ? 0 : 1;
}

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
    printf("commands implemented: help, version, doctor, selftest, net, cli");
#if defined(CB_HAVE_HTML) && defined(CB_HAVE_DOM)
    printf(", html");
#endif
#if defined(CB_HAVE_EXTRACT)
    printf(", extract");
#endif
    printf("\n");
    printf("net: HTTP/1.1 over OpenSSL (gzip/deflate, brotli %s)\n",
#ifdef CB_HAVE_BROTLI
           "yes"
#else
           "no"
#endif
    );
#if defined(CB_HAVE_HTML) && defined(CB_HAVE_CSS) && defined(CB_HAVE_LAYOUT) && defined(CB_HAVE_PAINT) && \
    defined(CB_HAVE_RASTER) && defined(CB_HAVE_FONTS)
    printf("render pipeline: built (html/css/fonts/layout/paint/raster)\n");
#else
    printf("render pipeline: not implemented yet in this build (Wave 1 modules pending)\n");
#endif
    printf("javascript engine: not implemented yet (Wave 3)\n");
    printf("pdf writer: not implemented yet (Wave 2)\n");
    return CB_EXIT_OK;
}

int cb_cli_main(int argc, char **argv) {
    CbCliOptions opts;
    CbBuf err;
    int prc;

    if (argc < 2) {
        fputs(cb_cli_help(), stdout);
        return CB_EXIT_OK;
    }

    err.init();
    prc = cb_cli_parse(argc - 1, argv + 1, &opts, &err);
    if (prc != CB_EXIT_OK) {
        fprintf(stderr, "cplus-browser-agent: %s\n", err.cstr());
        return prc;
    }

    switch (opts.command) {
        case CB_CMD_NONE:
        case CB_CMD_HELP:
            fputs(cb_cli_help(), stdout);
            return CB_EXIT_OK;
        case CB_CMD_VERSION:
            printf("%s\n", cb_cli_version());
            return CB_EXIT_OK;
        case CB_CMD_SELFTEST:
            return cb_run_selftest();
        case CB_CMD_DOCTOR:
            return cb_run_doctor();
        case CB_CMD_HTML:
        case CB_CMD_TEXT:
        case CB_CMD_LINKS:
        case CB_CMD_METADATA:
        case CB_CMD_MARKDOWN:
        case CB_CMD_EXTRACT:
        case CB_CMD_TABLES:
        case CB_CMD_SCREENSHOT:
            return cb_cli_run_jobs(&opts);
        case CB_CMD_PDF:
        case CB_CMD_EVAL:
        case CB_CMD_RENDER:
        case CB_CMD_SERVE:
        case CB_CMD_MCP:
        case CB_CMD_AGENT:
        case CB_CMD_RUN:
        case CB_CMD_REFERENCE:
            fprintf(stderr,
                    "cplus-browser-agent: '%s' is not implemented yet (later wave; see "
                    "docs/plans/blood-browser-port.md)\n",
                    cb_cli_command_name(opts.command));
            return 1;
        case CB_CMD_UNKNOWN:
        default:
            fprintf(stderr, "cplus-browser-agent: unknown command\n");
            return CB_EXIT_USAGE;
    }
}
