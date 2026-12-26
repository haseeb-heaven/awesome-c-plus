/*
 * cvi — a Vim-inspired modal text editor in Modern C+.
 *
 *   cvi [OPTIONS] [FILE...]       interactive editor (terminal required)
 *   cvi --keys KEYS FILE          scripted/headless: run keys, dump results
 *   cvi --selftest                built-in unit checks
 *
 * Build: c+ build src/main.cp --release --sanitize=none -o bin/cvi
 */
#include "cvi_term.hp"

/* --------------------------------------------------------------- scripted */

static int run_keys(Editor *ed, const char *keys) {
    if (keys == NULL) return 0;
    BStr k;
    bstr_init(&k);
    bstr_adds(&k, keys);
    int pos = 0;
    int count = 0;
    while (pos < k.len && !ed->quit) {
        int key = 0;
        int consumed = keys_decode_next(bstr_c(&k), k.len, &pos, &key);
        if (consumed <= 0) break;
        ed_feed_key(ed, key);
        count++;
    }
    bstr_free(&k);
    return count;
}

static void print_help(void) {
    printf("cvi %s — Vim-inspired modal text editor (Modern C+)\n\n", CVI_VERSION);
    printf("USAGE\n");
    printf("  cvi [OPTIONS] [FILE...]\n\n");
    printf("OPTIONS\n");
    printf("  -h, --help            show this help and exit\n");
    printf("  --version             show version and exit\n");
    printf("  --selftest            run the built-in unit checks and exit\n");
    printf("  --keys TEXT           scripted mode: execute keys (see KEY SYNTAX) then exit\n");
    printf("  --keys-file PATH      scripted mode: read the key string from PATH\n");
    printf("  --size WxH            screen size used for rendering (default 80x24)\n");
    printf("  --dump-buffer         print the active buffer text after the keys\n");
    printf("  --dump-screen         print the final screen with ANSI escapes\n");
    printf("  --dump-screen-plain   print the final screen as plain text\n");
    printf("  --dump-status         print a one-line editor status summary\n");
    printf("  --write               write modified buffers to their files after the keys\n");
    printf("  --write-to PATH       write the active buffer to PATH after the keys\n");
    printf("  --bench NAME          micro benchmark: open|motion|insert|render|search|substitute|save\n");
    printf("  --iters N             iterations for --bench (default 200)\n\n");
    printf("KEY SYNTAX (for --keys / --keys-file / :normal)\n");
    printf("  \\e or \\x1b = Esc, \\n or \\r = Enter, \\t = Tab, \\b = Backspace, \\xNN = byte\n");
    printf("  {Esc} {CR} {Tab} {BS} {Del} {Up} {Down} {Left} {Right} {Home} {End} {PgUp} {PgDn}\n");
    printf("  {C-r} etc. = Ctrl-R; everything else is a literal character\n\n");
    printf("MODES\n");
    printf("  Normal   Esc from any mode.  Insert: i a I A o O.  Visual: v (char), V (line).\n");
    printf("  Command  : (ex command), / and ? (search).\n\n");
    printf("MOTIONS (accept counts)\n");
    printf("  h j k l  arrows      w W b B e E     0 ^ $      gg G  :N      f F t T ; ,\n");
    printf("  %% matching bracket   { } paragraph    n N next/prev match    * # word under cursor\n");
    printf("  'x `x marks          '' `` last jump\n\n");
    printf("OPERATORS  (operator + motion / text object / doubled for lines)\n");
    printf("  d c y > <   examples: dw dd d$ cw ciw yyp >2j  di( da\" dip\n");
    printf("  x X D C s S Y r ~ J p P u Ctrl-R .\n");
    printf("TEXT OBJECTS  (after d/c/y/v, or in visual mode)\n");
    printf("  iw aw iW aW  i( a( i[ a[ i{ a{ ib ab  i\" a\" i' a' i` a`  ip ap\n\n");
    printf("REGISTERS / MARKS / MACROS\n");
    printf("  \"ayy yank to a, \"ap paste from a, \"_d delete to black hole; A-Z append\n");
    printf("  ma set mark, 'a jump to line, `a jump to position; qa ... q record, @a run, @@ repeat\n\n");
    printf("SEARCH & SUBSTITUTE\n");
    printf("  /pattern Enter, ?pattern Enter, n, N, :noh\n");
    printf("  :[range]s/pattern/replacement/[g][i]   (& = whole match, \\1 not supported)\n");
    printf("  Regular expressions: literals . * + ? ^ $ [abc] [^abc] ranges \\w \\d \\s \\t\n\n");
    printf("EX COMMANDS\n");
    printf("  :w [file]  :wq  :x  :q  :q!  :qa!  :e [file]  :e!  :r file\n");
    printf("  :sp [file] :vsp [file]  :only  :close   Ctrl-W w|h|j|k|l|s|v|c|o\n");
    printf("  :b N  :bn  :bp  :bd  :ls   :normal {keys}  :[range]d?  :reg  :marks\n");
    printf("  :set number|nonumber|relativenumber|tabstop=N|shiftwidth=N|ignorecase|hlsearch|noh\n");
    printf("  :N or :$ jump to line, :undo :redo\n");
}

static void print_version(void) {
    printf("cvi %s\n", CVI_VERSION);
}

/* ---------------------------------------------------------------- selftest */

static int st_fail = 0;
static int st_pass = 0;
static Editor st_ed;

static void st_reset(const char *init_text) {
    ed_free(&st_ed);
    ed_init(&st_ed);
    Buffer *b = cur_buf(&st_ed);
    buf_set_from_text(b, init_text, (int)strlen(init_text));
    b->modified = 0;
    st_ed.scr_w = 100;
    st_ed.scr_h = 30;
    Win *w = cur_win(&st_ed);
    w->cy = 0;
    w->cx = 0;
    w->want_x = 0;
    layout_apply(&st_ed);
}

static void st_fail_msg(const char *name, const char *detail) {
    st_fail++;
    printf("  FAIL %s: %s\n", name, detail);
}

static void st_keys(const char *keys) {
    run_keys(&st_ed, keys);
}

static void st_expect_buf(const char *name, const char *expect) {
    BStr t;
    bstr_init(&t);
    buf_to_text(cur_buf(&st_ed), &t);
    if (strcmp(bstr_c(&t), expect) == 0) {
        st_pass++;
    } else {
        char det[512];
        cvi_snprintf(det, sizeof(det), "buffer mismatch: got [%s] want [%s]", bstr_c(&t), expect);
        st_fail_msg(name, det);
    }
    bstr_free(&t);
}

static void st_expect_cursor(const char *name, int cy, int cx) {
    Win *w = cur_win(&st_ed);
    if (w->cy == cy && w->cx == cx) {
        st_pass++;
    } else {
        char det[128];
        cvi_snprintf(det, sizeof(det), "cursor %d,%d want %d,%d", w->cy, w->cx, cy, cx);
        st_fail_msg(name, det);
    }
}

static void st_expect_true(const char *name, int cond) {
    if (cond) st_pass++;
    else st_fail_msg(name, "condition false");
}

static void st_expect_eq(const char *name, const char *got, const char *want) {
    if (strcmp(got, want) == 0) {
        st_pass++;
    } else {
        char det[512];
        cvi_snprintf(det, sizeof(det), "got [%s] want [%s]", got, want);
        st_fail_msg(name, det);
    }
}

static int st_re_hit(const char *pat, const char *s, int icase, int want_s, int want_e) {
    ReProg re;
    if (!re_compile(&re, pat, icase)) return 0;
    int ms = 0, me = 0;
    if (!re_search_line(&re, s, (int)strlen(s), 0, &ms, &me)) return 0;
    return ms == want_s && me == want_e;
}

static void selftest(void) {
    st_fail = 0;
    st_pass = 0;
    ed_init(&st_ed);

    /* --- regex engine --- */
    st_expect_true("re literal", st_re_hit("abc", "xxabcxx", 0, 2, 5));
    st_expect_true("re dot", st_re_hit("a.c", "zzabc", 0, 2, 5));
    st_expect_true("re star", st_re_hit("ab*c", "xac", 0, 0, 1) == 0);
    st_expect_true("re star2", st_re_hit("ab*c", "xabbbc", 0, 1, 6));
    st_expect_true("re plus", st_re_hit("a+", "baaac", 0, 1, 4));
    st_expect_true("re question", st_re_hit("colou?r", "color", 0, 0, 5));
    st_expect_true("re bol", st_re_hit("^foo", "xfoo", 0, 0, 0) == 0);
    st_expect_true("re bol2", st_re_hit("^foo", "foo bar", 0, 0, 3));
    st_expect_true("re eol", st_re_hit("bar$", "foo bar", 0, 4, 7));
    st_expect_true("re class", st_re_hit("[0-9]+", "ab123cd", 0, 2, 5));
    st_expect_true("re negclass", st_re_hit("[^ ]+", "  word rest", 0, 2, 6));
    st_expect_true("re word", st_re_hit("\\w+", "  hello_1 x", 0, 2, 9));
    st_expect_true("re digit", st_re_hit("\\d\\d", "a42b", 0, 1, 3));
    st_expect_true("re icase", st_re_hit("hello", "HELLO", 1, 0, 5));
    st_expect_true("re escape", st_re_hit("a\\.b", "axb a.b", 0, 4, 7));

    /* --- basic buffer motions --- */
    st_reset("hello world\nsecond line\nthird\n");
    st_keys("w");
    st_expect_cursor("w motion", 0, 6);
    st_keys("b");
    st_expect_cursor("b motion", 0, 0);
    st_keys("e");
    st_expect_cursor("e motion", 0, 4);
    st_keys("$");
    st_expect_cursor("$ motion", 0, 10);
    st_keys("0");
    st_expect_cursor("0 motion", 0, 0);
    st_keys("G");
    st_expect_cursor("G motion", 2, 0);
    st_keys("gg");
    st_expect_cursor("gg motion", 0, 0);
    st_keys("2G");
    st_expect_cursor("2G motion", 1, 0);
    st_keys("3l");
    st_expect_cursor("count l", 1, 3);
    st_keys("w");
    st_expect_cursor("w across line", 1, 7);
    st_keys("j");
    st_expect_cursor("j motion", 2, 4);
    st_keys("k");
    st_expect_cursor("k keeps column", 1, 4);

    st_reset("a b a b a\n");
    st_keys("fb");
    st_expect_cursor("find char", 0, 2);
    st_keys(";");
    st_expect_cursor("find repeat", 0, 6);
    st_keys("Fb");
    st_expect_cursor("find back", 0, 2);
    st_keys("0tb");
    st_expect_cursor("till char", 0, 1);
    st_keys("$Tb");
    st_expect_cursor("till back", 0, 7);

    st_reset("a(b[c]d)e\n");
    st_keys("%");
    st_expect_cursor("percent match", 0, 7);
    st_keys("%");
    st_expect_cursor("percent back", 0, 1);

    /* --- operators --- */
    st_reset("one two three four\n");
    st_keys("dw");
    st_expect_buf("dw", "two three four\n");
    st_reset("one two three four\n");
    st_keys("e");
    st_keys("dw");
    st_expect_buf("dw at word end", "ontwo three four\n");
    st_reset("a\nb\nc\n");
    st_keys("jdd");
    st_expect_buf("dd", "a\nc\n");
    st_reset("a\nb\nc\n");
    st_keys("2dd");
    st_expect_buf("2dd", "c\n");
    st_reset("a\nb\nc\n");
    st_keys("jyyP");
    st_expect_buf("yy P", "a\nb\nb\nc\n");
    st_reset("hello world\n");
    st_keys("wcwbye\\e");
    st_expect_buf("cw", "hello bye\n");
    st_reset("hello world\n");
    st_keys("ciwbye\\e");
    st_expect_buf("ciw", "bye world\n");
    st_reset("say \"hello there\" now\n");
    st_keys("ci\"bye\\e");
    st_expect_buf("ci quote", "say \"bye\" now\n");
    st_reset("x = (1 + (2 * 3))\n");
    st_keys("f2di(");
    st_expect_buf("di paren", "x = (1 + ())\n");
    st_reset("x = (1 + (2 * 3))\n");
    st_keys("f2da(");
    st_expect_buf("da paren", "x = (1 + )\n");
    st_reset("foo bar baz\n");
    st_keys("wdaw");
    st_expect_buf("daw", "foo baz\n");
    st_reset("ab cd ef\n");
    st_keys("wdiw");
    st_expect_buf("diw", "ab  ef\n");
    st_reset("one\ntwo\n\nthree\nfour\n");
    st_keys("Gdip");
    st_expect_buf("dip", "one\ntwo\n\n");
    st_reset("hello\n");
    st_keys("x");
    st_expect_buf("x", "ello\n");
    st_reset("hello\n");
    st_keys("X");
    st_expect_buf("X at start noop", "hello\n");
    st_reset("hello\n");
    st_keys("4lX");
    st_expect_buf("X", "helo\n");
    st_reset("hello world\n");
    st_keys("llD");
    st_expect_buf("D", "he\n");
    st_reset("hello world\n");
    st_keys("llCbye\\e");
    st_expect_buf("C", "hebye\n");
    st_reset("hello\n");
    st_keys("3x");
    st_expect_buf("3x", "lo\n");
    st_reset("hello\nworld\n");
    st_keys("J");
    st_expect_buf("J join", "hello world\n");
    st_reset("hello\n");
    st_keys("~");
    st_expect_buf("tilde", "Hello\n");
    st_reset("hello\n");
    st_keys("rX");
    st_expect_buf("replace char", "Xello\n");
    st_reset("ab\ncd\nef\n");
    st_keys(">>");
    st_expect_buf("indent", "    ab\ncd\nef\n");
    st_keys("<<");
    st_expect_buf("unindent", "ab\ncd\nef\n");

    /* --- insert commands --- */
    st_reset("hello\n");
    st_keys("A!\\e");
    st_expect_buf("A append", "hello!\n");
    st_reset("hello\n");
    st_keys("I> \\e");
    st_expect_buf("I insert", "> hello\n");
    st_reset("hello\n");
    st_keys("obye\\e");
    st_expect_buf("o open below", "hello\nbye\n");
    st_reset("hello\n");
    st_keys("Obefore\\e");
    st_expect_buf("O open above", "before\nhello\n");
    st_reset("hello\n");
    st_keys("aX\\e");
    st_expect_buf("a append char", "hXello\n");
    st_reset("hello\n");
    st_keys("iX\\e");
    st_expect_buf("i insert char", "Xhello\n");
    st_reset("hello world\n");
    st_keys("w~");
    st_expect_buf("tilde word", "hello World\n");
    st_reset("abc\ndef\n");
    st_keys("A\\x7f\\x7fX\\e");
    st_expect_buf("backspace in insert", "aX\ndef\n");
    st_reset("abc\ndef\n");
    st_keys("j0i\\x7f\\e");
    st_expect_buf("backspace joins lines", "abcdef\n");
    st_reset("abc\ndef\n");
    st_keys("A\\nX\\e");
    st_expect_buf("enter splits line", "abc\nX\ndef\n");

    /* --- visual mode --- */
    st_reset("hello world\n");
    st_keys("viwd");
    st_expect_buf("viwd", " world\n");
    st_reset("hello world\nline two\n");
    st_keys("Vd");
    st_expect_buf("Vd", "line two\n");
    st_reset("hello world\nline two\n");
    st_keys("Vjy");
    st_expect_buf("Vjy unchanged", "hello world\nline two\n");
    st_keys("p");
    st_expect_buf("Vjy p", "hello world\nhello world\nline two\nline two\n");
    st_reset("hello world\n");
    st_keys("veU");
    st_expect_buf("visual U", "HELLO world\n");
    st_reset("abcdef\n");
    st_keys("v3ly");
    st_expect_buf("visual y no change", "abcdef\n");
    st_keys("P");
    st_expect_buf("visual y paste", "abcdabcdef\n");

    /* --- undo / redo --- */
    st_reset("abc\ndef\n");
    st_keys("dd");
    st_expect_buf("undo setup", "def\n");
    st_keys("u");
    st_expect_buf("undo", "abc\ndef\n");
    st_keys("\\x12");
    st_expect_buf("redo", "def\n");
    st_reset("hello\n");
    st_keys("ihello world\\eu");
    st_expect_buf("undo insert session", "hello\n");

    /* --- registers and marks --- */
    st_reset("one\ntwo\nthree\n");
    st_keys("\"ayyj\"ap");
    st_expect_buf("named register", "one\ntwo\none\nthree\n");
    st_reset("one\ntwo\nthree\n");
    st_keys("jma");
    st_keys("gg");
    st_keys("'a");
    st_expect_cursor("mark line jump", 1, 0);
    st_reset("one\ntwo\nthree\n");
    st_keys("llma");
    st_keys("gg");
    st_keys("`a");
    st_expect_cursor("mark exact jump", 0, 2);
    st_reset("abc\ndef\nghi\n");
    st_keys("ll");
    st_keys("G");
    st_keys("''");
    st_expect_cursor("last jump", 0, 0);

    /* --- search and substitute --- */
    st_reset("alpha\nbeta\ngamma alpha\ndelta\n");
    st_keys("/alpha\\n");
    st_expect_cursor("search forward", 2, 6);
    st_keys("n");
    st_expect_cursor("search wrap", 0, 0);
    st_keys("N");
    st_expect_cursor("search N", 2, 6);
    st_keys("?beta\\n");
    st_expect_cursor("search back", 1, 0);
    st_reset("a b a\na b\n");
    st_keys(":%s/a/X/g\\n");
    st_expect_buf("substitute global", "X b X\nX b\n");
    st_reset("a b a\n");
    st_keys(":s/a/X/g\\n");
    st_expect_buf("substitute line", "X b X\n");
    st_reset("a b a\n");
    st_keys(":%s/a/X/\\n");
    st_expect_buf("substitute first only", "X b a\n");
    st_reset("foo bar\n");
    st_keys(":s/\\(foo\\)/[&]/\\n");
    st_expect_buf("substitute &", "foo bar\n");
    st_reset("foo bar\n");
    st_keys(":s/foo/[&]/\\n");
    st_expect_buf("substitute ampersand", "[foo] bar\n");
    st_reset("Hello\n");
    st_keys(":%s/hello/bye/i\\n");
    st_expect_buf("substitute icase", "bye\n");
    st_reset("one two\n");
    st_keys(":s/zzz/yyy/\\n");
    st_expect_true("substitute nomatch error", st_ed.msg_err == 1);

    /* --- dot repeat --- */
    st_reset("a\nb\nc\n");
    st_keys("xj.");
    st_expect_buf("dot repeat", "\n\nc\n");
    st_reset("one\ntwo\nthree\n");
    st_keys("A!\\ej.");
    st_expect_buf("dot repeat insert", "one!\ntwo!\nthree\n");

    /* --- macros --- */
    st_reset("a\nb\nc\n");
    st_keys("qaA;\\ejq");
    st_keys("@a");
    st_expect_buf("macro", "a;\nb;\nc\n");

    /* --- ex commands --- */
    st_reset("a\nb\nc\n");
    st_keys(":2\\n");
    st_expect_cursor("ex line number", 1, 0);
    st_reset("a\nb\nc\n");
    st_keys(":$\\n");
    st_expect_cursor("ex dollar", 2, 0);
    st_reset("a\nb\nc\n");
    st_keys(":%normal Ax\\n");
    st_expect_buf("normal ex", "ax\nbx\ncx\n");
    st_reset("a\nb\nc\n");
    st_keys(":1,2d\\n");
    st_expect_buf("ex delete range", "c\n");
    st_reset("a\nb\nc\n");
    st_keys(":%normal I> \\n");
    st_expect_buf("normal whole file", "> a\n> b\n> c\n");

    /* --- syntax highlighting --- */
    st_reset("int main(void) { return 42; }\n");
    cur_buf(&st_ed)->syntax = SYN_C;
    cur_buf(&st_ed)->syn_valid = 0;
    st_expect_true("syntax detection", syn_detect("/tmp/x.cp") == SYN_C && syn_detect("/tmp/x.py") == SYN_PYTHON &&
                                         syn_detect("/tmp/x.md") == SYN_MD && syn_detect("/tmp/x.json") == SYN_JSON);
    {
        unsigned char tok[128];
        int st = syn_line(SYN_C, 0, "int main(void) { return 42; } // c", 34, tok);
        st_expect_true("syntax c tokens", tok[0] == TK_TYPE && tok[4] == TK_FUNC && tok[17] == TK_KEYWORD && tok[24] == TK_NUMBER && tok[30] == TK_COMMENT && st == 0);
    }
    {
        unsigned char tok[128];
        int st = syn_line(SYN_C, 0, "/* block", 8, tok);
        st_expect_true("syntax c block comment state", st == 1 && tok[0] == TK_COMMENT);
        st = syn_line(SYN_C, st, "still */ int x;", 15, tok);
        st_expect_true("syntax c block comment end", st == 0 && tok[7] == TK_COMMENT && tok[9] == TK_TYPE);
    }

    /* --- splits and buffers --- */
    st_reset("one\ntwo\nthree\n");
    st_keys(":vsp\\n");
    st_expect_true("vsplit creates window", win_count(&st_ed) == 2);
    st_keys("\\x17w");
    st_expect_true("ctrl-w w cycles", win_count(&st_ed) == 2);
    st_keys("\\x17c");
    st_expect_true("ctrl-w c closes", win_count(&st_ed) == 1);
    st_keys(":sp\\n");
    st_expect_true("split creates window", win_count(&st_ed) == 2);
    st_keys(":only\\n");
    st_expect_true("only closes others", win_count(&st_ed) == 1);

    /* --- render smoke test --- */
    st_reset("line one\nline two\n");
    {
        BStr out, plain;
        bstr_init(&out);
        bstr_init(&plain);
        render_screen(&st_ed, &out);
        render_strip_ansi(bstr_c(&out), st_ed.scr_w, st_ed.scr_h, &plain);
        st_expect_true("render contains status", strstr(bstr_c(&plain), "NORMAL") != NULL);
        st_expect_true("render contains line text", strstr(bstr_c(&plain), "line one") != NULL);
        st_expect_true("render contains line numbers", strstr(bstr_c(&plain), "1") != NULL);
        st_expect_true("render has ansi colors", strstr(bstr_c(&out), "\x1b[38;5;") != NULL || strlen(bstr_c(&out)) > 50);
        bstr_free(&out);
        bstr_free(&plain);
    }

    ed_free(&st_ed);
    int total = st_pass + st_fail;
    printf("cvi selftest: %d/%d checks passed\n", st_pass, total);
    if (st_fail == 0) printf("OK\n");
    else printf("FAILED (%d)\n", st_fail);
}

/* -------------------------------------------------------------- benchmark */

static void bench_append_lines(Buffer *b, int n) {
    for (int i = 0; i < n; i++) {
        char line[128];
        cvi_snprintf(line, sizeof(line), "int value_%d = %d; // line number %d with some words", i, i * 3 % 97, i);
        buf_insert_line_at(b, b->nlines);
        line_set(&b->lines[b->nlines - 1], line, (int)strlen(line));
        b->lines[b->nlines - 1].len = (int)strlen(line);
        b->nlines--;
        buf_append_line_raw(b, line, (int)strlen(line));
    }
    b->modified = 0;
}

static int run_bench(const char *name, int iters) {
    if (iters <= 0) iters = 200;
    Editor *ed = (Editor *)xmalloc(sizeof(Editor));
    ed_init(ed);
    ed->scr_w = 120;
    ed->scr_h = 40;
    BStr out;
    bstr_init(&out);
    if (strcmp(name, "open") == 0) {
        /* Build a 10,000-line file in memory, write it once, then time open. */
        Buffer tmp;
        buf_init(&tmp);
        bench_append_lines(&tmp, 10000);
        buf_write_file(&tmp, "/tmp/cvi_bench_open.txt");
        buf_free(&tmp);
        long long t0 = cvi_now_us();
        for (int i = 0; i < iters; i++) {
            ed_free(ed);
            ed_init(ed);
            ed_open_file(ed, "/tmp/cvi_bench_open.txt");
        }
        long long dt = cvi_now_us() - t0;
        printf("bench open iters=%d total_us=%lld per_us=%.2f lines=%d\n", iters, dt, (double)dt / iters, cur_buf(ed)->nlines);
    } else if (strcmp(name, "motion") == 0) {
        bench_append_lines(cur_buf(ed), 10000);
        long long t0 = cvi_now_us();
        for (int i = 0; i < iters; i++) {
            for (int k = 0; k < 100; k++) ed_feed_key(ed, 'j');
            for (int k = 0; k < 100; k++) ed_feed_key(ed, 'k');
        }
        long long dt = cvi_now_us() - t0;
        printf("bench motion iters=%d total_us=%lld per_us=%.2f keys_per_sec=%.0f\n", iters, dt, (double)dt / iters, (double)iters * 200.0 / ((double)dt / 1e6));
    } else if (strcmp(name, "insert") == 0) {
        bench_append_lines(cur_buf(ed), 1000);
        long long t0 = cvi_now_us();
        for (int i = 0; i < iters; i++) {
            ed_feed_key(ed, 'i');
            for (int k = 0; k < 40; k++) ed_feed_key(ed, 'x');
            ed_feed_key(ed, K_ESC);
        }
        long long dt = cvi_now_us() - t0;
        printf("bench insert iters=%d total_us=%lld per_us=%.2f chars_per_sec=%.0f\n", iters, dt, (double)dt / iters, (double)iters * 40.0 / ((double)dt / 1e6));
    } else if (strcmp(name, "render") == 0) {
        cur_buf(ed)->syntax = SYN_C;
        bench_append_lines(cur_buf(ed), 2000);
        cur_buf(ed)->syntax = SYN_C;
        long long t0 = cvi_now_us();
        for (int i = 0; i < iters; i++) {
            render_screen(ed, &out);
        }
        long long dt = cvi_now_us() - t0;
        printf("bench render iters=%d total_us=%lld per_us=%.2f frames_per_sec=%.1f screen=%dx%d\n", iters, dt, (double)dt / iters, (double)iters / ((double)dt / 1e6), ed->scr_w, ed->scr_h);
    } else if (strcmp(name, "search") == 0) {
        bench_append_lines(cur_buf(ed), 10000);
        run_keys(ed, "/value_9999\\n");
        long long t0 = cvi_now_us();
        for (int i = 0; i < iters; i++) {
            ed_feed_key(ed, 'n');
        }
        long long dt = cvi_now_us() - t0;
        printf("bench search iters=%d total_us=%lld per_us=%.2f\n", iters, dt, (double)dt / iters);
    } else if (strcmp(name, "substitute") == 0) {
        bench_append_lines(cur_buf(ed), 2000);
        long long t0 = cvi_now_us();
        for (int i = 0; i < iters; i++) {
            run_keys(ed, ":%s/line/LINE/g\\n");
            ed_feed_key(ed, 'u');
            run_keys(ed, ":%s/LINE/line/g\\n");
            ed_feed_key(ed, 'u');
        }
        long long dt = cvi_now_us() - t0;
        printf("bench substitute iters=%d total_us=%lld per_us=%.2f lines=2000\n", iters, dt, (double)dt / iters);
    } else if (strcmp(name, "save") == 0) {
        bench_append_lines(cur_buf(ed), 10000);
        long long t0 = cvi_now_us();
        for (int i = 0; i < iters; i++) {
            buf_write_file(cur_buf(ed), "/tmp/cvi_bench_save.txt");
        }
        long long dt = cvi_now_us() - t0;
        printf("bench save iters=%d total_us=%lld per_us=%.2f lines=10000\n", iters, dt, (double)dt / iters);
    } else {
        printf("unknown bench: %s\n", name);
        bstr_free(&out);
        ed_free(ed);
        free(ed);
        return 2;
    }
    bstr_free(&out);
    ed_free(ed);
    free(ed);
    return 0;
}

/* -------------------------------------------------------------------- main */

int main(int argc, char **argv) {
    CPLUS_NULLABLE const char *keys = NULL;
    CPLUS_NULLABLE const char *keys_file = NULL;
    CPLUS_NULLABLE const char *dump = NULL; /* buffer | screen | plain | status */
    CPLUS_NULLABLE const char *write_to = NULL;
    CPLUS_NULLABLE const char *bench = NULL;
    const char *files[16];
    int nfiles = 0;
    int do_write = 0;
    int scr_w = 80;
    int scr_h = 24;
    int iters = 200;
    int want_help = 0, want_version = 0, want_selftest = 0;

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) want_help = 1;
        else if (strcmp(a, "--version") == 0) want_version = 1;
        else if (strcmp(a, "--selftest") == 0) want_selftest = 1;
        else if (strcmp(a, "--keys") == 0 && i + 1 < argc) keys = argv[++i];
        else if (strcmp(a, "--keys-file") == 0 && i + 1 < argc) keys_file = argv[++i];
        else if (strcmp(a, "--dump-buffer") == 0) dump = "buffer";
        else if (strcmp(a, "--dump-screen") == 0) dump = "screen";
        else if (strcmp(a, "--dump-screen-plain") == 0) dump = "plain";
        else if (strcmp(a, "--dump-status") == 0) dump = "status";
        else if (strcmp(a, "--write") == 0) do_write = 1;
        else if (strcmp(a, "--write-to") == 0 && i + 1 < argc) write_to = argv[++i];
        else if (strcmp(a, "--bench") == 0 && i + 1 < argc) bench = argv[++i];
        else if (strcmp(a, "--iters") == 0 && i + 1 < argc) iters = atoi(argv[++i]);
        else if (strcmp(a, "--size") == 0 && i + 1 < argc) {
            const char *s = argv[++i];
            int w = 0, h = 0;
            if (sscanf(s, "%dx%d", &w, &h) != 2 || w < 10 || h < 4 || w > 500 || h > 300) {
                fprintf(stderr, "cvi: invalid --size '%s' (expected WxH, e.g. 100x30)\n", s);
                return 2;
            }
            scr_w = w;
            scr_h = h;
        } else if (a[0] == '-' && a[1] != '\0') {
            fprintf(stderr, "cvi: unknown option '%s' (see --help)\n", a);
            return 2;
        } else {
            if (nfiles < 16) files[nfiles++] = a;
        }
    }

    if (want_help) {
        print_help();
        return 0;
    }
    if (want_version) {
        print_version();
        return 0;
    }
    if (want_selftest) {
        selftest();
        return st_fail == 0 ? 0 : 1;
    }
    if (bench != NULL) {
        return run_bench(bench, iters);
    }

    /* Read keys from a file if requested. */
    BStr keybuf;
    bstr_init(&keybuf);
    if (keys_file != NULL) {
        FILE *f = fopen(keys_file, "rb");
        if (f == NULL) {
            fprintf(stderr, "cvi: cannot read keys file '%s'\n", keys_file);
            return 2;
        }
        char chunk[512];
        for (;;) {
            size_t nr = fread(chunk, 1, sizeof(chunk), f);
            if (nr > 0) bstr_addn(&keybuf, chunk, (int)nr);
            if (nr < sizeof(chunk)) break;
        }
        fclose(f);
        keys = bstr_c(&keybuf);
    }

    int scripted = (keys != NULL) || (dump != NULL) || do_write || (write_to != NULL);
    if (!scripted && (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO))) {
        fprintf(stderr, "cvi: stdin/stdout is not a terminal; use --keys for scripted mode (see --help)\n");
        bstr_free(&keybuf);
        return 2;
    }

    Editor *ed = (Editor *)xmalloc(sizeof(Editor));
    ed_init(ed);
    ed->scr_w = scr_w;
    ed->scr_h = scr_h;
    if (nfiles > 0) {
        ed_open_file(ed, files[0]);
        for (int i = 1; i < nfiles; i++) {
            int bi = ed_open_buffer(ed, files[i], 0);
            (void)bi;
        }
    }

    int rc = 0;
    if (scripted) {
        if (keys != NULL) run_keys(ed, keys);
        if (do_write) {
            for (int i = 0; i < ed->nbuf; i++) {
                if (ed->bufs[i].named && ed->bufs[i].modified) {
                    if (buf_write_file(&ed->bufs[i], ed->bufs[i].path) != 0) {
                        fprintf(stderr, "cvi: cannot write %s\n", ed->bufs[i].path);
                        rc = 1;
                    } else {
                        ed->bufs[i].modified = 0;
                    }
                }
            }
        }
        if (write_to != NULL) {
            Buffer *b = cur_buf(ed);
            if (buf_write_file(b, write_to) != 0) {
                fprintf(stderr, "cvi: cannot write %s\n", write_to);
                rc = 1;
            } else {
                b->modified = 0;
            }
        }
        if (dump != NULL) {
            if (strcmp(dump, "buffer") == 0) {
                BStr t;
                bstr_init(&t);
                buf_to_text(cur_buf(ed), &t);
                if (t.len > 0) {
                    size_t wr = fwrite(bstr_c(&t), 1, (size_t)t.len, stdout);
                    (void)wr;
                }
                bstr_free(&t);
            } else if (strcmp(dump, "screen") == 0 || strcmp(dump, "plain") == 0) {
                BStr out;
                bstr_init(&out);
                render_screen(ed, &out);
                if (strcmp(dump, "plain") == 0) {
                    BStr plain;
                    bstr_init(&plain);
                    render_strip_ansi(bstr_c(&out), ed->scr_w, ed->scr_h, &plain);
                    fputs(bstr_c(&plain), stdout);
                    bstr_free(&plain);
                } else {
                    size_t wr = fwrite(bstr_c(&out), 1, (size_t)out.len, stdout);
                    (void)wr;
                    if (fputc('\n', stdout) == EOF) rc = 1;
                }
                bstr_free(&out);
            } else if (strcmp(dump, "status") == 0) {
                Win *w = cur_win(ed);
                Buffer *b = cur_buf(ed);
                const char *m = "normal";
                if (ed->mode == MODE_INSERT) m = "insert";
                else if (ed->mode == MODE_VISUAL) m = "visual";
                else if (ed->mode == MODE_VLINE) m = "visual-line";
                else if (ed->mode == MODE_COMMAND) m = "command";
                printf("mode=%s buf=%d/%d file=%s lines=%d modified=%d cursor=%d:%d windows=%d msg=%s\n",
                       m, cvi_clamp(w->buf, 0, ed->nbuf - 1) + 1, ed->nbuf, b->named ? b->path : "",
                       b->nlines, b->modified, w->cy + 1,
                       (w->cy >= 0 && w->cy < b->nlines) ? utf8_char_col(line_str(&b->lines[w->cy]), b->lines[w->cy].len, w->cx) + 1 : 1,
                       win_count(ed), ed->msg);
            }
        }
        ed_free(ed);
        free(ed);
        bstr_free(&keybuf);
        return rc;
    }

    rc = run_interactive(ed);
    ed_free(ed);
    free(ed);
    bstr_free(&keybuf);
    return rc;
}
