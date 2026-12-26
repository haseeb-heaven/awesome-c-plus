/* clsp — Language Server Protocol framework in Modern C+.
 *
 *   clsp [serve] [options]         LSP server over stdio
 *   clsp check [options] FILE...   batch diagnostics (JSON / C+)
 *   clsp selftest [--verbose]      built-in unit + protocol self-test
 *
 * Source layout: clsp_base.hp (arena, buffer), clsp_json.hp (JSON DOM for
 * JSON-RPC), clsp_text.hp (documents, UTF-16 positions, incremental edits),
 * clsp_analysis.hp (JSON analyzer), clsp_cplus.hp (C+ analyzer),
 * clsp_server.hp (transport, dispatcher, lifecycle, features). */
#include "clsp_server.hp"

static void print_help(FILE *out) {
    fprintf(out,
            "clsp %s — Language Server Protocol framework in Modern C+\n"
            "\n"
            "Usage:\n"
            "  clsp [serve] [options]         Run the LSP server on stdin/stdout (Content-Length framing)\n"
            "  clsp check [options] FILE...   Validate JSON / C+ files and print diagnostics\n"
            "  clsp selftest [--verbose]      Run the built-in unit and protocol self-test\n"
            "  clsp --help | --version\n"
            "\n"
            "Server options:\n"
            "  --lang auto|json|cplus   Force the document language (default: auto-detect)\n"
            "  --log FILE               Write the JSON-RPC transcript and events to FILE\n"
            "  --trace                  Alias for --log clsp-trace.log\n"
            "  --max-message BYTES      Reject messages larger than BYTES (default 67108864)\n"
            "\n"
            "Check options:\n"
            "  --lang auto|json|cplus   Force the language instead of detecting it\n"
            "  --json                   Print diagnostics as JSON (0-based LSP positions)\n"
            "\n"
            "Language detection: languageId from didOpen, then file extension\n"
            "(.json = JSON; .cp/.hp/.h/.c/.hpp/.cc/.cxx = C+), then content sniff.\n"
            "\n"
            "LSP methods served: initialize, initialized, shutdown, exit,\n"
            "textDocument/didOpen, textDocument/didChange (full + incremental), textDocument/didSave,\n"
            "textDocument/didClose, textDocument/publishDiagnostics, textDocument/completion,\n"
            "textDocument/hover, textDocument/definition, textDocument/references,\n"
            "textDocument/documentSymbol, workspace/symbol, $/cancelRequest.\n",
            CLSP_VERSION);
}

static int parse_lang_flag(const char *v) {
    if (v == (const char *)0) return LANG_AUTO;
    if (clsp_ieq(v, "auto")) return LANG_AUTO;
    if (clsp_ieq(v, "json")) return LANG_JSON;
    if (clsp_ieq(v, "cplus") || clsp_ieq(v, "c+") || clsp_ieq(v, "cpp")) return LANG_CPLUS;
    return -1;
}

static int read_file_bytes(const char *path, Buf *out, char *err, size_t errcap) {
    FILE *f = fopen(path, "rb");
    if (f == (FILE *)0) {
        snprintf(err, errcap, "cannot open %s: %s", path, strerror(errno));
        return -1;
    }
    out->reset();
    char tmp[8192];
    for (;;) {
        size_t n = fread(tmp, 1, sizeof(tmp), f);
        if (n > 0) out->append_n(tmp, n);
        if (n < sizeof(tmp)) {
            if (ferror(f)) {
                snprintf(err, errcap, "cannot read %s: %s", path, strerror(errno));
                fclose(f);
                return -1;
            }
            break;
        }
    }
    fclose(f);
    return 0;
}

static const char *severity_label(int sev) {
    if (sev == SEV_ERROR) return "error";
    if (sev == SEV_WARNING) return "warning";
    if (sev == SEV_INFO) return "info";
    return "hint";
}

/* ---- check subcommand -------------------------------------------------- */

static int cmd_check(int argc, char **argv) {
    int lang_override = LANG_AUTO;
    int as_json = 0;
    const char **files = (const char **)calloc((size_t)argc + 1u, sizeof(char *));
    if (files == (const char **)0) abort();
    int nfiles = 0;
    for (int i = 0; i < argc; i++) {
        const char *arg = argv[i];
        if (clsp_streq(arg, "--json")) {
            as_json = 1;
        } else if (clsp_streq(arg, "--lang")) {
            if (i + 1 >= argc) {
                fprintf(stderr, "clsp: --lang requires a value (auto|json|cplus)\n");
                free(files);
                return 2;
            }
            lang_override = parse_lang_flag(argv[++i]);
            if (lang_override < 0) {
                fprintf(stderr, "clsp: unknown language '%s' (expected auto|json|cplus)\n", argv[i]);
                free(files);
                return 2;
            }
        } else if (clsp_startswith(arg, "--lang=")) {
            lang_override = parse_lang_flag(arg + 7);
            if (lang_override < 0) {
                fprintf(stderr, "clsp: unknown language '%s' (expected auto|json|cplus)\n", arg + 7);
                free(files);
                return 2;
            }
        } else if (clsp_streq(arg, "--help") || clsp_streq(arg, "-h")) {
            print_help(stdout);
            free(files);
            return 0;
        } else if (clsp_streq(arg, "--")) {
            for (int k = i + 1; k < argc; k++) files[nfiles++] = argv[k];
            break;
        } else if (arg[0] == '-' && arg[1] != 0) {
            fprintf(stderr, "clsp: unknown check option: %s\n", arg);
            free(files);
            return 2;
        } else {
            files[nfiles++] = arg;
        }
    }
    if (nfiles == 0) {
        fprintf(stderr, "clsp: check requires at least one FILE\n");
        free(files);
        return 2;
    }
    Buf json_out = Buf();
    Buf text_out = Buf();
    int rc = 0;
    int emitted = 0;
    if (as_json) json_out.append("[");
    for (int i = 0; i < nfiles; i++) {
        const char *path = files[i];
        Buf content = Buf();
        char err[256];
        if (read_file_bytes(path, &content, err, sizeof(err)) != 0) {
            fprintf(stderr, "clsp: %s\n", err);
            content.drop();
            rc = 2;
            continue;
        }
        const char *text = content.cstr();
        size_t len = content.len;
        int lang = detect_lang(lang_override, (const char *)0, path, text, len);
        ClspDoc *doc = doc_new(path, lang, text, len, 0);
        DocumentAnalysis *da = da_new();
        da_run(da, doc);
        DiagList *dl = da_diags(da);
        SymList *sl = da_syms(da);
        int errors = 0;
        for (size_t k = 0; k < dl->count; k++) {
            if (dl->items[k].severity == SEV_ERROR) errors++;
        }
        if (errors > 0 && rc == 0) rc = 1;
        if (as_json) {
            Arena a = Arena();
            JVal *o = jv_obj(&a);
            jobj_set(&a, o, "file", jv_str(&a, path));
            jobj_set(&a, o, "language", jv_str(&a, lang_name(lang)));
            jobj_set(&a, o, "ok", jv_bool(&a, errors == 0 ? 1 : 0));
            jobj_set(&a, o, "symbols", jv_int(&a, (long long)sl->count));
            JVal *arr = jv_arr(&a);
            for (size_t k = 0; k < dl->count; k++) {
                ClspDiag *d = &dl->items[k];
                JVal *dj = jv_obj(&a);
                jobj_set(&a, dj, "line", jv_int(&a, d->line));
                jobj_set(&a, dj, "character", jv_int(&a, d->col));
                jobj_set(&a, dj, "endLine", jv_int(&a, d->end_line));
                jobj_set(&a, dj, "endCharacter", jv_int(&a, d->end_col));
                jobj_set(&a, dj, "severity", jv_int(&a, d->severity));
                jobj_set(&a, dj, "code", jv_str(&a, d->code));
                jobj_set(&a, dj, "message", jv_str(&a, d->message));
                jarr_push(&a, arr, dj);
            }
            jobj_set(&a, o, "diagnostics", arr);
            if (emitted > 0) json_out.append(",");
            Buf one = Buf();
            json_write(&one, o);
            json_out.append_n(one.cstr(), one.len);
            one.drop();
            a.drop();
            emitted++;
        } else {
            for (size_t k = 0; k < dl->count; k++) {
                ClspDiag *d = &dl->items[k];
                text_out.appendf("%s:%d:%d: %s[%s]: %s\n", path, d->line + 1, d->col + 1,
                                 severity_label(d->severity), d->code, d->message);
            }
        }
        da_free(da);
        doc_free(doc);
        content.drop();
    }
    if (as_json) {
        json_out.append("]\n");
        fputs(json_out.cstr(), stdout);
    } else {
        if (text_out.len > 0) fwrite(text_out.cstr(), 1, text_out.len, stdout);
    }
    json_out.drop();
    text_out.drop();
    free(files);
    return rc;
}

/* ---- selftest ---------------------------------------------------------- */

static int g_st_pass = 0;
static int g_st_fail = 0;
static int g_st_verbose = 0;

static void st_check(const char *name, int cond) {
    if (cond) {
        g_st_pass++;
        if (g_st_verbose) printf("ok   %s\n", name);
    } else {
        g_st_fail++;
        printf("FAIL %s\n", name);
    }
}

typedef struct MemOut {
    char *buf;
    size_t len;
    size_t cursor;
    FILE *fp;
} MemOut;

static void st_send_json(ClspServer *s, MemOut *mo, const char *json) {
    Arena a = Arena();
    char perr[160];
    size_t poff = 0;
    JVal *msg = json_parse(&a, json, strlen(json), perr, sizeof(perr), &poff);
    st_check("selftest message parses", msg != (JVal *)0);
    if (msg != (JVal *)0) srv_handle_message(s, &a, msg);
    a.drop();
    fflush(mo->fp);
}

static JVal *st_recv(ClspServer *s, MemOut *mo, Arena *a) {
    (void)s;
    size_t pos = mo->cursor;
    size_t hdr_end = 0;
    int found = 0;
    for (size_t i = pos; i + 3u < mo->len; i++) {
        if (mo->buf[i] == '\r' && mo->buf[i + 1u] == '\n' && mo->buf[i + 2u] == '\r' && mo->buf[i + 3u] == '\n') {
            hdr_end = i;
            found = 1;
            break;
        }
    }
    if (!found) {
        st_check("selftest response framed", 0);
        return (JVal *)0;
    }
    size_t clen = 0;
    int havelen = 0;
    for (size_t i = pos; i + 15u < hdr_end; i++) {
        if (memcmp(mo->buf + i, "Content-Length:", 15) == 0) {
            size_t j = i + 15u;
            while (j < hdr_end && mo->buf[j] == ' ') j++;
            clen = 0;
            while (j < hdr_end && mo->buf[j] >= '0' && mo->buf[j] <= '9') {
                clen = clen * 10u + (size_t)(mo->buf[j] - '0');
                j++;
            }
            havelen = 1;
            break;
        }
    }
    if (!havelen || hdr_end + 4u + clen > mo->len) {
        st_check("selftest response complete", 0);
        return (JVal *)0;
    }
    const char *body = mo->buf + hdr_end + 4u;
    char perr[160];
    size_t poff = 0;
    JVal *msg = json_parse(a, body, clen, perr, sizeof(perr), &poff);
    mo->cursor = hdr_end + 4u + clen;
    return msg;
}

static const char *st_str(const JVal *o, const char *k) {
    return jobj_str(o, k, "");
}

static void selftest_runtime(void) {
    Arena a = Arena();
    int *p1 = (int *)a.alloc(sizeof(int) * 3u);
    int *p2 = (int *)a.alloc(sizeof(int) * 3u);
    st_check("arena allocations are distinct", p1 != p2 && p1 != (int *)0 && p2 != (int *)0);
    p1[0] = 42;
    a.reset();
    int *p3 = (int *)a.alloc(sizeof(int) * 3u);
    st_check("arena reset reuses storage", p3 == p1);
    char *s = a.fmt("v%d-%s", 7, "x");
    st_check("arena fmt", clsp_streq(s, "v7-x"));
    char *cp = a.strndup("hello world", 5);
    st_check("arena strndup", clsp_streq(cp, "hello"));
    a.drop();

    Buf b = Buf();
    b.append("ab");
    b.append_c('c');
    b.appendf("-%d", 12);
    st_check("buf append", clsp_streq(b.cstr(), "abc-12") && b.len == 6u);
    b.reset();
    st_check("buf reset", b.len == 0u && b.cstr()[0] == 0);
    b.drop();
}

static void selftest_json_dom(void) {
    Arena a = Arena();
    const char *src = "{\"a\":1,\"b\":[true,null,\"x\"],\"c\":\"\\u00e9\\ud83d\\ude00\"}";
    char err[160];
    size_t eoff = 0;
    JVal *v = json_parse(&a, src, strlen(src), err, sizeof(err), &eoff);
    st_check("json parse object", v != (JVal *)0 && v->kind == JV_OBJ);
    st_check("json int accessor", jobj_int(v, "a", 0) == 1);
    JVal *b = jobj_get(v, "b");
    st_check("json array", b != (JVal *)0 && b->kind == JV_ARR && b->count == 3u);
    st_check("json bool/null", b->items[0]->kind == JV_BOOL && b->items[0]->bval == 1 && b->items[1]->kind == JV_NULL);
    st_check("json string", b->items[2]->kind == JV_STR && clsp_streq(b->items[2]->str, "x"));
    JVal *c = jobj_get(v, "c");
    st_check("json unicode escapes", c->kind == JV_STR && c->len == 6u && (unsigned char)c->str[0] == 0xC3u && (unsigned char)c->str[2] == 0xF0u);

    Buf out = Buf();
    json_write(&out, v);
    JVal *v2 = json_parse(&a, out.cstr(), out.len, err, sizeof(err), &eoff);
    st_check("json roundtrip write", v2 != (JVal *)0 && jobj_int(v2, "a", 0) == 1 &&
                                          clsp_streq(jobj_get(v2, "c")->str, c->str) &&
                                          clsp_streq(jobj_get(v2, "b")->items[2]->str, "x") &&
                                          out.len == strlen(out.cstr()));
    out.drop();

    JVal *o = jv_obj(&a);
    jobj_set(&a, o, "k", jv_str(&a, "v"));
    jobj_set(&a, o, "n", jv_int(&a, 3));
    jobj_set(&a, o, "t", jv_bool(&a, 1));
    jobj_set(&a, o, "z", jv_null(&a));
    JVal *arr = jv_arr(&a);
    jarr_push(&a, arr, jv_num(&a, 1.5));
    jobj_set(&a, o, "l", arr);
    Buf out2 = Buf();
    json_write(&out2, o);
    st_check("json builders", clsp_streq(out2.cstr(), "{\"k\":\"v\",\"n\":3,\"t\":true,\"z\":null,\"l\":[1.5]}"));
    out2.drop();

    JVal *bad = json_parse(&a, "[1,]", 4, err, sizeof(err), &eoff);
    st_check("json rejects trailing comma", bad == (JVal *)0);
    bad = json_parse(&a, "{\"a\" 1}", 7, err, sizeof(err), &eoff);
    st_check("json rejects missing colon", bad == (JVal *)0 && strstr(err, "':'") != (char *)0);
    bad = json_parse(&a, "\"abc", 4, err, sizeof(err), &eoff);
    st_check("json rejects unterminated string", bad == (JVal *)0 && strstr(err, "unterminated") != (char *)0);
    bad = json_parse(&a, "01", 2, err, sizeof(err), &eoff);
    st_check("json rejects leading zero", bad == (JVal *)0);
    bad = json_parse(&a, "", 0, err, sizeof(err), &eoff);
    st_check("json rejects empty input", bad == (JVal *)0);
    bad = json_parse(&a, "{} x", 4, err, sizeof(err), &eoff);
    st_check("json rejects trailing content", bad == (JVal *)0);

    JVal *esc = jv_str(&a, "a\"b\\c\nd\te\x01");
    Buf e = Buf();
    json_write(&e, esc);
    JVal *esc2 = json_parse(&a, e.cstr(), e.len, err, sizeof(err), &eoff);
    st_check("json string escapes roundtrip", esc2 != (JVal *)0 && esc2->len == esc->len && memcmp(esc2->str, esc->str, esc->len) == 0);
    e.drop();
    a.drop();
}

static void selftest_text(void) {
    const char *txt = "a\360\237\230\200b\nsecond\nline3";
    size_t tl = strlen(txt);
    ClspDoc *d = doc_new("file:///t.json", LANG_JSON, txt, tl, 1);
    st_check("line count", d->line_count == 3u);
    st_check("utf16 offset col 1", doc_offset_at(d, 0, 1) == 1u);
    st_check("utf16 offset after emoji", doc_offset_at(d, 0, 3) == 5u);
    int l = 0, c = 0;
    doc_pos_at(d, 5, &l, &c);
    st_check("utf16 pos after emoji", l == 0 && c == 3);
    doc_pos_at(d, 7, &l, &c);
    st_check("utf16 pos line 1", l == 1 && c == 0);
    st_check("utf16 char past line clamps", doc_offset_at(d, 0, 99) == 6u);
    st_check("utf16 length", doc_utf16_len(txt, 6) == 4);
    doc_free(d);

    ClspDoc *d2 = doc_new("file:///t2.json", LANG_JSON, "hello\nworld\n", 12, 1);
    doc_apply_change(d2, 1, 0, 1, 0, 4, "ELL", 3);
    st_check("incremental edit", clsp_streq(d2->text, "hELLo\nworld\n"));
    doc_apply_change(d2, 1, 0, 5, 1, 0, " ", 1);
    st_check("multi-line edit", clsp_streq(d2->text, "hELLo world\n"));
    st_check("reject out-of-range edit", doc_apply_change(d2, 1, 9, 0, 9, 1, "x", 1) == 0);
    doc_free(d2);

    st_check("lang from uri json", lang_from_uri("file:///a/b.json") == LANG_JSON);
    st_check("lang from uri cplus", lang_from_uri("file:///a/b.cp") == LANG_CPLUS);
    st_check("lang from languageId", lang_from_language_id("json") == LANG_JSON);
    st_check("lang sniff braces", lang_sniff("  {\"a\":1}", 9) == LANG_JSON);
    st_check("lang sniff code", lang_sniff("#define X 1\nint main(){}", 22) == LANG_CPLUS);
    st_check("lang detect priority", detect_lang(LANG_CPLUS, "json", "file:///x.json", "{}", 2) == LANG_CPLUS);
}

static void selftest_json_analysis(void) {
    Arena a = Arena();
    const char *ok = "{\"users\":[{\"name\":\"a\",\"age\":3}],\"count\":2}";
    ClspDoc *d = doc_new("file:///ok.json", LANG_JSON, ok, strlen(ok), 1);
    JAnalysis an;
    memset(&an, 0, sizeof(an));
    json_analyze(&a, d, &an);
    st_check("json analysis valid", an.diags.count == 0u && an.syntax_ok == 1);
    st_check("json analysis symbols", an.syms.count == 4u);
    st_check("json key refs", an.keys.count == 4u);
    st_check("json root child parents", an.syms.items[0].parent == -1);
    doc_free(d);
    a.reset();

    const char *dup = "{\"a\":1,\"a\":2}";
    d = doc_new("file:///dup.json", LANG_JSON, dup, strlen(dup), 1);
    memset(&an, 0, sizeof(an));
    json_analyze(&a, d, &an);
    st_check("json duplicate key warning", an.diags.count == 1u && an.diags.items[0].severity == SEV_WARNING &&
                                           clsp_streq(an.diags.items[0].code, "duplicate-key"));
    doc_free(d);
    a.reset();

    const char *trail = "{\n  \"a\": 1,\n}";
    d = doc_new("file:///trail.json", LANG_JSON, trail, strlen(trail), 1);
    memset(&an, 0, sizeof(an));
    json_analyze(&a, d, &an);
    st_check("json trailing comma diag", an.diags.count == 1u && an.diags.items[0].severity == SEV_ERROR &&
                                          an.diags.items[0].line == 2 && an.diags.items[0].col == 0 &&
                                          strstr(an.diags.items[0].message, "trailing comma") != (char *)0);
    doc_free(d);
    a.reset();

    const char *prefix = "{\"a\": ";
    d = doc_new("file:///c.json", LANG_JSON, prefix, strlen(prefix), 1);
    JCtxResult ctx;
    json_ctx_at(d, d->len, &ctx);
    st_check("json ctx value", ctx.kind == JCTX_VALUE);
    doc_free(d);

    const char *prefix2 = "{\"a\": 1, ";
    d = doc_new("file:///c2.json", LANG_JSON, prefix2, strlen(prefix2), 1);
    json_ctx_at(d, d->len, &ctx);
    st_check("json ctx key", ctx.kind == JCTX_KEY);
    doc_free(d);

    const char *prefix3 = "{\"a\": \"he";
    d = doc_new("file:///c3.json", LANG_JSON, prefix3, strlen(prefix3), 1);
    json_ctx_at(d, d->len, &ctx);
    st_check("json ctx in-string value", ctx.kind == JCTX_IN_STRING_VALUE && clsp_streq(ctx.prefix, "he"));
    doc_free(d);
    a.drop();
}

static void selftest_cplus_analysis(void) {
    const char *src =
        "#define MAX 10\n"
        "typedef struct Point { int x; int y; } Point;\n"
        "class Vec {\n"
        "    Item *items;\n"
        "    size_t count;\n"
        "    Vec() { this->count = 0; }\n"
        "    void drop(void) {}\n"
        "    int push(const char *name) { return 1; }\n"
        "};\n"
        "enum Color { RED, GREEN = 2, BLUE };\n"
        "static int helper(int a) { return a + 1; }\n"
        "static char g_buf[64];\n";
    Arena a = Arena();
    ClspDoc *d = doc_new("file:///ok.cp", LANG_CPLUS, src, strlen(src), 1);
    CpxAnalysis an;
    memset(&an, 0, sizeof(an));
    cplus_analyze(&a, d, &an);
    st_check("cplus analysis valid", an.diags.count == 0u);
    int n_define = 0, n_class = 0, n_struct = 0, n_enum = 0, n_fn = 0, n_var = 0, n_method = 0, n_ctor = 0, n_field = 0, n_enum_member = 0;
    for (size_t i = 0; i < an.syms.count; i++) {
        const ClspSym *sy = &an.syms.items[i];
        if (sy->kind == SK_CONSTANT && clsp_streq(sy->name, "MAX")) n_define++;
        if (sy->kind == SK_CLASS && clsp_streq(sy->name, "Vec")) n_class++;
        if (sy->kind == SK_STRUCT && clsp_streq(sy->name, "Point")) n_struct++;
        if (sy->kind == SK_ENUM && clsp_streq(sy->name, "Color")) n_enum++;
        if (sy->kind == SK_FUNCTION && clsp_streq(sy->name, "helper")) n_fn++;
        if (sy->kind == SK_VARIABLE && clsp_streq(sy->name, "g_buf")) n_var++;
        if (sy->kind == SK_METHOD && clsp_streq(sy->name, "push")) n_method++;
        if (sy->kind == SK_CONSTRUCTOR && clsp_streq(sy->name, "Vec")) n_ctor++;
        if (sy->kind == SK_FIELD && clsp_streq(sy->name, "items")) n_field++;
        if (sy->kind == SK_ENUM_MEMBER && clsp_streq(sy->name, "GREEN")) n_enum_member++;
    }
    st_check("cplus symbol #define", n_define == 1);
    st_check("cplus symbol class", n_class == 1);
    st_check("cplus symbol struct", n_struct == 1);
    st_check("cplus symbol enum", n_enum == 1);
    st_check("cplus symbol function", n_fn == 1);
    st_check("cplus symbol variable", n_var == 1);
    st_check("cplus symbol method", n_method == 1 && n_ctor == 1 && n_field == 1);
    st_check("cplus symbol enumerator", n_enum_member == 1);
    /* nested parent links */
    int vec_idx = -1;
    for (size_t i = 0; i < an.syms.count; i++) {
        if (an.syms.items[i].kind == SK_CLASS && clsp_streq(an.syms.items[i].name, "Vec")) vec_idx = (int)i;
    }
    int nested = 0;
    for (size_t i = 0; i < an.syms.count; i++) {
        if (an.syms.items[i].kind == SK_METHOD && an.syms.items[i].parent == vec_idx) nested++;
    }
    st_check("cplus method parent link", vec_idx >= 0 && nested == 2);
    doc_free(d);
    a.reset();

    const char *bad = "class A {\n  void f() {\n";
    d = doc_new("file:///bad.cp", LANG_CPLUS, bad, strlen(bad), 1);
    memset(&an, 0, sizeof(an));
    cplus_analyze(&a, d, &an);
    st_check("cplus unclosed braces", an.diags.count == 2u && clsp_streq(an.diags.items[0].code, "cplus-bracket") &&
                                         strstr(an.diags.items[0].message, "unclosed") != (char *)0);
    doc_free(d);
    a.reset();

    const char *str = "static const char *s = \"abc\nint x;\n";
    d = doc_new("file:///s.cp", LANG_CPLUS, str, strlen(str), 1);
    memset(&an, 0, sizeof(an));
    cplus_analyze(&a, d, &an);
    st_check("cplus unterminated string", an.diags.count == 1u && strstr(an.diags.items[0].message, "unterminated string") != (char *)0);
    doc_free(d);
    a.reset();

    const char *cmt = "/* never closed\nint x;\n";
    d = doc_new("file:///cmt.cp", LANG_CPLUS, cmt, strlen(cmt), 1);
    memset(&an, 0, sizeof(an));
    cplus_analyze(&a, d, &an);
    st_check("cplus unterminated comment", an.diags.count == 1u && strstr(an.diags.items[0].message, "unterminated block comment") != (char *)0);
    doc_free(d);
    a.reset();

    const char *mismatch = "int f() { return (1 + 2]; }\n";
    d = doc_new("file:///mm.cp", LANG_CPLUS, mismatch, strlen(mismatch), 1);
    memset(&an, 0, sizeof(an));
    cplus_analyze(&a, d, &an);
    st_check("cplus mismatched bracket", an.diags.count >= 1u && strstr(an.diags.items[0].message, "mismatched") != (char *)0);
    doc_free(d);
    a.drop();
}

static void selftest_transport(void) {
    FILE *f = tmpfile();
    st_check("tmpfile opens", f != (FILE *)0);
    if (f == (FILE *)0) return;
    st_check("transport write", transport_write(f, "{\"a\":1}", 7) == 0);
    st_check("transport write 2", transport_write(f, "[]", 2) == 0);
    fseek(f, 0, SEEK_SET);
    Buf body = Buf();
    char err[128];
    int tr = transport_read(f, &body, 1024, err, sizeof(err));
    st_check("transport read 1", tr == TR_OK && body.len == 7u && clsp_streq(body.cstr(), "{\"a\":1}"));
    tr = transport_read(f, &body, 1024, err, sizeof(err));
    st_check("transport read 2", tr == TR_OK && body.len == 2u && clsp_streq(body.cstr(), "[]"));
    tr = transport_read(f, &body, 1024, err, sizeof(err));
    st_check("transport eof", tr == TR_EOF);
    fclose(f);

    f = tmpfile();
    fputs("Content-Type: application/vscode-jsonrpc; charset=utf-8\r\ncontent-length: 2\r\nX-Custom: yes\r\n\r\n{}", f);
    fseek(f, 0, SEEK_SET);
    tr = transport_read(f, &body, 1024, err, sizeof(err));
    st_check("transport accepts extra + lowercase header", tr == TR_OK && clsp_streq(body.cstr(), "{}"));
    fclose(f);

    f = tmpfile();
    fputs("{\"jsonrpc\":\"2.0\"}\r\n\r\n", f);
    fseek(f, 0, SEEK_SET);
    tr = transport_read(f, &body, 1024, err, sizeof(err));
    st_check("transport rejects missing length", tr == TR_ERR);
    fclose(f);

    f = tmpfile();
    fputs("Content-Length: abc\r\n\r\n{}", f);
    fseek(f, 0, SEEK_SET);
    tr = transport_read(f, &body, 1024, err, sizeof(err));
    st_check("transport rejects non-numeric length", tr == TR_ERR);
    fclose(f);

    f = tmpfile();
    fputs("Content-Length: 100\r\n\r\n", f);
    for (int i = 0; i < 100; i++) fputc('x', f);
    fseek(f, 0, SEEK_SET);
    tr = transport_read(f, &body, 10, err, sizeof(err));
    st_check("transport rejects oversized message", tr == TR_ERR && strstr(err, "too large") != (char *)0);
    fclose(f);

    f = tmpfile();
    fputs("Content-Length: 20\r\n\r\n{}", f);
    fseek(f, 0, SEEK_SET);
    tr = transport_read(f, &body, 1024, err, sizeof(err));
    st_check("transport rejects truncated body", tr == TR_ERR);
    fclose(f);
    body.drop();
}

static void selftest_protocol(void) {
    ClspServer *s = srv_new();
    MemOut mo;
    mo.buf = (char *)0;
    mo.len = 0;
    mo.cursor = 0;
    mo.fp = open_memstream(&mo.buf, &mo.len);
    s->out = mo.fp;
    s->publish = 1;
    Arena a = Arena();
    JVal *m = (JVal *)0;

    st_send_json(s, &mo, "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"textDocument/hover\",\"params\":{}}");
    m = st_recv(s, &mo, &a);
    st_check("protocol pre-initialize rejected", m != (JVal *)0 && jobj_int(jobj_get(m, "error"), "code", 0) == JSONRPC_SERVER_NOT_INITIALIZED);

    st_send_json(s, &mo, "{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"initialize\",\"params\":{\"processId\":null,\"rootUri\":null,\"capabilities\":{}}}");
    m = st_recv(s, &mo, &a);
    JVal *res = jobj_get(m, "result");
    st_check("protocol initialize result", m != (JVal *)0 && res != (JVal *)0 && jobj_bool(jobj_get(res, "capabilities"), "hoverProvider", 0) == 1);
    st_check("protocol serverInfo", res != (JVal *)0 && clsp_streq(jobj_str(jobj_get(res, "serverInfo"), "name", ""), "clsp"));
    st_check("protocol sync capability", res != (JVal *)0 && jobj_int(jobj_get(res, "capabilities"), "textDocumentSync", -1) == 0 || (res != (JVal *)0 && jobj_int(jobj_get(jobj_get(res, "capabilities"), "textDocumentSync"), "change", 0) == 2));

    st_send_json(s, &mo, "{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"initialize\",\"params\":{}}");
    m = st_recv(s, &mo, &a);
    st_check("protocol double initialize rejected", m != (JVal *)0 && jobj_int(jobj_get(m, "error"), "code", 0) == JSONRPC_INVALID_REQUEST);

    st_send_json(s, &mo, "{\"jsonrpc\":\"2.0\",\"method\":\"initialized\",\"params\":{}}");

    st_send_json(s, &mo, "{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/didOpen\",\"params\":{\"textDocument\":{\"uri\":\"file:///a.json\",\"languageId\":\"json\",\"version\":1,\"text\":\"{\\n  \\\"a\\\": 1,\\n}\"}}}");
    m = st_recv(s, &mo, &a);
    st_check("protocol publishDiagnostics on open", m != (JVal *)0 && clsp_streq(jobj_str(m, "method", ""), "textDocument/publishDiagnostics"));
    JVal *diags = jobj_get(jobj_get(m, "params"), "diagnostics");
    st_check("protocol diagnostics reported", diags != (JVal *)0 && diags->kind == JV_ARR && diags->count == 1u);

    st_send_json(s, &mo, "{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/didChange\",\"params\":{\"textDocument\":{\"uri\":\"file:///a.json\",\"version\":2},\"contentChanges\":[{\"range\":{\"start\":{\"line\":2,\"character\":0},\"end\":{\"line\":2,\"character\":1}},\"text\":\"\\\"b\\\": 2\\n}\"}]}}");
    m = st_recv(s, &mo, &a);
    st_check("protocol incremental fix clears diagnostics", m != (JVal *)0 && jobj_get(jobj_get(m, "params"), "diagnostics")->count == 0u);

    st_send_json(s, &mo, "{\"jsonrpc\":\"2.0\",\"id\":4,\"method\":\"textDocument/documentSymbol\",\"params\":{\"textDocument\":{\"uri\":\"file:///a.json\"}}}");
    m = st_recv(s, &mo, &a);
    res = jobj_get(m, "result");
    st_check("protocol documentSymbol", res != (JVal *)0 && res->kind == JV_ARR && res->count == 2u &&
                                            clsp_streq(jobj_str(res->items[0], "name", ""), "a") &&
                                            clsp_streq(jobj_str(res->items[1], "name", ""), "b"));

    st_send_json(s, &mo, "{\"jsonrpc\":\"2.0\",\"id\":5,\"method\":\"textDocument/hover\",\"params\":{\"textDocument\":{\"uri\":\"file:///a.json\"},\"position\":{\"line\":1,\"character\":3}}}");
    m = st_recv(s, &mo, &a);
    res = jobj_get(m, "result");
    st_check("protocol hover on key", res != (JVal *)0 && res->kind == JV_OBJ && strstr(jobj_str(jobj_get(res, "contents"), "value", ""), "JSON key") != (char *)0);

    st_send_json(s, &mo, "{\"jsonrpc\":\"2.0\",\"id\":6,\"method\":\"textDocument/hover\",\"params\":{\"textDocument\":{\"uri\":\"file:///a.json\"}}}");
    m = st_recv(s, &mo, &a);
    st_check("protocol hover invalid params", m != (JVal *)0 && jobj_int(jobj_get(m, "error"), "code", 0) == JSONRPC_INVALID_PARAMS);

    st_send_json(s, &mo, "{\"jsonrpc\":\"2.0\",\"id\":7,\"method\":\"textDocument/unknownThing\",\"params\":{}}");
    m = st_recv(s, &mo, &a);
    st_check("protocol unknown method", m != (JVal *)0 && jobj_int(jobj_get(m, "error"), "code", 0) == JSONRPC_METHOD_NOT_FOUND);

    st_send_json(s, &mo, "{\"jsonrpc\":\"2.0\",\"method\":\"$/cancelRequest\",\"params\":{\"id\":99}}");
    st_send_json(s, &mo, "{\"jsonrpc\":\"2.0\",\"id\":99,\"method\":\"textDocument/documentSymbol\",\"params\":{\"textDocument\":{\"uri\":\"file:///a.json\"}}}");
    m = st_recv(s, &mo, &a);
    st_check("protocol cancelled request", m != (JVal *)0 && jobj_int(jobj_get(m, "error"), "code", 0) == JSONRPC_REQUEST_CANCELLED);

    st_send_json(s, &mo, "{\"jsonrpc\":\"2.0\",\"id\":8,\"method\":\"shutdown\",\"params\":null}");
    m = st_recv(s, &mo, &a);
    st_check("protocol shutdown", m != (JVal *)0 && jobj_get(m, "result") != (JVal *)0 && jobj_get(m, "result")->kind == JV_NULL);

    st_send_json(s, &mo, "{\"jsonrpc\":\"2.0\",\"id\":9,\"method\":\"textDocument/documentSymbol\",\"params\":{\"textDocument\":{\"uri\":\"file:///a.json\"}}}");
    m = st_recv(s, &mo, &a);
    st_check("protocol request after shutdown rejected", m != (JVal *)0 && jobj_int(jobj_get(m, "error"), "code", 0) == JSONRPC_INVALID_REQUEST);

    st_send_json(s, &mo, "{\"jsonrpc\":\"2.0\",\"method\":\"exit\"}");
    st_check("protocol exit after shutdown", s->exit_requested == 1 && s->exit_code == 0);

    /* fresh server: exit without shutdown gives code 1; batch rejected */
    ClspServer *s2 = srv_new();
    MemOut mo2;
    mo2.buf = (char *)0;
    mo2.len = 0;
    mo2.cursor = 0;
    mo2.fp = open_memstream(&mo2.buf, &mo2.len);
    s2->out = mo2.fp;
    st_send_json(s2, &mo2, "[{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\"}]");
    m = st_recv(s2, &mo2, &a);
    st_check("protocol batch rejected", m != (JVal *)0 && jobj_int(jobj_get(m, "error"), "code", 0) == JSONRPC_INVALID_REQUEST);
    st_send_json(s2, &mo2, "{\"jsonrpc\":\"2.0\",\"method\":\"exit\"}");
    st_check("protocol exit without shutdown", s2->exit_requested == 1 && s2->exit_code == 1);
    s->out = stdout;
    srv_free(s);
    srv_free(s2);
    fclose(mo.fp);
    fclose(mo2.fp);
    free(mo.buf);
    free(mo2.buf);
    a.drop();
}

static int cmd_selftest(int argc, char **argv) {
    for (int i = 0; i < argc; i++) {
        if (clsp_streq(argv[i], "--verbose") || clsp_streq(argv[i], "-v")) g_st_verbose = 1;
    }
    g_st_pass = 0;
    g_st_fail = 0;
    selftest_runtime();
    selftest_json_dom();
    selftest_text();
    selftest_json_analysis();
    selftest_cplus_analysis();
    selftest_transport();
    selftest_protocol();
    printf("clsp selftest: %d passed, %d failed\n", g_st_pass, g_st_fail);
    return g_st_fail == 0 ? 0 : 1;
}

/* ---- serve subcommand -------------------------------------------------- */

static int cmd_serve(int argc, char **argv) {
    ClspServer *s = srv_new();
    for (int i = 0; i < argc; i++) {
        const char *arg = argv[i];
        if (clsp_streq(arg, "--stdio")) {
            continue;
        } else if (clsp_streq(arg, "--lang")) {
            if (i + 1 >= argc) {
                fprintf(stderr, "clsp: --lang requires a value (auto|json|cplus)\n");
                srv_free(s);
                return 2;
            }
            s->lang_override = parse_lang_flag(argv[++i]);
            if (s->lang_override < 0) {
                fprintf(stderr, "clsp: unknown language '%s'\n", argv[i]);
                srv_free(s);
                return 2;
            }
        } else if (clsp_startswith(arg, "--lang=")) {
            s->lang_override = parse_lang_flag(arg + 7);
            if (s->lang_override < 0) {
                fprintf(stderr, "clsp: unknown language '%s'\n", arg + 7);
                srv_free(s);
                return 2;
            }
        } else if (clsp_streq(arg, "--log")) {
            if (i + 1 >= argc) {
                fprintf(stderr, "clsp: --log requires a file path\n");
                srv_free(s);
                return 2;
            }
            const char *path = argv[++i];
            s->logf = fopen(path, "w");
            if (s->logf == (FILE *)0) {
                fprintf(stderr, "clsp: cannot open log file %s: %s\n", path, strerror(errno));
                srv_free(s);
                return 2;
            }
        } else if (clsp_streq(arg, "--trace")) {
            s->logf = fopen("clsp-trace.log", "w");
            if (s->logf == (FILE *)0) {
                fprintf(stderr, "clsp: cannot open clsp-trace.log: %s\n", strerror(errno));
                srv_free(s);
                return 2;
            }
        } else if (clsp_streq(arg, "--max-message")) {
            if (i + 1 >= argc) {
                fprintf(stderr, "clsp: --max-message requires a byte count\n");
                srv_free(s);
                return 2;
            }
            long long v = atoll(argv[++i]);
            if (v < 16) {
                fprintf(stderr, "clsp: --max-message must be at least 16 bytes\n");
                srv_free(s);
                return 2;
            }
            s->max_message = (size_t)v;
        } else if (clsp_streq(arg, "--help") || clsp_streq(arg, "-h")) {
            print_help(stdout);
            srv_free(s);
            return 0;
        } else {
            fprintf(stderr, "clsp: unknown serve option: %s\n", arg);
            srv_free(s);
            return 2;
        }
    }
    int rc = srv_run(s);
    srv_free(s);
    return rc;
}

int main(int argc, char **argv) {
    if (argc <= 1) {
        char *no_args[1];
        no_args[0] = argv[0];
        return cmd_serve(0, no_args);
    }
    const char *first = argv[1];
    if (clsp_streq(first, "--help") || clsp_streq(first, "-h") || clsp_streq(first, "help")) {
        print_help(stdout);
        return 0;
    }
    if (clsp_streq(first, "--version") || clsp_streq(first, "-V") || clsp_streq(first, "version")) {
        printf("clsp %s (LSP %s)\n", CLSP_VERSION, CLSP_PROTOCOL_VERSION);
        return 0;
    }
    if (clsp_streq(first, "check")) return cmd_check(argc - 2, argv + 2);
    if (clsp_streq(first, "selftest")) return cmd_selftest(argc - 2, argv + 2);
    if (clsp_streq(first, "serve")) return cmd_serve(argc - 2, argv + 2);
    if (first[0] == '-') return cmd_serve(argc - 1, argv + 1);
    fprintf(stderr, "clsp: unknown command '%s' (run clsp --help)\n", first);
    return 2;
}
