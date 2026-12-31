/* clsp — Language Server Protocol framework in Modern C+.
 *
 *   clsp [serve] [options]         LSP server over stdio
 *   clsp check [options] FILE...   batch diagnostics (JSON / C+)
 *   clsp selftest [--verbose]      built-in unit + protocol self-test
 *
 * Source layout: clsp_base.hp (arena, stdlib-backed buffer), clsp_json.hp
 * (JSON DOM for JSON-RPC), clsp_text.hp (documents, UTF-16 positions,
 * incremental edits), clsp_analysis.hp (JSON analyzer), clsp_cplus.hp (C+
 * analyzer), clsp_server.hp (transport, dispatcher, lifecycle, features). */
#include "clsp_server.hp"
#include "stdlib/ctl/vector.hp"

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

/* ---- check subcommand -------------------------------------------------- */

class CheckCommand {
    const char *severity_label(int sev) {
        if (sev == SEV_ERROR) return "error";
        if (sev == SEV_WARNING) return "warning";
        if (sev == SEV_INFO) return "info";
        return "hint";
    }

    int run(int argc, char **argv) {
        int lang_override = LANG_AUTO;
        int as_json = 0;
        vector<const char *, arena> files;
        for (int i = 0; i < argc; i++) {
            const char *arg = argv[i];
            if (clsp_streq(arg, "--json")) {
                as_json = 1;
            } else if (clsp_streq(arg, "--lang")) {
                if (i + 1 >= argc) {
                    fprintf(stderr, "clsp: --lang requires a value (auto|json|cplus)\n");
                    return 2;
                }
                lang_override = parse_lang_flag(argv[++i]);
                if (lang_override < 0) {
                    fprintf(stderr, "clsp: unknown language '%s' (expected auto|json|cplus)\n", argv[i]);
                    return 2;
                }
            } else if (clsp_startswith(arg, "--lang=")) {
                lang_override = parse_lang_flag(arg + 7);
                if (lang_override < 0) {
                    fprintf(stderr, "clsp: unknown language '%s' (expected auto|json|cplus)\n", arg + 7);
                    return 2;
                }
            } else if (clsp_streq(arg, "--help") || clsp_streq(arg, "-h")) {
                print_help(stdout);
                return 1 - 1;
            } else if (arg[0] == '-' && arg[1] == '-' && arg[2] == 0) {
                for (int k = i + 1; k < argc; k++) files.push(argv[k]);
                break;
            } else if (arg[0] == '-' && arg[1] != 0) {
                fprintf(stderr, "clsp: unknown check option: %s\n", arg);
                return 2;
            } else {
                files.push(arg);
            }
        }
        if (files.length() == 0) {
            fprintf(stderr, "clsp: check requires at least one FILE\n");
            return 2;
        }
        Buf json_out = Buf();
        Buf text_out = Buf();
        int rc = 0;
        int emitted = 0;
        if (as_json) json_out.append("[");
        for (size_t i = 0; i < files.length(); i++) {
            const char *path = files.at(i);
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
            Document doc = Document(path, lang, text, len, 0);
            DocumentAnalysis da = DocumentAnalysis();
            da.run(&doc);
            DiagList *dl = da.diags();
            SymList *sl = da.syms();
            int errors = 0;
            for (size_t k = 0; k < dl->count; k++) {
                if (dl->items[k].severity == SEV_ERROR) errors++;
            }
            if (errors > 0 && rc == 0) rc = 1;
            if (as_json) {
                Arena a = Arena();
                Json json = Json(&a);
                JVal *o = json.object();
                o->set(&a, "file", json.str(path));
                o->set(&a, "language", json.str(lang_name(lang)));
                o->set(&a, "ok", json.boolean(errors == 0 ? 1 : 0));
                o->set(&a, "symbols", json.integer((long long)sl->count));
                JVal *arr = json.array();
                for (size_t k = 0; k < dl->count; k++) {
                    ClspDiag *d = &dl->items[k];
                    JVal *dj = json.object();
                    dj->set(&a, "line", json.integer(d->line));
                    dj->set(&a, "character", json.integer(d->col));
                    dj->set(&a, "endLine", json.integer(d->end_line));
                    dj->set(&a, "endCharacter", json.integer(d->end_col));
                    dj->set(&a, "severity", json.integer(d->severity));
                    dj->set(&a, "code", json.str(d->code));
                    dj->set(&a, "message", json.str(d->message));
                    arr->push(&a, dj);
                }
                o->set(&a, "diagnostics", arr);
                if (emitted > 0) json_out.append(",");
                Buf one = Buf();
                o->write_to(&one);
                json_out.append_n(one.cstr(), one.len);
                one.drop();
                a.drop();
                emitted++;
            } else {
                for (size_t k = 0; k < dl->count; k++) {
                    ClspDiag *d = &dl->items[k];
                    const char *sev = this->severity_label(d->severity);
                    text_out.appendf("%s:%d:%d: %s[%s]: %s\n", path, d->line + 1, d->col + 1,
                                     sev, d->code, d->message);
                }
            }
            da.drop();
            doc.drop();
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
        return rc;
    }
};

/* ---- self-test capture output ------------------------------------------ */

class MemOut {
    char *buf;
    size_t len;
    size_t cursor;
    FILE *fp;

    MemOut() {
        this->buf = (char *)0;
        this->len = 0;
        this->cursor = 0;
        this->fp = (FILE *)0;
    }

    void open(void) {
        this->fp = open_memstream(&this->buf, &this->len);
    }

    void close(void) {
        if (this->fp != (FILE *)0) fclose(this->fp);
        free(this->buf);
        this->fp = (FILE *)0;
        this->buf = (char *)0;
        this->len = 0;
        this->cursor = 0;
    }
};

/* ---- selftest ---------------------------------------------------------- */

void selftest_json_analysis(void *st);

class SelfTest {
    int pass;
    int fail;
    int verbose;

    SelfTest() {
        this->pass = 0;
        this->fail = 0;
        this->verbose = 0;
    }

    void check(const char *name, int cond) {
        if (cond) {
            this->pass++;
            if (this->verbose) printf("ok   %s\n", name);
        } else {
            this->fail++;
            printf("FAIL %s\n", name);
        }
    }

    void send_json(ClspServer *s, MemOut *mo, const char *json) {
        Arena a = Arena();
        Json jd = Json(&a);
        char perr[160];
        size_t poff = 0;
        JVal *msg = jd.parse(json, strlen(json), perr, sizeof(perr), &poff);
        this->check("selftest message parses", msg != (JVal *)0);
        if (msg != (JVal *)0) s->handle_message(&a, msg);
        a.drop();
        fflush(mo->fp);
    }

    JVal *recv(ClspServer *s, MemOut *mo, Arena *a) {
        (void)s;
        size_t pos = mo->cursor;
        size_t hdr_end = 0;
        int found = 0;
        for (size_t i = pos; i + 3u < mo->len; i++) {
            if (mo->buf[i] == '\r' && mo->buf[i + 1u] == '\n' && mo->buf[i + 2u] == '\r' &&
                mo->buf[i + 3u] == '\n') {
                hdr_end = i;
                found = 1;
                break;
            }
        }
        if (!found) {
            this->check("selftest response framed", 0);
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
            this->check("selftest response complete", 0);
            return (JVal *)0;
        }
        const char *body = mo->buf + hdr_end + 4u;
        char perr[160];
        size_t poff = 0;
        Json jd = Json(a);
        JVal *msg = jd.parse(body, clen, perr, sizeof(perr), &poff);
        mo->cursor = hdr_end + 4u + clen;
        return msg;
    }

    void test_runtime(void) {
        Arena a = Arena();
        int *p1 = (int *)a.alloc(sizeof(int) * 3u);
        int *p2 = (int *)a.alloc(sizeof(int) * 3u);
        this->check("arena allocations are distinct", p1 != p2 && p1 != (int *)0 && p2 != (int *)0);
        p1[0] = 42;
        a.reset();
        int *p3 = (int *)a.alloc(sizeof(int) * 3u);
        this->check("arena reset reuses storage", p3 == p1);
        char *s = a.fmt("v%s", "7-x");
        this->check("arena fmt", clsp_streq(s, "v7-x"));
        char *cp = a.strndup("hello world", 5);
        this->check("arena strndup", clsp_streq(cp, "hello"));
        a.drop();

        Buf bb = Buf();
        bb.append("ab");
        bb.append("c");
        bb.append("-12");
        const char *bs = bb.cstr();
        int ok1 = clsp_streq(bs, "abc-12");
        int ok2 = bb.len == 6u;
        this->check("buf append", ok1 && ok2);
        bb.clear();
        const char *bs2 = bb.cstr();
        int ok3 = bb.len == 0u && bs2[0] == 0;
        this->check("buf reset", ok3);
        bb.drop();
    }

    void test_json_dom(void) {
        Arena a = Arena();
        Json json = Json(&a);
        const char *src = "{\"a\":1,\"b\":[true,null,\"x\"],\"c\":\"\\u00e9\\ud83d\\ude00\"}";
        char err[160];
        size_t eoff = 0;
        JVal *v = json.parse(src, strlen(src), err, sizeof(err), &eoff);
        this->check("json parse object", v != (JVal *)0 && v->kind == JV_OBJ);
        this->check("json int accessor", jobj_int(v, "a", 0) == 1);
        JVal *b = jobj_get(v, "b");
        this->check("json array", b != (JVal *)0 && b->kind == JV_ARR && b->count == 3u);
        this->check("json bool/null",
                    b->items[0]->kind == JV_BOOL && b->items[0]->bval == 1 && b->items[1]->kind == JV_NULL);
        this->check("json string", b->items[2]->kind == JV_STR && clsp_streq(b->items[2]->str, "x"));
        JVal *c = jobj_get(v, "c");
        this->check("json unicode escapes",
                    c->kind == JV_STR && c->len == 6u && (unsigned char)c->str[0] == 0xC3u &&
                        (unsigned char)c->str[2] == 0xF0u);

        Buf out = Buf();
        v->write_to(&out);
        JVal *v2 = json.parse(out.cstr(), out.len, err, sizeof(err), &eoff);
        this->check("json roundtrip write",
                    v2 != (JVal *)0 && jobj_int(v2, "a", 0) == 1 &&
                        clsp_streq(jobj_get(v2, "c")->str, c->str) &&
                        clsp_streq(jobj_get(v2, "b")->items[2]->str, "x") &&
                        out.len == strlen(out.cstr()));
        out.drop();

        JVal *o = json.object();
        o->set(&a, "k", json.str("v"));
        o->set(&a, "n", json.integer(3));
        o->set(&a, "t", json.boolean(1));
        o->set(&a, "z", json.null_val());
        JVal *arr = json.array();
        arr->push(&a, json.number(1.5));
        o->set(&a, "l", arr);
        Buf out2 = Buf();
        o->write_to(&out2);
        this->check("json builders", clsp_streq(out2.cstr(), "{\"k\":\"v\",\"n\":3,\"t\":true,\"z\":null,\"l\":[1.5]}"));
        out2.drop();

        JVal *bad = json.parse("[1,]", 4, err, sizeof(err), &eoff);
        this->check("json rejects trailing comma", bad == (JVal *)0);
        bad = json.parse("{\"a\" 1}", 7, err, sizeof(err), &eoff);
        this->check("json rejects missing colon", bad == (JVal *)0 && strstr(err, "':'") != (char *)0);
        bad = json.parse("\"abc", 4, err, sizeof(err), &eoff);
        this->check("json rejects unterminated string", bad == (JVal *)0 && strstr(err, "unterminated") != (char *)0);
        bad = json.parse("01", 2, err, sizeof(err), &eoff);
        this->check("json rejects leading zero", bad == (JVal *)0);
        bad = json.parse("", 0, err, sizeof(err), &eoff);
        this->check("json rejects empty input", bad == (JVal *)0);
        bad = json.parse("{} x", 4, err, sizeof(err), &eoff);
        this->check("json rejects trailing content", bad == (JVal *)0);

        JVal *esc = json.str("a\"b\\c\nd\te\x01");
        Buf e = Buf();
        esc->write_to(&e);
        JVal *esc2 = json.parse(e.cstr(), e.len, err, sizeof(err), &eoff);
        this->check("json string escapes roundtrip",
                    esc2 != (JVal *)0 && esc2->len == esc->len && memcmp(esc2->str, esc->str, esc->len) == 0);
        e.drop();
        a.drop();
    }

    void test_text(void) {
        const char *txt = "a\360\237\230\200b\nsecond\nline3";
        size_t tl = strlen(txt);
        Document d = Document("file:///t.json", LANG_JSON, txt, tl, 1);
        this->check("line count", d.line_count == 3u);
        this->check("utf16 offset col 1", d.offset_at(0, 1) == 1u);
        this->check("utf16 offset after emoji", d.offset_at(0, 3) == 5u);
        int l = 0, c = 0;
        d.pos_at(5, &l, &c);
        this->check("utf16 pos after emoji", l == 0 && c == 3);
        d.pos_at(7, &l, &c);
        this->check("utf16 pos line 1", l == 1 && c == 0);
        this->check("utf16 char past line clamps", d.offset_at(0, 99) == 6u);
        this->check("utf16 length", clsp_utf16_len(txt, 6) == 4);
        d.drop();

        Document d2 = Document("file:///t2.json", LANG_JSON, "hello\nworld\n", 12, 1);
        d2.apply_change(1, 0, 1, 0, 4, "ELL", 3);
        this->check("incremental edit", clsp_streq(d2.text_str(), "hELLo\nworld\n"));
        d2.apply_change(1, 0, 5, 1, 0, " ", 1);
        this->check("multi-line edit", clsp_streq(d2.text_str(), "hELLo world\n"));
        this->check("reject out-of-range edit", d2.apply_change(1, 9, 0, 9, 1, "x", 1) == 0);
        d2.drop();

        this->check("lang from uri json", lang_from_uri("file:///a/b.json") == LANG_JSON);
        this->check("lang from uri cplus", lang_from_uri("file:///a/b.cp") == LANG_CPLUS);
        this->check("lang from languageId", lang_from_language_id("json") == LANG_JSON);
        this->check("lang sniff braces", lang_sniff("  {\"a\":1}", 9) == LANG_JSON);
        this->check("lang sniff code", lang_sniff("#define X 1\nint main(){}", 22) == LANG_CPLUS);
        this->check("lang detect priority", detect_lang(LANG_CPLUS, "json", "file:///x.json", "{}", 2) == LANG_CPLUS);
    }

    void test_json_analysis(void) { selftest_json_analysis(this); }

    void test_cplus_analysis(void) {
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
        Document d = Document("file:///ok.cp", LANG_CPLUS, src, strlen(src), 1);
        CplusOutline an = CplusOutline();
        an.outline_analyze(&a, &d);
        this->check("cplus analysis valid", an.diags.count == 0u);
        int n_define = 0, n_class = 0, n_struct = 0, n_enum = 0, n_fn = 0, n_var = 0, n_method = 0, n_ctor = 0;
        int n_field = 0, n_enum_member = 0;
        for (size_t i = 0; i < an.syms.count; i++) {
            ClspSym *sy = &an.syms.items[i];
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
        this->check("cplus symbol #define", n_define == 1);
        this->check("cplus symbol class", n_class == 1);
        this->check("cplus symbol struct", n_struct == 1);
        this->check("cplus symbol enum", n_enum == 1);
        this->check("cplus symbol function", n_fn == 1);
        this->check("cplus symbol variable", n_var == 1);
        this->check("cplus symbol method", n_method == 1 && n_ctor == 1 && n_field == 1);
        this->check("cplus symbol enumerator", n_enum_member == 1);
        /* nested parent links */
        int vec_idx = -1;
        for (size_t i = 0; i < an.syms.count; i++) {
            if (an.syms.items[i].kind == SK_CLASS && clsp_streq(an.syms.items[i].name, "Vec")) vec_idx = (int)i;
        }
        int nested = 0;
        for (size_t i = 0; i < an.syms.count; i++) {
            if (an.syms.items[i].kind == SK_METHOD && an.syms.items[i].parent == vec_idx) nested++;
        }
        this->check("cplus method parent link", vec_idx >= 0 && nested == 2);
        a.reset();

        const char *bad = "class A {\n  void f() {\n";
        d.set_text(bad, strlen(bad));
        an.outline_reset();
        an.outline_analyze(&a, &d);
        this->check("cplus unclosed braces",
                    an.diags.count == 2u && clsp_streq(an.diags.items[0].code, "cplus-bracket") &&
                        strstr(an.diags.items[0].message, "unclosed") != (char *)0);
        a.reset();

        const char *str = "static const char *s = \"abc\nint x;\n";
        d.set_text(str, strlen(str));
        an.outline_reset();
        an.outline_analyze(&a, &d);
        this->check("cplus unterminated string",
                    an.diags.count == 1u && strstr(an.diags.items[0].message, "unterminated string") != (char *)0);
        a.reset();

        const char *cmt = "/* never closed\nint x;\n";
        d.set_text(cmt, strlen(cmt));
        an.outline_reset();
        an.outline_analyze(&a, &d);
        this->check("cplus unterminated comment",
                    an.diags.count == 1u && strstr(an.diags.items[0].message, "unterminated block comment") != (char *)0);
        a.reset();

        const char *mismatch = "int f() { return (1 + 2]; }\n";
        d.set_text(mismatch, strlen(mismatch));
        an.outline_reset();
        an.outline_analyze(&a, &d);
        this->check("cplus mismatched bracket",
                    an.diags.count >= 1u && strstr(an.diags.items[0].message, "mismatched") != (char *)0);
        d.drop();
        a.drop();
    }

    void test_transport(void) {
        FILE *f = tmpfile();
        this->check("tmpfile opens", f != (FILE *)0);
        if (f == (FILE *)0) return;
        Transport t1 = Transport(f, f);
        this->check("transport write", t1.write("{\"a\":1}", 7) == 0);
        this->check("transport write 2", t1.write("[]", 2) == 0);
        fseek(f, 0, SEEK_SET);
        Buf body = Buf();
        char err[128];
        int tr = t1.read(&body, 1024, err, sizeof(err));
        this->check("transport read 1", tr == TR_OK && body.len == 7u && clsp_streq(body.cstr(), "{\"a\":1}"));
        tr = t1.read(&body, 1024, err, sizeof(err));
        this->check("transport read 2", tr == TR_OK && body.len == 2u && clsp_streq(body.cstr(), "[]"));
        tr = t1.read(&body, 1024, err, sizeof(err));
        this->check("transport eof", tr == TR_EOF);
        fclose(f);

        f = tmpfile();
        fputs("Content-Type: application/vscode-jsonrpc; charset=utf-8\r\ncontent-length: 2\r\nX-Custom: yes\r\n\r\n{}", f);
        fseek(f, 0, SEEK_SET);
        Transport t2 = Transport(f, f);
        tr = t2.read(&body, 1024, err, sizeof(err));
        this->check("transport accepts extra + lowercase header", tr == TR_OK && clsp_streq(body.cstr(), "{}"));
        fclose(f);

        f = tmpfile();
        fputs("{\"jsonrpc\":\"2.0\"}\r\n\r\n", f);
        fseek(f, 0, SEEK_SET);
        Transport t3 = Transport(f, f);
        tr = t3.read(&body, 1024, err, sizeof(err));
        this->check("transport rejects missing length", tr == TR_ERR);
        fclose(f);

        f = tmpfile();
        fputs("Content-Length: abc\r\n\r\n{}", f);
        fseek(f, 0, SEEK_SET);
        Transport t4 = Transport(f, f);
        tr = t4.read(&body, 1024, err, sizeof(err));
        this->check("transport rejects non-numeric length", tr == TR_ERR);
        fclose(f);

        f = tmpfile();
        fputs("Content-Length: 100\r\n\r\n", f);
        for (int i = 0; i < 100; i++) fputc('x', f);
        fseek(f, 0, SEEK_SET);
        Transport t5 = Transport(f, f);
        tr = t5.read(&body, 10, err, sizeof(err));
        this->check("transport rejects oversized message", tr == TR_ERR && strstr(err, "too large") != (char *)0);
        fclose(f);

        f = tmpfile();
        fputs("Content-Length: 20\r\n\r\n{}", f);
        fseek(f, 0, SEEK_SET);
        Transport t6 = Transport(f, f);
        tr = t6.read(&body, 1024, err, sizeof(err));
        this->check("transport rejects truncated body", tr == TR_ERR);
        fclose(f);
        body.drop();
    }

    void test_protocol(void) {
        ClspServer srv = ClspServer();
        ClspServer *s = &srv;
        MemOut mo = MemOut();
        mo.open();
        s->out = mo.fp;
        s->publish = 1;
        Arena a = Arena();
        JVal *m = (JVal *)0;

        this->send_json(s, &mo, "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"textDocument/hover\",\"params\":{}}");
        m = this->recv(s, &mo, &a);
        this->check("protocol pre-initialize rejected",
                    m != (JVal *)0 && jobj_int(jobj_get(m, "error"), "code", 0) == JSONRPC_SERVER_NOT_INITIALIZED);

        this->send_json(s, &mo, "{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"initialize\",\"params\":{\"processId\":null,\"rootUri\":null,\"capabilities\":{}}}");
        m = this->recv(s, &mo, &a);
        JVal *res = jobj_get(m, "result");
        this->check("protocol initialize result",
                    m != (JVal *)0 && res != (JVal *)0 && jobj_bool(jobj_get(res, "capabilities"), "hoverProvider", 0) == 1);
        this->check("protocol serverInfo",
                    res != (JVal *)0 && clsp_streq(jobj_str(jobj_get(res, "serverInfo"), "name", ""), "clsp"));
        this->check("protocol sync capability",
                    res != (JVal *)0 && jobj_int(jobj_get(res, "capabilities"), "textDocumentSync", -1) == 0 ||
                        (res != (JVal *)0 && jobj_int(jobj_get(jobj_get(res, "capabilities"), "textDocumentSync"), "change", 0) == 2));

        this->send_json(s, &mo, "{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"initialize\",\"params\":{}}");
        m = this->recv(s, &mo, &a);
        this->check("protocol double initialize rejected",
                    m != (JVal *)0 && jobj_int(jobj_get(m, "error"), "code", 0) == JSONRPC_INVALID_REQUEST);

        this->send_json(s, &mo, "{\"jsonrpc\":\"2.0\",\"method\":\"initialized\",\"params\":{}}");

        this->send_json(s, &mo, "{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/didOpen\",\"params\":{\"textDocument\":{\"uri\":\"file:///a.json\",\"languageId\":\"json\",\"version\":1,\"text\":\"{\\n  \\\"a\\\": 1,\\n}\"}}}");
        m = this->recv(s, &mo, &a);
        this->check("protocol publishDiagnostics on open",
                    m != (JVal *)0 && clsp_streq(jobj_str(m, "method", ""), "textDocument/publishDiagnostics"));
        JVal *diags = jobj_get(jobj_get(m, "params"), "diagnostics");
        this->check("protocol diagnostics reported", diags != (JVal *)0 && diags->kind == JV_ARR && diags->count == 1u);

        this->send_json(s, &mo, "{\"jsonrpc\":\"2.0\",\"method\":\"textDocument/didChange\",\"params\":{\"textDocument\":{\"uri\":\"file:///a.json\",\"version\":2},\"contentChanges\":[{\"range\":{\"start\":{\"line\":2,\"character\":0},\"end\":{\"line\":2,\"character\":1}},\"text\":\"\\\"b\\\": 2\\n}\"}]}}");
        m = this->recv(s, &mo, &a);
        this->check("protocol incremental fix clears diagnostics",
                    m != (JVal *)0 && jobj_get(jobj_get(m, "params"), "diagnostics")->count == 0u);

        this->send_json(s, &mo, "{\"jsonrpc\":\"2.0\",\"id\":4,\"method\":\"textDocument/documentSymbol\",\"params\":{\"textDocument\":{\"uri\":\"file:///a.json\"}}}");
        m = this->recv(s, &mo, &a);
        res = jobj_get(m, "result");
        this->check("protocol documentSymbol",
                    res != (JVal *)0 && res->kind == JV_ARR && res->count == 2u &&
                        clsp_streq(jobj_str(res->items[0], "name", ""), "a") &&
                        clsp_streq(jobj_str(res->items[1], "name", ""), "b"));

        this->send_json(s, &mo, "{\"jsonrpc\":\"2.0\",\"id\":5,\"method\":\"textDocument/hover\",\"params\":{\"textDocument\":{\"uri\":\"file:///a.json\"},\"position\":{\"line\":1,\"character\":3}}}");
        m = this->recv(s, &mo, &a);
        res = jobj_get(m, "result");
        this->check("protocol hover on key",
                    res != (JVal *)0 && res->kind == JV_OBJ &&
                        strstr(jobj_str(jobj_get(res, "contents"), "value", ""), "JSON key") != (char *)0);

        this->send_json(s, &mo, "{\"jsonrpc\":\"2.0\",\"id\":6,\"method\":\"textDocument/hover\",\"params\":{\"textDocument\":{\"uri\":\"file:///a.json\"}}}");
        m = this->recv(s, &mo, &a);
        this->check("protocol hover invalid params",
                    m != (JVal *)0 && jobj_int(jobj_get(m, "error"), "code", 0) == JSONRPC_INVALID_PARAMS);

        this->send_json(s, &mo, "{\"jsonrpc\":\"2.0\",\"id\":7,\"method\":\"textDocument/unknownThing\",\"params\":{}}");
        m = this->recv(s, &mo, &a);
        this->check("protocol unknown method",
                    m != (JVal *)0 && jobj_int(jobj_get(m, "error"), "code", 0) == JSONRPC_METHOD_NOT_FOUND);

        this->send_json(s, &mo, "{\"jsonrpc\":\"2.0\",\"method\":\"$/cancelRequest\",\"params\":{\"id\":99}}");
        this->send_json(s, &mo, "{\"jsonrpc\":\"2.0\",\"id\":99,\"method\":\"textDocument/documentSymbol\",\"params\":{\"textDocument\":{\"uri\":\"file:///a.json\"}}}");
        m = this->recv(s, &mo, &a);
        this->check("protocol cancelled request",
                    m != (JVal *)0 && jobj_int(jobj_get(m, "error"), "code", 0) == JSONRPC_REQUEST_CANCELLED);

        this->send_json(s, &mo, "{\"jsonrpc\":\"2.0\",\"id\":8,\"method\":\"shutdown\",\"params\":null}");
        m = this->recv(s, &mo, &a);
        this->check("protocol shutdown",
                    m != (JVal *)0 && jobj_get(m, "result") != (JVal *)0 && jobj_get(m, "result")->kind == JV_NULL);

        this->send_json(s, &mo, "{\"jsonrpc\":\"2.0\",\"id\":9,\"method\":\"textDocument/documentSymbol\",\"params\":{\"textDocument\":{\"uri\":\"file:///a.json\"}}}");
        m = this->recv(s, &mo, &a);
        this->check("protocol request after shutdown rejected",
                    m != (JVal *)0 && jobj_int(jobj_get(m, "error"), "code", 0) == JSONRPC_INVALID_REQUEST);

        this->send_json(s, &mo, "{\"jsonrpc\":\"2.0\",\"method\":\"exit\"}");
        this->check("protocol exit after shutdown", s->exit_requested == 1 && s->exit_code == 0);

        /* fresh server: exit without shutdown gives code 1; batch rejected */
        ClspServer srv2 = ClspServer();
        ClspServer *s2 = &srv2;
        MemOut mo2 = MemOut();
        mo2.open();
        s2->out = mo2.fp;
        this->send_json(s2, &mo2, "[{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\"}]");
        m = this->recv(s2, &mo2, &a);
        this->check("protocol batch rejected",
                    m != (JVal *)0 && jobj_int(jobj_get(m, "error"), "code", 0) == JSONRPC_INVALID_REQUEST);
        this->send_json(s2, &mo2, "{\"jsonrpc\":\"2.0\",\"method\":\"exit\"}");
        this->check("protocol exit without shutdown", s2->exit_requested == 1 && s2->exit_code == 1);
        s->out = stdout;
        srv.drop();
        srv2.drop();
        mo.close();
        mo2.close();
        a.drop();
    }

    int run(int argc, char **argv) {
        for (int i = 0; i < argc; i++) {
            if (clsp_streq(argv[i], "--verbose") || clsp_streq(argv[i], "-v")) this->verbose = 1;
        }
        this->pass = 0;
        this->fail = 0;
        this->test_runtime();
        this->test_json_dom();
        this->test_text();
        this->test_json_analysis();
        this->test_cplus_analysis();
        this->test_transport();
        this->test_protocol();
        printf("clsp selftest: %d passed, %d failed\n", this->pass, this->fail);
        return this->fail == 0 ? 0 : 1;
    }
};

void selftest_json_analysis(void *stp) {
    SelfTest *st = (SelfTest *)stp;
        Arena a = Arena();
        const char *ok = "{\"users\":[{\"name\":\"a\",\"age\":3}],\"count\":2}";
        Document d = Document("file:///ok.json", LANG_JSON, ok, strlen(ok), 1);
        JsonResult an = JsonResult();
        an.json_analyze(&a, &d);
        st->check("json analysis valid", an.diags.count == 0u && an.syntax_ok == 1);
        st->check("json analysis symbols", an.syms.count == 4u);
        st->check("json key refs", an.keys.count == 4u);
        st->check("json root child parents", an.syms.items[0].parent == -1);
        a.reset();

        const char *dup = "{\"a\":1,\"a\":2}";
        d.set_text(dup, strlen(dup));
        an.json_reset();
        an.json_analyze(&a, &d);
        st->check("json duplicate key warning",
                    an.diags.count == 1u && an.diags.items[0].severity == SEV_WARNING &&
                        clsp_streq(an.diags.items[0].code, "duplicate-key"));
        a.reset();

        const char *trail = "{\n  \"a\": 1,\n}";
        d.set_text(trail, strlen(trail));
        an.json_reset();
        an.json_analyze(&a, &d);
        st->check("json trailing comma diag",
                    an.diags.count == 1u && an.diags.items[0].severity == SEV_ERROR &&
                        an.diags.items[0].line == 2 && an.diags.items[0].col == 0 &&
                        strstr(an.diags.items[0].message, "trailing comma") != (char *)0);
        a.reset();

        const char *prefix = "{\"a\": ";
        d.set_text(prefix, strlen(prefix));
        JsonContext ctx = JsonContext();
        ctx.compute(&d, d.len);
        st->check("json ctx value", ctx.kind == JCTX_VALUE);

        const char *prefix2 = "{\"a\": 1, ";
        d.set_text(prefix2, strlen(prefix2));
        ctx.compute(&d, d.len);
        st->check("json ctx key", ctx.kind == JCTX_KEY);

        const char *prefix3 = "{\"a\": \"he";
        d.set_text(prefix3, strlen(prefix3));
        ctx.compute(&d, d.len);
        st->check("json ctx in-string value", ctx.kind == JCTX_IN_STRING_VALUE && clsp_streq(ctx.prefix, "he"));
        d.drop();
        a.drop();
}


/* ---- serve subcommand -------------------------------------------------- */

static int cmd_serve(int argc, char **argv) {
    ClspServer s = ClspServer();
    for (int i = 0; i < argc; i++) {
        const char *arg = argv[i];
        if (clsp_streq(arg, "--stdio")) {
            continue;
        } else if (clsp_streq(arg, "--lang")) {
            if (i + 1 >= argc) {
                fprintf(stderr, "clsp: --lang requires a value (auto|json|cplus)\n");
                return 2;
            }
            s.lang_override = parse_lang_flag(argv[++i]);
            if (s.lang_override < 0) {
                fprintf(stderr, "clsp: unknown language '%s'\n", argv[i]);
                return 2;
            }
        } else if (clsp_startswith(arg, "--lang=")) {
            s.lang_override = parse_lang_flag(arg + 7);
            if (s.lang_override < 0) {
                fprintf(stderr, "clsp: unknown language '%s'\n", arg + 7);
                return 2;
            }
        } else if (clsp_streq(arg, "--log")) {
            if (i + 1 >= argc) {
                fprintf(stderr, "clsp: --log requires a file path\n");
                return 2;
            }
            const char *path = argv[++i];
            s.logf = fopen(path, "w");
            if (s.logf == (FILE *)0) {
                fprintf(stderr, "clsp: cannot open log file %s: %s\n", path, strerror(errno));
                return 2;
            }
        } else if (clsp_streq(arg, "--trace")) {
            s.logf = fopen("clsp-trace.log", "w");
            if (s.logf == (FILE *)0) {
                fprintf(stderr, "clsp: cannot open clsp-trace.log: %s\n", strerror(errno));
                return 2;
            }
        } else if (clsp_streq(arg, "--max-message")) {
            if (i + 1 >= argc) {
                fprintf(stderr, "clsp: --max-message requires a byte count\n");
                return 2;
            }
            long long v = atoll(argv[++i]);
            if (v < 16) {
                fprintf(stderr, "clsp: --max-message must be at least 16 bytes\n");
                return 2;
            }
            s.max_message = (size_t)v;
        } else if (clsp_streq(arg, "--help") || clsp_streq(arg, "-h")) {
            print_help(stdout);
            return 0;
        } else {
            fprintf(stderr, "clsp: unknown serve option: %s\n", arg);
            s.drop();
            return 2;
        }
    }
    int rc = s.run();
    s.drop();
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
    if (clsp_streq(first, "check")) {
        CheckCommand cc = CheckCommand();
        return cc.run(argc - 2, argv + 2);
    }
    if (clsp_streq(first, "selftest")) {
        SelfTest st = SelfTest();
        return st.run(argc - 2, argv + 2);
    }
    if (clsp_streq(first, "serve")) return cmd_serve(argc - 2, argv + 2);
    if (first[0] == '-') return cmd_serve(argc - 1, argv + 1);
    fprintf(stderr, "clsp: unknown command '%s' (run clsp --help)\n", first);
    return 2;
}
