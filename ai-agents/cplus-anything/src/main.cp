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
 * Build: c+ build src/main.cp --release --no-werror -o bin/cplus-anything
 */
#include "cplus/cplus.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <errno.h>
#include <regex.h>

#define CA_VERSION "0.1.0"

enum { SEV_LOW = 0, SEV_MED = 1, SEV_HIGH = 2 };
enum { LF_PY = 1, LF_JS = 2, LF_TS = 4, LF_RB = 8, LF_GO = 16, LF_RS = 32, LF_C = 64 };
enum { FMT_MARKDOWN = 0, FMT_JSON = 1, FMT_TEXT = 2 };
enum { LANG_UNKNOWN = 0, LANG_PYTHON, LANG_JS, LANG_TS, LANG_RUBY, LANG_GO, LANG_RUST, LANG_C };

struct Rule {
    const char *id;
    int langs;
    int severity;
    const char *pattern;
    const char *message;
    const char *cplus;
};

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

#define RULE_COUNT ((int)(sizeof(RULES) / sizeof(RULES[0])))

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

static int detect_lang(const char *path) {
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

static int parse_lang(const char *s) {
    if (strcmp(s, "python") == 0 || strcmp(s, "py") == 0) return LANG_PYTHON;
    if (strcmp(s, "javascript") == 0 || strcmp(s, "js") == 0) return LANG_JS;
    if (strcmp(s, "typescript") == 0 || strcmp(s, "ts") == 0) return LANG_TS;
    if (strcmp(s, "ruby") == 0 || strcmp(s, "rb") == 0) return LANG_RUBY;
    if (strcmp(s, "go") == 0) return LANG_GO;
    if (strcmp(s, "rust") == 0 || strcmp(s, "rs") == 0) return LANG_RUST;
    if (strcmp(s, "c") == 0) return LANG_C;
    return -1;
}

static int parse_severity(const char *s) {
    if (strcmp(s, "low") == 0) return SEV_LOW;
    if (strcmp(s, "medium") == 0 || strcmp(s, "med") == 0) return SEV_MED;
    if (strcmp(s, "high") == 0) return SEV_HIGH;
    return -1;
}

static int parse_format(const char *s) {
    if (strcmp(s, "markdown") == 0 || strcmp(s, "md") == 0) return FMT_MARKDOWN;
    if (strcmp(s, "json") == 0) return FMT_JSON;
    if (strcmp(s, "text") == 0 || strcmp(s, "txt") == 0) return FMT_TEXT;
    return -1;
}

/* ------------------------------------------------------------- data model */

struct Finding {
    int rule;
    int line;
    char *text;
};

struct Report {
    const char *path;
    int lang;
    long lines;
    struct Finding *findings;
    int count;
    int cap;
    int counts[3];
    int triggered[RULE_COUNT];
    int read_error;
};

static char *dup_n(const char *s, size_t n) {
    char *p = (char *)malloc(n + 1);
    if (!p) return nullptr;
    memcpy(p, s, n);
    p[n] = 0;
    return p;
}

static void report_add(struct Report *r, int rule, int line, const char *text, size_t len) {
    if (r->count == r->cap) {
        int nc = r->cap ? r->cap * 2 : 16;
        struct Finding *nf = (struct Finding *)realloc(r->findings, (size_t)nc * sizeof(struct Finding));
        if (!nf) return;
        r->findings = nf;
        r->cap = nc;
    }
    size_t tl = len;
    if (tl > 160) tl = 160;
    struct Finding *f = &r->findings[r->count++];
    f->rule = rule;
    f->line = line;
    f->text = dup_n(text, tl);
    int sev = RULES[rule].severity;
    r->counts[sev] = r->counts[sev] + 1;
    r->triggered[rule] = 1;
}

static void report_free(struct Report *r) {
    for (int i = 0; i < r->count; i++) free(r->findings[i].text);
    free(r->findings);
    r->findings = nullptr;
    r->count = 0;
    r->cap = 0;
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
static void scan_line(struct Report *r, int mask, int min_sev, long lineno, const char *line) {
    if (mask == 0) return;
    if (line[0] == 0) return;
    if (is_full_line_comment(r->lang, line)) return;
    for (int i = 0; i < RULE_COUNT; i++) {
        if (!g_regex_ok[i]) continue;
        if ((RULES[i].langs & mask) == 0) continue;
        if (RULES[i].severity < min_sev) continue;
        if (regexec(&g_regex[i], line, 0, nullptr, 0) == 0) {
            report_add(r, i, (int)lineno, line, strlen(line));
        }
    }
}

static void scan_file(struct Report *r, int lang_override, int min_sev) {
    const char *path = r->path;
    memset(r, 0, sizeof(*r));
    r->path = path;
    r->lang = lang_override >= 0 ? lang_override : detect_lang(r->path);
    int mask = lang_mask(r->lang);
    FILE *f = fopen(r->path, "r");
    if (!f) {
        r->read_error = 1;
        return;
    }
    char *line = nullptr;
    size_t cap = 0;
    ssize_t n;
    long lineno = 0;
    while ((n = getline(&line, &cap, f)) > 0) {
        lineno++;
        while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = 0;
        scan_line(r, mask, min_sev, lineno, line);
    }
    free(line);
    fclose(f);
    r->lines = lineno;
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

static void emit_rules(int format) {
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

static void print_help(FILE *f) {
    fprintf(f,
        "cplus-anything " CA_VERSION " — deterministic C+ porting checker & checklist generator\n"
        "\n"
        "usage:\n"
        "  cplus-anything scan [options] <file>...   scan sources and emit a C+ port checklist\n"
        "  cplus-anything rules [--format ...]       list every detection rule and its C+ guidance\n"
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

    struct Report *reps = (struct Report *)calloc((size_t)nfiles, sizeof(struct Report));
    if (!reps) return 2;
    int read_errors = 0;
    int worst = -1;
    for (int wi = 0; wi < nfiles; wi++) {
        reps[wi].path = files[wi];
        scan_file(&reps[wi], lang_override, min_sev);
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

    for (int pi = 0; pi < nfiles; pi++) report_free(&reps[pi]);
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
