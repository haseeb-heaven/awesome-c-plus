/* cflex — lex/flex-compatible lexer generator for Modern C+.
 *
 * Turns a flex-style spec into a self-contained C+ scanner:
 *   spec -> regex AST -> Thompson NFA -> DFA (subset construction) ->
 *   minimized DFA (Moore partition refinement) -> character-class compressed
 *   tables -> generated C+ source with longest-match scanning and start
 *   conditions.
 *
 * Usage: cflex [options] spec.l   (see --help) */
#include "cflex_gen.hp"

typedef CfRx *CfRxPtr;

#define CF_VERSION "1.0.0"

typedef struct CfMacro {
    char *name;
    char *body;
    int lineno;
} CfMacro;

typedef struct CfSc {
    char *name;
    int exclusive;
} CfSc;

typedef struct CfRule {
    char *raw;
    char *pattern;
    char *action;
    int bol;
    int eol;
    int eof;
    uint64_t scmask;
    int lineno;
} CfRule;

typedef struct CfSpec {
    CfBuf prologue;
    CfBuf epilogue;
    CfMacro *macros;
    int nmacros;
    int mcap;
    CfSc *scs;
    int nsc;
    int sccap;
    CfRule *rules;
    int nrules;
    int rcap;
    CfBuf warnings;
    int nwarnings;
    char err[512];
    int err_line;
    const char *fname;
} CfSpec;

typedef struct CfCompiled {
    CfNfa *nfa;
    CfBits *sets;
    int nsets;
    int setcap;
    CfRxPtr *astv;
    int *roots_nodes;
    int roots[CF_MAX_SC];
    CfDfa *dfa;
    int raw_states;
    CfDfaTable table;
    int *eof_rule;
} CfCompiled;

/* ------------------------------------------------------------------ */
/* small helpers                                                       */
/* ------------------------------------------------------------------ */

static int cf_is_alpha(int c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

static int cf_is_alnum(int c) {
    return cf_is_alpha(c) || (c >= '0' && c <= '9');
}

static int cf_spec_error(CfSpec *sp, int lineno, const char *fmt, ...) {
    char tmp[384];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    sp->err_line = lineno;
    snprintf(sp->err, sizeof(sp->err), "%s", tmp);
    return -1;
}

static void cf_spec_warn(CfSpec *sp, int lineno, const char *fmt, ...) {
    char tmp[384];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    sp->warnings.fmt("%s:%d: warning: %s\n", sp->fname, lineno, tmp);
    sp->nwarnings++;
}

static void cf_spec_init(CfSpec *sp, const char *fname) {
    sp->prologue = CfBuf();
    sp->epilogue = CfBuf();
    sp->macros = nullptr;
    sp->nmacros = 0;
    sp->mcap = 0;
    sp->scs = nullptr;
    sp->nsc = 0;
    sp->sccap = 0;
    sp->rules = nullptr;
    sp->nrules = 0;
    sp->rcap = 0;
    sp->warnings = CfBuf();
    sp->nwarnings = 0;
    sp->err[0] = '\0';
    sp->err_line = 0;
    sp->fname = fname;
    CfSc init;
    init.name = cf_xstrdup("INITIAL");
    init.exclusive = 0;
    sp->sccap = 8;
    sp->scs = (CfSc *)cf_xmalloc((size_t)sp->sccap * sizeof(CfSc));
    sp->scs[0] = init;
    sp->nsc = 1;
}

static void cf_spec_free(CfSpec *sp) {
    for (int i = 0; i < sp->nmacros; i++) {
        free(sp->macros[i].name);
        free(sp->macros[i].body);
    }
    free(sp->macros);
    for (int i = 0; i < sp->nsc; i++)
        free(sp->scs[i].name);
    free(sp->scs);
    for (int i = 0; i < sp->nrules; i++) {
        free(sp->rules[i].raw);
        free(sp->rules[i].pattern);
        free(sp->rules[i].action);
    }
    free(sp->rules);
    sp->prologue.drop();
    sp->epilogue.drop();
    sp->warnings.drop();
}

static int cf_sc_index(const CfSpec *sp, const char *name, size_t n) {
    for (int i = 0; i < sp->nsc; i++) {
        if (strlen(sp->scs[i].name) == n && memcmp(sp->scs[i].name, name, n) == 0)
            return i;
    }
    return -1;
}

static int cf_sc_add(CfSpec *sp, const char *name, size_t n, int exclusive, int lineno) {
    if (cf_sc_index(sp, name, n) >= 0)
        return cf_spec_error(sp, lineno, "start condition '%.*s' is already declared", (int)n, name);
    if (sp->nsc >= CF_MAX_SC)
        return cf_spec_error(sp, lineno, "too many start conditions (limit %d)", CF_MAX_SC);
    if (sp->nsc == sp->sccap) {
        sp->sccap *= 2;
        CfSc *ns = (CfSc *)cf_xrealloc(sp->scs, (size_t)sp->sccap * sizeof(CfSc));
        sp->scs = ns;
    }
    sp->scs[sp->nsc].name = cf_xstrndup(name, n);
    sp->scs[sp->nsc].exclusive = exclusive;
    return sp->nsc++;
}

static char *cf_find_macro(const CfSpec *sp, const char *name, size_t n) {
    for (int i = 0; i < sp->nmacros; i++) {
        if (strlen(sp->macros[i].name) == n && memcmp(sp->macros[i].name, name, n) == 0)
            return sp->macros[i].body;
    }
    return nullptr;
}

static int cf_expand(CfSpec *sp, const char *pat, CfBuf *out, int depth, int lineno) {
    if (depth > 32)
        return cf_spec_error(sp, lineno, "definition expansion is too deep (recursive definition?)");
    size_t n = strlen(pat);
    size_t i = 0u;
    int inq = 0;
    int incls = 0;
    while (i < n) {
        char c = pat[i];
        if (c == '\\' && i + 1u < n) {
            out->addc(c);
            out->addc(pat[i + 1u]);
            i += 2u;
            continue;
        }
        if (inq) {
            out->addc(c);
            if (c == '"')
                inq = 0;
            i++;
            continue;
        }
        if (incls) {
            out->addc(c);
            if (c == ']')
                incls = 0;
            i++;
            continue;
        }
        if (c == '"') {
            inq = 1;
            out->addc(c);
            i++;
            continue;
        }
        if (c == '[') {
            incls = 1;
            out->addc(c);
            i++;
            continue;
        }
        if (c == '{' && i + 1u < n && cf_is_alpha((unsigned char)pat[i + 1u])) {
            size_t j = i + 1u;
            while (j < n && cf_is_alnum((unsigned char)pat[j]))
                j++;
            if (j < n && pat[j] == '}') {
                char *body = cf_find_macro(sp, pat + i + 1u, j - i - 1u);
                if (body == nullptr) {
                    char nm[128];
                    size_t ln = j - i - 1u;
                    if (ln >= sizeof(nm))
                        ln = sizeof(nm) - 1u;
                    memcpy(nm, pat + i + 1u, ln);
                    nm[ln] = '\0';
                    return cf_spec_error(sp, lineno, "undefined definition {%s}", nm);
                }
                out->addc('(');
                if (cf_expand(sp, body, out, depth + 1, lineno) < 0)
                    return -1;
                out->addc(')');
                i = j + 1u;
                continue;
            }
        }
        out->addc(c);
        i++;
    }
    return 0;
}

static int cf_rule_add(CfSpec *sp, CfRule rule) {
    if (sp->nrules == sp->rcap) {
        sp->rcap = sp->rcap == 0 ? 16 : sp->rcap * 2;
        CfRule *nr = (CfRule *)cf_xrealloc(sp->rules, (size_t)sp->rcap * sizeof(CfRule));
        sp->rules = nr;
    }
    sp->rules[sp->nrules++] = rule;
    return 0;
}

/* Counts brace depth of an action fragment, skipping strings, char literals,
 * line comments and block comments. Returns the new depth (start 0). */
static int cf_brace_scan(const char *s, int depth, int *in_block) {
    size_t n = strlen(s);
    size_t i = 0u;
    int inq = 0;
    int insq = 0;
    int linecom = 0;
    while (i < n) {
        char c = s[i];
        if (linecom) {
            i++;
            continue;
        }
        if (*in_block) {
            if (c == '*' && i + 1u < n && s[i + 1u] == '/') {
                *in_block = 0;
                i += 2u;
                continue;
            }
            i++;
            continue;
        }
        if (inq) {
            if (c == '\\' && i + 1u < n) {
                i += 2u;
                continue;
            }
            if (c == '"')
                inq = 0;
            i++;
            continue;
        }
        if (insq) {
            if (c == '\\' && i + 1u < n) {
                i += 2u;
                continue;
            }
            if (c == '\'')
                insq = 0;
            i++;
            continue;
        }
        if (c == '"') {
            inq = 1;
            i++;
            continue;
        }
        if (c == '\'') {
            insq = 1;
            i++;
            continue;
        }
        if (c == '/' && i + 1u < n && s[i + 1u] == '/') {
            linecom = 1;
            i += 2u;
            continue;
        }
        if (c == '/' && i + 1u < n && s[i + 1u] == '*') {
            *in_block = 1;
            i += 2u;
            continue;
        }
        if (c == '{')
            depth++;
        else if (c == '}')
            depth--;
        i++;
    }
    return depth;
}

static int cf_pat_last_dollar(const char *p) {
    size_t n = strlen(p);
    if (n == 0u || p[n - 1u] != '$')
        return 0;
    int inq = 0;
    int incls = 0;
    for (size_t i = 0u; i < n; i++) {
        char c = p[i];
        if (c == '\\') {
            i++;
            continue;
        }
        if (inq) {
            if (c == '"')
                inq = 0;
            continue;
        }
        if (incls) {
            if (c == ']')
                incls = 0;
            continue;
        }
        if (c == '"') {
            inq = 1;
            continue;
        }
        if (c == '[') {
            incls = 1;
            continue;
        }
        if (i == n - 1u && c == '$')
            return 1;
    }
    return 0;
}

static uint64_t cf_default_mask(const CfSpec *sp) {
    uint64_t m = 1u;
    for (int i = 1; i < sp->nsc; i++)
        if (!sp->scs[i].exclusive)
            m |= (uint64_t)1 << i;
    return m;
}

static char **cf_split_lines(const char *text, int *out_n) {
    int n = 0;
    int cap = 32;
    char **lines = (char **)cf_xmalloc((size_t)cap * sizeof(char *));
    const char *p = text;
    while (*p != '\0' || p == text) {
        const char *e = p;
        while (*e != '\0' && *e != '\n')
            e++;
        size_t len = (size_t)(e - p);
        if (len > 0u && p[len - 1u] == '\r')
            len--;
        if (n == cap) {
            cap *= 2;
            lines = (char **)cf_xrealloc(lines, (size_t)cap * sizeof(char *));
        }
        lines[n++] = cf_xstrndup(p, len);
        if (*e == '\0')
            break;
        p = e + 1;
    }
    *out_n = n;
    return lines;
}

static int cf_line_is_sep(const char *line) {
    char *t = cf_trim_dup(line, strlen(line));
    int yes = strcmp(t, "%%") == 0;
    free(t);
    return yes;
}

/* ------------------------------------------------------------------ */
/* spec parser                                                         */
/* ------------------------------------------------------------------ */

static int cf_parse_option_line(CfSpec *sp, const char *rest, int lineno) {
    char *t = cf_xstrdup(rest);
    char *p = t;
    while (*p != '\0') {
        while (*p == ' ' || *p == '\t' || *p == ',')
            p++;
        if (*p == '\0')
            break;
        char *s = p;
        while (*p != '\0' && *p != ' ' && *p != '\t' && *p != ',' && *p != '=')
            p++;
        size_t n = (size_t)(p - s);
        char name[64];
        if (n >= sizeof(name))
            n = sizeof(name) - 1u;
        memcpy(name, s, n);
        name[n] = '\0';
        if (strcmp(name, "noyywrap") != 0 && strcmp(name, "yylineno") != 0 &&
            strcmp(name, "nodefault") != 0 && strcmp(name, "nounput") != 0 &&
            strcmp(name, "noinput") != 0 && strcmp(name, "nowarn") != 0 &&
            strcmp(name, "warn") != 0 && strcmp(name, "stack") != 0 &&
            strcmp(name, "full") != 0 && strcmp(name, "default") != 0) {
            cf_spec_warn(sp, lineno, "ignoring unsupported %%option %s", name);
            /* skip any =value part */
            if (*p == '=') {
                while (*p != '\0' && *p != ' ' && *p != '\t')
                    p++;
            }
        }
    }
    free(t);
    return 0;
}

static int cf_parse_spec(CfSpec *sp, const char *text, const char *fname) {
    sp->fname = fname;
    int nlines = 0;
    char **lines = cf_split_lines(text, &nlines);
    int sep1 = -1;
    int sep2 = -1;
    for (int i = 0; i < nlines; i++) {
        if (cf_line_is_sep(lines[i])) {
            if (sep1 < 0) {
                sep1 = i;
            } else {
                sep2 = i;
                break;
            }
        }
    }
    int rc = 0;
    if (sep1 < 0) {
        rc = cf_spec_error(sp, 1, "missing first '%%%%' separator between definitions and rules");
        goto done;
    }

    /* ---- definitions section ---- */
    for (int i = 0; i < sep1 && rc == 0; i++) {
        const char *line = lines[i];
        char *t = cf_trim_dup(line, strlen(line));
        if (t[0] == '\0') {
            free(t);
            continue;
        }
        if (t[0] == '/' && t[1] == '*') {
            int closed = 0;
            for (int j = i; j < sep1; j++) {
                if (strstr(lines[j], "*/") != (char *)0) {
                    closed = 1;
                    i = j;
                    break;
                }
            }
            free(t);
            if (!closed) {
                rc = cf_spec_error(sp, i + 1, "unterminated block comment in definitions section");
                break;
            }
            continue;
        }
        if (strncmp(t, "%{", 2) == 0) {
            free(t);
            int closed = 0;
            for (int j = i + 1; j < sep1; j++) {
                char *tj = cf_trim_dup(lines[j], strlen(lines[j]));
                if (strncmp(tj, "%}", 2) == 0) {
                    free(tj);
                    closed = 1;
                    i = j;
                    break;
                }
                free(tj);
                sp->prologue.add(lines[j]);
                sp->prologue.addc('\n');
            }
            if (!closed) {
                rc = cf_spec_error(sp, i + 1, "unterminated %%{ block (missing %%})");
                break;
            }
            continue;
        }
        if ((t[0] == '%') && (t[1] == 's' || t[1] == 'x') &&
            (t[2] == ' ' || t[2] == '\t')) {
            int exclusive = t[1] == 'x';
            char *p = t + 2;
            while (*p != '\0') {
                while (*p == ' ' || *p == '\t')
                    p++;
                if (*p == '\0')
                    break;
                char *s = p;
                while (*p != '\0' && *p != ' ' && *p != '\t')
                    p++;
                if (cf_sc_add(sp, s, (size_t)(p - s), exclusive, i + 1) < 0) {
                    rc = -1;
                    break;
                }
            }
            free(t);
            continue;
        }
        if (strncmp(t, "%option", 7) == 0 && (t[7] == ' ' || t[7] == '\t' || t[7] == '\0')) {
            cf_parse_option_line(sp, t + 7, i + 1);
            free(t);
            continue;
        }
        if (t[0] == '%') {
            rc = cf_spec_error(sp, i + 1, "unsupported directive '%s'", t);
            free(t);
            break;
        }
        if (line[0] == ' ' || line[0] == '\t') {
            sp->prologue.add(line);
            sp->prologue.addc('\n');
            free(t);
            continue;
        }
        /* NAME  pattern */
        char *p = t;
        if (!cf_is_alpha((unsigned char)*p)) {
            rc = cf_spec_error(sp, i + 1, "unrecognized line in definitions section: '%s'", t);
            free(t);
            break;
        }
        char *ns = p;
        while (cf_is_alnum((unsigned char)*p))
            p++;
        size_t nn = (size_t)(p - ns);
        if (*p != ' ' && *p != '\t') {
            rc = cf_spec_error(sp, i + 1, "expected whitespace after definition name");
            free(t);
            break;
        }
        while (*p == ' ' || *p == '\t')
            p++;
        if (*p == '\0') {
            rc = cf_spec_error(sp, i + 1, "definition '%.*s' has no pattern", (int)nn, ns);
            free(t);
            break;
        }
        char *body = cf_xstrdup(p);
        if (cf_find_macro(sp, ns, nn) != nullptr) {
            rc = cf_spec_error(sp, i + 1, "definition '%.*s' is redefined", (int)nn, ns);
            free(body);
            free(t);
            break;
        }
        if (sp->nmacros == sp->mcap) {
            sp->mcap = sp->mcap == 0 ? 16 : sp->mcap * 2;
            sp->macros = (CfMacro *)cf_xrealloc(sp->macros, (size_t)sp->mcap * sizeof(CfMacro));
        }
        sp->macros[sp->nmacros].name = cf_xstrndup(ns, nn);
        sp->macros[sp->nmacros].body = body;
        sp->macros[sp->nmacros].lineno = i + 1;
        sp->nmacros++;
        free(t);
    }

    /* ---- rules section ---- */
    int end_rules = sep2 < 0 ? nlines : sep2;
    for (int i = sep1 + 1; i < end_rules && rc == 0; ) {
        const char *line = lines[i];
        char *t = cf_trim_dup(line, strlen(line));
        if (t[0] == '\0') {
            free(t);
            i++;
            continue;
        }
        if (strncmp(t, "%{", 2) == 0) {
            free(t);
            int closed = 0;
            for (int j = i + 1; j < end_rules; j++) {
                char *tj = cf_trim_dup(lines[j], strlen(lines[j]));
                if (strncmp(tj, "%}", 2) == 0) {
                    free(tj);
                    closed = 1;
                    i = j + 1;
                    break;
                }
                free(tj);
                sp->prologue.add(lines[j]);
                sp->prologue.addc('\n');
            }
            if (!closed) {
                rc = cf_spec_error(sp, i + 1, "unterminated %%{ block (missing %%})");
                break;
            }
            continue;
        }
        if (line[0] == ' ' || line[0] == '\t') {
            /* Indented code in the rules section goes to the generated prologue. */
            sp->prologue.add(line);
            sp->prologue.addc('\n');
            free(t);
            i++;
            continue;
        }
        if (strncmp(t, "/*", 2) == 0 || strncmp(t, "//", 2) == 0) {
            free(t);
            i++;
            continue;
        }
        free(t);

        int lineno = i + 1;
        size_t len = strlen(line);
        size_t pos = 0u;
        uint64_t mask = cf_default_mask(sp);
        int explicit_sc = 0;
        if (line[0] == '<' && (len < 2u || line[1] != '<')) {
            size_t close = 1u;
            while (close < len && line[close] != '>')
                close++;
            if (close >= len) {
                rc = cf_spec_error(sp, lineno, "missing '>' after start-condition list");
                break;
            }
            char *list = cf_xstrndup(line + 1u, close - 1u);
            char *p = list;
            mask = 0u;
            explicit_sc = 1;
            while (*p != '\0') {
                while (*p == ' ' || *p == '\t' || *p == ',')
                    p++;
                if (*p == '\0')
                    break;
                char *s = p;
                while (*p != '\0' && *p != ',' && *p != ' ' && *p != '\t')
                    p++;
                size_t nn = (size_t)(p - s);
                if (nn == 1u && s[0] == '*') {
                    for (int k = 0; k < sp->nsc; k++)
                        mask |= (uint64_t)1 << k;
                    continue;
                }
                int idx = cf_sc_index(sp, s, nn);
                if (idx < 0) {
                    rc = cf_spec_error(sp, lineno, "unknown start condition '%.*s'", (int)nn, s);
                    break;
                }
                mask |= (uint64_t)1 << idx;
            }
            free(list);
            if (rc < 0)
                break;
            if (!explicit_sc)
                mask = cf_default_mask(sp);
            pos = close + 1u;
            while (pos < len && (line[pos] == ' ' || line[pos] == '\t'))
                pos++;
        }

        CfRule rule;
        memset(&rule, 0, sizeof(rule));
        rule.lineno = lineno;
        rule.scmask = mask;
        rule.bol = 0;
        rule.eol = 0;
        rule.eof = 0;

        if (pos + 7u <= len && strncmp(line + pos, "<<EOF>>", 7u) == 0) {
            rule.eof = 1;
            pos += 7u;
            rule.raw = cf_xstrdup("<<EOF>>");
        } else {
            size_t pstart = pos;
            int inq = 0;
            int incls = 0;
            int esc = 0;
            while (pos < len) {
                char c = line[pos];
                if (esc) {
                    esc = 0;
                    pos++;
                    continue;
                }
                if (c == '\\') {
                    esc = 1;
                    pos++;
                    continue;
                }
                if (inq) {
                    if (c == '"')
                        inq = 0;
                    pos++;
                    continue;
                }
                if (incls) {
                    if (c == ']')
                        incls = 0;
                    pos++;
                    continue;
                }
                if (c == '"') {
                    inq = 1;
                    pos++;
                    continue;
                }
                if (c == '[') {
                    incls = 1;
                    pos++;
                    continue;
                }
                if (c == ' ' || c == '\t')
                    break;
                pos++;
            }
            if (inq) {
                rc = cf_spec_error(sp, lineno, "unterminated quoted string in pattern");
                break;
            }
            if (incls) {
                rc = cf_spec_error(sp, lineno, "unterminated character class in pattern");
                break;
            }
            if (pos == pstart) {
                rc = cf_spec_error(sp, lineno, "rule has no pattern");
                break;
            }
            rule.raw = cf_xstrndup(line + pstart, pos - pstart);
        }
        while (pos < len && (line[pos] == ' ' || line[pos] == '\t'))
            pos++;
        if (pos >= len) {
            cf_spec_error(sp, lineno, "pattern '%s' has no action", rule.raw);
            free(rule.raw);
            rc = -1;
            break;
        }
        CfBuf act = CfBuf();
        act.add(line + pos);
        if (line[pos] == '{') {
            int depth = 0;
            int in_block = 0;
            depth = cf_brace_scan(line + pos, 0, &in_block);
            int j = i + 1;
            while (depth > 0 && j < end_rules) {
                act.addc('\n');
                act.add(lines[j]);
                depth = cf_brace_scan(lines[j], depth, &in_block);
                j++;
            }
            if (depth > 0) {
                cf_spec_error(sp, lineno, "unterminated action block for pattern '%s'", rule.raw);
                act.drop();
                free(rule.raw);
                rc = -1;
                break;
            }
            i = j;
        } else {
            i++;
        }
        char *at = cf_trim_dup(act.str(), act.size());
        act.drop();
        rule.action = at;
        if (cf_rule_add(sp, rule) < 0) {
            rc = -1;
            break;
        }
    }

    /* ---- resolve '|' actions ---- */
    if (rc == 0) {
        for (int r = sp->nrules - 1; r >= 0; r--) {
            if (strcmp(sp->rules[r].action, "|") == 0) {
                if (r == sp->nrules - 1) {
                    rc = cf_spec_error(sp, sp->rules[r].lineno,
                                       "'|' action on the last rule has no rule to inherit");
                    break;
                }
                char *inherited = cf_xstrdup(sp->rules[r + 1].action);
                free(sp->rules[r].action);
                sp->rules[r].action = inherited;
            }
        }
    }

    /* ---- expand patterns and anchors ---- */
    if (rc == 0) {
        for (int r = 0; r < sp->nrules; r++) {
            CfRule *ru = &sp->rules[r];
            if (ru->eof) {
                ru->pattern = cf_xstrdup("");
                continue;
            }
            char *pat = cf_xstrdup(ru->raw);
            size_t pl = strlen(pat);
            if (pl > 0u && pat[0] == '^') {
                ru->bol = 1;
                memmove(pat, pat + 1, pl);
            }
            pl = strlen(pat);
            if (pl > 0u && cf_pat_last_dollar(pat)) {
                ru->eol = 1;
                pat[pl - 1u] = '\0';
            }
            if (pat[0] == '\0') {
                rc = cf_spec_error(sp, ru->lineno, "pattern '%s' matches the empty string", ru->raw);
                free(pat);
                break;
            }
            CfBuf ex = CfBuf();
            if (cf_expand(sp, pat, &ex, 0, ru->lineno) < 0) {
                ex.drop();
                free(pat);
                rc = -1;
                break;
            }
            free(pat);
            ru->pattern = cf_xstrdup(ex.str());
            ex.drop();
        }
    }

    /* ---- epilogue ---- */
    if (sep2 >= 0) {
        for (int i = sep2 + 1; i < nlines; i++) {
            sp->epilogue.add(lines[i]);
            sp->epilogue.addc('\n');
        }
    }

done:
    for (int i = 0; i < nlines; i++)
        free(lines[i]);
    free(lines);
    return rc;
}

/* ------------------------------------------------------------------ */
/* automata construction                                               */
/* ------------------------------------------------------------------ */

static void cf_compiled_init(CfCompiled *c) {
    c->nfa = nullptr;
    c->sets = nullptr;
    c->nsets = 0;
    c->setcap = 0;
    c->astv = nullptr;
    c->roots_nodes = nullptr;
    c->dfa = nullptr;
    c->raw_states = 0;
    c->eof_rule = nullptr;
    c->table.trans = nullptr;
    c->table.acc_off = nullptr;
    c->table.acc_cnt = nullptr;
    c->table.acc_rules = nullptr;
    c->table.acc_total = 0;
    for (int i = 0; i < CF_MAX_SC; i++)
        c->roots[i] = -1;
}

static int cf_compile_spec(CfSpec *sp, CfCompiled *c) {
    c->nfa = cf_nfa_new();
    c->astv = (CfRx **)cf_xmalloc((size_t)(sp->nrules > 0 ? sp->nrules : 1) * sizeof(CfRx *));
    c->roots_nodes = (int *)cf_xmalloc((size_t)(sp->nrules > 0 ? sp->nrules : 1) * sizeof(int));
    c->eof_rule = (int *)cf_xmalloc((size_t)sp->nsc * sizeof(int));
    for (int i = 0; i < sp->nrules; i++)
        c->astv[i] = nullptr;
    for (int i = 0; i < sp->nsc; i++)
        c->eof_rule[i] = -1;

    int rc = 0;
    for (int r = 0; r < sp->nrules && rc == 0; r++) {
        CfRule *ru = &sp->rules[r];
        if (ru->eof) {
            for (int sc = 0; sc < sp->nsc; sc++) {
                if (!((ru->scmask >> sc) & 1u))
                    continue;
                if (c->eof_rule[sc] >= 0) {
                    rc = cf_spec_error(sp, ru->lineno,
                                       "duplicate <<EOF>> rule for start condition '%s'",
                                       sp->scs[sc].name);
                    break;
                }
                c->eof_rule[sc] = r;
            }
            continue;
        }
        CfRx *rx = cf_rx_new();
        int root = cf_rx_parse(rx, ru->pattern);
        if (root < 0) {
            rc = cf_spec_error(sp, ru->lineno, "bad pattern '%s': %s", ru->raw, rx->err);
            cf_rx_free(rx);
            break;
        }
        if (cf_rx_nullable(rx, root)) {
            rc = cf_spec_error(sp, ru->lineno,
                               "pattern '%s' matches the empty string; cflex rejects nullable rules",
                               ru->raw);
            cf_rx_free(rx);
            break;
        }
        int base = c->nsets;
        if (c->nsets + rx->nsets > c->setcap) {
            int nc = c->setcap == 0 ? 64 : c->setcap;
            while (nc < c->nsets + rx->nsets)
                nc *= 2;
            c->sets = (CfBits *)cf_xrealloc(c->sets, (size_t)nc * sizeof(CfBits));
            c->setcap = nc;
        }
        for (int i = 0; i < rx->nsets; i++)
            c->sets[c->nsets++] = rx->sets[i];
        for (int i = 0; i < rx->nn; i++)
            if (rx->nodes[i].kind == CF_N_SET)
                rx->nodes[i].set += base;
        c->astv[r] = rx;
        c->roots_nodes[r] = root;
    }

    if (rc == 0) {
        for (int sc = 0; sc < sp->nsc && rc == 0; sc++) {
            int active = 0;
            for (int r = 0; r < sp->nrules; r++) {
                if (sp->rules[r].eof)
                    continue;
                if ((sp->rules[r].scmask >> sc) & 1u)
                    active++;
            }
            int root = cf_nfa_add(c->nfa, CF_NS_SPLIT);
            c->roots[sc] = root;
            int tail = -1;
            for (int r = 0; r < sp->nrules; r++) {
                CfRule *ru = &sp->rules[r];
                if (ru->eof)
                    continue;
                if (!((ru->scmask >> sc) & 1u))
                    continue;
                CfFrag f = cf_nfa_build(c->nfa, c->astv[r], c->roots_nodes[r], r);
                int acc = cf_nfa_add(c->nfa, CF_NS_ACCEPT);
                c->nfa->st[acc].rule = r;
                cf_nfa_patch(c->nfa, f.end, acc);
                if (tail < 0) {
                    c->nfa->st[root].out1 = f.start;
                } else {
                    c->nfa->st[tail].out1 = f.start;
                }
                int next = cf_nfa_add(c->nfa, CF_NS_SPLIT);
                if (tail < 0)
                    c->nfa->st[root].out2 = next;
                else
                    c->nfa->st[tail].out2 = next;
                tail = next;
            }
            if (tail >= 0)
                c->nfa->st[tail].out2 = -1;
            (void)active;
        }
    }

    if (rc == 0) {
        c->dfa = cf_dfa_build(c->nfa, c->sets, c->roots, sp->nsc);
        c->raw_states = c->dfa->nstates;
    }
    return rc;
}

static void cf_release_compiled(CfCompiled *c, int nrules) {
    if (c->astv != nullptr) {
        for (int i = 0; i < nrules; i++)
            cf_rx_free(c->astv[i]);
        free(c->astv);
        c->astv = nullptr;
    }
    free(c->roots_nodes);
    c->roots_nodes = nullptr;
    free(c->eof_rule);
    c->eof_rule = nullptr;
    cf_nfa_free(c->nfa);
    c->nfa = nullptr;
    cf_dfa_free(c->dfa);
    c->dfa = nullptr;
    free(c->sets);
    c->sets = nullptr;
    cf_table_free(&c->table);
}

/* ------------------------------------------------------------------ */
/* file helpers                                                        */
/* ------------------------------------------------------------------ */

static char *cf_read_file(const char *path, size_t *out_len) {
    FILE *fp = fopen(path, "rb");
    if (fp == nullptr)
        return nullptr;
    size_t cap = 8192u;
    size_t len = 0u;
    char *buf = (char *)cf_xmalloc(cap);
    for (;;) {
        if (len + 1u >= cap) {
            cap *= 2u;
            char *nb = (char *)cf_xrealloc(buf, cap);
            buf = nb;
        }
        size_t got = fread(buf + len, 1u, cap - len - 1u, fp);
        len += got;
        if (got == 0u)
            break;
    }
    buf[len] = '\0';
    fclose(fp);
    if (out_len != nullptr)
        *out_len = len;
    return buf;
}

static int cf_write_file(const char *path, const char *data, size_t len) {
    FILE *fp = fopen(path, "wb");
    if (fp == nullptr)
        return -1;
    size_t wrote = fwrite(data, 1u, len, fp);
    int bad = ferror(fp) || wrote != len;
    fclose(fp);
    return bad ? -1 : 0;
}

static void cf_json_string(CfBuf *out, const char *s) {
    out->addc('"');
    for (const char *p = s; *p != '\0'; p++) {
        unsigned char c = (unsigned char)*p;
        if (c == '"' || c == '\\')
            out->fmt("\\%c", (char)c);
        else if (c == '\n')
            out->add("\\n");
        else if (c == '\t')
            out->add("\\t");
        else if (c < 0x20)
            out->fmt("\\u%04x", (unsigned)c);
        else
            out->addc((char)c);
    }
    out->addc('"');
}

/* ------------------------------------------------------------------ */
/* selftest                                                            */
/* ------------------------------------------------------------------ */

typedef struct CfSelfCtx {
    int passed;
    int failed;
} CfSelfCtx;

static void cf_self_check(CfSelfCtx *ctx, int cond, const char *what) {
    if (cond) {
        ctx->passed++;
    } else {
        ctx->failed++;
        printf("FAIL %s\n", what);
    }
}

static void cf_self_eq(CfSelfCtx *ctx, int actual, int expected, const char *what) {
    if (actual == expected) {
        ctx->passed++;
    } else {
        ctx->failed++;
        printf("FAIL %s (got %d, want %d)\n", what, actual, expected);
    }
}

/* Builds the minimized DFA for one pattern and returns its state count,
 * character-class count and raw (pre-minimization) state count. */
static int cf_states_for(const char *pattern, int *out_classes, int *out_raw,
                         int *out_nullable) {
    CfRx *rx = cf_rx_new();
    int root = cf_rx_parse(rx, pattern);
    if (root < 0) {
        cf_rx_free(rx);
        return -1;
    }
    if (out_nullable != nullptr)
        *out_nullable = cf_rx_nullable(rx, root);
    CfNfa *nfa = cf_nfa_new();
    CfFrag f = cf_nfa_build(nfa, rx, root, 0);
    int acc = cf_nfa_add(nfa, CF_NS_ACCEPT);
    nfa->st[acc].rule = 0;
    cf_nfa_patch(nfa, f.end, acc);
    int roots[1];
    roots[0] = f.start;
    CfDfa *d = cf_dfa_build(nfa, rx->sets, roots, 1);
    int raw = d->nstates;
    cf_dfa_minimize(d);
    CfDfaTable t;
    cf_dfa_finalize(d, 0, &t);
    if (out_classes != nullptr)
        *out_classes = t.nclasses;
    if (out_raw != nullptr)
        *out_raw = raw;
    int n = t.nstates;
    cf_table_free(&t);
    cf_dfa_free(d);
    cf_nfa_free(nfa);
    cf_rx_free(rx);
    return n;
}

static void cf_selftest_automata(CfSelfCtx *ctxp) {
    CfSelfCtx ctx;
    ctx.passed = 0;
    ctx.failed = 0;

    int cls = 0;
    int raw = 0;
    int null = 0;
    int n = cf_states_for("[a-z]+", &cls, &raw, &null);
    cf_self_check(&ctx, n == 2, "[a-z]+ minimized DFA has 2 states");
    cf_self_check(&ctx, cls == 2, "[a-z]+ has 2 character classes");
    cf_self_check(&ctx, null == 0, "[a-z]+ is not nullable");

    n = cf_states_for("(a|b)*abb", &cls, &raw, nullptr);
    cf_self_check(&ctx, n == 4, "(a|b)*abb minimized DFA has 4 states");

    n = cf_states_for("a?b?c?", nullptr, nullptr, nullptr);
    cf_self_check(&ctx, n == 4, "a?b?c? minimized DFA has 4 states");

    n = cf_states_for("[0-9]{1,3}", nullptr, nullptr, nullptr);
    cf_self_check(&ctx, n == 4, "[0-9]{1,3} minimized DFA has 4 states");

    n = cf_states_for("\"abc\"|\"abd\"", &cls, &raw, nullptr);
    cf_self_eq(&ctx, raw, 5, "abc|abd raw DFA has 5 states");
    cf_self_eq(&ctx, n, 4, "abc|abd minimized DFA has 4 states");

    n = cf_states_for("a|b|c|d|e", &cls, &raw, nullptr);
    cf_self_eq(&ctx, raw, 6, "a|b|c|d|e raw DFA has 6 states");
    cf_self_eq(&ctx, n, 2, "a|b|c|d|e minimizes to 2 states");

    n = cf_states_for("a*", nullptr, nullptr, &null);
    cf_self_check(&ctx, null == 1, "a* is nullable");

    ctxp->passed += ctx.passed;
    ctxp->failed += ctx.failed;
}

static const char *CF_SELFTEST_SPEC =
    "%{\n"
    "int depth = 0;\n"
    "%}\n"
    "DIGIT [0-9]\n"
    "ID [a-zA-Z_][a-zA-Z0-9_]*\n"
    "%x COMMENT\n"
    "%%\n"
    "{DIGIT}+        { return 1; }\n"
    "{ID}            { return 2; }\n"
    "\"/*\"           BEGIN(COMMENT);\n"
    "<COMMENT>\"*/\"  BEGIN(INITIAL);\n"
    "<COMMENT>.|\\n   ;\n"
    "[ \\t\\n]+        ;\n"
    "%%\n"
    "int main(void) { return 0; }\n";

static void cf_selftest_spec(CfSelfCtx *ctxp) {
    CfSelfCtx ctx;
    ctx.passed = 0;
    ctx.failed = 0;
    CfSpec sp;
    cf_spec_init(&sp, "selftest.l");
    int rc = cf_parse_spec(&sp, CF_SELFTEST_SPEC, "selftest.l");
    cf_self_check(&ctx, rc == 0, "selftest spec parses");
    if (rc == 0) {
        cf_self_check(&ctx, sp.nrules == 6, "selftest spec has 6 rules");
        cf_self_check(&ctx, sp.nmacros == 2, "selftest spec has 2 definitions");
        cf_self_check(&ctx, sp.nsc == 2, "selftest spec has 2 start conditions");
        cf_self_check(&ctx, strcmp(sp.rules[0].pattern, "([0-9])+") == 0,
                      "{DIGIT}+ expands to ([0-9])+");
        cf_self_check(&ctx, sp.rules[2].scmask == 1u, "plain rule is active only in INITIAL");
        cf_self_check(&ctx, sp.rules[3].scmask == 2u, "<COMMENT> rule is active only in COMMENT");
        CfCompiled cc;
        cf_compiled_init(&cc);
        rc = cf_compile_spec(&sp, &cc);
        cf_self_check(&ctx, rc == 0, "selftest spec compiles");
        if (rc == 0) {
            cf_dfa_minimize(cc.dfa);
            cf_dfa_finalize(cc.dfa, 0, &cc.table);
            cf_self_check(&ctx, cc.nfa->n > 20, "selftest NFA has more than 20 states");
            cf_self_check(&ctx, cc.table.nstates >= 4 && cc.table.nstates < cc.raw_states,
                          "selftest DFA shrinks under minimization");
            CfEmitInput ein;
            memset(&ein, 0, sizeof(ein));
            ein.spec_name = "selftest.l";
            ein.version = CF_VERSION;
            ein.nsc = sp.nsc;
            const char **scn = (const char **)cf_xmalloc((size_t)sp.nsc * sizeof(char *));
            for (int i = 0; i < sp.nsc; i++)
                scn[i] = sp.scs[i].name;
            ein.sc_names = scn;
            ein.nrules = sp.nrules;
            const char **acts = (const char **)cf_xmalloc((size_t)sp.nrules * sizeof(char *));
            int *flags = (int *)cf_xmalloc((size_t)sp.nrules * sizeof(int));
            for (int i = 0; i < sp.nrules; i++) {
                acts[i] = sp.rules[i].action;
                flags[i] = (sp.rules[i].bol ? 1 : 0) | (sp.rules[i].eol ? 2 : 0);
            }
            ein.actions = acts;
            ein.flags = flags;
            ein.eof_rule = cc.eof_rule;
            ein.prologue = sp.prologue.str();
            ein.epilogue = sp.epilogue.str();
            ein.header_path = nullptr;
            ein.unmatched = 0;
            CfBuf out = CfBuf();
            cf_emit_lexer(&out, &ein, &cc.table);
            const char *g = out.str();
            cf_self_check(&ctx, strstr(g, "int cf_lex(void)") != nullptr,
                          "emitted lexer defines cf_lex");
            cf_self_check(&ctx, strstr(g, "CF_SCANNER_NSTATES") != nullptr,
                          "emitted lexer carries the state count");
            cf_self_check(&ctx, strstr(g, "int depth = 0;") != nullptr,
                          "emitted lexer carries the prologue");
            cf_self_check(&ctx, strstr(g, "int main(void) { return 0; }") != nullptr,
                          "emitted lexer carries the epilogue");
            out.drop();
            free(acts);
            free(flags);
            free(scn);
        }
        cf_release_compiled(&cc, sp.nrules);
    }
    cf_spec_free(&sp);

    const char *bad_specs[5];
    const char *bad_names[5];
    bad_specs[0] = "DIGIT [0-9]\n";
    bad_names[0] = "spec without %% is rejected";
    bad_specs[1] = "%%\n{NOPE} ;\n";
    bad_names[1] = "undefined definition is rejected";
    bad_specs[2] = "%%\n<NOPE>a ;\n";
    bad_names[2] = "unknown start condition is rejected";
    bad_specs[3] = "%%\n[a- ;\n";
    bad_names[3] = "unterminated character class is rejected";
    bad_specs[4] = "%%\na* ;\n";
    bad_names[4] = "nullable pattern is rejected";
    for (int i = 0; i < 5; i++) {
        CfSpec bs;
        cf_spec_init(&bs, "bad.l");
        int brc = cf_parse_spec(&bs, bad_specs[i], "bad.l");
        CfCompiled bc;
        cf_compiled_init(&bc);
        if (brc == 0)
            brc = cf_compile_spec(&bs, &bc);
        cf_self_check(&ctx, brc < 0, bad_names[i]);
        cf_release_compiled(&bc, bs.nrules);
        cf_spec_free(&bs);
    }
    ctxp->passed += ctx.passed;
    ctxp->failed += ctx.failed;
}

static int cf_selftest_all(void) {
    CfSelfCtx ctx;
    ctx.passed = 0;
    ctx.failed = 0;
    cf_selftest_automata(&ctx);
    cf_selftest_spec(&ctx);
    printf("cflex selftest: %d passed, %d failed\n", ctx.passed, ctx.failed);
    return ctx.failed == 0 ? 0 : 1;
}

/* ------------------------------------------------------------------ */
/* reporting                                                           */
/* ------------------------------------------------------------------ */

static int cf_count_eof(const CfSpec *sp) {
    int n = 0;
    for (int i = 0; i < sp->nrules; i++)
        if (sp->rules[i].eof)
            n++;
    return n;
}

static size_t cf_table_bytes(const CfSpec *sp, const CfDfaTable *t) {
    size_t bytes = 0u;
    bytes += (size_t)t->nstates * (size_t)t->nclasses * sizeof(int);
    bytes += 256u * sizeof(unsigned char);
    bytes += (size_t)t->nstates * sizeof(int);
    bytes += (size_t)t->nstates * sizeof(int);
    bytes += (size_t)t->acc_total * sizeof(int);
    bytes += (size_t)t->nsc * sizeof(int);
    bytes += (size_t)sp->nrules * sizeof(unsigned char);
    return bytes;
}

static void cf_print_stats(const CfSpec *sp, const CfCompiled *c, const CfDfaTable *t,
                           int minimized) {
    printf("cflex %s\n", CF_VERSION);
    printf("spec: %s\n", sp->fname);
    printf("rules: %d\n", sp->nrules);
    printf("eof rules: %d\n", cf_count_eof(sp));
    printf("start conditions: %d\n", sp->nsc);
    printf("macros: %d\n", sp->nmacros);
    printf("nfa states: %d\n", c->nfa->n);
    printf("dfa states raw: %d\n", c->raw_states);
    printf("dfa states minimized: %d\n", t->nstates);
    printf("minimized: %s\n", minimized ? "yes" : "no");
    printf("char classes: %d\n", t->nclasses);
    printf("table entries: %d\n", t->nstates * t->nclasses);
    printf("table bytes: %zu\n", cf_table_bytes(sp, t));
    printf("warnings: %d\n", sp->nwarnings);
}

static void cf_write_report(CfBuf *out, const CfSpec *sp, const CfCompiled *c,
                            const CfDfaTable *t, int minimized) {
    out->add("{\n");
    out->add("  \"tool\": \"cflex\",\n");
    out->fmt("  \"version\": \"%s\",\n", CF_VERSION);
    out->add("  \"spec\": ");
    cf_json_string(out, sp->fname);
    out->add(",\n");
    out->fmt("  \"rules\": %d,\n", sp->nrules);
    out->fmt("  \"eof_rules\": %d,\n", cf_count_eof(sp));
    out->fmt("  \"macros\": %d,\n", sp->nmacros);
    out->fmt("  \"start_conditions\": %d,\n", sp->nsc);
    out->add("  \"start_condition_names\": [");
    for (int i = 0; i < sp->nsc; i++) {
        if (i > 0)
            out->add(", ");
        cf_json_string(out, sp->scs[i].name);
    }
    out->add("],\n");
    out->fmt("  \"nfa_states\": %d,\n", c->nfa->n);
    out->fmt("  \"dfa_states_raw\": %d,\n", c->raw_states);
    out->fmt("  \"dfa_states_minimized\": %d,\n", t->nstates);
    out->fmt("  \"minimized\": %s,\n", minimized ? "true" : "false");
    out->fmt("  \"char_classes\": %d,\n", t->nclasses);
    out->fmt("  \"table_entries\": %d,\n", t->nstates * t->nclasses);
    out->fmt("  \"table_bytes\": %zu,\n", cf_table_bytes(sp, t));
    out->fmt("  \"warnings\": %d\n", sp->nwarnings);
    out->add("}\n");
}

static void cf_print_usage(FILE *fp) {
    fprintf(fp,
            "usage: cflex [options] <spec.l>\n"
            "\n"
            "cflex %s — lex/flex-style lexer generator for Modern C+.\n"
            "Reads a flex-style spec, builds an NFA, determinizes it (subset\n"
            "construction), minimizes the DFA and emits a self-contained C+ scanner\n"
            "with longest-match scanning and start conditions.\n"
            "\n"
            "options:\n"
            "  -o, --output FILE     write the generated C+ lexer (default: <spec>.cp)\n"
            "      --header FILE     also write a C+ header with the scanner API\n"
            "      --unmatched MODE  action on unmatched input: error (default), echo, skip\n"
            "      --no-minimize     skip DFA minimization\n"
            "      --check           validate the spec only; write no files\n"
            "      --stats           print automaton statistics\n"
            "      --report FILE     write a JSON report\n"
            "      --dump-nfa        print the Thompson NFA\n"
            "      --dump-dfa        print the (minimized) DFA\n"
            "      --dump-tables     print the compressed scanner tables\n"
            "      --quiet           suppress the progress line\n"
            "      --selftest        run the built-in self tests\n"
            "  -h, --help            show this help\n"
            "  -V, --version         show the version\n",
            CF_VERSION);
}

static void cf_make_default_out(const char *spec, CfBuf *out) {
    const char *base = spec;
    for (const char *p = spec; *p != '\0'; p++)
        if (*p == '/' || *p == '\\')
            base = p + 1;
    const char *dot = strrchr(base, '.');
    size_t n = dot != nullptr && dot != base ? (size_t)(dot - base) : strlen(base);
    out->addn(base, n);
    out->add(".cp");
}

int main(int argc, char **argv) {
    const char *spec_path = nullptr;
    const char *out_path = nullptr;
    const char *header_path = nullptr;
    const char *report_path = nullptr;
    int want_stats = 0;
    int want_report = 0;
    int want_dump_nfa = 0;
    int want_dump_dfa = 0;
    int want_dump_tables = 0;
    int do_check = 0;
    int do_minimize = 1;
    int do_selftest = 0;
    int quiet = 0;
    int unmatched = 0;

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) {
            cf_print_usage(stdout);
            return 0;
        } else if (strcmp(a, "-V") == 0 || strcmp(a, "--version") == 0) {
            printf("cflex %s\n", CF_VERSION);
            return 0;
        } else if (strcmp(a, "--selftest") == 0) {
            do_selftest = 1;
        } else if (strcmp(a, "--check") == 0) {
            do_check = 1;
        } else if (strcmp(a, "--stats") == 0) {
            want_stats = 1;
        } else if (strcmp(a, "--no-minimize") == 0) {
            do_minimize = 0;
        } else if (strcmp(a, "--dump-nfa") == 0) {
            want_dump_nfa = 1;
        } else if (strcmp(a, "--dump-dfa") == 0) {
            want_dump_dfa = 1;
        } else if (strcmp(a, "--dump-tables") == 0) {
            want_dump_tables = 1;
        } else if (strcmp(a, "--quiet") == 0) {
            quiet = 1;
        } else if (strcmp(a, "-o") == 0 || strcmp(a, "--output") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "cflex: %s needs a file argument\n", a);
                return 1;
            }
            out_path = argv[++i];
        } else if (strncmp(a, "--output=", 9) == 0) {
            out_path = a + 9;
        } else if (strcmp(a, "--header") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "cflex: --header needs a file argument\n");
                return 1;
            }
            header_path = argv[++i];
        } else if (strncmp(a, "--header=", 9) == 0) {
            header_path = a + 9;
        } else if (strcmp(a, "--report") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "cflex: --report needs a file argument\n");
                return 1;
            }
            report_path = argv[++i];
            want_report = 1;
        } else if (strncmp(a, "--report=", 9) == 0) {
            report_path = a + 9;
            want_report = 1;
        } else if (strcmp(a, "--unmatched") == 0 || strncmp(a, "--unmatched=", 12) == 0) {
            const char *mode = nullptr;
            if (a[11] == '=')
                mode = a + 12;
            else {
                if (i + 1 >= argc) {
                    fprintf(stderr, "cflex: --unmatched needs a mode\n");
                    return 1;
                }
                mode = argv[++i];
            }
            if (mode == nullptr) {
                fprintf(stderr, "cflex: --unmatched needs a mode\n");
                return 1;
            }
            if (strcmp(mode, "error") == 0)
                unmatched = 0;
            else if (strcmp(mode, "echo") == 0)
                unmatched = 1;
            else if (strcmp(mode, "skip") == 0)
                unmatched = 2;
            else {
                fprintf(stderr, "cflex: unknown --unmatched mode '%s' (error, echo, skip)\n", mode);
                return 1;
            }
        } else if (a[0] == '-' && a[1] != '\0') {
            fprintf(stderr, "cflex: unknown option '%s' (try --help)\n", a);
            return 1;
        } else {
            if (spec_path != nullptr) {
                fprintf(stderr, "cflex: more than one spec file given ('%s' and '%s')\n",
                        spec_path, a);
                return 1;
            }
            spec_path = a;
        }
    }

    if (do_selftest) {
        int ok = cf_selftest_all();
        return ok == 0 ? 0 : 3;
    }
    if (spec_path == nullptr) {
        fprintf(stderr, "cflex: no spec file given (try --help)\n");
        return 1;
    }

    size_t text_len = 0u;
    char *text = cf_read_file(spec_path, &text_len);
    if (text == nullptr) {
        fprintf(stderr, "cflex: cannot read spec file '%s'\n", spec_path);
        return 1;
    }

    CfSpec sp;
    cf_spec_init(&sp, spec_path);
    int rc = cf_parse_spec(&sp, text, spec_path);
    free(text);
    if (rc < 0) {
        fprintf(stderr, "cflex: %s:%d: error: %s\n", spec_path, sp.err_line, sp.err);
        cf_spec_free(&sp);
        return 2;
    }
    if (sp.nwarnings > 0)
        fputs(sp.warnings.str(), stderr);

    CfCompiled cc;
    cf_compiled_init(&cc);
    rc = cf_compile_spec(&sp, &cc);
    if (rc < 0) {
        fprintf(stderr, "cflex: %s:%d: error: %s\n", spec_path, sp.err_line, sp.err);
        cf_release_compiled(&cc, sp.nrules);
        cf_spec_free(&sp);
        return 2;
    }
    if (do_minimize)
        cf_dfa_minimize(cc.dfa);
    cf_dfa_finalize(cc.dfa, 0, &cc.table);

    if (want_stats)
        cf_print_stats(&sp, &cc, &cc.table, do_minimize);
    if (want_dump_nfa) {
        CfBuf out = CfBuf();
        cf_dump_nfa(&out, cc.nfa, cc.sets);
        fputs(out.str(), stdout);
        out.drop();
    }
    if (want_dump_dfa) {
        CfBuf out = CfBuf();
        cf_dump_dfa(&out, &cc.table);
        fputs(out.str(), stdout);
        out.drop();
    }
    if (want_dump_tables) {
        CfBuf out = CfBuf();
        cf_emit_tables(&out, &cc.table);
        int nflags = sp.nrules > 0 ? sp.nrules : 1;
        int *fl = (int *)cf_xmalloc((size_t)nflags * sizeof(int));
        for (int i = 0; i < nflags; i++)
            fl[i] = i < sp.nrules
                        ? ((sp.rules[i].bol ? 1 : 0) | (sp.rules[i].eol ? 2 : 0))
                        : 0;
        cf_emit_ints(&out, "unsigned char", "cf_tbl_flags", fl, nflags);
        fputs(out.str(), stdout);
        free(fl);
        out.drop();
    }
    if (want_report && report_path != nullptr) {
        CfBuf out = CfBuf();
        cf_write_report(&out, &sp, &cc, &cc.table, do_minimize);
        if (cf_write_file(report_path, out.str(), out.size()) != 0) {
            fprintf(stderr, "cflex: cannot write report '%s'\n", report_path);
            out.drop();
            cf_release_compiled(&cc, sp.nrules);
            cf_spec_free(&sp);
            return 3;
        }
        out.drop();
    }

    int emit_noise = want_stats || want_dump_nfa || want_dump_dfa || want_dump_tables || want_report;
    FILE *msg = emit_noise ? stderr : stdout;

    if (do_check) {
        if (!quiet)
            fprintf(msg, "cflex: %s: spec OK (%d rules, %d states, %d classes)\n", spec_path,
                    sp.nrules, cc.table.nstates, cc.table.nclasses);
    } else {
        CfEmitInput ein;
        memset(&ein, 0, sizeof(ein));
        ein.spec_name = spec_path;
        ein.version = CF_VERSION;
        ein.nsc = sp.nsc;
        const char **scn = (const char **)cf_xmalloc((size_t)sp.nsc * sizeof(char *));
        for (int i = 0; i < sp.nsc; i++)
            scn[i] = sp.scs[i].name;
        ein.sc_names = scn;
        ein.nrules = sp.nrules;
        const char **acts = (const char **)cf_xmalloc((size_t)(sp.nrules > 0 ? sp.nrules : 1) * sizeof(char *));
        int *flags = (int *)cf_xmalloc((size_t)(sp.nrules > 0 ? sp.nrules : 1) * sizeof(int));
        for (int i = 0; i < sp.nrules; i++) {
            acts[i] = sp.rules[i].action;
            flags[i] = (sp.rules[i].bol ? 1 : 0) | (sp.rules[i].eol ? 2 : 0);
        }
        ein.actions = acts;
        ein.flags = flags;
        ein.eof_rule = cc.eof_rule;
        ein.prologue = sp.prologue.str();
        ein.epilogue = sp.epilogue.str();
        ein.header_path = header_path;
        ein.unmatched = unmatched;

        int failed = 0;
        if (header_path != nullptr && strcmp(header_path, "-") != 0) {
            CfBuf hb = CfBuf();
            cf_emit_header(&hb, &ein);
            if (cf_write_file(header_path, hb.str(), hb.size()) != 0) {
                fprintf(stderr, "cflex: cannot write header '%s'\n", header_path);
                failed = 1;
            }
            hb.drop();
        }
        if (!failed) {
            CfBuf lb = CfBuf();
            cf_emit_lexer(&lb, &ein, &cc.table);
            if (out_path != nullptr && strcmp(out_path, "-") == 0) {
                size_t wrote = fwrite(lb.str(), 1u, lb.size(), stdout);
                if (wrote != lb.size())
                    failed = 1;
                msg = stderr;
            } else {
                CfBuf defout = CfBuf();
                const char *target = out_path;
                if (target == nullptr) {
                    cf_make_default_out(spec_path, &defout);
                    target = defout.str();
                }
                if (cf_write_file(target, lb.str(), lb.size()) != 0) {
                    fprintf(stderr, "cflex: cannot write '%s'\n", target);
                    failed = 1;
                } else if (!quiet) {
                    fprintf(msg, "cflex: generated %s (%d rules, %d states, %d classes)\n",
                            target, sp.nrules, cc.table.nstates, cc.table.nclasses);
                }
                defout.drop();
            }
            lb.drop();
        }
        free(acts);
        free(flags);
        free(scn);
        if (failed) {
            cf_release_compiled(&cc, sp.nrules);
            cf_spec_free(&sp);
            return 3;
        }
    }

    cf_release_compiled(&cc, sp.nrules);
    cf_spec_free(&sp);
    return 0;
}
