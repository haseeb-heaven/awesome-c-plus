/*
 * cplus-anything — deterministic C+ porting checker.
 *
 * Scans Python / JS / TS / Ruby / Go / Rust / C source files for patterns that
 * need a deliberate decision when porting to C+, and emits a C+ port checklist
 * (Markdown, plain text or JSON). No network, no randomness, no clock: the
 * same inputs always produce the same output bytes.
 *
 *   cplus-anything scan [--format markdown|json|text] [--lang auto|...]
 *                       [--min-severity low|medium|high] [--fail-on high|medium|never]
 *                       <file>...
 *   cplus-anything rules [--format markdown|json|text]
 *   cplus-anything version | help
 *
 * Build: c+ build src/main.cp --release -o bin/cplus-anything (default checked mode)
 */
#include "cplus/cplus.h"
#include "cplus_anything.hp"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <errno.h>
#include <regex.h>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

static const struct Rule RULES[] = {
    /* ---- Python ---- */
    {"PY-SLICE", LF_PY, SEV_HIGH, "\\[[^][]*:[^][]*\\]",
     "Sequence slice copies data and hides bounds logic.",
     "Take a bounds-checked `slice<T>` view (base pointer + length) and index it; never do raw `p + i` arithmetic. C+ inserts bounds checks on dynamic indexing."},
    {"PY-DICT", LF_PY, SEV_MED, "(dict|defaultdict|Counter|OrderedDict)[[:space:]]*[([]|\\{[^}:]*:[^}]*\\}",
     "Dynamic hash map or dict literal.",
     "Use `map<K, V, arena>` (stdlib/ctl/map.hp) or a fixed struct array for small key sets; key strings must be owned by an arena or freed in drop()."},
    {"PY-EXCEPT", LF_PY, SEV_MED, "(try|except|finally)[[:space:]]*:",
     "Exception-based control flow.",
     "Return a status enum for expected failures; use C+ `try { ... } catch (Exception e) { ... }` only for checked runtime traps."},
    {"PY-CLOSURE", LF_PY, SEV_MED, "(lambda|yield)[[:space:](]|\\byield\\b",
     "Lambda/generator captures state implicitly.",
     "Port as an explicit context struct plus a function pointer, or unroll into a loop over a slice. No hidden heap closures."},
    {"PY-MUTABLE-DEFAULT", LF_PY, SEV_HIGH, "def[[:space:]]+[A-Za-z_][A-Za-z0-9_]*\\([^)]*=[[:space:]]*(\\[\\]|\\{\\}|set\\(\\))",
     "Mutable default argument is shared across calls.",
     "Pass buffers/arenas explicitly from the caller; put defaults in a C+ constructor `T()` instead of argument defaults."},
    {"PY-ANY", LF_PY, SEV_MED, "(typing\\.)?Any[[:space:]]*[\\]),:=]",
     "Untyped Any erases the layout the port needs.",
     "Pick a concrete C+ type or a tagged union (`enum Kind` + struct) so size and ownership are known at compile time."},
    {"PY-OPEN", LF_PY, SEV_MED, "(open|io\\.open)[[:space:]]*\\(",
     "File handle needs deterministic close and error checking.",
     "Wrap the FILE* in a C+ class whose `drop()` calls fclose; check the fopen result before use."},
    {"PY-LISTCOMP", LF_PY, SEV_LOW, "\\[[^][]*for[^][]*\\]",
     "List comprehension builds an intermediate collection.",
     "Loop and push into a pre-sized `vector<T, arena>` or write straight into the caller's buffer."},

    /* ---- JavaScript / TypeScript ---- */
    {"TS-ANY", LF_TS, SEV_MED, ":[[:space:]]*(any|unknown)([[:space:]]*[];,)=>]|[[:space:]]*$)",
     "TypeScript any/unknown escapes the type checker.",
     "Use a concrete C+ type or a tagged union; confine casts to the parse boundary."},
    {"JS-NULLISH", LF_JS, SEV_MED, "(undefined|null)",
     "Nullability is implicit everywhere.",
     "C+ pointers are non-null by default; mark nullable ones `CPLUS_NULLABLE` (include cplus/cplus.h) and check before dereferencing."},
    {"JS-ASYNC", LF_JS, SEV_MED, "(async|await|Promise)",
     "Asynchronous continuation / promise chain.",
     "Port as a blocking call or an explicit state machine; a socket/SSE loop beats callback chains."},
    {"JS-SPREAD", LF_JS, SEV_LOW, "\\.\\.\\.",
     "Spread/rest copies collections dynamically.",
     "Pass explicit `slice<T>` views; copy with `memcpy` into an arena when ownership is needed."},
    {"JS-DYNAMIC-KEY", LF_JS, SEV_HIGH, "\\[[\"'][A-Za-z_$][^]]*[\"']\\]",
     "String-keyed property lookup hides the record schema.",
     "Replace with a struct field, or a `map<string, Value, arena>` when the key set is genuinely open."},
    {"JS-REGEX", LF_JS, SEV_MED, "(\\.match\\(|new RegExp|RegExp\\(|\\.replace\\(/)",
     "Regular expression is a hidden dependency.",
     "Port a small deterministic parser, or keep the regex in a tested C shim using POSIX regcomp."},
    {"JS-THIS", LF_JS, SEV_LOW, "this\\.",
     "Dynamic `this` binding.",
     "Use an explicit receiver: C+ methods lower to free functions taking the struct pointer (`this`/`self`), so pass the object explicitly."},
    {"JS-NUMBER", LF_JS, SEV_MED, "(parseFloat|parseInt|Number\\(|toFixed\\()",
     "All JS numbers are float64.",
     "Choose `int64_t` for ids/counts and `double` for reals; validate and range-check on parse."},
    {"JS-PROTOTYPE", LF_JS, SEV_LOW, "(prototype|extends[[:space:]]+[A-Za-z_$])",
     "Prototype inheritance.",
     "C+ has no inheritance: use composition or a tagged union."},

    /* ---- Ruby ---- */
    {"RB-BLOCK", LF_RB, SEV_MED, "(do[[:space:]]*\\|[^|]*\\||[[:space:]]yield[[:space:]]|\\.(each|map|select|reject|inject)[[:space:](])",
     "Block/yield closure.",
     "Port as a for loop, or a callback function pointer plus a context struct."},
    {"RB-DYNAMIC-DISPATCH", LF_RB, SEV_HIGH, "(send|public_send|method_missing|define_method|instance_variable_set)[[:space:](]",
     "Runtime method dispatch / meta-programming.",
     "Replace with a static switch over an enum, or a function table."},
    {"RB-INHERIT", LF_RB, SEV_MED, "class[[:space:]]+[A-Z][A-Za-z0-9_]*[[:space:]]*<[[:space:]]*[A-Z]",
     "Class inheritance / mixins.",
     "Use composition or a tagged union; C+ classes have no inheritance."},
    {"RB-NIL", LF_RB, SEV_MED, "(nil\\?|=[[:space:]]*nil|nil[[:space:]]*$)",
     "nil can appear in any slot.",
     "Use `CPLUS_NULLABLE` pointers or an explicit `bool has_value` + value struct."},
    {"RB-HASH", LF_RB, SEV_MED, "(Hash|Array)[[:space:]]*(new|\\[)|=>",
     "Dynamic Hash/Array literal.",
     "Use `map<K, V, arena>` / `vector<T, arena>` or fixed structs."},
    {"RB-SYMBOL", LF_RB, SEV_LOW, "(:[a-z_][a-z0-9_]*[[:space:]]|respond_to\\?|\\.to_sym)",
     "Symbols and duck typing.",
     "Use enum constants; check capabilities at compile time instead of respond_to?."},
    {"RB-EXCEPTION", LF_RB, SEV_LOW, "(begin|rescue|ensure|raise)[[:space:]]",
     "Exceptions as flow control.",
     "Return a status enum; keep C+ try/catch for checked runtime traps."},
    {"RB-OPEN", LF_RB, SEV_MED, "(File\\.(open|read|write|new)|IO\\.(read|write|foreach))",
     "File I/O without deterministic close.",
     "RAII class with drop() closing the FILE*."},

    /* ---- Go ---- */
    {"GO-GOROUTINE", LF_GO, SEV_HIGH, "(go[[:space:]]+func|chan[[:space:]]+[A-Za-z]|<-|sync\\.(Mutex|WaitGroup|Once|RWMutex)|select[[:space:]]*\\{)",
     "Concurrency primitives (goroutines, channels, sync).",
     "Port single-threaded first; add pthreads or a fixed worker pool only where measured."},
    {"GO-DEFER", LF_GO, SEV_MED, "defer[[:space:]]",
     "Defer-based cleanup.",
     "Make the owner a C+ class with `drop()`; it runs deterministically at scope exit."},
    {"GO-INTERFACE", LF_GO, SEV_MED, "(interface[[:space:]]*\\{|[[:space:]]any[[:space:]])",
     "Interface/any erases the layout.",
     "Use a tagged union (`enum Kind` + struct) or a function-pointer vtable."},
    {"GO-UNSAFE", LF_GO, SEV_HIGH, "unsafe\\.",
     "unsafe.Pointer bypasses memory checks.",
     "Use aligned slices/arenas; never port unsafe pointer tricks."},
    {"GO-ERROR", LF_GO, SEV_MED, "(,[[:space:]]*err[[:space:]]*:=|if[[:space:]]+err[[:space:]]*!=[[:space:]]*nil)",
     "Multi-value error returns.",
     "Return a status enum and write outputs through out-parameters or a result struct."},
    {"GO-SLICE", LF_GO, SEV_MED, "(append\\(|\\[[^][]*:[^][]*\\])",
     "Slice growth, aliasing and reslicing.",
     "Use `slice<T>` views (pointer + length) or arena `vector<T>`; respect capacity and bounds."},
    {"GO-RANGE", LF_GO, SEV_LOW, "range[[:space:]]+[A-Za-z_]",
     "Map iteration order is randomized; range copies values.",
     "Iterate by index over an ordered vector, or sort keys for deterministic output."},
    {"GO-MAP", LF_GO, SEV_LOW, "map\\[",
     "Hash map.",
     "Use `map<K, V, arena>` or a sorted array for small fixed key sets."},

    /* ---- Rust ---- */
    {"RS-UNSAFE", LF_RS, SEV_HIGH, "unsafe[[:space:]]*(\\{|fn)",
     "Unsafe block bypasses the borrow checker.",
     "Re-check every pointer invariant by hand; prefer slices + arena."},
    {"RS-LIFETIME", LF_RS, SEV_MED, "&[[:space:]]*'[a-zA-Z_]+|<[[:space:]]*'[a-zA-Z_]+",
     "Explicit borrow lifetimes.",
     "Model ownership with an arena and `slice<T>` views; C+ has no lifetime annotations."},
    {"RS-TRAIT", LF_RS, SEV_MED, "(trait[[:space:]]+[A-Z]|impl[[:space:]]|dyn[[:space:]]+[A-Z])",
     "Traits / dynamic dispatch.",
     "Use function tables (struct of function pointers) or tagged unions."},
    {"RS-RESULT", LF_RS, SEV_MED, "([?];|\\.unwrap\\(|\\.expect\\(|Result<|Option<)",
     "Result/Option with ? propagation.",
     "Return status codes + out-parameters; use nullable pointers for Option."},
    {"RS-MACRO", LF_RS, SEV_LOW, "[A-Za-z_][A-Za-z0-9_]*![[:space:]]*[({[]",
     "Macros expand to generated code.",
     "Expand to plain functions or use C+ templates."},
    {"RS-CLOSURE", LF_RS, SEV_MED, "(Box<dyn|\\.iter\\(\\)|\\.map\\(|\\.filter\\(|\\.collect\\(\\)|\\.fold\\()",
     "Iterator/closure chains allocate and hide loops.",
     "Write the loop over a slice; fuse passes."},
    {"RS-CLONE", LF_RS, SEV_LOW, "\\.clone\\(\\)",
     "Deep copy is implicit.",
     "Make the copy explicit: `memcpy` into the caller's arena buffer, or transfer ownership."},

    /* ---- Existing C code being ported to C+ ---- */
    {"C-MALLOC", LF_C, SEV_HIGH, "(malloc|calloc|realloc|free)[[:space:]]*\\(",
     "Manual heap ownership.",
     "Use an arena (stdlib/arena.hp) or a C+ class with `drop()`; use checked malloc_s/free_s only when raw heap is unavoidable."},
    {"C-UNSAFE-STR", LF_C, SEV_HIGH, "(strcpy|strcat|sprintf|gets|scanf)[[:space:]]*\\(",
     "Unbounded string / IO functions.",
     "Use `snprintf`, `strlcpy`, or a length-tracked C+ string class."},
    {"C-RAW-CAST", LF_C, SEV_MED, "\\([[:space:]]*(void|char|int|unsigned|long)[[:space:]]*\\*[[:space:]]*\\)",
     "Raw pointer cast erases the type.",
     "Keep the type; confine casts to a checked helper at the OS boundary."},
    {"C-GOTO", LF_C, SEV_MED, "goto[[:space:]]+[A-Za-z_]",
     "goto jumps across scope cleanup.",
     "Restructure with loops/helpers; C+ `drop()` runs at block exit."},
};


/* Heap-allocated: the C+ nullability pass rewrites global array declarators of
 * pointer-typedef types into a statement-expression macro, so keep them as
 * plain pointers and allocate RULE_COUNT slots in main. */
static regex_t *g_regex = nullptr;
static int *g_regex_ok = nullptr;

static const char *sev_name(int s) {
    if (s == SEV_HIGH) return "high";
    if (s == SEV_MED) return "medium";
    return "low";
}

static const char *lang_name(int l) {
    switch (l) {
    case LANG_PYTHON: return "python";
    case LANG_JS: return "javascript";
    case LANG_TS: return "typescript";
    case LANG_RUBY: return "ruby";
    case LANG_GO: return "go";
    case LANG_RUST: return "rust";
    case LANG_C: return "c";
    default: return "unknown";
    }
}

static int lang_mask(int l) {
    switch (l) {
    case LANG_PYTHON: return LF_PY;
    case LANG_JS: return LF_JS;
    case LANG_TS: return LF_JS | LF_TS;
    case LANG_RUBY: return LF_RB;
    case LANG_GO: return LF_GO;
    case LANG_RUST: return LF_RS;
    case LANG_C: return LF_C;
    default: return 0;
    }
}

int detect_lang(const char *path) {
    const char *dot = strrchr(path, '.');
    if (!dot) return LANG_UNKNOWN;
    if (strcmp(dot, ".py") == 0 || strcmp(dot, ".pyi") == 0) return LANG_PYTHON;
    if (strcmp(dot, ".js") == 0 || strcmp(dot, ".mjs") == 0 || strcmp(dot, ".cjs") == 0 || strcmp(dot, ".jsx") == 0) return LANG_JS;
    if (strcmp(dot, ".ts") == 0 || strcmp(dot, ".tsx") == 0 || strcmp(dot, ".mts") == 0) return LANG_TS;
    if (strcmp(dot, ".rb") == 0) return LANG_RUBY;
    if (strcmp(dot, ".go") == 0) return LANG_GO;
    if (strcmp(dot, ".rs") == 0) return LANG_RUST;
    if (strcmp(dot, ".c") == 0 || strcmp(dot, ".h") == 0) return LANG_C;
    return LANG_UNKNOWN;
}

int parse_lang(const char *s) {
    if (strcmp(s, "python") == 0 || strcmp(s, "py") == 0) return LANG_PYTHON;
    if (strcmp(s, "javascript") == 0 || strcmp(s, "js") == 0) return LANG_JS;
    if (strcmp(s, "typescript") == 0 || strcmp(s, "ts") == 0) return LANG_TS;
    if (strcmp(s, "ruby") == 0 || strcmp(s, "rb") == 0) return LANG_RUBY;
    if (strcmp(s, "go") == 0) return LANG_GO;
    if (strcmp(s, "rust") == 0 || strcmp(s, "rs") == 0) return LANG_RUST;
    if (strcmp(s, "c") == 0) return LANG_C;
    return -1;
}

int parse_severity(const char *s) {
    if (strcmp(s, "low") == 0) return SEV_LOW;
    if (strcmp(s, "medium") == 0 || strcmp(s, "med") == 0) return SEV_MED;
    if (strcmp(s, "high") == 0) return SEV_HIGH;
    return -1;
}

int parse_format(const char *s) {
    if (strcmp(s, "markdown") == 0 || strcmp(s, "md") == 0) return FMT_MARKDOWN;
    if (strcmp(s, "json") == 0) return FMT_JSON;
    if (strcmp(s, "text") == 0 || strcmp(s, "txt") == 0) return FMT_TEXT;
    return -1;
}

/* ------------------------------------------------------------- data model */

class Report {
public:
    const char *path;
    int lang;
    long lines;
    struct Finding *findings;
    int count;
    int cap;
    int counts[3];
    int triggered[RULE_COUNT];
    int read_error;

    void add(int rule, int line, const char *text, size_t len);
    void drop(void);
    void scan_line(int mask, int min_sev, long lineno, const char *line);
    void scan_file(int lang_override, int min_sev);
};


static char *dup_n(const char *s, size_t n) {
    char *p = (char *)stdlib_alloc(n + 1u);
    if (!p) return nullptr;
    if (n > 0) memcpy(p, s, n);
    p[n] = 0;
    return p;
}

int rule_severity(int rule) {
    if (rule < 0 || rule >= RULE_COUNT) return SEV_LOW;
    return RULES[rule].severity;
}

void Report::add(int rule, int line, const char *text, size_t len) {
    if (this->count == this->cap) {
        int nc = this->cap ? this->cap * 2 : 16;
        struct Finding *nf = (struct Finding *)stdlib_realloc(this->findings, (size_t)nc * sizeof(struct Finding));
        if (!nf) return;
        this->findings = nf;
        this->cap = nc;
    }
    size_t tl = len;
    if (tl > 160) tl = 160;
    struct Finding *f = &this->findings[this->count++];
    f->rule = rule;
    f->line = line;
    f->text = dup_n(text, tl);
    int sev = rule_severity(rule);
    this->counts[sev] = this->counts[sev] + 1;
    this->triggered[rule] = 1;
}

void Report::drop(void) {
    for (int i = 0; i < this->count; i++) stdlib_release(this->findings[i].text);
    if (this->findings) stdlib_release(this->findings);
    this->findings = nullptr;
    this->count = 0;
    this->cap = 0;
}

static int is_full_line_comment(int lang, const char *s) {
    while (*s == ' ' || *s == '\t') s++;
    if (lang == LANG_PYTHON || lang == LANG_RUBY) return *s == '#';
    if (*s == '/' && s[1] == '/') return 1;
    if (*s == '/' && s[1] == '*') return 1;
    if (*s == '*' && (s[1] == ' ' || s[1] == '\t' || s[1] == 0)) return 1;
    return 0;
}

/* Scan one line. First matching rule per rule is reported (one finding/line). */
void Report::scan_line(int mask, int min_sev, long lineno, const char *line) {
    if (mask == 0) return;
    if (line[0] == 0) return;
    if (is_full_line_comment(this->lang, line)) return;
    for (int i = 0; i < RULE_COUNT; i++) {
        if (!g_regex_ok[i]) continue;
        if ((RULES[i].langs & mask) == 0) continue;
        if (RULES[i].severity < min_sev) continue;
        if (regexec(&g_regex[i], line, 0, nullptr, 0) == 0) {
            this->add(i, (int)lineno, line, strlen(line));
        }
    }
}

void Report::scan_file(int lang_override, int min_sev) {
    const char *path = this->path;
    memset(this, 0, sizeof(*this));
    this->path = path;
    this->lang = lang_override >= 0 ? lang_override : detect_lang(this->path);
    int mask = lang_mask(this->lang);
    FILE *f = fopen(this->path, "r");
    if (!f) {
        this->read_error = 1;
        return;
    }
    char *line = nullptr;
    size_t cap = 0;
    ssize_t n;
    long lineno = 0;
    while ((n = getline(&line, &cap, f)) > 0) {
        lineno++;
        while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = 0;
        this->scan_line(mask, min_sev, lineno, line);
    }
    free(line);
    fclose(f);
    this->lines = lineno;
}

/* ------------------------------------------------------------- output */

static void json_out_string(const char *s) {
    putchar('"');
    for (const char *p = s; *p; p++) {
        unsigned char c = (unsigned char)*p;
        switch (c) {
        case '"': fputs("\\\"", stdout); break;
        case '\\': fputs("\\\\", stdout); break;
        case '\n': fputs("\\n", stdout); break;
        case '\r': fputs("\\r", stdout); break;
        case '\t': fputs("\\t", stdout); break;
        default:
            if (c < 0x20) printf("\\u%04x", (unsigned)c);
            else putchar((char)c);
        }
    }
    putchar('"');
}

static void print_rule_markdown(int i) {
    printf("- [ ] **%s** (%s) — %s\n  - C+: %s\n", RULES[i].id, sev_name(RULES[i].severity), RULES[i].message, RULES[i].cplus);
}

static void print_generic_checklist(void) {
    printf("- [ ] Signatures: `const` inputs, `slice<T>` (pointer + length) instead of raw pointer pairs, outputs via out-params or a struct.\n");
    printf("- [ ] Ownership: every owner is a C+ `class` with `drop()` (memory, FILE*, sockets, handles).\n");
    printf("- [ ] Allocation: request-scoped data from an `arena` (stdlib/arena.hp); no raw `malloc`/`free` in the port.\n");
    printf("- [ ] Indexing: bounds-checked `slice<T>` / dynamic arrays; no pointer arithmetic.\n");
    printf("- [ ] Errors: status enum or C+ try/catch; no abort/panic on user input.\n");
    printf("- [ ] Differential test: run the original and the port on the same inputs (`scripts/difftest.py`).\n");
}

static void emit_markdown(struct Report *reps, int nreps) {
    int total[3] = {0, 0, 0};
    for (int k = 0; k < nreps; k++) {
        struct Report *r = &reps[k];
        printf("# C+ port checklist — %s\n\n", r->path);
        if (r->read_error) {
            printf("Could not read file.\n\n");
            continue;
        }
        printf("Detected language: **%s** · %ld lines · %d findings (%d high, %d medium, %d low)\n\n",
               lang_name(r->lang), r->lines, r->count, r->counts[2], r->counts[1], r->counts[0]);
        for (int s = 0; s < 3; s++) total[s] += r->counts[s];
        if (r->count == 0) {
            printf("No patterns from the deterministic rule set matched. Review I/O boundaries and integer widths manually.\n\n");
        } else {
            printf("## Findings\n\n");
            for (int i = 0; i < r->count; i++) {
                struct Finding *f = &r->findings[i];
                printf("- [ ] **%s** (%s) line %d — `%s`\n  - C+: %s\n",
                       RULES[f->rule].id, sev_name(RULES[f->rule].severity), f->line, f->text ? f->text : "", RULES[f->rule].cplus);
            }
            printf("\n");
        }
        printf("## C+ port checklist\n\n");
        int any = 0;
        for (int i = 0; i < RULE_COUNT; i++) {
            if (r->triggered[i]) {
                print_rule_markdown(i);
                any = 1;
            }
        }
        if (!any) printf("- [ ] No language-specific hazards detected; apply the generic checklist below.\n");
        print_generic_checklist();
        printf("\n");
    }
    printf("---\n\nSummary: %d file(s) scanned · %d findings (%d high, %d medium, %d low)\n",
           nreps, total[0] + total[1] + total[2], total[2], total[1], total[0]);
}

static void emit_text(struct Report *reps, int nreps) {
    int total = 0;
    for (int k = 0; k < nreps; k++) {
        struct Report *r = &reps[k];
        printf("== %s (%s, %ld lines) ==\n", r->path, lang_name(r->lang), r->lines);
        if (r->read_error) {
            printf("error: cannot read %s\n", r->path);
            continue;
        }
        for (int fi = 0; fi < r->count; fi++) {
            struct Finding *f = &r->findings[fi];
            printf("%s:%d: %s %s — %s\n", r->path, f->line, sev_name(RULES[f->rule].severity), RULES[f->rule].id, RULES[f->rule].message);
            total++;
        }
        int any = 0;
        for (int ri = 0; ri < RULE_COUNT; ri++) {
            if (r->triggered[ri]) {
                if (!any) printf("checklist:\n");
                printf("  [ ] %s: %s\n", RULES[ri].id, RULES[ri].cplus);
                any = 1;
            }
        }
        if (!any) printf("no findings\n");
    }
    printf("summary: %d files, %d findings\n", nreps, total);
}

static void emit_json(struct Report *reps, int nreps) {
    int total[3] = {0, 0, 0};
    putchar('[');
    for (int k = 0; k < nreps; k++) {
        struct Report *r = &reps[k];
        if (k) putchar(',');
        printf("{\"file\":");
        json_out_string(r->path);
        printf(",\"language\":");
        json_out_string(lang_name(r->lang));
        printf(",\"lines\":%ld,\"read_error\":%s,\"findings\":[", r->lines, r->read_error ? "true" : "false");
        for (int fi = 0; fi < r->count; fi++) {
            struct Finding *f = &r->findings[fi];
            if (fi) putchar(',');
            printf("{\"rule\":\"%s\",\"severity\":\"%s\",\"line\":%d,\"text\":", RULES[f->rule].id, sev_name(RULES[f->rule].severity), f->line);
            json_out_string(f->text ? f->text : "");
            printf(",\"message\":");
            json_out_string(RULES[f->rule].message);
            printf(",\"cplus\":");
            json_out_string(RULES[f->rule].cplus);
            putchar('}');
        }
        printf("],\"checklist\":[");
        int first = 1;
        for (int ci = 0; ci < RULE_COUNT; ci++) {
            if (!r->triggered[ci]) continue;
            if (!first) putchar(',');
            first = 0;
            printf("{\"rule\":\"%s\",\"severity\":\"%s\",\"cplus\":", RULES[ci].id, sev_name(RULES[ci].severity));
            json_out_string(RULES[ci].cplus);
            putchar('}');
        }
        printf("],\"counts\":{\"high\":%d,\"medium\":%d,\"low\":%d}}", r->counts[2], r->counts[1], r->counts[0]);
        for (int s = 0; s < 3; s++) total[s] += r->counts[s];
    }
    printf("]\n");
    (void)total;
}

void emit_rules(int format) {
    if (format == FMT_JSON) {
        putchar('[');
        for (int i = 0; i < RULE_COUNT; i++) {
            if (i) putchar(',');
            printf("{\"id\":\"%s\",\"severity\":\"%s\",\"message\":", RULES[i].id, sev_name(RULES[i].severity));
            json_out_string(RULES[i].message);
            printf(",\"cplus\":");
            json_out_string(RULES[i].cplus);
            putchar('}');
        }
        printf("]\n");
        return;
    }
    if (format == FMT_MARKDOWN) {
        printf("# cplus-anything rules (%d)\n\n| Rule | Severity | Detects | C+ guidance |\n| --- | --- | --- | --- |\n", RULE_COUNT);
        for (int i = 0; i < RULE_COUNT; i++) {
            printf("| `%s` | %s | %s | %s |\n", RULES[i].id, sev_name(RULES[i].severity), RULES[i].message, RULES[i].cplus);
        }
        return;
    }
    for (int i = 0; i < RULE_COUNT; i++) {
        printf("%-20s %-6s %s\n", RULES[i].id, sev_name(RULES[i].severity), RULES[i].message);
        printf("%-20s        -> %s\n", "", RULES[i].cplus);
    }
}

/* --------------------------------------------- analyze / plan (blood-anything parity) */

#define CA_MAX_FUNCS 2048

typedef struct {
    char file[512];
    int line;
    char name[128];
    char lang[16];
    char cls[16];
    char reason[128];
} CaFunc;

static CaFunc g_funcs[CA_MAX_FUNCS];
static int g_nfuncs = 0;

static int ca_ext_is(const char *path, const char *ext) {
    size_t pl = strlen(path), el = strlen(ext);
    if (pl <= el) return 0;
    return strcmp(path + pl - el, ext) == 0;
}

static const char *ca_lang_name(const char *path) {
    if (ca_ext_is(path, ".py")) return "python";
    if (ca_ext_is(path, ".js") || ca_ext_is(path, ".mjs")) return "js";
    if (ca_ext_is(path, ".ts") || ca_ext_is(path, ".tsx")) return "ts";
    if (ca_ext_is(path, ".rb")) return "ruby";
    if (ca_ext_is(path, ".go")) return "go";
    if (ca_ext_is(path, ".rs")) return "rust";
    if (ca_ext_is(path, ".c") || ca_ext_is(path, ".h")) return "c";
    return "";
}

static int ca_is_ident(int ch) {
    return isalnum(ch) || ch == '_';
}

/* Copy the function name that starts at p (skipping spaces) into out. */
static int ca_take_name(const char *p, char *out, size_t cap) {
    while (*p == ' ' || *p == '\t') p++;
    size_t n = 0;
    while (*p && (ca_is_ident((unsigned char)*p) || *p == '$')) {
        if (n + 1 < cap) out[n++] = *p;
        p++;
    }
    out[n] = '\0';
    return n > 0;
}

static int ca_starts(const char *s, const char *prefix) {
    while (*prefix) {
        if (*s != *prefix) return 0;
        s++;
        prefix++;
    }
    return 1;
}

/* Detect a top-level function definition line. Returns 1 and fills name. */
static int ca_def_on_line(const char *lang, const char *line, char *name, size_t cap) {
    const char *p = line;
    if (lang[0] == 'p') { /* python */
        p = line;
        if (ca_starts(p, "async def ")) return ca_take_name(p + 10, name, cap);
        if (ca_starts(p, "def ")) return ca_take_name(p + 4, name, cap);
        return 0;
    }
    if (strcmp(lang, "js") == 0 || strcmp(lang, "ts") == 0) {
        const char *q = strstr(line, "function ");
        if (q != NULL) return ca_take_name(q + 9, name, cap);
        q = strstr(line, "= (");
        if (q == NULL) q = strstr(line, "= async (");
        if (q != NULL) {
            /* name is the identifier before '=' */
            const char *e = q;
            while (e > line && (e[-1] == ' ' || e[-1] == '\t')) e--;
            const char *b = e;
            while (b > line && ca_is_ident((unsigned char)b[-1])) b--;
            if (e > b) {
                size_t n = (size_t)(e - b);
                if (n >= cap) n = cap - 1;
                memcpy(name, b, n);
                name[n] = '\0';
                return 1;
            }
        }
        return 0;
    }
    if (strcmp(lang, "ruby") == 0) {
        if (ca_starts(line, "def ")) return ca_take_name(line + 4, name, cap);
        return 0;
    }
    if (strcmp(lang, "go") == 0) {
        if (ca_starts(line, "func ")) {
            p = line + 5;
            if (*p == '(') {
                const char *close = strchr(p, ')');
                if (close != NULL) p = close + 1;
            }
            return ca_take_name(p, name, cap);
        }
        return 0;
    }
    if (strcmp(lang, "rust") == 0) {
        const char *q = strstr(line, "fn ");
        if (q != NULL && (q == line || q[-1] == ' ')) return ca_take_name(q + 3, name, cap);
        return 0;
    }
    if (strcmp(lang, "c") == 0) {
        if (line[0] == ' ' || line[0] == '\t' || line[0] == '#' || line[0] == '/' || line[0] == '*' || line[0] == '}') return 0;
        const char *op = strchr(line, '(');
        if (op == NULL) return 0;
        const char *e = op;
        while (e > line && (e[-1] == ' ' || e[-1] == '\t')) e--;
        const char *b = e;
        while (b > line && ca_is_ident((unsigned char)b[-1])) b--;
        if (e == b) return 0;
        size_t n = (size_t)(e - b);
        if (n >= cap) n = cap - 1;
        memcpy(name, b, n);
        name[n] = '\0';
        if (strcmp(name, "if") == 0 || strcmp(name, "for") == 0 || strcmp(name, "while") == 0 ||
            strcmp(name, "switch") == 0 || strcmp(name, "return") == 0 || strcmp(name, "sizeof") == 0)
            return 0;
        return 1;
    }
    return 0;
}

static int ca_body_has(const char *body, const char *needle) {
    return strstr(body, needle) != NULL;
}

static void ca_add_func(const char *path, const char *lang, int line, const char *name, const char *cls, const char *reason) {
    if (g_nfuncs >= CA_MAX_FUNCS) return;
    CaFunc *f = &g_funcs[g_nfuncs++];
    snprintf(f->file, sizeof f->file, "%s", path);
    snprintf(f->lang, sizeof f->lang, "%s", lang);
    f->line = line;
    snprintf(f->name, sizeof f->name, "%s", name);
    snprintf(f->cls, sizeof f->cls, "%s", cls);
    snprintf(f->reason, sizeof f->reason, "%s", reason);
}

static void ca_analyze_file(const char *path) {
    const char *lang = ca_lang_name(path);
    if (lang[0] == '\0') return;
    FILE *f = fopen(path, "r");
    if (f == NULL) return;
    char **lines = (char **)calloc(4000, sizeof(char *));
    int nlines = 0;
    if (lines == NULL) {
        fclose(f);
        return;
    }
    char buf[4096];
    while (nlines < 4000 && fgets(buf, sizeof buf, f) != NULL) {
        size_t bl = strlen(buf);
        char *copy = (char *)malloc(bl + 1);
        if (copy == NULL) break;
        memcpy(copy, buf, bl + 1);
        lines[nlines++] = copy;
    }
    fclose(f);
    for (int i = 0; i < nlines; i++) {
        char name[128];
        if (!ca_def_on_line(lang, lines[i], name, sizeof name)) continue;
        /* collect the body for classification */
        char body[8192];
        body[0] = '\0';
        int end = i + 1;
        if (strcmp(lang, "python") == 0) {
            while (end < nlines) {
                const char *ln = lines[end];
                if (ln[0] != ' ' && ln[0] != '\t' && ln[0] != '\n' && ln[0] != '\r' && ln[0] != '#' && ln[0] != '\0') break;
                if (strlen(body) + strlen(ln) + 2 < sizeof body) strcat(body, ln);
                end++;
            }
        } else {
            int depth = 0;
            int started = 0;
            for (int k = i; k < nlines && k < i + 400; k++) {
                const char *ln = lines[k];
                for (const char *c = ln; *c; c++) {
                    if (*c == '{') { depth++; started = 1; }
                    else if (*c == '}') depth--;
                }
                if (strlen(body) + strlen(ln) + 2 < sizeof body) strcat(body, ln);
                if (started && depth <= 0) { end = k + 1; break; }
                if (!started && strchr(ln, ':') != NULL && k > i) { end = k + 1; break; }
                if (k == i + 399) end = k + 1;
            }
        }
        const char *cls = "automatic";
        const char *why = "no dynamic or IO features in the body";
        if (strcmp(lang, "python") == 0) {
            int manual = 0;
            const char *markers[] = {"eval(", "exec(", "compile(", "__import__", "open(", "subprocess", "os.system",
                                     "socket", "requests", "threading", "multiprocessing", "asyncio", "yield ", "global ",
                                     "nonlocal ", "getattr(", "setattr(", "globals(", "locals(", "importlib", "pickle",
                                     "ctypes", "*args", "**kwargs", NULL};
            for (int mi = 0; markers[mi] != NULL; mi++) {
                if (ca_body_has(body, markers[mi])) {
                    manual = 1;
                    why = markers[mi];
                    break;
                }
            }
            if (manual) {
                cls = "manual";
            } else {
                /* typed signature: every parameter annotated and a return annotation */
                const char *open = strchr(lines[i], '(');
                const char *close = open != NULL ? strchr(open, ')') : NULL;
                int typed = 1;
                if (open == NULL || close == NULL) {
                    typed = 0;
                } else {
                    char params[512];
                    size_t pn = (size_t)(close - open - 1);
                    if (pn >= sizeof params) pn = sizeof params - 1;
                    memcpy(params, open + 1, pn);
                    params[pn] = '\0';
                    const char *pp = params;
                    while (*pp) {
                        while (*pp == ' ' || *pp == ',') pp++;
                        if (*pp == '\0') break;
                        const char *comma = strchr(pp, ',');
                        size_t seg = comma != NULL ? (size_t)(comma - pp) : strlen(pp);
                        char one[128];
                        if (seg >= sizeof one) seg = sizeof one - 1;
                        memcpy(one, pp, seg);
                        one[seg] = '\0';
                        if (strchr(one, ':') == NULL && strcmp(one, "self") != 0 && strcmp(one, "cls") != 0) typed = 0;
                        pp += seg;
                        if (comma != NULL) pp++;
                    }
                    if (strchr(close, ':') == NULL) typed = 0;
                }
                if (!typed) {
                    cls = "needs_types";
                    why = "add parameter and return type annotations";
                }
            }
        } else if (strcmp(lang, "js") == 0) {
            cls = "needs_types";
            why = "JavaScript parameters are untyped; supply a signature";
        } else {
            /* other typed languages: mark anything with dynamic/IO markers manual */
            const char *markers[] = {"eval", "exec", "unsafe", "any ", "interface{}", "dynamic", "reflect", NULL};
            for (int mi = 0; markers[mi] != NULL; mi++) {
                if (ca_body_has(body, markers[mi])) {
                    cls = "manual";
                    why = markers[mi];
                    break;
                }
            }
        }
        ca_add_func(path, lang, i + 1, name, cls, why);
        (void)end;
    }
    for (int i = 0; i < nlines; i++) free(lines[i]);
    free(lines);
}

static void ca_walk(const char *path, int depth) {
    if (depth > 8) return;
    struct stat stt;
    if (stat(path, &stt) != 0) return;
    if (S_ISREG(stt.st_mode)) {
        ca_analyze_file(path);
        return;
    }
    if (!S_ISDIR(stt.st_mode)) return;
    DIR *d = opendir(path);
    if (d == NULL) return;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.') continue;
        if (strcmp(e->d_name, "node_modules") == 0 || strcmp(e->d_name, "target") == 0 || strcmp(e->d_name, "build") == 0) continue;
        char child[1024];
        if (snprintf(child, sizeof child, "%s/%s", path, e->d_name) >= (int)sizeof child) continue;
        ca_walk(child, depth + 1);
    }
    closedir(d);
}

static int ca_cmd_analyze_or_plan(int argc, char **argv, int plan) {
    int json = 0;
    const char *root = ".";
    const char *only_fn = "";
    for (int i = 2; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "--json") == 0) json = 1;
        else if (strcmp(a, "--format") == 0 && i + 1 < argc) {
            const char *v = argv[++i];
            if (strcmp(v, "json") == 0) json = 1;
            else if (strcmp(v, "markdown") != 0 && strcmp(v, "text") != 0) {
                fprintf(stderr, "%s: unknown format '%s'\n", plan ? "plan" : "analyze", v);
                return 2;
            }
        } else if (strcmp(a, "--function") == 0 && i + 1 < argc) {
            only_fn = argv[++i];
        } else if (a[0] == '-' && a[1] != 0) {
            fprintf(stderr, "%s: unknown option '%s'\n", plan ? "plan" : "analyze", a);
            return 2;
        } else {
            root = a;
        }
    }
    g_nfuncs = 0;
    ca_walk(root, 0);
    int n_auto = 0, n_types = 0, n_manual = 0;
    for (int i = 0; i < g_nfuncs; i++) {
        if (strcmp(g_funcs[i].cls, "automatic") == 0) n_auto++;
        else if (strcmp(g_funcs[i].cls, "needs_types") == 0) n_types++;
        else n_manual++;
    }
    if (!plan) {
        if (json) {
            putchar('[');
            int emitted = 0;
            for (int i = 0; i < g_nfuncs; i++) {
                if (only_fn[0] && strcmp(g_funcs[i].name, only_fn) != 0) continue;
                if (emitted++) putchar(',');
                printf("{\"file\":");
                json_out_string(g_funcs[i].file);
                printf(",\"line\":%d,\"name\":", g_funcs[i].line);
                json_out_string(g_funcs[i].name);
                printf(",\"language\":");
                json_out_string(g_funcs[i].lang);
                putchar('}');
            }
            printf("]\n");
        } else {
            for (int i = 0; i < g_nfuncs; i++) {
                if (only_fn[0] && strcmp(g_funcs[i].name, only_fn) != 0) continue;
                printf("%s:%d\t%s\t%s\n", g_funcs[i].file, g_funcs[i].line, g_funcs[i].lang, g_funcs[i].name);
            }
            fprintf(stderr, "(%d top-level function(s))\n", g_nfuncs);
        }
        return 0;
    }
    /* plan: classify automatic / needs_types / manual */
    if (json) {
        fputs("{\"functions\":[", stdout);
        int emitted = 0;
        for (int i = 0; i < g_nfuncs; i++) {
            if (only_fn[0] && strcmp(g_funcs[i].name, only_fn) != 0) continue;
            if (emitted++) putchar(',');
            printf("{\"file\":");
            json_out_string(g_funcs[i].file);
            printf(",\"line\":%d,\"name\":", g_funcs[i].line);
            json_out_string(g_funcs[i].name);
            printf(",\"language\":");
            json_out_string(g_funcs[i].lang);
            printf(",\"class\":");
            json_out_string(g_funcs[i].cls);
            printf(",\"reason\":");
            json_out_string(g_funcs[i].reason);
            putchar('}');
        }
        printf("],\"counts\":{\"automatic\":%d,\"needs_types\":%d,\"manual\":%d}}\n", n_auto, n_types, n_manual);
        return 0;
    }
    printf("# cplus-anything plan — %s\n\n", root);
    printf("%d function(s): **%d automatic**, **%d needs_types**, **%d manual**\n\n", g_nfuncs, n_auto, n_types, n_manual);
    printf("| Function | Location | Language | Class | Why |\n| --- | --- | --- | --- | --- |\n");
    for (int i = 0; i < g_nfuncs; i++) {
        if (only_fn[0] && strcmp(g_funcs[i].name, only_fn) != 0) continue;
        printf("| `%s` | `%s:%d` | %s | **%s** | %s |\n", g_funcs[i].name, g_funcs[i].file, g_funcs[i].line,
               g_funcs[i].lang, g_funcs[i].cls, g_funcs[i].reason);
    }
    return 0;
}

static int ca_cmd_doctor(void) {
    int ok = 0;
    printf("cplus-anything doctor\n");
    printf("  compiler   : ");
    FILE *p = popen("c+ --version 2>/dev/null || \"$HOME/.capy/work/cplus-sdk/bin/c+\" --version 2>/dev/null", "r");
    char line[256];
    line[0] = '\0';
    if (p != NULL) {
        if (fgets(line, sizeof line, p) != NULL) {
            size_t n = strlen(line);
            while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = '\0';
        }
        pclose(p);
    }
    if (line[0]) {
        printf("found (%s)\n", line);
        ok++;
    } else {
        printf("missing — install the C+ SDK to compile ports\n");
    }
    printf("  clang      : %s\n", system("command -v clang >/dev/null 2>&1") == 0 ? "found" : "missing");
    printf("  python3    : %s\n", system("command -v python3 >/dev/null 2>&1") == 0 ? "found" : "missing");
    printf("  skill      : SKILL.md %s\n", access("SKILL.md", R_OK) == 0 ? "found in cwd" : "not in cwd (use `cplus-anything guide`)");
    return ok > 0 ? 0 : 1;
}

static int ca_cmd_guide(int argc, char **argv) {
    const char *topic = "workflow";
    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--json") == 0) {
            printf("{\"topics\":[\"workflow\",\"semantics\",\"verification\",\"delivery\"]}\n");
            return 0;
        }
        if (argv[i][0] != '-') topic = argv[i];
    }
    if (strcmp(topic, "semantics") == 0) {
        printf("# Semantics mapping\n\n- Python int -> i64 (watch big integers), float -> f64\n- dict -> typed struct or Map\n- str -> Slice / string view; copy only when owning\n- list -> vector<T> or slice<T>\n- exceptions -> error return values checked at the call site\n- None -> optional<T>\n- classes -> class with drop()\n");
        return 0;
    }
    if (strcmp(topic, "verification") == 0) {
        printf("# Verification\n\n1. Record inputs and outputs from the original.\n2. Compile the C+ port with `c+ build`.\n3. Run scripts/difftest.py over the recorded cases and require byte-identical output.\n4. Add edge cases: empty input, unicode, bounds, error paths.\n");
        return 0;
    }
    if (strcmp(topic, "delivery") == 0) {
        printf("# Delivery\n\n- Keep one function per port with a typed signature.\n- Ship the original, the port and the case file together.\n- Replace callers only after the diff harness passes.\n- Delete the old code path once no caller uses it.\n");
        return 0;
    }
    printf("# Workflow\n\n1. `cplus-anything plan <root>` lists functions as automatic, needs_types or manual.\n2. `cplus-anything scan <file>` gives the C+ checklist of hazards to remove.\n3. Write the port in Modern C+ using slices, arenas and class drop().\n4. `python3 scripts/difftest.py` proves the port matches the original.\n5. `cplus-anything verify` checks the compiler and runtimes.\n");
    return 0;
}

static int ca_cmd_selftest(void) {
    int pass = 0, total = 0;
    /* analyze a tiny inline python source written to a temp file */
    const char *tmp = "/tmp/cplus_anything_selftest.py";
    FILE *f = fopen(tmp, "w");
    if (f == NULL) return 1;
    fputs("def add(a: int, b: int) -> int:\n    return a + b\n\ndef dyn(x):\n    return eval(x)\n\ndef untyped(a, b):\n    return a * b\n", f);
    fclose(f);
    g_nfuncs = 0;
    ca_analyze_file(tmp);
    total++;
    if (g_nfuncs == 3) pass++; else printf("FAIL: expected 3 functions, got %d\n", g_nfuncs);
    total++;
    if (g_nfuncs == 3 && strcmp(g_funcs[0].cls, "automatic") == 0) pass++; else printf("FAIL: add() should be automatic\n");
    total++;
    if (g_nfuncs == 3 && strcmp(g_funcs[1].cls, "manual") == 0) pass++; else printf("FAIL: dyn() should be manual\n");
    total++;
    if (g_nfuncs == 3 && strcmp(g_funcs[2].cls, "needs_types") == 0) pass++; else printf("FAIL: untyped() should need types\n");
    total++;
    if (g_nfuncs == 3 && strcmp(g_funcs[0].name, "add") == 0 && g_funcs[0].line == 1) pass++; else printf("FAIL: add() name/line\n");
    remove(tmp);
    printf("cplus-anything selftest: %d/%d checks\n", pass, total);
    if (pass == total) {
        printf("SELFTEST PASS %d/%d\n", pass, total);
        return 0;
    }
    printf("SELFTEST FAIL %d/%d\n", pass, total);
    return 1;
}

static int ca_cmd_worth_it(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "usage: cplus-anything worth-it <script.py>\n");
        return 2;
    }
    char cmd[2048];
    snprintf(cmd, sizeof cmd, "python3 -m cProfile -s cumtime \"%s\" 2>/dev/null | head -25", argv[2]);
    printf("# worth-it — profile of %s\n\n", argv[2]);
    FILE *p = popen(cmd, "r");
    if (p == NULL) return 1;
    char line[512];
    int any = 0;
    while (fgets(line, sizeof line, p) != NULL) {
        fputs(line, stdout);
        any = 1;
    }
    pclose(p);
    if (!any) {
        fprintf(stderr, "worth-it: could not profile %s\n", argv[2]);
        return 1;
    }
    printf("\nPort the function with the largest cumtime first; the speedup ceiling is the share of the run it and its callees take.\n");
    return 0;
}

static void print_help(FILE *f) {
    fprintf(f,
        "cplus-anything " CA_VERSION " — deterministic C+ porting checker & checklist generator\n"
        "\n"
        "usage:\n"
        "  cplus-anything scan [options] <file>...   scan sources and emit a C+ port checklist\n"
        "  cplus-anything rules [--format ...]       list every detection rule and its C+ guidance\n"
        "  cplus-anything analyze [root] [--json]    list top-level functions without executing code\n"
        "  cplus-anything plan [root] [--json]       classify automatic / needs_types / manual ports\n"
        "  cplus-anything guide [topic]              workflow, semantics, verification, delivery\n"
        "  cplus-anything doctor                     check the C+ compiler and runtimes\n"
        "  cplus-anything selftest                   verify the planner on planted cases\n"
        "  cplus-anything worth-it <script.py>       profile a Python workload (cProfile)\n"
        "  cplus-anything version | help\n"
        "\n"
        "scan options:\n"
        "  --format markdown|json|text     output format (default markdown)\n"
        "  --lang auto|python|js|ts|ruby|go|rust|c   override language detection (default auto)\n"
        "  --min-severity low|medium|high  only report findings at or above this severity (default low)\n"
        "  --fail-on high|medium|never     exit 1 if findings at this severity exist (default high)\n"
        "\n"
        "exit codes: 0 ok · 1 --fail-on threshold hit · 2 usage · 3 unreadable file\n"
        "\n"
        "The checker is deterministic: identical inputs give byte-identical output.\n");
}

int main(int argc, char **argv) {
    if (argc < 2) {
        print_help(stderr);
        return 2;
    }
    const char *cmd = argv[1];
    if (strcmp(cmd, "help") == 0 || strcmp(cmd, "--help") == 0 || strcmp(cmd, "-h") == 0) {
        print_help(stdout);
        return 0;
    }
    if (strcmp(cmd, "version") == 0 || strcmp(cmd, "--version") == 0) {
        printf("cplus-anything %s\n", CA_VERSION);
        return 0;
    }

    int format = FMT_MARKDOWN;
    int lang_override = -1;
    int min_sev = SEV_LOW;
    int fail_on = SEV_HIGH;

    if (strcmp(cmd, "analyze") == 0) return ca_cmd_analyze_or_plan(argc, argv, 0);
    if (strcmp(cmd, "plan") == 0) return ca_cmd_analyze_or_plan(argc, argv, 1);
    if (strcmp(cmd, "guide") == 0) return ca_cmd_guide(argc, argv);
    if (strcmp(cmd, "doctor") == 0) return ca_cmd_doctor();
    if (strcmp(cmd, "selftest") == 0) return ca_cmd_selftest();
    if (strcmp(cmd, "worth-it") == 0) return ca_cmd_worth_it(argc, argv);
    if (strcmp(cmd, "rules") == 0) {
        for (int i = 2; i < argc; i++) {
            if (strcmp(argv[i], "--format") == 0 && i + 1 < argc) {
                format = parse_format(argv[++i]);
                if (format < 0) {
                    fprintf(stderr, "rules: unknown format\n");
                    return 2;
                }
            } else {
                fprintf(stderr, "rules: unknown option '%s'\n", argv[i]);
                return 2;
            }
        }
        emit_rules(format);
        return 0;
    }

    if (strcmp(cmd, "scan") != 0) {
        fprintf(stderr, "cplus-anything: unknown command '%s' (try --help)\n", cmd);
        return 2;
    }

    const char *files[512];
    int nfiles = 0;
    for (int i = 2; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "--format") == 0 && i + 1 < argc) {
            format = parse_format(argv[++i]);
            if (format < 0) {
                fprintf(stderr, "scan: unknown format\n");
                return 2;
            }
        } else if (strcmp(a, "--lang") == 0 && i + 1 < argc) {
            const char *v = argv[++i];
            if (strcmp(v, "auto") != 0) {
                lang_override = parse_lang(v);
                if (lang_override < 0) {
                    fprintf(stderr, "scan: unknown language '%s'\n", v);
                    return 2;
                }
            }
        } else if (strcmp(a, "--min-severity") == 0 && i + 1 < argc) {
            min_sev = parse_severity(argv[++i]);
            if (min_sev < 0) {
                fprintf(stderr, "scan: unknown severity\n");
                return 2;
            }
        } else if (strcmp(a, "--fail-on") == 0 && i + 1 < argc) {
            const char *v = argv[++i];
            if (strcmp(v, "never") == 0) fail_on = -1;
            else {
                fail_on = parse_severity(v);
                if (fail_on < 0) {
                    fprintf(stderr, "scan: --fail-on expects high|medium|never\n");
                    return 2;
                }
            }
        } else if (a[0] == '-' && a[1] != '-' && a[1] != 0) {
            fprintf(stderr, "scan: unknown option '%s'\n", a);
            return 2;
        } else if (a[0] == '-' && a[1] == '-' && a[2] != 0) {
            fprintf(stderr, "scan: unknown option '%s'\n", a);
            return 2;
        } else {
            if (nfiles >= 512) {
                fprintf(stderr, "scan: too many files (max 512)\n");
                return 2;
            }
            files[nfiles++] = a;
        }
    }
    if (nfiles == 0) {
        fprintf(stderr, "usage: cplus-anything scan [options] <file>...\n");
        return 2;
    }

    g_regex = (regex_t *)calloc((size_t)RULE_COUNT, sizeof(regex_t));
    g_regex_ok = (int *)calloc((size_t)RULE_COUNT, sizeof(int));
    if (!g_regex || !g_regex_ok) {
        fprintf(stderr, "scan: out of memory\n");
        return 2;
    }
    for (int ci = 0; ci < RULE_COUNT; ci++) {
        g_regex_ok[ci] = regcomp(&g_regex[ci], RULES[ci].pattern, REG_EXTENDED | REG_NOSUB) == 0;
    }

    struct Report *reps = (struct Report *)calloc((size_t)nfiles + 1, sizeof(struct Report));
    if (!reps) return 2;
    int read_errors = 0;
    int worst = -1;
    for (int wi = 0; wi < nfiles; wi++) {
        reps[wi].path = files[wi];
        reps[wi].scan_file(lang_override, min_sev);
        if (reps[wi].read_error) {
            read_errors++;
        } else {
            for (int si = 0; si < 3; si++) {
                if (reps[wi].counts[si] > 0 && si > worst) worst = si;
            }
        }
    }

    if (format == FMT_MARKDOWN) emit_markdown(reps, nfiles);
    else if (format == FMT_JSON) emit_json(reps, nfiles);
    else emit_text(reps, nfiles);

    for (int pi = 0; pi < nfiles; pi++) reps[pi].drop();
    free(reps);
    for (int gi = 0; gi < RULE_COUNT; gi++) {
        if (g_regex_ok[gi]) regfree(&g_regex[gi]);
    }
    free(g_regex);
    free(g_regex_ok);
    if (read_errors > 0) {
        fprintf(stderr, "scan: %d file(s) could not be read\n", read_errors);
        return 3;
    }
    if (fail_on >= 0 && worst >= fail_on) return 1;
    return 0;
}
